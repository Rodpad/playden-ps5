/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "xess_map.h"

#include <math.h>
#include <string.h>

float xess_quality_ratio(int32_t quality, bool legacy) {
  switch (quality) {
    case XESS_ULTRA_PERFORMANCE: return 3.0f;
    case XESS_PERFORMANCE: return legacy ? 2.0f : 2.3f;
    case XESS_BALANCED: return legacy ? 1.7f : 2.0f;
    case XESS_QUALITY: return legacy ? 1.5f : 1.7f;
    case XESS_ULTRA_QUALITY: return legacy ? 1.3f : 1.5f;
    case XESS_ULTRA_QUALITY_PLUS: return 1.3f;
    case XESS_NATIVE: return 1.0f;
    default: return 0.0f;
  }
}

bool xess_render_resolution(const PssrScales *scales, int32_t quality, bool legacy, XessSize output, XessSize *render) {
  /* XeSS's numbers go from ultra performance to native, as PssrPreset does. */
  const float own = xess_quality_ratio(quality, legacy);
  const float ratio = own == 0.0f ? own : pssr_scale(scales, (PssrPreset)(quality - XESS_ULTRA_PERFORMANCE), own);
  if (ratio == 0.0f || !output.x || !output.y) return false;
  render->x = (uint32_t)ceilf((float)output.x / ratio);
  render->y = (uint32_t)ceilf((float)output.y / ratio);
  return true;
}

static bool at_corner(XessSize base) { return !base.x && !base.y; }

static ffxResource picture(void *resource, uint32_t width, uint32_t height, uint32_t state) {
  ffxResource out;
  memset(&out, 0, sizeof(out));
  out.resource = resource;
  out.width = width;
  out.height = height;
  out.depth = out.mip_count = 1;
  out.state = state;
  return out;
}

bool xess_map_frame(const XessInit *init, const XessScales *scales, const XessExecute *execute,
                    ffxCreateUpscale *context, ffxDispatchUpscale *dispatch) {
  memset(context, 0, sizeof(*context));
  memset(dispatch, 0, sizeof(*dispatch));
  if (init->flags & XESS_NDC_MOTION) return false;
  if (!at_corner(execute->color_base) || !at_corner(execute->motion_base) || !at_corner(execute->depth_base) ||
      !at_corner(execute->output_base))
    return false;
  const bool high = (init->flags & XESS_HIGH_RES_MOTION) != 0;
  context->header.type = FFX_CREATE_UPSCALE;
  if (high) context->flags |= FFX_UPSCALE_DISPLAY_RESOLUTION_MOTION;
  if (init->flags & XESS_JITTERED_MOTION) context->flags |= FFX_UPSCALE_MOTION_JITTER_CANCELLATION;
  if (init->flags & XESS_INVERTED_DEPTH) context->flags |= FFX_UPSCALE_DEPTH_INVERTED;
  if (init->flags & XESS_AUTO_EXPOSURE) context->flags |= FFX_UPSCALE_AUTO_EXPOSURE;
  context->max_render.width = context->max_upscale.width = init->output.x;
  context->max_render.height = context->max_upscale.height = init->output.y;

  /* The states XeSS asks its textures to be in. Jitter and motion mean the same as FSR's: both move the camera by
   * 2x / width and -2y / height, and both name where a pixel was in the frame before. */
  const uint32_t read = FFX_STATE_COMPUTE_READ;
  dispatch->header.type = FFX_DISPATCH_UPSCALE;
  dispatch->color = picture(execute->color, execute->width, execute->height, read);
  dispatch->depth = picture(execute->depth, execute->width, execute->height, read);
  dispatch->motion = picture(execute->motion, high ? init->output.x : execute->width,
                             high ? init->output.y : execute->height, read);
  dispatch->output = picture(execute->output, init->output.x, init->output.y, FFX_STATE_UNORDERED_ACCESS);
  dispatch->jitter.x = execute->jitter_x * scales->jitter[0];
  dispatch->jitter.y = execute->jitter_y * scales->jitter[1];
  dispatch->motion_scale.x = scales->motion[0];
  dispatch->motion_scale.y = scales->motion[1];
  dispatch->render_size.width = execute->width;
  dispatch->render_size.height = execute->height;
  dispatch->upscale_size.width = init->output.x;
  dispatch->upscale_size.height = init->output.y;
  /* XeSS multiplies the picture by its exposure; FSR divides it by the one it already holds. */
  float scale = scales->exposure;
  const bool automatic = (init->flags & XESS_AUTO_EXPOSURE) != 0, texture = (init->flags & XESS_EXPOSURE_TEXTURE) != 0;
  if (!automatic && texture) dispatch->exposure = picture(execute->exposure, 1, 1, read);
  if (!automatic && !texture) scale *= execute->exposure_scale;
  dispatch->pre_exposure = scale > 0.0f && isfinite(1.0f / scale) ? 1.0f / scale : 1.0f;
  dispatch->reset = execute->reset != 0;
  return true;
}
