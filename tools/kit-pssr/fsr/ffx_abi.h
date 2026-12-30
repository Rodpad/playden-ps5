/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PLAYDEN_FFX_ABI_H
#define PLAYDEN_FFX_ABI_H
/* The part of AMD's FidelityFX API (ffx_api.h, ffx_upscale.h, SDK 1.1 to 2.x) that amd_fidelityfx_*.dll exposes and
 * this library answers: the records a game fills in and the numbers that name them. Written from the public headers of
 * SDK 1.1.4 and 2.3, whose sizes, offsets and numbers it matches; tests/fsr_pssr_map_test.c keeps the sizes. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
  FFX_OK = 0,
  FFX_ERROR = 1,
  FFX_ERROR_UNKNOWN_DESCTYPE = 2,
  FFX_ERROR_RUNTIME = 3,
  FFX_NO_PROVIDER = 4,
  FFX_ERROR_MEMORY = 5,
  FFX_ERROR_PARAMETER = 6,
};

/* What a record is, in its header. */
#define FFX_EFFECT_MASK 0x00ff0000u
#define FFX_EFFECT_UPSCALE 0x00010000u
enum {
  FFX_CREATE_BACKEND_DX12 = 0x2,
  FFX_CREATE_BACKEND_VK_OLD = 0x3, /* with the DX12 libraries: allocation callbacks */
  FFX_CREATE_BACKEND_VK = 0x01000003,
  FFX_QUERY_GET_VERSIONS = 0x4,
  FFX_OVERRIDE_VERSION = 0x5,
  FFX_QUERY_PROVIDER_VERSION = 0x6,
  FFX_CREATE_UPSCALE = 0x00010000,
  FFX_DISPATCH_UPSCALE = 0x00010001,
  FFX_QUERY_UPSCALE_RATIO = 0x00010002,
  FFX_QUERY_UPSCALE_RENDER_RESOLUTION = 0x00010003,
  FFX_QUERY_UPSCALE_JITTER_PHASE_COUNT = 0x00010004,
  FFX_QUERY_UPSCALE_JITTER_OFFSET = 0x00010005,
  FFX_DISPATCH_UPSCALE_REACTIVE_MASK = 0x00010006,
  FFX_CONFIGURE_UPSCALE_KEYVALUE = 0x00010007,
  FFX_QUERY_UPSCALE_MEMORY = 0x00010008,
  FFX_QUERY_UPSCALE_RESOURCES = 0x0001000a,
  FFX_CREATE_UPSCALE_VERSION = 0x0001000b,
};

/* ffxCreateContextDescUpscale::flags */
enum {
  FFX_UPSCALE_DISPLAY_RESOLUTION_MOTION = 1 << 1,
  FFX_UPSCALE_MOTION_JITTER_CANCELLATION = 1 << 2,
  FFX_UPSCALE_DEPTH_INVERTED = 1 << 3,
  FFX_UPSCALE_AUTO_EXPOSURE = 1 << 5,
};
/* ffxDispatchDescUpscale::flags */
enum { FFX_UPSCALE_DRAW_DEBUG_VIEW = 1 << 0 };

/* FfxApiResource::state */
enum {
  FFX_STATE_COMMON = 1 << 0,
  FFX_STATE_UNORDERED_ACCESS = 1 << 1,
  FFX_STATE_COMPUTE_READ = 1 << 2,
  FFX_STATE_PIXEL_READ = 1 << 3,
  FFX_STATE_COPY_SRC = 1 << 4,
  FFX_STATE_COPY_DEST = 1 << 5,
  FFX_STATE_INDIRECT = 1 << 6,
  FFX_STATE_PRESENT = 1 << 7,
  FFX_STATE_RENDER_TARGET = 1 << 8,
  FFX_STATE_DEPTH_ATTACHMENT = 1 << 9,
};

typedef void *ffxContext;

typedef struct ffxHeader {
  uint64_t type;
  struct ffxHeader *next;
} ffxHeader;

