// Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
// SPDX-License-Identifier: MIT

/// The control thread: see control.hpp.

#include "control.hpp"

#include "alloc_guard.hpp"
#include "entity_control.h"
#include "gptp_control.hpp"
#include "loop.hpp"
#include "media.hpp"
#include "probe.hpp"
#include "statusbar/avb_entity/avb_entity_interface_watch.hpp"
#include "statusbar/avb_entity/avb_entity_memory_map.hpp"
#include "statusbar/ieee/ieee_base.hpp"
#include "statusbar/itc/itc_stop_token.hpp"
#include "statusbar/nanoavb/nanoavb_memory_map.hpp"
#include "statusbar/net/net_ethernet_driver_port.hpp"
#include "statusbar/net/net_message_reactor.hpp"
#include "statusbar/net/net_owned_interface.hpp"
#include "statusbar/realtime/realtime_clock.hpp"

#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>

#include <zephyr/kernel.h>
#include <zephyr/sys/fdtable.h>
#include <zephyr/sys/printk.h>
#include <zephyr/zvfs/eventfd.h>

namespace {

using namespace statusbar;
using avb_entity::AvbEntityTones;
using Watch = avb_entity::InterfaceWatch<AvbEntityTones>;

/// The longest the reactor waits for a frame before the loop looks round.
constexpr int REACTOR_POLL_MS = 10;
/// How often Zephyr's gPTP stack is read and the entity told.
constexpr int64_t GPTP_PERIOD_NS = 250'000'000;
/// The LAN8742A is a 10/100 PHY, and the board links at 100 Mb/s.
constexpr uint32_t LINK_MBPS = 100;
/// How long the shell waits for a report.
constexpr int REPORT_TIMEOUT_MS = 2000;

[[nodiscard]] auto point(int64_t const now_ns) -> sm::TimePoint
{
    return sm::TimePoint{std::chrono::nanoseconds{now_ns}};
}

[[nodiscard]] auto steady(int64_t const now_ns) -> std::chrono::steady_clock::time_point
{
    return std::chrono::steady_clock::time_point{std::chrono::nanoseconds{now_ns}};
}

/// The reactor's clock: each reading told to the entity with the raw clock
/// read at the same moment, as the tools' entity_reactor_clock() does, so
/// nothing under the loop reads a clock. The real-time clock is told once.
[[nodiscard]] auto cycle_clock(AvbEntityTones& entity) -> net::ClockFn
{
    entity.tell_realtime(realtime::read_utc_ns());
    return [&entity]() -> int64_t {
        int64_t const now_ns = realtime::read_monotonic_ns();
        entity.tell_cycle_time(now_ns, net::rx_clock_now());
        return now_ns;
    };
}

[[nodiscard]] auto link_is_up() -> bool
{
    return own::loop_mac().link().up;
}

// --- gPTP, from the port on this thread ------------------------------------

/// The grandmaster the port follows, or none: this board is never a
/// grandmaster to report.
[[nodiscard]] auto grandmaster_of(own::GptpFacts const& facts) -> nanoavb::FollowedGrandmaster
{
    if (!facts.grandmaster) {
        return nanoavb::FollowedGrandmaster{};
    }
    auto const& gm = *facts.grandmaster;
    return nanoavb::FollowedGrandmaster{
        .identity = gm.identity,
        .domain_number = 0,
        .priority1 = gm.priority1,
        .priority2 = gm.priority2,
        .clock_quality = gm.clock_quality,
        .steps_removed = gm.steps_removed};
}

/// The port's link delay, filtered by the port, and asCapable. A negative
/// delay is told as zero, since GET_AVB_INFO's field is unsigned.
[[nodiscard]] auto link_of(own::GptpFacts const& facts) -> avb_entity::GptpLink
{
    uint32_t const delay = facts.mean_link_delay_ns > 0 ? static_cast<uint32_t>(facts.mean_link_delay_ns) : 0U;
    return avb_entity::GptpLink{.propagation_delay_ns = delay, .as_capable = facts.as_capable};
}

// --- The owned interface: the control frames' way in and out ---------------

/// The contexts' eventfds open now, and the most at once: what sizes
/// CONFIG_ZVFS_EVENTFD_MAX and CONFIG_ZVFS_OPEN_MAX (prj.conf).
struct SignalCount
{
    uint32_t open{0};
    uint32_t most{0};
};
SignalCount signals;

/// Each context's descriptor: an eventfd this thread raises and lowers.
[[nodiscard]] auto open_signal() -> StatusValue<int>
{
    int const fd = zvfs_eventfd(0, ZVFS_EFD_NONBLOCK);
    if (fd < 0) {
        return failure(std::errc::too_many_files_open);
    }
    ++signals.open;
    signals.most = std::max(signals.most, signals.open);
    return fd;
}

void close_signal(int const fd)
{
    if (zvfs_close(fd) == 0) {
        --signals.open;
    }
}

void lower_signal(int const fd)
{
    zvfs_eventfd_t value = 0;
    (void)zvfs_eventfd_read(fd, &value);  // nothing to read is already lowered
}

/// How full the queue of control frames from the loop was at most, counted
/// where this thread takes from it: what sizes it.
struct ControlInUse
{
    uint32_t taken{0};
    uint32_t most{0};
};
ControlInUse control_in;

/// A frame the kit built in a block of the control pools, handed to the
/// loop as it is; refused when the queue is full.
[[nodiscard]] auto send_control(mem::PoolBlock&& block, size_t const length) -> Status
{
    if (length > own::FRAME_OCTETS || !own::queue_control_out(std::move(block), static_cast<uint16_t>(length), false, 0)) {
        return failure(net::NetError::buffer_full);
    }
    return success();
}

void configure_owned_interface(ieee::Eui48 const& address)
{
    net::owned_interface().configure(net::OwnedInterfaceConfig{
        .address = address,
        .interface_index = 1,
        .frames = &own::control_pools(),
        .send = [](mem::PoolBlock&& block, size_t const length) { return send_control(std::move(block), length); },
        .open_signal = [] { return open_signal(); },
        .raise = [](int const fd) { (void)zvfs_eventfd_write(fd, 1); },  // a counter at its limit is raised already
        .lower = [](int const fd) { lower_signal(fd); },
        .close_signal = [](int const fd) { close_signal(fd); }});
}

// --- The bench's probes (probe.hpp) ----------------------------------------

/// The control thread's cycle in parts. Its times include whatever the loop,
/// which preempts it, did meanwhile. The reactor's poll is timed by the kinds
/// of frame the cycle handed it: one kind, several, or none (timers only).
OWN_PROBE_PLACE own::Probe take_probe{"ctl take from loop", 960, own::ProbeOn::always};
OWN_PROBE_PLACE own::Probe end_probe{"ctl end of cycle", 960, own::ProbeOn::always};
enum Kind : uint8_t
{
    KIND_ADP = 1,
    KIND_AECP = 2,
    KIND_ACMP = 4,
    KIND_MRP = 8,
    KIND_OTHER = 16,
};
OWN_PROBE_PLACE own::Probe poll_none{"ctl poll, timers only", 960, own::ProbeOn::always};
OWN_PROBE_PLACE own::Probe poll_adp{"ctl poll, ADP", 960, own::ProbeOn::always};
OWN_PROBE_PLACE own::Probe poll_aecp{"ctl poll, AECP", 960, own::ProbeOn::always};
OWN_PROBE_PLACE own::Probe poll_acmp{"ctl poll, ACMP", 960, own::ProbeOn::always};
OWN_PROBE_PLACE own::Probe poll_mrp{"ctl poll, MSRP/MVRP", 960, own::ProbeOn::always};
OWN_PROBE_PLACE own::Probe poll_other{"ctl poll, other", 960, own::ProbeOn::always};
OWN_PROBE_PLACE own::Probe poll_mixed{"ctl poll, several kinds", 960, own::ProbeOn::always};

constexpr uint16_t AVTP_ETHERTYPE = 0x22F0;
constexpr uint16_t MSRP_ETHERTYPE = 0x22EA;
constexpr uint16_t MVRP_ETHERTYPE = 0x88F5;
constexpr size_t SUBTYPE_AT = 14;

[[nodiscard]] auto avtp_kind(uint8_t const subtype) -> uint8_t
{
    switch (subtype) {
        case 0xFA:
            return KIND_ADP;
        case 0xFB:
            return KIND_AECP;
        case 0xFC:
            return KIND_ACMP;
        default:
            return KIND_OTHER;
    }
}

[[nodiscard]] auto kind_of(std::span<uint8_t const> const octets) -> uint8_t
{
    if (octets.size() <= SUBTYPE_AT) {
        return KIND_OTHER;
    }
    ieee::doublet_t ethertype{};
    (void)ieee::load_unchecked(octets.subspan(12, 2), &ethertype);  // the length was checked
    auto const type = static_cast<uint16_t>(ethertype);
    if (type == AVTP_ETHERTYPE) {
        return avtp_kind(octets[SUBTYPE_AT]);
    }
    return type == MSRP_ETHERTYPE || type == MVRP_ETHERTYPE ? KIND_MRP : KIND_OTHER;
}

[[nodiscard]] auto poll_probe_for(uint8_t const kinds) -> own::Probe&
{
    switch (kinds) {
        case 0:
            return poll_none;
        case KIND_ADP:
            return poll_adp;
        case KIND_AECP:
            return poll_aecp;
        case KIND_ACMP:
            return poll_acmp;
        case KIND_MRP:
            return poll_mrp;
        case KIND_OTHER:
            return poll_other;
        default:
            return poll_mixed;
    }
}

// --- The shell's reports ---------------------------------------------------

std::atomic<int> requested{-1};
K_SEM_DEFINE(answered, 0, 1);
/// The room every report is written in, reserved before the allocation guard is armed: a report
/// clears it and appends within its capacity, so no report allocates.
constexpr size_t REPORT_ROOM{4096};
std::string report_text;

/// @p out with @p text and a newline, if they fit in what @p out has reserved: a report longer than
/// its room is cut short rather than grown, which would allocate.
void append_within(std::string& out, std::string_view const text)
{
    if (out.size() + text.size() + 1 <= out.capacity()) {
        out.append(text).append("\n");
    }
}

/// @p out with a line of printf's @p format.
void line(std::string& out, char const* const format, ...)
{
    std::array<char, 200> text{};
    va_list args;
    va_start(args, format);
    (void)vsnprintf(text.data(), text.size(), format, args);  // a line longer than this is cut short
    va_end(args);
    append_within(out, text.data());
}

[[nodiscard]] auto id_text(uint64_t const id) -> std::array<char, 24>
{
    std::array<char, 24> text{};
    (void)snprintf(text.data(), text.size(), "%016llx", static_cast<unsigned long long>(id));  // always fits
    return text;
}

void gptp_lines(std::string& out)
{
    append_within(out, app_gptp_report());
}

void avb_info_lines(std::string& out, nanoavb::AvbInfo const& info)
{
    line(
        out,
        "GET_AVB_INFO: grandmaster %s, propagation delay %lu ns, flags 0x%02x",
        id_text(info.gptp_grandmaster_id.to_uint64()).data(),
        static_cast<unsigned long>(info.propagation_delay),
        info.flags);
}

void state_report(std::string& out, AvbEntityTones const& entity, uint64_t const cycles)
{
    std::string_view const state = entity.state_string();
    line(
        out,
        "entity %s: state %.*s, uptime %lld ms, reactor cycles %llu",
        id_text(entity.config().entity_id.to_uint64()).data(),
        static_cast<int>(state.size()),
        state.data(),
        static_cast<long long>(k_uptime_get()),
        static_cast<unsigned long long>(cycles));
    gptp_lines(out);
    avb_info_lines(out, entity.kit().host().avb_info(0));
}

void output_lines(std::string& out, AvbEntityTones& entity)
{
    for (auto const& slot : entity.kit().talker().slots_) {
        auto const* const counts = entity.kit().talker().tx_counters(slot.spec.index);
        uint32_t const changes = counts != nullptr ? counts->streaming_changes.load() : 0U;
        line(
            out,
            "output %u: sent %lu, tu %lu, starts %lu, stops %lu",
            slot.spec.index,
            static_cast<unsigned long>(counts != nullptr ? counts->pdus.load() : 0U),
            static_cast<unsigned long>(counts != nullptr ? counts->tu_pdus.load() : 0U),
            static_cast<unsigned long>(avb_entity::stream_starts(changes)),
            static_cast<unsigned long>(changes / 2U));
    }
}

void input_line(std::string& out, avb_entity::ListenerStreams const& listener, uint16_t const index)
{
    uint32_t valid = 0;
    std::array<uint32_t, 32> v{};
    if (!listener.fill_stream_input_counters(index, valid, v)) {
        return;
    }
    line(
        out,
        "input %u: frames %lu, locked %lu, unlocked %lu, seq mismatch %lu, reset %lu, uncertain %lu, "
        "unsupported %lu, late %lu, early %lu",
        index,
        static_cast<unsigned long>(v[11]),
        static_cast<unsigned long>(v[0]),
        static_cast<unsigned long>(v[1]),
        static_cast<unsigned long>(v[3]),
        static_cast<unsigned long>(v[4]),
        static_cast<unsigned long>(v[5]),
        static_cast<unsigned long>(v[8]),
        static_cast<unsigned long>(v[9]),
        static_cast<unsigned long>(v[10]));
}

void mix_input_lines(std::string& out, avb_entity::InputMix const& mix, size_t const input)
{
    auto const c = mix.counts(input);
    line(
        out,
        "input %u (stream %u): %s; blocks %llu, dropped %llu; frames written %llu, late %llu, too early %llu, raced %llu",
        static_cast<unsigned>(input),
        static_cast<unsigned>(mix.stream_index(input)),
        c.locked ? "locked" : "not locked",
        static_cast<unsigned long long>(c.blocks),
        static_cast<unsigned long long>(c.blocks_dropped),
        static_cast<unsigned long long>(c.frames_written),
        static_cast<unsigned long long>(c.frames_late),
        static_cast<unsigned long long>(c.frames_too_early),
        static_cast<unsigned long long>(c.frames_raced));
    line(
        out,
        "  lock losses %llu, blocks muted %llu, fill %lld to %lld frames ahead",
        static_cast<unsigned long long>(c.lock_losses),
        static_cast<unsigned long long>(c.blocks_muted),
        static_cast<long long>(c.fill_min),
        static_cast<long long>(c.fill_max));
}

void mix_report(std::string& out, AvbEntityTones const& entity)
{
    auto const& mix = entity.input_mix();
    line(
        out,
        "mix: %u inputs, delay %lld frames, lock bound %lld ns, clips %llu",
        static_cast<unsigned>(mix.inputs()),
        static_cast<long long>(mix.delay_frames()),
        static_cast<long long>(mix.lock_bound_ns()),
        static_cast<unsigned long long>(mix.clips()));
    for (size_t input = 0; input < mix.inputs(); ++input) {
        mix_input_lines(out, mix, input);
    }
}

void port_lines(std::string& out, AvbEntityTones& entity)
{
    auto const* const port = entity.kit().stream_port(0).port().as<net::EthernetDriverPort>();
    if (port == nullptr) {
        return;
    }
    auto const c = port->counters();
    line(
        out,
        "stream port: received %lu, sent %lu, tx drops %lu, late drops %llu",
        static_cast<unsigned long>(c.received),
        static_cast<unsigned long>(c.sent),
        static_cast<unsigned long>(c.tx_drops),
        static_cast<unsigned long long>(entity.kit().talker().late_drops()));
}

void streams_report(std::string& out, AvbEntityTones& entity)
{
    output_lines(out, entity);
    port_lines(out, entity);
    auto const* const listener = entity.listener_streams();
    for (auto const& spec : entity.listener_specs()) {
        if (listener != nullptr) {
            input_line(out, *listener, spec.index);
        }
    }
}

/// Whether `entity memory` prints the whole memory map (APP_MEMORY_REPORT in CMakeLists.txt).
constexpr bool MEMORY_MAP_REPORT = APP_MEMORY_REPORT != 0;

/// Blocks given back that were not taken (a second free: one freed while
/// the DMA still held it shows here when reclaim gives it back), not a
/// block's start, or of no class.
[[nodiscard]] auto blocks_given_back_wrongly(mem::Pools const& pools) -> unsigned
{
    auto wrongly = static_cast<unsigned>(pools.counters().foreign.load());
    for (mem::PoolClass const* const k : pools.classes()) {
        wrongly += static_cast<unsigned>(k->counters().double_frees.load() + k->counters().misplaced.load());
    }
    return wrongly;
}

/// Each class of the control frames' blocks: how many are in use, the most
/// in use at once, and how many were taken and spilled into it.
void frame_blocks_report(std::string& out)
{
    auto const& pools = own::control_pools();
    for (mem::PoolClass const* const k : pools.classes()) {
        line(
            out,
            "frame blocks of %zu: %zu in use, %zu at most of %zu; taken %u, spilled into %u",
            k->block_size(),
            k->in_use(),
            k->in_use_peak(),
            k->capacity(),
            static_cast<unsigned>(k->counters().allocations.load()),
            static_cast<unsigned>(k->counters().spills.load()));
    }
    line(
        out,
        "frame blocks: none free %u, given back wrongly %u",
        static_cast<unsigned>(pools.counters().failures.load()),
        blocks_given_back_wrongly(pools));
}

/// The control frames' way in and out: how full each queue, the owned
/// interface and each class of frame blocks were at most, and what they
/// dropped.
void control_path_report(std::string& out)
{
    line(
        out,
        "control queues: in %u at most of %zu, out %u at most of %zu",
        control_in.most,
        own::CONTROL_QUEUE,
        own::loop_queues().control_out_most,
        own::CONTROL_QUEUE);
    auto const& owned = net::owned_interface();
    auto const& c = owned.counters();
    line(
        out,
        "owned interface: frames %zu held, %zu at most of %zu; pool full %u, queue full %u, send refused %u",
        owned.frames_held(),
        owned.frames_peak(),
        net::OwnedInterface::POOL_FRAMES,
        c.pool_full,
        c.queue_full,
        c.send_refused);
    frame_blocks_report(out);
}

void memory_report(std::string& out, AvbEntityTones const& entity, app::Room const& room)
{
    if constexpr (MEMORY_MAP_REPORT) {
        // This one allocates: the map is made of strings and vectors. The allocation guard stops it.
        nanoavb::MemoryMap map;
        entity.map_memory(map);
        out += avb_entity::format_memory_map(
            map, avb_entity::MemoryMapFormat::text, "the tones entity on the NUCLEO-H753ZI", room.taken());
    }
    line(out, "room: %zu of %zu bytes taken, %zu of them given back", room.taken(), room.capacity(), room.given_back());
    line(out, "eventfds: %u open, %u at most", signals.open, signals.most);
    control_path_report(out);
}

// --- The loop --------------------------------------------------------------

/// The control thread waits here: the loop gives it when it queued a frame
/// or a gPTP frame, and the shell when it asks for a report.
K_SEM_DEFINE(doorbell, 0, 1);

[[nodiscard]] auto point_now() -> sm::TimePoint
{
    return point(realtime::read_monotonic_ns());
}

class ControlLoop
{
  public:
    ControlLoop(AvbEntityTones& entity, app::Room const& room, ieee::Eui48 const& address)
        : entity_{entity}
        , room_{room}
        , reactor_{stop_, cycle_clock(entity), 0}
        , gptp_{own::GptpSettings{.address = address, .servo_ppm_limit = APP_SERVO_PPM_LIMIT, .steer = true}}
    {}

