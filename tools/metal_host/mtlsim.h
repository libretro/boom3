/* mtlsim.h: a stand-in for Metal and the Objective-C runtime, for
 * metal_host.
 *
 * There is no Mac here.  mtlsim.c takes the messages neo/renderer/metal
 * sends, holds them to what Metal asks of its caller - who owns an object
 * and for how long, what a pass, a pipeline state and a draw have to agree
 * on, what has to be bound and how much of it a function reads, what a
 * copy may span, that nothing is drawn into and sampled at once - and
 * draws what comes of them in software, by running the shaders:
 * air_native.py turns the AIR in neo/renderer/metal/air, the very bytes
 * the core hands to newLibraryWithData:, into this machine's code.
 * Whether Apple's Metal takes that AIR only shows on a Mac
 * (.github/workflows/macos.yml).
 *
 * Command buffers run in the order they were committed, as late as the
 * host says: what one reads is read when it runs.  x86-64 only.
 *
 * It grew out of libretro-prboom's stand-in of the same name, and has what
 * this renderer uses beyond that one: stencil, culling, the scissor, depth
 * bias, every blend factor, mip chains and cubes with the level of detail
 * worked out from a fragment's neighbours, block compressed textures (BC1
 * to BC3), a depth a fragment function writes, and passes that say for
 * each of colour, depth and stencil what is loaded and what is kept.
 */
#ifndef MTLSIM_H
#define MTLSIM_H

#include <stddef.h>
#include <objc/runtime.h>

id MTLCreateSystemDefaultDevice(void);

/* a rule was broken: said once, counted, and the run fails */
void mtlsim_error(const char *fmt, ...);
extern unsigned mtlsim_errors;
extern unsigned mtlsim_pipelines_elsewhere;   /* made by another thread than the first */
extern unsigned mtlsim_triangles, mtlsim_draws, mtlsim_passes, mtlsim_loads;
/* the GPU gets to all but the newest `lag` command buffers */
void mtlsim_advance(id queue, unsigned lag);
/* objects made and not yet let go of, by anyone */
unsigned mtlsim_alive(void);
/* a texture's first level as bytes of red, green, blue and alpha, rows
 * from the top; 0 when it is none that can be shown */
int mtlsim_texture_rgba8(id texture, unsigned char *out, unsigned width, unsigned height);
void mtlsim_texture_size(id texture, unsigned *width, unsigned *height, unsigned *format);

/* --- what air_native.py makes of the shaders (air_native.c) ------------ */
enum
{
   MTLSIM_VERTEX_INPUT = 1,  /* index: its location */
   MTLSIM_VARYING,           /* name, comps */
   MTLSIM_POSITION,
   MTLSIM_VERTEX_ID,
   MTLSIM_BUFFER,            /* index, size: what the function reads of it */
   MTLSIM_TEXTURE,           /* index; comps 3 for a cube */
   MTLSIM_SAMPLER,           /* index */
   MTLSIM_TARGET,            /* index */
   MTLSIM_DEPTH              /* a fragment function's own depth */
};

typedef struct mtlsim_arg
{
   int kind, index, comps;
   unsigned size;
   const char *name;
} mtlsim_arg_t;

typedef struct mtlsim_function
{
   const char *name;
   int fragment;
   /* the library it is in, as the core carries it */
   unsigned lib_size, lib_hash;
   /* values 16 bytes apart, the resources' pointers, the results 16
    * bytes apart */
   void (*run)(const float *in, void *const *res, float *out);
   const mtlsim_arg_t *args, *outs;
   unsigned num_args, num_outs;
} mtlsim_function_t;

extern const mtlsim_function_t mtlsim_functions[];
extern const unsigned mtlsim_num_functions;

/* called by the shaders: level says whether lod is a level asked for, or
 * a bias on the one the fragment's neighbours give */
void mtlsim_sample(const void *texture, const void *sampler, float u, float v,
      int level, float lod, float *out);
void mtlsim_sample_cube(const void *texture, const void *sampler, float x, float y, float z,
      int level, float lod, float *out);
void mtlsim_read(const void *texture, int x, int y, int level, float *out);
void mtlsim_discard(void);

#endif
