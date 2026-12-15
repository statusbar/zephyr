// Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
// SPDX-License-Identifier: MIT

/// Pdelay_Req answered on the loop: see pdelay_answer.hpp.

#include "pdelay_answer.hpp"

#include "hist.hpp"
#include "own_loop.h"
#include "probe.hpp"
#include "statusbar/buffer/span_utils.hpp"
#include "statusbar/gptp/gptp_config.hpp"
#include "statusbar/gptp/gptp_messages.hpp"
#include "statusbar/ieee/ieee_protocols.hpp"

#include <array>
#include <atomic>
#include <bit>
#include <optional>
#include <span>

namespace own {

namespace {

using namespace statusbar;

constexpr size_t ETHERNET_HEADER = 14;
constexpr int64_t NS_PER_SECOND = 1'000'000'000;
/// An answer whose send stamp has not come this long after the Req was
/// taken, by the kernel's uptime, is given up, and the clock is free again.
constexpr int64_t STAMP_LIMIT_NS = 1'000'000;
constexpr size_t ANSWER_OCTETS = ETHERNET_HEADER + gptp::PdelayRespMessage::LENGTH;
static_assert(gptp::PdelayRespFollowUpMessage::LENGTH == gptp::PdelayRespMessage::LENGTH, "one frame size for both");

struct EthernetHeader
{
    ieee::Eui48 destination;
    ieee::Eui48 source;
    ieee::doublet_t ethertype;
};
static_assert(sizeof(EthernetHeader) == ETHERNET_HEADER, "an untagged Ethernet header");

struct ClockChange
{
    int64_t at_ns{INT64_MIN};
    double rate_ratio{1.0};
    int64_t step_ns{0};
};

/// The answer in hand: one at a time, as a peer asks once a second.
struct Answer
{
    bool waiting{false};
    bool follow_up_due{false};
    uint16_t sequence{0};
    gptp::SourcePortIdentity requester{};
    int64_t t2_ns{0};
    int64_t t3_ns{0};
    int64_t taken_uptime_ns{0};
    /// A clock change that landed after t2, before the Req was taken.
    std::optional<ClockChange> inside;
};

struct Stats
{
    std::atomic<uint32_t> answers{0};
    std::atomic<uint32_t> refused{0};
    std::atomic<uint32_t> no_stamp{0};
    std::atomic<uint32_t> given_up{0};
    std::atomic<uint32_t> corrected{0};
    std::atomic<uint32_t> overtaken{0};
    Hist turnaround{1000};
};

Answer answer;
ClockChange last_change;
Stats stats;

void count(std::atomic<uint32_t>& counter)
{
    (void)counter.fetch_add(1, std::memory_order_relaxed);  // the old value is not wanted
}

[[nodiscard]] auto timestamp_of(int64_t const ns) -> gptp::Timestamp
{
    return gptp::Timestamp{static_cast<uint64_t>(ns / NS_PER_SECOND), static_cast<uint32_t>(ns % NS_PER_SECOND)};
}

[[nodiscard]] auto pdelay_req_of(std::span<uint8_t const> const payload) -> std::optional<gptp::PdelayReqMessage>
{
    if (payload.size() < gptp::PdelayReqMessage::LENGTH) {
        return std::nullopt;
    }
    gptp::PdelayReqMessage req{};
    span_load(req, payload);
    bool const ours = req.header.is_valid() && req.header.is_pdelay_req() && req.header.domain_number.get() == 0;
    return ours ? std::optional{req} : std::nullopt;
}

/// The gPTP port's number, as its config has it (gptp_control.cpp).
uint16_t const PORT_NUMBER = gptp::GptpConfig::standard_defaults().local_port_number;

[[nodiscard]] auto port_of(h7::Mac const& mac) -> gptp::SourcePortIdentity
{
    return gptp::SourcePortIdentity{tsn::ClockIdentity::from_eui48(mac.address()), PORT_NUMBER};
}

/// The header of a Pdelay_Resp or its Follow_Up, as the gPTP port fills it.
void fill_header(gptp::MessageHeader& header, h7::Mac const& mac)
{
    header.source_port_identity = port_of(mac);
    header.log_message_interval = 0x7F;  // 802.1AS: not a periodic message
}

template <typename Message>
[[nodiscard]] auto frame_of(h7::Mac const& mac, Message const& message) -> std::array<uint8_t, ANSWER_OCTETS>
{
    EthernetHeader const header{
        .destination = ieee::protocols::GPTP_MULTICAST_MAC, .source = mac.address(), .ethertype = gptp::GPTP_ETHERTYPE};
    std::array<uint8_t, ANSWER_OCTETS> frame{};
    span_store(std::span{frame}.first(ETHERNET_HEADER), header);
    span_store(std::span{frame}.subspan(ETHERNET_HEADER), message);
    return frame;
}

void set_request(gptp::PdelayRespMessage& resp, gptp::PdelayReqMessage const& req, int64_t const t2_ns)
{
    resp.request_receipt_timestamp = timestamp_of(t2_ns);
    resp.requesting_port_identity = req.header.source_port_identity;
}

[[nodiscard]] auto resp_of(h7::Mac const& mac, gptp::PdelayReqMessage const& req, int64_t const t2_ns) -> gptp::PdelayRespMessage
{
    gptp::PdelayRespMessage resp{};
    resp.init(req.header.sequence_id.get());
    resp.header.flags.set_flag(0x0200);  // twoStep: t3 follows
    fill_header(resp.header, mac);
    set_request(resp, req, t2_ns);
    return resp;
}

[[nodiscard]] auto follow_up_of(h7::Mac const& mac) -> gptp::PdelayRespFollowUpMessage
{
    gptp::PdelayRespFollowUpMessage fup{};
    fup.init(answer.sequence);
    fill_header(fup.header, mac);
    fup.response_origin_timestamp = timestamp_of(answer.t3_ns);
    fup.requesting_port_identity = answer.requester;
    return fup;
}

/// t3 as it would read had the clock not changed after t2.
[[nodiscard]] auto corrected_t3(int64_t const t3_ns) -> int64_t
{
    if (!answer.inside) {
        return t3_ns;
    }
    count(stats.corrected);
    auto const& c = *answer.inside;
    auto const before = static_cast<double>(c.at_ns - answer.t2_ns);  // a short span: microseconds
    return t3_ns - c.step_ns + static_cast<int64_t>(before * (c.rate_ratio - 1.0));
}

void begin_answer(gptp::PdelayReqMessage const& req, int64_t const t2_ns, int64_t const uptime_ns)
{
    if (answer.waiting || answer.follow_up_due) {
        count(stats.overtaken);
    }
    answer = Answer{
        .waiting = true,
        .sequence = req.header.sequence_id.get(),
        .requester = req.header.source_port_identity,
        .t2_ns = t2_ns,
        .taken_uptime_ns = uptime_ns};
    // After t2 when the clock read later than t2 just before the change: a
    // step back leaves at_ns itself below t2.
    if (last_change.at_ns - last_change.step_ns > t2_ns) {
        answer.inside = last_change;
    }
}

/// The answer's own time on the loop (probe.hpp).
OWN_PROBE_PLACE own::Probe answer_probe{"pdelay answer", 48, own::ProbeOn::always};

void send_resp(h7::Mac& mac, gptp::PdelayReqMessage const& req, int64_t const t2_ns)
{
    own::ProbeScope const scope{answer_probe};
    auto const octets = frame_of(mac, resp_of(mac, req, t2_ns));
    bool const sent = mac.send(octets, PDELAY_RESP_TAG, true).has_value();
    answer.waiting = sent;
    count(sent ? stats.answers : stats.refused);
}

}  // namespace

auto pdelay_take(h7::Mac& mac, h7::ReceivedFrame const& frame, int64_t const uptime_ns) -> bool
{
    auto const req = pdelay_req_of(frame.octets.subspan(ETHERNET_HEADER));
    if (!req || !frame.stamp_ns) {
        return false;
    }
    begin_answer(*req, *frame.stamp_ns, uptime_ns);
    send_resp(mac, *req, *frame.stamp_ns);
    return true;
}

void pdelay_sent(h7::SentFrame const& sent)
{
    if (sent.tag != PDELAY_RESP_TAG || !answer.waiting) {
        return;
    }
    answer.waiting = false;
    if (!sent.stamp_ns) {
        count(stats.no_stamp);
        return;
    }
    answer.t3_ns = corrected_t3(*sent.stamp_ns);
    answer.follow_up_due = true;
    stats.turnaround.add(answer.t3_ns - answer.t2_ns);
}

void pdelay_follow_up(h7::Mac& mac)
{
    if (!answer.follow_up_due || mac.tx_room() == 0) {
        return;
    }
    answer.follow_up_due = !mac.send(frame_of(mac, follow_up_of(mac)), PDELAY_FOLLOW_UP_TAG, false).has_value();
}

auto pdelay_holds_clock(int64_t const uptime_ns) -> bool
{
    if (answer.waiting && uptime_ns - answer.taken_uptime_ns > STAMP_LIMIT_NS) {
        answer.waiting = false;
        count(stats.given_up);
    }
    return answer.waiting;
}

void pdelay_note_clock_change(int64_t const at_ns, double const rate_ratio, int64_t const step_ns)
{
    last_change = ClockChange{.at_ns = at_ns, .rate_ratio = rate_ratio, .step_ns = step_ns};
}

}  // namespace own

// ------------------------------------------------------------ the shell's

namespace {

[[nodiscard]] auto get(std::atomic<uint32_t> const& counter) -> uint32_t
{
    return counter.load(std::memory_order_relaxed);
}

void get_failures(app_pdelay_stats& out)
{
    auto const& s = own::stats;
    out.refused = get(s.refused);
    out.no_stamp = get(s.no_stamp);
    out.given_up = get(s.given_up);
    out.overtaken = get(s.overtaken);
}

}  // namespace

extern "C" void app_pdelay_take(app_pdelay_stats* const out, app_hist* const turnaround)
{
    out->answers = get(own::stats.answers);
    out->corrected = get(own::stats.corrected);
    get_failures(*out);
    own::stats.turnaround.take(*turnaround);
}