    /// The entity started on the reactor, gPTP, the link and the watch set up.
    [[nodiscard]] auto start() -> bool
    {
        int64_t const now_ns = realtime::read_monotonic_ns();
        auto const started = entity_.start(reactor_, point(now_ns));
        if (!started) {
            printk("entity: it did not start: %s\n", started.error().message().c_str());
            return false;
        }
        gptp_.start(point(now_ns));
        begin(now_ns);
        return true;
    }

    [[noreturn]] void run()
    {
        for (;;) {
            cycle();
        }
    }

  private:
    void begin(int64_t const now_ns)
    {
        entity_.tell_link_speed(LINK_MBPS);
        link_up_ = link_is_up();
        if (link_up_) {
            entity_.on_link_up(point(now_ns));
        }
        watch_.emplace(entity_, steady(now_ns));
    }

    /// One cycle: wait for the doorbell or the next timer, hand on what the
    /// loop queued, then let the reactor serve the contexts that hold frames
    /// (their descriptors are raised already: poll does not wait).
    void cycle()
    {
        (void)k_sem_take(&doorbell, K_MSEC(wait_ms()));  // a time-out only means a timer may be due
        take_from_loop();
        poll();
        own::ProbeScope const scope{end_probe};
        int64_t const now_ns = realtime::read_monotonic_ns();
        end_cycle(now_ns);
    }

