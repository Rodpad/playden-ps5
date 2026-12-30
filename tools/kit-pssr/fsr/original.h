/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PLAYDEN_FSR_ORIGINAL_H
#define PLAYDEN_FSR_ORIGINAL_H
/* The game's own library (amd_fidelityfx_*.dll, libxess.dll), which this one stands in for under the same name. */
#include <stdbool.h>
#include <wchar.h>

#include "pssr_scale.h"

/* Where the game has it. False if the game has none. */
bool original_path(wchar_t *path, unsigned length);
/* Loads it, as an HMODULE: once per process, by the caller. siblings: the libraries (a pattern) it looks for beside
 * itself. NULL if the game has none. */
void *original_load(const wchar_t *siblings);

/* The player's scales (PW_PSSR_SCALE), read once. */
const PssrScales *player_scales(void);
/* The runtime's log. */
void fsr_log(const char *format, ...) __attribute__((format(printf, 1, 2)));

#endif
