// Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
// SPDX-License-Identifier: MIT
#pragma once

/// gPTP on the control thread: avb's GptpSlavePort, given each gPTP frame
/// the loop takes with the MAC's receive stamp, sending through the loop,
/// and steering the MAC's PTP clock by asking the loop to step it or change
/// its rate. The thread that owns it calls take() for each frame and tick()
/// at next_deadline() or sooner; nothing here makes a thread.
///
/// Pdelay_Req is answered by the loop itself (pdelay_answer.hpp), from the
/// start: until it is, the grandmaster does not count the link as
/// asCapable and sends no Sync. The port's clock adjustments are not
/// applied at first. The board's reference clock
/// is 0.6 % to 0.7 % off (docs/NUCLEO_H753ZI_CLOCK.md), far past any servo
/// limit, so the rate is measured once from two Sync anchors at least 2 s
/// apart, and the loop sets the clock's rate and steps it to the
/// grandmaster's time. Then the port is made again, its servo fresh, and
/// steers the clock from there.
///
/// An event message's send stamp (the port's own Pdelay_Req) is waited for,
/// at most 5 ms, as GptpClockOps allows. The owner's thread waits; the loop never does. The clock's time
/// registers are read here directly, which has no side effects.

#include "loop.hpp"
#include "statusbar/gptp/gptp_slave_port.hpp"
#include "statusbar/ieee/ieee_ethernet.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory_resource>
#include <optional>

namespace own {

/// The room the gPTP port's observer slots take: the port takes it when it
/// is made and gives it back when it goes, one port at a time, so the port
/// made again at go-live is made in the same bytes and nothing is
/// allocated after init (alloc_guard.hpp). A port that asks for more, or a
/// second port at once, trips the guard.
class PortRoom final : public std::pmr::memory_resource
{
  public:
    /// What the port's eight observer slots take, as the guard measured it.
    static constexpr size_t BYTES = 2'048;

  private:
    auto do_allocate(size_t bytes, size_t alignment) -> void* override;
    void do_deallocate(void* /*p*/, size_t /*bytes*/, size_t /*alignment*/) override { taken_ = false; }
    [[nodiscard]] auto do_is_equal(std::pmr::memory_resource const& other) const noexcept -> bool override
    {
        return this == &other;
    }

    alignas(std::max_align_t) std::array<std::byte, BYTES> bytes_{};
    bool taken_{false};
};

struct GptpSettings
{
    statusbar::ieee::Eui48 address{};
    /// The servo's frequency limit about the measured rate, in ppm.
    double servo_ppm_limit{250.0};
    /// False leaves the clock free after its rate is set: the bench's way to
    /// see the oscillator alone.
    bool steer{true};
};

/// What the port says now, for an entity to tell its controllers.
struct GptpFacts
{
    /// The grandmaster the port follows: none unless synchronized to it.
    std::optional<statusbar::gptp::GrandmasterInfo> grandmaster;
    int64_t mean_link_delay_ns{0};
    bool as_capable{false};
};

class GptpControl
{
  public:
    explicit GptpControl(GptpSettings const& settings);

    void start(statusbar::sm::TimePoint now);
    /// @p frame to the port; its block is adopted and given back here, so
    /// every frame taken from gptp_in comes here.
    void take(GptpFrame const& frame, statusbar::sm::TimePoint now);
    void tick(statusbar::sm::TimePoint now);
    [[nodiscard]] auto next_deadline() const noexcept -> statusbar::sm::TimePoint;

    [[nodiscard]] auto facts() const -> GptpFacts;

  private:
    struct Calibration
    {
        std::optional<int64_t> first_local;
        int64_t first_master{0};
        bool done{false};
    };

    void start_port(statusbar::sm::TimePoint now);
    [[nodiscard]] auto config() const -> statusbar::gptp::GptpConfig;
    [[nodiscard]] auto clock_ops() -> statusbar::gptp::GptpClockOps;
    [[nodiscard]] auto observer() -> statusbar::gptp::Observer;
    void calibrate(int64_t local_ns, int64_t master_ns);
    void set_clock(int64_t local_ns, int64_t master_ns);
    void go_live_when_due(statusbar::sm::TimePoint now);
    void note_port();
    void step_if_live(int64_t ns) const;
    void slew_if_live(double ppb) const;
    [[nodiscard]] auto send(std::span<uint8_t const> payload) -> statusbar::gptp::TxResult;
    /// @p payload behind gPTP's Ethernet header, in a block of the control
    /// pools; empty when none is free.
    [[nodiscard]] auto frame_of(std::span<uint8_t const> payload) const -> statusbar::mem::PoolBlock;

    GptpSettings settings_;
    uint32_t tag_{0};
    bool live_{false};
    std::optional<statusbar::sm::TimePoint> live_at_;
    Calibration calibration_{};
    /// Declared before the port, which holds its room until it goes.
    PortRoom port_room_;
    std::optional<statusbar::gptp::GptpSlavePort> port_;
};

/// Whether gPTP has gone live: it steers the clock (or, with steering off,
/// has calibrated it). Any thread.
[[nodiscard]] auto gptp_live() -> bool;

}  // namespace own
