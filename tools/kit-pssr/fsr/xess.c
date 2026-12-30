/* SPDX-License-Identifier: GPL-3.0-or-later */
/* libxess.dll with PSSR for the upscaler: the XeSS API a Direct3D 12 game calls. The quality modes answer as XeSS's
 * do, so the game renders at the resolution its own setting names. A frame PSSR cannot take, and everything that is
 * not Direct3D 12 upscaling, is the game's own library's (original.c). */
#include <math.h>
#include <stdlib.h>
#include <windows.h>

#include "dx12.h"
#include "original.h"
#include "xess_map.h"

typedef struct Context {
  struct Context *next;
  CRITICAL_SECTION lock;
  void *d3d12_device;
  bool legacy, initialized, pipelines, reset;
  XessInit init;
  XessScales scales;
  float mask_limit;
  XessLog log;
  int32_t log_level;
  PssrDevice *pssr;
  ffxPoint jitter;
  bool described;
  /* The game's own library's, once it is needed. */
  bool original_tried, original_ready, use_original;
  void *original;
} Context;

static SRWLOCK contexts_lock = SRWLOCK_INIT;
static Context *contexts;

static Context *find(const void *handle) {
  Context *found = NULL;
  AcquireSRWLockShared(&contexts_lock);
  for (Context *at = contexts; at && !found; at = at->next) {
    if (at == handle) found = at;
  }
  ReleaseSRWLockShared(&contexts_lock);
  return found;
}

/* ------------------------------------------------------- the game's own library */

static HMODULE original_module;
static INIT_ONCE original_once = INIT_ONCE_STATIC_INIT;

static BOOL CALLBACK load_original(PINIT_ONCE once, void *context, void **out) {
  (void)once, (void)context, (void)out;
  original_module = original_load(L"libxess*.dll");
  return TRUE;
}

static void *original_function(const char *name) {
  InitOnceExecuteOnce(&original_once, load_original, NULL, NULL);
  return original_module ? (void *)GetProcAddress(original_module, name) : NULL;
}

/* Calls it, or gives what follows it if there is none. */
#define ORIGINAL(name, types, arguments, otherwise) \
  __extension__({ \
    int32_t(*const call) types = (int32_t(*) types)original_function(name); \
    call ? call arguments : (otherwise); \
  })

/* The game's own context for this one, with the settings it has, made when first needed. */
static void *original_context(Context *context) {
  if (context->original_tried) return context->original;
  context->original_tried = true;
  int32_t result = ORIGINAL("xessD3D12CreateContext", (void *, void **), (context->d3d12_device, &context->original),
                            XESS_ERROR_CANT_LOAD_LIBRARY);
  fsr_log("the game's own XeSS context: %d", result);
  if (result < 0) return context->original = NULL;
  void *const own = context->original;
  if (context->legacy) ORIGINAL("xessForceLegacyScaleFactors", (void *, bool), (own, true), 0);
  if (context->log) ORIGINAL("xessSetLoggingCallback", (void *, int32_t, XessLog), (own, context->log_level, context->log), 0);
  ORIGINAL("xessSetJitterScale", (void *, float, float), (own, context->scales.jitter[0], context->scales.jitter[1]), 0);
  ORIGINAL("xessSetVelocityScale", (void *, float, float), (own, context->scales.motion[0], context->scales.motion[1]), 0);
  ORIGINAL("xessSetExposureMultiplier", (void *, float), (own, context->scales.exposure), 0);
  ORIGINAL("xessSetMaxResponsiveMaskValue", (void *, float), (own, context->mask_limit), 0);
  return own;
}

static int32_t original_execute(Context *context, void *list, const XessExecute *execute) {
  void *const own = original_context(context);
  if (!own) return XESS_ERROR_CANT_LOAD_LIBRARY;
  if (!context->original_ready) {
    /* XeSS takes a picture of its mode's size or larger: with the player's scales only this mode takes them all. */
    XessInit init = context->init;
    if (pssr_scales_set(player_scales())) init.quality = XESS_ULTRA_PERFORMANCE;
    const int32_t result =
        ORIGINAL("xessD3D12Init", (void *, const XessInit *), (own, &init), XESS_ERROR_CANT_LOAD_LIBRARY);
    if (result < 0) return result;
    context->original_ready = true;
  }
  return ORIGINAL("xessD3D12Execute", (void *, void *, const XessExecute *), (own, list, execute),
                  XESS_ERROR_CANT_LOAD_LIBRARY);
}

