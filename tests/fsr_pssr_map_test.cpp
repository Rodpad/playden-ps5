// SPDX-License-Identifier: GPL-3.0-or-later
// tools/kit-pssr/fsr/pssr_map.c: FSR's quality modes, jitter and frame numbers, and what PSSR gets for them;
// xess_map.c: the same for XeSS.
#include "pssr_map.h"
#include "xess_map.h"

#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>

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

void Xess() {
  static_assert(sizeof(XessInit) == 64 && sizeof(XessExecute) == 136 && sizeof(XessProperties) == 24 &&
                sizeof(XessVersion) == 8);
  // As Intel's libxess.dll 2.0.1 answers, with its own scales and with the ones from before 1.3.
  const struct { std::uint32_t width, height; std::int32_t mode; XessSize now, legacy; } modes[] = {
      {3840, 2160, XESS_ULTRA_PERFORMANCE, {1280, 720}, {1280, 720}},
      {3840, 2160, XESS_PERFORMANCE, {1670, 940}, {1920, 1080}},
      {3840, 2160, XESS_BALANCED, {1920, 1080}, {2259, 1271}},
      {3840, 2160, XESS_QUALITY, {2259, 1271}, {2560, 1440}},
      {3840, 2160, XESS_ULTRA_QUALITY, {2560, 1440}, {2954, 1662}},
      {3840, 2160, XESS_ULTRA_QUALITY_PLUS, {2954, 1662}, {2954, 1662}},
      {3840, 2160, XESS_NATIVE, {3840, 2160}, {3840, 2160}},
      {2560, 1440, XESS_ULTRA_PERFORMANCE, {854, 480}, {854, 480}},
      {2560, 1440, XESS_PERFORMANCE, {1114, 627}, {1280, 720}},
      {1281, 721, XESS_QUALITY, {754, 425}, {854, 481}}};
  XessSize size{7, 7};
  for (const auto& mode : modes) {
    CHECK(xess_render_resolution(nullptr, mode.mode, false, {mode.width, mode.height}, &size));
    CHECK(size.x == mode.now.x && size.y == mode.now.y);
    CHECK(xess_render_resolution(nullptr, mode.mode, true, {mode.width, mode.height}, &size));
    CHECK(size.x == mode.legacy.x && size.y == mode.legacy.y);
  }
  size = {7, 7};
  CHECK(!xess_render_resolution(nullptr, 99, false, {3840, 2160}, &size) && !xess_render_resolution(nullptr, 107, false, {3840, 2160}, &size));
  CHECK(size.x == 7);

  XessInit init{};
  init.output = {3840, 2160};
  init.quality = XESS_ULTRA_PERFORMANCE;
  init.flags = XESS_INVERTED_DEPTH | XESS_AUTO_EXPOSURE;
  XessScales scales{{1, 1}, {2, -1}, 1};
  XessExecute execute{};
  execute.color = execute.motion = execute.depth = execute.output = &marker;
  execute.jitter_x = 0.25f;
  execute.jitter_y = -0.125f;
  execute.exposure_scale = 1;
  execute.width = 1280;
  execute.height = 720;
  ffxCreateUpscale context;
  ffxDispatchUpscale frame;
  PssrFrame out;
  const ffxPoint before{0, 0};
  const auto map = [&] {
    if (!xess_map_frame(&init, &scales, &execute, &context, &frame)) return false;
    frame.command_list = &marker;
    return pssr_map_frame(&context, &frame, &before, &out);
  };
  CHECK(map() && out.render_width == 1280 && out.render_height == 720 && out.output_width == 3840 && out.output_height == 2160);
  CHECK(Near(out.jitter[0], 0.25f) && Near(out.jitter[1], -0.125f) && Near(out.motion_scale[0], 2) && Near(out.motion_scale[1], -1));
  CHECK(out.reverse_depth && out.auto_exposure && !out.reset && !out.shrink_motion && Near(out.pre_exposure, 1));
  // Jitter in the game's own units, a cut, and a picture that already holds twice its light.
  scales.jitter[0] = -2;
  scales.exposure = 0.5f;
  execute.reset = 1;
  CHECK(map() && Near(out.jitter[0], -0.5f) && out.reset && Near(out.pre_exposure, 2));
  // The scale of the picture counts only without XeSS's own exposure or a texture of the game's.
  execute.exposure_scale = 0.25f;
  CHECK(map() && Near(out.pre_exposure, 2));
  init.flags = XESS_EXPOSURE_TEXTURE;
  execute.exposure = &marker;
  CHECK(map() && !out.auto_exposure && Near(out.pre_exposure, 2) && !out.reverse_depth);
  init.flags = 0;
  CHECK(map() && out.auto_exposure && Near(out.pre_exposure, 8));
  // Motion the size of the output counts the output's pixels.
  init.flags = XESS_HIGH_RES_MOTION;
  scales.motion[0] = 3;
  CHECK(map() && out.shrink_motion && Near(out.motion_scale[0], 1));
  // Frames for XeSS itself.
  init.flags = XESS_NDC_MOTION;
  CHECK(!map());
  init.flags = 0;
  execute.output_base = {0, 8};
  CHECK(!map());
}

