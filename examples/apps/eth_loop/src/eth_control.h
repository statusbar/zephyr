/* Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com> */
/* SPDX-License-Identifier: MIT */

/* What the bench shell asks of the test streams, in C: Zephyr's
 * shell macros are written for C, and the app is C++. Each "take" gives the
 * counts since the last take and clears them; each "get" only reads.
 */

#ifndef APP_ETH_CONTROL_H_
#define APP_ETH_CONTROL_H_

#include "own_loop.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The test stream received from the Pi (91:E0:F0:00:FE:01): frames, the
 * frames missing by its 32-bit count, those without a stamp, and the time
 * between the receive stamps of frames in sequence.
 */
struct app_stream_stats
{
    uint32_t frames;
    uint32_t lost;
    uint32_t out_of_order;
    uint32_t no_stamp;
    uint32_t first_count;
    uint32_t last_count;
    struct app_hist gap;
};

void app_stream_take(struct app_stream_stats* out);

/* The board's test talker (91:E0:F0:00:FE:02): asked for `frames`, one per
 * 125 us of the PTP clock. Sent, dropped for being 100 us late or more, and
 * refused by a full ring; how late each was sent (the wake), and how late
 * it left (its send stamp), against its due time.
 */
struct app_talker_stats
{
    uint32_t sent;
    uint32_t late_dropped;
    uint32_t ring_full;
    uint32_t regrids;
    uint32_t remaining;
    struct app_hist wake_late;
    struct app_hist wire_late;
};

void app_talker_start(uint32_t frames);
void app_talker_take(struct app_talker_stats* out);

#ifdef __cplusplus
}
#endif

#endif /* APP_ETH_CONTROL_H_ */
