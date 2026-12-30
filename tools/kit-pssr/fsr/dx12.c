/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "dx12.h"

#include <initguid.h>
#include "interop.h"

#include <stdlib.h>
#include "original.h"
#include "radv_ps5_pssr.h"

DEFINE_GUID(IID_InteropDevice1, 0x902d8115, 0x59eb, 0x4406, 0x95, 0x18, 0xfe, 0x00, 0xf9, 0x91, 0xee, 0x65);

/* libScePsml has four contexts for the whole program. */
enum { MAX_CONTEXTS = 4 };
/* Frames after which the GPU is done with what an older frame used. */
enum { FRAMES_IN_FLIGHT = 8 };

typedef struct Context {
  uint64_t handle;
  uint32_t width, height;
  uint64_t last_used;
} Context;

/* A texture of ours, between the game's and PSSR's where PSSR does not take the game's. */
typedef struct Texture {
  ID3D12Resource *resource;
  uint32_t width, height;
  D3D12_RESOURCE_STATES state;
} Texture;

typedef struct Retired {
  ID3D12Resource *resource;
  uint64_t frame;
  struct Retired *next;
} Retired;

struct PssrDevice {
  ID3D12Device *device;
  InteropDevice *interop;
  VkDevice vk;
  HMODULE vulkan;
  PFN_vkCmdSetCheckpointNV call;
  PFN_vkCreateCommandPool create_pool;
  PFN_vkDestroyCommandPool destroy_pool;
  PFN_vkAllocateCommandBuffers allocate_buffers;
  PFN_vkBeginCommandBuffer begin;
  PFN_vkEndCommandBuffer end;
  PFN_vkCmdBlitImage blit;
  uint64_t frame;
  Context contexts[MAX_CONTEXTS];
  Texture color, motion, output;
  Texture flat_depth;
  float flat_value;
  Retired *retired;
  bool described;
};

/* ------------------------------------------------------------ the driver's call */

static struct radv_ps5_pssr_call new_call(uint32_t op) {
  struct radv_ps5_pssr_call call = {0};
  call.magic = RADV_PS5_PSSR_MAGIC;
  call.version = RADV_PS5_PSSR_VERSION;
  call.size = sizeof(call);
  call.op = op;
  call.result = RADV_PS5_PSSR_NOT_HANDLED;
  return call;
}

/* Every call to the driver. One that crashed inside it (Wine then ends it without a result) leaves PSSR's lock held,
 * and the next call, from the game's next context, would wait on it for ever: the driver is told to give up. */
static void call_driver(PssrDevice *device, VkCommandBuffer buffer, struct radv_ps5_pssr_call *call) {
  device->call(buffer, call);
  if (call->result != RADV_PS5_PSSR_NOT_HANDLED) return;
  struct radv_ps5_pssr_call give_up = new_call(RADV_PS5_PSSR_OP_GIVE_UP);
  device->call(buffer, &give_up);
  if (give_up.result == RADV_PS5_PSSR_OK) call->result = RADV_PS5_PSSR_CRASHED;
}

/* The calls that record nothing still go by a command buffer: one of ours, that is never submitted. */
static bool call_outside(PssrDevice *device, struct radv_ps5_pssr_call *call) {
  const VkCommandPoolCreateInfo pool_info = {.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
                                             .flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT};
  VkCommandPool pool;
  if (device->create_pool(device->vk, &pool_info, NULL, &pool) != VK_SUCCESS) return false;
  const VkCommandBufferAllocateInfo info = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
                                            .commandPool = pool,
                                            .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
                                            .commandBufferCount = 1};
  const VkCommandBufferBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
  VkCommandBuffer buffer;
  bool done = false;
  if (device->allocate_buffers(device->vk, &info, &buffer) == VK_SUCCESS &&
      device->begin(buffer, &begin) == VK_SUCCESS) {
    call_driver(device, buffer, call);
    device->end(buffer);
    done = true;
  }
  device->destroy_pool(device->vk, pool, NULL);
  return done;
}

