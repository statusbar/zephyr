// Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
// SPDX-License-Identifier: MIT

/// gPTP on the control thread: see gptp_control.hpp.

#include "gptp_control.hpp"

#include "alloc_guard.hpp"
#include "hist.hpp"
#include "own_loop.h"
#include "statusbar/ieee/ieee_protocols.hpp"
#include "statusbar/tsn/tsn_clock_identity.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cinttypes>
#include <cstdio>
#include <span>

#include <zephyr/kernel.h>

namespace own {

namespace {

using namespace statusbar;

constexpr int64_t NS_PER_SECOND = 1'000'000'000;
/// The rate is measured over at least this long.
constexpr int64_t CALIBRATE_NS = 2 * NS_PER_SECOND;
/// The made-again port starts this long after the clock was set: the loop
/// applies the rate and the step in two of its wakes.
constexpr std::chrono::milliseconds LIVE_AFTER{5};
/// A send's stamp is waited for this long, in steps of the second.
constexpr int64_t STAMP_WAIT_US = 5'000;
constexpr int64_t STAMP_STEP_US = 500;

struct GptpEthernetHeader
{
    ieee::Eui48 destination;
    ieee::Eui48 source;
    ieee::doublet_t ethertype;
};
static_assert(sizeof(GptpEthernetHeader) == 14, "an untagged Ethernet header");

/// What the shell reads: written by the owner's thread.
struct Shared
{
    std::atomic<bool> calibrated{false};
    /// gPTP steers the clock (or, with steering off, has calibrated it): the
    /// media may start once the clock has settled (avb_entity_start_gate.hpp).
    std::atomic<bool> live{false};
    std::atomic<double> base_rate{1.0};
    std::atomic<double> servo_ppm{0.0};
    std::atomic<bool> as_capable{false};
    std::atomic<bool> synchronized{false};
    std::atomic<uint64_t> grandmaster{0};
    std::atomic<int64_t> link_delay_ns{0};
    std::atomic<double> neighbor_rate_ratio{1.0};
    std::atomic<int64_t> last_offset_ns{0};
    std::atomic<uint32_t> frames{0};
    std::atomic<uint32_t> stamps_waited{0};
    std::atomic<uint32_t> stamps_missed{0};
    std::atomic<uint32_t> sends_refused{0};
    std::atomic<uint32_t> steps{0};
    std::atomic<uint32_t> offsets_count{0};
    std::atomic<int64_t> offsets_min{INT64_MAX};
    std::atomic<int64_t> offsets_max{INT64_MIN};
    std::atomic<int64_t> offsets_sum{0};
    Hist abs_offset{1000};
};
Shared shared;

/// The Sync anchors, for the bench: the local stamp, the grandmaster's time
/// and the PTP clock's rate of each; as many as the app keeps (own_loop.cmake).
std::array<app_gptp_anchor, OWN_LOOP_LOG_ENTRIES> anchors{};
std::atomic<uint32_t> anchors_written{0};

std::array<char, 640> report{};

template <typename T>
void count(std::atomic<T>& counter, T const by = 1)
{
    (void)counter.fetch_add(by, std::memory_order_relaxed);  // the old value is not wanted
}

void ask_clock(ClockCommand const& command)
{
    // The loop takes one a wake and this thread asks only a few a second:
    // a full queue means the loop stopped, and the next adjustment asks again.
    (void)loop_queues().clock.try_publish(command);
}

void raise_lower(int64_t const v)
{
    int64_t seen = shared.offsets_min.load(std::memory_order_relaxed);
    while (v < seen && !shared.offsets_min.compare_exchange_weak(seen, v, std::memory_order_relaxed)) {
    }
    seen = shared.offsets_max.load(std::memory_order_relaxed);
    while (v > seen && !shared.offsets_max.compare_exchange_weak(seen, v, std::memory_order_relaxed)) {
    }
}

void note_offset(int64_t const offset_ns)
{
    shared.last_offset_ns.store(offset_ns, std::memory_order_relaxed);
    count(shared.offsets_count);
    count(shared.offsets_sum, offset_ns);
    raise_lower(offset_ns);
    shared.abs_offset.add(offset_ns < 0 ? -offset_ns : offset_ns);
}

void note_peer(int64_t const delay_ns, double const ratio)
{
    shared.link_delay_ns.store(delay_ns, std::memory_order_relaxed);
    shared.neighbor_rate_ratio.store(ratio, std::memory_order_relaxed);
}

/// The LSE's totals when the loop took the last Sync: an anchor is that Sync's.
struct SyncLse
{
    uint64_t ticks{0};
    uint64_t cycles{0};
};
SyncLse sync_lse{};

void note_sync_lse(GptpFrame const& frame, std::span<uint8_t const> const payload)
{
    if (!payload.empty() && (payload[0] & 0x0FU) == gptp::MESSAGE_TYPE_SYNC) {
        sync_lse = SyncLse{.ticks = frame.lse_ticks, .cycles = frame.lse_cycles};
    }
}

void note_anchor(int64_t const local_ns, int64_t const master_ns)
{
    uint32_t const at = anchors_written.fetch_add(1, std::memory_order_relaxed);
    anchors[at % anchors.size()] = app_gptp_anchor{
        .local_ns = local_ns,
        .master_ns = master_ns,
        .rate = app_ptp_rate(),
        .lse_ticks = sync_lse.ticks,
        .lse_cycles = sync_lse.cycles};
}

[[nodiscard]] auto find_stamp(uint32_t const tag) -> std::optional<gptp::TxResult>
{
    while (auto const stamp = loop_queues().stamps.try_consume()) {
        if ((stamp->tag & TAG_BITS) == tag) {
            return gptp::TxResult{.ok = stamp->ok, .tx_timestamp_ns = stamp->stamp_ns};
        }
    }
    return std::nullopt;
}

[[nodiscard]] auto wait_stamp(uint32_t const tag) -> gptp::TxResult
{
    count(shared.stamps_waited);
    for (int64_t waited = 0; waited < STAMP_WAIT_US; waited += STAMP_STEP_US) {
        if (auto const found = find_stamp(tag)) {
            return *found;
        }
        (void)k_sem_take(&loop_queues().stamp_wake, K_USEC(STAMP_STEP_US));  // a time-out only means look again
    }
    count(shared.stamps_missed);
    return gptp::TxResult{};
}

}  // namespace

auto PortRoom::do_allocate(size_t const bytes, size_t const alignment) -> void*
{
    if (taken_ || bytes > BYTES || alignment > alignof(std::max_align_t)) {
        printk("gPTP port room: %zu bytes asked for, %zu held, %s\n", bytes, BYTES, taken_ ? "taken" : "free");
        alloc_guard_trip("the gPTP port's room", bytes, __builtin_return_address(0));
        k_panic();
    }
    taken_ = true;
    return bytes_.data();
}

GptpControl::GptpControl(GptpSettings const& settings)
    : settings_{settings}
{}

auto GptpControl::config() const -> gptp::GptpConfig
{
    auto config = gptp::GptpConfig::standard_defaults();
    config.local_clock_identity = tsn::ClockIdentity::from_eui48(settings_.address);
    config.servo_ppm_limit = settings_.servo_ppm_limit;
    // The driver corrects the stamps for the PHY's latency already.
    config.phy_delay_100m = config.phy_delay_10m = gptp::PhyDelay{};
    return config;
}

auto GptpControl::observer() -> gptp::Observer
{
    gptp::Observer o{};
    o.on_sync_update = [](int64_t const offset_ns, double /*rate_ratio*/) { note_offset(offset_ns); };
    o.on_peer_delay_update = [](int64_t const delay_ns, double const ratio) { note_peer(delay_ns, ratio); };
    o.on_as_capable_change = [](bool const capable) { shared.as_capable.store(capable, std::memory_order_relaxed); };
    o.on_sync_state_change = [](bool const synced) { shared.synchronized.store(synced, std::memory_order_relaxed); };
    o.on_anchor_update = [this](int64_t const local, int64_t /*app*/, int64_t const master, double /*r*/) {
        calibrate(local, master);
    };
    return o;
}

void GptpControl::start_port(sm::TimePoint const now)
{
    port_.emplace(config(), clock_ops(), &port_room_);
    (void)port_->subscribe(observer());  // the port lives as long as this, so the subscription is never ended
    port_->start(now, true);
}

void GptpControl::start(sm::TimePoint const now)
{
    start_port(now);
}

void GptpControl::take(GptpFrame const& frame, sm::TimePoint const now)
{
    count(shared.frames);
    // Read where the loop put it; the block goes back when this returns.
    auto const block = statusbar::mem::PoolBlock::adopt(control_pools(), frame.block);
    auto const payload = std::span<uint8_t const>{block.bytes()}.first(std::min<size_t>(frame.length, block.bytes().size()));
    note_sync_lse(frame, payload);
    if (port_) {
        port_->receive_frame(payload, frame.stamped ? frame.stamp_ns : 0, now);
    }
}

void GptpControl::tick(sm::TimePoint const now)
{
    go_live_when_due(now);
    if (port_) {
        port_->tick(now);
    }
    note_port();
}

auto GptpControl::next_deadline() const noexcept -> sm::TimePoint
{
    auto const port = port_ ? port_->next_deadline() : sm::TimePoint::max();
    return live_at_ ? std::min(port, *live_at_) : port;
}

// ------------------------------------------------------------ the clock

void GptpControl::calibrate(int64_t const local_ns, int64_t const master_ns)
{
    note_anchor(local_ns, master_ns);
    if (!calibration_.first_local) {
        calibration_.first_local = local_ns;
        calibration_.first_master = master_ns;
        return;
    }
    if (!calibration_.done && local_ns - *calibration_.first_local >= CALIBRATE_NS) {
        set_clock(local_ns, master_ns);
    }
}

void GptpControl::set_clock(int64_t const local_ns, int64_t const master_ns)
{
    // Integer differences first: an epoch count never goes to a double.
    double const ratio =
        static_cast<double>(master_ns - calibration_.first_master) / static_cast<double>(local_ns - *calibration_.first_local);
    shared.base_rate.store(ratio, std::memory_order_relaxed);
    ask_clock(ClockCommand{.step = false, .step_ns = 0, .rate_less_1 = ratio - 1.0});
    ask_clock(ClockCommand{.step = true, .step_ns = master_ns - local_ns, .rate_less_1 = ratio - 1.0});
    shared.calibrated.store(true, std::memory_order_relaxed);
    calibration_.done = true;
}

void GptpControl::go_live_when_due(sm::TimePoint const now)
{
    if (!settings_.steer) {
        shared.live.store(calibration_.done, std::memory_order_relaxed);
        return;
    }
    if (live_ || !calibration_.done) {
        return;
    }
    if (!live_at_) {
        // Not inside a callback of the port's: tick() is the owner's.
        port_.reset();
        live_at_ = now + LIVE_AFTER;
    } else if (now >= *live_at_) {
        live_ = true;
        live_at_.reset();
        start_port(now);
        shared.live.store(true, std::memory_order_relaxed);
    }
}

void GptpControl::note_port()
{
    if (!port_) {
        return;
    }
    shared.servo_ppm.store(port_->current_ppm(), std::memory_order_relaxed);
    shared.grandmaster.store(static_cast<uint64_t>(port_->grandmaster_identity()), std::memory_order_relaxed);
}

auto GptpControl::clock_ops() -> gptp::GptpClockOps
{
    return gptp::GptpClockOps{
        .get_local_time_ns = [] { return app_ptp_now_ns(); },
        .send_frame = [this](std::span<uint8_t const> const payload) { return send(payload); },
        .adjust_phase_ns = [this](int64_t const ns) { step_if_live(ns); },
        .adjust_frequency_ppb = [this](double const ppb) { slew_if_live(ppb); },
        .get_link_speed = [] { return gptp::LinkSpeedMbps::Mbps100; }};
}

void GptpControl::step_if_live(int64_t const ns) const
{
    if (live_) {
        count(shared.steps);
        ask_clock(ClockCommand{.step = true, .step_ns = ns, .rate_less_1 = 0.0});
    }
}

void GptpControl::slew_if_live(double const ppb) const
{
    double const rate = shared.base_rate.load(std::memory_order_relaxed) * (1.0 + (ppb * 1e-9));
    if (live_) {
        ask_clock(ClockCommand{.step = false, .step_ns = 0, .rate_less_1 = rate - 1.0});
    }
}

// ------------------------------------------------------------ sending

auto GptpControl::frame_of(std::span<uint8_t const> const payload) const -> statusbar::mem::PoolBlock
{
    GptpEthernetHeader const header{
        .destination = ieee::protocols::GPTP_MULTICAST_MAC, .source = settings_.address, .ethertype = gptp::GPTP_ETHERTYPE};
    auto block = statusbar::mem::PoolBlock::allocate(control_pools(), sizeof(header) + payload.size());
    if (block) {
        auto const octets = block.bytes();
        std::ranges::copy(std::bit_cast<std::array<uint8_t, sizeof(header)>>(header), octets.begin());
        std::ranges::copy(payload, octets.begin() + sizeof(header));
    }
    return block;
}

auto GptpControl::send(std::span<uint8_t const> const payload) -> gptp::TxResult
{
    bool const event = !payload.empty() && (payload[0] & 0x0FU) < gptp::MESSAGE_TYPE_FOLLOW_UP;
    auto const length = static_cast<uint16_t>(sizeof(GptpEthernetHeader) + payload.size());
    tag_ = (tag_ + 1) & TAG_BITS;
    uint32_t const tag = tag_;
    if (!queue_control_out(frame_of(payload), length, event, tag)) {
        count(shared.sends_refused);
        return gptp::TxResult{};
    }
    return event ? wait_stamp(tag) : gptp::TxResult{.ok = true, .tx_timestamp_ns = 0};
}

// ------------------------------------------------------------ the entity's facts

auto GptpControl::facts() const -> GptpFacts
{
    if (!port_) {
        return GptpFacts{};
    }
    bool const followed = port_->is_synchronized() && port_->grandmaster_info().has_value();
    return GptpFacts{
        .grandmaster = followed ? port_->grandmaster_info() : std::nullopt,
        .mean_link_delay_ns = port_->mean_link_delay_ns(),
        .as_capable = port_->as_capable()};
}

auto gptp_live() -> bool
{
    return shared.live.load(std::memory_order_relaxed);
}

}  // namespace own

