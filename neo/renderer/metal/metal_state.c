/*
 * metal_state: the functions, the pipeline states and the depth and
 * stencil states a draw binds.
 *
 * AGENTS.md's rule holds here as on the Vulkan backend: nothing compiles
 * on the draw path.  A Metal pipeline state is where the AIR becomes the
 * GPU's own code, so it is the thing that must not be made at a draw.  The
 * functions are made from the AIR when the backend comes up; a pipeline
 * state and a depth and stencil state are made when the engine warms a
 * draw (metal_warm: at init for the passes whose state is fixed, as a
 * material is parsed for its stages, at an option change), from the key
 * the draw itself will derive, by the same code.  A key that was not
 * warmed is still served - the draw renders - and counted.
 *
 * What a Metal pipeline state holds is less than a Vulkan pipeline: the
 * two functions, the vertex layout, the blend, the write mask and the
 * formats of what is drawn into.  Cull mode, fill mode, depth bias and the
 * stencil reference are the encoder's and cost nothing to change; the
 * depth test and the stencil ops are a state object of their own.  So
 * there are fewer of them than Vulkan has pipelines for the same game.
 *
 * Two threads come here - the engine warms on the thread that runs the
 * core while the render thread draws - so the tables are filled without a
 * lock: a slot is claimed with an atomic and read once it says it is
 * whole.  A level load has the work pool's threads make the pipeline
 * states (metal_warm_ahead), which Metal's device lets any thread do: a
 * slot has its key first, and its state from whoever takes it up.
 *
 * C89.
 */
#ifdef HAVE_METAL_RENDERER

#include <string.h>

#include "framework/workpool.h"
#include "renderer/vk/vk_thread.h"
#include "metal_internal.h"
#include "air/air_index.h"

/* dispatch_data_create, of libdispatch.  Its header has this only where
 * the compiler has blocks, and with types of its own, and others of the
 * system's may include it: here it has another name.  Without a
 * destructor the data is copied. */
#define MTL_STATE_STR2(s) #s
#define MTL_STATE_STR(s)  MTL_STATE_STR2(s)
extern id mtl_state_data_create(const void *buffer, size_t size, void *queue,
      void *destructor)
      __asm__(MTL_STATE_STR(__USER_LABEL_PREFIX__) "dispatch_data_create");

/* the engine's state bits (tr_local.h), mirrored as vk_pipeline.c mirrors
 * them: the C backends cannot include the engine's C++ headers */
#define GLS_SRCBLEND_BITS      0x0000000f
#define GLS_DSTBLEND_BITS      0x000000f0
#define GLS_DEPTHMASK          0x00000100
#define GLS_REDMASK            0x00000200
#define GLS_GREENMASK          0x00000400
#define GLS_BLUEMASK           0x00000800
#define GLS_ALPHAMASK          0x00001000
#define GLS_POLYMODE_LINE      0x00002000
#define GLS_DEPTHFUNC_ALWAYS   0x00010000
#define GLS_DEPTHFUNC_EQUAL    0x00020000

/* the drawn clear: a program of the backend's own, after the engine's */
#define MTL_PROGRAM_CLEAR  VKB_PROGRAM_COUNT
#define MTL_PROGRAMS       (VKB_PROGRAM_COUNT + 1)
/* its stencil: the reference written whatever the tests say */
#define MTL_STENCIL_CLEAR  VKB_STENCIL_COUNT

#define MTL_LAYOUT_NONE    2       /* a fullscreen program: no vertexes */

#define MTL_PIPELINE_SLOTS 2048    /* a power of two */
#define MTL_PIPELINE_MOST  1024    /* as many as the Vulkan backend holds */
#define MTL_DEPTH_SLOTS    256
#define MTL_DEPTH_MOST     128

#define MTL_SLOT_CLAIMED   1
#define MTL_SLOT_WHOLE     2

/* a pipeline state behind its key */
#define MTL_MADE_WAITING   0       /* nobody is at it */
#define MTL_MADE_TAKEN     1       /* somebody is */
#define MTL_MADE_READY     2       /* there, or NULL where Metal refused it */

typedef struct mtl_pipeline_key
{
   unsigned char program;
   unsigned char layout;
   unsigned char blend;         /* the engine's two nibbles */
   unsigned char mask;          /* Metal's write mask */
   unsigned char transmit;
   unsigned char format;        /* enum vkb_format: the colour image's */
   unsigned char depth;         /* the pass has a depth and stencil image */
   unsigned char pad;
} mtl_pipeline_key_t;

typedef struct mtl_pipeline
{
   workjob_t          job;      /* first: the pool hands this back */
   mtl_pipeline_key_t key;
   id                 state;
   id                 drawn;    /* the drawing thread's, made while another was at it */
   retro_atomic_int_t slot;
   retro_atomic_int_t made;
} mtl_pipeline_t;

typedef struct mtl_depth_key
{
   unsigned char func;          /* Metal's compare function */
   unsigned char write;
   unsigned char stencil;       /* enum vkb_stencil, or MTL_STENCIL_CLEAR */
   unsigned char mirror;
   unsigned char mask;          /* what of the stencil is compared */
   unsigned char pad[3];
} mtl_depth_key_t;

