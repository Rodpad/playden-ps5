/*
 * Copyright © 2026 Playden contributors
 *
 * SPDX-License-Identifier: MIT
 */

#ifndef RADV_PS5_PSSR_H
#define RADV_PS5_PSSR_H

#include <stdint.h>

/* PSSR for a Windows game: the call a program inside Wine makes to have the
 * console's upscaler (libScePsml's MFSR2, PlayStation 5 Pro only) run in the
 * middle of a command buffer it is recording.
 *
 * It travels as the marker of vkCmdSetCheckpointNV, which Wine hands to the
 * driver as it is, so nothing in Wine changes. The driver does not advertise
 * VK_NV_device_diagnostic_checkpoints; the entry point exists for this alone,
 * and a marker without the magic is ignored. The call is carried out before
 * the entry point returns: result is 0, one of the values below, or the
 * system library's own error (0x8a8a....), and unless it is 0 nothing was
 * recorded. This header is also compiled for Windows: fixed layout, no
 * Vulkan types. */
#define RADV_PS5_PSSR_MAGIC   0x5253535059414c50ull /* "PLAYPSSR" */
#define RADV_PS5_PSSR_VERSION 2u

enum radv_ps5_pssr_op {
   /* Whether PSSR can run here: loads and starts the system library. */
   RADV_PS5_PSSR_OP_QUERY = 0,
   /* A context for one output size (output_width, output_height); sets context. */
   RADV_PS5_PSSR_OP_CREATE = 1,
   /* Gives a context back, once the GPU has finished everything submitted. */
   RADV_PS5_PSSR_OP_DESTROY = 2,
   /* Records the upscale. */
   RADV_PS5_PSSR_OP_DISPATCH = 3,
   /* After a call that came back NOT_HANDLED, on the same thread: Wine ends a
    * driver call that crashes without a result. PSSR stays off from here on,
    * and the calls of other threads and later ones are refused, not stuck. */
   RADV_PS5_PSSR_OP_GIVE_UP = 4,
};

enum radv_ps5_pssr_result {
   RADV_PS5_PSSR_OK = 0,
   /* The marker reached a driver that did not carry it out. */
   RADV_PS5_PSSR_NOT_HANDLED = -1,
   RADV_PS5_PSSR_BAD_CALL = -2,
   /* The system library is not there, or lacks a function. */
   RADV_PS5_PSSR_NO_LIBRARY = -3,
   RADV_PS5_PSSR_NO_MEMORY = -4,
   /* The command buffer cannot be cut here: wrong queue, inside a render
    * pass, or a query or conditional rendering is open. */
   RADV_PS5_PSSR_CANNOT_RECORD = -5,
   RADV_PS5_PSSR_BAD_IMAGE = -6,
   /* An earlier call crashed (GIVE_UP). */
   RADV_PS5_PSSR_CRASHED = -7,
};

enum radv_ps5_pssr_flags {
   RADV_PS5_PSSR_REVERSE_DEPTH = 1u << 0,
   RADV_PS5_PSSR_AUTO_EXPOSURE = 1u << 1,
   RADV_PS5_PSSR_RESET = 1u << 2,
};

/* An image: the VkImage, the VkFormat and VkImageAspectFlags to read or write
 * it with. Level 0, layer 0; in a layout shaders read (inputs) or write (the
 * output) it in, with everything written to it before visible to compute. */
struct radv_ps5_pssr_image {
   uint64_t image;
   uint32_t format;
   uint32_t aspect;
};

struct radv_ps5_pssr_call {
   uint64_t magic;
   uint32_t version;
   uint32_t size;
   uint32_t op;
   int32_t result;
   uint64_t context;
   uint32_t output_width, output_height;
   struct radv_ps5_pssr_image output;
   struct radv_ps5_pssr_image color;
   struct radv_ps5_pssr_image motion;
   struct radv_ps5_pssr_image depth;
   /* A 1x1 image, or image 0 for none (then with AUTO_EXPOSURE). */
   struct radv_ps5_pssr_image exposure;
   uint32_t render_width, render_height;
   /* In rendered pixels, as FSR takes them. */
   float jitter[2];
   float motion_scale[2];
   float motion_offset[2];
   float pre_exposure;
   uint32_t flags;
   /* The camera's near and far distances. The library refuses a frame unless
    * both are above 0 and far is the larger, whichever way the depth runs. */
   float near_plane, far_plane;
};

#if defined(__cplusplus)
static_assert(sizeof(struct radv_ps5_pssr_call) == 168, "one layout on both sides of Wine");
#else
_Static_assert(sizeof(struct radv_ps5_pssr_call) == 168, "one layout on both sides of Wine");
#endif

#endif /* RADV_PS5_PSSR_H */
