/* Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com> */
/* SPDX-License-Identifier: MIT */

/* What the entity reads of Zephyr's gPTP stack, as plain values. The stack's
 * data sets are in a header private to it, written for C, so one C file
 * reads them (gptp_zephyr_state.c) and C++ sees only this.
 */

#ifndef APP_GPTP_ZEPHYR_STATE_H_
#define APP_GPTP_ZEPHYR_STATE_H_

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct app_gptp_state
{
    /* A grandmaster other than this system is in force. */
    bool gm_present;
    /* Port 1 is a slave port: it follows that grandmaster. */
    bool slave;
    /* Port 1 is asCapable (IEEE 802.1AS-2020 10.2.5.1). */
    bool as_capable;
    /* The grandmaster the stack selected, as its Announce gives it. */
    uint8_t gm_id[8];
    uint8_t gm_priority1;
    uint8_t gm_priority2;
    uint8_t gm_clock_class;
    uint8_t gm_clock_accuracy;
    uint16_t gm_offset_scaled_log_variance;
    uint16_t steps_removed;
    /* Port 1's mean link delay as last measured, in nanoseconds. One
	 * measurement, unfiltered: it moves by tens of nanoseconds from one
	 * Pdelay exchange to the next and may be negative.
	 */
    int32_t neighbor_prop_delay_ns;
};

/* The stack's state now. The copy is taken with the scheduler locked, so it
 * is one consistent reading and not half of a change the stack was making.
 */
void app_gptp_read(struct app_gptp_state* out);

#ifdef __cplusplus
}
#endif

#endif /* APP_GPTP_ZEPHYR_STATE_H_ */
