/*
 * d3d12_backend: the D3D12 renderer's device side.
 *
 * The same interface as the Vulkan and D3D11 backends - the list in
 * ../native_abi.inc, with the types ../vk/vk_backend.h declares - so the
 * engine side draws through it without knowing which is up.  What is
 * declared here beyond that list is what only this backend has: how it is
 * started, since each backend takes its own render interface, and what it
 * counts.
 *
 * C89, and MSVC builds it.
 */
#ifndef D3D12_BACKEND_H
#define D3D12_BACKEND_H

#include <stddef.h>

#include "../vk/vk_backend.h"

#ifdef __cplusplus
extern "C" {
#endif

struct retro_hw_render_interface_d3d12;

#define NATIVE_FN(ret, name, params, args)  ret d3d12_##name params;
#define NATIVE_VOID(name, params, args)     void d3d12_##name params;
#include "../native_abi.inc"
#undef NATIVE_FN
#undef NATIVE_VOID

/* Brings the backend up on the frontend's device and queue.  Version 2 of
 * the render interface is the floor: the frame is handed over by sync
 * index with a fence, and nothing here does it the version 1 way. */
int d3d12_start(const struct retro_hw_render_interface_d3d12 *iface,
      unsigned width, unsigned height);

/* The frontend's video driver was restarted and has its interface at iface
 * now, with a queue of its own.  1 when the device under it is the one the
 * backend is on and still works: the backend goes on with everything it
 * has, on the new queue.  0 when it is not, and the backend has to be shut
 * down and started. */
int d3d12_restarted(const struct retro_hw_render_interface_d3d12 *iface);

/* draws that asked for the depth bounds test and were drawn without it */
unsigned d3d12_depth_bounds_dropped(void);
/* copies of the frame image made for the in-place pass, which Vulkan reads
 * through an input attachment instead */
unsigned d3d12_inplace_copies(void);
/* frames whose front end found every other frame slot still on the queue
 * and carried on in the ring it was in */
unsigned d3d12_slots_shared(void);

#ifdef __cplusplus
}
#endif

#endif