/* A handle that is not one of ours belongs to a context of the game's own library, if that is loaded at all. */
#define OTHERS(handle, name, types, arguments) \
  do { \
    if (!(handle)) return XESS_ERROR_INVALID_ARGUMENT; \
    if (!find(handle)) return ORIGINAL(name, types, arguments, XESS_ERROR_INVALID_CONTEXT); \
  } while (0)

/* XeSS before 1.3 had the resolutions that later ones call legacy: the game's own library says which it expects. */
static bool old_scales(void) {
  static wchar_t path[1024];
  DWORD unused;
  if (!original_path(path, ARRAYSIZE(path))) return false;
  const DWORD bytes = GetFileVersionInfoSizeW(path, &unused);
  void *const info = bytes ? malloc(bytes) : NULL;
  VS_FIXEDFILEINFO *version = NULL;
  UINT length = 0;
  bool old = false;
  if (info && GetFileVersionInfoW(path, 0, bytes, info) && VerQueryValueW(info, L"\\", (void **)&version, &length) &&
      length >= sizeof(*version)) {
    old = version->dwFileVersionMS < MAKELONG(3, 1);
    fsr_log("the game's XeSS is %lu.%lu", version->dwFileVersionMS >> 16, version->dwFileVersionMS & 0xffff);
  }
  free(info);
  return old;
}

/* ------------------------------------------------------------------ the library */

__declspec(dllexport) int32_t xessGetVersion(XessVersion *version) {
  if (!version) return XESS_ERROR_INVALID_ARGUMENT;
  *version = (XessVersion){2, 0, 1, 0};
  return XESS_OK;
}

__declspec(dllexport) int32_t xessD3D12CreateContext(void *device, void **handle) {
  if (!device || !handle) return XESS_ERROR_INVALID_ARGUMENT;
  Context *const context = calloc(1, sizeof(*context));
  if (!context) return XESS_ERROR_OUT_OF_MEMORY;
  InitializeCriticalSection(&context->lock);
  context->d3d12_device = device;
  context->legacy = old_scales();
  context->scales = (XessScales){{1, 1}, {1, 1}, 1};
  context->mask_limit = 0.8f;
  AcquireSRWLockExclusive(&contexts_lock);
  context->next = contexts;
  contexts = context;
  ReleaseSRWLockExclusive(&contexts_lock);
  *handle = context;
  return XESS_OK;
}

__declspec(dllexport) int32_t xessDestroyContext(void *handle) {
  OTHERS(handle, "xessDestroyContext", (void *), (handle));
  Context *const context = handle;
  AcquireSRWLockExclusive(&contexts_lock);
  for (Context **at = &contexts; *at; at = &(*at)->next) {
    if (*at == context) {
      *at = context->next;
      break;
    }
  }
  ReleaseSRWLockExclusive(&contexts_lock);
  if (context->original) ORIGINAL("xessDestroyContext", (void *), (context->original), 0);
  if (context->pssr) pssr_device_close(context->pssr);
  DeleteCriticalSection(&context->lock);
  free(context);
  return XESS_OK;
}

__declspec(dllexport) int32_t xessD3D12BuildPipelines(void *handle, void *library, bool blocking, uint32_t flags) {
  (void)library, (void)blocking, (void)flags;
  Context *const context = find(handle);
  if (!context) return handle ? XESS_ERROR_INVALID_CONTEXT : XESS_ERROR_INVALID_ARGUMENT;
  context->pipelines = true;
  return XESS_OK;
}

__declspec(dllexport) int32_t xessGetPipelineBuildStatus(void *handle) {
  OTHERS(handle, "xessGetPipelineBuildStatus", (void *), (handle));
  const Context *const context = handle;
  return context->pipelines && !context->initialized ? XESS_OK : XESS_ERROR_WRONG_CALL_ORDER;
}

/* As XeSS asks of a game, no frame of the context is still with the GPU. */
__declspec(dllexport) int32_t xessD3D12Init(void *handle, const XessInit *init) {
  Context *const context = find(handle);
  if (!context && handle) return XESS_ERROR_INVALID_CONTEXT;
  if (!handle || !init || !init->output.x || !init->output.y || xess_quality_ratio(init->quality, false) == 0.0f)
    return XESS_ERROR_INVALID_ARGUMENT;
  EnterCriticalSection(&context->lock);
  if (context->pssr && (init->output.x != context->init.output.x || init->output.y != context->init.output.y)) {
    pssr_device_close(context->pssr);
    context->pssr = NULL;
  }
  context->init = *init;
  context->initialized = context->reset = true;
  context->original_ready = context->described = false;
  /* A setting PSSR failed with may not be the one it gets now. */
  context->use_original = false;
  if (!context->pssr) context->pssr = pssr_device_open(context->d3d12_device, init->output.x, init->output.y);
  if (!context->pssr) context->use_original = true;
  XessSize render = {0, 0};
  xess_render_resolution(player_scales(), init->quality, context->legacy, init->output, &render);
  fsr_log("XeSS context, mode %d, %ux%u to %ux%u, flags 0x%x", init->quality, render.x, render.y, init->output.x,
          init->output.y, (unsigned)init->flags);
  LeaveCriticalSection(&context->lock);
  return XESS_OK;
}