// PW_PSSR_SCALE: a scale for each mode, or one for them all.
void Scales() {
  PssrScales scales;
  for (const char* bad : {"", "3", "p", "p:", "p:0.9", "p:3.1", "p:-2", "p:2..5", "x:2", "p:2,", ",p:2", "p:2;q:1.5", "p:2 ",
                          "all:nan", "p:000000002"}) {
    CHECK(!pssr_scales_parse(bad, &scales) && !pssr_scales_set(&scales));
  }
  std::uint32_t width = 0, height = 0;
  XessSize size{};
  // Performance at three times: 720p for a 4K picture, in FSR and in XeSS, new or old. The other modes keep theirs.
  CHECK(pssr_scales_parse("p:3.0,uq:1.25", &scales) && pssr_scales_set(&scales));
  CHECK(pssr_ratio_answer(&scales, 3) == 3.0f && pssr_ratio_answer(&scales, 1) == 1.5f && pssr_ratio_answer(&scales, 4) == 3.0f);
  CHECK(pssr_ratio_answer(&scales, 0) == 1.0f && pssr_ratio_answer(&scales, 5) == 0.0f);
  CHECK(pssr_render_resolution(&scales, 3, 3840, 2160, &width, &height) && width == 1280 && height == 720);
  CHECK(pssr_render_resolution(&scales, 2, 3840, 2160, &width, &height) && width == 2258);
  for (const bool legacy : {false, true})
    CHECK(xess_render_resolution(&scales, XESS_PERFORMANCE, legacy, {3840, 2160}, &size) && size.x == 1280 && size.y == 720);
  CHECK(xess_render_resolution(&scales, XESS_ULTRA_QUALITY, false, {3840, 2160}, &size) && size.x == 3072 && size.y == 1728);
  CHECK(xess_render_resolution(&scales, XESS_QUALITY, false, {3840, 2160}, &size) && size.x == 2259);
  CHECK(xess_render_resolution(&scales, XESS_NATIVE, false, {3840, 2160}, &size) && size.x == 3840);
  // Every mode has its own name.
  CHECK(pssr_scales_parse("up:2.5,p:2.25,b:2,q:1.7,uq:1.5,uqp:1.25", &scales));
  const std::uint32_t widths[] = {1536, 1707, 1920, 2259, 2560, 3072, 3840};
  for (std::int32_t i = 0; i < 7; ++i)
    CHECK(xess_render_resolution(&scales, XESS_ULTRA_PERFORMANCE + i, false, {3840, 2160}, &size) && size.x == widths[i]);
  // A fixed scale is every mode's, native too, before a mode's own.
  CHECK(pssr_scales_parse("p:3.0,all:2.5", &scales));
  for (std::uint32_t mode = 0; mode < 5; ++mode)
    CHECK(pssr_render_resolution(&scales, mode, 3840, 2160, &width, &height) && width == 1536 && height == 864);
  for (std::int32_t mode = XESS_ULTRA_PERFORMANCE; mode <= XESS_NATIVE; ++mode)
    CHECK(xess_render_resolution(&scales, mode, true, {3840, 2160}, &size) && size.x == 1536 && size.y == 864);
  CHECK(!xess_render_resolution(&scales, 107, false, {3840, 2160}, &size) && !pssr_render_resolution(&scales, 5, 3840, 2160, &width, &height));
  // Unreal Engine's limits hold the fixed scale after its way through a percentage, whatever the rounding does.
  for (const char* fixed : {"all:1.0", "all:1.25", "all:1.5", "all:1.7", "all:2.0", "all:2.25", "all:2.5", "all:2.75", "all:3.0"}) {
    CHECK(pssr_scales_parse(fixed, &scales));
    const float percent = 1.0f / pssr_ratio_answer(&scales, 3) * 100.0f, drawn = percent / 100.0f;
    CHECK(drawn >= 1.0f / pssr_ratio_answer(&scales, 4) && drawn <= 1.0f / pssr_ratio_answer(&scales, 0));
    CHECK(std::ceil(3840.0f / pssr_ratio_answer(&scales, 4)) == std::ceil(3840.0f / scales.fixed));
  }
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
    CHECK(pssr_render_resolution(nullptr, mode.mode, 3840, 2160, &width, &height));
    CHECK(width == mode.width && height == mode.height);
  }
  std::uint32_t width = 0, height = 0;
  CHECK(pssr_render_resolution(nullptr, 2, 3200, 1800, &width, &height) && width == 1882 && height == 1058);  // Balanced
  width = height = 7;
  CHECK(!pssr_render_resolution(nullptr, 5, 3840, 2160, &width, &height) && width == 7 && height == 7);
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

  // PSSR takes two distances above 0, the far one larger. A game with its depth reversed gives them swapped, one
  // without a far plane gives a huge one, and one that gives none still gets a sound pair.
  const auto planes = [&](float near_plane, float far_plane, float expected_near, float expected_far) {
    auto copy = frame;
    copy.near_plane = near_plane;
    copy.far_plane = far_plane;
    CHECK(pssr_map_frame(&context, &copy, &before, &out));
    return out.near_plane == expected_near && std::fabs(out.far_plane / expected_far - 1) < 1e-5f;
  };
  CHECK(planes(0.5f, 2000, 0.5f, 2000) && planes(2000, 0.5f, 0.5f, 2000));
  CHECK(planes(FLT_MAX, 10, 10, 1e7f) && planes(10, INFINITY, 10, 1e7f));
  CHECK(planes(0, 0, 0.1f, 1000) && planes(0, 1, 0.1f, 1000) && planes(-1, 5, 0.1f, 1000));
  CHECK(planes(NAN, 5, 0.1f, 1000) && planes(3, 3, 0.1f, 1000) && planes(FLT_MAX, INFINITY, 0.1f, 1000));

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

  Xess();
  Scales();
  std::puts("fsr pssr map: ok");
}