typedef struct mtl_depth
{
   mtl_depth_key_t    key;
   id                 state;
   retro_atomic_int_t slot;
} mtl_depth_t;

/* what the open encoder has, so a draw sets only what differs */
typedef struct mtl_bound
{
   id            pipeline;
   id            depth;
   unsigned      stencilRef;
   float         bias[2];
   unsigned char cull;
   unsigned char line;
   unsigned char valid;
   /* the last keys looked up, and what they came to */
   mtl_pipeline_key_t pipelineKey;
   id                 pipelineState;
   mtl_depth_key_t    depthKey;
   id                 depthState;
} mtl_bound_t;

static id                 mtl_functions[MTL_PROGRAMS][2];
static id                 mtl_layouts[2];           /* idDrawVert, the shadow's vec4 */
static mtl_pipeline_t     mtl_pipelines[MTL_PIPELINE_SLOTS];
static mtl_depth_t        mtl_depths[MTL_DEPTH_SLOTS];
static retro_atomic_int_t mtl_pipeline_count;
static retro_atomic_int_t mtl_depth_count;
static retro_atomic_int_t mtl_pipeline_missed;
static mtl_bound_t        mtl_bound;
static int                mtl_warm_pool;  /* the main thread's: warming asks the work pool */

/*
================
mtl_function

A function, from the AIR as the core carries it.  The library is Metal's
view of those bytes and nothing is compiled from source: what Metal makes
of the AIR for the GPU, it makes with the pipeline state.
================
*/
static id mtl_function(const unsigned char *air, unsigned bytes, const char *name)
{
   id error = NULL, function = NULL;
   id data  = mtl_state_data_create(air, bytes, NULL, NULL);
   id lib   = MTL_CALL(id, (id, SEL, id, id *))(mtl.device,
         MTL_SEL("newLibraryWithData:error:"), data, &error);

   metal_release(&data);
   if (!lib)
   {
      metal_log_error(name, error);
      return NULL;
   }
   function = metal_send_id(lib, "newFunctionWithName:",
         MTL_CALL(id, (id, SEL, const char *))((id)objc_getClass("NSString"),
            MTL_SEL("stringWithUTF8String:"), name));
   metal_release(&lib);
   if (!function)
      metal_log("boom3: Metal: no function %s in its library\n", name);
   return function;
}

static int mtl_functions_make(void)
{
#if MTL_AIR_PRESENT
   unsigned p, q, s;

   for (p = 0; p < VKB_PROGRAM_COUNT; p++)
   {
      const mtl_program_source_t *src = &mtl_program_sources[p];

      for (s = 0; s < 2; s++)
      {
         const unsigned char *air = s ? src->fs : src->vs;

         /* several programs share a function: one object for each */
         for (q = 0; q < p && !mtl_functions[p][s]; q++)
         {
            if ((s ? mtl_program_sources[q].fs : mtl_program_sources[q].vs) == air)
               mtl_functions[p][s] = metal_retain(mtl_functions[q][s]);
         }
         if (!mtl_functions[p][s])
            mtl_functions[p][s] = mtl_function(air, s ? src->fsBytes : src->vsBytes,
                  s ? src->fsName : src->vsName);
         if (!mtl_functions[p][s])
            return 0;
      }
   }
   /* the drawn clear: the fullscreen triangle, and the colour alone */
   mtl_functions[MTL_PROGRAM_CLEAR][0] = metal_retain(mtl_functions[VKB_PROGRAM_BLIT][0]);
   mtl_functions[MTL_PROGRAM_CLEAR][1] = metal_retain(mtl_functions[VKB_PROGRAM_ZFILL_OPAQUE][1]);
   return 1;
#else
   /* tools/metal_shaders/compile.sh has not been run */
   return 0;
#endif
}

/*
================
mtl_layouts_make

What the vertex functions read: idDrawVert, or the shadow volume's vec4.
The attributes are the Vulkan locations.
================
*/
static void mtl_attribute(id desc, unsigned location, mtl_uint format, mtl_uint offset)
{
   id a = metal_send_uint(metal_send(desc, "attributes"), "objectAtIndexedSubscript:", location);

   metal_set_uint(a, "setFormat:", format);
   metal_set_uint(a, "setOffset:", offset);
   metal_set_uint(a, "setBufferIndex:", MTL_BUFFER_VERTEXES);
}

