// Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
// SPDX-License-Identifier: MIT

/// The talker on Zephyr's gPTP time: see app_talker.hpp. A first test of the
/// transmit path, started and stopped by hand.
///
/// Timing (launch_schedule.hpp): a kernel timer wakes the talker's thread
/// every 50 us of the system clock. That is an opportunity to transmit and
/// nothing more: the system clock's rate and its error do not set the
/// stream's rate. At each opportunity the thread reads gPTP time from the
/// MAC's PTP clock, which Zephyr's gPTP stack keeps on the grandmaster's
/// time, and sends the packet whose launch time has come. Launch times are
/// the multiples of 125 us of gPTP time, so a packet leaves at the first
/// opportunity at or after its launch time, 100 us and 150 us after the
/// one before it in turn. A packet's avtp_timestamp is its launch time
/// plus 2 ms, whichever opportunity sent it.
///
/// A send takes about as long as the timer's period, so the opportunity
/// after a packet's own comes while the thread is still in the driver, and
/// is taken as soon as the send returns. No packet is due at that one: the
/// next launch time is 75 us or more after the opportunity that sent.
///
/// Sending: one net_pkt is allocated when the talker is prepared and used
/// for every frame. The frame is copied into it and it goes to the Ethernet
/// driver's send function with the interface's transmit lock held, as the
/// stack holds it around every frame. The STM32 driver copies the frame to
/// its DMA buffer and returns when the MAC has sent it, so the thread sleeps
/// for the frame's time on the wire. Nothing on this path allocates or
/// prints.
///
/// The stream's state belongs to the talker's thread alone. Another thread
/// asks for a start, a stop or the counters by setting a bit and waking it.

#include "aaf_tone_frame.hpp"
#include "app_talker.hpp"
#include "launch_schedule.hpp"
#include "statusbar/ieee/ieee.hpp"
#include "statusbar/tsn/tsn_stream_id.hpp"
#include "talker_control.h"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>

#include <zephyr/drivers/ptp_clock.h>
#include <zephyr/kernel.h>
#include <zephyr/net/ethernet.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/net_ip.h>
#include <zephyr/net/net_pkt.h>
#include <zephyr/net/ptp_time.h>

