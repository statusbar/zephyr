// Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
// SPDX-License-Identifier: MIT

#pragma once

/// One whole Ethernet frame of the talker's stream, kept and refilled: the
/// VLAN-tagged header, the AAF header and twelve samples of eight tones.
///
/// The format is the entity's AAF_96K_8CH (main.cpp): AAF, 96 kHz, 32-bit
/// integer samples, 8 channels, 12 samples in an AVTPDU, class A on VLAN 2
/// with priority 3. Every AVTPDU carries a valid avtp_timestamp (tv = 1).
///
/// The tones are 1000 Hz to 1007 Hz, one per channel, at -20 dBFS. They are
/// read from one sine table with a 32-bit phase for each channel, in integer
/// arithmetic only: this is a first test of the transmit path, and the tone
/// generator of the Linux tone entity is not used here yet. A tone's phase
/// is worked out from the packet's place on the stream's timeline, so a
/// packet that is not sent leaves a gap of exactly its own samples.

#include "statusbar/avtp/avtp_aaf.hpp"
#include "statusbar/ieee/ieee.hpp"
#include "statusbar/tsn/tsn_stream_id.hpp"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <span>

namespace app {

class AafToneFrame
{
  public:
    static constexpr uint16_t CHANNELS = 8;
    static constexpr uint16_t SAMPLES = 12;
    static constexpr uint32_t SAMPLE_RATE_HZ = 96'000;
    static constexpr uint32_t FIRST_TONE_HZ = 1000;
    static constexpr uint16_t VLAN = 2;
    static constexpr uint8_t PRIORITY = 3;
    static constexpr uint16_t AVTP_ETHERTYPE = 0x22F0;
    /// -20 dBFS: a tenth of full scale.
    static constexpr double PEAK = 0.1 * 2147483647.0;

    /// The frame as it is on the wire, before the FCS.
    struct Wire
    {
        statusbar::ieee::EthernetFrame ethernet;
        statusbar::avtp::AafPdu pdu;
        std::array<statusbar::ieee::quadlet_t, size_t{CHANNELS} * SAMPLES> samples;
    };
    static_assert(sizeof(Wire) == 18 + 24 + 384, "the frame has no padding");

    /// Builds the sine table: about a thousand calls of sin(), so not for a
    /// thread that has a deadline.
    AafToneFrame() noexcept
    {
        for (size_t i = 0; i < table_.size(); ++i) {
            table_[i] = table_value(i);
        }
    }

    /// The stream's addresses and identity, and the fields that never change.
    void set_stream(
        statusbar::ieee::Eui48 const& destination,
        statusbar::ieee::Eui48 const& source,
        statusbar::tsn::StreamId const& stream_id) noexcept
    {
        wire_.ethernet.dest_mac = destination;
        wire_.ethernet.src_mac = source;
        wire_.ethernet.vlan_tag = statusbar::ieee::VlanTag{VLAN, false, PRIORITY};
        wire_.ethernet.ethertype = AVTP_ETHERTYPE;
        set_format(stream_id);
    }

    /// The packet at @p slot of the stream's timeline, presented at
    /// @p presentation_ns of gPTP time: the wire carries its low 32 bits.
    void fill(uint32_t const slot, int64_t const presentation_ns) noexcept
    {
        wire_.pdu.set_sequence_num(static_cast<uint8_t>(slot));
        wire_.pdu.set_avtp_timestamp(static_cast<uint32_t>(static_cast<uint64_t>(presentation_ns)));
        for (uint16_t channel = 0; channel < CHANNELS; ++channel) {
            fill_channel(channel, slot * SAMPLES);
        }
    }

    [[nodiscard]] auto bytes() const noexcept -> std::span<std::byte const> { return std::as_bytes(std::span{&wire_, 1}); }

    /// A tone's phase step for one sample, as a fraction of a turn in 32 bits.
    [[nodiscard]] static constexpr auto phase_step(uint16_t const channel) noexcept -> uint32_t
    {
        return static_cast<uint32_t>((uint64_t{FIRST_TONE_HZ + channel} << 32) / SAMPLE_RATE_HZ);
    }

  private:
    static constexpr unsigned TABLE_BITS = 10;
    static constexpr size_t TABLE_SIZE = size_t{1} << TABLE_BITS;

    [[nodiscard]] static auto table_value(size_t const index) noexcept -> int32_t
    {
        double const turn = static_cast<double>(index) / static_cast<double>(TABLE_SIZE);
        return static_cast<int32_t>(std::lround(PEAK * std::sin(2.0 * std::numbers::pi * turn)));
    }

    void set_format(statusbar::tsn::StreamId const& stream_id) noexcept
    {
        namespace avtp = statusbar::avtp;
        wire_.pdu.init(stream_id, avtp::AafFormat::int_32bit, avtp::AafSampleRate::rate_96_khz, CHANNELS, 32);
        wire_.pdu.set_dimensions(SAMPLES, CHANNELS);
        wire_.pdu.set_tv(true);
        wire_.pdu.set_sp(false);
    }

    /// One channel's samples of a packet whose first sample is the stream's
    /// @p first_sample: a count that wraps, as the phase does.
    void fill_channel(uint16_t const channel, uint32_t const first_sample) noexcept
    {
        uint32_t const step = phase_step(channel);
        uint32_t phase = step * first_sample;
        for (uint16_t sample = 0; sample < SAMPLES; ++sample) {
            wire_.samples[size_t{sample} * CHANNELS + channel] = static_cast<uint32_t>(sine(phase));
            phase += step;
        }
    }

    /// The table read at @p phase, with a straight line between two entries.
    [[nodiscard]] auto sine(uint32_t const phase) const noexcept -> int32_t
    {
        size_t const index = phase >> (32 - TABLE_BITS);
        int64_t const fraction = (phase >> (32 - TABLE_BITS - 16)) & 0xFFFF;
        int64_t const rise = int64_t{table_[index + 1]} - table_[index];
        return static_cast<int32_t>(table_[index] + ((rise * fraction) >> 16));
    }

    /// One turn of the sine and its first entry again, for sine()'s line.
    std::array<int32_t, TABLE_SIZE + 1> table_{};
    Wire wire_{};
};

}  // namespace app