static int mtl_layouts_make(void)
{
   id l;

   /* idDrawVert: xyz 0, st 12, normal 20, tangents 32 and 44, color 56 */
   mtl_layouts[VKB_VERTEX_DRAWVERT] = metal_new("MTLVertexDescriptor");
   mtl_layouts[VKB_VERTEX_SHADOW]   = metal_new("MTLVertexDescriptor");
   if (!mtl_layouts[0] || !mtl_layouts[1])
      return 0;
   mtl_attribute(mtl_layouts[VKB_VERTEX_DRAWVERT], 0, MTL_VERTEX_FLOAT3, 0);
   mtl_attribute(mtl_layouts[VKB_VERTEX_DRAWVERT], 1, MTL_VERTEX_UCHAR4_NORM, 56);
   mtl_attribute(mtl_layouts[VKB_VERTEX_DRAWVERT], 2, MTL_VERTEX_FLOAT2, 12);
   mtl_attribute(mtl_layouts[VKB_VERTEX_DRAWVERT], 3, MTL_VERTEX_FLOAT3, 20);
   mtl_attribute(mtl_layouts[VKB_VERTEX_DRAWVERT], 4, MTL_VERTEX_FLOAT3, 32);
   mtl_attribute(mtl_layouts[VKB_VERTEX_DRAWVERT], 5, MTL_VERTEX_FLOAT3, 44);
   l = metal_send_uint(metal_send(mtl_layouts[VKB_VERTEX_DRAWVERT], "layouts"),
         "objectAtIndexedSubscript:", MTL_BUFFER_VERTEXES);
   metal_set_uint(l, "setStride:", 60);
   mtl_attribute(mtl_layouts[VKB_VERTEX_SHADOW], 0, MTL_VERTEX_FLOAT4, 0);
   l = metal_send_uint(metal_send(mtl_layouts[VKB_VERTEX_SHADOW], "layouts"),
         "objectAtIndexedSubscript:", MTL_BUFFER_VERTEXES);
   metal_set_uint(l, "setStride:", 16);
   return 1;
}

int metal_program_fullscreen(unsigned program)
{
#if MTL_AIR_PRESENT
   if (program == MTL_PROGRAM_CLEAR)
      return 1;
   return program < VKB_PROGRAM_COUNT && mtl_program_sources[program].fullscreen;
#else
   (void)program;
   return 0;
#endif
}

int metal_program_cube(unsigned program, unsigned unit)
{
   return unit == 0 && (program == VKB_PROGRAM_SKYBOX || program == VKB_PROGRAM_REFLECT
         || program == VKB_PROGRAM_DIFFUSE_CUBE || program == VKB_PROGRAM_BUMPY_ENVIRONMENT);
}

/* The fullscreen programs whose fragment function gives every pixel a
 * colour: drawn unblended over a whole target, what the target held is
 * of no use, and a tile GPU need not load it. */
int metal_program_covers(unsigned program)
{
   switch (program)
   {
      case VKB_PROGRAM_BLIT:
      case VKB_PROGRAM_HDR_BRIGHT:
      case VKB_PROGRAM_HDR_DOWN:
      case VKB_PROGRAM_HDR_DOWN_KARIS:
      case VKB_PROGRAM_HDR_BLUR:
      case VKB_PROGRAM_HDR_COMPOSITE:
      case VKB_PROGRAM_HDR_COMPOSITE_INPLACE:
         return 1;
      default:
         break;
   }
   return 0;
}

/*
================
The engine's blend nibbles as Metal's factors.  A colour factor on the
alpha channel is that colour's alpha, as under GL and Vulkan, so the alpha
channel takes the same factors.
================
*/
static mtl_uint mtl_blend_src(unsigned bits)
{
   switch (bits & GLS_SRCBLEND_BITS)
   {
      case 0x1: return MTL_BLEND_ZERO;
      case 0x3: return MTL_BLEND_DST_COLOR;
      case 0x4: return MTL_BLEND_INV_DST_COLOR;
      case 0x5: return MTL_BLEND_SRC_ALPHA;
      case 0x6: return MTL_BLEND_INV_SRC_ALPHA;
      case 0x7: return MTL_BLEND_DST_ALPHA;
      case 0x8: return MTL_BLEND_INV_DST_ALPHA;
      case 0x9: return MTL_BLEND_SRC_ALPHA_SAT;
      default:  return MTL_BLEND_ONE;
   }
}

static mtl_uint mtl_blend_dst(unsigned bits)
{
   switch (bits & GLS_DSTBLEND_BITS)
   {
      case 0x20: return MTL_BLEND_ONE;
      case 0x30: return MTL_BLEND_SRC_COLOR;
      case 0x40: return MTL_BLEND_INV_SRC_COLOR;
      case 0x50: return MTL_BLEND_SRC_ALPHA;
      case 0x60: return MTL_BLEND_INV_SRC_ALPHA;
      case 0x70: return MTL_BLEND_DST_ALPHA;
      case 0x80: return MTL_BLEND_INV_DST_ALPHA;
      default:   return MTL_BLEND_ZERO;
   }
}

