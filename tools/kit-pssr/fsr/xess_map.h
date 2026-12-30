/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PLAYDEN_XESS_MAP_H
#define PLAYDEN_XESS_MAP_H
/* What XeSS's numbers are, and one of its frames in FSR's records, which pssr_map.c takes: plain arithmetic, tested on
 * any machine (tests/fsr_pssr_map_test.cpp). */
#include "ffx_abi.h"
#include "pssr_scale.h"
#include "xess_abi.h"

/* What a quality mode divides the output size by. XeSS 1.3 gave the names lower resolutions than before; legacy has
 * the older ones. 0 for another number. */
float xess_quality_ratio(int32_t quality, bool legacy);
/* The size to draw at, rounded up as XeSS does. The player's scales come before the mode's (NULL for none). */
bool xess_render_resolution(const PssrScales *scales, int32_t quality, bool legacy, XessSize output, XessSize *render);

/* The scales a game set for its context (xessSetJitterScale and the like). */
typedef struct XessScales {
  float jitter[2], motion[2];
  float exposure;
} XessScales;

/* False for a frame that only XeSS itself can do: motion in normalised coordinates, or a picture that does not start
 * at the corner of its texture. depth may be missing then as now: XeSS needs none with motion at the output's size. */
bool xess_map_frame(const XessInit *init, const XessScales *scales, const XessExecute *execute,
                    ffxCreateUpscale *context, ffxDispatchUpscale *dispatch);

#endif