extern "C" auto app_gptp_report() -> char const*
{
    auto const& s = own::shared;
    (void)std::snprintf(
        own::report.data(),
        own::report.size(),
        "calibrated %s, base rate %.9f, servo %.3f ppm\n"
        "asCapable %s, synchronized %s, grandmaster %016" PRIx64 "\n"
        "link delay %" PRId64 " ns, neighbor rate ratio %.9f, last offset %" PRId64 " ns\n"
        "frames %u, stamps waited %u missed %u, sends refused %u, steps %u",
        s.calibrated ? "yes" : "no",
        s.base_rate.load(),
        s.servo_ppm.load(),
        s.as_capable ? "yes" : "no",
        s.synchronized ? "yes" : "no",
        s.grandmaster.load(),
        s.link_delay_ns.load(),
        s.neighbor_rate_ratio.load(),
        s.last_offset_ns.load(),
        s.frames.load(),
        s.stamps_waited.load(),
        s.stamps_missed.load(),
        s.sends_refused.load(),
        s.steps.load());  // a longer report is cut, which the shell shows as it is
    return own::report.data();
}

extern "C" void app_gptp_offsets_take(app_gptp_offsets* const out)
{
    auto& s = own::shared;
    out->count = s.offsets_count.exchange(0);
    out->sum_ns = s.offsets_sum.exchange(0);
    out->min_ns = s.offsets_min.exchange(INT64_MAX);
    out->max_ns = s.offsets_max.exchange(INT64_MIN);
    s.abs_offset.take(out->abs_offset);
}

extern "C" auto app_gptp_anchor_at(uint32_t const index, app_gptp_anchor* const out) -> bool
{
    uint32_t const written = own::anchors_written.load();
    if (index >= written || written - index > own::anchors.size()) {
        return false;
    }
    *out = own::anchors[index % own::anchors.size()];
    return true;
}

extern "C" auto app_gptp_anchors_written() -> uint32_t
{
    return own::anchors_written.load();
}