/*
================
mtl_pipeline_make
================
*/
static id mtl_pipeline_make(const mtl_pipeline_key_t *key)
{
   id error = NULL, state, color;
   id desc  = metal_new("MTLRenderPipelineDescriptor");
   const mtl_uint from = mtl_blend_src(key->blend);
   const mtl_uint to   = mtl_blend_dst(key->blend);

   if (!desc || key->program >= MTL_PROGRAMS || !mtl_functions[key->program][0])
   {
      metal_release(&desc);
      return NULL;
   }
   metal_set_id(desc, "setVertexFunction:", mtl_functions[key->program][0]);
   metal_set_id(desc, "setFragmentFunction:", mtl_functions[key->program][1]);
   if (key->layout < MTL_LAYOUT_NONE)
      metal_set_id(desc, "setVertexDescriptor:", mtl_layouts[key->layout]);
   color = metal_send_uint(metal_send(desc, "colorAttachments"), "objectAtIndexedSubscript:", 0);
   metal_set_uint(color, "setPixelFormat:", metal_format((enum vkb_format)key->format)->format);
   metal_set_uint(color, "setWriteMask:", key->mask);
   if (from != MTL_BLEND_ONE || to != MTL_BLEND_ZERO || key->transmit)
   {
      metal_set_bool(color, "setBlendingEnabled:", 1);
      metal_set_uint(color, "setSourceRGBBlendFactor:", from);
      metal_set_uint(color, "setDestinationRGBBlendFactor:", to);
      /* a transmit draw's alpha keeps what is left of the destination */
      metal_set_uint(color, "setSourceAlphaBlendFactor:", key->transmit ? MTL_BLEND_ZERO : from);
      metal_set_uint(color, "setDestinationAlphaBlendFactor:", to);
   }
   if (key->depth)
   {
      metal_set_uint(desc, "setDepthAttachmentPixelFormat:", MTL_FORMAT_DEPTH_STENCIL);
      metal_set_uint(desc, "setStencilAttachmentPixelFormat:", MTL_FORMAT_DEPTH_STENCIL);
   }
   state = MTL_CALL(id, (id, SEL, id, id *))(mtl.device,
         MTL_SEL("newRenderPipelineStateWithDescriptor:error:"), desc, &error);
   metal_release(&desc);
   if (!state)
   {
      metal_log_error("a pipeline state", error);
      metal_log("boom3: Metal: no pipeline state for program %u, blend 0x%02x, format %u\n",
            (unsigned)key->program, (unsigned)key->blend, (unsigned)key->format);
   }
   return state;
}

/*
================
mtl_stencil_face

The engine's faces against Metal's.  Metal decides a triangle's winding in
the image's own coordinates, Y down, under a clip space with Y up - the
Direct3D arrangement - so with counter-clockwise as the front, what the
Vulkan pipeline calls front facing is the back face here: what
vk_pipeline.c puts on its front goes on the back, and the cull mode is the
other one.  The three move together.
================
*/
static id mtl_stencil_face(const mtl_depth_key_t *key, int back)
{
   id face = metal_new("MTLStencilDescriptor");
   mtl_uint pass = MTL_STENCIL_KEEP, depthFail = MTL_STENCIL_KEEP, fail = MTL_STENCIL_KEEP;
   mtl_uint compare = MTL_COMPARE_ALWAYS;

   switch (key->stencil)
   {
      case VKB_STENCIL_TEST:
         /* passes where the stencil is at most the reference */
         compare = MTL_COMPARE_GREATER_EQUAL;
         break;
      case VKB_STENCIL_SHADOW_PASS:
         pass = back ? MTL_STENCIL_INCR_CLAMP : MTL_STENCIL_DECR_CLAMP;
         break;
      case VKB_STENCIL_SHADOW_FAIL:
         depthFail = back ? MTL_STENCIL_DECR_CLAMP : MTL_STENCIL_INCR_CLAMP;
         break;
      case VKB_STENCIL_MARK:
         pass = MTL_STENCIL_REPLACE;
         break;
      case VKB_STENCIL_MARKED:
         compare = MTL_COMPARE_EQUAL;
         break;
      case VKB_STENCIL_UNMARKED:
         compare = MTL_COMPARE_NOT_EQUAL;
         break;
      case MTL_STENCIL_CLEAR:
         pass = depthFail = fail = MTL_STENCIL_REPLACE;
         break;
      default:
         break;
   }
   if (!face)
      return NULL;
   metal_set_uint(face, "setStencilCompareFunction:", compare);
   metal_set_uint(face, "setStencilFailureOperation:", fail);
   metal_set_uint(face, "setDepthFailureOperation:", depthFail);
   metal_set_uint(face, "setDepthStencilPassOperation:", pass);
   /* every bit is written; the mask is the comparison's */
   MTL_CALL(void, (id, SEL, unsigned))(face, MTL_SEL("setReadMask:"), (unsigned)key->mask);
   MTL_CALL(void, (id, SEL, unsigned))(face, MTL_SEL("setWriteMask:"), 0xffu);
   return face;
}

static id mtl_depth_make(const mtl_depth_key_t *key)
{
   id state;
   id desc = metal_new("MTLDepthStencilDescriptor");

   if (!desc)
      return NULL;
   metal_set_uint(desc, "setDepthCompareFunction:", key->func);
   metal_set_bool(desc, "setDepthWriteEnabled:", key->write);
   if (key->stencil != VKB_STENCIL_OFF)
   {
      /* a mirror view swaps the faces */
      id front = mtl_stencil_face(key, key->mirror ? 1 : 0);
      id back  = mtl_stencil_face(key, key->mirror ? 0 : 1);

      metal_set_id(desc, "setFrontFaceStencil:", front);
      metal_set_id(desc, "setBackFaceStencil:", back);
      metal_release(&front);
      metal_release(&back);
   }
   state = metal_send_id(mtl.device, "newDepthStencilStateWithDescriptor:", desc);
   metal_release(&desc);
   return state;
}