typedef struct ffxAllocationCallbacks {
  void *user;
  void *(*alloc)(void *user, uint64_t size);
  void (*dealloc)(void *user, void *memory);
} ffxAllocationCallbacks;

typedef struct ffxSize {
  uint32_t width, height;
} ffxSize;

typedef struct ffxPoint {
  float x, y;
} ffxPoint;

typedef struct ffxResource {
  void *resource;
  uint32_t type, format, width, height, depth, mip_count, flags, usage;
  uint32_t state;
} ffxResource;

typedef struct ffxCreateUpscale {
  ffxHeader header;
  uint32_t flags;
  ffxSize max_render;
  ffxSize max_upscale;
  void *message;
} ffxCreateUpscale;

typedef struct ffxCreateUpscaleVersion {
  ffxHeader header;
  uint32_t version;
} ffxCreateUpscaleVersion;

typedef struct ffxCreateBackendDX12 {
  ffxHeader header;
  void *device;
} ffxCreateBackendDX12;

/* FFX_CREATE_BACKEND_VK_OLD and FFX_CREATE_BACKEND_VK alike. */
typedef struct ffxCreateBackendVK {
  ffxHeader header;
  void *device;
  void *physical_device;
  void *get_device_proc_addr;
} ffxCreateBackendVK;

typedef struct ffxOverrideVersion {
  ffxHeader header;
  uint64_t version;
} ffxOverrideVersion;

typedef struct ffxDispatchUpscale {
  ffxHeader header;
  void *command_list;
  ffxResource color, depth, motion, exposure, reactive, transparency, output;
  ffxPoint jitter;
  ffxPoint motion_scale;
  ffxSize render_size;
  ffxSize upscale_size;
  bool sharpen;
  float sharpness;
  float frame_time;
  float pre_exposure;
  bool reset;
  float near_plane, far_plane, fov_vertical, view_to_meters;
  uint32_t flags;
} ffxDispatchUpscale;

typedef struct ffxQueryUpscaleRatio {
  ffxHeader header;
  uint32_t quality;
  float *ratio;
} ffxQueryUpscaleRatio;

typedef struct ffxQueryRenderResolution {
  ffxHeader header;
  uint32_t display_width, display_height, quality;
  uint32_t *render_width, *render_height;
} ffxQueryRenderResolution;

typedef struct ffxQueryJitterPhaseCount {
  ffxHeader header;
  uint32_t render_width, display_width;
  int32_t *count;
} ffxQueryJitterPhaseCount;

typedef struct ffxQueryJitterOffset {
  ffxHeader header;
  int32_t index, count;
  float *x, *y;
} ffxQueryJitterOffset;

typedef struct ffxQueryGetVersions {
  ffxHeader header;
  uint64_t create_type;
  void *device;
  uint64_t *count;
  uint64_t *ids;
  const char **names;
} ffxQueryGetVersions;

typedef struct ffxQueryProviderVersion {
  ffxHeader header;
  uint64_t id;
  const char *name;
} ffxQueryProviderVersion;

typedef struct ffxMemoryUsage {
  uint64_t total, aliasable;
} ffxMemoryUsage;

typedef struct ffxQueryMemory {
  ffxHeader header;
  ffxMemoryUsage *usage;
} ffxQueryMemory;

typedef struct ffxQueryResources {
  ffxHeader header;
  uint64_t required, optional;
} ffxQueryResources;

typedef uint32_t (*ffxCreateContextFn)(ffxContext *, ffxHeader *, const ffxAllocationCallbacks *);
typedef uint32_t (*ffxDestroyContextFn)(ffxContext *, const ffxAllocationCallbacks *);
typedef uint32_t (*ffxConfigureFn)(ffxContext *, const ffxHeader *);
typedef uint32_t (*ffxQueryFn)(ffxContext *, ffxHeader *);
typedef uint32_t (*ffxDispatchFn)(ffxContext *, const ffxHeader *);

#endif