static const char *result_text(int32_t result) {
  switch (result) {
    case RADV_PS5_PSSR_NOT_HANDLED: return "the driver does not know the call";
    case RADV_PS5_PSSR_BAD_CALL: return "the driver refused the call";
    case RADV_PS5_PSSR_NO_LIBRARY: return "PSSR's system library is not there";
    case RADV_PS5_PSSR_NO_MEMORY: return "not enough memory";
    case RADV_PS5_PSSR_CANNOT_RECORD: return "not possible at this point of the command list";
    case RADV_PS5_PSSR_CRASHED: return "PSSR crashed";
    case RADV_PS5_PSSR_BAD_IMAGE: return "a texture PSSR does not take";
    default: return (uint32_t)result == 0x8a8a0012u ? "the game does not run in PS5 Pro mode" : "PSSR's own error";
  }
}

static void drop_context(PssrDevice *device, Context *context) {
  struct radv_ps5_pssr_call call = new_call(RADV_PS5_PSSR_OP_DESTROY);
  call.context = context->handle;
  if (context->handle) call_outside(device, &call);
  *context = (Context){0};
}

static Context *context_for(PssrDevice *device, uint32_t width, uint32_t height, int32_t *result) {
  for (int i = 0; i < MAX_CONTEXTS; i++) {
    if (device->contexts[i].handle && device->contexts[i].width == width && device->contexts[i].height == height)
      return &device->contexts[i];
  }
  /* A game that changes its output size does it rarely (a settings screen). The contexts of the other sizes go, once
   * no frame that uses them can still run: then the driver waits for the GPU for nothing. */
  Context *slot = NULL;
  for (int i = 0; i < MAX_CONTEXTS; i++) {
    Context *context = &device->contexts[i];
    if (context->handle && context->last_used + FRAMES_IN_FLIGHT < device->frame) drop_context(device, context);
    if (!context->handle && !slot) slot = context;
  }
  *result = RADV_PS5_PSSR_NO_MEMORY;
  if (!slot) return NULL;
  struct radv_ps5_pssr_call call = new_call(RADV_PS5_PSSR_OP_CREATE);
  call.output_width = width;
  call.output_height = height;
  if (!call_outside(device, &call)) return NULL;
  *result = call.result;
  if (call.result != RADV_PS5_PSSR_OK) return NULL;
  *slot = (Context){call.context, width, height, device->frame};
  return slot;
}

/* ------------------------------------------------------------------- the device */

PssrDevice *pssr_device_open(void *d3d12_device, uint32_t output_width, uint32_t output_height) {
  PssrDevice *device = calloc(1, sizeof(*device));
  if (!device) return NULL;
  device->device = d3d12_device;
  if (FAILED(ID3D12Device_QueryInterface(device->device, &IID_InteropDevice1, (void **)&device->interop))) {
    fsr_log("PSSR is off: the game's Direct3D 12 is not vkd3d-proton's");
    free(device);
    return NULL;
  }
  ID3D12Device_AddRef(device->device);
  VkInstance instance;
  VkPhysicalDevice physical;
  const char *why = "the game's Vulkan device is not reachable";
  if (SUCCEEDED(device->interop->lpVtbl->GetVulkanHandles(device->interop, &instance, &physical, &device->vk)) &&
      (device->vulkan = LoadLibraryW(L"vulkan-1.dll"))) {
    const PFN_vkGetDeviceProcAddr get =
        (PFN_vkGetDeviceProcAddr)(void *)GetProcAddress(device->vulkan, "vkGetDeviceProcAddr");
#define LOAD(field, name) device->field = get ? (PFN_##name)(void *)get(device->vk, #name) : NULL
    LOAD(call, vkCmdSetCheckpointNV);
    LOAD(create_pool, vkCreateCommandPool);
    LOAD(destroy_pool, vkDestroyCommandPool);
    LOAD(allocate_buffers, vkAllocateCommandBuffers);
    LOAD(begin, vkBeginCommandBuffer);
    LOAD(end, vkEndCommandBuffer);
    LOAD(blit, vkCmdBlitImage);
#undef LOAD
    if (!device->call) {
      why = "the runtime kit's graphics driver has no PSSR";
    } else if (device->create_pool && device->destroy_pool && device->allocate_buffers && device->begin &&
               device->end && device->blit) {
      struct radv_ps5_pssr_call query = new_call(RADV_PS5_PSSR_OP_QUERY);
      int32_t result = RADV_PS5_PSSR_NOT_HANDLED;
      if (call_outside(device, &query)) result = query.result;
      if (result == RADV_PS5_PSSR_OK && context_for(device, output_width, output_height, &result)) {
        fsr_log("PSSR is on: %ux%u", output_width, output_height);
        return device;
      }
      why = result_text(result);
      fsr_log("PSSR answers 0x%08x", (unsigned)result);
    }
  }
  fsr_log("PSSR is off: %s. The game keeps its own.", why);
  pssr_device_close(device);
  return NULL;
}

