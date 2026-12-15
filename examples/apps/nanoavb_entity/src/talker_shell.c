/* Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com> */
/* SPDX-License-Identifier: MIT */

/* The talker on the shell, for the bench: `talker start`, `talker stop`,
 * and `talker stats`, which prints the talker's counters and clears them.
 *
 * Durations are counted in cycles of the system clock and printed as
 * nanoseconds of that clock, so they carry its error.
 */

#include "talker_control.h"

#include <inttypes.h>

#include <zephyr/kernel.h>
#include <zephyr/shell/shell.h>

static uint64_t cycles_to_ns(uint64_t cycles)
{
    return cycles * NSEC_PER_SEC / sys_clock_hw_cycles_per_sec();
}

static uint64_t mean(const struct app_talker_spread* spread, uint32_t count)
{
    return count == 0 ? 0 : spread->sum / count;
}

static void print_counts(const struct shell* sh, const struct app_talker_stats* stats)
{
    int64_t span_ns = stats->last_launch_ns - stats->first_launch_ns;
    int64_t expected = stats->sent == 0 ? 0 : span_ns / 125000 + 1;

    shell_print(sh, "talker: %s", stats->running ? "running" : "stopped");
    shell_print(
        sh,
        "sent %u  dropped %u  send errors %u  clock steps %u  opportunities %u"
        "  missed %u",
        stats->sent,
        stats->dropped,
        stats->send_errors,
        stats->clock_steps,
        stats->opportunities,
        stats->missed_opportunities);
    shell_print(sh, "first to last launch time %" PRId64 " ns: %" PRId64 " launch times", span_ns, expected);
    shell_print(sh, "latest dropped packet %" PRId64 " ns late", stats->dropped_late_max_ns);
}

static void print_late(const struct shell* sh, const struct app_talker_stats* stats)
{
    if (stats->sent == 0) {
        return;
    }
    shell_print(
        sh,
        "late ns: min %u  mean %" PRIu64 "  max %u",
        stats->late_ns.min,
        mean(&stats->late_ns, stats->sent),
        stats->late_ns.max);
    shell_fprintf(sh, SHELL_NORMAL, "late counts by %d ns:", APP_TALKER_LATE_STEP_NS);
    for (int i = 0; i < APP_TALKER_LATE_COUNTS; i++) {
        shell_fprintf(sh, SHELL_NORMAL, " %u", stats->late_counts[i]);
    }
    shell_fprintf(sh, SHELL_NORMAL, "\n");
}

static void print_spread(const struct shell* sh, char const* name, const struct app_talker_spread* cycles, uint32_t count)
{
    if (count == 0) {
        return;
    }
    shell_print(
        sh,
        "%s ns: min %" PRIu64 "  mean %" PRIu64 "  max %" PRIu64,
        name,
        cycles_to_ns(cycles->min),
        cycles_to_ns(mean(cycles, count)),
        cycles_to_ns(cycles->max));
}

/* The share of the time since the last `talker stats` that was not idle. */
static void print_cpu(const struct shell* sh)
{
    static uint64_t last_busy;
    static uint64_t last_all;
    k_thread_runtime_stats_t now;

    if (k_thread_runtime_stats_all_get(&now) != 0) {
        return;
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
}

static int cmd_stats(const struct shell* sh, size_t argc, char** argv)
{
    struct app_talker_stats stats;

    ARG_UNUSED(argc);
    ARG_UNUSED(argv);
    if (!app_talker_take_stats(&stats)) {
        shell_error(sh, "the talker's thread did not answer");
        return -ENOEXEC;
    }
    print_counts(sh, &stats);
    print_late(sh, &stats);
    print_spread(sh, "fill", &stats.fill_cycles, stats.sent);
    print_spread(sh, "send", &stats.send_cycles, stats.sent);
    print_cpu(sh);
    return 0;
}

static int cmd_start(const struct shell* sh, size_t argc, char** argv)
{
    ARG_UNUSED(argc);
    ARG_UNUSED(argv);
    if (!app_talker_start()) {
        shell_error(sh, "not started: no destination address yet, or no PTP clock");
        return -ENOEXEC;
    }
    shell_print(sh, "started");
    return 0;
}

static int cmd_stop(const struct shell* sh, size_t argc, char** argv)
{
    ARG_UNUSED(argc);
    ARG_UNUSED(argv);
    app_talker_stop();
    shell_print(sh, "stopped");
    return 0;
}

SHELL_STATIC_SUBCMD_SET_CREATE(
    talker_commands,
    SHELL_CMD(start, NULL, "start the AAF stream", cmd_start),
    SHELL_CMD(stop, NULL, "stop the AAF stream", cmd_stop),
    SHELL_CMD(stats, NULL, "print the counters and clear them", cmd_stats),
    SHELL_SUBCMD_SET_END);

SHELL_CMD_REGISTER(talker, &talker_commands, "the entity's AAF talker", NULL);
