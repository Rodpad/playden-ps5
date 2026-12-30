// SPDX-License-Identifier: GPL-3.0-or-later
// tools/kit-pssr/fsr/pssr_map.c: FSR's quality modes, jitter and frame numbers, and what PSSR gets for them.
#include "pssr_map.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>

#define CHECK(condition) do { if (!(condition)) { \
  std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #condition); \
  std::exit(1); } } while (false)

namespace {
bool Near(float a, float b) { return std::fabs(a - b) < 1e-5f; }

int marker;  // any address: the map only asks whether a resource is there

ffxResource Picture(std::uint32_t width, std::uint32_t height) {
  ffxResource resource{};
  resource.resource = &marker;
  resource.width = width;
  resource.height = height;
  return resource;
}
}  // namespace

int main() {
  // The records' sizes in the 64-bit Windows ABI (FidelityFX SDK 1.1.4 and 2.3).
  static_assert(sizeof(ffxResource) == 48 && sizeof(ffxCreateUpscale) == 48 && sizeof(ffxDispatchUpscale) == 432);

  // What a game's quality modes draw at for a 4K picture, as AMD's own library answers.
  const struct { std::uint32_t mode, width, height; } modes[] = {
      {0, 3840, 2160}, {1, 2560, 1440}, {2, 2258, 1270}, {3, 1920, 1080}, {4, 1280, 720}};
  for (const auto& mode : modes) {
    std::uint32_t width = 0, height = 0;
    CHECK(pssr_render_resolution(mode.mode, 3840, 2160, &width, &height));
    CHECK(width == mode.width && height == mode.height);
  }
  std::uint32_t width = 7, height = 7;
  CHECK(!pssr_render_resolution(5, 3840, 2160, &width, &height) && width == 7 && height == 7);
  CHECK(pssr_jitter_phase_count(2560, 3840) == 18 && pssr_jitter_phase_count(1920, 3840) == 32);
  CHECK(pssr_jitter_phase_count(1280, 3840) == 72 && pssr_jitter_phase_count(0, 3840) == 0);
  float x = 9, y = 9;
  CHECK(pssr_jitter_offset(0, 32, &x, &y) && Near(x, 0.0f) && Near(y, 1.0f / 3 - 0.5f));
  CHECK(pssr_jitter_offset(33, 32, &x, &y) && Near(x, -0.25f) && Near(y, 2.0f / 3 - 0.5f));  // index 1 again
  CHECK(!pssr_jitter_offset(0, 0, &x, &y) && !pssr_jitter_offset(-1, 32, &x, &y));

  ffxCreateUpscale context{};
  context.flags = FFX_UPSCALE_DEPTH_INVERTED | FFX_UPSCALE_AUTO_EXPOSURE;
  context.max_render = {2560, 1440};
  context.max_upscale = {3840, 2160};
  ffxDispatchUpscale frame{};
  frame.command_list = &marker;
  frame.color = frame.depth = frame.motion = Picture(2560, 1440);
  frame.output = Picture(3840, 2160);
  frame.jitter = {0.25f, -0.125f};
  frame.motion_scale = {2560, 1440};
  frame.render_size = {1920, 1080};
  const ffxPoint before{0.5f, 0.5f};
  PssrFrame out;
  // The size of this frame, not the largest one: a game with dynamic resolution changes it each frame.
  CHECK(pssr_map_frame(&context, &frame, &before, &out));
  CHECK(out.render_width == 1920 && out.render_height == 1080 && out.output_width == 3840 && out.output_height == 2160);
  CHECK(Near(out.jitter[0], 0.25f) && Near(out.jitter[1], -0.125f));
  CHECK(Near(out.motion_scale[0], 2560) && Near(out.motion_scale[1], 1440) && !out.shrink_motion);
  CHECK(out.reverse_depth && out.auto_exposure && !out.reset && Near(out.pre_exposure, 1));
  CHECK(Near(out.motion_offset[0], 0) && Near(out.motion_offset[1], 0));
  // An FSR 3.1.1 game names the output size of the frame.
  frame.upscale_size = {2560, 1440};
  CHECK(pssr_map_frame(&context, &frame, &before, &out) && out.output_width == 2560 && out.output_height == 1440);
  frame.upscale_size = {0, 0};
  // Vectors that hold the jitter: it is taken out, but not across a cut.
  context.flags = FFX_UPSCALE_MOTION_JITTER_CANCELLATION;
  CHECK(pssr_map_frame(&context, &frame, &before, &out));
  CHECK(Near(out.motion_offset[0], -0.25f) && Near(out.motion_offset[1], -0.625f) && !out.reverse_depth);
  frame.reset = true;
  CHECK(pssr_map_frame(&context, &frame, &before, &out) && out.reset && Near(out.motion_offset[0], 0));
  frame.reset = false;
  // Vectors the size of the output are shrunk to the rendered size, and count rendered pixels.
  context.flags = FFX_UPSCALE_DISPLAY_RESOLUTION_MOTION;
  frame.motion_scale = {3840, 2160};
  CHECK(pssr_map_frame(&context, &frame, &before, &out) && out.shrink_motion);
  CHECK(Near(out.motion_scale[0], 1920) && Near(out.motion_scale[1], 1080));
  // The game's exposure is used when it gives one.
  frame.exposure = Picture(1, 1);
  CHECK(pssr_map_frame(&context, &frame, &before, &out) && !out.auto_exposure);

  // Frames for the game's own FSR: its debug view, a missing picture, a size FSR refuses, a broken exposure.
  const auto refused = [&](auto change) {
    auto copy = frame;
    change(copy);
    return !pssr_map_frame(&context, &copy, &before, &out);
  };
  CHECK(!refused([](auto&) {}));
  CHECK(refused([](auto& f) { f.flags = FFX_UPSCALE_DRAW_DEBUG_VIEW; }));
  CHECK(refused([](auto& f) { f.depth.resource = nullptr; }));
  CHECK(refused([](auto& f) { f.output.resource = nullptr; }));
  CHECK(refused([](auto& f) { f.render_size = {3841, 1080}; }));
  CHECK(refused([](auto& f) { f.pre_exposure = -1; }));
  CHECK(refused([](auto& f) { f.pre_exposure = NAN; }));
  std::puts("fsr pssr map: ok");
}
