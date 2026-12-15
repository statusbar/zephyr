/* Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com> */
/* SPDX-License-Identifier: MIT */

/* The bench's test streams on the shell, beside the loop's own commands:
 *   eth stream          the test stream from the Pi, cleared
 *   eth talker [n]      start the board's test stream for n frames; with no
 *                       n, its counts, cleared
 */

#include "eth_control.h"
#include "own_loop_shell.h"

#include <inttypes.h>
#include <stdlib.h>

#include <zephyr/shell/shell.h>

static int cmd_stream(const struct shell* sh, size_t argc, char** argv)
{
    static struct app_stream_stats s;

    ARG_UNUSED(argc);
    ARG_UNUSED(argv);
    app_stream_take(&s);
    shell_print(
        sh,
        "frames %u lost %u out-of-order %u no-stamp %u; counts %u..%u",
        s.frames,
        s.lost,
        s.out_of_order,
        s.no_stamp,
        s.first_count,
        s.last_count);
    own_print_spread(sh, "stamp gap", &s.gap);
    return 0;
}

static int cmd_talker(const struct shell* sh, size_t argc, char** argv)
{
    static struct app_talker_stats s;

    if (argc > 1) {
        app_talker_start((uint32_t)strtoul(argv[1], NULL, 10));
        return 0;
    }
    app_talker_take(&s);
    shell_print(
        sh,
        "sent %u late-dropped %u ring-full %u regrids %u remaining %u",
        s.sent,
        s.late_dropped,
        s.ring_full,
        s.regrids,
        s.remaining);
    own_print_spread(sh, "sent after due", &s.wake_late);
    own_print_spread(sh, "on the wire after due", &s.wire_late);
    return 0;
}

SHELL_SUBCMD_ADD((eth), stream, NULL, "test stream from the Pi, cleared", cmd_stream, 1, 0);
SHELL_SUBCMD_ADD((eth), talker, NULL, "[frames] the board's test stream", cmd_talker, 1, 1);
