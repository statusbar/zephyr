/* Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com> */
/* SPDX-License-Identifier: MIT */

/* The bench's PC sampler (pc_sampler.cpp) on the shell, for a bench build
 * (OWN_LOOP_BENCH, own_loop.cmake):
 *   eth pcs on|callers <from> <to>|off|top [n]
 */

#include "own_loop.h"

#include <stdlib.h>
#include <string.h>

#include <zephyr/shell/shell.h>

static void print_pcs_threads(const struct shell* sh, uint32_t total)
{
    uint32_t samples;
    char const* name;

    for (uint32_t i = 0; (name = app_pcs_thread(i, &samples)) != NULL; i++) {
        shell_print(sh, "thread %s: %u samples, %u per 1000", name, samples, total ? samples * 1000U / total : 0U);
    }
}

/* on: clear and start; callers <from> <to>: the same, counting the callers
 * of the code in [from, to) (hex); off: stop; top [n]: stop, then the
 * threads and the n fullest buckets (taken out as they are printed).
 */
static int cmd_pcs(const struct shell* sh, size_t argc, char** argv)
{
    uint32_t total, outside, address, samples;
    uint32_t n = argc > 2 ? (uint32_t)strtoul(argv[2], NULL, 10) : 60U;

    if (strcmp(argv[1], "on") == 0) {
        app_pcs_start();
        return 0;
    }
    if (strcmp(argv[1], "callers") == 0 && argc > 3) {
        app_pcs_start_callers((uint32_t)strtoul(argv[2], NULL, 16), (uint32_t)strtoul(argv[3], NULL, 16));
        return 0;
    }
    app_pcs_stop();
    if (strcmp(argv[1], "top") != 0) {
        return 0;
    }
    app_pcs_totals(&total, &outside);
    shell_print(sh, "samples %u, outside the program text %u", total, outside);
    print_pcs_threads(sh, total);
    for (uint32_t i = 0; i < n && app_pcs_take_top(&address, &samples); i++) {
        shell_print(sh, "pc 0x%08x %u", address, samples);
    }
    return 0;
}

SHELL_SUBCMD_ADD((eth), pcs, NULL, "on|callers <from> <to>|off|top [n]: the PC sampler", cmd_pcs, 2, 2);