/*
================
The two tables

Open addressing from the key's hash.  A slot is claimed with a fetch-or,
filled, and then marked whole; a reader passes over one that is not whole
yet.  Should both threads make the same key at one time there are two of
it, the first of which every later look finds.
================
*/
static unsigned mtl_hash(const void *key, unsigned bytes)
{
   const unsigned char *p = (const unsigned char *)key;
   unsigned h = 2166136261u, i;

   for (i = 0; i < bytes; i++)
      h = (h ^ p[i]) * 16777619u;
   return h ^ (h >> 15);
}

static mtl_pipeline_t *mtl_pipeline_find(const mtl_pipeline_key_t *key)
{
   unsigned at = mtl_hash(key, sizeof(*key)), n;

   for (n = 0; n < MTL_PIPELINE_SLOTS; n++, at++)
   {
      mtl_pipeline_t *p = &mtl_pipelines[at & (MTL_PIPELINE_SLOTS - 1)];
      const int slot = retro_atomic_load_acquire_int(&p->slot);

      if (!slot)
         return NULL;
      if ((slot & MTL_SLOT_WHOLE) && !memcmp(&p->key, key, sizeof(*key)))
         return p;
   }
   return NULL;
}

/* a slot for a key, its state still to be made */
static mtl_pipeline_t *mtl_pipeline_add(const mtl_pipeline_key_t *key)
{
   unsigned at = mtl_hash(key, sizeof(*key)), n;

   if (retro_atomic_load_acquire_int(&mtl_pipeline_count) >= MTL_PIPELINE_MOST)
      return NULL;
   for (n = 0; n < MTL_PIPELINE_SLOTS; n++, at++)
   {
      mtl_pipeline_t *p = &mtl_pipelines[at & (MTL_PIPELINE_SLOTS - 1)];

      if (     retro_atomic_load_relaxed_int(&p->slot)
            || (retro_atomic_fetch_or_int(&p->slot, MTL_SLOT_CLAIMED) & MTL_SLOT_CLAIMED))
         continue;
      p->key = *key;
      retro_atomic_fetch_or_int(&p->slot, MTL_SLOT_WHOLE);
      retro_atomic_fetch_add_int(&mtl_pipeline_count, 1);
      return p;
   }
   return NULL;
}

/* makes a slot's state, unless somebody else is or has */
static void mtl_pipeline_fill(mtl_pipeline_t *p)
{
   id pool;

   if (!retro_atomic_cas_int(&p->made, MTL_MADE_WAITING, MTL_MADE_TAKEN))
      return;
   pool     = metal_pool_new();
   p->state = mtl_pipeline_make(&p->key);
   metal_pool_drain(pool);
   retro_atomic_store_release_int(&p->made, MTL_MADE_READY);
}

static void mtl_pipeline_job(workjob_t *job, int worker)
{
   (void)worker;
   if (!retro_atomic_load_acquire_int(&job->cancel))
      mtl_pipeline_fill((mtl_pipeline_t *)job);
}

/* the state of a slot, for a draw */
static id mtl_pipeline_state(mtl_pipeline_t *p)
{
   id pool;

   mtl_pipeline_fill(p);
   if (retro_atomic_load_acquire_int(&p->made) == MTL_MADE_READY)
      return p->state;
   /* a thread is at it: not waited for */
   if (!p->drawn)
   {
      pool     = metal_pool_new();
      p->drawn = mtl_pipeline_make(&p->key);
      metal_pool_drain(pool);
   }
   return p->drawn;
}

static id mtl_depth_find(const mtl_depth_key_t *key)
{
   unsigned at = mtl_hash(key, sizeof(*key)), n;

   for (n = 0; n < MTL_DEPTH_SLOTS; n++, at++)
   {
      mtl_depth_t *d = &mtl_depths[at & (MTL_DEPTH_SLOTS - 1)];
      const int slot = retro_atomic_load_acquire_int(&d->slot);

      if (!slot)
         return NULL;
      if ((slot & MTL_SLOT_WHOLE) && !memcmp(&d->key, key, sizeof(*key)))
         return d->state;
   }
   return NULL;
}

static id mtl_depth_add(const mtl_depth_key_t *key)
{
   unsigned at = mtl_hash(key, sizeof(*key)), n;
   id state;

   if (retro_atomic_load_acquire_int(&mtl_depth_count) >= MTL_DEPTH_MOST)
      return NULL;
   state = mtl_depth_make(key);
   if (!state)
      return NULL;
   for (n = 0; n < MTL_DEPTH_SLOTS; n++, at++)
   {
      mtl_depth_t *d = &mtl_depths[at & (MTL_DEPTH_SLOTS - 1)];

      if (     retro_atomic_load_relaxed_int(&d->slot)
            || (retro_atomic_fetch_or_int(&d->slot, MTL_SLOT_CLAIMED) & MTL_SLOT_CLAIMED))
         continue;
      d->key   = *key;
      d->state = state;
      retro_atomic_fetch_or_int(&d->slot, MTL_SLOT_WHOLE);
      retro_atomic_fetch_add_int(&mtl_depth_count, 1);
      return state;
   }
   metal_release(&state);
   return NULL;
}

