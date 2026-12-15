/* Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com> */
/* SPDX-License-Identifier: MIT */

/* The entity on the bench shell:
 *   entity state    the supervisor, gPTP as the stack has it, GET_AVB_INFO
 *   entity streams  each output's and each input's counters
 *   entity media    the media thread's counters since the last time, cleared
 *   entity cpu      the share of the time since the last time not idle
 *   entity memory   the entity's memory map, its room, and the heap
 *   entity mix      the input mix: each AAF input's counts, and the clips
 * A bench build adds its own (entity_bench_shell.c).
 * Thread stacks: Zephyr's own `kernel thread stacks`.
 */

#include "entity_control.h"
#include "own_loop_shell.h"

#include <inttypes.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/shell/shell.h>
#include <zephyr/sys/mem_stats.h>

/* The common C library's heap statistics (lib/libc/common/include/sys_malloc.h). */
int malloc_runtime_stats_get(struct sys_memory_stats* stats);

/* A report's text, a line at a time: the shell prints no more than a line
 * of its buffer at once.
 */
static void print_text(const struct shell* sh, char const* text)
{
    while (*text != '\0') {
        char const* end = strchr(text, '\n');
        size_t length = end != NULL ? (size_t)(end - text) : strlen(text);

        shell_print(sh, "%.*s", (int)length, text);
        text += length + (end != NULL ? 1 : 0);
    }
}

static int print_report(const struct shell* sh, enum app_report what)
{
    char const* text = app_entity_report(what);

    if (text == NULL) {
        shell_error(sh, "the entity's control thread did not answer");
        return -ENOEXEC;
    }
    print_text(sh, text);
    return 0;
}

static int cmd_state(const struct shell* sh, size_t argc, char** argv)
{
    ARG_UNUSED(argc);
    ARG_UNUSED(argv);
    return print_report(sh, APP_REPORT_STATE);
}

static int cmd_streams(const struct shell* sh, size_t argc, char** argv)
{
    ARG_UNUSED(argc);
    ARG_UNUSED(argv);
    return print_report(sh, APP_REPORT_STREAMS);
}

static void print_heap(const struct shell* sh)
{
    struct sys_memory_stats stats;

    if (malloc_runtime_stats_get(&stats) != 0) {
        return;
    }
    shell_print(
        sh, "heap: %zu bytes allocated, %zu free, %zu at most", stats.allocated_bytes, stats.free_bytes, stats.max_allocated_bytes);
}

static int cmd_mix(const struct shell* sh, size_t argc, char** argv)
{
    ARG_UNUSED(argc);
    ARG_UNUSED(argv);
    return print_report(sh, APP_REPORT_MIX);
}

static int cmd_memory(const struct shell* sh, size_t argc, char** argv)
{
    int result;

    ARG_UNUSED(argc);
    ARG_UNUSED(argv);
    result = print_report(sh, APP_REPORT_MEMORY);
    print_heap(sh);
    return result;
}

static int cmd_media(const struct shell* sh, size_t argc, char** argv)
{
    static struct app_media_stats s;

    ARG_UNUSED(argc);
    ARG_UNUSED(argv);
    app_media_take(&s);
    shell_print(
        sh,
        "packets %u, dropped 500 us late %u, media clock restarts %u, input frames drained %u, drains skipped %u",
        s.ticks,
        s.late_ticks,
        s.restarts,
        s.drained,
        s.drains_skipped);
    shell_print(
        sh,
        "start gate: anchors %u, wakes held %u, input frames let go %u, frames sent while held %u",
        s.anchors,
        s.held_wakes,
        s.held_frames,
        s.sends_held);
    shell_print(sh, "stream ring: frames %u dropped %u peak %u", s.ring_frames, s.ring_drops, s.ring_peak);
    shell_print(sh, "stream sends %u refused %u from another thread %u", s.sends, s.send_refused, s.off_loop_sends);
    own_print_spread(sh, "packet run after due", &s.late);
    return 0;
}

/* The share of the time since the last `entity cpu` that was not idle. */
static void print_cpu(const struct shell* sh, k_thread_runtime_stats_t const* now)
{
    static uint64_t last_busy;
    static uint64_t last_all;
    uint64_t busy = now->total_cycles - last_busy;
    uint64_t all = now->execution_cycles - last_all;

    last_busy = now->total_cycles;
    last_all = now->execution_cycles;
    shell_print(
        sh,
        "cpu: busy %" PRIu64 " of %" PRIu64 " cycles, %u per 1000",
        busy,
        all,
        all == 0 ? 0 : (unsigned int)(busy * 1000 / all));
}

static int cmd_cpu(const struct shell* sh, size_t argc, char** argv)
{
    k_thread_runtime_stats_t now;

    ARG_UNUSED(argc);
    ARG_UNUSED(argv);
    if (k_thread_runtime_stats_all_get(&now) != 0) {
        return -ENOEXEC;
    }
    print_cpu(sh, &now);
    return 0;
}

SHELL_SUBCMD_SET_CREATE(entity_commands, (entity));
SHELL_CMD_REGISTER(entity, &entity_commands, "the tones entity", NULL);

SHELL_SUBCMD_ADD((entity), state, NULL, "supervisor, gPTP, GET_AVB_INFO", cmd_state, 1, 0);
SHELL_SUBCMD_ADD((entity), streams, NULL, "stream counters", cmd_streams, 1, 0);
SHELL_SUBCMD_ADD((entity), media, NULL, "media thread counters, cleared", cmd_media, 1, 0);
SHELL_SUBCMD_ADD((entity), cpu, NULL, "busy share since the last time", cmd_cpu, 1, 0);
SHELL_SUBCMD_ADD((entity), memory, NULL, "memory map, room and heap", cmd_memory, 1, 0);
SHELL_SUBCMD_ADD((entity), mix, NULL, "the input mix's counters", cmd_mix, 1, 0);
