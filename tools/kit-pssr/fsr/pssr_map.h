/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PLAYDEN_PSSR_MAP_H
#define PLAYDEN_PSSR_MAP_H
/* What FSR's numbers are and what PSSR takes for them: plain arithmetic, tested on any machine
 * (tests/fsr_pssr_map_test.c). */
#include "ffx_abi.h"
#include "pssr_scale.h"

/* FSR's quality modes: 0 native, 1 quality, 2 balanced, 3 performance, 4 ultra performance. 0 for another number. */
float pssr_quality_ratio(uint32_t quality);
/* The same with the player's scales (NULL for none). */
float pssr_mode_ratio(const PssrScales *scales, uint32_t quality);
/* What a game is told when it asks for a mode's ratio. Unreal Engine also takes the answers for native and ultra
 * performance as the limits of what the upscaler can do, and turns it off outside them: a fixed scale leaves native at 1
 * and gives ultra performance a hair more than itself. */
float pssr_ratio_answer(const PssrScales *scales, uint32_t quality);
bool pssr_render_resolution(const PssrScales *scales, uint32_t quality, uint32_t display_width, uint32_t display_height,
                            uint32_t *width, uint32_t *height);
int32_t pssr_jitter_phase_count(uint32_t render_width, uint32_t display_width);
bool pssr_jitter_offset(int32_t index, int32_t count, float *x, float *y);

/* One frame's numbers, as the driver's PSSR call takes them (radv_ps5_pssr.h): all in rendered pixels. */
typedef struct PssrFrame {
  uint32_t render_width, render_height;
  uint32_t output_width, output_height;
  float jitter[2];
  float motion_scale[2];
  float motion_offset[2];
  float pre_exposure;
  /* The camera's, 0 < near < far. */
  float near_plane, far_plane;
  bool reverse_depth, auto_exposure, reset;
  /* The motion vectors are the size of the output: they are scaled down to the rendered size first, where PSSR reads
   * them, and motion_scale already counts for that. */
  bool shrink_motion;
} PssrFrame;

/* previous_jitter: the last frame's, for vectors that hold the jitter (FFX_UPSCALE_MOTION_JITTER_CANCELLATION).
 * False if FSR's own checks would refuse the frame or PSSR has no equivalent. */
bool pssr_map_frame(const ffxCreateUpscale *context, const ffxDispatchUpscale *dispatch, const ffxPoint *previous_jitter,
                    PssrFrame *out);

#endif
