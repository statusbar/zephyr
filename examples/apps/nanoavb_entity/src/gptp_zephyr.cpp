// Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com>
// SPDX-License-Identifier: MIT

/// Zephyr's gPTP stack as the entity's gPTP: see app_gptp.hpp.
///
/// The stack runs on its own thread and takes every gPTP frame inside the
/// network stack, so the entity's Announce socket hears nothing. The entity
/// is told the grandmaster the way an entity beside ptp4l is told it on
/// Linux: GptpAnnounceHandler takes the grandmaster its host's gPTP instance
/// follows (use_followed_grandmaster), and this file is that host. ADP's
/// gptp_grandmaster_id and GET_AVB_INFO then both read the one value the
/// handler keeps.
///
/// The link delay and the asCapable flag are the stack's own, as one
/// reading taken when they are asked for. The delay is a single measurement,
/// unfiltered: it moves by tens of nanoseconds between readings, and a
/// negative one is reported as zero, since GET_AVB_INFO's field is unsigned.

#include "app_gptp.hpp"

#include "gptp_zephyr_state.h"

#include "statusbar/atdecc/atdecc.hpp"

#include <cstdint>
#include <memory>

#include <zephyr/sys/printk.h>

namespace {

using namespace statusbar;
using ieee::Eui64;

/// How often the stack's state is read for a change of grandmaster or of
/// asCapable. A controller that asks is always given a fresh reading.
constexpr int64_t POLL_INTERVAL_NS = 250'000'000;

[[nodiscard]] auto read_state() -> app_gptp_state
{
    app_gptp_state state{};
    app_gptp_read(&state);
    return state;
}

[[nodiscard]] auto clock_quality_of(app_gptp_state const& state) -> gptp::ClockQuality
{
    gptp::ClockQuality quality{};
    quality.clock_class = state.gm_clock_class;
    quality.clock_accuracy = state.gm_clock_accuracy;
    quality.offset_scaled_log_variance = state.gm_offset_scaled_log_variance;
    return quality;
}

/// The grandmaster the port follows, or none: a port that is not a slave
/// port follows nobody, and this system is never a grandmaster to report.
[[nodiscard]] auto grandmaster_of(app_gptp_state const& state) -> nanoavb::FollowedGrandmaster
{
    if (!state.gm_present || !state.slave) {
        return nanoavb::FollowedGrandmaster{};
    }
    auto const& id = state.gm_id;
    return nanoavb::FollowedGrandmaster{
        .identity = gptp::ClockIdentity{id[0], id[1], id[2], id[3], id[4], id[5], id[6], id[7]},
        .domain_number = 0,
        .priority1 = state.gm_priority1,
        .priority2 = state.gm_priority2,
        .clock_quality = clock_quality_of(state),
        .steps_removed = state.steps_removed};
}

[[nodiscard]] auto flags_of(app_gptp_state const& state) -> uint8_t
{
    namespace flags = atdecc::aem::avb_info_flags;
    uint8_t const always = flags::GPTP_ENABLED | flags::SRP_ENABLED;
    return state.as_capable ? static_cast<uint8_t>(always | flags::AS_CAPABLE) : always;
}

/// Reads Zephyr's gPTP state on the reactor's thread: at every poll interval
/// for the handler, and whenever a controller sends GET_AVB_INFO.
class ZephyrGptp final : public net::Pollable
{
  public:
    ZephyrGptp(nanoavb::NanoAvbComponents& components, nanoavb::NanoAvbNetHandlers& handlers)
        : components_{components}
        , handlers_{handlers}
    {
        handlers_.gptp_handler().use_followed_grandmaster();
        components_.aem_handler.set_get_avb_info(
            [this](uint16_t const index, nanoavb::AvbInfo& out) { return avb_info(index, out); });
    }

    /// Nothing to poll: the stack has the frames.
    [[nodiscard]] auto fd() const noexcept -> int override { return -1; }
    void on_ready(int64_t /*now_ns*/) override {}
    [[nodiscard]] auto finished() const noexcept -> bool override { return false; }

    void tick(int64_t const now_ns) override
    {
        if (now_ns - last_poll_ns_ < POLL_INTERVAL_NS) {
            return;
        }
        last_poll_ns_ = now_ns;
        follow(read_state(), now_ns);
    }

  private:
    /// Tell the handler the grandmaster in force (it reports a change in ADP
    /// and to the controllers), and the controllers a change of asCapable.
    void follow(app_gptp_state const& state, int64_t const now_ns)
    {
        handlers_.gptp_handler().follow_grandmaster(now_ns, grandmaster_of(state));
        if (state.as_capable != as_capable_) {
            as_capable_ = state.as_capable;
            printk("gptp: the port is %s\n", as_capable_ ? "asCapable" : "not asCapable");
            (void)components_.aem_handler.notify_avb_info_changed(0);  // nobody to tell of a refused notice
        }
    }

    [[nodiscard]] auto avb_info(uint16_t const index, nanoavb::AvbInfo& out) const -> bool
    {
        if (index != 0) {
            return false;
        }
        out = info_of(read_state());
        return true;
    }

    [[nodiscard]] auto info_of(app_gptp_state const& state) const -> nanoavb::AvbInfo
    {
        nanoavb::AvbInfo info{};
        info.gptp_grandmaster_id = grandmaster_id();
        info.propagation_delay = state.neighbor_prop_delay_ns > 0 ? static_cast<uint32_t>(state.neighbor_prop_delay_ns) : 0;
        info.flags = flags_of(state);
        add_srp_mapping(info);
        return info;
    }

    /// The grandmaster ADP advertises: the one value the handler keeps.
    [[nodiscard]] auto grandmaster_id() const -> Eui64
    {
        auto const& announce = handlers_.gptp_handler();
        return announce.has_grandmaster() ? announce.grandmaster_identity().to_eui64() : Eui64{};
    }

    /// The one SR class the entity declares over MSRP, its traffic_class the
    /// SRclassID itself (6 = class A): see AvbInfoMsrpMapping.
    void add_srp_mapping(nanoavb::AvbInfo& info) const
    {
        auto const& domain = components_.msrp_handler.domain();
        info.msrp_mappings.push_back(
            {.traffic_class = domain.sr_class_id, .priority = domain.sr_class_priority, .vlan_id = domain.sr_class_vid});
    }

    nanoavb::NanoAvbComponents& components_;
    nanoavb::NanoAvbNetHandlers& handlers_;
    int64_t last_poll_ns_{0};
    bool as_capable_{false};
};

}  // namespace

namespace app {

void add_gptp(
    net::MessageReactor& reactor,
    nanoavb::NanoAvbComponents& components,
    nanoavb::NanoAvbNetHandlers& handlers,
    Eui64 const& /*entity_id*/)
{
    reactor.add(std::make_unique<ZephyrGptp>(components, handlers));
}

}  // namespace app