__declspec(dllexport) int32_t xessD3D12GetInitParams(void *handle, XessInit *init) {
  const Context *const context = find(handle);
  if (!context && handle) return XESS_ERROR_INVALID_CONTEXT;
  if (!handle || !init) return XESS_ERROR_INVALID_ARGUMENT;
  if (!context->initialized) return XESS_ERROR_UNINITIALIZED;
  *init = context->init;
  return XESS_OK;
}

static bool pssr_execute(Context *context, void *list, const XessExecute *execute) {
  ffxCreateUpscale create;
  ffxDispatchUpscale dispatch;
  PssrFrame frame;
  const bool flat = !execute->depth;
  if (!xess_map_frame(&context->init, &context->scales, execute, &create, &dispatch)) return false;
  dispatch.command_list = list;
  dispatch.reset = dispatch.reset || context->reset;
  if (flat) {
    /* Somewhere in the middle of a scene. PSSR then sees no edges in it, which the motion a game gives without a
     * depth texture already has around them. */
    const float value = create.flags & FFX_UPSCALE_DEPTH_INVERTED ? 0.01f : 0.99f;
    dispatch.depth.resource = pssr_device_flat_depth(context->pssr, list, execute->width, execute->height, value);
  }
  if (!context->described) {
    context->described = true;
    fsr_log("XeSS frame: %ux%u, depth %s, motion %s, scale %g %g, exposure %s", execute->width, execute->height,
            flat ? "none" : "the game's", create.flags & FFX_UPSCALE_DISPLAY_RESOLUTION_MOTION ? "output size" : "drawn size",
            context->scales.motion[0], context->scales.motion[1],
            dispatch.exposure.resource ? "the game's" : "automatic");
  }
  return pssr_map_frame(&create, &dispatch, &context->jitter, &frame) &&
         pssr_device_dispatch(context->pssr, &dispatch, &frame);
}

__declspec(dllexport) int32_t xessD3D12Execute(void *handle, void *list, const XessExecute *execute) {
  Context *const context = find(handle);
  if (!context && handle) return XESS_ERROR_INVALID_CONTEXT;
  if (!handle || !list || !execute || !execute->color || !execute->motion || !execute->output)
    return XESS_ERROR_INVALID_ARGUMENT;
  if (!context->initialized) return XESS_ERROR_UNINITIALIZED;
  int32_t result = XESS_OK;
  EnterCriticalSection(&context->lock);
  if (!context->use_original && !pssr_execute(context, list, execute)) {
    fsr_log("PSSR is off for this XeSS setting from here on. The game keeps XeSS.");
    context->use_original = true;
  }
  if (context->use_original) result = original_execute(context, list, execute);
  context->reset = false;
  context->jitter.x = execute->jitter_x * context->scales.jitter[0];
  context->jitter.y = execute->jitter_y * context->scales.jitter[1];
  LeaveCriticalSection(&context->lock);
  return result;
}

__declspec(dllexport) int32_t xessGetOptimalInputResolution(void *handle, const XessSize *output, int32_t quality,
                                                            XessSize *optimal, XessSize *least, XessSize *most) {
  OTHERS(handle, "xessGetOptimalInputResolution",
         (void *, const XessSize *, int32_t, XessSize *, XessSize *, XessSize *),
         (handle, output, quality, optimal, least, most));
  XessSize render;
  if (!output || !optimal || !least || !most ||
      !xess_render_resolution(player_scales(), quality, ((Context *)handle)->legacy, *output, &render))
    return XESS_ERROR_INVALID_ARGUMENT;
  *optimal = *least = render;
  *most = *output;
  return XESS_OK;
}

__declspec(dllexport) int32_t xessGetInputResolution(void *handle, const XessSize *output, int32_t quality,
                                                     XessSize *input) {
  OTHERS(handle, "xessGetInputResolution", (void *, const XessSize *, int32_t, XessSize *),
         (handle, output, quality, input));
  XessSize render;
  if (!output || !input || !xess_render_resolution(player_scales(), quality, ((Context *)handle)->legacy, *output, &render))
    return XESS_ERROR_INVALID_ARGUMENT;
  *input = render;
  return XESS_OK;
}

