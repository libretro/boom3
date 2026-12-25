/*
 * native_dispatch: which native renderer the vkb_ functions reach, on a
 * build that has more than one.  See native_dispatch.c.
 */
#ifndef NATIVE_DISPATCH_H
#define NATIVE_DISPATCH_H

#ifdef __cplusplus
extern "C" {
#endif

enum native_dispatch_backend
{
   NATIVE_DISPATCH_VULKAN = 0,
   NATIVE_DISPATCH_D3D11,
   NATIVE_DISPATCH_D3D12,
   NATIVE_DISPATCH_DEKO3D,
   NATIVE_DISPATCH_D3D9,
   NATIVE_DISPATCH_METAL
};

/* Chooses the backend, before the context is asked for.  0 when this build
 * does not have it, in which case nothing changes. */
int native_dispatch_select(enum native_dispatch_backend backend);

#ifdef __cplusplus
}
#endif

#endif
