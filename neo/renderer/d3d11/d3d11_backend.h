/*
 * d3d11_backend: the Direct3D 11 renderer's device side, in C.
 *
 * It answers the description of a frame every native renderer answers -
 * the functions, structs and enumerations of vk/vk_backend.h, which has
 * nothing Vulkan in it beyond its name - and owns everything D3D11: the
 * device the frontend already holds, textures and their uploads, the
 * buffers the vertex cache streams through, the state objects and shader
 * bytecode, and the frame's handover to the frontend through the libretro
 * D3D11 interface.
 *
 * There is no second copy of the description here.  The prototypes below
 * are expanded from native_abi.inc, the list tools/native_abi/gen.py makes
 * from vk_backend.h, with the types that header declares; so this backend
 * cannot take a different struct, a different enumerator or a different
 * argument list from the one the engine side fills, and the dispatcher's
 * table holds it without a cast.
 *
 * The shader bytecode is DXBC built ahead of the build by
 * tools/d3d_shaders/compile.sh from the same GLSL the Vulkan renderer
 * draws with, so nothing here compiles a shader.
 *
 * Threads: every call is made from the thread that owns the frame.
 *
 * C89, and MSVC builds it.
 */
#ifndef D3D11_BACKEND_H
#define D3D11_BACKEND_H

#include <stddef.h>

#include "../vk/vk_backend.h"

#ifdef __cplusplus
extern "C" {
#endif

struct retro_hw_render_interface_d3d11;

/* --- the shared description, as this backend's functions ---------------- */

#define NATIVE_FN(ret, name, params, args)  ret d3d11_##name params;
#define NATIVE_VOID(name, params, args)     void d3d11_##name params;
#include "../native_abi.inc"
#undef NATIVE_FN
#undef NATIVE_VOID

/* Four of those exist for the Vulkan backend alone and answer nothing here:
 * d3d11_negotiation is NULL (Direct3D is handed a device and negotiates
 * nothing), d3d11_init refuses (it takes the Vulkan interface; this
 * backend comes up through d3d11_start), and d3d11_owner_violations and
 * d3d11_upload_spills are 0 (they count the Vulkan backend's two-sided
 * render thread). */

/* --- what is this backend's own ----------------------------------------- */

/* Up with the frontend's interface (context_reset), down with
 * d3d11_shutdown before the device goes (context_destroy).  Fails, leaving
 * nothing behind, on an interface older than version 2, on a device below
 * feature level 11, and where the build carries no bytecode. */
int d3d11_start(const struct retro_hw_render_interface_d3d11 *iface,
      unsigned width, unsigned height);

/* The frontend's video driver was restarted and has its interface at iface
 * now.  1 when the device under it is the one the backend is on and still
 * works: the backend goes on with everything it has.  0 when it is not,
 * and the backend has to be shut down and started; the interface is taken
 * either way, so that the shutdown has a lock to take. */
int d3d11_restarted(const struct retro_hw_render_interface_d3d11 *iface);

/* Reported at unload, and meant to read 0 where the engine side asked
 * first (d3d11_shadows_available, d3d11_depth_read_ready):
 *
 *  - a draw that asked for the depth bounds test, which D3D11 has only
 *    through vendor extensions, and was drawn without it: no pixel
 *    changes, the early-out is lost;
 *  - a draw that asked for a shadow volume built on the GPU, which this
 *    backend does not build, and was made from the indexes it had;
 *  - a copy of the frame image taken for the pass that reads and writes it
 *    in place, because D3D11 has no input attachment: the one copy a frame
 *    the Vulkan path does not make. */
unsigned d3d11_depth_bounds_dropped(void);
unsigned d3d11_gpu_shadows_dropped(void);
unsigned d3d11_inplace_copies(void);

#ifdef __cplusplus
}
#endif

#endif
