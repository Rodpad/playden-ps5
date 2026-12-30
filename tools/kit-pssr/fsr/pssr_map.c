/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "pssr_map.h"

#include <math.h>
#include <string.h>

float pssr_quality_ratio(uint32_t quality) {
  switch (quality) {
    case 0: return 1.0f;
    case 1: return 1.5f;
    case 2: return 1.7f;
    case 3: return 2.0f;
    case 4: return 3.0f;
    default: return 0.0f;
  }
}

float pssr_mode_ratio(const PssrScales *scales, uint32_t quality) {
  static const PssrPreset presets[] = {PSSR_NATIVE, PSSR_QUALITY, PSSR_BALANCED, PSSR_PERFORMANCE,
                                       PSSR_ULTRA_PERFORMANCE};
  return quality < sizeof(presets) / sizeof(presets[0]) ?
      pssr_scale(scales, presets[quality], pssr_quality_ratio(quality)) : 0.0f;
}

float pssr_ratio_answer(const PssrScales *scales, uint32_t quality) {
  const float ratio = pssr_mode_ratio(scales, quality);
  if (!scales || scales->fixed == 0.0f) return ratio;
  if (quality == 0) return 1.0f;
  return quality == 4 ? ratio * 1.0001f : ratio;
}

bool pssr_render_resolution(const PssrScales *scales, uint32_t quality, uint32_t display_width, uint32_t display_height,
                            uint32_t *width, uint32_t *height) {
  const float ratio = pssr_mode_ratio(scales, quality);
  if (ratio == 0.0f) return false;
  *width = (uint32_t)((float)display_width / ratio);
  *height = (uint32_t)((float)display_height / ratio);
  return true;
}

int32_t pssr_jitter_phase_count(uint32_t render_width, uint32_t display_width) {
  if (!render_width) return 0;
  const float ratio = (float)display_width / (float)render_width;
  return (int32_t)(8.0f * ratio * ratio);
}

/* The Halton sequence FSR jitters the camera with. */
static float halton(int32_t index, int32_t base) {
  float fraction = 1.0f, result = 0.0f;
  for (int32_t i = index; i > 0;) {
    fraction /= (float)base;
    result += fraction * (float)(i % base);
    i = (int32_t)floorf((float)i / (float)base);
  }
  return result;
}

bool pssr_jitter_offset(int32_t index, int32_t count, float *x, float *y) {
  if (count <= 0 || index < 0) return false;
  *x = halton(index % count + 1, 2) - 0.5f;
  *y = halton(index % count + 1, 3) - 0.5f;
  return true;
}

/* A game that turns its depth around gives FSR the two distances swapped, and one without a far plane gives FLT_MAX
 * or infinity for it. PSSR refuses a frame without two sound distances; a game that gives none gets common ones. */
static void map_planes(float a, float b, float *near_plane, float *far_plane) {
  *near_plane = 0.1f;
  *far_plane = 1000.0f;
  if (isnan(a) || isnan(b)) return;
  const float low = fminf(a, b), high = fmaxf(a, b);
  if (!(low > 0.0f) || !(high > low) || low > 1e30f) return;
  *near_plane = low;
  *far_plane = fminf(high, low * 1e6f);
}

bool pssr_map_frame(const ffxCreateUpscale *context, const ffxDispatchUpscale *dispatch, const ffxPoint *previous_jitter,
                    PssrFrame *out) {
  memset(out, 0, sizeof(*out));
  /* A debug view is FSR's own picture. */
  if (dispatch->flags & FFX_UPSCALE_DRAW_DEBUG_VIEW) return false;
  if (!dispatch->command_list || !dispatch->color.resource || !dispatch->depth.resource ||
      !dispatch->motion.resource || !dispatch->output.resource)
    return false;
  out->render_width = dispatch->render_size.width ? dispatch->render_size.width : dispatch->color.width;
  out->render_height = dispatch->render_size.height ? dispatch->render_size.height : dispatch->color.height;
  const bool named = dispatch->upscale_size.width && dispatch->upscale_size.height;
  out->output_width = named ? dispatch->upscale_size.width : context->max_upscale.width;
  out->output_height = named ? dispatch->upscale_size.height : context->max_upscale.height;
  if (!out->render_width || !out->render_height || out->render_width > out->output_width ||
      out->render_height > out->output_height)
    return false;

  out->jitter[0] = dispatch->jitter.x;
  out->jitter[1] = dispatch->jitter.y;
  out->motion_scale[0] = dispatch->motion_scale.x;
  out->motion_scale[1] = dispatch->motion_scale.y;
  if (context->flags & FFX_UPSCALE_DISPLAY_RESOLUTION_MOTION) {
    /* The scale turns these vectors into output pixels. */
    out->motion_scale[0] *= (float)out->render_width / (float)out->output_width;
    out->motion_scale[1] *= (float)out->render_height / (float)out->output_height;
    out->shrink_motion = out->render_width != out->output_width || out->render_height != out->output_height;
  }
  /* FSR takes (previous - current) jitter back out of vectors that hold it. */
  if ((context->flags & FFX_UPSCALE_MOTION_JITTER_CANCELLATION) && !dispatch->reset) {
    out->motion_offset[0] = dispatch->jitter.x - previous_jitter->x;
    out->motion_offset[1] = dispatch->jitter.y - previous_jitter->y;
  }
  /* FSR reads 0 as 1. */
  out->pre_exposure = dispatch->pre_exposure != 0.0f ? dispatch->pre_exposure : 1.0f;
  if (!(out->pre_exposure > 0.0f) || !isfinite(out->pre_exposure)) return false;
  map_planes(dispatch->near_plane, dispatch->far_plane, &out->near_plane, &out->far_plane);
  out->reverse_depth = (context->flags & FFX_UPSCALE_DEPTH_INVERTED) != 0;
  out->auto_exposure = (context->flags & FFX_UPSCALE_AUTO_EXPOSURE) != 0 || !dispatch->exposure.resource;
  out->reset = dispatch->reset;
  return true;
}