    void end_cycle(int64_t const now_ns)
    {
        entity_.end_cycle(now_ns);
        after_cycle(now_ns);
    }

    void poll()
    {
        own::ProbeScope const scope{poll_probe_for(kinds_)};
        (void)reactor_.poll_once(0);  // stops never
        kinds_ = 0;
    }

    [[nodiscard]] auto wait_ms() const -> int64_t
    {
        int64_t const now_ns = realtime::read_monotonic_ns();
        auto const gptp_ms = std::chrono::duration_cast<std::chrono::milliseconds>(gptp_.next_deadline() - point(now_ns)).count();
        return std::clamp<int64_t>(
            std::min<int64_t>(entity_.poll_timeout_ms(REACTOR_POLL_MS, now_ns), gptp_ms), 0, REACTOR_POLL_MS);
    }

    /// One frame taken from control_in: how full it was, and the count the
    /// loop reads to know how full it is.
    static void note_control_in_taken(own::LoopQueues& queues)
    {
        uint32_t const queued = queues.control_in_put.load(std::memory_order_acquire) - control_in.taken;
        control_in.most = std::max(control_in.most, queued);
        ++control_in.taken;
        queues.control_in_taken.store(control_in.taken, std::memory_order_release);
    }

    void take_from_loop()
    {
        own::ProbeScope const scope{take_probe};
        auto& queues = own::loop_queues();
        while (auto const frame = queues.control_in.try_consume()) {
            note_control_in_taken(queues);
            auto block = mem::PoolBlock::adopt(own::control_pools(), frame->block);
            size_t const length = std::min<size_t>(frame->length, block.bytes().size());
            kinds_ |= kind_of(std::span<uint8_t const>{block.bytes()}.first(length));
            (void)net::owned_interface().deliver(std::move(block), length);  // held where it is; what no context took is counted
        }
        while (auto const frame = queues.gptp_in.try_consume()) {
            gptp_.take(*frame, point_now());
        }
        gptp_.tick(point_now());
    }

