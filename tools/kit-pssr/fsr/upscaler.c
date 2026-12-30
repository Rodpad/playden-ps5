/* SPDX-License-Identifier: GPL-3.0-or-later */
/* amd_fidelityfx_dx12.dll and its successors, with PSSR for the upscaler: the FidelityFX API a game with FSR 3.1 or
 * FSR 4 calls. An upscaling context on a PS5 Pro runs PSSR (dx12.c); every other effect, and upscaling where PSSR
 * cannot run, is the game's own library's (original.c). The quality modes, jitter and sizes answer as FSR's do, so
 * the game renders at the resolution its own setting names. */
#include <stdio.h>
#include <stdlib.h>
#include <windows.h>

#include "dx12.h"
#include "original.h"

#define FSR_VERSION ((3u << 22) | (1u << 12) | 4u)
#define FSR_VERSION_ID (0xF5A5CA1Eull << 32 | FSR_VERSION)

typedef struct Upscaler {
  struct Upscaler *next;
  CRITICAL_SECTION lock;
  PssrDevice *pssr;
  void *d3d12_device;
  ffxCreateUpscale create;
  bool has_version;
  uint32_t version;
  ffxPoint jitter;
  /* The game's own library, once it is needed: PSSR failed, or a reactive mask was asked for. */
  bool original_tried, use_original;
  ffxContext original;
} Upscaler;

typedef struct FfxLibrary {
  ffxCreateContextFn create;
  ffxDestroyContextFn destroy;
  ffxConfigureFn configure;
  ffxQueryFn query;
  ffxDispatchFn dispatch;
} FfxLibrary;

static FfxLibrary library;
static bool library_found;
static INIT_ONCE library_once = INIT_ONCE_STATIC_INIT;

static BOOL CALLBACK load_original(PINIT_ONCE once, void *context, void **out) {
  (void)once, (void)context, (void)out;
  /* AMD's loader library looks for the effects' own libraries beside itself. */
  const HMODULE module = original_load(L"amd_fidelityfx_*.dll");
  if (!module) return TRUE;
  library.create = (ffxCreateContextFn)(void *)GetProcAddress(module, "ffxCreateContext");
  library.destroy = (ffxDestroyContextFn)(void *)GetProcAddress(module, "ffxDestroyContext");
  library.configure = (ffxConfigureFn)(void *)GetProcAddress(module, "ffxConfigure");
  library.query = (ffxQueryFn)(void *)GetProcAddress(module, "ffxQuery");
  library.dispatch = (ffxDispatchFn)(void *)GetProcAddress(module, "ffxDispatch");
  library_found =
      library.create && library.destroy && library.configure && library.query && library.dispatch;
  if (!library_found) fsr_log("the game's own library is not the FidelityFX API");
  return TRUE;
}

/* The game's own library; NULL if the game has none. */
static const FfxLibrary *ffx_original(void) {
  InitOnceExecuteOnce(&library_once, load_original, NULL, NULL);
  return library_found ? &library : NULL;
}

static SRWLOCK upscalers_lock = SRWLOCK_INIT;
static Upscaler *upscalers;

static Upscaler *find(const ffxContext *context) {
  Upscaler *found = NULL;
  if (!context || !*context) return NULL;
  AcquireSRWLockShared(&upscalers_lock);
  for (Upscaler *at = upscalers; at && !found; at = at->next) {
    if (at == *context) found = at;
  }
  ReleaseSRWLockShared(&upscalers_lock);
  return found;
}

static const ffxHeader *in_chain(const ffxHeader *header, uint64_t type) {
  for (; header; header = header->next) {
    if (header->type == type) return header;
  }
  return NULL;
}

/* AMD's loader library makes its context in amd_fidelityfx_upscaler_dx12.dll, which may be this library again. While
 * the game's own library makes one, a call on the same thread is that library's, and PSSR has had its turn. */
#define INSIDE L"PLAYDEN_FSR_INSIDE"

