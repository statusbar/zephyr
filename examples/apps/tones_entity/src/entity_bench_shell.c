/* Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com> */
/* SPDX-License-Identifier: MIT */

/* The bench's own entity commands, for a bench build (APP_BENCH,
 * CMakeLists.txt), beside entity_shell.c's:
 *   entity steps     each received stream's timestamp steps, cleared
 *   entity repeats   received frames that repeat a sequence number, cleared
 *   entity tx        the streams we send, at the queue and as sent, cleared
 *   entity cut [arm] where channel 0 of the AAF in and out fell silent
 *   entity timeline  the first 12 s after the first received frame
 *   entity bench     the kit's tones made on their own, timed (eth probes)
 */

#include "entity_control.h"
#include "h7_mac_board.h"

#include <stdlib.h>
#include <string.h>

#include <zephyr/shell/shell.h>

static int cmd_bench(const struct shell* sh, size_t argc, char** argv)
{
    uint32_t packets = argc > 1 ? (uint32_t)strtoul(argv[1], NULL, 10) : 1000U;

    app_bench_tones(packets);
    shell_print(sh, "tones made for %u packets: see `eth probes`", packets);
    return 0;
}

static int cmd_steps(const struct shell* sh, size_t argc, char** argv)
{
    static struct app_step_stats s[APP_STEP_STREAMS];
    uint32_t const n = app_steps_take(s, APP_STEP_STREAMS);

    ARG_UNUSED(argc);
    ARG_UNUSED(argv);
    for (uint32_t i = 0; i < n; ++i) {
        shell_print(
            sh,
            "stream ..%08x: frames %u gaps %u repeats %u step %u..%u ns change max %u ns",
            s[i].id_low,
            s[i].frames,
            s[i].seq_gaps,
            s[i].seq_repeats,
            s[i].step_min,
            s[i].step_max,
            s[i].change_max);
        shell_print(
            sh,
            "  change us <=1 %u <=2 %u <=5 %u <=10 %u <=50 %u <=500 %u <=2000 %u more %u",
            s[i].bins[0],
            s[i].bins[1],
            s[i].bins[2],
            s[i].bins[3],
            s[i].bins[4],
            s[i].bins[5],
            s[i].bins[6],
            s[i].bins[7]);
    }
    return 0;
}

static int cmd_repeats(const struct shell* sh, size_t argc, char** argv)
{
    static struct app_repeat r[APP_REPEAT_LOG];
    uint32_t seen = 0;
    uint32_t const n = app_repeats_take(r, &seen);

    ARG_UNUSED(argc);
    ARG_UNUSED(argv);
    shell_print(sh, "repeats %u, kept %u", seen, n);
    for (uint32_t i = 0; i < n; ++i) {
        shell_print(
            sh,
            "  ..%08x seq %u slot %u after slot %u, stamp %d ns after",
            r[i].id_low,
            r[i].seq,
            r[i].slot,
            r[i].slot_before,
            r[i].stamp_after_ns);
    }
    return 0;
}

static int cmd_tx(const struct shell* sh, size_t argc, char** argv)
{
    static struct app_tx_stats s[APP_STEP_STREAMS];
    uint32_t const n = app_tx_take(s, APP_STEP_STREAMS);

    ARG_UNUSED(argc);
    ARG_UNUSED(argv);
    shell_print(sh, "MAC sent well (MMC, since its reset): %u", h7_mac_board_mmc_tx_good());
    for (uint32_t i = 0; i < n; ++i) {
        shell_print(
            sh,
            "stream ..%08x: queued %u repeats %u gaps %u; sent %u repeats %u gaps %u behind %u",
            s[i].id_low,
            s[i].queued,
            s[i].queued_repeats,
            s[i].queued_gaps,
            s[i].sent,
            s[i].sent_repeats,
            s[i].sent_gaps,
            s[i].sent_behind);
    }
    return 0;
}

static int cmd_cut(const struct shell* sh, size_t argc, char** argv)
{
    struct app_cut c;

    if (argc > 1 && strcmp(argv[1], "arm") == 0) {
        app_cut_arm();
        shell_print(sh, "cut armed");
        return 0;
    }
    app_cut_take(&c);
    shell_print(
        sh,
        "cut: rx %s at %u, tx %s at %u, tx - rx %d ns; looked at rx %u tx %u, peak rx %d tx %d",
        c.rx_cut ? "seen" : "not seen",
        c.rx_at,
        c.tx_cut ? "seen" : "not seen",
        c.tx_at,
        (int32_t)(c.tx_at - c.rx_at),
        c.rx_frames,
        c.tx_frames,
        c.rx_peak,
        c.tx_peak);
    return 0;
}

static int cmd_timeline(const struct shell* sh, size_t argc, char** argv)
{
    static struct app_timeline_bucket b[APP_TIMELINE_BUCKETS];
    uint32_t const n = app_timeline_take(b, APP_TIMELINE_BUCKETS);

    ARG_UNUSED(argc);
    ARG_UNUSED(argv);
    for (uint32_t i = 0; i < n; ++i) {
        if (b[i].packets == 0 && b[i].drained == 0) {
            continue;
        }
        shell_print(
            sh,
            "%4u ms: packets %u late %u lateness %d..%d us drained %u",
            i * 100,
            b[i].packets,
            b[i].late,
            b[i].late_min_us,
            b[i].late_max_us,
            b[i].drained);
    }
    return 0;
}

SHELL_SUBCMD_ADD((entity), steps, NULL, "received streams' timestamp steps, cleared", cmd_steps, 1, 0);
SHELL_SUBCMD_ADD((entity), repeats, NULL, "received frames that repeat a sequence number, cleared", cmd_repeats, 1, 0);
SHELL_SUBCMD_ADD((entity), tx, NULL, "the streams we send, at the queue and as sent, cleared", cmd_tx, 1, 0);
SHELL_SUBCMD_ADD((entity), cut, NULL, "[arm]: where channel 0 of the AAF in and out fell silent", cmd_cut, 1, 1);
SHELL_SUBCMD_ADD((entity), timeline, NULL, "the first 12 s after the first received frame, per 100 ms", cmd_timeline, 1, 0);
SHELL_SUBCMD_ADD((entity), bench, NULL, "[packets]: the tones alone, timed", cmd_bench, 1, 1);