static void free_retired(PssrDevice *device, bool all) {
  for (Retired **at = &device->retired; *at;) {
    Retired *const old = *at;
    if (!all && old->frame + FRAMES_IN_FLIGHT >= device->frame) {
      at = &old->next;
      continue;
    }
    ID3D12Resource_Release(old->resource);
    *at = old->next;
    free(old);
  }
}

static void retire(PssrDevice *device, Texture *texture) {
  if (texture->resource) {
    Retired *old = malloc(sizeof(*old));
    if (old) {
      *old = (Retired){texture->resource, device->frame, device->retired};
      device->retired = old;
    }
  }
  *texture = (Texture){0};
}

void pssr_device_close(PssrDevice *device) {
  for (int i = 0; i < MAX_CONTEXTS; i++) drop_context(device, &device->contexts[i]);
  retire(device, &device->color);
  retire(device, &device->motion);
  retire(device, &device->output);
  retire(device, &device->flat_depth);
  free_retired(device, true);
  if (device->interop) device->interop->lpVtbl->Release(device->interop);
  ID3D12Device_Release(device->device);
  if (device->vulkan) FreeLibrary(device->vulkan);
  free(device);
}

static bool texture_ready(PssrDevice *device, Texture *texture, DXGI_FORMAT format, uint32_t width, uint32_t height) {
  if (texture->resource && texture->width == width && texture->height == height) return true;
  retire(device, texture);
  const D3D12_HEAP_PROPERTIES heap = {.Type = D3D12_HEAP_TYPE_DEFAULT};
  const D3D12_RESOURCE_DESC desc = {.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D,
                                    .Width = width,
                                    .Height = height,
                                    .DepthOrArraySize = 1,
                                    .MipLevels = 1,
                                    .Format = format,
                                    .SampleDesc = {1, 0},
                                    .Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS};
  if (FAILED(ID3D12Device_CreateCommittedResource(device->device, &heap, D3D12_HEAP_FLAG_NONE, &desc,
                                                  D3D12_RESOURCE_STATE_COPY_DEST, NULL, &IID_ID3D12Resource,
                                                  (void **)&texture->resource))) {
    texture->resource = NULL;
    return false;
  }
  texture->width = width;
  texture->height = height;
  texture->state = D3D12_RESOURCE_STATE_COPY_DEST;
  return true;
}

