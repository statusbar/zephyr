// Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
// SPDX-License-Identifier: MIT

/// A minimal AVB entity on Zephyr, to show what the statusbar stack takes on
/// a microcontroller: one AAF talker and one AAF listener, 8 channels at
/// 96 kHz, class A, advertised (ADP), connectable (ACMP), enumerable (AEM),
/// with MSRP, MVRP and MAAP, and gPTP (app_gptp.hpp: the statusbar slave
/// port, or Zephyr's own stack), all served by one MessageReactor. Each
/// protocol has a RawnetContext, which on Zephyr is a cooked packet socket
/// for its ethertype. The talker's destination address comes from MAAP
/// (TalkerAddress), as Milan v1.3 4.3.3.1 has it.
///
/// ACMP moves no audio yet: the streams are declared and connectable. With
/// Zephyr's gPTP the talker's stream can be started by hand (app_talker.hpp).

#include "app_gptp.hpp"
#include "app_talker.hpp"
#include "statusbar/atdecc/atdecc.hpp"
#include "statusbar/avtp/avtp_maap_handler.hpp"
#include "statusbar/itc/itc_stop_token.hpp"
#include "statusbar/nanoavb/nanoavb.hpp"
#include "statusbar/net/net_message_reactor.hpp"
#include "statusbar/net/net_rawnet.hpp"
#include "statusbar/realtime/realtime_clock.hpp"

#include <chrono>
#include <cstdint>
#include <memory>

#include <zephyr/kernel.h>
#include <zephyr/net/net_if.h>
#include <zephyr/sys/printk.h>