/*
================
mtl_keys_from_draw

One place derives the keys, so a warm and the draw it was warmed for
cannot disagree: metal_warm and metal_state_apply both come through here.
Anything the state objects do not read is cleared, and anything a pass
without depth cannot use.
================
*/
static void mtl_keys_from_draw(mtl_pipeline_key_t *pk, mtl_depth_key_t *dk,
      const vkb_draw_t *draw, int haveDepth, enum vkb_format format)
{
   const unsigned bits = draw->stateBits;
   unsigned char stencil = haveDepth ? draw->stencil : (unsigned char)VKB_STENCIL_OFF;

   memset(pk, 0, sizeof(*pk));
   pk->program  = draw->program;
   pk->layout   = metal_program_fullscreen(draw->program)
      ? (unsigned char)MTL_LAYOUT_NONE
      : (unsigned char)(draw->layout == VKB_VERTEX_SHADOW ? VKB_VERTEX_SHADOW : VKB_VERTEX_DRAWVERT);
   pk->blend    = (unsigned char)(bits & (GLS_SRCBLEND_BITS | GLS_DSTBLEND_BITS));
   pk->transmit = (unsigned char)(draw->transmit != 0);
   pk->format   = (unsigned char)format;
   pk->depth    = (unsigned char)(haveDepth != 0);
   if (!(bits & GLS_REDMASK))
      pk->mask |= MTL_WRITE_RED;
   if (!(bits & GLS_GREENMASK))
      pk->mask |= MTL_WRITE_GREEN;
   if (!(bits & GLS_BLUEMASK))
      pk->mask |= MTL_WRITE_BLUE;
   if (!(bits & GLS_ALPHAMASK) || draw->transmit)
      pk->mask |= MTL_WRITE_ALPHA;

   memset(dk, 0, sizeof(*dk));
   dk->func    = (unsigned char)(!haveDepth ? MTL_COMPARE_ALWAYS
         : (bits & GLS_DEPTHFUNC_ALWAYS) ? MTL_COMPARE_ALWAYS
         : (bits & GLS_DEPTHFUNC_EQUAL)  ? MTL_COMPARE_EQUAL
         : MTL_COMPARE_LESS_EQUAL);
   dk->write   = (unsigned char)(haveDepth && !(bits & GLS_DEPTHMASK));
   dk->stencil = stencil;
   /* a mirror view swaps the stencil's faces; a face-symmetric test is
    * the same either way */
   dk->mirror  = (unsigned char)((stencil == VKB_STENCIL_SHADOW_PASS
         || stencil == VKB_STENCIL_SHADOW_FAIL) && draw->mirror);
   dk->mask    = (unsigned char)(stencil == VKB_STENCIL_OFF ? 0
         : draw->stencilMask ? draw->stencilMask : 0xffu);
}

static void mtl_keys_for_clear(mtl_pipeline_key_t *pk, mtl_depth_key_t *dk,
      int color, int depth, int stencil, int haveDepth, enum vkb_format format)
{
   memset(pk, 0, sizeof(*pk));
   pk->program = MTL_PROGRAM_CLEAR;
   pk->layout  = MTL_LAYOUT_NONE;
   pk->mask    = (unsigned char)(color ? MTL_WRITE_RED | MTL_WRITE_GREEN | MTL_WRITE_BLUE
         | MTL_WRITE_ALPHA : 0);
   pk->format  = (unsigned char)format;
   pk->depth   = (unsigned char)(haveDepth != 0);

   memset(dk, 0, sizeof(*dk));
   dk->func    = MTL_COMPARE_ALWAYS;
   dk->write   = (unsigned char)(haveDepth && depth);
   dk->stencil = (unsigned char)(haveDepth && stencil ? MTL_STENCIL_CLEAR : VKB_STENCIL_OFF);
   dk->mask    = (unsigned char)(dk->stencil ? 0xff : 0);
}

/*
================
metal_warm

Built ahead of any draw.  Idempotent.  With a draw's own states go those of
a clear drawn into the same kind of pass, which have no material to be
warmed with.
================
*/
static void mtl_warm_keys(const mtl_pipeline_key_t *pk, const mtl_depth_key_t *dk)
{
   if (!mtl_pipeline_find(pk))
   {
      mtl_pipeline_t *p = mtl_pipeline_add(pk);
      int asked = 0;

      /* the work pool is the main thread's to give work to */
      if (p && mtl_warm_pool && !vkt_on_render_thread())
      {
         p->job.run = mtl_pipeline_job;
         asked      = workpool_submit(&p->job);
      }
      if (p && !asked)
         mtl_pipeline_fill(p);
   }
   if (!mtl_depth_find(dk))
      mtl_depth_add(dk);
}

