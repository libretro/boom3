/*
 * deko3d_backend: the deko3d renderer's device side, for the Nintendo
 * Switch.
 *
 * The same interface as the Vulkan and Direct3D backends - the list in
 * ../native_abi.inc, with the types ../vk/vk_backend.h declares - so the
 * engine side draws through it without knowing which is up.  What is
 * declared here beyond that list is what only this backend has: how it is
 * started, since each backend takes its own render interface, how its
 * frame reaches the frontend, and what it counts.
 */
#ifndef DEKO3D_BACKEND_H
#define DEKO3D_BACKEND_H

#include <stddef.h>

#include "../vk/vk_backend.h"

#ifdef __cplusplus
extern "C" {
#endif

struct retro_hw_render_interface_deko3d;

#define NATIVE_FN(ret, name, params, args)  ret deko3d_##name params;
#define NATIVE_VOID(name, params, args)     void deko3d_##name params;
#include "../native_abi.inc"
#undef NATIVE_FN
#undef NATIVE_VOID

/* Brings the backend up on the frontend's device, with a queue of its
 * own: libretro_deko3d.h shares the device and nothing else. */
int deko3d_start(const struct retro_hw_render_interface_deko3d *iface,
      unsigned width, unsigned height);

/* The frame deko3d_end_frame finished, handed to the frontend with the
 * fence that covers it.  The render interface is called from the thread
 * that calls retro_run and no other, and the frame may have been recorded
 * on the render thread, so the handing over is its own step: after the
 * render thread is joined, before video_refresh. */
void deko3d_present(void);

/* copies of the frame image made for the in-place pass, which Vulkan reads
 * through an input attachment instead */
unsigned deko3d_inplace_copies(void);
/* frames whose front end found every other frame slot still on the queue
 * and carried on in the ring it was in */
unsigned deko3d_slots_shared(void);

#ifdef __cplusplus
}
#endif

#endif
