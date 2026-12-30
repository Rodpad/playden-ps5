/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PLAYDEN_FSR_ORIGINAL_H
#define PLAYDEN_FSR_ORIGINAL_H
/* The game's own amd_fidelityfx_*.dll, which this library stands in for. */
#include "ffx_abi.h"

typedef struct FfxLibrary {
  ffxCreateContextFn create;
  ffxDestroyContextFn destroy;
  ffxConfigureFn configure;
  ffxQueryFn query;
  ffxDispatchFn dispatch;
} FfxLibrary;

/* Loads it on the first call; NULL if the game has none. */
const FfxLibrary *ffx_original(void);

/* The runtime's log. */
void fsr_log(const char *format, ...) __attribute__((format(printf, 1, 2)));

#endif