void metal_warm(const vkb_draw_t *draw, enum vkb_format format, enum vkb_pass pass)
{
   const int haveDepth = pass == VKB_PASS_SCENE;
   mtl_pipeline_key_t pk;
   mtl_depth_key_t dk;
   id pool;
   int what;

   if (!draw || !mtl.device || draw->program >= VKB_PROGRAM_COUNT
         || (unsigned)format >= VKB_FORMAT_COUNT)
      return;
   pool = metal_pool_new();
   mtl_keys_from_draw(&pk, &dk, draw, haveDepth, format);
   mtl_warm_keys(&pk, &dk);
   /* colour, depth, stencil: every clear the engine makes of them */
   for (what = 1; what < 8; what++)
   {
      if (!haveDepth && (what & 6))
         continue;
      mtl_keys_for_clear(&pk, &dk, what & 1, what & 2, what & 4, haveDepth, format);
      mtl_warm_keys(&pk, &dk);
   }
   metal_pool_drain(pool);
}

/*
================
metal_state_reset
================
*/
void metal_state_reset(void)
{
   mtl_bound.pipeline   = NULL;
   mtl_bound.depth      = NULL;
   mtl_bound.stencilRef = 0xffffffffu;
   mtl_bound.valid      = 0;
}

/*
================
mtl_states_bind

The two state objects of a pair of keys on the open encoder, made here and
counted when nothing warmed them: the draw still renders.
================
*/
static int mtl_states_bind(const mtl_pipeline_key_t *pk, const mtl_depth_key_t *dk)
{
   id pipeline, depth;

   if (mtl_bound.pipelineState && !memcmp(pk, &mtl_bound.pipelineKey, sizeof(*pk)))
      pipeline = mtl_bound.pipelineState;
   else
   {
      mtl_pipeline_t *p = mtl_pipeline_find(pk);

      if (!p)
      {
         retro_atomic_fetch_add_int(&mtl_pipeline_missed, 1);
         p = mtl_pipeline_add(pk);
      }
      pipeline = p ? mtl_pipeline_state(p) : NULL;
      if (!pipeline)
         return 0;
      mtl_bound.pipelineKey   = *pk;
      mtl_bound.pipelineState = pipeline;
   }
   if (mtl_bound.depthState && !memcmp(dk, &mtl_bound.depthKey, sizeof(*dk)))
      depth = mtl_bound.depthState;
   else
   {
      depth = mtl_depth_find(dk);
      if (!depth)
      {
         id pool = metal_pool_new();

         retro_atomic_fetch_add_int(&mtl_pipeline_missed, 1);
         depth = mtl_depth_add(dk);
         metal_pool_drain(pool);
         if (!depth)
            return 0;
      }
      mtl_bound.depthKey   = *dk;
      mtl_bound.depthState = depth;
   }
   if (pipeline != mtl_bound.pipeline)
   {
      MTL_CALL(void, (id, SEL, id))(mtl.enc, mtl.sel.setPipeline, pipeline);
      mtl_bound.pipeline = pipeline;
   }
   if (depth != mtl_bound.depth)
   {
      MTL_CALL(void, (id, SEL, id))(mtl.enc, mtl.sel.setDepthStencil, depth);
      mtl_bound.depth = depth;
   }
   return 1;
}

/* what is the encoder's own, and costs nothing to change */
static void mtl_raster_bind(unsigned char cull, unsigned char line, float units, float slope)
{
   if (!mtl_bound.valid)
   {
      metal_set_uint(mtl.enc, "setFrontFacingWinding:", MTL_WINDING_CCW);
      mtl_bound.cull    = 0xff;
      mtl_bound.line    = 0xff;
      /* a new encoder has no bias */
      mtl_bound.bias[0] = 0.0f;
      mtl_bound.bias[1] = 0.0f;
      mtl_bound.valid   = 1;
   }
   if (cull != mtl_bound.cull)
   {
      /* the engine's back face is Metal's front: see mtl_stencil_face */
      MTL_CALL(void, (id, SEL, mtl_uint))(mtl.enc, mtl.sel.setCull,
            cull == VKB_CULL_BACK ? MTL_CULL_FRONT
            : cull == VKB_CULL_FRONT ? MTL_CULL_BACK : MTL_CULL_NONE);
      mtl_bound.cull = cull;
   }
   if (line != mtl_bound.line)
   {
      MTL_CALL(void, (id, SEL, mtl_uint))(mtl.enc, mtl.sel.setFill,
            line ? MTL_FILL_LINES : MTL_FILL_FILL);
      mtl_bound.line = line;
   }
   if (units != mtl_bound.bias[0] || slope != mtl_bound.bias[1])
   {
      MTL_CALL(void, (id, SEL, float, float, float))(mtl.enc, mtl.sel.setDepthBias,
            units, slope, 0.0f);
      mtl_bound.bias[0] = units;
      mtl_bound.bias[1] = slope;
   }
}