namespace {

using namespace statusbar;
using ieee::Eui48;

/// Class A: 8000 packets in a second of gPTP time.
constexpr int64_t LAUNCH_INTERVAL_NS = 125'000;
/// The timer's period, in the system clock's microseconds.
constexpr int OPPORTUNITY_US = 50;
/// A packet found this long after its launch time, in gPTP time, is not
/// sent: two periods of the timer. A launch time that falls just after an
/// opportunity is seen one period later, so the budget for a wake that
/// comes late is this limit less one period, about 50 us.
constexpr int64_t LATE_LIMIT_NS = 100'000;
constexpr int64_t PRESENTATION_OFFSET_NS = 2'000'000;

// K_USEC() rounds up to whole ticks of the kernel: a tick the period is no
// multiple of would stretch it without a word.
static_assert(
    int64_t{CONFIG_SYS_CLOCK_TICKS_PER_SEC} * OPPORTUNITY_US % 1'000'000 == 0,
    "the timer's period must be whole ticks: see CONFIG_SYS_CLOCK_TICKS_PER_SEC in gptp-zephyr.conf");

constexpr uint32_t COMMAND_START = 1U << 0;
constexpr uint32_t COMMAND_STOP = 1U << 1;
constexpr uint32_t COMMAND_STATS = 1U << 2;

/// How long a thread that asked waits for the talker's thread to answer.
constexpr int ANSWER_TIMEOUT_MS = 200;

K_SEM_DEFINE(wake, 0, 1);
K_SEM_DEFINE(answered, 0, 1);
K_THREAD_STACK_DEFINE(talker_stack, 2048);
k_thread talker_thread;
std::atomic<uint32_t> commands{0};
std::atomic<bool> running_now{false};

void on_timer(k_timer* /*timer*/)
{
    k_sem_give(&wake);
}
K_TIMER_DEFINE(opportunity_timer, on_timer, nullptr);

/// The stream's addresses: none until MAAP has defended one.
struct StreamAddresses
{
    Eui48 destination{};
    Eui48 source{};
    bool known{false};
};

/// What the entity's thread hands over, for the next start.
struct Addresses
{
    k_spinlock lock{};
    StreamAddresses value{};
};
Addresses addresses;

struct Talker
{
    app::AafToneFrame frame{};
    app::LaunchSchedule schedule{LAUNCH_INTERVAL_NS, LATE_LIMIT_NS};
    app_talker_stats stats{};
    app_talker_stats taken{};
    net_if* iface{nullptr};
    device const* clock{nullptr};
    net_pkt* packet{nullptr};
    bool running{false};
};
Talker talker;

[[nodiscard]] auto fresh_stats(bool const running) -> app_talker_stats
{
    app_talker_stats stats{};
    stats.running = running;
    stats.late_ns.min = UINT32_MAX;
    stats.fill_cycles.min = UINT32_MAX;
    stats.send_cycles.min = UINT32_MAX;
    return stats;
}

void add(app_talker_spread& spread, uint32_t const value)
{
    spread.min = std::min(spread.min, value);
    spread.max = std::max(spread.max, value);
    spread.sum += value;
}

/// gPTP time now, from the MAC's PTP clock.
[[nodiscard]] auto gptp_now_ns(Talker const& t) -> int64_t
{
    net_ptp_time time{};
    (void)ptp_clock_get(t.clock, &time);  // the STM32 clock's read cannot fail; a zero would count as a step
    return static_cast<int64_t>(time.second) * 1'000'000'000 + time.nanosecond;
}

/// The packet to the driver, which returns when the frame has left the MAC.
[[nodiscard]] auto driver_send(Talker& t) -> int
{
    device const* const dev = net_if_get_device(t.iface);
    auto const* const api = static_cast<ethernet_api const*>(dev->api);
    net_if_tx_lock(t.iface);
    int const result = api->send(dev, t.packet);
    net_if_tx_unlock(t.iface);
    return result;
}

/// The frame copied over the one packet's data, and sent.
[[nodiscard]] auto transmit(Talker& t) -> int
{
    auto const bytes = t.frame.bytes();
    net_pkt_cursor_init(t.packet);
    if (net_pkt_write(t.packet, bytes.data(), bytes.size()) < 0) {
        return -ENOBUFS;
    }
    net_pkt_cursor_init(t.packet);
    return driver_send(t);
}

void note_launch(app_talker_stats& stats, int64_t const launch_ns)
{
    if (stats.sent == 0) {
        stats.first_launch_ns = launch_ns;
    }
    stats.last_launch_ns = launch_ns;
}

void record_sent(app_talker_stats& stats, app::Launch const& launch, uint32_t const fill, uint32_t const send)
{
    size_t const step = static_cast<size_t>(launch.late_ns / APP_TALKER_LATE_STEP_NS);
    ++stats.sent;
    add(stats.late_ns, static_cast<uint32_t>(launch.late_ns));
    ++stats.late_counts[std::min<size_t>(step, APP_TALKER_LATE_COUNTS - 1)];
    add(stats.fill_cycles, fill);
    add(stats.send_cycles, send);
}

void send(Talker& t, app::Launch const& launch)
{
    uint32_t const begun = k_cycle_get_32();
    t.frame.fill(launch.slot, launch.launch_ns + PRESENTATION_OFFSET_NS);
    uint32_t const filled = k_cycle_get_32();
    if (transmit(t) != 0) {
        ++t.stats.send_errors;
        return;
    }
    note_launch(t.stats, launch.launch_ns);
    record_sent(t.stats, launch, filled - begun, k_cycle_get_32() - filled);
}

/// Periods of the timer that ended with the thread not yet awake for the
/// one before: @p expired is the timer's count since it was last asked.
void count_missed(app_talker_stats& stats, uint32_t const expired)
{
    if (expired > 1) {
        stats.missed_opportunities += expired - 1;
    }
}

/// Told the time, the schedule names the packet that is due, if one is.
void opportunity(Talker& t)
{
    ++t.stats.opportunities;
    count_missed(t.stats, k_timer_status_get(&opportunity_timer));
    auto const launch = t.schedule.due(gptp_now_ns(t));
    if (launch) {
        send(t, *launch);
    }
}

/// The addresses handed over, into the frame. False when there are none.
[[nodiscard]] auto take_addresses(Talker& t) -> bool
{
    k_spinlock_key_t const key = k_spin_lock(&addresses.lock);
    StreamAddresses const now = addresses.value;
    k_spin_unlock(&addresses.lock, key);
    t.frame.set_stream(now.destination, now.source, tsn::StreamId{now.source, 0});
    return now.known;
}

void start(Talker& t)
{
    if (t.running || !take_addresses(t)) {
        return;
    }
    t.schedule.start(gptp_now_ns(t));
    t.schedule.clear_counts();
    t.stats = fresh_stats(true);
    t.running = true;
    k_timer_start(&opportunity_timer, K_USEC(OPPORTUNITY_US), K_USEC(OPPORTUNITY_US));
}

void stop(Talker& t)
{
    k_timer_stop(&opportunity_timer);
    t.running = false;
    t.stats.running = false;
}

/// The counters for the thread that asked, and a clean set to count on.
void take_stats(Talker& t)
{
    t.stats.dropped = t.schedule.dropped();
    t.stats.dropped_late_max_ns = t.schedule.dropped_late_max_ns();
    t.stats.clock_steps = t.schedule.clock_steps();
    t.taken = t.stats;
    t.stats = fresh_stats(t.running);
    t.schedule.clear_counts();
}

void obey(Talker& t, uint32_t const asked)
{
    if ((asked & COMMAND_STOP) != 0) {
        stop(t);
    }
    if ((asked & COMMAND_START) != 0) {
        start(t);
    }
    if ((asked & COMMAND_STATS) != 0) {
        take_stats(t);
    }
}

void handle_commands(Talker& t)
{
    uint32_t const asked = commands.exchange(0);
    if (asked == 0) {
        return;
    }
    obey(t, asked);
    running_now.store(t.running);
    k_sem_give(&answered);
}

void run(void* const /*p1*/, void* const /*p2*/, void* const /*p3*/)
{
    for (;;) {
        (void)k_sem_take(&wake, K_FOREVER);  // waits for ever, so it never times out
        handle_commands(talker);
        if (talker.running) {
            opportunity(talker);
        }
    }
}

/// One packet with room for the frame. It is written once here so that its
/// buffers have their lengths; every later write goes over that data.
[[nodiscard]] auto make_packet(net_if* const iface, std::span<std::byte const> const bytes) -> net_pkt*
{
    net_pkt* const packet =
        net_pkt_alloc_with_buffer(iface, bytes.size(), NET_AF_UNSPEC, static_cast<net_ip_protocol>(0), K_MSEC(100));
    if (packet == nullptr) {
        return nullptr;
    }
    if (net_pkt_write(packet, bytes.data(), bytes.size()) < 0) {
        net_pkt_unref(packet);
        return nullptr;
    }
    net_pkt_set_overwrite(packet, true);
    return packet;
}

/// Above every other thread, and never for long: it sleeps in the driver
/// while a frame is sent and until the next opportunity.
void start_thread()
{
    k_tid_t const thread = k_thread_create(
        &talker_thread,
        talker_stack,
        K_THREAD_STACK_SIZEOF(talker_stack),
        run,
        nullptr,
        nullptr,
        nullptr,
        K_PRIO_COOP(0),
        0,
        K_NO_WAIT);
    (void)k_thread_name_set(thread, "talker");  // a name for the shell's thread list only
}

/// Once: the interface, its PTP clock, the packet and the thread. With no
/// PTP clock or no packet there is no thread, and a start is refused.
void prepare(Talker& t)
{
    if (t.packet != nullptr) {
        return;
    }
    t.iface = net_if_get_default();
    t.clock = net_eth_get_ptp_clock(t.iface);
    t.packet = t.clock != nullptr ? make_packet(t.iface, t.frame.bytes()) : nullptr;
    if (t.packet != nullptr) {
        start_thread();
    }
}

/// Ask the talker's thread for @p command and wait for it to be done.
[[nodiscard]] auto ask(uint32_t const command) -> bool
{
    commands.fetch_or(command);
    k_sem_give(&wake);
    return k_sem_take(&answered, K_MSEC(ANSWER_TIMEOUT_MS)) == 0;
}

}  // namespace

namespace app {

void talker_configure(Eui48 const& destination, Eui48 const& source)
{
    k_spinlock_key_t const key = k_spin_lock(&addresses.lock);
    addresses.value = StreamAddresses{.destination = destination, .source = source, .known = true};
    k_spin_unlock(&addresses.lock, key);
    prepare(talker);
}

}  // namespace app

extern "C" bool app_talker_start(void)
{
    return ask(COMMAND_START) && running_now.load();
}

extern "C" void app_talker_stop(void)
{
    (void)ask(COMMAND_STOP);  // a talker with no thread is stopped already
}

extern "C" bool app_talker_take_stats(app_talker_stats* const out)
{
    if (!ask(COMMAND_STATS)) {
        return false;
    }
    *out = talker.taken;
    return true;
}
