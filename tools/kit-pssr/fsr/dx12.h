/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PLAYDEN_FSR_DX12_H
#define PLAYDEN_FSR_DX12_H
/* PSSR on a Direct3D 12 device of vkd3d-proton: the upscale recorded in the game's own command list. */
#include "pssr_map.h"

typedef struct PssrDevice PssrDevice;

/* NULL if PSSR cannot run there (no PS5 Pro mode, another driver, no vkd3d-proton), with the reason logged. The
 * first context is made at once, for an output of that size, so that a lack of memory shows here. */
PssrDevice *pssr_device_open(void *d3d12_device, uint32_t output_width, uint32_t output_height);
/* Once the GPU no longer uses what was recorded, as FSR asks of a game that destroys a context. */
void pssr_device_close(PssrDevice *device);

/* Records one frame. False if nothing of it was recorded but state changes that cancel out: the caller then has FSR
 * do it. */
bool pssr_device_dispatch(PssrDevice *device, const ffxDispatchUpscale *dispatch, const PssrFrame *frame);

#endif