static void mtl_stencil_ref_bind(unsigned ref)
{
   if (ref != mtl_bound.stencilRef)
   {
      MTL_CALL(void, (id, SEL, unsigned))(mtl.enc, mtl.sel.setStencilRef, ref);
      mtl_bound.stencilRef = ref;
   }
}

/*
================
metal_state_apply
metal_state_clear
================
*/
int metal_state_apply(const vkb_draw_t *draw, int haveDepth, enum vkb_format format)
{
   mtl_pipeline_key_t pk;
   mtl_depth_key_t dk;

   if (!mtl.enc || draw->program >= VKB_PROGRAM_COUNT)
      return 0;
   mtl_keys_from_draw(&pk, &dk, draw, haveDepth, format);
   if (!mtl_states_bind(&pk, &dk))
      return 0;
   mtl_raster_bind(draw->cull,
         (unsigned char)(draw->lineMode || (draw->stateBits & GLS_POLYMODE_LINE)),
         haveDepth ? draw->depthBias[0] : 0.0f, haveDepth ? draw->depthBias[1] : 0.0f);
   if (dk.stencil != VKB_STENCIL_OFF)
      mtl_stencil_ref_bind(draw->stencilRef & 0xffu);
   return 1;
}

int metal_state_clear(int color, int depth, int stencil, int haveDepth, enum vkb_format format)
{
   mtl_pipeline_key_t pk;
   mtl_depth_key_t dk;

   if (!mtl.enc)
      return 0;
   mtl_keys_for_clear(&pk, &dk, color, depth, stencil, haveDepth, format);
   if (!mtl_states_bind(&pk, &dk))
      return 0;
   mtl_raster_bind(VKB_CULL_NONE, 0, 0.0f, 0.0f);
   return 1;
}

unsigned metal_pipeline_misses(void)
{
   return (unsigned)retro_atomic_load_acquire_int(&mtl_pipeline_missed);
}

unsigned metal_pipeline_count(void)
{
   return (unsigned)retro_atomic_load_acquire_int(&mtl_pipeline_count);
}

/* Between metal_warm_ahead(1) and metal_warm_ahead(0) the work pool's
 * threads make the pipeline states, and the second call those none of them
 * has begun.  A depth and stencil state is nothing to compile, and is made
 * there and then. */
int metal_warm_ahead(int on)
{
   const int was = mtl_warm_pool;

   mtl_warm_pool = on;
   if (was && !on)
   {
      unsigned i;

      for (i = 0; i < MTL_PIPELINE_SLOTS; i++)
         if (retro_atomic_load_acquire_int(&mtl_pipelines[i].slot) & MTL_SLOT_WHOLE)
            mtl_pipeline_fill(&mtl_pipelines[i]);
   }
   return was;
}

/* the work pool has nothing of the table's in hand after this */
static void mtl_pipelines_quiet(void)
{
   int busy = 0;
   unsigned i;

   mtl_warm_pool = 0;
   for (i = 0; i < MTL_PIPELINE_SLOTS; i++)
   {
      workjob_t *job = &mtl_pipelines[i].job;

      if (workjob_state(job) == WORKJOB_OUT && !workpool_take(job))
      {
         retro_atomic_store_release_int(&job->cancel, 1);
         busy = 1;
      }
   }
   if (busy)
      workpool_stop();
}

/* What Metal compiled it keeps itself, in the system's own cache for the
 * application, from one run to the next. */
void metal_cache_file(const char *path)
{
   (void)path;
}

/*
================
metal_states_init
metal_states_shutdown
================
*/
int metal_states_init(void)
{
   memset((void *)mtl_functions, 0, sizeof(mtl_functions));
   memset((void *)mtl_layouts, 0, sizeof(mtl_layouts));
   memset(mtl_pipelines, 0, sizeof(mtl_pipelines));
   memset(mtl_depths, 0, sizeof(mtl_depths));
   memset(&mtl_bound, 0, sizeof(mtl_bound));
   retro_atomic_store_release_int(&mtl_pipeline_count, 0);
   retro_atomic_store_release_int(&mtl_depth_count, 0);
   retro_atomic_store_release_int(&mtl_pipeline_missed, 0);
   metal_state_reset();
   return mtl_functions_make() && mtl_layouts_make();
}

void metal_states_shutdown(void)
{
   unsigned i;

   mtl_pipelines_quiet();
   for (i = 0; i < MTL_PIPELINE_SLOTS; i++)
   {
      metal_release(&mtl_pipelines[i].state);
      metal_release(&mtl_pipelines[i].drawn);
   }
   for (i = 0; i < MTL_DEPTH_SLOTS; i++)
      metal_release(&mtl_depths[i].state);
   for (i = 0; i < MTL_PROGRAMS; i++)
   {
      metal_release(&mtl_functions[i][0]);
      metal_release(&mtl_functions[i][1]);
   }
   metal_release(&mtl_layouts[0]);
   metal_release(&mtl_layouts[1]);
   memset(mtl_pipelines, 0, sizeof(mtl_pipelines));
   memset(mtl_depths, 0, sizeof(mtl_depths));
   memset(&mtl_bound, 0, sizeof(mtl_bound));
}

#endif /* HAVE_METAL_RENDERER */