    void after_cycle(int64_t const now_ns)
    {
        ++cycles_;
        follow_link(now_ns);
        follow_gptp(now_ns);
        watch_->cycle(steady(now_ns));
        serve_request();
    }

    void follow_link(int64_t const now_ns)
    {
        bool const up = link_is_up();
        if (up == link_up_) {
            return;
        }
        link_up_ = up;
        tell_link(up, now_ns);
    }

    void tell_link(bool const up, int64_t const now_ns)
    {
        if (!up) {
            entity_.on_link_down(point(now_ns));
            return;
        }
        entity_.tell_link_speed(LINK_MBPS);
        entity_.on_link_up(point(now_ns));
    }

    void follow_gptp(int64_t const now_ns)
    {
        if (now_ns - last_gptp_ns_ < GPTP_PERIOD_NS) {
            return;
        }
        last_gptp_ns_ = now_ns;
        auto const facts = gptp_.facts();
        entity_.kit().host().tell_gptp(0, now_ns, grandmaster_of(facts), link_of(facts), std::nullopt);
    }

    void serve_request()
    {
        int const what = requested.exchange(-1);
        if (what < 0) {
            return;
        }
        report_text.clear();  // keeps the room reserved at start
        report(report_text, what);
        k_sem_give(&answered);
    }