__declspec(dllexport) int32_t xessForceLegacyScaleFactors(void *handle, bool force) {
  OTHERS(handle, "xessForceLegacyScaleFactors", (void *, bool), (handle, force));
  Context *const context = handle;
  context->legacy = force;
  if (context->original)
    ORIGINAL("xessForceLegacyScaleFactors", (void *, bool), (context->original, force), 0);
  return XESS_OK;
}

/* Memory a game would set aside for XeSS itself: only that knows. */
__declspec(dllexport) int32_t xessGetProperties(void *handle, const XessSize *output, XessProperties *properties) {
  Context *const context = find(handle);
  void *own = handle;
  if (!handle || !output || !properties) return XESS_ERROR_INVALID_ARGUMENT;
  if (context) {
    EnterCriticalSection(&context->lock);
    own = original_context(context);
    LeaveCriticalSection(&context->lock);
    if (!own) return XESS_ERROR_CANT_LOAD_LIBRARY;
  }
  return ORIGINAL("xessGetProperties", (void *, const XessSize *, XessProperties *), (own, output, properties),
                  XESS_ERROR_INVALID_CONTEXT);
}

__declspec(dllexport) int32_t xessGetIntelXeFXVersion(void *handle, XessVersion *version) {
  OTHERS(handle, "xessGetIntelXeFXVersion", (void *, XessVersion *), (handle, version));
  if (!version) return XESS_ERROR_INVALID_ARGUMENT;
  *version = (XessVersion){0, 0, 0, 0}; /* not an Intel GPU */
  return XESS_OK;
}

__declspec(dllexport) int32_t xessIsOptimalDriver(void *handle) {
  OTHERS(handle, "xessIsOptimalDriver", (void *), (handle));
  return XESS_OK;
}

__declspec(dllexport) int32_t xessSelectNetworkModel(void *handle, int32_t model) {
  OTHERS(handle, "xessSelectNetworkModel", (void *, int32_t), (handle, model));
  return XESS_OK;
}

__declspec(dllexport) int32_t xessSetLoggingCallback(void *handle, int32_t level, XessLog log) {
  OTHERS(handle, "xessSetLoggingCallback", (void *, int32_t, XessLog), (handle, level, log));
  Context *const context = handle;
  context->log = log;
  context->log_level = level;
  if (context->original)
    ORIGINAL("xessSetLoggingCallback", (void *, int32_t, XessLog), (context->original, level, log), 0);
  return XESS_OK;
}

