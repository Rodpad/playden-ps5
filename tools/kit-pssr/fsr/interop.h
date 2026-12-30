/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PLAYDEN_FSR_INTEROP_H
#define PLAYDEN_FSR_INTEROP_H
/* vkd3d-proton's ID3D12DXVKInteropDevice1 (include/vkd3d_device_vkd3d_ext.idl): the Vulkan side of a Direct3D 12
 * device. */
#define COBJMACROS
#define WIDL_C_INLINE_WRAPPERS
#include <windows.h>
#include <d3d12.h>
#include <vulkan/vulkan_core.h>

typedef struct InteropDevice InteropDevice;
typedef struct InteropDeviceVtbl {
  HRESULT(STDMETHODCALLTYPE *QueryInterface)(InteropDevice *, REFIID, void **);
  ULONG(STDMETHODCALLTYPE *AddRef)(InteropDevice *);
  ULONG(STDMETHODCALLTYPE *Release)(InteropDevice *);
  HRESULT(STDMETHODCALLTYPE *GetDXGIAdapter)(InteropDevice *, REFIID, void **);
  HRESULT(STDMETHODCALLTYPE *GetInstanceExtensions)(InteropDevice *, UINT *, const char **);
  HRESULT(STDMETHODCALLTYPE *GetDeviceExtensions)(InteropDevice *, UINT *, const char **);
  HRESULT(STDMETHODCALLTYPE *GetDeviceFeatures)(InteropDevice *, const VkPhysicalDeviceFeatures2 **);
  HRESULT(STDMETHODCALLTYPE *GetVulkanHandles)(InteropDevice *, VkInstance *, VkPhysicalDevice *, VkDevice *);
  HRESULT(STDMETHODCALLTYPE *GetVulkanQueueInfo)(InteropDevice *, ID3D12CommandQueue *, VkQueue *, UINT32 *);
  void(STDMETHODCALLTYPE *GetVulkanImageLayout)(InteropDevice *, ID3D12Resource *, D3D12_RESOURCE_STATES,
                                                VkImageLayout *);
  HRESULT(STDMETHODCALLTYPE *GetVulkanResourceInfo)(InteropDevice *, ID3D12Resource *, UINT64 *, UINT64 *);
  HRESULT(STDMETHODCALLTYPE *LockCommandQueue)(InteropDevice *, ID3D12CommandQueue *);
  HRESULT(STDMETHODCALLTYPE *UnlockCommandQueue)(InteropDevice *, ID3D12CommandQueue *);
  HRESULT(STDMETHODCALLTYPE *GetVulkanResourceInfo1)(InteropDevice *, ID3D12Resource *, UINT64 *, UINT64 *, VkFormat *);
  HRESULT(STDMETHODCALLTYPE *CreateInteropCommandQueue)(InteropDevice *, const D3D12_COMMAND_QUEUE_DESC *, UINT32,
                                                        ID3D12CommandQueue **);
  HRESULT(STDMETHODCALLTYPE *CreateInteropCommandAllocator)(InteropDevice *, D3D12_COMMAND_LIST_TYPE, UINT32,
                                                            ID3D12CommandAllocator **);
  HRESULT(STDMETHODCALLTYPE *BeginVkCommandBufferInterop)(InteropDevice *, ID3D12CommandList *, VkCommandBuffer *);
  HRESULT(STDMETHODCALLTYPE *EndVkCommandBufferInterop)(InteropDevice *, ID3D12CommandList *);
} InteropDeviceVtbl;
struct InteropDevice {
  const InteropDeviceVtbl *lpVtbl;
};

#endif
