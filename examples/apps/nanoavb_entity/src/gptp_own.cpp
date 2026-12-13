// Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
// SPDX-License-Identifier: MIT

/// The statusbar gPTP slave port on a packet socket: see app_gptp.hpp.

#include "app_gptp.hpp"

#include "statusbar/gptp/gptp_slave_port.hpp"
#include "statusbar/net/net_rawnet.hpp"
#include "statusbar/realtime/realtime_clock.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <memory>
#include <span>

namespace {

using namespace statusbar;
using ieee::Eui48;
using ieee::Eui64;

[[nodiscard]] auto now_point(int64_t const now_ns) -> sm::TimePoint
{
    return sm::TimePoint{std::chrono::nanoseconds{now_ns}};
}

/// The gPTP slave port on its own context. With no hardware timestamps from
/// a socket it can send Pdelay_Req and follow Announce and Sync, but it
/// cannot measure the link delay.
class GptpPort final : public net::Pollable
{
  public:
    explicit GptpPort(gptp::GptpConfig const& config)
        : slave_{config, clock_ops()}
    {
        (void)context_.open("", gptp::GPTP_ETHERTYPE, &gptp::GPTP_MULTICAST_MAC);
        slave_.start(now_point(realtime::read_monotonic_ns()));
    }

    [[nodiscard]] auto fd() const noexcept -> int override { return context_.fd(); }

    void on_ready(int64_t const now_ns) override
    {
        Eui48 src{};
        while (auto const received = context_.recv(&src, nullptr, buffer_)) {
            slave_.receive_frame(std::span{buffer_}.first(static_cast<size_t>(*received)), 0, now_point(now_ns), now_ns);
        }
    }

    void tick(int64_t const now_ns) override { slave_.tick(now_point(now_ns)); }

    [[nodiscard]] auto finished() const noexcept -> bool override { return false; }

  private:
    /// Every operation the port requires. The local clock is not disciplined
    /// here (no PTP clock is driven), so the adjustments do nothing; the
    /// STM32H7's MAC and QEMU's LAN9118 both run at 100 Mb/s.
    [[nodiscard]] auto clock_ops() -> gptp::GptpClockOps
    {
        return gptp::GptpClockOps{
            .get_local_time_ns = [] { return realtime::read_monotonic_ns(); },
            .send_frame = [this](std::span<uint8_t const> frame) { return send(frame); },
            .adjust_phase_ns = [](int64_t) {},
            .adjust_frequency_ppb = [](double) {},
            .get_link_speed = [] { return gptp::LinkSpeedMbps::Mbps100; }};
    }

    [[nodiscard]] auto send(std::span<uint8_t const> const frame) -> gptp::TxResult
    {
        auto const sent = context_.send(&gptp::GPTP_MULTICAST_MAC, frame);
        return gptp::TxResult{.ok = sent.has_value(), .tx_timestamp_ns = 0};
    }

    net::RawnetContext context_{};
    std::array<uint8_t, 256> buffer_{};
    gptp::GptpSlavePort slave_;
};

[[nodiscard]] auto gptp_config(Eui64 const& entity_id) -> gptp::GptpConfig
{
    gptp::GptpConfig config{};
    config.local_clock_identity = tsn::ClockIdentity{entity_id.to_uint64()};
    return config;
}

}  // namespace

namespace app {

void add_gptp(
    net::MessageReactor& reactor,
    nanoavb::NanoAvbComponents& /*components*/,
    nanoavb::NanoAvbNetHandlers& /*handlers*/,
    Eui64 const& entity_id)
{
    reactor.add(std::make_unique<GptpPort>(gptp_config(entity_id)));
}

}  // namespace app
