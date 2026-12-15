/* Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com> */
/* SPDX-License-Identifier: MIT */

/* What the bench shell asks of the entity, in C: Zephyr's shell macros are
 * written for C, and the entity is C++.
 */

#ifndef APP_ENTITY_CONTROL_H_
#define APP_ENTITY_CONTROL_H_

#include "own_loop.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The media step's counters since they were last taken: packets run,
 * those run 500 us or more late and dropped, media clock restarts (the
 * first packet, or the clock stepped), input frames drained, and the wakes
 * the inputs waited for the output to catch up; the stream frames the loop
 * put in the ring, dropped for want of room, and the most it held; stream
 * frames sent, refused by the MAC, and sent from a thread not the loop's
 * (refused); and how late each packet ran, in ns of gPTP time.
 */
struct app_media_stats
{
    uint32_t ticks;
    uint32_t late_ticks;
    uint32_t restarts;
    uint32_t anchors;
    uint32_t held_wakes;
    uint32_t held_frames;
    uint32_t sends_held;
    uint32_t drained;
    uint32_t drains_skipped;
    uint32_t ring_frames;
    uint32_t ring_drops;
    uint32_t ring_peak;
    uint32_t sends;
    uint32_t send_refused;
    uint32_t off_loop_sends;
    struct app_hist late;
};

/* The counters, cleared. */
void app_media_take(struct app_media_stats* out);

/* For the bench: @p packets packets' worth of the kit's eight tones made
 * on their own, each timed into the probe "bench tones, 12 frames".
 */
void app_bench_tones(uint32_t packets);

/* For the bench: each received stream's timestamp steps since they were
 * last taken, as the listener's lock rule sees them. A stream is named by
 * the low 32 bits of its stream ID. The step is the time between
 * consecutive timestamps; its change is how much a step differs from the
 * one before (the lock rule allows 5 us). The change bins are, in us: up
 * to 1, 2, 5, 10, 50, 500, 2000, and above.
 */
#define APP_STEP_STREAMS 4
#define APP_STEP_BINS 8

struct app_step_stats
{
    uint32_t id_low;
    uint32_t frames;
    uint32_t seq_gaps;
    uint32_t seq_repeats;
    uint32_t step_min;
    uint32_t step_max;
    uint32_t change_max;
    uint32_t bins[APP_STEP_BINS];
};

/* The streams' steps into @p out, cleared: how many streams were written. */
uint32_t app_steps_take(struct app_step_stats* out, uint32_t room);

/* For the bench: a frame whose sequence number repeats the one before it,
 * with the receive ring slot of each and how long after the one before it
 * the repeat's hardware stamp is. A repeat in the same slot as the frame
 * before it is a buffer read twice; one in the next slot came on the wire.
 */
#define APP_REPEAT_LOG 16

struct app_repeat
{
    uint32_t id_low;
    uint32_t seq;
    uint32_t slot_before;
    uint32_t slot;
    int32_t stamp_after_ns;
};

/* For the bench: each stream we send, by its sequence numbers where a frame
 * is queued for the MAC and where the MAC says it is sent: repeats, gaps
 * (a late drop spends a number, so gaps at the queue are expected), and
 * frames sent behind one already sent.
 */
struct app_tx_stats
{
    uint32_t id_low;
    uint32_t queued;
    uint32_t queued_repeats;
    uint32_t queued_gaps;
    uint32_t sent;
    uint32_t sent_repeats;
    uint32_t sent_gaps;
    uint32_t sent_behind;
};

/* The streams we send, cleared: how many were written. */
uint32_t app_tx_take(struct app_tx_stats* out, uint32_t room);

/* For the bench: the first 12 s after the first received stream frame, in
 * 100 ms buckets: packets run, those 500 us or more late, the least and
 * most lateness in us, and the received stream frames drained.
 */
#define APP_TIMELINE_BUCKETS 120

struct app_timeline_bucket
{
    uint32_t packets;
    uint32_t late;
    int32_t late_min_us;
    int32_t late_max_us;
    uint32_t drained;
};

/* The buckets, oldest first (not cleared): how many were written. */
uint32_t app_timeline_take(struct app_timeline_bucket* out, uint32_t room);

/* For the bench: where channel 0 of the AAF received and of the AAF sent
 * first fell silent after sound since armed, as presentation times (the low
 * 32 bits of gPTP time, ns): a tone fed to the board, muted, gives the delay
 * through it.
 */
struct app_cut
{
    bool rx_cut;
    bool tx_cut;
    uint32_t rx_at;
    uint32_t tx_at;
    uint32_t rx_frames; /* AAF AVTPDUs looked at since armed */
    uint32_t tx_frames;
    int32_t rx_peak; /* the largest channel 0 sample seen */
    int32_t tx_peak;
};

void app_cut_take(struct app_cut* out);
void app_cut_arm(void);

/* The repeats kept since the last take (at most APP_REPEAT_LOG), and in
 * @p seen how many there were in all: both cleared.
 */
uint32_t app_repeats_take(struct app_repeat* out, uint32_t* seen);

enum app_report
{
    APP_REPORT_STATE,
    APP_REPORT_STREAMS,
    APP_REPORT_MEMORY,
    APP_REPORT_MIX,
};

/* A report made on the entity's control thread, which owns the entity: its
 * text, or NULL when the thread did not answer in time. The text stays
 * until the next report is asked for.
 */
char const* app_entity_report(enum app_report what);

#ifdef __cplusplus
}
#endif

#endif /* APP_ENTITY_CONTROL_H_ */
