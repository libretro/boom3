/*
 * native_dispatch: one engine side, several native renderers.
 *
 * The engine side (draw_vulkan.cpp, and the display transform in
 * libretro.cpp) describes a frame through the vkb_ functions of
 * vk/vk_backend.h, and there is nothing Vulkan in that description: images,
 * buffers, a program and the state bits of a draw.  On a build that has
 * a renderer speaking it besides Vulkan - Windows, where Vulkan and the
 * Direct3D ones are all compiled in and the core option picks one at
 * load, the Switch, where deko3d is the only one, or a Mac, an iPhone or
 * an Apple TV, where it is Metal - this file owns the
 * vkb_ names and forwards each to the backend that is up.  The Vulkan
 * backend's own definitions are renamed out of the way by the preprocessor
 * (vk/vk_impl_names.h), so neither the engine side nor a backend has a
 * line that differs between the two kinds of build.
 *
 * On a build whose only native renderer is Vulkan this file is not compiled
 * at all and the engine side calls the backend directly: Vulkan's are the
 * only definitions that carry the vkb_ names themselves.
 *
 * The cost here is one load of a pointer that never changes after the
 * renderer is chosen, on a call that already crossed a translation unit:
 * once per draw, not per state change, because a draw's whole description
 * is one struct.
 *
 * Both lists below are expanded from native_abi.inc, which
 * tools/native_abi/gen.py makes from vk_backend.h and CI checks against
 * it, so a function added to the ABI cannot be forgotten here.
 *
 * C89, and MSVC builds it.
 */
#include <stddef.h>

#include "vk/vk_backend.h"
#include "native_dispatch.h"

/* --- the table: one pointer per function of the ABI --------------------- */

struct native_backend
{
#define NATIVE_FN(ret, name, params, args)  ret (*name) params;
#define NATIVE_VOID(name, params, args)     void (*name) params;
#include "native_abi.inc"
#undef NATIVE_FN
#undef NATIVE_VOID
};

/* --- the Vulkan backend ------------------------------------------------- */

#ifdef HAVE_VULKAN_RENDERER
#define NATIVE_FN(ret, name, params, args)  ret vk_impl_##name params;
#define NATIVE_VOID(name, params, args)     void vk_impl_##name params;
#include "native_abi.inc"
#undef NATIVE_FN
#undef NATIVE_VOID

static const struct native_backend native_vulkan =
{
#define NATIVE_FN(ret, name, params, args)  vk_impl_##name,
#define NATIVE_VOID(name, params, args)     vk_impl_##name,
#include "native_abi.inc"
#undef NATIVE_FN
#undef NATIVE_VOID
};
#endif

/* --- the Direct3D 11 backend -------------------------------------------- */

#ifdef HAVE_D3D11_RENDERER
/* d3d11_backend.h declares these with the same list, so the table below is
 * checked against the definitions by the compiler */
#include "d3d11/d3d11_backend.h"

static const struct native_backend native_d3d11 =
{
#define NATIVE_FN(ret, name, params, args)  d3d11_##name,
#define NATIVE_VOID(name, params, args)     d3d11_##name,
#include "native_abi.inc"
#undef NATIVE_FN
#undef NATIVE_VOID
};
#endif

/* --- the Direct3D 12 backend -------------------------------------------- */

#ifdef HAVE_D3D12_RENDERER
#include "d3d12/d3d12_backend.h"

static const struct native_backend native_d3d12 =
{
#define NATIVE_FN(ret, name, params, args)  d3d12_##name,
#define NATIVE_VOID(name, params, args)     d3d12_##name,
#include "native_abi.inc"
#undef NATIVE_FN
#undef NATIVE_VOID
};
#endif

/* --- the Direct3D 9 backend --------------------------------------------- */

#ifdef HAVE_D3D9_RENDERER
#include "d3d9/d3d9_backend.h"

static const struct native_backend native_d3d9 =
{
#define NATIVE_FN(ret, name, params, args)  d3d9_##name,
#define NATIVE_VOID(name, params, args)     d3d9_##name,
#include "native_abi.inc"
#undef NATIVE_FN
#undef NATIVE_VOID
};
#endif

/* --- the deko3d backend ------------------------------------------------- */

#ifdef HAVE_DEKO3D_RENDERER
#include "deko3d/deko3d_backend.h"

static const struct native_backend native_deko3d =
{
#define NATIVE_FN(ret, name, params, args)  deko3d_##name,
#define NATIVE_VOID(name, params, args)     deko3d_##name,
#include "native_abi.inc"
#undef NATIVE_FN
#undef NATIVE_VOID
};
#endif

/* --- the Metal backend -------------------------------------------------- */

#ifdef HAVE_METAL_RENDERER
#include "metal/metal_backend.h"

static const struct native_backend native_metal =
{
#define NATIVE_FN(ret, name, params, args)  metal_##name,
#define NATIVE_VOID(name, params, args)     metal_##name,
#include "native_abi.inc"
#undef NATIVE_FN
#undef NATIVE_VOID
};
#endif

/* The backend that is up.  Chosen once, before the context is asked for,
 * and not changed while a context lives.  It starts on Vulkan because the
 * Vulkan negotiation interface is asked for before any context exists. */
#if defined(HAVE_VULKAN_RENDERER)
static const struct native_backend *native_up = &native_vulkan;
#elif defined(HAVE_D3D11_RENDERER)
static const struct native_backend *native_up = &native_d3d11;
#elif defined(HAVE_D3D12_RENDERER)
static const struct native_backend *native_up = &native_d3d12;
#elif defined(HAVE_DEKO3D_RENDERER)
static const struct native_backend *native_up = &native_deko3d;
#elif defined(HAVE_D3D9_RENDERER)
static const struct native_backend *native_up = &native_d3d9;
#elif defined(HAVE_METAL_RENDERER)
static const struct native_backend *native_up = &native_metal;
#else
static const struct native_backend *native_up = NULL;
#endif

int native_dispatch_select(enum native_dispatch_backend backend)
{
   switch (backend)
   {
#ifdef HAVE_VULKAN_RENDERER
      case NATIVE_DISPATCH_VULKAN:
         native_up = &native_vulkan;
         return 1;
#endif
#ifdef HAVE_D3D11_RENDERER
      case NATIVE_DISPATCH_D3D11:
         native_up = &native_d3d11;
         return 1;
#endif
#ifdef HAVE_D3D12_RENDERER
      case NATIVE_DISPATCH_D3D12:
         native_up = &native_d3d12;
         return 1;
#endif
#ifdef HAVE_DEKO3D_RENDERER
      case NATIVE_DISPATCH_DEKO3D:
         native_up = &native_deko3d;
         return 1;
#endif
#ifdef HAVE_D3D9_RENDERER
      case NATIVE_DISPATCH_D3D9:
         native_up = &native_d3d9;
         return 1;
#endif
#ifdef HAVE_METAL_RENDERER
      case NATIVE_DISPATCH_METAL:
         native_up = &native_metal;
         return 1;
#endif
      default:
         break;
   }
   return 0;
}

/* --- the vkb_ names, forwarded ------------------------------------------ */

#define NATIVE_FN(ret, name, params, args)  ret vkb_##name params { return native_up->name args; }
#define NATIVE_VOID(name, params, args)     void vkb_##name params { native_up->name args; }
#include "native_abi.inc"
#undef NATIVE_FN
#undef NATIVE_VOID