#define PAIR(noun, field) \
  __declspec(dllexport) int32_t xessSet##noun##Scale(void *handle, float x, float y) { \
    OTHERS(handle, "xessSet" #noun "Scale", (void *, float, float), (handle, x, y)); \
    Context *const context = handle; \
    context->scales.field[0] = x; \
    context->scales.field[1] = y; \
    if (context->original) \
      ORIGINAL("xessSet" #noun "Scale", (void *, float, float), (context->original, x, y), 0); \
    return XESS_OK; \
  } \
  __declspec(dllexport) int32_t xessGet##noun##Scale(void *handle, float *x, float *y) { \
    OTHERS(handle, "xessGet" #noun "Scale", (void *, float *, float *), (handle, x, y)); \
    const Context *const context = handle; \
    if (!x || !y) return XESS_ERROR_INVALID_ARGUMENT; \
    *x = context->scales.field[0]; \
    *y = context->scales.field[1]; \
    return XESS_OK; \
  }
PAIR(Jitter, jitter)
PAIR(Velocity, motion)

#define VALUE(noun, field, allowed) \
  __declspec(dllexport) int32_t xessSet##noun(void *handle, float value) { \
    OTHERS(handle, "xessSet" #noun, (void *, float), (handle, value)); \
    Context *const context = handle; \
    if (!(allowed)) return XESS_ERROR_INVALID_ARGUMENT; \
    context->field = value; \
    if (context->original) ORIGINAL("xessSet" #noun, (void *, float), (context->original, value), 0); \
    return XESS_OK; \
  } \
  __declspec(dllexport) int32_t xessGet##noun(void *handle, float *value) { \
    OTHERS(handle, "xessGet" #noun, (void *, float *), (handle, value)); \
    if (!value) return XESS_ERROR_INVALID_ARGUMENT; \
    *value = ((const Context *)handle)->field; \
    return XESS_OK; \
  }
VALUE(ExposureMultiplier, scales.exposure, value > 0.0f && isfinite(value))
VALUE(MaxResponsiveMaskValue, mask_limit, value >= 0.0f && value <= 1.0f)

/* ------------------------------------------- what is only the game's own library's */

/* Vulkan, Direct3D 11 on Intel's driver, dumps and measurements. Each goes on to the function of its name with
 * the arguments as they came; a context of ours among them becomes the game's own library's. */
#define FORWARDS(X) \
  X(xessAILGetDecision) X(xessAILGetVersion) X(xessD3D12GetProfilingData) X(xessD3D12GetResourcesToDump) \
  X(xessGetContextParameterP) X(xessGetProfilingData) X(xessSetContextParameterF) X(xessStartDump) \
  X(xessVKAILGetDecision) X(xessVKBuildPipelines) X(xessVKCreateContext) X(xessVKExecute) X(xessVKGetInitParams) \
  X(xessVKGetRequiredDeviceExtensions) X(xessVKGetRequiredDeviceFeatures) X(xessVKGetRequiredInstanceExtensions) \
  X(xessVKGetResourcesToDump) X(xessVKInit) X(xessTrinityCreateContext) X(xessTrinityGetRequiredDeviceExtensions) \
  X(xessTrinityGetRequiredDeviceFeatures) X(xessTrinityGetRequiredInstanceExtensions) \
  X(INTC_D3D11_XessCreateContext) X(INTC_D3D11_XessDestroyContext) X(INTC_D3D11_XessExecute) \
  X(INTC_D3D11_XessForceLegacyScaleFactors) X(INTC_D3D11_XessGetExposureMultiplier) \
  X(INTC_D3D11_XessGetInitParams) X(INTC_D3D11_XessGetInputResolution) X(INTC_D3D11_XessGetIntelXeFXVersion) \
  X(INTC_D3D11_XessGetJitterScale) X(INTC_D3D11_XessGetOptimalInputResolution) \
  X(INTC_D3D11_XessGetProfilingData) X(INTC_D3D11_XessGetVelocityScale) X(INTC_D3D11_XessGetVersion) \
  X(INTC_D3D11_XessInit) X(INTC_D3D11_XessIsOptimalDriver) X(INTC_D3D11_XessSelectNetworkModel) \
  X(INTC_D3D11_XessSetExposureMultiplier) X(INTC_D3D11_XessSetJitterScale) \
  X(INTC_D3D11_XessSetLoggingCallback) X(INTC_D3D11_XessSetVelocityScale) X(INTC_D3D12_GetApplicationInfo) \
  X(INTC_D3D12_GetGpuCrashDumpBufferInfo) X(INTC_D3D12_GpuCrashDumpOnCommandListCreate) \
  X(INTC_D3D12_GpuCrashDumpOnCommandListDestroy) X(INTC_D3D12_GpuCrashDumpOnDeviceDestroy) \
  X(INTC_D3D12_RegisterDriverCallbacks)

static int32_t unsupported(void) { return XESS_ERROR_UNSUPPORTED; }

__attribute__((used)) void *xess_forward(const char *name, void **first) {
  Context *const context = find(*first);
  void *const function = original_function(name);
  if (context && function) {
    EnterCriticalSection(&context->lock);
    *first = original_context(context);
    LeaveCriticalSection(&context->lock);
    if (!*first) return (void *)unsupported;
  }
  return function ? function : (void *)unsupported;
}

#define FORWARD(name) \
  __asm__(".text\n.globl " #name "\n" #name ":\n" \
          "  leaq 1f(%rip), %rax\n  jmp xess_forward_call\n1: .asciz \"" #name "\"\n");
FORWARDS(FORWARD)

/* The four register arguments, whole and floating, over the lookup; those on the stack stay where they are. */
__asm__(".text\n.p2align 4\nxess_forward_call:\n"
        "  subq $0x88, %rsp\n"
        "  movq %rcx, 0x60(%rsp)\n  movq %rdx, 0x68(%rsp)\n  movq %r8, 0x70(%rsp)\n  movq %r9, 0x78(%rsp)\n"
        "  movaps %xmm0, 0x20(%rsp)\n  movaps %xmm1, 0x30(%rsp)\n  movaps %xmm2, 0x40(%rsp)\n  movaps %xmm3, 0x50(%rsp)\n"
        "  movq %rax, %rcx\n  leaq 0x60(%rsp), %rdx\n  call xess_forward\n"
        "  movaps 0x20(%rsp), %xmm0\n  movaps 0x30(%rsp), %xmm1\n  movaps 0x40(%rsp), %xmm2\n  movaps 0x50(%rsp), %xmm3\n"
        "  movq 0x60(%rsp), %rcx\n  movq 0x68(%rsp), %rdx\n  movq 0x70(%rsp), %r8\n  movq 0x78(%rsp), %r9\n"
        "  addq $0x88, %rsp\n  jmp *%rax\n");