void *pssr_device_flat_depth(PssrDevice *device, void *command_list, uint32_t width, uint32_t height, float value) {
  ID3D12GraphicsCommandList *const list = command_list;
  Texture *const texture = &device->flat_depth;
  if (texture->resource && texture->width == width && texture->height == height && device->flat_value == value)
    return texture->resource;
  retire(device, texture);
  /* Views for clearing are read when the command is recorded: the heap can go at once. */
  const D3D12_DESCRIPTOR_HEAP_DESC views = {.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV, .NumDescriptors = 1};
  const D3D12_HEAP_PROPERTIES heap = {.Type = D3D12_HEAP_TYPE_DEFAULT};
  const D3D12_RESOURCE_DESC desc = {.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D,
                                    .Width = width,
                                    .Height = height,
                                    .DepthOrArraySize = 1,
                                    .MipLevels = 1,
                                    .Format = DXGI_FORMAT_D32_FLOAT,
                                    .SampleDesc = {1, 0},
                                    .Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL};
  const D3D12_CLEAR_VALUE clear = {.Format = DXGI_FORMAT_D32_FLOAT, .DepthStencil = {value, 0}};
  ID3D12DescriptorHeap *view = NULL;
  if (FAILED(ID3D12Device_CreateDescriptorHeap(device->device, &views, &IID_ID3D12DescriptorHeap, (void **)&view)))
    return NULL;
  if (FAILED(ID3D12Device_CreateCommittedResource(device->device, &heap, D3D12_HEAP_FLAG_NONE, &desc,
                                                  D3D12_RESOURCE_STATE_DEPTH_WRITE, &clear, &IID_ID3D12Resource,
                                                  (void **)&texture->resource))) {
    texture->resource = NULL;
  } else {
    const D3D12_CPU_DESCRIPTOR_HANDLE at = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(view);
    ID3D12Device_CreateDepthStencilView(device->device, texture->resource, NULL, at);
    ID3D12GraphicsCommandList_ClearDepthStencilView(list, at, D3D12_CLEAR_FLAG_DEPTH, value, 0, 0, NULL);
    const D3D12_RESOURCE_BARRIER barrier = {
        .Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION,
        .Transition = {.pResource = texture->resource,
                       .Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,
                       .StateBefore = D3D12_RESOURCE_STATE_DEPTH_WRITE,
                       .StateAfter = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE}};
    ID3D12GraphicsCommandList_ResourceBarrier(list, 1, &barrier);
    texture->width = width;
    texture->height = height;
    device->flat_value = value;
  }
  ID3D12DescriptorHeap_Release(view);
  return texture->resource;
}

/* ---------------------------------------------------------------- the formats */

/* The format to read a color, motion or exposure texture as: the resource's own, or the one that games view a
 * typeless resource with. */
static VkFormat color_format(DXGI_FORMAT format) {
  switch (format) {
    case DXGI_FORMAT_R32G32B32A32_TYPELESS:
    case DXGI_FORMAT_R32G32B32A32_FLOAT: return VK_FORMAT_R32G32B32A32_SFLOAT;
    case DXGI_FORMAT_R16G16B16A16_TYPELESS:
    case DXGI_FORMAT_R16G16B16A16_FLOAT: return VK_FORMAT_R16G16B16A16_SFLOAT;
    case DXGI_FORMAT_R16G16B16A16_UNORM: return VK_FORMAT_R16G16B16A16_UNORM;
    case DXGI_FORMAT_R16G16B16A16_SNORM: return VK_FORMAT_R16G16B16A16_SNORM;
    case DXGI_FORMAT_R32G32_TYPELESS:
    case DXGI_FORMAT_R32G32_FLOAT: return VK_FORMAT_R32G32_SFLOAT;
    case DXGI_FORMAT_R10G10B10A2_TYPELESS:
    case DXGI_FORMAT_R10G10B10A2_UNORM: return VK_FORMAT_A2B10G10R10_UNORM_PACK32;
    case DXGI_FORMAT_R11G11B10_FLOAT: return VK_FORMAT_B10G11R11_UFLOAT_PACK32;
    case DXGI_FORMAT_R8G8B8A8_TYPELESS:
    case DXGI_FORMAT_R8G8B8A8_UNORM:
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: return VK_FORMAT_R8G8B8A8_UNORM;
    case DXGI_FORMAT_B8G8R8A8_TYPELESS:
    case DXGI_FORMAT_B8G8R8A8_UNORM:
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: return VK_FORMAT_B8G8R8A8_UNORM;
    case DXGI_FORMAT_R16G16_TYPELESS:
    case DXGI_FORMAT_R16G16_FLOAT: return VK_FORMAT_R16G16_SFLOAT;
    case DXGI_FORMAT_R16G16_UNORM: return VK_FORMAT_R16G16_UNORM;
    case DXGI_FORMAT_R16G16_SNORM: return VK_FORMAT_R16G16_SNORM;
    case DXGI_FORMAT_R32_TYPELESS:
    case DXGI_FORMAT_R32_FLOAT: return VK_FORMAT_R32_SFLOAT;
    case DXGI_FORMAT_R16_TYPELESS:
    case DXGI_FORMAT_R16_FLOAT: return VK_FORMAT_R16_SFLOAT;
    case DXGI_FORMAT_R16_UNORM: return VK_FORMAT_R16_UNORM;
    default: return VK_FORMAT_UNDEFINED;
  }
}

