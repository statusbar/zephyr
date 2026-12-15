/* Copyright 2026 Jeff Koftinoff <jeff.koftinoff@statusbar.com> */
/* SPDX-License-Identifier: MIT */

/* What an application's shell commands share with the loop's. */

#ifndef OWN_LOOP_SHELL_H_
#define OWN_LOOP_SHELL_H_

#include "own_loop.h"

#include <zephyr/shell/shell.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The lower edge of the bin holding the middle reading of @p h. */
int64_t own_median_of(const struct app_hist* h);

/* @p h as "what: min / median / max ns over count, mean". */
void own_print_spread(const struct shell* sh, char const* what, const struct app_hist* h);

#ifdef __cplusplus
}
#endif

#endif /* OWN_LOOP_SHELL_H_ */
