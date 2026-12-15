/* Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com> */
/* SPDX-License-Identifier: MIT */

/* The loop on the bench shell, under `eth`; an application adds its own
 * commands there with SHELL_SUBCMD_ADD((eth), ...):
 *   eth mac             the driver's counters and the link
 *   eth wake            the loop's wakes and each wake's work, cleared
 *   eth time            the PTP clock and its rate
 *   eth phy on|off      power the PHY up or down: the link comes or goes
 *   eth cpu             the busy share since the last time
 *   eth gptp            the gPTP port's state
 *   eth offsets         the board's time against the grandmaster's, cleared
 * Every time in ns; a spread is min / median / max over a count.
 */

#include "own_loop_shell.h"

#include "own_loop.h"

#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/shell/shell.h>

/* The bin holding the middle reading: its lower edge. */
int64_t own_median_of(const struct app_hist* h)
{
    uint32_t seen = 0;

    for (uint32_t i = 0; i < APP_HIST_BINS; i++) {
        seen += h->bins[i];
        if (seen * 2 >= h->count && h->count != 0) {
            return (int64_t)i * h->step_ns;
        }
    }
    return 0;
}

void own_print_spread(const struct shell* sh, char const* what, const struct app_hist* h)
{
    if (h->count == 0) {
        shell_print(sh, "%s: none", what);
        return;
    }
    if (APP_HIST_BINS == 1) {
        shell_print(
            sh,
            "%s: min %" PRId64 " / max %" PRId64 " ns over %u, mean %" PRId64,
            what,
            h->min_ns,
            h->max_ns,
            h->count,
            h->sum_ns / (int64_t)h->count);
        return;
    }
    shell_print(
        sh,
        "%s: min %" PRId64 " / median %" PRId64 "..%" PRId64 " / max %" PRId64 " ns over %u, mean %" PRId64,
        what,
        h->min_ns,
        own_median_of(h),
        own_median_of(h) + h->step_ns,
        h->max_ns,
        h->count,
        h->sum_ns / (int64_t)h->count);
}

static int cmd_mac(const struct shell* sh, size_t argc, char** argv)
{
    struct app_mac_stats s;

    ARG_UNUSED(argc);
    ARG_UNUSED(argv);
    app_mac_get(&s);
    shell_print(
        sh,
        "address %02x:%02x:%02x:%02x:%02x:%02x",
        s.address[0],
        s.address[1],
        s.address[2],
        s.address[3],
        s.address[4],
        s.address[5]);
    shell_print(
        sh,
        "link %s %u Mb/s %s; ups %u downs %u",
        s.link_up ? "up" : "down",
        s.mbps,
        s.full_duplex ? "full" : "half",
        s.link_ups,
        s.link_downs);
    shell_print(
        sh,
        "rx: frames %u errors %u no-stamp %u stamp-dropped %u stray-contexts %u"
        " context-waits %u ring-peak %u suspends %u other %u",
        s.rx_frames,
        s.rx_errors,
        s.rx_no_stamp,
        s.rx_stamp_dropped,
        s.rx_stray_contexts,
        s.rx_context_waits,
        s.rx_ring_peak,
        s.rx_suspends,
        s.other_frames);
    shell_print(sh, "tx: frames %u ring-full %u errors %u ring-peak %u", s.tx_frames, s.tx_ring_full, s.tx_errors, s.tx_ring_peak);
    shell_print(
        sh, "faults: bus-errors %u resets %u mtl-missed %u mtl-overflow %u", s.bus_errors, s.resets, s.mtl_missed, s.mtl_overflow);
    shell_print(sh, "to the control thread: queued %u dropped %u", s.control_sent, s.control_dropped);
    shell_print(
        sh,
        "shed: adp %u aecp %u acmp %u other %u; kept dropped %u; wakes behind %u; no block %u",
        s.shed_adp,
        s.shed_aecp,
        s.shed_acmp,
        s.shed_other,
        s.kept_dropped,
        s.behind_wakes,
        s.no_block);
    return 0;
}

static int cmd_wake(const struct shell* sh, size_t argc, char** argv)
{
    static struct app_wake_stats s;

    ARG_UNUSED(argc);
    ARG_UNUSED(argv);
    app_wake_take(&s);
    shell_print(sh, "wakes %u, timer expiries missed %u", s.wakes, s.missed);
    own_print_spread(sh, "work, every wake", &s.work);
    own_print_spread(sh, "work, wakes whose media step ran", &s.media_work);
    return 0;
}