static bool is_depth(VkFormat format) {
  return format == VK_FORMAT_D16_UNORM || format == VK_FORMAT_X8_D24_UNORM_PACK32 || format == VK_FORMAT_D32_SFLOAT ||
         format == VK_FORMAT_D16_UNORM_S8_UINT || format == VK_FORMAT_D24_UNORM_S8_UINT ||
         format == VK_FORMAT_D32_SFLOAT_S8_UINT;
}

/* What PSSR takes for the picture. */
static bool is_pssr_color(VkFormat format) {
  return format == VK_FORMAT_R16G16B16A16_SFLOAT || format == VK_FORMAT_B10G11R11_UFLOAT_PACK32;
}

static D3D12_RESOURCE_STATES d3d12_state(uint32_t state) {
  D3D12_RESOURCE_STATES out = D3D12_RESOURCE_STATE_COMMON;
  if (state & FFX_STATE_UNORDERED_ACCESS) out |= D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
  if (state & FFX_STATE_COMPUTE_READ) out |= D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
  if (state & FFX_STATE_PIXEL_READ) out |= D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
  if (state & FFX_STATE_COPY_SRC) out |= D3D12_RESOURCE_STATE_COPY_SOURCE;
  if (state & FFX_STATE_COPY_DEST) out |= D3D12_RESOURCE_STATE_COPY_DEST;
  if (state & FFX_STATE_INDIRECT) out |= D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT;
  if (state & FFX_STATE_RENDER_TARGET) out |= D3D12_RESOURCE_STATE_RENDER_TARGET;
  if (state & FFX_STATE_DEPTH_ATTACHMENT) out |= D3D12_RESOURCE_STATE_DEPTH_WRITE;
  return out;
}

/* ------------------------------------------------------------------ the frame */

/* A texture of the frame: the game's, and the state the game gave it in. */
typedef struct Input {
  ID3D12Resource *resource;
  D3D12_RESOURCE_STATES given, now;
  VkImage image;
  VkFormat format;
  uint32_t width, height;
  D3D12_RESOURCE_FLAGS flags;
} Input;

static bool input_from(PssrDevice *device, const ffxResource *from, Input *out) {
  D3D12_RESOURCE_DESC desc;
  UINT64 handle = 0, offset = 0;
  VkFormat format = VK_FORMAT_UNDEFINED;
  *out = (Input){.resource = from->resource, .given = d3d12_state(from->state), .now = d3d12_state(from->state)};
  desc = ID3D12Resource_GetDesc(out->resource);
  if (desc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D || desc.SampleDesc.Count != 1) return false;
  if (FAILED(device->interop->lpVtbl->GetVulkanResourceInfo1(device->interop, out->resource, &handle, &offset,
                                                             &format)) ||
      !handle)
    return false;
  out->image = (VkImage)handle;
  out->format = is_depth(format) ? format : color_format(desc.Format);
  out->width = (uint32_t)desc.Width;
  out->height = desc.Height;
  out->flags = desc.Flags;
  return out->format != VK_FORMAT_UNDEFINED;
}

