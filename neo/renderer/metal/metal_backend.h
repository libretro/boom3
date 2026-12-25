/*
 * metal_backend: the Metal renderer's device side, in C.
 *
 * It answers the description of a frame every native renderer answers -
 * the functions, structs and enumerations of vk/vk_backend.h, which has
 * nothing Vulkan in it beyond its name - and owns everything Metal: the
 * textures and their uploads, the buffers the vertex cache streams
 * through, the pipeline states, the passes and the command buffers, on the
 * device and the command queue the frontend holds, and the frame's
 * handover to the frontend through the libretro Metal interface.
 *
 * There is no second copy of the description here.  The prototypes below
 * are expanded from native_abi.inc, the list tools/native_abi/gen.py makes
 * from vk_backend.h, with the types that header declares.
 *
 * Metal has no C interface: the backend sends Metal's objects their
 * messages through the Objective-C runtime, and links to that alone.  No
 * file of it is Objective-C.  Its shaders are AIR the tree carries
 * (metal/air, made by tools/metal_shaders/compile.sh from the GLSL the
 * Vulkan renderer draws with): there is no Metal shading language in the
 * core and nothing compiles a shader.
 *
 * Threads: a frame is recorded by the thread that owns it, which may be
 * the render thread.  The frontend's interface is called from the thread
 * that calls retro_run and no other: at metal_frame_handoff and at
 * metal_present.
 *
 * C89, and MSVC's rules are kept though it will never build this.
 */
#ifndef METAL_BACKEND_H
#define METAL_BACKEND_H

#include <stddef.h>

#include "../vk/vk_backend.h"

#ifdef __cplusplus
extern "C" {
#endif

struct retro_hw_render_interface_metal;

/* --- the shared description, as this backend's functions ---------------- */

#define NATIVE_FN(ret, name, params, args)  ret metal_##name params;
#define NATIVE_VOID(name, params, args)     void metal_##name params;
#include "../native_abi.inc"
#undef NATIVE_FN
#undef NATIVE_VOID

/* Four of those exist for the Vulkan backend alone and answer nothing
 * here: metal_negotiation is NULL, metal_init refuses (it takes the Vulkan
 * interface; this backend comes up through metal_start), and
 * metal_owner_violations and metal_upload_spills count what their names
 * say of this backend's own two sides. */

/* --- what is this backend's own ----------------------------------------- */

/* Up with the frontend's interface (context_reset), down with
 * metal_shutdown before the device goes (context_destroy).  Fails, leaving
 * nothing behind, without a device and a queue, where Metal does not take
 * the AIR, and where the build carries none. */
int metal_start(const struct retro_hw_render_interface_metal *iface,
      unsigned width, unsigned height);

/* The frontend's video driver was restarted under a context that was kept
 * (cache_context) and has its interface at iface now.  1 when the device
 * and the queue are the ones the backend is on: it goes on with everything
 * it has.  0 when they are not, and the backend has to be shut down and
 * started. */
int metal_restarted(const struct retro_hw_render_interface_metal *iface);

/* The frontend's interface as it is at the head of this frame, on the
 * thread that calls retro_run, with no frame being recorded.  The backend
 * goes on with it where it is of the same device and queue: a driver that
 * restarted under a kept context without a reset has freed the old one. */
void metal_interface_moved(const struct retro_hw_render_interface_metal *iface);

/* The frame metal_end_frame finished, handed to the frontend.  The render
 * interface is called from the thread that calls retro_run and no other,
 * and the frame may have been recorded on the render thread, so the
 * handing over is its own step: after the render thread is joined, before
 * video_refresh.  The frame's command buffers were committed by
 * metal_end_frame, so the frontend's work on the queue comes after them. */
void metal_present(void);

/* Where the backend says what Metal refused and why - a library, a
 * pipeline state: the text of Metal's own error.  The core hands it the
 * frontend's log; with none set nothing is said. */
void metal_set_log(void (*log)(const char *text));

/* Reported at unload, and meant to read 0 where the engine side asked
 * first (metal_shadows_available):
 *
 *  - a draw that asked for the depth bounds test, which Metal has not
 *    got, and was drawn without it: no pixel changes, the early-out is
 *    lost;
 *  - a draw that asked for a shadow volume built on the GPU, which this
 *    backend does not build, and was made from the indexes it had;
 *  - a handoff that found every other frame slot still on the GPU, where
 *    the front end carried on in the ring it was in: nothing waits. */
unsigned metal_depth_bounds_dropped(void);
unsigned metal_gpu_shadows_dropped(void);
unsigned metal_slots_shared(void);
/* passes that were opened, and how many of them had to load a colour
 * image back into the tile memory: what a frame costs on a tile GPU */
unsigned metal_passes(void);
unsigned metal_pass_loads(void);

#ifdef __cplusplus
}
#endif

#endif
