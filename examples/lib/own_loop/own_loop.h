/* Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com> */
/* SPDX-License-Identifier: MIT */

/* What a bench shell asks of the loop and of gPTP (loop.hpp,
 * gptp_control.hpp), in C: Zephyr's shell macros are written for C. Each
 * "take" gives the counts since the last take and clears them; each "get"
 * only reads.
 */

#ifndef OWN_LOOP_H_
#define OWN_LOOP_H_

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* A histogram: bins of `step_ns`, the last holding all longer. A bench
 * build (OWN_LOOP_BENCH, own_loop.cmake) keeps 1,024 of them, for a median;
 * any other keeps one, about 4 KB less each, and its spread is the count,
 * the least, the most and the mean.
 */
#ifndef APP_HIST_BINS
#    define APP_HIST_BINS 1024
#endif

struct app_hist
{
    uint32_t step_ns;
    uint32_t count;
    int64_t min_ns;
    int64_t max_ns;
    int64_t sum_ns;
    uint32_t bins[APP_HIST_BINS];
};

/* The driver's counters since start (h7_mac.hpp says what each is), and
 * the loop's: frames it took that nothing wanted, and frames it dropped for
 * want of room in a queue to the control thread.
 */
struct app_mac_stats
{
    uint32_t rx_frames, rx_errors, rx_no_stamp, rx_stamp_dropped, rx_stray_contexts;
    uint32_t rx_context_waits, rx_ring_peak, rx_suspends;
    uint32_t tx_frames, tx_ring_full, tx_errors, tx_ring_peak;
    uint32_t bus_errors, resets, link_ups, link_downs, mtl_missed, mtl_overflow;
    uint32_t other_frames, control_dropped, control_sent;
    uint32_t shed_adp, shed_aecp, shed_acmp, shed_other, kept_dropped, behind_wakes, no_block;
    bool link_up, full_duplex;
    uint16_t mbps;
    uint8_t address[6];
};

void app_mac_get(struct app_mac_stats* out);

/* The loop's wakes: how many, the timer expiries it did not see, each
 * wake's work, and the work of the wakes whose media step did something.
 */
struct app_wake_stats
{
    uint32_t wakes;
    uint32_t missed;
    struct app_hist work;
    struct app_hist media_work;
};

void app_wake_take(struct app_wake_stats* out);

int64_t app_ptp_now_ns(void);
double app_ptp_rate(void);

/* Powers the PHY down (the link drops) or up again. */
void app_phy_power(bool on);

/* The bench's cycle-counter probes (probe.hpp): how many there are, and
 * each one's counts, cleared. Times are in CPU cycles at app_probe_hz(). A
 * probe records one reading in @c every (the loop's probes sample its wakes).
 * app_probe_overhead_sample() times an empty probe once.
 */
#define APP_PROBE_BINS 64
struct app_probe_stats
{
    char const* name;
    uint32_t every;
    uint32_t step_cycles;
    uint32_t count;
    uint32_t min_cycles;
    uint32_t max_cycles;
    uint64_t sum_cycles;
    uint32_t bins[APP_PROBE_BINS];
};
uint32_t app_probe_count(void);
void app_probe_take(uint32_t index, struct app_probe_stats* out);
void app_probe_overhead_sample(void);
uint32_t app_probe_hz(void);

/* The allocation guard (alloc_guard.hpp): whether it is armed, and the
 * frees seen since it was.
 */
bool app_alloc_guard_armed(void);
uint32_t app_alloc_guard_frees_after(void);

/* The count policy's record, a caller at a time: false past the last. */
struct app_alloc_caught
{
    void const* caller;
    char const* what;
    char const* thread;
    uint32_t count;
    uint32_t last_bytes;
};
bool app_alloc_guard_caught(uint32_t index, struct app_alloc_caught* out);
bool app_alloc_guard_counting(void);

/* The bench's PC sampler (pc_sampler.cpp): start (cleared), stop, the
 * samples taken and those outside the program text, each thread's name
 * and samples by index (NULL past the last), and the fullest 32-octet
 * bucket of program text, taken out so the next call gives the next.
 */