typedef struct Barriers {
  D3D12_RESOURCE_BARRIER list[8];
  UINT count;
} Barriers;

static void change(Barriers *barriers, ID3D12Resource *resource, D3D12_RESOURCE_STATES *now, D3D12_RESOURCE_STATES to) {
  if (!resource) return;
  if (*now == to || (to && (*now & to) == to)) {
    if (to != D3D12_RESOURCE_STATE_UNORDERED_ACCESS) return;
    barriers->list[barriers->count++] =
        (D3D12_RESOURCE_BARRIER){.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV, .UAV = {.pResource = resource}};
    return;
  }
  barriers->list[barriers->count++] =
      (D3D12_RESOURCE_BARRIER){.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION,
                               .Transition = {.pResource = resource,
                                              .Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,
                                              .StateBefore = *now,
                                              .StateAfter = to}};
  *now = to;
}

static void flush(ID3D12GraphicsCommandList *list, Barriers *barriers) {
  if (barriers->count) ID3D12GraphicsCommandList_ResourceBarrier(list, barriers->count, barriers->list);
  barriers->count = 0;
}

static void blit(PssrDevice *device, VkCommandBuffer buffer, ID3D12Resource *from, ID3D12Resource *to,
                 uint32_t from_width, uint32_t from_height, uint32_t to_width, uint32_t to_height) {
  UINT64 source = 0, target = 0, offset;
  VkFormat format;
  VkImageLayout source_layout = VK_IMAGE_LAYOUT_GENERAL, target_layout = VK_IMAGE_LAYOUT_GENERAL;
  InteropDevice *const interop = device->interop;
  interop->lpVtbl->GetVulkanResourceInfo1(interop, from, &source, &offset, &format);
  interop->lpVtbl->GetVulkanResourceInfo1(interop, to, &target, &offset, &format);
  interop->lpVtbl->GetVulkanImageLayout(interop, from, D3D12_RESOURCE_STATE_COPY_SOURCE, &source_layout);
  interop->lpVtbl->GetVulkanImageLayout(interop, to, D3D12_RESOURCE_STATE_COPY_DEST, &target_layout);
  const VkImageSubresourceLayers layer = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  const VkImageBlit region = {
      .srcSubresource = layer,
      .srcOffsets = {{0, 0, 0}, {(int32_t)from_width, (int32_t)from_height, 1}},
      .dstSubresource = layer,
      .dstOffsets = {{0, 0, 0}, {(int32_t)to_width, (int32_t)to_height, 1}},
  };
  device->blit(buffer, (VkImage)source, source_layout, (VkImage)target, target_layout, 1, &region, VK_FILTER_NEAREST);
}

static struct radv_ps5_pssr_image pssr_image(VkImage image, VkFormat format) {
  return (struct radv_ps5_pssr_image){(uint64_t)image, (uint32_t)format,
                                      is_depth(format) ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT};
}

static VkImage texture_image(PssrDevice *device, const Texture *texture) {
  UINT64 image = 0, offset = 0;
  VkFormat format;
  device->interop->lpVtbl->GetVulkanResourceInfo1(device->interop, texture->resource, &image, &offset, &format);
  return (VkImage)image;
}