static int cmd_time(const struct shell* sh, size_t argc, char** argv)
{
    int64_t now = app_ptp_now_ns();

    ARG_UNUSED(argc);
    ARG_UNUSED(argv);
    shell_print(sh, "ptp %" PRId64 ".%09" PRId64 " rate %.9f", now / 1000000000, now % 1000000000, app_ptp_rate());
    return 0;
}

static int cmd_phy(const struct shell* sh, size_t argc, char** argv)
{
    if (argc < 2) {
        shell_error(sh, "eth phy on|off");
        return -EINVAL;
    }
    app_phy_power(strcmp(argv[1], "on") == 0);
    return 0;
}

static int cmd_step(const struct shell* sh, size_t argc, char** argv)
{
    if (argc < 2) {
        shell_error(sh, "eth step <ns>");
        return -EINVAL;
    }
    app_clock_step(strtoll(argv[1], NULL, 10));
    return 0;
}

static int cmd_burn(const struct shell* sh, size_t argc, char** argv)
{
    if (argc < 3) {
        shell_error(sh, "eth burn <us per wake> <seconds>");
        return -EINVAL;
    }
    app_bench_burn((uint32_t)strtoul(argv[1], NULL, 10), (uint32_t)strtoul(argv[2], NULL, 10));
    return 0;
}

static int cmd_cpu(const struct shell* sh, size_t argc, char** argv)
{
    static uint64_t last_busy;
    static uint64_t last_all;
    k_thread_runtime_stats_t now;

    ARG_UNUSED(argc);
    ARG_UNUSED(argv);
    if (k_thread_runtime_stats_all_get(&now) != 0) {
        return -ENOEXEC;
    }
    uint64_t busy = now.total_cycles - last_busy;
    uint64_t all = now.execution_cycles - last_all;

    last_busy = now.total_cycles;
    last_all = now.execution_cycles;
    shell_print(
        sh,
        "cpu: busy %" PRIu64 " of %" PRIu64 " cycles, %u per 1000",
        busy,
        all,
        all == 0 ? 0 : (unsigned int)(busy * 1000 / all));
    return 0;
}

static int cmd_gptp(const struct shell* sh, size_t argc, char** argv)
{
    char const* text = app_gptp_report();

    ARG_UNUSED(argc);
    ARG_UNUSED(argv);
    shell_print(sh, "%s", text != NULL ? text : "gPTP is not running");
    return 0;
}

static int cmd_offsets(const struct shell* sh, size_t argc, char** argv)
{
    static struct app_gptp_offsets s;

    ARG_UNUSED(argc);
    ARG_UNUSED(argv);
    app_gptp_offsets_take(&s);
    if (s.count == 0) {
        shell_print(sh, "offsets: none");
        return 0;
    }
    shell_print(
        sh,
        "offset ns: min %" PRId64 " / mean %" PRId64 " / max %" PRId64 " over %u",
        s.min_ns,
        s.sum_ns / (int64_t)s.count,
        s.max_ns,
        s.count);
    own_print_spread(sh, "|offset|", &s.abs_offset);
    return 0;
}

/* From entry argv[1], or from the start, as long as there are entries. */
static uint32_t first_of(size_t argc, char** argv)
{
    return argc > 1 ? (uint32_t)strtoul(argv[1], NULL, 10) : 0;
}

static int cmd_anchors(const struct shell* sh, size_t argc, char** argv)
{
    struct app_gptp_anchor a;

    for (uint32_t i = first_of(argc, argv); app_gptp_anchor_at(i, &a); i++) {
        shell_print(
            sh,
            "A %u %" PRId64 " %" PRId64 " %.12f %" PRIu64 " %" PRIu64,
            i,
            a.local_ns,
            a.master_ns,
            a.rate,
            a.lse_ticks,
            a.lse_cycles);
    }
    return 0;
}

static int cmd_lsedump(const struct shell* sh, size_t argc, char** argv)
{
    struct app_lse_sample l;

    for (uint32_t i = first_of(argc, argv); app_lse_sample_at(i, &l); i++) {
        shell_print(sh, "L %u %" PRId64 " %" PRIu64 " %" PRIu64, i, l.ptp_ns, l.ticks, l.cycles);
    }
    return 0;
}

