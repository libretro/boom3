/*
 * d3d9_backend: the Direct3D 9 renderer's device side, in C.
 *
 * It answers the description of a frame every native renderer answers -
 * the functions, structs and enumerations of vk/vk_backend.h, which has
 * nothing Vulkan in it beyond its name - and owns everything Direct3D 9:
 * the device the frontend already holds, textures and their uploads, the
 * buffers the vertex cache streams through, the render states and shader
 * bytecode, and the frame's handover to the frontend through the libretro
 * Direct3D 9 interface.
 *
 * There is no second copy of the description here.  The prototypes below
 * are expanded from native_abi.inc, the list tools/native_abi/gen.py makes
 * from vk_backend.h, with the types that header declares; so this backend
 * cannot take a different struct, a different enumerator or a different
 * argument list from the one the engine side fills, and the dispatcher's
 * table holds it without a cast.
 *
 * The shader bytecode is shader model 3, built ahead of the build by
 * tools/d3d_shaders/compile.sh from the same GLSL the Vulkan renderer
 * draws with, so nothing here compiles a shader.
 *
 * Threads: every call is made from the thread that owns the frame.
 *
 * C89, and MSVC builds it.
 */
#ifndef D3D9_BACKEND_H
#define D3D9_BACKEND_H

#include <stddef.h>

#include "../vk/vk_backend.h"

#ifdef __cplusplus
extern "C" {
#endif

struct retro_hw_render_interface_d3d9;

/* --- the shared description, as this backend's functions ---------------- */

#define NATIVE_FN(ret, name, params, args)  ret d3d9_##name params;
#define NATIVE_VOID(name, params, args)     void d3d9_##name params;
#include "../native_abi.inc"
#undef NATIVE_FN
#undef NATIVE_VOID

/* Four of those exist for the Vulkan backend alone and answer nothing here:
 * d3d9_negotiation is NULL (Direct3D is handed a device and negotiates
 * nothing), d3d9_init refuses (it takes the Vulkan interface; this
 * backend comes up through d3d9_start), and d3d9_owner_violations and
 * d3d9_upload_spills are 0 (they count the Vulkan backend's two-sided
 * render thread). */

/* --- what is this backend's own ----------------------------------------- */

/* Up with the frontend's interface (context_reset), down with
 * d3d9_shutdown before the device goes (context_destroy: a Direct3D 9
 * device that is reset loses everything made in its default pool, which is
 * everything here).  Fails, leaving nothing behind, on a device without
 * shader model 3 or the formats the renderer draws into, and where the
 * build carries no bytecode. */
int d3d9_start(const struct retro_hw_render_interface_d3d9 *iface,
      unsigned width, unsigned height);

/* Reported at unload, and meant to read 0 where the engine side asked
 * first (d3d9_shadows_available, d3d9_depth_read_ready):
 *
 *  - a draw that asked for the depth bounds test, which Direct3D 9 does
 *    not have, and was drawn without it: no pixel changes, the early-out
 *    is lost;
 *  - a draw that asked for a shadow volume built on the GPU, which this
 *    backend does not build, and was made from the indexes it had;
 *  - a copy of the frame image taken for the pass that reads and writes it
 *    in place, because Direct3D 9 has no input attachment;
 *  - a copy of the scene's depth, which Direct3D 9 cannot make. */
unsigned d3d9_depth_bounds_dropped(void);
unsigned d3d9_gpu_shadows_dropped(void);
unsigned d3d9_inplace_copies(void);
unsigned d3d9_depth_copies_dropped(void);

#ifdef __cplusplus
}
#endif

#endif
