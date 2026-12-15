/* Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com> */
/* SPDX-License-Identifier: MIT */

/* Starting and stopping the talker's stream by hand, and its counters, as
 * plain values for the shell (talker_shell.c). ACMP does not start the
 * stream yet.
 */

#ifndef APP_TALKER_CONTROL_H_
#define APP_TALKER_CONTROL_H_

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The least, the greatest and the sum of a number of readings. */
struct app_talker_spread
{
    uint32_t min;
    uint32_t max;
    uint64_t sum;
};

/* Lateness is counted in steps of this: ten to a period of the timer
 * (50 us), and the last count is everything from the late limit (100 us)
 * up.
 */
#define APP_TALKER_LATE_STEP_NS 5000
#define APP_TALKER_LATE_COUNTS 21

/* What the talker counted since the counters were last taken. */
struct app_talker_stats
{
    bool running;
    /* Times the talker was told the time and asked what is due. */
    uint32_t opportunities;
    /* Periods of the timer that the talker's thread was not awake for:
	 * the timer had ended more than once when the thread next asked.
	 */
    uint32_t missed_opportunities;
    /* Frames the driver took, and frames it refused. */
    uint32_t sent;
    uint32_t send_errors;
    /* Packets not sent: found the late limit or more after their launch
	 * time.
	 */
    uint32_t dropped;
    /* The latest that a dropped packet was found, in nanoseconds. */
    int64_t dropped_late_max_ns;
    /* Steps of gPTP time of a second or more. */
    uint32_t clock_steps;
    /* The launch times, in gPTP time, of the first and the last packet
	 * sent: their difference is the time the counts cover.
	 */
    int64_t first_launch_ns;
    int64_t last_launch_ns;
    /* For each packet sent: the gPTP time at its opportunity less its
	 * launch time, in nanoseconds.
	 */
    struct app_talker_spread late_ns;
    uint32_t late_counts[APP_TALKER_LATE_COUNTS];
    /* For each packet sent, in cycles of the system clock: filling the
	 * frame, and the send from the copy into the packet until the driver
	 * returns, which it does when the frame has left the MAC.
	 */
    struct app_talker_spread fill_cycles;
    struct app_talker_spread send_cycles;
};

/* Start the stream. False when the talker has no destination address yet
 * (MAAP has not defended one) or the interface has no PTP clock.
 */
bool app_talker_start(void);

void app_talker_stop(void);

/* The counters, cleared as they are taken. False when the talker's thread
 * did not answer.
 */
bool app_talker_take_stats(struct app_talker_stats* out);

#ifdef __cplusplus
}
#endif

#endif /* APP_TALKER_CONTROL_H_ */