static int cmd_steps(const struct shell* sh, size_t argc, char** argv)
{
    struct app_lse_step st;

    for (uint32_t i = first_of(argc, argv); app_lse_step_at(i, &st); i++) {
        shell_print(sh, "S %u %" PRId64 " %" PRId64, i, st.ptp_ns, st.delta_ns);
    }
    return 0;
}

static void print_lse_status(const struct shell* sh)
{
    struct app_lse_status s;

    app_lse_get(&s);
    shell_print(
        sh,
        "LSE %s, drive %u, capture %s, feed-forward %s",
        s.ready ? "ready" : "not ready",
        s.drive,
        s.running ? "running" : "off",
        s.feed_forward ? "on" : "off");
    shell_print(
        sh,
        "captures %" PRIu64 " lost %" PRIu64 " glitches %" PRIu64 "; main clock by the LSE %.3f ppm (10 ms)",
        s.captures,
        s.losses,
        s.glitches,
        s.rate_ppm);
    shell_print(
        sh, "logged: LSE %u, anchors %u, steps %u", app_lse_samples_written(), app_gptp_anchors_written(), app_lse_steps_written());
}

/* Room for two histograms, shared by the commands that print them: the
 * shell runs one command at a time.
 */
static struct app_hist hist_a;
static struct app_hist hist_b;

static int cmd_lse(const struct shell* sh, size_t argc, char** argv)
{
    ARG_UNUSED(argc);
    ARG_UNUSED(argv);
    print_lse_status(sh);
    app_lse_take_changes(&hist_a, &hist_b);
    own_print_spread(sh, "rate change between 1 ms windows, ppb", &hist_a);
    own_print_spread(sh, "rate change between 10 ms windows, ppb", &hist_b);
    return 0;
}

static int cmd_feedforward(const struct shell* sh, size_t argc, char** argv)
{
    if (argc < 2) {
        shell_error(sh, "eth feedforward on|off");
        return -EINVAL;
    }
    app_lse_set_feed_forward(strcmp(argv[1], "on") == 0);
    print_lse_status(sh);
    return 0;
}

static int cmd_pdelay(const struct shell* sh, size_t argc, char** argv)
{
    struct app_pdelay_stats s;

    ARG_UNUSED(argc);
    ARG_UNUSED(argv);
    app_pdelay_take(&s, &hist_a);
    shell_print(
        sh,
        "pdelay answers %u, refused %u, no stamp %u, given up %u, corrected %u, overtaken %u",
        s.answers,
        s.refused,
        s.no_stamp,
        s.given_up,
        s.corrected,
        s.overtaken);
    own_print_spread(sh, "turnaround t3 - t2", &hist_a);
    return 0;
}

static uint32_t probe_median(const struct app_probe_stats* p)
{
    uint32_t seen = 0;

    for (uint32_t i = 0; i < APP_PROBE_BINS; i++) {
        seen += p->bins[i];
        if (seen * 2 >= p->count) {
            return i * p->step_cycles;
        }
    }
    return 0;
}

/* Cycles to ns at the probe clock. */
static uint64_t probe_ns(uint64_t cycles, uint32_t hz)
{
    return cycles * 1000000000ULL / hz;
}

static void print_probe(const struct shell* sh, const struct app_probe_stats* p, uint32_t hz, int64_t window_ms)
{
    if (p->count == 0) {
        shell_print(sh, "%s: none", p->name);
        return;
    }
    uint64_t total_ns = probe_ns(p->sum_cycles, hz) * p->every;
    shell_print(
        sh,
        "%s: min %" PRIu64 " / median %" PRIu64 "..%" PRIu64 " / max %" PRIu64 " ns over %u (1 in %u), mean %" PRIu64
        ", total %" PRIu64 " us, %" PRIu64 " per 10000 of the time",
        p->name,
        probe_ns(p->min_cycles, hz),
        probe_ns(probe_median(p), hz),
        probe_ns(probe_median(p) + p->step_cycles, hz),
        probe_ns(p->max_cycles, hz),
        p->count,
        p->every,
        total_ns / ((uint64_t)p->count * p->every),
        total_ns / 1000,
        window_ms > 0 ? total_ns / ((uint64_t)window_ms * 100) : 0);
}

