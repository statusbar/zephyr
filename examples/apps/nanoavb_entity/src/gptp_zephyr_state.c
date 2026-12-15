/* Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com> */
/* SPDX-License-Identifier: MIT */

#include "gptp_zephyr_state.h"

#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/net/gptp.h>
#include <zephyr/net/net_ip.h>

/* Zephyr keeps its gPTP data sets in headers of its own subsystem; its net
 * shell reads them the same way, with the same headers in this order, which
 * matters: sorted, they do not compile.
 */
// clang-format off
#include "ethernet/gptp/gptp_messages.h"
#include "ethernet/gptp/gptp_md.h"
#include "ethernet/gptp/gptp_state.h"
#include "ethernet/gptp/gptp_data_set.h"
// clang-format on

#define APP_GPTP_PORT 1

static int32_t delay_ns(double delay)
{
    if (delay > (double)INT32_MAX) {
        return INT32_MAX;
    }
    if (delay < (double)INT32_MIN) {
        return INT32_MIN;
    }
    return (int32_t)delay;
}

static void copy_identity(struct app_gptp_state* out, const struct gptp_root_system_identity* root)
{
    memcpy(out->gm_id, root->grand_master_id, sizeof(out->gm_id));
    out->gm_priority1 = root->grand_master_prio1;
    out->gm_priority2 = root->grand_master_prio2;
}

/* The Announce's clock quality, its variance still in network order. */
static void copy_quality(struct app_gptp_state* out, const struct gptp_clock_quality* quality)
{
    out->gm_clock_class = quality->clock_class;
    out->gm_clock_accuracy = quality->clock_accuracy;
    out->gm_offset_scaled_log_variance = net_ntohs(quality->offset_scaled_log_var);
}

/* The grandmaster the stack selected. Its best master clock selection keeps
 * it in the global data set's priority vector, as the Announce carried it;
 * the parent data set is filled in once at start with this system's own
 * clock and is not written again (Zephyr 4.5.0), so it is not read here.
 */
static void copy_grandmaster(struct app_gptp_state* out, const struct gptp_domain* domain)
{
    const struct gptp_priority_vector* selected = &domain->global_ds.gm_priority;

    out->gm_present = domain->global_ds.gm_present;
    out->steps_removed = selected->steps_removed;
    copy_identity(out, &selected->root_system_id);
    copy_quality(out, &selected->root_system_id.clk_quality);
}

static void copy_port(struct app_gptp_state* out, const struct gptp_domain* domain)
{
    const struct gptp_port_ds* port = &domain->port_ds[APP_GPTP_PORT - GPTP_PORT_START];

    out->slave = domain->global_ds.selected_role[APP_GPTP_PORT] == GPTP_PORT_SLAVE;
    out->as_capable = port->as_capable;
    out->neighbor_prop_delay_ns = delay_ns(port->neighbor_prop_delay);
}

void app_gptp_read(struct app_gptp_state* out)
{
    const struct gptp_domain* domain = gptp_get_domain();

    memset(out, 0, sizeof(*out));
    k_sched_lock();
    copy_grandmaster(out, domain);
    copy_port(out, domain);
    k_sched_unlock();
}