static bool inside_original(void) {
  wchar_t text[16];
  const DWORD length = GetEnvironmentVariableW(INSIDE, text, ARRAYSIZE(text));
  return length && length < ARRAYSIZE(text) && wcstoul(text, NULL, 10) == GetCurrentThreadId();
}

static uint32_t create_original(const FfxLibrary *library, ffxContext *context, ffxHeader *desc,
                                const ffxAllocationCallbacks *memory) {
  if (inside_original()) return library->create(context, desc, memory);
  wchar_t text[16];
  swprintf(text, ARRAYSIZE(text), L"%lu", GetCurrentThreadId());
  SetEnvironmentVariableW(INSIDE, text);
  const uint32_t result = library->create(context, desc, memory);
  SetEnvironmentVariableW(INSIDE, NULL);
  return result;
}

/* The game's own context for this upscaler, made when first needed. */
static ffxContext *original_context(Upscaler *upscaler) {
  const FfxLibrary *const library = ffx_original();
  if (!library) return NULL;
  if (!upscaler->original_tried) {
    upscaler->original_tried = true;
    ffxCreateBackendDX12 backend = {{FFX_CREATE_BACKEND_DX12, NULL}, upscaler->d3d12_device};
    ffxCreateUpscaleVersion version = {{FFX_CREATE_UPSCALE_VERSION, &backend.header}, upscaler->version};
    ffxCreateUpscale create = upscaler->create;
    create.header.next = upscaler->has_version ? &version.header : &backend.header;
    const uint32_t result = create_original(library, &upscaler->original, &create.header, NULL);
    fsr_log("the game's own FSR context: %u", result);
    if (result != FFX_OK) upscaler->original = NULL;
  }
  return upscaler->original ? &upscaler->original : NULL;
}

__declspec(dllexport) uint32_t ffxCreateContext(ffxContext *context, ffxHeader *desc,
                                                const ffxAllocationCallbacks *memory) {
  if (!context || !desc) return FFX_ERROR_PARAMETER;
  if (desc->type == FFX_CREATE_UPSCALE && !inside_original()) {
    const ffxCreateUpscale *const create = (const ffxCreateUpscale *)desc;
    const ffxCreateBackendDX12 *const backend =
        (const ffxCreateBackendDX12 *)in_chain(desc->next, FFX_CREATE_BACKEND_DX12);
    const ffxCreateUpscaleVersion *const version =
        (const ffxCreateUpscaleVersion *)in_chain(desc->next, FFX_CREATE_UPSCALE_VERSION);
    PssrDevice *const pssr = backend && backend->device ? pssr_device_open(backend->device, create->max_upscale.width,
                                                                           create->max_upscale.height)
                                                        : NULL;
    Upscaler *const upscaler = pssr ? calloc(1, sizeof(*upscaler)) : NULL;
    if (upscaler) {
      InitializeCriticalSection(&upscaler->lock);
      upscaler->pssr = pssr;
      upscaler->d3d12_device = backend->device;
      upscaler->create = *create;
      upscaler->create.header.next = NULL;
      upscaler->has_version = version != NULL;
      upscaler->version = version ? version->version : 0;
      fsr_log("FSR context, up to %ux%u to %ux%u, flags 0x%x", create->max_render.width, create->max_render.height,
              create->max_upscale.width, create->max_upscale.height, (unsigned)create->flags);
      AcquireSRWLockExclusive(&upscalers_lock);
      upscaler->next = upscalers;
      upscalers = upscaler;
      ReleaseSRWLockExclusive(&upscalers_lock);
      *context = upscaler;
      return FFX_OK;
    }
    if (pssr) pssr_device_close(pssr);
  }
  const FfxLibrary *const library = ffx_original();
  return library ? create_original(library, context, desc, memory) : FFX_NO_PROVIDER;
}