/* Each probe since the last time, cleared; first an empty probe timed
 * a thousand times, for what a probe itself costs.
 */
static int cmd_probes(const struct shell* sh, size_t argc, char** argv)
{
    static struct app_probe_stats p;
    static int64_t last_ms;
    int64_t now_ms = k_uptime_get();
    int64_t window_ms = last_ms != 0 ? now_ms - last_ms : 0;
    uint32_t hz = app_probe_hz();

    ARG_UNUSED(argc);
    ARG_UNUSED(argv);
    for (int i = 0; i < 1000; i++) {
        app_probe_overhead_sample();
    }
    last_ms = now_ms;
    shell_print(sh, "window %" PRId64 " ms, %u Hz", window_ms, hz);
    for (uint32_t i = 0; i < app_probe_count(); i++) {
        app_probe_take(i, &p);
        print_probe(sh, &p, hz, window_ms);
    }
    return 0;
}

static int cmd_alloc(const struct shell* sh, size_t argc, char** argv)
{
    ARG_UNUSED(argc);
    ARG_UNUSED(argv);
    struct app_alloc_caught c;

    shell_print(
        sh,
        "alloc guard %s, %s, frees since %u",
        app_alloc_guard_armed() ? "armed" : "not armed",
        app_alloc_guard_counting() ? "counting" : "panics",
        app_alloc_guard_frees_after());
    for (uint32_t i = 0; app_alloc_guard_caught(i, &c); i++) {
        shell_print(
            sh,
            "caught %s from %p on %s: %u times, last %u bytes",
            c.what,
            c.caller,
            c.thread ? c.thread : "?",
            c.count,
            c.last_bytes);
    }
    return 0;
}

SHELL_SUBCMD_SET_CREATE(eth_commands, (eth));
SHELL_CMD_REGISTER(eth, &eth_commands, "the own Ethernet loop", NULL);

SHELL_SUBCMD_ADD((eth), anchors, NULL, "[from] the Sync anchors: index, local, master, rate", cmd_anchors, 1, 1);
SHELL_SUBCMD_ADD((eth), lse, NULL, "the LSE, and its rate changes, cleared", cmd_lse, 1, 0);
SHELL_SUBCMD_ADD((eth), lsedump, NULL, "[from] the LSE log: index, ptp, ticks, cycles", cmd_lsedump, 1, 1);
SHELL_SUBCMD_ADD((eth), steps, NULL, "[from] the clock's steps: index, ptp, delta", cmd_steps, 1, 1);
SHELL_SUBCMD_ADD((eth), mac, NULL, "driver counters and link", cmd_mac, 1, 0);
SHELL_SUBCMD_ADD((eth), wake, NULL, "loop wakes and work, cleared", cmd_wake, 1, 0);
SHELL_SUBCMD_ADD((eth), time, NULL, "the PTP clock", cmd_time, 1, 0);
SHELL_SUBCMD_ADD((eth), phy, NULL, "on|off: power the PHY", cmd_phy, 2, 0);
SHELL_SUBCMD_ADD((eth), step, NULL, "<ns>: step the PTP clock, for the bench", cmd_step, 2, 0);
SHELL_SUBCMD_ADD((eth), burn, NULL, "<us> <s>: a forced overload, us busy per wake, for the bench", cmd_burn, 3, 0);
SHELL_SUBCMD_ADD((eth), feedforward, NULL, "on|off: divide the PTP clock's rate by the LSE's", cmd_feedforward, 2, 0);
SHELL_SUBCMD_ADD((eth), cpu, NULL, "busy share since the last time", cmd_cpu, 1, 0);
SHELL_SUBCMD_ADD((eth), gptp, NULL, "the gPTP port", cmd_gptp, 1, 0);
SHELL_SUBCMD_ADD((eth), alloc, NULL, "the allocation guard", cmd_alloc, 1, 0);
SHELL_SUBCMD_ADD((eth), probes, NULL, "the cycle-counter probes, cleared", cmd_probes, 1, 0);
SHELL_SUBCMD_ADD((eth), pdelay, NULL, "the loop's Pdelay answers, turnarounds cleared", cmd_pdelay, 1, 0);
SHELL_SUBCMD_ADD((eth), offsets, NULL, "time against the grandmaster, cleared", cmd_offsets, 1, 0);
