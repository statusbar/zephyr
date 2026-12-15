// Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
// SPDX-License-Identifier: MIT

/// For the bench: how steady each received stream's timestamps are, as the
/// listener's lock rule sees them. For each stream the loop's ring takes, the
/// step between consecutive timestamps and how much that step changed from
/// the one before (the lock rule allows 5 us), in bins, and the gaps in the
/// sequence numbers. Written by the loop only; the shell takes and clears it.

#include "steps.hpp"

#include "entity_control.h"
#include "h7_mac_board.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>

#include <zephyr/linker/section_tags.h>

namespace {

/// Where an AVTPDU starts: after two addresses and the ethertype, and the tag if there is one.
constexpr size_t UNTAGGED_AVTP_AT = 14;
constexpr size_t TAGGED_AVTP_AT = 18;
constexpr uint8_t SUBTYPE_AAF = 0x02;
constexpr uint8_t SUBTYPE_CRF = 0x04;
/// In the AVTPDU: the low 32 bits of an AAF's avtp_timestamp, and of a CRF's first timestamp.
constexpr size_t AAF_TIMESTAMP_AT = 12;
constexpr size_t CRF_TIMESTAMP_LOW_AT = 24;
/// The upper edges of the change-in-step bins, in ns; the last bin is all above.
constexpr std::array<uint32_t, APP_STEP_BINS - 1> BIN_EDGES_NS{1'000, 2'000, 5'000, 10'000, 50'000, 500'000, 2'000'000};

/// The AVTPDU of a frame, tagged or not; empty when the frame is too short.
auto avtpdu_of(std::span<uint8_t const> const octets) -> std::span<uint8_t const>
{
    bool const tagged = octets.size() > TAGGED_AVTP_AT && octets[12] == 0x81U && octets[13] == 0x00U;
    size_t const at = tagged ? TAGGED_AVTP_AT : UNTAGGED_AVTP_AT;
    return octets.size() > at ? octets.subspan(at) : std::span<uint8_t const>{};
}

struct Watch
{
    uint32_t id_low{0};
    bool in_use{false};
    bool have_prev{false};
    bool have_step{false};
    uint8_t prev_seq{0};
    uint32_t prev_ts{0};
    uint32_t prev_step{0};
    uint32_t prev_slot{0};
    int64_t prev_stamp_ns{0};
    std::atomic<uint32_t> frames{0};
    std::atomic<uint32_t> seq_gaps{0};
    std::atomic<uint32_t> seq_repeats{0};
    std::atomic<uint32_t> step_min{UINT32_MAX};
    std::atomic<uint32_t> step_max{0};
    std::atomic<uint32_t> change_max{0};
    std::array<std::atomic<uint32_t>, APP_STEP_BINS> bins{};
};

/// The bench's tables live in DTCM, which main RAM has no room left for.
__dtcm_data_section std::array<Watch, APP_STEP_STREAMS> watches{};

/// The last repeats, kept as they came; the shell takes them.
__dtcm_data_section std::array<app_repeat, APP_REPEAT_LOG> repeats{};
std::atomic<uint32_t> repeats_kept{0};
std::atomic<uint32_t> repeats_seen{0};

/// The ring slot of a frame at @p octets: its offset in the receive buffers, in whole buffers.
[[nodiscard]] auto slot_of(std::span<uint8_t const> const octets) -> uint32_t
{
    auto const offset = octets.data() - h7_mac_board_rx_buffers();
    return static_cast<uint32_t>(offset / H7_MAC_BUFFER_BYTES);
}

void log_repeat(Watch const& w, uint8_t const seq, uint32_t const slot, int64_t const stamp_ns)
{
    uint32_t const kept = repeats_kept.load(std::memory_order_relaxed);
    repeats_seen.store(repeats_seen.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
    if (kept >= APP_REPEAT_LOG) {
        return;
    }
    repeats.at(kept) = app_repeat{
        .id_low = w.id_low,
        .seq = seq,
        .slot_before = w.prev_slot,
        .slot = slot,
        .stamp_after_ns = static_cast<int32_t>(stamp_ns - w.prev_stamp_ns)};
    repeats_kept.store(kept + 1, std::memory_order_release);
}

[[nodiscard]] auto quadlet_at(std::span<uint8_t const> const octets, size_t const at) -> uint32_t
{
    return (uint32_t{octets[at]} << 24U) | (uint32_t{octets[at + 1]} << 16U) | (uint32_t{octets[at + 2]} << 8U) |
        uint32_t{octets[at + 3]};
}

void bump(std::atomic<uint32_t>& counter, uint32_t const by = 1)
{
    counter.store(counter.load(std::memory_order_relaxed) + by, std::memory_order_relaxed);
}

void keep_least(std::atomic<uint32_t>& slot, uint32_t const value)
{
    slot.store(std::min(slot.load(std::memory_order_relaxed), value), std::memory_order_relaxed);
}

void keep_most(std::atomic<uint32_t>& slot, uint32_t const value)
{
    slot.store(std::max(slot.load(std::memory_order_relaxed), value), std::memory_order_relaxed);
}

[[nodiscard]] auto bin_of(uint32_t const change_ns) -> size_t
{
    // The bins are 0 to 1 us, over 1 to 2 us, and so on: a change exactly on an edge is in the lower bin.
    return static_cast<size_t>(std::ranges::count_if(BIN_EDGES_NS, [change_ns](uint32_t const edge) { return change_ns > edge; }));
}

/// The watch of the stream @p id_low names, or a free one; nullptr when all are taken.
[[nodiscard]] auto watch_for(uint32_t const id_low) -> Watch*
{
    auto const named = std::ranges::find_if(watches, [id_low](Watch const& w) { return w.in_use && w.id_low == id_low; });
    if (named != watches.end()) {
        return &*named;
    }
    auto const free = std::ranges::find_if(watches, [](Watch const& w) { return !w.in_use; });
    if (free != watches.end()) {
        free->in_use = true;
        free->id_low = id_low;
        return &*free;
    }
    return nullptr;
}

/// Whether @p seq is the one before it again (a repeat); any other break in the run is a gap.
[[nodiscard]] auto note_sequence(Watch& w, uint8_t const seq) -> bool
{
    bool const repeat = w.have_prev && seq == w.prev_seq;
    if (repeat) {
        bump(w.seq_repeats);
    } else if (w.have_prev && seq != static_cast<uint8_t>(w.prev_seq + 1U)) {
        bump(w.seq_gaps);
    }
    w.prev_seq = seq;
    return repeat;
}

void note_change(Watch& w, uint32_t const step)
{
    uint32_t const change = step > w.prev_step ? step - w.prev_step : w.prev_step - step;
    bump(w.bins.at(bin_of(change)));
    keep_most(w.change_max, change);
}

void note_timestamp(Watch& w, uint32_t const ts)
{
    if (w.have_prev) {
        uint32_t const step = ts - w.prev_ts;
        keep_least(w.step_min, step);
        keep_most(w.step_max, step);
        if (w.have_step) {
            note_change(w, step);
        }
        w.prev_step = step;
        w.have_step = true;
    }
    w.prev_ts = ts;
}

/// The watch of an AVTPDU's stream, and where its timestamp is: no watch for another subtype, a
/// short AVTPDU or a stream with no watch left.
struct Watched
{
    Watch* watch{nullptr};
    size_t timestamp_at{0};
};

[[nodiscard]] auto watched(std::span<uint8_t const> const pdu) -> Watched
{
    if (pdu.size() < CRF_TIMESTAMP_LOW_AT + 4) {
        return {};
    }
    uint8_t const subtype = pdu[0];
    if (subtype != SUBTYPE_AAF && subtype != SUBTYPE_CRF) {
        return {};
    }
    return Watched{
        .watch = watch_for(quadlet_at(pdu, 8)), .timestamp_at = subtype == SUBTYPE_AAF ? AAF_TIMESTAMP_AT : CRF_TIMESTAMP_LOW_AT};
}

/// @p w told of one of its stream's frames, received into ring slot @p slot at @p stamp_ns.
void note_frame(
    Watch& w, std::span<uint8_t const> const pdu, size_t const timestamp_at, uint32_t const slot, int64_t const stamp_ns)
{
    uint8_t const seq = pdu[2];
    if (note_sequence(w, seq)) {
        log_repeat(w, seq, slot, stamp_ns);
    } else {
        note_timestamp(w, quadlet_at(pdu, timestamp_at));
    }
    w.prev_slot = slot;
    w.prev_stamp_ns = stamp_ns;
    w.have_prev = true;
}

}  // namespace

namespace app {

void watch_stream_frame(std::span<uint8_t const> const octets, int64_t const stamp_ns)
{
    auto const pdu = avtpdu_of(octets);
    Watched const found = watched(pdu);
    if (found.watch == nullptr) {
        return;
    }
    bump(found.watch->frames);
    note_frame(*found.watch, pdu, found.timestamp_at, slot_of(octets), stamp_ns);
}

}  // namespace app

namespace {

[[nodiscard]] auto take(std::atomic<uint32_t>& counter, uint32_t const fresh) -> uint32_t
{
    return counter.exchange(fresh, std::memory_order_relaxed);
}

void take_sequence(Watch& w, app_step_stats& out)
{
    out.id_low = w.id_low;
    out.frames = take(w.frames, 0);
    out.seq_gaps = take(w.seq_gaps, 0);
    out.seq_repeats = take(w.seq_repeats, 0);
}

void take_watch(Watch& w, app_step_stats& out)
{
    take_sequence(w, out);
    out.step_min = take(w.step_min, UINT32_MAX);
    out.step_max = take(w.step_max, 0);
    out.change_max = take(w.change_max, 0);
    for (size_t b = 0; b < APP_STEP_BINS; ++b) {
        out.bins[b] = take(w.bins.at(b), 0);
    }
}

}  // namespace

extern "C" uint32_t app_steps_take(app_step_stats* const out, uint32_t const room)
{
    uint32_t n = 0;
    for (auto& w : watches) {
        if (w.in_use && n < room) {
            take_watch(w, out[n]);
            ++n;
        }
    }
    return n;
}

extern "C" uint32_t app_repeats_take(app_repeat* const out, uint32_t* const seen)
{
    uint32_t const kept = repeats_kept.load(std::memory_order_acquire);
    std::copy_n(repeats.begin(), kept, out);
    *seen = repeats_seen.exchange(0, std::memory_order_relaxed);
    repeats_kept.store(0, std::memory_order_release);
    return kept;
}

// ------------------------------------------------------------ the streams we send

namespace {

/// A stream frame's send tag: this bit, the watch's index and the sequence number.
constexpr uint32_t TX_WATCH_TAG = 0x2000'0000U;

struct TxWatch
{
    uint32_t id_low{0};
    bool in_use{false};
    bool have_queued{false};
    bool have_sent{false};
    uint8_t last_queued{0};
    uint8_t last_sent{0};
    std::atomic<uint32_t> queued{0};
    std::atomic<uint32_t> queued_repeats{0};
    std::atomic<uint32_t> queued_gaps{0};
    std::atomic<uint32_t> sent{0};
    std::atomic<uint32_t> sent_repeats{0};
    std::atomic<uint32_t> sent_gaps{0};
    std::atomic<uint32_t> sent_behind{0};
};

__dtcm_data_section std::array<TxWatch, APP_STEP_STREAMS> tx_watches{};

[[nodiscard]] auto tx_watch_for(uint32_t const id_low) -> uint32_t
{
    for (uint32_t i = 0; i < tx_watches.size(); ++i) {
        if (tx_watches.at(i).in_use && tx_watches.at(i).id_low == id_low) {
            return i;
        }
    }
    auto const free = std::ranges::find_if(tx_watches, [](TxWatch const& w) { return !w.in_use; });
    if (free == tx_watches.end()) {
        return UINT32_MAX;
    }
    free->in_use = true;
    free->id_low = id_low;
    return static_cast<uint32_t>(free - tx_watches.begin());
}

/// How @p seq follows @p last: 0 the next one, 1 a repeat, 2 ahead past a gap, 3 behind.
[[nodiscard]] auto order_of(uint8_t const last, uint8_t const seq) -> int
{
    auto const ahead = static_cast<uint8_t>(seq - last);
    if (ahead == 1) {
        return 0;
    }
    if (ahead == 0) {
        return 1;
    }
    return ahead < 128 ? 2 : 3;
}

void note_queued(TxWatch& w, uint8_t const seq)
{
    bump(w.queued);
    int const order = w.have_queued ? order_of(w.last_queued, seq) : 0;
    bump(order == 1 ? w.queued_repeats : w.queued_gaps, order == 0 ? 0U : 1U);
    w.last_queued = seq;
    w.have_queued = true;
}

}  // namespace

namespace app {

auto tx_tag_of(std::span<uint8_t const> const octets) -> uint32_t
{
    auto const pdu = avtpdu_of(octets);
    if (pdu.size() < 12 || pdu[0] > 0x7FU) {
        return 0;
    }
    uint32_t const index = tx_watch_for(quadlet_at(pdu, 8));
    if (index == UINT32_MAX) {
        return 0;
    }
    note_queued(tx_watches.at(index), pdu[2]);
    return TX_WATCH_TAG | (index << 8U) | pdu[2];
}

}  // namespace app

namespace {

/// @p w told its frame @p seq left the MAC.
void note_sent(TxWatch& w, uint8_t const seq)
{
    bump(w.sent);
    int const order = w.have_sent ? order_of(w.last_sent, seq) : 0;
    if (order == 1) {
        bump(w.sent_repeats);
    } else if (order == 2) {
        bump(w.sent_gaps);
    } else if (order == 3) {
        bump(w.sent_behind);
    }
    w.last_sent = seq;
    w.have_sent = true;
}

}  // namespace

namespace app {

void watch_tx_sent(uint32_t const tag)
{
    if ((tag & TX_WATCH_TAG) == 0) {
        return;
    }
    note_sent(tx_watches.at(((tag >> 8U) & 0xFFU) % tx_watches.size()), static_cast<uint8_t>(tag & 0xFFU));
}

}  // namespace app

extern "C" uint32_t app_tx_take(app_tx_stats* const out, uint32_t const room)
{
    uint32_t n = 0;
    for (auto& w : tx_watches) {
        if (w.in_use && n < room) {
            out[n] = app_tx_stats{
                .id_low = w.id_low,
                .queued = take(w.queued, 0),
                .queued_repeats = take(w.queued_repeats, 0),
                .queued_gaps = take(w.queued_gaps, 0),
                .sent = take(w.sent, 0),
                .sent_repeats = take(w.sent_repeats, 0),
                .sent_gaps = take(w.sent_gaps, 0),
                .sent_behind = take(w.sent_behind, 0)};
            ++n;
        }
    }
    return n;
}

// ------------------------------------------------------------ the first seconds after the anchor

namespace {

constexpr int64_t TIMELINE_STEP_NS = 100'000'000;  // a bucket per 100 ms

struct Bucket
{
    std::atomic<uint32_t> packets{0};
    std::atomic<uint32_t> late{0};
    std::atomic<int32_t> late_min_us{INT32_MAX};
    std::atomic<int32_t> late_max_us{INT32_MIN};
    std::atomic<uint32_t> drained{0};
};

__dtcm_data_section std::array<Bucket, APP_TIMELINE_BUCKETS> timeline{};
int64_t timeline_from_ns{-1};

[[nodiscard]] auto bucket_at(int64_t const uptime_ns) -> Bucket*
{
    if (timeline_from_ns < 0 || uptime_ns < timeline_from_ns) {
        return nullptr;
    }
    auto const index = static_cast<size_t>((uptime_ns - timeline_from_ns) / TIMELINE_STEP_NS);
    return index < timeline.size() ? &timeline.at(index) : nullptr;
}

void keep_range(Bucket& b, int32_t const late_us)
{
    b.late_min_us.store(std::min(b.late_min_us.load(std::memory_order_relaxed), late_us), std::memory_order_relaxed);
    b.late_max_us.store(std::max(b.late_max_us.load(std::memory_order_relaxed), late_us), std::memory_order_relaxed);
}

}  // namespace

namespace app {

void timeline_anchor(int64_t const /*uptime_ns*/)
{}

void timeline_packet(int64_t const uptime_ns, int64_t const late_ns, bool const too_late)
{
    Bucket* const b = bucket_at(uptime_ns);
    if (b == nullptr) {
        return;
    }
    bump(b->packets);
    bump(b->late, too_late ? 1U : 0U);
    keep_range(*b, static_cast<int32_t>(std::clamp<int64_t>(late_ns / 1000, INT32_MIN + 1, INT32_MAX - 1)));
}

void timeline_drained(int64_t const uptime_ns, uint32_t const frames)
{
    // The timeline starts at the first received stream frame: the inputs' start is what it watches.
    if (frames > 0 && timeline_from_ns < 0) {
        timeline_from_ns = uptime_ns;
    }
    if (Bucket* const b = bucket_at(uptime_ns)) {
        bump(b->drained, frames);
    }
}

}  // namespace app

extern "C" uint32_t app_timeline_take(app_timeline_bucket* const out, uint32_t const room)
{
    uint32_t n = 0;
    for (auto& b : timeline) {
        if (n >= room) {
            break;
        }
        out[n] = app_timeline_bucket{
            .packets = b.packets.load(),
            .late = b.late.load(),
            .late_min_us = b.late_min_us.load(),
            .late_max_us = b.late_max_us.load(),
            .drained = b.drained.load()};
        ++n;
    }
    return n;
}

// ------------------------------------------------------------ where a muted tone ends

namespace {

/// Channel 0 of one direction's AAF: whether it has carried sound since armed, and the
/// presentation time (the low 32 bits of gPTP time) of its first silent sample after that.
struct Cut
{
    std::atomic<bool> armed{false};
    bool sound{false};
    uint32_t quiet{0};
    uint32_t quiet_from{0};
    std::atomic<bool> cut{false};
    std::atomic<uint32_t> at{0};
    std::atomic<uint32_t> frames{0};
    std::atomic<int32_t> peak{0};
};

__dtcm_data_section Cut rx_cut;
__dtcm_data_section Cut tx_cut;

/// A sample above -80 dBFS of full scale (2^31).
constexpr int64_t LOUD = 214'748;
/// Quiet samples in a row that make a cut: 1 ms at 48 kHz, longer than any gap between a tone's
/// samples near a zero crossing.
constexpr uint32_t QUIET_RUN = 48;

/// Each frame's channel 0 of an AAF AVTPDU of int32 samples looked at, until the first silent one
/// after sound: its time is the AVTPDU's timestamp and the frame's place at 48 kHz.
void note_samples(Cut& c, std::span<uint8_t const> const pdu)
{
    uint32_t const channels = (quadlet_at(pdu, 16) >> 8U) & 0x3FFU;
    uint32_t const length = quadlet_at(pdu, 20) >> 16U;
    size_t const frames = channels == 0 ? 0 : length / (4U * channels);
    for (size_t f = 0; f < frames && 24 + (4 * f * channels) + 4 <= pdu.size(); ++f) {
        auto const sample = static_cast<int32_t>(quadlet_at(pdu, 24 + (4 * f * channels)));
        bool const loud = sample > LOUD || sample < -LOUD;
        c.peak.store(std::max(c.peak.load(std::memory_order_relaxed), sample), std::memory_order_relaxed);
        if (loud) {
            c.sound = true;
            c.quiet = 0;
            continue;
        }
        if (c.quiet++ == 0) {
            c.quiet_from = quadlet_at(pdu, AAF_TIMESTAMP_AT) + static_cast<uint32_t>((f * 125'000U) / 6U);
        }
        if (c.sound && c.quiet == QUIET_RUN) {
            c.at.store(c.quiet_from, std::memory_order_relaxed);
            c.cut.store(true, std::memory_order_release);
            return;
        }
    }
}

/// An AAF AVTPDU's samples looked at while @p c is armed and has seen no cut.
void watch_cut(Cut& c, std::span<uint8_t const> const octets)
{
    if (!c.armed.load(std::memory_order_acquire) || c.cut.load(std::memory_order_relaxed)) {
        return;
    }
    auto const pdu = avtpdu_of(octets);
    if (pdu.size() < 24 || pdu[0] != SUBTYPE_AAF) {
        return;
    }
    c.frames.store(c.frames.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
    note_samples(c, pdu);
}

}  // namespace

namespace app {

void watch_rx_cut(std::span<uint8_t const> const octets)
{
    watch_cut(rx_cut, octets);
}
void watch_tx_cut(std::span<uint8_t const> const octets)
{
    watch_cut(tx_cut, octets);
}

}  // namespace app

extern "C" void app_cut_take(app_cut* const out)
{
    *out = app_cut{
        .rx_cut = rx_cut.cut.load(std::memory_order_acquire),
        .tx_cut = tx_cut.cut.load(std::memory_order_acquire),
        .rx_at = rx_cut.at.load(std::memory_order_relaxed),
        .tx_at = tx_cut.at.load(std::memory_order_relaxed),
        .rx_frames = rx_cut.frames.load(std::memory_order_relaxed),
        .tx_frames = tx_cut.frames.load(std::memory_order_relaxed),
        .rx_peak = rx_cut.peak.load(std::memory_order_relaxed),
        .tx_peak = tx_cut.peak.load(std::memory_order_relaxed)};
}

namespace {

/// @p c's findings cleared.
void clear_cut(Cut& c)
{
    c.at.store(0, std::memory_order_relaxed);
    c.frames.store(0, std::memory_order_relaxed);
    c.peak.store(0, std::memory_order_relaxed);
    c.cut.store(false, std::memory_order_release);
}

}  // namespace

extern "C" void app_cut_arm(void)
{
    for (Cut* const c : {&rx_cut, &tx_cut}) {
        c->sound = false;
        c->quiet = 0;
        clear_cut(*c);
        c->armed.store(true, std::memory_order_release);  // last: the watcher starts from a clean slate
    }
}