__declspec(dllexport) uint32_t ffxDestroyContext(ffxContext *context, const ffxAllocationCallbacks *memory) {
  if (!context) return FFX_ERROR_PARAMETER;
  Upscaler *const upscaler = find(context);
  const FfxLibrary *const library = upscaler && !upscaler->original_tried ? NULL : ffx_original();
  if (!upscaler) return library ? library->destroy(context, memory) : FFX_ERROR_PARAMETER;
  AcquireSRWLockExclusive(&upscalers_lock);
  for (Upscaler **at = &upscalers; *at; at = &(*at)->next) {
    if (*at == upscaler) {
      *at = upscaler->next;
      break;
    }
  }
  ReleaseSRWLockExclusive(&upscalers_lock);
  if (upscaler->original) library->destroy(&upscaler->original, NULL);
  pssr_device_close(upscaler->pssr);
  DeleteCriticalSection(&upscaler->lock);
  free(upscaler);
  *context = NULL;
  return FFX_OK;
}

__declspec(dllexport) uint32_t ffxDispatch(ffxContext *context, const ffxHeader *desc) {
  if (!context || !desc) return FFX_ERROR_PARAMETER;
  Upscaler *const upscaler = find(context);
  if (!upscaler) {
    const FfxLibrary *const library = ffx_original();
    return library ? library->dispatch(context, desc) : FFX_ERROR_PARAMETER;
  }
  uint32_t result = FFX_ERROR_RUNTIME;
  bool done = false;
  EnterCriticalSection(&upscaler->lock);
  if (desc->type == FFX_DISPATCH_UPSCALE) {
    const ffxDispatchUpscale *const dispatch = (const ffxDispatchUpscale *)desc;
    PssrFrame frame;
    /* A frame PSSR has no equivalent for is FSR's alone. One that PSSR itself refused would be refused again. */
    if (!upscaler->use_original && pssr_map_frame(&upscaler->create, dispatch, &upscaler->jitter, &frame)) {
      done = pssr_device_dispatch(upscaler->pssr, dispatch, &frame);
      if (done) {
        result = FFX_OK;
      } else {
        fsr_log("PSSR is off for this game from here on. The game keeps FSR.");
        upscaler->use_original = true;
      }
    }
    upscaler->jitter = dispatch->jitter;
  }
  if (!done) {
    ffxContext *const original = original_context(upscaler);
    if (original) result = ffx_original()->dispatch(original, desc);
  }
  LeaveCriticalSection(&upscaler->lock);
  return result;
}

__declspec(dllexport) uint32_t ffxConfigure(ffxContext *context, const ffxHeader *desc) {
  if (!desc) return FFX_ERROR_PARAMETER;
  Upscaler *const upscaler = find(context);
  if (upscaler) {
    /* FSR's own tuning values: nothing of PSSR's. */
    uint32_t result = FFX_OK;
    EnterCriticalSection(&upscaler->lock);
    if (upscaler->original) result = ffx_original()->configure(&upscaler->original, desc);
    LeaveCriticalSection(&upscaler->lock);
    return result;
  }
  const FfxLibrary *const library = ffx_original();
  return library ? library->configure(context, desc) : FFX_NO_PROVIDER;
}

/* Once per mode: a game that asks draws at the size answered here, one that doesn't has the ratios built in. */
static void log_question(uint32_t quality, float ratio) {
  static LONG asked;
  const LONG bit = quality < 31 ? 1l << quality : 0;
  if (bit && !(InterlockedOr(&asked, bit) & bit)) 
    fsr_log("the game asks for the scale of FSR mode %u: %g", quality, ratio);
}