bool pssr_device_dispatch(PssrDevice *device, const ffxDispatchUpscale *dispatch, const PssrFrame *frame) {
  ID3D12GraphicsCommandList *const list = dispatch->command_list;
  InteropDevice *const interop = device->interop;
  if (ID3D12GraphicsCommandList_GetType(list) != D3D12_COMMAND_LIST_TYPE_DIRECT) {
    fsr_log("the game upscales on a compute queue, where PSSR does not run");
    return false;
  }
  device->frame++;
  free_retired(device, false);

  Input color, depth, motion, output, exposure = {0};
  if (!input_from(device, &dispatch->color, &color) || !input_from(device, &dispatch->depth, &depth) ||
      !input_from(device, &dispatch->motion, &motion) || !input_from(device, &dispatch->output, &output)) {
    fsr_log("a texture of the frame has a kind or format PSSR has no equivalent for");
    return false;
  }
  bool has_exposure = false;
  if (!frame->auto_exposure) has_exposure = input_from(device, &dispatch->exposure, &exposure);
  if (!has_exposure) exposure = (Input){0};

  /* PSSR reads and writes two formats. Any other passes by a texture of ours. */
  const bool copy_color = !is_pssr_color(color.format);
  const bool copy_output = !is_pssr_color(output.format) || !(output.flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
  const bool copy_motion = frame->shrink_motion;
  if (color.width < frame->render_width || color.height < frame->render_height || output.width < frame->output_width ||
      output.height < frame->output_height || is_depth(color.format) || is_depth(output.format) ||
      is_depth(motion.format) || (copy_motion && (motion.width < frame->output_width || motion.height < frame->output_height))) {
    fsr_log("the frame's textures are smaller than its sizes say");
    return false;
  }
  if (!device->described) {
    device->described = true;
    fsr_log("first frame: %ux%u to %ux%u, color %d%s, output %d%s, motion %d%s, depth %d%s, exposure %s",
            frame->render_width, frame->render_height, frame->output_width, frame->output_height, (int)color.format,
            copy_color ? " (converted)" : "", (int)output.format, copy_output ? " (converted)" : "",
            (int)motion.format, copy_motion ? " (scaled)" : "", (int)depth.format,
            frame->reverse_depth ? " (reversed)" : "", has_exposure ? "the game's" : "automatic");
  }
  if ((copy_color && !texture_ready(device, &device->color, DXGI_FORMAT_R16G16B16A16_FLOAT, frame->render_width,
                                    frame->render_height)) ||
      (copy_motion && !texture_ready(device, &device->motion, DXGI_FORMAT_R16G16_FLOAT, frame->render_width,
                                     frame->render_height)) ||
      (copy_output && !texture_ready(device, &device->output, DXGI_FORMAT_R16G16B16A16_FLOAT, frame->output_width,
                                     frame->output_height))) {
    fsr_log("no memory for PSSR's textures");
    return false;
  }
  int32_t result = 0;
  Context *const context = context_for(device, frame->output_width, frame->output_height, &result);
  if (!context) {
    fsr_log("no PSSR context for %ux%u: %s (0x%08x)", frame->output_width, frame->output_height, result_text(result),
            (unsigned)result);
    return false;
  }

  VkCommandBuffer buffer = VK_NULL_HANDLE;
  Barriers barriers = {.count = 0};
  const D3D12_RESOURCE_STATES read = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
  if (copy_color || copy_motion) {
    if (copy_color) {
      change(&barriers, color.resource, &color.now, D3D12_RESOURCE_STATE_COPY_SOURCE);
      change(&barriers, device->color.resource, &device->color.state, D3D12_RESOURCE_STATE_COPY_DEST);
    }
    if (copy_motion) {
      change(&barriers, motion.resource, &motion.now, D3D12_RESOURCE_STATE_COPY_SOURCE);
      change(&barriers, device->motion.resource, &device->motion.state, D3D12_RESOURCE_STATE_COPY_DEST);
    }
    flush(list, &barriers);
    if (SUCCEEDED(interop->lpVtbl->BeginVkCommandBufferInterop(interop, (ID3D12CommandList *)list, &buffer))) {
      if (copy_color)
        blit(device, buffer, color.resource, device->color.resource, frame->render_width, frame->render_height,
             frame->render_width, frame->render_height);
      if (copy_motion)
        blit(device, buffer, motion.resource, device->motion.resource, frame->output_width, frame->output_height,
             frame->render_width, frame->render_height);
      interop->lpVtbl->EndVkCommandBufferInterop(interop, (ID3D12CommandList *)list);
    }
  }
  if (copy_color)
    change(&barriers, device->color.resource, &device->color.state, read);
  else
    change(&barriers, color.resource, &color.now, read);
  if (copy_motion)
    change(&barriers, device->motion.resource, &device->motion.state, read);
  else
    change(&barriers, motion.resource, &motion.now, read);
  change(&barriers, depth.resource, &depth.now, read);
  change(&barriers, exposure.resource, &exposure.now, read);
  if (copy_output)
    change(&barriers, device->output.resource, &device->output.state, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
  else
    change(&barriers, output.resource, &output.now, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
  flush(list, &barriers);

  struct radv_ps5_pssr_call call = new_call(RADV_PS5_PSSR_OP_DISPATCH);
  call.context = context->handle;
  call.output_width = frame->output_width;
  call.output_height = frame->output_height;
  call.output = copy_output ? pssr_image(texture_image(device, &device->output), VK_FORMAT_R16G16B16A16_SFLOAT)
                            : pssr_image(output.image, output.format);
  call.color = copy_color ? pssr_image(texture_image(device, &device->color), VK_FORMAT_R16G16B16A16_SFLOAT)
                          : pssr_image(color.image, color.format);
  call.motion = copy_motion ? pssr_image(texture_image(device, &device->motion), VK_FORMAT_R16G16_SFLOAT)
                            : pssr_image(motion.image, motion.format);
  call.depth = pssr_image(depth.image, depth.format);
  if (has_exposure) call.exposure = pssr_image(exposure.image, exposure.format);
  call.render_width = frame->render_width;
  call.render_height = frame->render_height;
  for (int i = 0; i < 2; i++) {
    call.jitter[i] = frame->jitter[i];
    call.motion_scale[i] = frame->motion_scale[i];
    call.motion_offset[i] = frame->motion_offset[i];
  }
  call.pre_exposure = frame->pre_exposure;
  call.near_plane = frame->near_plane;
  call.far_plane = frame->far_plane;
  /* A context that has not seen the last frame has no history of it. */
  const bool reset = frame->reset || context->last_used + 1 != device->frame;
  call.flags = (frame->reverse_depth ? RADV_PS5_PSSR_REVERSE_DEPTH : 0) |
               (has_exposure ? 0 : RADV_PS5_PSSR_AUTO_EXPOSURE) | (reset ? RADV_PS5_PSSR_RESET : 0);
  if (SUCCEEDED(interop->lpVtbl->BeginVkCommandBufferInterop(interop, (ID3D12CommandList *)list, &buffer))) {
    call_driver(device, buffer, &call);
    interop->lpVtbl->EndVkCommandBufferInterop(interop, (ID3D12CommandList *)list);
  }
  const bool done = call.result == RADV_PS5_PSSR_OK;
  if (done) {
    context->last_used = device->frame;
  } else {
    fsr_log("PSSR refused the frame: %s (0x%08x)", result_text(call.result), (unsigned)call.result);
  }

  if (done && copy_output) {
    change(&barriers, device->output.resource, &device->output.state, D3D12_RESOURCE_STATE_COPY_SOURCE);
    change(&barriers, output.resource, &output.now, D3D12_RESOURCE_STATE_COPY_DEST);
    flush(list, &barriers);
    if (SUCCEEDED(interop->lpVtbl->BeginVkCommandBufferInterop(interop, (ID3D12CommandList *)list, &buffer))) {
      blit(device, buffer, device->output.resource, output.resource, frame->output_width, frame->output_height,
           frame->output_width, frame->output_height);
      interop->lpVtbl->EndVkCommandBufferInterop(interop, (ID3D12CommandList *)list);
    }
  }
  /* Everything of the game's as it was given. */
  Input *const inputs[] = {&color, &motion, &depth, &exposure, &output};
  for (int i = 0; i < 5; i++) {
    if (inputs[i]->resource && (inputs[i]->now != inputs[i]->given || inputs[i] == &output))
      change(&barriers, inputs[i]->resource, &inputs[i]->now, inputs[i]->given);
  }
  flush(list, &barriers);
  return done;
}
