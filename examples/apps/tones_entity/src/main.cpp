// Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
// SPDX-License-Identifier: MIT

/// The kit's tones entity on the NUCLEO-H753ZI: AvbEntityTones, made from a
/// tones model linked into flash and read there, with the configuration of
/// the Raspberry Pi 5's audio-tones-aaf kind where it applies to a board: the
/// milan13-shared-acquire profile, each talker stream sent only while a
/// listener is there, VLAN 2 at class A. Its gPTP is
/// avb's GptpSlavePort on the MAC's stamps, a slave only.
///
/// Its AAF output carries a sine on each channel, as the model's tone
/// controls set them, on a media clock that is gPTP time, or the rate a CRF
/// input recovers when a controller selects it. It has no codec. What its
/// AAF input (stream input 0) receives is added to those tones, and so is a
/// second one's when the model has it (avb's InputMix): each input channel to the output channel of its number,
/// 1 ms after it was presented, while the input's talker is on the same
/// media clock, and the sum clamped to full scale. An input on another clock
/// drifts out of lock and is muted and counted. With no input connected the
/// tones go out as they are. `entity mix` shows the mix's counts.
///
/// Zephyr has no networking here: the MAC is driven by one loop
/// (lib/own_loop), which runs the entity's media work (media.hpp): the
/// packets out, the inputs drained and the mix, every 50 us. The control
/// plane and gPTP run on the control thread (control.hpp, this one), which
/// trades frames with the loop through lock-free queues.
///
/// The entity is made in its own room of RAM (room.hpp), which the kit takes
/// all of at creation, sized from the model.
/// Nothing is saved across a restart, no LED shows IDENTIFY, and the host's
/// readings are unknown: the board has no file system, LED or sensors in
/// this build.

#include "board.hpp"
#include "control.hpp"
#include "loop.hpp"
#include "media.hpp"
#include "room.hpp"
#include "statusbar/avb_entity/avb_entity_tones.hpp"
#include "statusbar/avb_entity/avb_entity_version.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>

namespace app {
extern std::uint8_t const model_blob_bytes[];
extern std::size_t const model_blob_size;
}  // namespace app

namespace {

using namespace statusbar;
using avb_entity::AvbEntityAudioIOConfig;
using avb_entity::AvbEntityTones;
using ieee::Eui48;
using ieee::Eui64;

/// The entity's room: what the memory map shows the entity holding, with a
/// margin (APP_ENTITY_ROOM_BYTES, set in CMakeLists.txt).
alignas(16) std::array<std::byte, APP_ENTITY_ROOM_BYTES> entity_bytes;
app::Room room{entity_bytes};

h7::Mac mac;

/// The EUI-64 of @p mac with FF:FE inserted after the OUI.
[[nodiscard]] auto entity_id_of(Eui48 const& mac) -> Eui64
{
    auto const& m = mac.value;
    return Eui64{m[0], m[1], m[2], 0xFF, 0xFE, m[3], m[4], m[5]};
}

/// Who the entity is, its firmware version, on which interface, and its
/// model, read in flash.
void set_identity(AvbEntityAudioIOConfig& config, Eui48 const& mac)
{
    config.entity_id = entity_id_of(mac);
    config.firmware_version = avb_entity::build_version;
    config.interface_mac = mac;
    config.interface_name.clear();  // the one interface, the loop's
    config.descriptor_storage_view = std::span<uint8_t const>{app::model_blob_bytes, app::model_blob_size};
}

/// As the Pi's audio-tones-aaf.toml has it.
void set_profile(AvbEntityAudioIOConfig& config)
{
    config.milan = true;
    config.atdecc_profile = "milan13-shared-acquire";
    config.gate_talker_on_listener = true;
}

/// The stream frames go to the loop's driver, each sent as its tick is run;
/// the inputs are drained by the loop's media step at every wake (the kit's
/// RX timer is the loop), so a frame waits one wake at most.
void set_stream_path(AvbEntityAudioIOConfig& config)
{
    config.net_backend = "driver";
    config.stream_shaping = "none";
    config.stream_rx_rt_timer = true;
    config.stream_tx_kicker = false;
    config.stream_tx_kick_in_rx_timer = false;
}

/// No LED, no sensors, no state directory on this board yet.
void set_none_of_the_host(AvbEntityAudioIOConfig& config)
{
    config.identify_led.clear();
    config.sensors_hwmon.clear();
    config.sensors_temperatures.clear();
    config.sensors_cpu_times.clear();
    config.state_dir.clear();
}

[[nodiscard]] auto entity_config() -> AvbEntityAudioIOConfig
{
    AvbEntityAudioIOConfig config{};
    set_identity(config, mac.address());
    set_profile(config);
    set_stream_path(config);
    set_none_of_the_host(config);
    return config;
}

[[nodiscard]] auto make_entity() -> AvbEntityTones*
{
    // Made once, and kept for ever: the loop and the control thread hold it.
    static auto entity = AvbEntityTones::create(entity_config(), &room);
    if (!entity) {
        printk("entity: not made: %s\n", entity.error().message().c_str());
        return nullptr;
    }
    printk("entity: made, %zu of %zu bytes of its room taken\n", room.taken(), room.capacity());
    return &**entity;
}

/// The MAC's frames handed to the media's driver and the control thread's interface.
void prepare_network()
{
    mac.pass_all_multicast();
    app::media_register_driver(mac.address());
    app::control_prepare(mac.address());
}

}  // namespace

int main()
{
    if (!own::start_board_mac(mac, APP_PHY_LATENCY_NS, APP_PTP_HZ)) {
        return 0;
    }
    prepare_network();
    AvbEntityTones* const entity = make_entity();
    if (entity != nullptr) {
        app::run_control(*entity, room, mac.address(), [entity] {
            own::loop_start(mac, app::media_hooks(*entity, [] { app::control_wake(); }));
        });
    }
    return 0;
}