    void report(std::string& out, int const what)
    {
        switch (what) {
            case APP_REPORT_STATE:
                state_report(out, entity_, cycles_);
                break;
            case APP_REPORT_STREAMS:
                streams_report(out, entity_);
                break;
            case APP_REPORT_MIX:
                mix_report(out, entity_);
                break;
            default:
                memory_report(out, entity_, room_);
                break;
        }
    }

    AvbEntityTones& entity_;
    app::Room const& room_;
    itc::StopToken stop_{};
    net::MessageReactor reactor_;
    own::GptpControl gptp_;
    /// The kinds of frame this cycle handed the reactor (Kind).
    uint8_t kinds_{0};
    std::optional<Watch> watch_{};
    int64_t last_gptp_ns_{0};
    uint64_t cycles_{0};
    bool link_up_{false};
};

}  // namespace

namespace app {

void control_prepare(ieee::Eui48 const& address)
{
    configure_owned_interface(address);
}

void control_wake()
{
    k_sem_give(&doorbell);
}

/// Init is done: the entity has started and nothing more is made. The shell's reports get their room,
/// then nothing may allocate (alloc_guard.hpp), on either thread, before either has run its first pass.
void end_init()
{
    report_text.reserve(REPORT_ROOM);
    own::alloc_guard_arm();
    printk("alloc guard: armed before the loop's and the control thread's first pass\n");
}

void run_control(
    AvbEntityTones& entity, Room const& room, ieee::Eui48 const& address, sg14::inplace_function<void(), 16> start_loop)
{
    static ControlLoop loop{entity, room, address};
    if (!loop.start()) {
        return;
    }
    end_init();
    start_loop();
    loop.run();
}

}  // namespace app

extern "C" auto app_entity_report(app_report const what) -> char const*
{
    k_sem_reset(&answered);
    requested.store(static_cast<int>(what));
    k_sem_give(&doorbell);
    if (k_sem_take(&answered, K_MSEC(REPORT_TIMEOUT_MS)) != 0) {
        return nullptr;
    }
    return report_text.c_str();
}
