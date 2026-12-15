// Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
// SPDX-License-Identifier: MIT

/// The bench's tones alone (`entity bench`), for a bench build (APP_BENCH,
/// CMakeLists.txt): the kit's eight tones made on their own and timed, apart
/// from everything else the media step does.

#include "entity_control.h"
#include "probe.hpp"
#include "statusbar/avb_entity/avb_entity_tone_controls.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace {

using namespace statusbar;

OWN_PROBE_PLACE own::Probe bench_tones_probe{"bench tones, 12 frames", 240, own::ProbeOn::always};

constexpr size_t BENCH_FRAMES = 12;
constexpr double BENCH_RATE_HZ = 96'000.0;

/// The kit's oscillator bank on its own, eight tones as the entity plays them, for what a packet's
/// tones cost apart from everything else the media step does. Only the shell's thread uses it.
struct ToneBench
{
    avb_entity::ToneBank bank{};
    std::array<float, BENCH_FRAMES * avb_entity::ToneBank::TONES> out{};
    bool begun{false};
};
ToneBench tone_bench;

void begin_tone_bench()
{
    for (size_t tone = 0; tone < avb_entity::ToneBank::TONES; ++tone) {
        tone_bench.bank.set(tone, 1.0 / BENCH_RATE_HZ, 1000.0F + static_cast<float>(tone), 0.1F, 0.3 * static_cast<double>(tone));
    }
    tone_bench.begun = true;
}

void bench_one_packet()
{
    own::ProbeScope const scope{bench_tones_probe};
    for (size_t frame = 0; frame < BENCH_FRAMES; ++frame) {
        avb_entity::store_tone_frame(
            tone_bench.bank(), std::span{tone_bench.out}.subspan(frame * avb_entity::ToneBank::TONES, avb_entity::ToneBank::TONES));
    }
}

}  // namespace

extern "C" void app_bench_tones(uint32_t const packets)
{
    if (!tone_bench.begun) {
        begin_tone_bench();
    }
    for (uint32_t p = 0; p < packets; ++p) {
        bench_one_packet();
    }
}