/* The questions about FSR's modes, which take no context. */
static uint32_t answer(const Upscaler *upscaler, ffxHeader *desc) {
  switch (desc->type) {
    case FFX_QUERY_UPSCALE_RATIO: {
      const ffxQueryUpscaleRatio *const query = (const ffxQueryUpscaleRatio *)desc;
      const float ratio = pssr_ratio_answer(player_scales(), query->quality);
      log_question(query->quality, ratio);
      if (!query->ratio || ratio == 0.0f) return FFX_ERROR_PARAMETER;
      *query->ratio = ratio;
      return FFX_OK;
    }
    case FFX_QUERY_UPSCALE_RENDER_RESOLUTION: {
      const ffxQueryRenderResolution *const query = (const ffxQueryRenderResolution *)desc;
      uint32_t width, height;
      log_question(query->quality, pssr_mode_ratio(player_scales(), query->quality));
      if (!pssr_render_resolution(player_scales(), query->quality, query->display_width, query->display_height, &width,
                                  &height))
        return FFX_ERROR_PARAMETER;
      if (query->render_width) *query->render_width = width;
      if (query->render_height) *query->render_height = height;
      return FFX_OK;
    }
    case FFX_QUERY_UPSCALE_JITTER_PHASE_COUNT: {
      const ffxQueryJitterPhaseCount *const query = (const ffxQueryJitterPhaseCount *)desc;
      if (!query->count || !query->render_width) return FFX_ERROR_PARAMETER;
      *query->count = pssr_jitter_phase_count(query->render_width, query->display_width);
      return FFX_OK;
    }
    case FFX_QUERY_UPSCALE_JITTER_OFFSET: {
      const ffxQueryJitterOffset *const query = (const ffxQueryJitterOffset *)desc;
      float x, y;
      if (!pssr_jitter_offset(query->index, query->count, &x, &y)) return FFX_ERROR_PARAMETER;
      if (query->x) *query->x = x;
      if (query->y) *query->y = y;
      return FFX_OK;
    }
    case FFX_QUERY_PROVIDER_VERSION: {
      ffxQueryProviderVersion *const query = (ffxQueryProviderVersion *)desc;
      if (!upscaler) return FFX_ERROR_UNKNOWN_DESCTYPE;
      query->id = FSR_VERSION_ID;
      query->name = "3.1.4";
      return FFX_OK;
    }
    case FFX_QUERY_UPSCALE_MEMORY: {
      const ffxQueryMemory *const query = (const ffxQueryMemory *)desc;
      if (!upscaler) return FFX_ERROR_UNKNOWN_DESCTYPE;
      if (!query->usage) return FFX_ERROR_PARAMETER;
      /* PSSR's memory is not the game's video memory: what it shares, and a context of this size. */
      query->usage->total = 0x0f600000ull + 8ull * upscaler->create.max_upscale.width * upscaler->create.max_upscale.height;
      query->usage->aliasable = 0;
      return FFX_OK;
    }
    case FFX_QUERY_UPSCALE_RESOURCES: {
      ffxQueryResources *const query = (ffxQueryResources *)desc;
      if (!upscaler) return FFX_ERROR_UNKNOWN_DESCTYPE;
      query->required = 1ull << 0 | 1ull << 1 | 1ull << 2; /* color, depth, motion vectors */
      query->optional = 1ull << 3;                         /* exposure */
      return FFX_OK;
    }
    default: return FFX_ERROR_UNKNOWN_DESCTYPE;
  }
}

__declspec(dllexport) uint32_t ffxQuery(ffxContext *context, ffxHeader *desc) {
  if (!desc) return FFX_ERROR_PARAMETER;
  Upscaler *const upscaler = find(context);
  /* A context of the game's own library answers for itself. */
  if (!upscaler) {
    const bool other = context && *context;
    const FfxLibrary *const library = other || (desc->type & FFX_EFFECT_MASK) != FFX_EFFECT_UPSCALE ? ffx_original() : NULL;
    if (other && !library) return FFX_ERROR_PARAMETER;
    if (library) return library->query(context, desc);
  }
  const uint32_t result = answer(upscaler, desc);
  if (result != FFX_ERROR_UNKNOWN_DESCTYPE) return result;
  if (upscaler) {
    EnterCriticalSection(&upscaler->lock);
    ffxContext *const original = original_context(upscaler);
    const uint32_t theirs = original ? ffx_original()->query(original, desc) : result;
    LeaveCriticalSection(&upscaler->lock);
    return theirs;
  }
  const FfxLibrary *const library = ffx_original();
  return library ? library->query(context, desc) : result;
}
