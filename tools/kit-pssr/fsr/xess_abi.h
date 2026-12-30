/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PLAYDEN_XESS_ABI_H
#define PLAYDEN_XESS_ABI_H
/* The part of Intel's XeSS API (xess.h, xess_d3d12.h) that libxess.dll exposes and xess.c answers. Written from the
 * public headers of SDK 2.0.1 and 3.0, whose sizes and numbers it matches; tests/fsr_pssr_map_test.cpp keeps the
 * sizes. */
#include <stdbool.h>
#include <stdint.h>

enum {
  XESS_WARNING_OLD_DRIVER = 2,
  XESS_OK = 0,
  XESS_ERROR_UNSUPPORTED_DEVICE = -1,
  XESS_ERROR_UNINITIALIZED = -3,
  XESS_ERROR_INVALID_ARGUMENT = -4,
  XESS_ERROR_OUT_OF_MEMORY = -5,
  XESS_ERROR_INVALID_CONTEXT = -8,
  XESS_ERROR_UNSUPPORTED = -10,
  XESS_ERROR_CANT_LOAD_LIBRARY = -11,
  XESS_ERROR_WRONG_CALL_ORDER = -12,
};

enum {
  XESS_ULTRA_PERFORMANCE = 100,
  XESS_PERFORMANCE = 101,
  XESS_BALANCED = 102,
  XESS_QUALITY = 103,
  XESS_ULTRA_QUALITY = 104,
  XESS_ULTRA_QUALITY_PLUS = 105,
  XESS_NATIVE = 106,
};

/* XessInit::flags */
enum {
  XESS_HIGH_RES_MOTION = 1 << 0,
  XESS_INVERTED_DEPTH = 1 << 1,
  XESS_EXPOSURE_TEXTURE = 1 << 2,
  XESS_RESPONSIVE_MASK = 1 << 3,
  XESS_NDC_MOTION = 1 << 4,
  XESS_EXTERNAL_DESCRIPTOR_HEAP = 1 << 5,
  XESS_LDR_COLOR = 1 << 6,
  XESS_JITTERED_MOTION = 1 << 7,
  XESS_AUTO_EXPOSURE = 1 << 8,
};

typedef struct XessVersion {
  uint16_t major, minor, patch, reserved;
} XessVersion;

typedef struct XessSize {
  uint32_t x, y;
} XessSize;

typedef struct XessProperties {
  uint32_t descriptors;
  uint64_t buffer_heap, texture_heap;
} XessProperties;

typedef struct XessInit {
  XessSize output;
  int32_t quality;
  uint32_t flags;
  uint32_t creation_nodes, visible_nodes;
  void *buffer_heap;
  uint64_t buffer_heap_offset;
  void *texture_heap;
  uint64_t texture_heap_offset;
  void *pipeline_library;
} XessInit;

typedef struct XessExecute {
  void *color, *motion, *depth, *exposure, *responsive_mask, *output;
  float jitter_x, jitter_y;
  float exposure_scale;
  uint32_t reset;
  uint32_t width, height;
  XessSize color_base, motion_base, depth_base, mask_base, reserved, output_base;
  void *descriptor_heap;
  uint32_t descriptor_heap_offset;
} XessExecute;

typedef void (*XessLog)(const char *message, int32_t level);

#endif