void app_pcs_start(void);
/* As app_pcs_start(), but a sample whose PC is in [from, to) counts its
 * stacked LR, the caller of a leaf function there, and others count nothing.
 */
void app_pcs_start_callers(uint32_t from, uint32_t to);
void app_pcs_stop(void);
void app_pcs_totals(uint32_t* total, uint32_t* outside);
char const* app_pcs_thread(uint32_t index, uint32_t* samples);
bool app_pcs_take_top(uint32_t* address, uint32_t* samples);

/* For the bench: the loop steps the PTP clock by @p delta_ns at its next
 * chance, as if gPTP had asked. gPTP steps it back when it sees the offset.
 */
void app_clock_step(int64_t delta_ns);

/* For the bench: from now for @p seconds, every wake of the loop spends
 * @p us_per_wake busy as well, a forced overload. Bench only.
 */
void app_bench_burn(uint32_t us_per_wake, uint32_t seconds);

/* The gPTP port's state as text. */
char const* app_gptp_report(void);

/* Readings of the board's time against the grandmaster's, cleared. */
struct app_gptp_offsets
{
    uint32_t count;
    int64_t min_ns, max_ns, sum_ns;
    struct app_hist abs_offset;
};
void app_gptp_offsets_take(struct app_gptp_offsets* out);

/* The Sync anchors, numbered from 0 since boot: the local receive stamp,
 * the grandmaster's time, and the PTP clock's rate (the addend's, against
 * nominal) when the anchor was taken. False when it is gone or not yet.
 */
struct app_gptp_anchor
{
    int64_t local_ns;
    int64_t master_ns;
    double rate;
    /* The LSE's totals when the loop took the Sync. */
    uint64_t lse_ticks;
    uint64_t lse_cycles;
};
bool app_gptp_anchor_at(uint32_t index, struct app_gptp_anchor* out);
uint32_t app_gptp_anchors_written(void);

/* The LSE (lse.hpp): whether it runs and its drive level, the captures,
 * those lost and those taken as glitches, the main clock's rate by it over
 * the last 10 ms in ppm, and whether feed-forward is on.
 */
struct app_lse_status
{
    bool ready;
    bool running;
    bool feed_forward;
    uint32_t drive;
    uint64_t captures;
    uint64_t losses;
    uint64_t glitches;
    double rate_ppm;
};
void app_lse_get(struct app_lse_status* out);

/* The Pdelay_Req answers the loop sent (pdelay_answer.hpp): answered, not
 * sent for want of room, sent with no stamp, given up waiting for the stamp,
 * corrected for a clock change after t2, overtaken by the next request; and
 * into @p turnaround the turnarounds t3 - t2, cleared.
 */
struct app_pdelay_stats
{
    uint32_t answers;
    uint32_t refused;
    uint32_t no_stamp;
    uint32_t given_up;
    uint32_t corrected;
    uint32_t overtaken;
};
void app_pdelay_take(struct app_pdelay_stats* out, struct app_hist* turnaround);

/* Feed-forward on or off from now, whatever the build chose. The servo's
 * base rate stays as calibrated at the start, so the servo takes up the
 * difference between the main clock's offset and the crystal's.
 */
void app_lse_set_feed_forward(bool on);

/* How much the rate by the LSE changed from one window to the next, in
 * ppb, over 1 ms and 10 ms windows; cleared.
 */
void app_lse_take_changes(struct app_hist* ms1, struct app_hist* ms10);

/* The LSE log, one entry each 125 ms, numbered from 0: the PTP clock then,
 * and the counter ticks and LSE cycles counted since start.
 */
struct app_lse_sample
{
    int64_t ptp_ns;
    uint64_t ticks;
    uint64_t cycles;
};
bool app_lse_sample_at(uint32_t index, struct app_lse_sample* out);
uint32_t app_lse_samples_written(void);

/* The PTP clock's steps, numbered from 0: when, by the clock before it, and by how much. */
struct app_lse_step
{
    int64_t ptp_ns;
    int64_t delta_ns;
};
bool app_lse_step_at(uint32_t index, struct app_lse_step* out);
uint32_t app_lse_steps_written(void);

#ifdef __cplusplus
}
#endif

#endif /* OWN_LOOP_H_ */