namespace {

using namespace statusbar;
namespace aem = atdecc::aem;
using ieee::Eui48;
using ieee::Eui64;

/// AAF, 96 kHz, 32-bit integer, 8 channels, 12 samples per frame (a Milan
/// Base format).
constexpr uint64_t AAF_96K_8CH = 0x0207'0220'0200'C000ULL;

[[nodiscard]] auto now_point(int64_t const now_ns) -> sm::TimePoint
{
    return sm::TimePoint{std::chrono::nanoseconds{now_ns}};
}

[[nodiscard]] auto interface_mac() -> Eui48
{
    Eui48 mac{};
    net_linkaddr const* const link = net_if_get_link_addr(net_if_get_default());
    if (link != nullptr && link->len == Eui48::LENGTH) {
        std::copy_n(link->addr, Eui48::LENGTH, mac.value.begin());
    }
    return mac;
}

/// The EUI-64 of @p mac with FF:FE inserted after the OUI.
[[nodiscard]] auto entity_id_of(Eui48 const& mac) -> Eui64
{
    auto const& m = mac.value;
    return Eui64{m[0], m[1], m[2], 0xFF, 0xFE, m[3], m[4], m[5]};
}

[[nodiscard]] auto make_entity(Eui64 const& entity_id) -> aem::DescriptorEntity
{
    aem::DescriptorEntity entity{};
    entity.entity_id = entity_id;
    entity.entity_model_id = Eui64{0x70, 0xB3, 0xD5, 0xFF, 0xFE, 0xED, 0xC0, 0x7A};
    entity.entity_capabilities = atdecc::entity_capabilities::AEM_SUPPORTED | atdecc::entity_capabilities::CLASS_A_SUPPORTED |
        atdecc::entity_capabilities::GPTP_SUPPORTED;
    entity.entity_name = aem::AtdeccString{"nanoavb on Zephyr"};
    return entity;
}

void set_streams(aem::DescriptorEntity& entity)
{
    entity.talker_stream_sources = 1;
    entity.talker_capabilities = atdecc::talker_capabilities::IMPLEMENTED | atdecc::talker_capabilities::AUDIO_SOURCE;
    entity.listener_stream_sinks = 1;
    entity.listener_capabilities = atdecc::listener_capabilities::IMPLEMENTED | atdecc::listener_capabilities::AUDIO_SINK;
    entity.firmware_version = aem::AtdeccString{"0.1.0"};
}

[[nodiscard]] auto make_stream(char const* const name) -> aem::DescriptorStream
{
    aem::DescriptorStream stream{};
    stream.object_name = aem::AtdeccString{name};
    stream.current_format = Eui64{}.from_uint64(AAF_96K_8CH);
    stream.number_of_formats = 1;
    stream.stream_formats[0] = stream.current_format;
    return stream;
}

/// GPTP_SUPPORTED and SRP_SUPPORTED (IEEE 1722.1-2021 7.2.8), and not
/// GPTP_GRANDMASTER_SUPPORTED: the entity follows a grandmaster and is never
/// one.
constexpr uint16_t AVB_INTERFACE_FLAGS = 0x0002 | 0x0004;

/// The interface's own identity: its clock identity is made from the MAC
/// address as the entity ID is, and it is the stack's gPTP port 1.
void set_identity(aem::DescriptorAvbInterface& interface, Eui48 const& mac, Eui64 const& entity_id)
{
    interface.object_name = aem::AtdeccString{"Ethernet"};
    interface.mac_address = mac;
    interface.interface_flags = AVB_INTERFACE_FLAGS;
    interface.clock_identity = entity_id;
    interface.port_number = 1;
}

/// What IEEE 802.1AS-2020 8.6.2 gives a clock that is not grandmaster
/// capable and has no better figures of its own: priority1 255, class 248,
/// accuracy unknown (0xFE), variance 0x436A; Sync eight times a second,
/// Announce and Pdelay once a second.
void set_default_clock(aem::DescriptorAvbInterface& interface)
{
    interface.priority1 = 255;
    interface.clock_class = 248;
    interface.offset_scaled_log_variance = 0x436A;
    interface.clock_accuracy = 0xFE;
    interface.priority2 = 248;
    interface.log_sync_interval = static_cast<uint8_t>(-3);
}

/// The one AVB interface: a gPTP end station that is never a grandmaster.
/// The live state is GET_AVB_INFO's.
[[nodiscard]] auto make_avb_interface(Eui48 const& mac, Eui64 const& entity_id) -> aem::DescriptorAvbInterface
{
    aem::DescriptorAvbInterface interface{};
    set_identity(interface, mac, entity_id);
    set_default_clock(interface);
    return interface;
}

[[nodiscard]] auto model_config() -> nanoavb::EntityModelConfig
{
    nanoavb::EntityModelConfig config;
    config.max_configurations = 1;
    config.max_stream_inputs = 1;
    config.max_stream_outputs = 1;
    config.max_avb_interfaces = 1;
    return config;
}

/// The model was sized for one of each (model_config), so none is refused.
void add_streams_and_interface(nanoavb::EntityModel& model, Eui64 const& entity_id)
{
    (void)model.add_stream_input(make_stream("AAF In"));
    (void)model.add_stream_output(make_stream("AAF Out"));
    (void)model.add_avb_interface(make_avb_interface(interface_mac(), entity_id));
}

void fill_model(nanoavb::EntityModel& model, Eui64 const& entity_id)
{
    auto entity = make_entity(entity_id);
    set_streams(entity);
    model.set_entity(entity);
    (void)model.add_configuration(aem::DescriptorConfiguration{.object_name = aem::AtdeccString{"Default"}});
    add_streams_and_interface(model, entity_id);
}

/// The whole model, built before the components that read it.
[[nodiscard]] auto make_model(Eui64 const& entity_id) -> nanoavb::EntityModel
{
    nanoavb::EntityModel model{model_config()};
    fill_model(model, entity_id);
    return model;
}

[[nodiscard]] auto adp_config() -> nanoavb::AdpAdvertiserConfig
{
    nanoavb::AdpAdvertiserConfig config{};
    config.valid_time = 31;
    config.reannounce_interval = std::chrono::milliseconds{5000};
    return config;
}

constexpr uint16_t STREAM_VLAN = 2;

/// The talker's stream ID: the interface's MAC address, which the entity ID
/// was made from (entity_id_of), and the unique ID 0.
[[nodiscard]] auto talker_stream_id(Eui64 const& entity_id) -> Eui64
{
    uint64_t const id = entity_id.to_uint64();
    uint64_t const mac = ((id >> 40) << 24) | (id & 0xFF'FFFF);
    return Eui64{}.from_uint64(mac << 16);
}

/// Class A on VLAN 2. The talker's address is MAAP's (TalkerAddress); until
/// it has one the stream names none, and no CONNECT_TX is answered with it.
void configure_streams(nanoavb::NanoAvbComponents& components, Eui64 const& entity_id, int64_t const now_ns)
{
    (void)components.configure_talker_stream(0, talker_stream_id(entity_id), Eui48{}, STREAM_VLAN);
    (void)components.mvrp_handler.register_vlan(STREAM_VLAN, now_point(now_ns));
    components.msrp_handler.set_domain(nanoavb::DomainInfo{.sr_class_id = 6, .sr_class_priority = 3, .sr_class_vid = STREAM_VLAN});
}

/// IEEE 1722-2025 B.3.6.1: the draw is seeded from the sum of the MAC
/// address and the local real-time clock, here the time since boot unless
/// something sets the clock. Never 0, which the handler reads as "the MAC
/// alone".
[[nodiscard]] auto maap_seed(Eui48 const& mac) -> uint64_t
{
    uint64_t const sum = mac.to_uint64() + static_cast<uint64_t>(realtime::read_utc_ns());
    return sum == 0 ? 1U : sum;
}

/// The talker's destination address from MAAP (IEEE 1722-2025 Annex B): one
/// address of the dynamic pool, probed and then defended. ADP starts once it
/// is defended, so no listener probes a talker without an address, and a
/// CONNECT_TX that comes first waits for it (IEEE 1722.1-2021 8.2.2).
class TalkerAddress
{
  public:
    TalkerAddress(nanoavb::NanoAvbComponents& components, Eui64 const& entity_id) noexcept
        : components_{components}
        , stream_id_{talker_stream_id(entity_id)}
    {}

    /// MAAP on @p reactor, probing from @p now_ns: the link is up from boot.
    /// False when its socket does not open; the talker then has no address.
    [[nodiscard]] auto start(net::MessageReactor& reactor, Eui48 const& mac, int64_t const now_ns) -> bool
    {
        auto handler = std::make_unique<avtp::MaapHandler>(mac, maap_seed(mac));
        wire(*handler);
        handler->prepare(1);
        auto port = std::make_unique<nanoavb::MaapNetHandler>("", std::move(handler));
        if (!port->valid()) {
            printk("maap: the socket did not open; the talker has no address\n");
            return false;
        }
        port->handler().port_operational(now_ns);
        reactor.add(std::move(port));
        return true;
    }

  private:
    void wire(avtp::MaapHandler& handler)
    {
        components_.acmp_talker.set_address_ready(
            [this](uint16_t /*stream_index*/) { return ready_ && components_.msrp_handler.talker_addresses_valid(); });
        handler.set_on_acquired(
            [this](Eui48 const& start, uint16_t /*count*/, int64_t const now_ns) { on_acquired(start, now_ns); });
        handler.set_on_lost([this](Eui48 const& /*start*/, uint16_t /*count*/) { on_lost(); });
    }

    void on_acquired(Eui48 const& start, int64_t const now_ns)
    {
        Eui48 const address = avtp::maap_block_address(start, 0);
        use_address(address);
        components_.msrp_handler.set_talker_addresses_valid(true);
        ready_ = true;
        printk("maap: talker address %s\n", ieee::to_string(address).c_str());
        if (!adp_started_) {
            adp_started_ = components_.adp_advertiser.start(now_point(now_ns)).has_value();
        }
    }

    /// The stream's destination, for ACMP and MSRP and for the talker itself.
    void use_address(Eui48 const& address)
    {
        (void)components_.configure_talker_stream(0, stream_id_, address, STREAM_VLAN);
        app::talker_configure(address, interface_mac());
    }

    /// A conflict took the address: nothing is handed out until one is defended again.
    void on_lost()
    {
        ready_ = false;
        components_.msrp_handler.set_talker_addresses_valid(false);
        printk("maap: talker address lost\n");
    }

    nanoavb::NanoAvbComponents& components_;
    Eui64 stream_id_;
    bool ready_{false};
    bool adp_started_{false};
};

/// The handlers on the reactor, then their callbacks: add_to_reactor() is
/// what makes the handlers, so nothing can be wired to them before it.
void wire(
    net::MessageReactor& reactor,
    nanoavb::NanoAvbComponents& components,
    nanoavb::NanoAvbNetHandlers& handlers,
    Eui64 const& entity_id)
{
    handlers.add_to_reactor(reactor);
    nanoavb::setup_nanoavb_callbacks(components, handlers);
    app::add_gptp(reactor, components, handlers, entity_id);
}

void serve(nanoavb::NanoAvbComponents& components, nanoavb::NanoAvbNetHandlers& handlers, Eui64 const& entity_id)
{
    static itc::StopToken stop{};
    static net::MessageReactor reactor{stop, [] { return realtime::read_monotonic_ns(); }, 1};
    static TalkerAddress address{components, entity_id};
    wire(reactor, components, handlers, entity_id);
    (void)address.start(reactor, interface_mac(), realtime::read_monotonic_ns());  // ADP starts once it is defended
    handlers.print_status();
    reactor.run();
}

/// The entity's components and their network handlers, built once.
void run_entity(Eui64 const& entity_id)
{
    static nanoavb::NanoAvbComponents components{make_model(entity_id), adp_config(), 1, 4, 1};
    configure_streams(components, entity_id, realtime::read_monotonic_ns());
    static nanoavb::NanoAvbNetHandlers handlers{"", components};
    serve(components, handlers, entity_id);
}

}  // namespace

int main()
{
    run_entity(entity_id_of(interface_mac()));
    return 0;
}
