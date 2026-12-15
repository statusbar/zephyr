// Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
// SPDX-License-Identifier: MIT
//
// statusbar `sm` compile-time state machine running on the NUCLEO-H753ZI under
// Zephyr. Mirrors the desktop sm_traffic_light example, but uses printk and an
// explicit TimePoint (no Clock::now()), and skips the DOT generation tooling.

#include "statusbar/sm/sm_core.hpp"

#include <cstdint>
#include <string_view>

#include <zephyr/kernel.h>

using namespace statusbar::sm;

namespace {

struct TrafficLightContext
{
    int cycle_count{0};
};

struct TrafficLightDef
{
    using Context = TrafficLightContext;

    enum class State : uint8_t
    {
        Red = 0,
        Green,
        Yellow,
        Count,
    };

    enum class Event : uint8_t
    {
        Timer = 0,
        Count,
    };
};

using State = TrafficLightDef::State;
using Event = TrafficLightDef::Event;

void on_go_green(TrafficLightContext& /*ctx*/, TimePoint /*t*/)
{}
void on_go_yellow(TrafficLightContext& /*ctx*/, TimePoint /*t*/)
{}
void on_go_red(TrafficLightContext& ctx, TimePoint /*t*/)
{
    ctx.cycle_count++;
}

constexpr auto traffic_table = [] {
    using T = Transitions<TrafficLightDef>;
    TransitionTable<TrafficLightDef> t{};
    t.at(State::Red, Event::Timer) = T::action<on_go_green>(State::Green);
    t.at(State::Green, Event::Timer) = T::action<on_go_yellow>(State::Yellow);
    t.at(State::Yellow, Event::Timer) = T::action<on_go_red>(State::Red);
    return t;
}();

// Observer that prints each transition over the console.
struct PrintObserver
{
    template <typename S, typename E>
    void operator()(S old_state, E event, std::string_view action, S new_state) const
    {
        using StateNames = EnumNamesFor<S, TrafficLightDef::State::Count>;
        using EventNames = EnumNamesFor<E, TrafficLightDef::Event::Count>;
        auto const os = StateNames::get(old_state);
        auto const ns = StateNames::get(new_state);
        auto const ev = EventNames::get(event);
        printk(
            "  %.*s --[%.*s]--> %.*s  (action: %.*s)\n",
            static_cast<int>(os.size()),
            os.data(),
            static_cast<int>(ev.size()),
            ev.data(),
            static_cast<int>(ns.size()),
            ns.data(),
            action.empty() ? 6 : static_cast<int>(action.size()),
            action.empty() ? "(none)" : action.data());
    }
};

using TrafficLight = StateMachine<TrafficLightDef, traffic_table, PrintObserver>;

}  // namespace

int main(void)
{
    printk("\n=== statusbar sm on Zephyr (NUCLEO-H753ZI) ===\n");
    printk("compile-time state machine: traffic light\n");

    TrafficLightContext ctx;
    TrafficLight sm{PrintObserver{}};

    printk("running 6 timer events (2 full cycles):\n");
    for (int i = 0; i < 6; ++i) {
        sm.handle_event(ctx, Event::Timer, TimePoint{});  // explicit time — no Clock::now()
    }

    printk("completed %d full cycles.\n", ctx.cycle_count);
    printk("=== done ===\n");
    return 0;
}
