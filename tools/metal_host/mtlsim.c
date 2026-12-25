/* mtlsim.c: see mtlsim.h.  GNU C, for x86-64. */
#include <pthread.h>
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mtlsim.h"

#if !defined(__x86_64__)
#error "mtlsim's objc_msgSend is written for x86-64"
#endif

typedef unsigned long nsuint;
typedef void (*imp_t)(void);

unsigned mtlsim_errors, mtlsim_triangles, mtlsim_draws, mtlsim_passes, mtlsim_loads;

void mtlsim_error(const char *fmt, ...)
{
   va_list ap;
   if (mtlsim_errors++ >= 24)
      return;
   fputs("mtlsim: ", stderr);
   va_start(ap, fmt);
   vfprintf(stderr, fmt, ap);
   va_end(ap);
   fputc('\n', stderr);
}

/* --- the runtime -------------------------------------------------------- */

#define MAX_SELS 320

struct objc_selector { const char *name; unsigned index; };
static struct objc_selector sels[MAX_SELS];
static unsigned num_sels;
static char sels_busy;

SEL sel_registerName(const char *name)
{
   unsigned i, n = __atomic_load_n(&num_sels, __ATOMIC_ACQUIRE);
   /* a name once there stays where it is; a new one is added by one
    * thread at a time */
   for (i = 0; i < n; i++)
      if (!strcmp(sels[i].name, name))
         return &sels[i];
   while (__atomic_test_and_set(&sels_busy, __ATOMIC_ACQUIRE))
      ;
   for (i = 0; i < num_sels; i++)
      if (!strcmp(sels[i].name, name))
         break;
   if (i == num_sels)
   {
      if (num_sels == MAX_SELS)
      {
         fprintf(stderr, "mtlsim: too many selectors\n");
         abort();
      }
      sels[i].name  = strdup(name);
      sels[i].index = i;
      __atomic_store_n(&num_sels, num_sels + 1, __ATOMIC_RELEASE);
   }
   __atomic_clear(&sels_busy, __ATOMIC_RELEASE);
   return &sels[i];
}

enum
{
   K_CLASS, K_POOL, K_STRING, K_DATA, K_DEVICE, K_QUEUE, K_CMD, K_BLIT, K_RENDER,
   K_BUFFER, K_TEXTURE, K_LIBRARY, K_FUNCTION, K_PSO, K_DSS, K_SAMPLER,
   K_TEXDESC, K_PSODESC, K_VTXDESC, K_DSDESC, K_STENCILDESC, K_SAMPDESC, K_PASSDESC,
   K_PART,        /* an array or an attachment inside a descriptor: its owner's */
   K_COUNT
};
static const char *const kind_name[K_COUNT] =
{
   "class", "autorelease pool", "string", "data", "device", "command queue", "command buffer",
   "blit encoder", "render encoder", "buffer", "texture", "library", "function",
   "pipeline state", "depth state", "sampler state", "texture descriptor",
   "pipeline descriptor", "vertex descriptor", "depth descriptor", "stencil descriptor",
   "sampler descriptor", "pass descriptor", "part of a descriptor"
};

typedef struct sim_class
{
   const char *name;
   imp_t imps[MAX_SELS];
} sim_class_t;

struct objc_object
{
   sim_class_t *isa;
   int kind, refs;         /* refs 0: dead */
   void (*dealloc)(id);
};

static unsigned alive;
unsigned mtlsim_alive(void) { return __atomic_load_n(&alive, __ATOMIC_SEQ_CST); }

/* Two threads of the core come here.  What they both touch - the count,
 * a queue's list - is touched one at a time: this is the test's own
 * bookkeeping, not the core's. */
static char sim_busy;
static void sim_enter(void) { while (__atomic_test_and_set(&sim_busy, __ATOMIC_ACQUIRE)) ; }
static void sim_leave(void) { __atomic_clear(&sim_busy, __ATOMIC_RELEASE); }

static sim_class_t classes[K_COUNT];     /* instances', by kind */
#define NUM_CLASSES 10
static sim_class_t metas[NUM_CLASSES];   /* the classes' own */
static struct objc_object class_objs[NUM_CLASSES];
static const char *const class_names[NUM_CLASSES] =
{
   "NSAutoreleasePool", "NSString", "MTLTextureDescriptor", "MTLRenderPipelineDescriptor",
   "MTLVertexDescriptor", "MTLDepthStencilDescriptor", "MTLSamplerDescriptor",
   "MTLRenderPassDescriptor", "MTLStencilDescriptor",
   "MTLFunctionConstantValues"   /* nothing is made of it: it says the system is of macOS 10.12 */
};
static void sim_setup(void);
static int set_up;
/* MTLSIM_OLD=1: a system of macOS 10.11, with no store action left for
 * the end of a pass and no border colour */
static int sim_old(void)
{
   const char *old = getenv("MTLSIM_OLD");
   return old && atoi(old);
}

Class objc_getClass(const char *name)
{
   unsigned i;
   sim_setup();
   for (i = 0; i < NUM_CLASSES - (sim_old() ? 1u : 0u); i++)
      if (!strcmp(class_names[i], name))
         return &class_objs[i];
   return NULL;
}

static void *nil_imp(void) { return NULL; }

/* what objc_msgSend jumps to */
imp_t mtlsim_lookup(id obj, SEL sel)
{
   imp_t imp;
   if (!obj)
      return (imp_t)nil_imp;
   if (!obj->refs)
   {
      mtlsim_error("%s sent to a %s that was released", sel->name, kind_name[obj->kind]);
      return (imp_t)nil_imp;
   }
   imp = obj->isa->imps[sel->index];
   if (!imp)
   {
      mtlsim_error("a %s does not take %s", obj->isa->name, sel->name);
      return (imp_t)nil_imp;
   }
   return imp;
}

/* The arguments stay where the caller put them, in registers and on the
 * stack, and the method returns to the caller. */
__asm__(
   ".text\n"
   ".globl objc_msgSend\n"
   ".type objc_msgSend,@function\n"
   "objc_msgSend:\n"
   "  pushq %rbp\n"
   "  movq %rsp, %rbp\n"
   "  subq $176, %rsp\n"
   "  movq %rdi, 0(%rsp)\n"
   "  movq %rsi, 8(%rsp)\n"
   "  movq %rdx, 16(%rsp)\n"
   "  movq %rcx, 24(%rsp)\n"
   "  movq %r8, 32(%rsp)\n"
   "  movq %r9, 40(%rsp)\n"
   "  movdqu %xmm0, 48(%rsp)\n"
   "  movdqu %xmm1, 64(%rsp)\n"
   "  movdqu %xmm2, 80(%rsp)\n"
   "  movdqu %xmm3, 96(%rsp)\n"
   "  movdqu %xmm4, 112(%rsp)\n"
   "  movdqu %xmm5, 128(%rsp)\n"
   "  movdqu %xmm6, 144(%rsp)\n"
   "  movdqu %xmm7, 160(%rsp)\n"
   "  call mtlsim_lookup@PLT\n"
   "  movq 0(%rsp), %rdi\n"
   "  movq 8(%rsp), %rsi\n"
   "  movq 16(%rsp), %rdx\n"
   "  movq 24(%rsp), %rcx\n"
   "  movq 32(%rsp), %r8\n"
   "  movq 40(%rsp), %r9\n"
   "  movdqu 48(%rsp), %xmm0\n"
   "  movdqu 64(%rsp), %xmm1\n"
   "  movdqu 80(%rsp), %xmm2\n"
   "  movdqu 96(%rsp), %xmm3\n"
   "  movdqu 112(%rsp), %xmm4\n"
   "  movdqu 128(%rsp), %xmm5\n"
   "  movdqu 144(%rsp), %xmm6\n"
   "  movdqu 160(%rsp), %xmm7\n"
   "  movq %rbp, %rsp\n"
   "  popq %rbp\n"
   "  jmp *%rax\n"
   ".size objc_msgSend, .-objc_msgSend\n");

static void *obj_new(int kind, size_t size, void (*dealloc)(id))
{
   id o = (id)calloc(1, size);
   sim_setup();
   o->isa     = &classes[kind];
   o->kind    = kind;
   o->refs    = 1;
   o->dealloc = dealloc;
   __atomic_add_fetch(&alive, 1, __ATOMIC_SEQ_CST);
   return o;
}

static id m_retain(id o, SEL s)
{
   (void)s;
   if (o->kind != K_CLASS && o->kind != K_PART)
      __atomic_add_fetch(&o->refs, 1, __ATOMIC_SEQ_CST);
   return o;
}

static void m_release(id o, SEL s)
{
   (void)s;
   if (o->kind == K_CLASS || o->kind == K_PART)
      return;
   if (__atomic_sub_fetch(&o->refs, 1, __ATOMIC_SEQ_CST))
      return;
   if (o->dealloc)
      o->dealloc(o);
   __atomic_sub_fetch(&alive, 1, __ATOMIC_SEQ_CST);   /* the memory stays, to tell a message to the dead */
}

static id keep(void *o) { return o ? m_retain((id)o, NULL) : NULL; }
static void drop(void *o) { if (o) m_release((id)o, NULL); }

static BOOL m_responds(id o, SEL s, SEL which)
{
   (void)s;
   return o->isa->imps[which->index] != NULL;
}

/* the pools */
typedef struct { struct objc_object o; id *held; unsigned n, cap; } sim_pool_t;
static __thread sim_pool_t *pools[16];
static __thread unsigned num_pools;

static id autorelease(void *o)
{
   sim_pool_t *p;
   if (!num_pools)
   {
      mtlsim_error("a %s was handed out with no autorelease pool to hold it", kind_name[((id)o)->kind]);
      return (id)o;
   }
   p = pools[num_pools - 1];
   if (p->n == p->cap)
      p->held = (id *)realloc(p->held, sizeof(id) * (p->cap = p->cap * 2 + 16));
   p->held[p->n++] = (id)o;
   return (id)o;
}

static id pool_new(id cls, SEL s)
{
   sim_pool_t *p = (sim_pool_t *)obj_new(K_POOL, sizeof(*p), NULL);
   (void)cls; (void)s;
   if (num_pools == 16)
      abort();
   pools[num_pools++] = p;
   return &p->o;
}

static void pool_drain(id o, SEL s)
{
   sim_pool_t *p = (sim_pool_t *)o;
   unsigned i;
   if (!num_pools || pools[num_pools - 1] != p)
   {
      mtlsim_error("an autorelease pool drained out of turn");
      return;
   }
   num_pools--;
   for (i = 0; i < p->n; i++)
      drop(p->held[i]);
   free(p->held);
   p->held = NULL;
   m_release(o, s);
}

typedef struct { struct objc_object o; char *text; } sim_string_t;
static void string_dealloc(id o) { free(((sim_string_t *)o)->text); }
static id string_make(const char *text)
{
   sim_string_t *st = (sim_string_t *)obj_new(K_STRING, sizeof(*st), string_dealloc);
   st->text = strdup(text);
   return autorelease(st);
}
static id string_with(id cls, SEL s, const char *text) { (void)cls; (void)s; return string_make(text); }
static const char *string_utf8(id o, SEL s) { (void)s; return ((sim_string_t *)o)->text; }
/* an error is its own description */
static id string_self(id o, SEL s) { (void)s; return o; }

typedef struct { struct objc_object o; unsigned char *bytes; size_t size; } sim_data_t;
static void data_dealloc(id o) { free(((sim_data_t *)o)->bytes); }
id dispatch_data_create(const void *buffer, size_t size, void *queue, void *destructor)
{
   sim_data_t *d = (sim_data_t *)obj_new(K_DATA, sizeof(*d), data_dealloc);
   (void)queue; (void)destructor;
   d->bytes = (unsigned char *)malloc(size);
   memcpy(d->bytes, buffer, size);
   d->size = size;
   return &d->o;
}

/* --- Metal's objects ---------------------------------------------------- */

#define FMT_RGBA8   70
#define FMT_BGRA8   80
#define FMT_RGB10A2 90
#define FMT_RG32F   105
#define FMT_RGBA16  110
#define FMT_RGBA16F 115
#define FMT_RGBA32F 125
#define FMT_BC1     130
#define FMT_BC2     132
#define FMT_BC3     134
#define FMT_BC7     152
#define FMT_DEPTH_STENCIL 260
#define TYPE_2D     2
#define TYPE_CUBE   5
#define STORAGE_SHARED 0
#define STORAGE_PRIVATE 2
#define STORAGE_MEMORYLESS 3
#define USAGE_READ 1
#define USAGE_TARGET 4
#define LOAD_DONT_CARE 0
#define LOAD_LOAD 1
#define LOAD_CLEAR 2
#define STORE_DONT_CARE 0
#define STORE_STORE 1
#define STORE_UNKNOWN 4

#define MAX_LEVELS 16
#define MAX_ATTRS 8
#define MAX_BUFFERS 4
#define MAX_TEXTURES 10

typedef struct { nsuint width, height, depth; } mtl_size_t;
typedef struct { nsuint x, y, z; } mtl_origin_t;
typedef struct { nsuint x, y, width, height; } mtl_rect_t;
typedef struct { double red, green, blue, alpha; } mtl_color_t;
typedef struct { double x, y, width, height, znear, zfar; } mtl_viewport_t;

typedef struct { struct objc_object o; unsigned char *bytes; nsuint length; unsigned storage; } sim_buffer_t;
typedef struct
{
   struct objc_object o;
   unsigned type, w, h, levels, faces, format, storage, usage;
   /* a level of a face: four floats a texel, or one for a depth */
   float *px[MAX_LEVELS][6];
   unsigned char *stencil;
} sim_texture_t;
typedef struct { struct objc_object o; unsigned type, format, w, h, levels, storage, usage; } sim_texdesc_t;
typedef struct { struct objc_object o; unsigned hash, size; } sim_library_t;
typedef struct { struct objc_object o; const mtlsim_function_t *f; } sim_function_t;
typedef struct { struct objc_object o; unsigned compare, fail, zfail, pass, read, write; } sim_stencil_t;
typedef struct
{
   struct objc_object o;
   unsigned compare, write, has_front, has_back;
   sim_stencil_t front, back;
   sim_stencil_t *front_desc, *back_desc;   /* a descriptor's */
} sim_dss_t;
typedef struct
{
   struct objc_object o;
   unsigned min, mag, mip, address[3], border, aniso;
} sim_sampler_t;

typedef struct
{
   struct objc_object o;
   unsigned format, mask, blend, src_rgb, dst_rgb, src_a, dst_a, op_rgb, op_a;
} sim_color_t;
typedef struct { struct objc_object o; unsigned format, offset, buffer; } sim_attr_t;
typedef struct { struct objc_object o; unsigned stride; } sim_layout_t;
typedef struct
{
   struct objc_object o;
   struct objc_object attrs, layouts;
   sim_attr_t attr[MAX_ATTRS];
   sim_layout_t layout[MAX_BUFFERS];
} sim_vtxdesc_t;
typedef struct
{
   struct objc_object o;
   struct objc_object colors;
   sim_color_t color;
   sim_function_t *vs, *fs;
   sim_vtxdesc_t *layout;
   unsigned depth_format, stencil_format;
} sim_psodesc_t;
typedef struct
{
   struct objc_object o;
   const mtlsim_function_t *vs, *fs;
   sim_color_t color;
   unsigned depth_format, stencil_format, has_layout;
   sim_attr_t attr[MAX_ATTRS];
   sim_layout_t layout[MAX_BUFFERS];
   int link[32];           /* a fragment argument's place among the vertex results */
   int samples, discards, depth_out;
} sim_pso_t;
typedef struct
{
   struct objc_object o;
   sim_texture_t *tex;
   unsigned load, store, kind;   /* kind: 0 colour, 1 depth, 2 stencil */
   mtl_color_t clear;
   double clear_depth;
   unsigned clear_stencil;
} sim_att_t;
typedef struct
{
   struct objc_object o;
   struct objc_object colors;
   sim_att_t color, depth, stencil;
} sim_passdesc_t;

/* what a draw is made with */
typedef struct
{
   sim_pso_t *pso;
   sim_dss_t *dss;
   mtl_viewport_t vp;
   mtl_rect_t scissor;
   unsigned cull, winding, fill, stencil_ref;
   float bias, slope, clamp;
   sim_buffer_t *vbuf[MAX_BUFFERS], *fbuf[MAX_BUFFERS];
   nsuint voff[MAX_BUFFERS], foff[MAX_BUFFERS];
   sim_texture_t *ftex[MAX_TEXTURES];
   sim_sampler_t *fsamp[MAX_TEXTURES];
} sim_state_t;

enum { OP_PASS, OP_PASS_END, OP_DRAW, OP_BUF_TEX, OP_TEX_TEX, OP_BUF_BUF, OP_TEX_BUF };
typedef struct
{
   int kind;
   sim_state_t st;
   sim_texture_t *color, *depth;
   unsigned color_load, depth_load, stencil_load, depth_store, stencil_store;
   mtl_color_t clear;
   double clear_depth;
   unsigned clear_stencil;
   int indexed, shorts;
   nsuint count, first;
   sim_buffer_t *ibuf;
   nsuint ioff;
   sim_buffer_t *sbuf, *dbuf;
   sim_texture_t *stex, *dtex;
   nsuint soff, doff, pitch, size;
   unsigned x, y, w, h, sx, sy, slevel, sface, dlevel, dface;
} sim_op_t;

struct sim_queue;
typedef struct sim_cmd
{
   struct objc_object o;
   struct sim_queue *queue;
   sim_op_t *ops;
   unsigned num_ops, cap_ops;
   id *held;
   unsigned num_held, cap_held;
   int encoding, status;   /* 0 not committed, 2 committed, 4 completed */
} sim_cmd_t;
typedef struct sim_queue
{
   struct objc_object o;
   sim_cmd_t **pending;
   unsigned num_pending, cap_pending;
} sim_queue_t;
typedef struct
{
   struct objc_object o;
   sim_cmd_t *cmd;
   int ended;
   /* a render encoder's */
   sim_texture_t *color, *depth;
   unsigned depth_store, stencil_store, depth_late, stencil_late;
   sim_state_t st;
} sim_encoder_t;

/* --- formats ------------------------------------------------------------ */

static int fmt_block(unsigned f) { return f == FMT_BC1 || f == FMT_BC2 || f == FMT_BC3 || f == FMT_BC7; }
static int fmt_depth(unsigned f) { return f == FMT_DEPTH_STENCIL; }
/* the bytes of a texel, or of a block of four by four */
static unsigned fmt_bytes(unsigned f)
{
   switch (f)
   {
      case FMT_RGBA8: case FMT_BGRA8: case FMT_RGB10A2: return 4;
      case FMT_RG32F: case FMT_RGBA16: case FMT_RGBA16F: case FMT_BC1: return 8;
      case FMT_RGBA32F: case FMT_BC2: case FMT_BC3: case FMT_BC7: return 16;
      case FMT_DEPTH_STENCIL: return 8;
      default: break;
   }
   return 0;
}
static int fmt_drawn(unsigned f)
{
   return f == FMT_RGBA8 || f == FMT_BGRA8 || f == FMT_RGB10A2 || f == FMT_RG32F
       || f == FMT_RGBA16 || f == FMT_RGBA16F || f == FMT_RGBA32F;
}
/* whether what is written is kept to 0..1 */
static int fmt_unorm(unsigned f)
{
   return f == FMT_RGBA8 || f == FMT_BGRA8 || f == FMT_RGB10A2 || f == FMT_RGBA16;
}

static float half_to_float(unsigned h)
{
   const unsigned e = (h >> 10) & 31, m = h & 1023;
   float f;
   if (e == 31)
      f = m ? NAN : INFINITY;
   else
      f = e ? (float)ldexp(1.0 + m / 1024.0, (int)e - 15) : (float)ldexp(m / 1024.0, -14);
   return h & 0x8000 ? -f : f;
}
static unsigned float_to_half(float f)
{
   const unsigned sign = signbit(f) ? 0x8000u : 0u;
   double a = fabs((double)f), m;
   int e;
   if (!(a == a))
      return sign | 0x7e00u;
   if (a >= 65520.0)
      return sign | 0x7c00u;
   if (a < ldexp(1.0, -25))
      return sign;
   m = frexp(a, &e);                 /* a = m * 2^e, m in [0.5, 1) */
   if (e - 1 < -14)                  /* below the least normal */
      return sign | (unsigned)nearbyint(ldexp(a, 24));
   {
      unsigned q = (unsigned)nearbyint((m * 2.0 - 1.0) * 1024.0);
      unsigned out = (unsigned)(e - 1 + 15) << 10;
      return sign | (out + q);       /* a mantissa that rounds up carries into the exponent */
   }
}

static float unit(float v) { return v > 0.0f ? (v < 1.0f ? v : 1.0f) : 0.0f; }   /* a NaN is 0 */

/* a colour as the format keeps it */
static void fmt_keep(unsigned f, float *c)
{
   int i;
   switch (f)
   {
      case FMT_RGBA8: case FMT_BGRA8:
         for (i = 0; i < 4; i++)
            c[i] = floorf(unit(c[i]) * 255.0f + 0.5f) * (1.0f / 255.0f);
         break;
      case FMT_RGB10A2:
         for (i = 0; i < 3; i++)
            c[i] = floorf(unit(c[i]) * 1023.0f + 0.5f) * (1.0f / 1023.0f);
         c[3] = floorf(unit(c[3]) * 3.0f + 0.5f) * (1.0f / 3.0f);
         break;
      case FMT_RGBA16:
         for (i = 0; i < 4; i++)
            c[i] = floorf(unit(c[i]) * 65535.0f + 0.5f) * (1.0f / 65535.0f);
         break;
      case FMT_RGBA16F:
         for (i = 0; i < 4; i++)
            c[i] = half_to_float(float_to_half(c[i]));
         break;
      case FMT_RG32F:
         c[2] = 0.0f;
         c[3] = 1.0f;
         break;
      default:
         break;
   }
}

static unsigned level_dim(unsigned d, unsigned level)
{
   d >>= level;
   return d ? d : 1;
}

/* BC1's four colours, and BC2's and BC3's which are always four */
static void bc_colors(const unsigned char *b, float c[4][4], int always_four)
{
   const unsigned c0 = b[0] | (unsigned)b[1] << 8, c1 = b[2] | (unsigned)b[3] << 8;
   int i;
   c[0][0] = ((c0 >> 11) & 31) / 31.0f; c[0][1] = ((c0 >> 5) & 63) / 63.0f; c[0][2] = (c0 & 31) / 31.0f; c[0][3] = 1.0f;
   c[1][0] = ((c1 >> 11) & 31) / 31.0f; c[1][1] = ((c1 >> 5) & 63) / 63.0f; c[1][2] = (c1 & 31) / 31.0f; c[1][3] = 1.0f;
   for (i = 0; i < 3; i++)
   {
      if (c0 > c1 || always_four)
      {
         c[2][i] = (2.0f * c[0][i] + c[1][i]) / 3.0f;
         c[3][i] = (c[0][i] + 2.0f * c[1][i]) / 3.0f;
      }
      else
      {
         c[2][i] = (c[0][i] + c[1][i]) * 0.5f;
         c[3][i] = 0.0f;
      }
   }
   c[2][3] = 1.0f;
   c[3][3] = (c0 > c1 || always_four) ? 1.0f : 0.0f;
}

static void bc_block(unsigned format, const unsigned char *b, float out[16][4])
{
   float c[4][4], alpha[16];
   const unsigned char *color = format == FMT_BC1 ? b : b + 8;
   unsigned i;
   bc_colors(color, c, format != FMT_BC1);
   for (i = 0; i < 16; i++)
      alpha[i] = -1.0f;
   if (format == FMT_BC2)
      for (i = 0; i < 16; i++)
         alpha[i] = ((b[i / 2] >> (4 * (i & 1))) & 15) / 15.0f;
   else if (format == FMT_BC3)
   {
      float a[8];
      uint64_t bits = 0;
      a[0] = b[0] / 255.0f;
      a[1] = b[1] / 255.0f;
      for (i = 2; i < 8; i++)
      {
         if (b[0] > b[1])
            a[i] = ((8 - i) * a[0] + (i - 1) * a[1]) / 7.0f;
         else
            a[i] = i < 6 ? ((6 - i) * a[0] + (i - 1) * a[1]) / 5.0f : (i == 6 ? 0.0f : 1.0f);
      }
      for (i = 0; i < 6; i++)
         bits |= (uint64_t)b[2 + i] << (8 * i);
      for (i = 0; i < 16; i++)
         alpha[i] = a[(bits >> (3 * i)) & 7];
   }
   for (i = 0; i < 16; i++)
   {
      const unsigned which = (color[4 + i / 4] >> (2 * (i & 3))) & 3;
      memcpy(out[i], c[which], 16);
      if (alpha[i] >= 0.0f)
         out[i][3] = alpha[i];
   }
}

/* rows of a format's own bytes into a level, as a copy from a buffer has them */
static void texels_in(sim_texture_t *t, unsigned level, unsigned face, unsigned x0, unsigned y0,
      unsigned w, unsigned h, const unsigned char *src, size_t pitch)
{
   const unsigned lw = level_dim(t->w, level);
   float *dst = t->px[level][face];
   unsigned x, y, i;
   if (fmt_block(t->format))
   {
      for (y = 0; y < h; y += 4)
         for (x = 0; x < w; x += 4)
         {
            float block[16][4];
            bc_block(t->format, src + (y / 4) * pitch + (x / 4) * fmt_bytes(t->format), block);
            for (i = 0; i < 16; i++)
               if (x + (i & 3) < w && y + i / 4 < h)
                  memcpy(dst + ((size_t)(y0 + y + i / 4) * lw + x0 + x + (i & 3)) * 4, block[i], 16);
         }
      return;
   }
   for (y = 0; y < h; y++)
      for (x = 0; x < w; x++)
      {
         const unsigned char *p = src + y * pitch + (size_t)x * fmt_bytes(t->format);
         float *c = dst + ((size_t)(y0 + y) * lw + x0 + x) * 4;
         switch (t->format)
         {
            case FMT_RGBA8:
               for (i = 0; i < 4; i++)
                  c[i] = p[i] * (1.0f / 255.0f);
               break;
            case FMT_BGRA8:
               c[0] = p[2] * (1.0f / 255.0f); c[1] = p[1] * (1.0f / 255.0f);
               c[2] = p[0] * (1.0f / 255.0f); c[3] = p[3] * (1.0f / 255.0f);
               break;
            case FMT_RGB10A2:
            {
               uint32_t v;
               memcpy(&v, p, 4);
               c[0] = (v & 1023) * (1.0f / 1023.0f); c[1] = ((v >> 10) & 1023) * (1.0f / 1023.0f);
               c[2] = ((v >> 20) & 1023) * (1.0f / 1023.0f); c[3] = (v >> 30) * (1.0f / 3.0f);
               break;
            }
            case FMT_RGBA16:
               for (i = 0; i < 4; i++)
                  c[i] = (p[i * 2] | (unsigned)p[i * 2 + 1] << 8) * (1.0f / 65535.0f);
               break;
            case FMT_RGBA16F:
               for (i = 0; i < 4; i++)
                  c[i] = half_to_float(p[i * 2] | (unsigned)p[i * 2 + 1] << 8);
               break;
            case FMT_RGBA32F:
               memcpy(c, p, 16);
               break;
            case FMT_RG32F:
               memcpy(c, p, 8);
               c[2] = 0.0f; c[3] = 1.0f;
               break;
            default:
               break;
         }
      }
}

/* and out of one, for a copy to a buffer */
static void texels_out(const sim_texture_t *t, unsigned x0, unsigned y0, unsigned w, unsigned h,
      unsigned char *dst, size_t pitch)
{
   const float *src = t->px[0][0];
   unsigned x, y, i;
   for (y = 0; y < h; y++)
      for (x = 0; x < w; x++)
      {
         unsigned char *p = dst + y * pitch + (size_t)x * fmt_bytes(t->format);
         const float *c = src + ((size_t)(y0 + y) * t->w + x0 + x) * 4;
         switch (t->format)
         {
            case FMT_RGBA8:
               for (i = 0; i < 4; i++)
                  p[i] = (unsigned char)(unit(c[i]) * 255.0f + 0.5f);
               break;
            case FMT_BGRA8:
               p[2] = (unsigned char)(unit(c[0]) * 255.0f + 0.5f); p[1] = (unsigned char)(unit(c[1]) * 255.0f + 0.5f);
               p[0] = (unsigned char)(unit(c[2]) * 255.0f + 0.5f); p[3] = (unsigned char)(unit(c[3]) * 255.0f + 0.5f);
               break;
            case FMT_RGB10A2:
            {
               uint32_t v = (uint32_t)(unit(c[0]) * 1023.0f + 0.5f) | (uint32_t)(unit(c[1]) * 1023.0f + 0.5f) << 10
                  | (uint32_t)(unit(c[2]) * 1023.0f + 0.5f) << 20 | (uint32_t)(unit(c[3]) * 3.0f + 0.5f) << 30;
               memcpy(p, &v, 4);
               break;
            }
            case FMT_RGBA16:
               for (i = 0; i < 4; i++)
               {
                  unsigned v = (unsigned)(unit(c[i]) * 65535.0f + 0.5f);
                  p[i * 2] = (unsigned char)v; p[i * 2 + 1] = (unsigned char)(v >> 8);
               }
               break;
            case FMT_RGBA16F:
               for (i = 0; i < 4; i++)
               {
                  unsigned v = float_to_half(c[i]);
                  p[i * 2] = (unsigned char)v; p[i * 2 + 1] = (unsigned char)(v >> 8);
               }
               break;
            case FMT_RGBA32F:
               memcpy(p, c, 16);
               break;
            case FMT_RG32F:
               memcpy(p, c, 8);
               break;
            default:
               break;
         }
      }
}

/* --- buffers and textures ---------------------------------------------- */

static void buffer_dealloc(id o) { free(((sim_buffer_t *)o)->bytes); ((sim_buffer_t *)o)->bytes = NULL; }
static id device_new_buffer(id dev, SEL s, nsuint length, nsuint options)
{
   sim_buffer_t *b;
   (void)dev; (void)s;
   if (!length)
   {
      mtlsim_error("a buffer of no length");
      return NULL;
   }
   b = (sim_buffer_t *)obj_new(K_BUFFER, sizeof(*b), buffer_dealloc);
   b->length  = length;
   b->storage = (unsigned)(options >> 4) & 15;
   b->bytes   = (unsigned char *)calloc(1, length);
   return &b->o;
}
static void *buffer_contents(id o, SEL s)
{
   sim_buffer_t *b = (sim_buffer_t *)o;
   (void)s;
   if (b->storage != STORAGE_SHARED)
   {
      mtlsim_error("the contents of a buffer that is the GPU's alone");
      return NULL;
   }
   return b->bytes;
}
static nsuint buffer_length(id o, SEL s) { (void)s; return ((sim_buffer_t *)o)->length; }

static void texture_dealloc(id o)
{
   sim_texture_t *t = (sim_texture_t *)o;
   unsigned l, f;
   for (l = 0; l < MAX_LEVELS; l++)
      for (f = 0; f < 6; f++)
      {
         free(t->px[l][f]);
         t->px[l][f] = NULL;
      }
   free(t->stencil);
   t->stencil = NULL;
}
static id texdesc_new(id cls, SEL s)
{
   sim_texdesc_t *d = (sim_texdesc_t *)obj_new(K_TEXDESC, sizeof(*d), NULL);
   (void)cls; (void)s;
   d->type    = TYPE_2D;
   d->format  = FMT_RGBA8;
   d->levels  = 1;
   d->storage = 1;         /* managed, as on a Mac */
   d->usage   = USAGE_READ;
   return &d->o;
}
#define SETTER(fn, type, field) \
   static void fn(id o, SEL s, nsuint v) { (void)s; ((type *)o)->field = (unsigned)v; }
SETTER(texdesc_type, sim_texdesc_t, type)
SETTER(texdesc_format, sim_texdesc_t, format)
SETTER(texdesc_width, sim_texdesc_t, w)
SETTER(texdesc_height, sim_texdesc_t, h)
SETTER(texdesc_levels, sim_texdesc_t, levels)
SETTER(texdesc_storage, sim_texdesc_t, storage)
SETTER(texdesc_usage, sim_texdesc_t, usage)

/* MTLSIM_BC=0: a device with no block compressed textures, as an iPhone */
static int sim_bc(void)
{
   const char *bc = getenv("MTLSIM_BC");
   return !bc || atoi(bc);
}

static id device_new_texture(id dev, SEL s, id desc)
{
   sim_texdesc_t *d = (sim_texdesc_t *)desc;
   sim_texture_t *t;
   unsigned l, f, most = 1;
   (void)dev; (void)s;
   if (!d || !d->w || !d->h)
   {
      mtlsim_error("a texture of no size");
      return NULL;
   }
   if (!fmt_bytes(d->format))
   {
      mtlsim_error("pixel format %u is not one mtlsim has", d->format);
      return NULL;
   }
   if (d->type != TYPE_2D && d->type != TYPE_CUBE)
   {
      mtlsim_error("texture type %u is not one mtlsim has", d->type);
      return NULL;
   }
   if (d->type == TYPE_CUBE && d->w != d->h)
   {
      mtlsim_error("a cube whose faces are not square");
      return NULL;
   }
   while ((d->w >> most) || (d->h >> most))
      most++;
   if (!d->levels || d->levels > most || d->levels > MAX_LEVELS)
   {
      mtlsim_error("a texture of %ux%u with %u levels", d->w, d->h, d->levels);
      return NULL;
   }
   if (fmt_block(d->format) && (!sim_bc() || (d->usage & USAGE_TARGET)))
   {
      mtlsim_error("a block compressed texture %s", sim_bc() ? "to draw into" : "on a device that has none");
      return NULL;
   }
   if (fmt_depth(d->format) && (d->storage != STORAGE_PRIVATE || d->levels != 1 || d->type != TYPE_2D))
   {
      mtlsim_error("a depth texture the CPU can reach, or with levels");
      return NULL;
   }
   if ((d->usage & USAGE_TARGET) && !fmt_drawn(d->format) && !fmt_depth(d->format))
   {
      mtlsim_error("pixel format %u cannot be drawn into", d->format);
      return NULL;
   }
   if (d->storage == STORAGE_MEMORYLESS && d->usage != USAGE_TARGET)
   {
      mtlsim_error("a texture in tile memory can only be drawn into");
      return NULL;
   }
   t = (sim_texture_t *)obj_new(K_TEXTURE, sizeof(*t), texture_dealloc);
   t->type = d->type; t->w = d->w; t->h = d->h; t->levels = d->levels; t->format = d->format;
   t->storage = d->storage; t->usage = d->usage;
   t->faces = d->type == TYPE_CUBE ? 6 : 1;
   for (l = 0; l < t->levels; l++)
      for (f = 0; f < t->faces; f++)
         t->px[l][f] = (float *)calloc((size_t)level_dim(t->w, l) * level_dim(t->h, l),
               fmt_depth(t->format) ? sizeof(float) : 4 * sizeof(float));
   if (fmt_depth(t->format))
      t->stencil = (unsigned char *)calloc((size_t)t->w, t->h);
   return &t->o;
}
static nsuint texture_width(id o, SEL s) { (void)s; return ((sim_texture_t *)o)->w; }
static nsuint texture_height(id o, SEL s) { (void)s; return ((sim_texture_t *)o)->h; }
static nsuint texture_format(id o, SEL s) { (void)s; return ((sim_texture_t *)o)->format; }

void mtlsim_texture_size(id texture, unsigned *width, unsigned *height, unsigned *format)
{
   const sim_texture_t *t = (const sim_texture_t *)texture;
   *width  = t ? t->w : 0;
   *height = t ? t->h : 0;
   *format = t ? t->format : 0;
}

int mtlsim_texture_rgba8(id texture, unsigned char *out, unsigned width, unsigned height)
{
   const sim_texture_t *t = (const sim_texture_t *)texture;
   unsigned x, y, i;
   if (!t || t->o.kind != K_TEXTURE || !t->o.refs || fmt_depth(t->format) || width > t->w || height > t->h)
      return 0;
   if (!(t->usage & USAGE_READ))
   {
      mtlsim_error("the frontend was given a texture that was not made to be read");
      return 0;
   }
   for (y = 0; y < height; y++)
      for (x = 0; x < width; x++)
         for (i = 0; i < 4; i++)
            out[((size_t)y * width + x) * 4 + i] =
               (unsigned char)(unit(t->px[0][0][((size_t)y * t->w + x) * 4 + i]) * 255.0f + 0.5f);
   return 1;
}

/* --- shaders ------------------------------------------------------------ */

static id device_new_library(id dev, SEL s, id data, id *error)
{
   sim_data_t *d = (sim_data_t *)data;
   sim_library_t *l;
   unsigned i, hash = 2166136261u;
   size_t n;
   (void)dev; (void)s;
   for (n = 0; d && n < d->size; n++)
      hash = (hash ^ d->bytes[n]) * 16777619u;
   for (i = 0; d && i < mtlsim_num_functions; i++)
      if (mtlsim_functions[i].lib_size == d->size && mtlsim_functions[i].lib_hash == hash)
         break;
   if (!d || i == mtlsim_num_functions)
   {
      mtlsim_error("a library that is not one of neo/renderer/metal/air's: run make again");
      if (error)
         *error = string_make("not a library mtlsim was built with");
      return NULL;
   }
   l = (sim_library_t *)obj_new(K_LIBRARY, sizeof(*l), NULL);
   l->hash = hash;
   l->size = (unsigned)d->size;
   return &l->o;
}

static id library_new_function(id o, SEL s, id name)
{
   sim_library_t *l = (sim_library_t *)o;
   const char *want = name ? ((sim_string_t *)name)->text : "";
   unsigned i;
   (void)s;
   for (i = 0; i < mtlsim_num_functions; i++)
      if (mtlsim_functions[i].lib_size == l->size && mtlsim_functions[i].lib_hash == l->hash
            && !strcmp(mtlsim_functions[i].name, want))
      {
         sim_function_t *f = (sim_function_t *)obj_new(K_FUNCTION, sizeof(*f), NULL);
         f->f = &mtlsim_functions[i];
         return &f->o;
      }
   return NULL;
}

/* --- descriptors -------------------------------------------------------- */

static void part_init(struct objc_object *o, sim_class_t *cls)
{
   o->isa  = cls;
   o->kind = K_PART;
   o->refs = 1;
}

static sim_class_t cls_color_array, cls_color, cls_attr_array, cls_attr, cls_layout_array, cls_layout;
static sim_class_t cls_pass_array, cls_att;

static void color_defaults(sim_color_t *c)
{
   part_init(&c->o, &cls_color);
   c->mask = 15;
   c->src_rgb = c->src_a = 1;
}

static void psodesc_dealloc(id o)
{
   sim_psodesc_t *d = (sim_psodesc_t *)o;
   drop(d->vs); drop(d->fs); drop(d->layout);
}
static id psodesc_new(id cls, SEL s)
{
   sim_psodesc_t *d = (sim_psodesc_t *)obj_new(K_PSODESC, sizeof(*d), psodesc_dealloc);
   (void)cls; (void)s;
   part_init(&d->colors, &cls_color_array);
   color_defaults(&d->color);
   return &d->o;
}
#define OWNER(type, member, part) ((type *)((char *)(part) - offsetof(type, member)))
static id psodesc_colors(id o, SEL s) { (void)s; return &((sim_psodesc_t *)o)->colors; }
static id color_array_at(id o, SEL s, nsuint i)
{
   (void)s;
   if (i)
   {
      mtlsim_error("mtlsim has one colour attachment");
      return NULL;
   }
   return &OWNER(sim_psodesc_t, colors, o)->color.o;
}
#define OBJ_SETTER(fn, type, field, ftype) \
   static void fn(id o, SEL s, id v) \
   { ftype **f = &((type *)o)->field; (void)s; keep(v); drop(*f); *f = (ftype *)v; }
OBJ_SETTER(psodesc_vs, sim_psodesc_t, vs, sim_function_t)
OBJ_SETTER(psodesc_fs, sim_psodesc_t, fs, sim_function_t)
OBJ_SETTER(psodesc_layout, sim_psodesc_t, layout, sim_vtxdesc_t)
SETTER(psodesc_depth, sim_psodesc_t, depth_format)
SETTER(psodesc_stencil, sim_psodesc_t, stencil_format)
SETTER(color_format, sim_color_t, format)
SETTER(color_mask, sim_color_t, mask)
SETTER(color_src_rgb, sim_color_t, src_rgb)
SETTER(color_dst_rgb, sim_color_t, dst_rgb)
SETTER(color_src_a, sim_color_t, src_a)
SETTER(color_dst_a, sim_color_t, dst_a)
SETTER(color_op_rgb, sim_color_t, op_rgb)
SETTER(color_op_a, sim_color_t, op_a)
static void color_blend(id o, SEL s, BOOL v) { (void)s; ((sim_color_t *)o)->blend = v != 0; }

static sim_vtxdesc_t *vtxdesc_alloc(void)
{
   sim_vtxdesc_t *d = (sim_vtxdesc_t *)obj_new(K_VTXDESC, sizeof(*d), NULL);
   int i;
   part_init(&d->attrs, &cls_attr_array);
   part_init(&d->layouts, &cls_layout_array);
   for (i = 0; i < MAX_ATTRS; i++)
      part_init(&d->attr[i].o, &cls_attr);
   for (i = 0; i < MAX_BUFFERS; i++)
      part_init(&d->layout[i].o, &cls_layout);
   return d;
}
static id vtxdesc_make(id cls, SEL s) { (void)cls; (void)s; return autorelease(vtxdesc_alloc()); }
static id vtxdesc_new(id cls, SEL s) { (void)cls; (void)s; return &vtxdesc_alloc()->o; }
static id vtxdesc_attrs(id o, SEL s) { (void)s; return &((sim_vtxdesc_t *)o)->attrs; }
static id vtxdesc_layouts(id o, SEL s) { (void)s; return &((sim_vtxdesc_t *)o)->layouts; }
static id attr_array_at(id o, SEL s, nsuint i)
{
   (void)s;
   return i < MAX_ATTRS ? &OWNER(sim_vtxdesc_t, attrs, o)->attr[i].o : NULL;
}
static id layout_array_at(id o, SEL s, nsuint i)
{
   (void)s;
   return i < MAX_BUFFERS ? &OWNER(sim_vtxdesc_t, layouts, o)->layout[i].o : NULL;
}
SETTER(attr_format, sim_attr_t, format)
SETTER(attr_offset, sim_attr_t, offset)
SETTER(attr_buffer, sim_attr_t, buffer)
SETTER(layout_stride, sim_layout_t, stride)

static id stencildesc_new(id cls, SEL s)
{
   sim_stencil_t *d = (sim_stencil_t *)obj_new(K_STENCILDESC, sizeof(*d), NULL);
   (void)cls; (void)s;
   d->compare = 7;
   d->read = d->write = 0xffffffffu;
   return &d->o;
}
SETTER(stencil_compare, sim_stencil_t, compare)
SETTER(stencil_fail, sim_stencil_t, fail)
SETTER(stencil_zfail, sim_stencil_t, zfail)
SETTER(stencil_pass, sim_stencil_t, pass)
static void stencil_read(id o, SEL s, unsigned v) { (void)s; ((sim_stencil_t *)o)->read = v; }
static void stencil_write(id o, SEL s, unsigned v) { (void)s; ((sim_stencil_t *)o)->write = v; }

static void dsdesc_dealloc(id o)
{
   sim_dss_t *d = (sim_dss_t *)o;
   drop(d->front_desc); drop(d->back_desc);
}
static id dsdesc_new(id cls, SEL s)
{
   sim_dss_t *d = (sim_dss_t *)obj_new(K_DSDESC, sizeof(*d), dsdesc_dealloc);
   (void)cls; (void)s;
   d->compare = 7;
   return &d->o;
}
SETTER(dsdesc_compare, sim_dss_t, compare)
static void dsdesc_write(id o, SEL s, BOOL v) { (void)s; ((sim_dss_t *)o)->write = v != 0; }
OBJ_SETTER(dsdesc_front, sim_dss_t, front_desc, sim_stencil_t)
OBJ_SETTER(dsdesc_back, sim_dss_t, back_desc, sim_stencil_t)
static id device_new_dss(id dev, SEL s, id desc)
{
   sim_dss_t *d = (sim_dss_t *)obj_new(K_DSS, sizeof(*d), NULL);
   const sim_dss_t *from = (const sim_dss_t *)desc;
   (void)dev; (void)s;
   d->compare = from->compare;
   d->write   = from->write;
   if (d->compare > 7)
      mtlsim_error("depth comparison %u", d->compare);
   if (from->front_desc)
   {
      d->has_front = 1;
      d->front     = *from->front_desc;
   }
   if (from->back_desc)
   {
      d->has_back = 1;
      d->back     = *from->back_desc;
   }
   if ((d->has_front && (d->front.compare > 7 || d->front.fail > 7 || d->front.zfail > 7 || d->front.pass > 7))
         || (d->has_back && (d->back.compare > 7 || d->back.fail > 7 || d->back.zfail > 7 || d->back.pass > 7)))
      mtlsim_error("a stencil comparison or operation Metal has not got");
   return &d->o;
}

static id sampdesc_new(id cls, SEL s)
{
   sim_sampler_t *d = (sim_sampler_t *)obj_new(K_SAMPDESC, sizeof(sim_sampler_t), NULL);
   (void)cls; (void)s;
   d->aniso = 1;
   return &d->o;
}
SETTER(sampdesc_min, sim_sampler_t, min)
SETTER(sampdesc_mag, sim_sampler_t, mag)
SETTER(sampdesc_mip, sim_sampler_t, mip)
SETTER(sampdesc_s, sim_sampler_t, address[0])
SETTER(sampdesc_t, sim_sampler_t, address[1])
SETTER(sampdesc_r, sim_sampler_t, address[2])
SETTER(sampdesc_border, sim_sampler_t, border)
SETTER(sampdesc_aniso, sim_sampler_t, aniso)
static id device_new_sampler(id dev, SEL s, id desc)
{
   sim_sampler_t *d = (sim_sampler_t *)obj_new(K_SAMPLER, sizeof(*d), NULL);
   const sim_sampler_t *from = (const sim_sampler_t *)desc;
   int i;
   (void)dev; (void)s;
   d->min = from->min; d->mag = from->mag; d->mip = from->mip;
   d->border = from->border; d->aniso = from->aniso;
   memcpy(d->address, from->address, sizeof(d->address));
   if (d->min > 1 || d->mag > 1 || d->mip > 2 || d->aniso < 1 || d->aniso > 16 || d->border > 2)
      mtlsim_error("a sampler with a filter, an anisotropy or a border Metal has not got");
   for (i = 0; i < 3; i++)
   {
      if (d->address[i] != 0 && d->address[i] != 2 && d->address[i] != 4 && d->address[i] != 5)
         mtlsim_error("address mode %u is not one mtlsim has", d->address[i]);
      if (d->address[i] == 5 && sim_old())
         mtlsim_error("a border colour on a system that has none");
   }
   return &d->o;
}

static void passdesc_dealloc(id o)
{
   sim_passdesc_t *d = (sim_passdesc_t *)o;
   drop(d->color.tex); drop(d->depth.tex); drop(d->stencil.tex);
}
static id passdesc_make(id cls, SEL s)
{
   sim_passdesc_t *d = (sim_passdesc_t *)obj_new(K_PASSDESC, sizeof(*d), passdesc_dealloc);
   (void)cls; (void)s;
   part_init(&d->colors, &cls_pass_array);
   part_init(&d->color.o, &cls_att);
   part_init(&d->depth.o, &cls_att);
   part_init(&d->stencil.o, &cls_att);
   d->color.store = STORE_STORE;
   d->depth.kind = 1;
   d->depth.load = LOAD_CLEAR;
   d->depth.clear_depth = 1.0;
   d->stencil.kind = 2;
   d->stencil.load = LOAD_CLEAR;
   return autorelease(d);
}
static id passdesc_colors(id o, SEL s) { (void)s; return &((sim_passdesc_t *)o)->colors; }
static id passdesc_depth(id o, SEL s) { (void)s; return &((sim_passdesc_t *)o)->depth.o; }
static id passdesc_stencil(id o, SEL s) { (void)s; return &((sim_passdesc_t *)o)->stencil.o; }
static id pass_array_at(id o, SEL s, nsuint i)
{
   (void)s;
   return i ? NULL : &OWNER(sim_passdesc_t, colors, o)->color.o;
}
OBJ_SETTER(att_texture, sim_att_t, tex, sim_texture_t)
SETTER(att_load, sim_att_t, load)
SETTER(att_store, sim_att_t, store)
static void att_clear(id o, SEL s, mtl_color_t c) { (void)s; ((sim_att_t *)o)->clear = c; }
static void att_clear_depth(id o, SEL s, double d) { (void)s; ((sim_att_t *)o)->clear_depth = d; }
static void att_clear_stencil(id o, SEL s, unsigned v) { (void)s; ((sim_att_t *)o)->clear_stencil = v; }

/* --- pipeline states ---------------------------------------------------- */

static int attr_comps(unsigned format)
{
   switch (format)
   {
      case 9:  return 4;   /* uchar4 normalized */
      case 28: return 1;
      case 29: return 2;
      case 30: return 3;
      case 31: return 4;
      default: break;
   }
   return 0;
}

/* the pipeline states made by another thread than the program's first */
unsigned mtlsim_pipelines_elsewhere;
static pthread_t main_thread;
__attribute__((constructor)) static void main_thread_is(void) { main_thread = pthread_self(); }

static id device_new_pso(id dev, SEL s, id desc, id *error)
{
   sim_psodesc_t *d = (sim_psodesc_t *)desc;
   sim_pso_t *p;
   const mtlsim_function_t *vs = d->vs ? d->vs->f : NULL, *fs = d->fs ? d->fs->f : NULL;
   char why[200];
   unsigned i, j;
   int link[32];
   (void)dev; (void)s;
   if (!pthread_equal(pthread_self(), main_thread))
      __atomic_add_fetch(&mtlsim_pipelines_elsewhere, 1, __ATOMIC_SEQ_CST);
   why[0] = 0;
   if (!vs || vs->fragment || !fs || !fs->fragment)
      snprintf(why, sizeof(why), "a pipeline state needs a vertex and a fragment function");
   else if (!fmt_drawn(d->color.format))
      snprintf(why, sizeof(why), "colour format %u cannot be drawn into", d->color.format);
   else if ((d->depth_format && !fmt_depth(d->depth_format)) || d->depth_format != d->stencil_format)
      snprintf(why, sizeof(why), "depth format %u and stencil format %u: not one depth and stencil format",
            d->depth_format, d->stencil_format);
   else if (fs->num_args > 32)
      snprintf(why, sizeof(why), "more arguments than mtlsim takes");
   for (i = 0; !why[0] && i < vs->num_args; i++)
   {
      const mtlsim_arg_t *a = &vs->args[i];
      if (a->kind != MTLSIM_VERTEX_INPUT)
         continue;
      if (!d->layout || a->index >= MAX_ATTRS || !attr_comps(d->layout->attr[a->index].format))
         snprintf(why, sizeof(why), "%s reads attribute %d, which the vertex descriptor does not have",
               vs->name, a->index);
      else if (d->layout->attr[a->index].buffer >= MAX_BUFFERS
            || !d->layout->layout[d->layout->attr[a->index].buffer].stride)
         snprintf(why, sizeof(why), "attribute %d is in a buffer with no stride", a->index);
   }
   for (i = 0; !why[0] && i < fs->num_args; i++)
   {
      const mtlsim_arg_t *a = &fs->args[i];
      link[i] = -1;
      if (a->kind != MTLSIM_VARYING)
         continue;
      for (j = 0; j < vs->num_outs; j++)
         if (vs->outs[j].kind == MTLSIM_VARYING && !strcmp(vs->outs[j].name, a->name)
               && vs->outs[j].comps == a->comps)
            link[i] = (int)j;
      if (link[i] < 0)
         snprintf(why, sizeof(why), "%s reads %s, which %s does not write", fs->name, a->name, vs->name);
   }
   if (!why[0] && d->color.blend && (d->color.src_rgb > 10 || d->color.dst_rgb > 10 || d->color.src_a > 10
            || d->color.dst_a > 10 || d->color.op_rgb || d->color.op_a))
      snprintf(why, sizeof(why), "a blend mtlsim does not have");
   if (why[0])
   {
      if (error)
         *error = string_make(why);
      return NULL;
   }
   p = (sim_pso_t *)obj_new(K_PSO, sizeof(*p), NULL);
   p->vs = vs;
   p->fs = fs;
   p->color = d->color;
   p->depth_format   = d->depth_format;
   p->stencil_format = d->stencil_format;
   memcpy(p->link, link, sizeof(link));
   for (i = 0; i < fs->num_args; i++)
      if (fs->args[i].kind == MTLSIM_SAMPLER)
         p->samples = 1;
   for (i = 0; i < fs->num_outs; i++)
      if (fs->outs[i].kind == MTLSIM_DEPTH)
         p->depth_out = (int)i;
   /* air_native.py says it of a function that can discard */
   p->discards = (fs->fragment & 2) != 0;
   if (d->layout)
   {
      p->has_layout = 1;
      memcpy(p->attr, d->layout->attr, sizeof(p->attr));
      memcpy(p->layout, d->layout->layout, sizeof(p->layout));
   }
   return &p->o;
}

/* --- command buffers ---------------------------------------------------- */

static void cmd_hold(sim_cmd_t *c, void *o)
{
   if (!o)
      return;
   if (c->num_held == c->cap_held)
      c->held = (id *)realloc(c->held, sizeof(id) * (c->cap_held = c->cap_held * 2 + 64));
   c->held[c->num_held++] = keep(o);
}

static sim_op_t *cmd_op(sim_cmd_t *c, int kind)
{
   sim_op_t *op;
   if (c->num_ops == c->cap_ops)
      c->ops = (sim_op_t *)realloc(c->ops, sizeof(sim_op_t) * (c->cap_ops = c->cap_ops * 2 + 64));
   op = &c->ops[c->num_ops++];
   memset(op, 0, sizeof(*op));
   op->kind = kind;
   return op;
}

static void cmd_done(sim_cmd_t *c)
{
   unsigned i;
   for (i = 0; i < c->num_held; i++)
      drop(c->held[i]);
   free(c->held); free(c->ops);
   c->held = NULL; c->ops = NULL;
   c->num_held = c->num_ops = c->cap_held = c->cap_ops = 0;
}
static void cmd_dealloc(id o) { cmd_done((sim_cmd_t *)o); }

static id queue_command_buffer(id o, SEL s)
{
   sim_cmd_t *c = (sim_cmd_t *)obj_new(K_CMD, sizeof(*c), cmd_dealloc);
   (void)s;
   c->queue = (sim_queue_t *)o;
   return autorelease(c);
}
static id device_new_queue(id dev, SEL s)
{
   (void)dev; (void)s;
   return (id)obj_new(K_QUEUE, sizeof(sim_queue_t), NULL);
}

static sim_cmd_t *enc_begin(id cmd, const char *what)
{
   sim_cmd_t *c = (sim_cmd_t *)cmd;
   if (c->status)
      mtlsim_error("%s on a command buffer that was committed", what);
   if (c->encoding)
      mtlsim_error("%s while another encoder of the command buffer is open", what);
   c->encoding = 1;
   return c;
}
static int enc_open(sim_encoder_t *e, const char *what)
{
   if (e->ended)
      mtlsim_error("%s on an encoder that has ended", what);
   return !e->ended;
}
static void enc_end(id o, SEL s)
{
   sim_encoder_t *e = (sim_encoder_t *)o;
   (void)s;
   if (enc_open(e, "endEncoding"))
   {
      e->cmd->encoding = 0;
      if (e->o.kind == K_RENDER && e->color)
      {
         sim_op_t *op;
         if (e->depth && (e->depth_store == STORE_UNKNOWN || e->stencil_store == STORE_UNKNOWN))
         {
            mtlsim_error("a pass ended without saying whether its depth and stencil are kept");
            e->depth_store = e->stencil_store = STORE_STORE;
         }
         op = cmd_op(e->cmd, OP_PASS_END);
         op->depth = e->depth;
         op->depth_store = e->depth_store;
         op->stencil_store = e->stencil_store;
      }
   }
   e->ended = 1;
}
static void enc_dealloc(id o)
{
   if (!((sim_encoder_t *)o)->ended)
      mtlsim_error("an encoder let go of before endEncoding");
}

static id cmd_blit(id cmd, SEL s)
{
   sim_encoder_t *e = (sim_encoder_t *)obj_new(K_BLIT, sizeof(*e), enc_dealloc);
   (void)s;
   e->cmd = enc_begin(cmd, "blitCommandEncoder");
   return autorelease(e);
}

static int blit_texture_ok(const sim_texture_t *t, const char *what)
{
   if (!t)
      mtlsim_error("%s: no texture", what);
   else if (t->storage == STORAGE_MEMORYLESS)
      mtlsim_error("%s: a texture in tile memory", what);
   else
      return 1;
   return 0;
}

static void blit_buf_tex(id o, SEL s, id src, nsuint soff, nsuint pitch, nsuint image,
      mtl_size_t size, id dst, nsuint slice, nsuint level, mtl_origin_t at)
{
   sim_encoder_t *e = (sim_encoder_t *)o;
   sim_buffer_t *b = (sim_buffer_t *)src;
   sim_texture_t *t = (sim_texture_t *)dst;
   sim_op_t *op;
   unsigned lw, lh, unit_bytes, cols, rows;
   (void)s;
   if (!enc_open(e, "a copy") || !blit_texture_ok(t, "a copy to a texture"))
      return;
   if (fmt_depth(t->format))
   {
      mtlsim_error("a copy from a buffer to a depth texture: mtlsim has none");
      return;
   }
   if (!b || slice >= t->faces || level >= t->levels)
   {
      mtlsim_error("a copy to a texture: no buffer, or slice %lu or level %lu it has not got", slice, level);
      return;
   }
   lw = level_dim(t->w, (unsigned)level);
   lh = level_dim(t->h, (unsigned)level);
   if (at.z || size.depth != 1 || !size.width || !size.height
         || at.x + size.width > lw || at.y + size.height > lh)
   {
      mtlsim_error("a copy to a texture outside it: %lux%lu at %lu,%lu of %ux%u", size.width,
            size.height, at.x, at.y, lw, lh);
      return;
   }
   unit_bytes = fmt_bytes(t->format);
   cols = (unsigned)size.width;
   rows = (unsigned)size.height;
   if (fmt_block(t->format))
   {
      /* whole blocks, but for the level's own last ones */
      if ((at.x & 3) || (at.y & 3) || ((size.width & 3) && at.x + size.width != lw)
            || ((size.height & 3) && at.y + size.height != lh))
      {
         mtlsim_error("a copy to a block compressed texture that is not of whole blocks");
         return;
      }
      cols = (cols + 3) / 4;
      rows = (rows + 3) / 4;
   }
   if (pitch < (nsuint)cols * unit_bytes || pitch % unit_bytes || image < pitch * rows || soff % unit_bytes
         || soff + pitch * (rows - 1) + (nsuint)cols * unit_bytes > b->length)
   {
      mtlsim_error("a copy to a texture from outside its buffer, or at an offset or a pitch that does not fit");
      return;
   }
   op = cmd_op(e->cmd, OP_BUF_TEX);
   op->sbuf = b; op->dtex = t; op->soff = soff; op->pitch = pitch;
   op->dlevel = (unsigned)level; op->dface = (unsigned)slice;
   op->x = (unsigned)at.x; op->y = (unsigned)at.y; op->w = (unsigned)size.width; op->h = (unsigned)size.height;
   cmd_hold(e->cmd, b); cmd_hold(e->cmd, t);
}

static void blit_tex_tex(id o, SEL s, id src, nsuint sslice, nsuint slevel, mtl_origin_t from,
      mtl_size_t size, id dst, nsuint dslice, nsuint dlevel, mtl_origin_t at)
{
   sim_encoder_t *e = (sim_encoder_t *)o;
   sim_texture_t *a = (sim_texture_t *)src, *b = (sim_texture_t *)dst;
   sim_op_t *op;
   (void)s;
   if (!enc_open(e, "a copy") || !blit_texture_ok(a, "a copy from a texture")
         || !blit_texture_ok(b, "a copy to a texture"))
      return;
   if (a->format != b->format)
   {
      mtlsim_error("a copy between textures of formats %u and %u", a->format, b->format);
      return;
   }
   if (a == b || sslice >= a->faces || slevel >= a->levels || dslice >= b->faces || dlevel >= b->levels
         || size.depth != 1 || !size.width || !size.height || fmt_block(a->format)
         || from.x + size.width > level_dim(a->w, (unsigned)slevel)
         || from.y + size.height > level_dim(a->h, (unsigned)slevel)
         || at.x + size.width > level_dim(b->w, (unsigned)dlevel)
         || at.y + size.height > level_dim(b->h, (unsigned)dlevel))
   {
      mtlsim_error("a copy between textures outside them, or of a texture to itself");
      return;
   }
   op = cmd_op(e->cmd, OP_TEX_TEX);
   op->stex = a; op->dtex = b;
   op->slevel = (unsigned)slevel; op->sface = (unsigned)sslice;
   op->dlevel = (unsigned)dlevel; op->dface = (unsigned)dslice;
   op->sx = (unsigned)from.x; op->sy = (unsigned)from.y;
   op->x = (unsigned)at.x; op->y = (unsigned)at.y; op->w = (unsigned)size.width; op->h = (unsigned)size.height;
   cmd_hold(e->cmd, a); cmd_hold(e->cmd, b);
}

static void blit_tex_buf(id o, SEL s, id src, nsuint slice, nsuint level, mtl_origin_t from,
      mtl_size_t size, id dst, nsuint doff, nsuint pitch, nsuint image)
{
   sim_encoder_t *e = (sim_encoder_t *)o;
   sim_texture_t *t = (sim_texture_t *)src;
   sim_buffer_t *b = (sim_buffer_t *)dst;
   sim_op_t *op;
   (void)s; (void)image;
   if (!enc_open(e, "a copy") || !blit_texture_ok(t, "a copy from a texture"))
      return;
   if (!b || slice || level || fmt_depth(t->format) || fmt_block(t->format) || !size.width || !size.height
         || from.x + size.width > t->w || from.y + size.height > t->h
         || pitch < size.width * fmt_bytes(t->format) || doff + pitch * size.height > b->length)
   {
      mtlsim_error("a copy from a texture outside it or its buffer");
      return;
   }
   op = cmd_op(e->cmd, OP_TEX_BUF);
   op->stex = t; op->dbuf = b; op->doff = doff; op->pitch = pitch;
   op->sx = (unsigned)from.x; op->sy = (unsigned)from.y; op->w = (unsigned)size.width; op->h = (unsigned)size.height;
   cmd_hold(e->cmd, t); cmd_hold(e->cmd, b);
}

/* --- the render encoder ------------------------------------------------- */

static id cmd_render(id cmd, SEL s, id desc)
{
   sim_passdesc_t *d = (sim_passdesc_t *)desc;
   sim_encoder_t *e = (sim_encoder_t *)obj_new(K_RENDER, sizeof(*e), enc_dealloc);
   sim_op_t *op;
   int ok = 1;
   (void)s;
   e->cmd = enc_begin(cmd, "renderCommandEncoderWithDescriptor:");
   autorelease(e);
   if (!d || !d->color.tex)
   {
      mtlsim_error("a pass with no colour attachment");
      ok = 0;
   }
   else
   {
      const sim_texture_t *c = d->color.tex, *z = d->depth.tex;
      if (!(c->usage & USAGE_TARGET) || !fmt_drawn(c->format))
         mtlsim_error("a pass into a texture that was not made to be drawn into"), ok = 0;
      if (d->color.load > 2 || d->color.store != STORE_STORE)
         mtlsim_error("a pass that does not say what to load of its colour, or does not store it"), ok = 0;
      if (d->stencil.tex != z)
         mtlsim_error("a pass whose depth and stencil are not one texture"), ok = 0;
      if (z && (!(z->usage & USAGE_TARGET) || !fmt_depth(z->format) || z->w != c->w || z->h != c->h))
         mtlsim_error("a pass whose depth is not a depth texture of the colour's size"), ok = 0;
      if (z && (d->depth.load > 2 || d->stencil.load > 2))
         mtlsim_error("a pass that does not say what to load of its depth"), ok = 0;
      if (z && ((d->depth.store != STORE_STORE && d->depth.store != STORE_DONT_CARE && d->depth.store != STORE_UNKNOWN)
               || (d->stencil.store != STORE_STORE && d->stencil.store != STORE_DONT_CARE
                  && d->stencil.store != STORE_UNKNOWN)))
         mtlsim_error("a pass with a store action for its depth that Metal has not got"), ok = 0;
      if (z && (d->depth.store == STORE_UNKNOWN || d->stencil.store == STORE_UNKNOWN) && sim_old())
         mtlsim_error("a store action left for the end of the pass, on a system that has none"), ok = 0;
   }
   if (!ok)
      return &e->o;
   e->color = d->color.tex;
   e->depth = d->depth.tex;
   e->depth_store   = d->depth.store;
   e->stencil_store = d->stencil.store;
   e->depth_late    = d->depth.store == STORE_UNKNOWN;
   e->stencil_late  = d->stencil.store == STORE_UNKNOWN;
   e->st.vp.width  = e->color->w;
   e->st.vp.height = e->color->h;
   e->st.vp.zfar   = 1.0;
   e->st.scissor.width  = e->color->w;
   e->st.scissor.height = e->color->h;
   op = cmd_op(e->cmd, OP_PASS);
   op->color = e->color; op->depth = e->depth;
   op->color_load = d->color.load; op->depth_load = d->depth.load; op->stencil_load = d->stencil.load;
   op->clear = d->color.clear; op->clear_depth = d->depth.clear_depth;
   op->clear_stencil = d->stencil.clear_stencil;
   cmd_hold(e->cmd, e->color); cmd_hold(e->cmd, e->depth);
   return &e->o;
}

/* what a pass left open when it began is said before it ends, as often
 * as the caller likes */
static void render_store(sim_encoder_t *e, unsigned late, unsigned *which, nsuint v, const char *what)
{
   if (!enc_open(e, what) || !e->color)
      return;
   if (!e->depth)
      mtlsim_error("%s: the pass has no depth", what);
   else if (!late)
      mtlsim_error("%s: the pass said what it stores when it began", what);
   else if (v != STORE_STORE && v != STORE_DONT_CARE)
      mtlsim_error("%s: store action %lu", what, v);
   else
      *which = (unsigned)v;
}
static void render_depth_store(id o, SEL s, nsuint v)
{
   sim_encoder_t *e = (sim_encoder_t *)o;
   (void)s;
   render_store(e, e->depth_late, &e->depth_store, v, "setDepthStoreAction:");
}
static void render_stencil_store(id o, SEL s, nsuint v)
{
   sim_encoder_t *e = (sim_encoder_t *)o;
   (void)s;
   render_store(e, e->stencil_late, &e->stencil_store, v, "setStencilStoreAction:");
}

static void render_pso(id o, SEL s, id v)
{
   sim_encoder_t *e = (sim_encoder_t *)o;
   sim_pso_t *p = (sim_pso_t *)v;
   (void)s;
   if (!enc_open(e, "setRenderPipelineState:") || !e->color)
      return;
   if (!p)
      mtlsim_error("no pipeline state");
   else if (p->color.format != e->color->format)
      mtlsim_error("a pipeline state for colour format %u in a pass into %u", p->color.format, e->color->format);
   else if (p->depth_format != (e->depth ? e->depth->format : 0))
      mtlsim_error("a pipeline state for depth format %u in a pass with %u", p->depth_format,
            e->depth ? e->depth->format : 0);
   else
      e->st.pso = p;
}
static void render_dss(id o, SEL s, id v) { (void)s; ((sim_encoder_t *)o)->st.dss = (sim_dss_t *)v; }
static void render_viewport(id o, SEL s, mtl_viewport_t vp)
{
   sim_encoder_t *e = (sim_encoder_t *)o;
   (void)s;
   if (!e->color)
      return;
   if (!(vp.width > 0.0) || !(vp.height > 0.0) || vp.znear < 0.0 || vp.znear > 1.0
         || vp.zfar < 0.0 || vp.zfar > 1.0)
      mtlsim_error("a viewport of no size, or with a depth outside 0 to 1: %gx%g, %g to %g",
            vp.width, vp.height, vp.znear, vp.zfar);
   e->st.vp = vp;
}
static void render_scissor(id o, SEL s, mtl_rect_t r)
{
   sim_encoder_t *e = (sim_encoder_t *)o;
   (void)s;
   if (!e->color)
      return;
   if (!r.width || !r.height || r.x + r.width > e->color->w || r.y + r.height > e->color->h)
   {
      mtlsim_error("a scissor that is empty or outside what is drawn into: %lux%lu at %lu,%lu of %ux%u",
            r.width, r.height, r.x, r.y, e->color->w, e->color->h);
      return;
   }
   e->st.scissor = r;
}
static void render_cull(id o, SEL s, nsuint v)
{
   (void)s;
   if (v > 2)
      mtlsim_error("cull mode %lu", v);
   ((sim_encoder_t *)o)->st.cull = (unsigned)v;
}
static void render_winding(id o, SEL s, nsuint v) { (void)s; ((sim_encoder_t *)o)->st.winding = (unsigned)v; }
static void render_fill(id o, SEL s, nsuint v) { (void)s; ((sim_encoder_t *)o)->st.fill = (unsigned)v; }
static void render_bias(id o, SEL s, float bias, float slope, float clamp)
{
   sim_encoder_t *e = (sim_encoder_t *)o;
   (void)s;
   e->st.bias = bias; e->st.slope = slope; e->st.clamp = clamp;
}
static void render_stencil_ref(id o, SEL s, unsigned v) { (void)s; ((sim_encoder_t *)o)->st.stencil_ref = v; }

static void render_vbuf(id o, SEL s, id b, nsuint off, nsuint i)
{
   sim_encoder_t *e = (sim_encoder_t *)o;
   (void)s;
   if (i >= MAX_BUFFERS || !b || off >= ((sim_buffer_t *)b)->length)
   {
      mtlsim_error("setVertexBuffer: nothing, or past its end, or index %lu", i);
      return;
   }
   e->st.vbuf[i] = (sim_buffer_t *)b;
   e->st.voff[i] = off;
}
static void render_voff(id o, SEL s, nsuint off, nsuint i)
{
   sim_encoder_t *e = (sim_encoder_t *)o;
   (void)s;
   if (i >= MAX_BUFFERS || !e->st.vbuf[i] || off >= e->st.vbuf[i]->length)
      mtlsim_error("setVertexBufferOffset: with no buffer there, or past its end");
   else
      e->st.voff[i] = off;
}
static void render_fbuf(id o, SEL s, id b, nsuint off, nsuint i)
{
   sim_encoder_t *e = (sim_encoder_t *)o;
   (void)s;
   if (i >= MAX_BUFFERS || !b || off >= ((sim_buffer_t *)b)->length)
   {
      mtlsim_error("setFragmentBuffer: nothing, or past its end, or index %lu", i);
      return;
   }
   e->st.fbuf[i] = (sim_buffer_t *)b;
   e->st.foff[i] = off;
}
static void render_foff(id o, SEL s, nsuint off, nsuint i)
{
   sim_encoder_t *e = (sim_encoder_t *)o;
   (void)s;
   if (i >= MAX_BUFFERS || !e->st.fbuf[i] || off >= e->st.fbuf[i]->length)
      mtlsim_error("setFragmentBufferOffset: with no buffer there, or past its end");
   else
      e->st.foff[i] = off;
}
static void render_ftex(id o, SEL s, id t, nsuint i)
{
   (void)s;
   if (i < MAX_TEXTURES)
      ((sim_encoder_t *)o)->st.ftex[i] = (sim_texture_t *)t;
   else
      mtlsim_error("setFragmentTexture: index %lu", i);
}
static void render_fsamp(id o, SEL s, id t, nsuint i)
{
   (void)s;
   if (i < MAX_TEXTURES)
      ((sim_encoder_t *)o)->st.fsamp[i] = (sim_sampler_t *)t;
   else
      mtlsim_error("setFragmentSamplerState: index %lu", i);
}

/* what the functions of the draw's pipeline state read is there */
static int draw_ok(sim_encoder_t *e)
{
   const sim_state_t *st = &e->st;
   const mtlsim_function_t *fn[2];
   unsigned i, k;
   if (!e->color)
      return 0;
   if (!st->pso)
   {
      mtlsim_error("a draw with no pipeline state");
      return 0;
   }
   if (st->pso->color.format != e->color->format
         || st->pso->depth_format != (e->depth ? e->depth->format : 0))
   {
      mtlsim_error("a draw with a pipeline state that is not for this pass's formats");
      return 0;
   }
   if (e->depth && !st->dss)
   {
      mtlsim_error("a draw into a pass with depth and no depth state set");
      return 0;
   }
   if (!e->depth && st->dss && (st->dss->compare != 7 || st->dss->write || st->dss->has_front || st->dss->has_back))
   {
      mtlsim_error("a draw that tests or writes depth or stencil in a pass that has none");
      return 0;
   }
   fn[0] = st->pso->vs;
   fn[1] = st->pso->fs;
   for (k = 0; k < 2; k++)
      for (i = 0; i < fn[k]->num_args; i++)
      {
         const mtlsim_arg_t *a = &fn[k]->args[i];
         if (a->kind == MTLSIM_BUFFER)
         {
            const sim_buffer_t *b = a->index < MAX_BUFFERS ? (k ? st->fbuf[a->index] : st->vbuf[a->index]) : NULL;
            nsuint off = a->index < MAX_BUFFERS ? (k ? st->foff[a->index] : st->voff[a->index]) : 0;
            if (!b || off + a->size > b->length)
            {
               mtlsim_error("%s reads %u bytes of buffer %d: %s", fn[k]->name, a->size, a->index,
                     b ? "there are fewer from its offset" : "none is set");
               return 0;
            }
            if (off & 15)
            {
               mtlsim_error("%s: buffer %d at an offset that is no multiple of 16", fn[k]->name, a->index);
               return 0;
            }
         }
         else if (a->kind == MTLSIM_TEXTURE)
         {
            const sim_texture_t *t = a->index < MAX_TEXTURES ? st->ftex[a->index] : NULL;
            if (!t || !(t->usage & USAGE_READ) || t == e->color || t == e->depth
                  || (t->type == TYPE_CUBE) != (a->comps == 3))
            {
               mtlsim_error("%s reads texture %d: %s", fn[k]->name, a->index, !t ? "none is set"
                     : t == e->color || t == e->depth ? "it is what the pass draws into"
                     : !(t->usage & USAGE_READ) ? "it was not made to be read"
                     : "it is a cube where a 2D texture is read, or the other way round");
               return 0;
            }
         }
         else if (a->kind == MTLSIM_SAMPLER)
         {
            const sim_sampler_t *sm = a->index < MAX_TEXTURES ? st->fsamp[a->index] : NULL;
            const sim_texture_t *t = a->index < MAX_TEXTURES ? st->ftex[a->index] : NULL;
            if (!sm)
            {
               mtlsim_error("%s reads sampler %d: none is set", fn[k]->name, a->index);
               return 0;
            }
            if (t && fmt_depth(t->format) && (sm->min || sm->mag))
            {
               mtlsim_error("%s: a depth texture is filtered, which not every GPU does", fn[k]->name);
               return 0;
            }
         }
         else if (a->kind == MTLSIM_VERTEX_INPUT && !st->vbuf[st->pso->attr[a->index].buffer])
         {
            mtlsim_error("%s reads attribute %d: its buffer is not set", fn[k]->name, a->index);
            return 0;
         }
      }
   return 1;
}

static void draw_record(sim_encoder_t *e, int indexed, int shorts, nsuint count, nsuint first,
      sim_buffer_t *ib, nsuint ioff)
{
   sim_op_t *op = cmd_op(e->cmd, OP_DRAW);
   unsigned i;
   op->st = e->st;
   op->indexed = indexed; op->shorts = shorts; op->count = count; op->first = first;
   op->ibuf = ib; op->ioff = ioff;
   op->color = e->color; op->depth = e->depth;
   cmd_hold(e->cmd, op->st.pso); cmd_hold(e->cmd, op->st.dss); cmd_hold(e->cmd, ib);
   for (i = 0; i < MAX_BUFFERS; i++)
   {
      cmd_hold(e->cmd, op->st.vbuf[i]);
      cmd_hold(e->cmd, op->st.fbuf[i]);
   }
   for (i = 0; i < MAX_TEXTURES; i++)
   {
      cmd_hold(e->cmd, op->st.ftex[i]);
      cmd_hold(e->cmd, op->st.fsamp[i]);
   }
}

static void render_draw_indexed(id o, SEL s, nsuint prim, nsuint count, nsuint type, id ib, nsuint ioff)
{
   sim_encoder_t *e = (sim_encoder_t *)o;
   sim_buffer_t *b = (sim_buffer_t *)ib;
   const nsuint size = type ? 4 : 2;
   (void)s;
   if (!enc_open(e, "a draw") || !draw_ok(e))
      return;
   if (prim != 3 || type > 1)
   {
      mtlsim_error("mtlsim draws triangles with 16-bit or 32-bit indices");
      return;
   }
   if (!count || count % 3 || !b || (ioff & (size - 1)) || ioff + count * size > b->length)
   {
      mtlsim_error("a draw of %lu indices from %lu: not whole triangles, or outside the index buffer", count, ioff);
      return;
   }
   draw_record(e, 1, type == 0, count, 0, b, ioff);
}
static void render_draw(id o, SEL s, nsuint prim, nsuint first, nsuint count)
{
   sim_encoder_t *e = (sim_encoder_t *)o;
   (void)s;
   if (!enc_open(e, "a draw") || !draw_ok(e))
      return;
   if (prim != 3 || !count || count % 3)
   {
      mtlsim_error("mtlsim draws whole triangles");
      return;
   }
   draw_record(e, 0, 0, count, first, NULL, 0);
}

/* --- textures, as a fragment reads them --------------------------------- */

static __thread int discarded;
void mtlsim_discard(void) { discarded = 1; }

/* What a fragment function's samples go by.  A level of detail comes from
 * how far apart a sample's coordinates are in the fragments next to it:
 * the four of a two by two block are run once to see where each sample
 * of theirs looks (mode 1), and those that are drawn again with that
 * known (mode 2).  A sample is told by its turn among the function's. */
#define MAX_CALLS 24
static __thread struct
{
   int mode, pixel;
   unsigned call;
   unsigned calls[4];
   float coord[4][MAX_CALLS][3];
} quad;

static void texel(const sim_texture_t *t, unsigned level, unsigned face, int x, int y, float *c)
{
   const unsigned lw = level_dim(t->w, level);
   if (fmt_depth(t->format))
   {
      c[0] = t->px[0][0][(size_t)y * t->w + (unsigned)x];
      c[1] = c[2] = 0.0f;
      c[3] = 1.0f;
   }
   else
      memcpy(c, t->px[level][face] + ((size_t)y * lw + (unsigned)x) * 4, 16);
}

void mtlsim_read(const void *texture, int x, int y, int level, float *out)
{
   const sim_texture_t *t = (const sim_texture_t *)texture;
   if (level < 0 || (unsigned)level >= t->levels || x < 0 || y < 0
         || (unsigned)x >= level_dim(t->w, (unsigned)level) || (unsigned)y >= level_dim(t->h, (unsigned)level))
      out[0] = out[1] = out[2] = out[3] = 0.0f;
   else
      texel(t, (unsigned)level, 0, x, y, out);
}

/* a texel by its place along one axis: 0 when it is the border's */
static int address(int v, int n, unsigned mode, int *border)
{
   if (mode == 2)
   {
      v %= n;
      return v < 0 ? v + n : v;
   }
   if (mode == 0)
      return v < 0 ? 0 : v >= n ? n - 1 : v;
   if (v < 0 || v >= n)
      *border = 1;
   return v < 0 ? 0 : v >= n ? n - 1 : v;
}

static unsigned cube_face(float x, float y, float z, float *u, float *v, unsigned forced, int force);

static void fetch(const sim_texture_t *t, const sim_sampler_t *sm, unsigned level, unsigned face,
      int x, int y, float *c)
{
   const int lw = (int)level_dim(t->w, level), lh = (int)level_dim(t->h, level);
   int border = 0;
   if (t->type == TYPE_CUBE)
   {
      /* a cube has no edges: a texel past a face's is the one there on
       * the face beside it */
      if (x < 0 || y < 0 || x >= lw || y >= lh)
      {
         const float sc = 2.0f * ((float)x + 0.5f) / (float)lw - 1.0f;
         const float tc = 2.0f * ((float)y + 0.5f) / (float)lh - 1.0f;
         float dx, dy, dz, u, v;
         switch (face)
         {
            case 0:  dx =  1.0f; dy = -tc;   dz = -sc;   break;
            case 1:  dx = -1.0f; dy = -tc;   dz =  sc;   break;
            case 2:  dx =  sc;   dy =  1.0f; dz =  tc;   break;
            case 3:  dx =  sc;   dy = -1.0f; dz = -tc;   break;
            case 4:  dx =  sc;   dy = -tc;   dz =  1.0f; break;
            default: dx = -sc;   dy = -tc;   dz = -1.0f; break;
         }
         face = cube_face(dx, dy, dz, &u, &v, 0, 0);
         x = (int)floorf(u * (float)lw);
         y = (int)floorf(v * (float)lh);
      }
      x = x < 0 ? 0 : x >= lw ? lw - 1 : x;
      y = y < 0 ? 0 : y >= lh ? lh - 1 : y;
      texel(t, level, face, x, y, c);
      return;
   }
   x = address(x, lw, sm->address[0], &border);
   y = address(y, lh, sm->address[1], &border);
   if (border)
   {
      const unsigned ms = sm->address[0], mt = sm->address[1];
      /* clamp to zero: no alpha where the texture has an alpha channel,
       * opaque black where it has none; or the border colour that was set */
      c[0] = c[1] = c[2] = 0.0f;
      if (ms == 5 || mt == 5)
         c[3] = sm->border == 0 ? 0.0f : 1.0f;
      else
         c[3] = t->format == FMT_RG32F || fmt_depth(t->format) ? 1.0f : 0.0f;
      if ((ms == 5 || mt == 5) && sm->border == 2)
         c[0] = c[1] = c[2] = 1.0f;
      return;
   }
   texel(t, level, face, x, y, c);
}

static void sample_level(const sim_texture_t *t, const sim_sampler_t *sm, unsigned level, unsigned face,
      float u, float v, int linear, float *out)
{
   float x = u * (float)level_dim(t->w, level), y = v * (float)level_dim(t->h, level);
   if (!(x == x) || !(y == y) || fabsf(x) > 1e9f || fabsf(y) > 1e9f)
      x = y = 0.0f;
   if (!linear)
      fetch(t, sm, level, face, (int)floorf(x), (int)floorf(y), out);
   else
   {
      float fx = x - 0.5f, fy = y - 0.5f, c[4][4];
      int x0 = (int)floorf(fx), y0 = (int)floorf(fy), i;
      float ax = fx - (float)x0, ay = fy - (float)y0;
      fetch(t, sm, level, face, x0, y0, c[0]);
      fetch(t, sm, level, face, x0 + 1, y0, c[1]);
      fetch(t, sm, level, face, x0, y0 + 1, c[2]);
      fetch(t, sm, level, face, x0 + 1, y0 + 1, c[3]);
      for (i = 0; i < 4; i++)
         out[i] = (c[0][i] * (1.0f - ax) + c[1][i] * ax) * (1.0f - ay)
                + (c[2][i] * (1.0f - ax) + c[3][i] * ax) * ay;
   }
}

/* a level of detail, to the texels of one or two levels */
static void sample_lod(const sim_texture_t *t, const sim_sampler_t *sm, unsigned face,
      float u, float v, float lambda, float *out)
{
   const int linear = (lambda <= 0.0f ? sm->mag : sm->min) == 1;
   const float most = (float)(t->levels - 1);
   if (!(lambda == lambda))
      lambda = 0.0f;
   if (sm->mip == 0 || t->levels == 1 || lambda <= 0.0f)
      sample_level(t, sm, 0, face, u, v, linear, out);
   else if (sm->mip == 1)
   {
      float l = floorf(lambda + 0.5f);
      sample_level(t, sm, (unsigned)(l > most ? most : l), face, u, v, linear, out);
   }
   else
   {
      float l = lambda > most ? most : lambda, a[4], b[4];
      unsigned l0 = (unsigned)floorf(l);
      float f = l - (float)l0;
      int i;
      sample_level(t, sm, l0, face, u, v, linear, a);
      if (f <= 0.0f || l0 + 1 >= t->levels)
         memcpy(out, a, 16);
      else
      {
         sample_level(t, sm, l0 + 1, face, u, v, linear, b);
         for (i = 0; i < 4; i++)
            out[i] = a[i] + (b[i] - a[i]) * f;
      }
   }
}

/* where a sample's coordinates are in the fragments beside and below
 * this one, or 0: the function took another way there */
static int neighbours(unsigned call, const float **here, const float **beside, const float **below)
{
   const int p = quad.pixel;
   if (quad.mode != 2 || call >= MAX_CALLS || call >= quad.calls[0] || call >= quad.calls[1]
         || call >= quad.calls[2] || call >= quad.calls[3])
      return 0;
   *here   = quad.coord[p][call];
   *beside = quad.coord[p ^ 1][call];
   *below  = quad.coord[p ^ 2][call];
   return 1;
}

void mtlsim_sample(const void *texture, const void *sampler, float u, float v,
      int level, float lod, float *out)
{
   const sim_texture_t *t = (const sim_texture_t *)texture;
   const sim_sampler_t *sm = (const sim_sampler_t *)sampler;
   const float *here, *beside, *below;
   float lambda = lod;
   if (!level)
   {
      const unsigned call = quad.call++;
      if (quad.mode == 1 && call < MAX_CALLS)
      {
         quad.coord[quad.pixel][call][0] = u;
         quad.coord[quad.pixel][call][1] = v;
      }
      if (neighbours(call, &here, &beside, &below))
      {
         const float w = (float)t->w, h = (float)t->h;
         const float ax = (beside[0] - here[0]) * w, ay = (beside[1] - here[1]) * h;
         const float bx = (below[0] - here[0]) * w, by = (below[1] - here[1]) * h;
         const float rho = fmaxf(sqrtf(ax * ax + ay * ay), sqrtf(bx * bx + by * by));
         lambda = (rho > 0.0f ? log2f(rho) : -100.0f) + lod;
      }
   }
   sample_lod(t, sm, 0, u, v, lambda, out);
}

/* a direction as a face of the cube and a place on it */
static unsigned cube_face(float x, float y, float z, float *u, float *v, unsigned forced, int force)
{
   const float ax = fabsf(x), ay = fabsf(y), az = fabsf(z);
   unsigned face;
   float sc, tc, ma;
   if (force)
      face = forced;
   else if (ax >= ay && ax >= az)
      face = x >= 0.0f ? 0 : 1;
   else if (ay >= az)
      face = y >= 0.0f ? 2 : 3;
   else
      face = z >= 0.0f ? 4 : 5;
   switch (face)
   {
      case 0:  sc = -z; tc = -y; ma = ax; break;
      case 1:  sc =  z; tc = -y; ma = ax; break;
      case 2:  sc =  x; tc =  z; ma = ay; break;
      case 3:  sc =  x; tc = -z; ma = ay; break;
      case 4:  sc =  x; tc = -y; ma = az; break;
      default: sc = -x; tc = -y; ma = az; break;
   }
   if (!(ma > 0.0f))
      ma = 1.0f;
   *u = 0.5f * (sc / ma + 1.0f);
   *v = 0.5f * (tc / ma + 1.0f);
   return face;
}

void mtlsim_sample_cube(const void *texture, const void *sampler, float x, float y, float z,
      int level, float lod, float *out)
{
   const sim_texture_t *t = (const sim_texture_t *)texture;
   const sim_sampler_t *sm = (const sim_sampler_t *)sampler;
   const float *here, *beside, *below;
   float u, v, lambda = lod;
   const unsigned face = cube_face(x, y, z, &u, &v, 0, 0);
   if (!level)
   {
      const unsigned call = quad.call++;
      if (quad.mode == 1 && call < MAX_CALLS)
      {
         quad.coord[quad.pixel][call][0] = x;
         quad.coord[quad.pixel][call][1] = y;
         quad.coord[quad.pixel][call][2] = z;
      }
      if (neighbours(call, &here, &beside, &below))
      {
         /* the neighbours, on this fragment's face */
         float u1, v1, u2, v2, w = (float)t->w, ax, ay, bx, by, rho;
         cube_face(beside[0], beside[1], beside[2], &u1, &v1, face, 1);
         cube_face(below[0], below[1], below[2], &u2, &v2, face, 1);
         ax = (u1 - u) * w; ay = (v1 - v) * w;
         bx = (u2 - u) * w; by = (v2 - v) * w;
         /* Which level a cube is read from is a sum each implementation
          * does its own way.  This is lavapipe's, near enough: how far
          * the direction moves from pixel to pixel, over its longest
          * axis.  The way of the books - how far the place on the face
          * moves - is in ax to by, and was further from it. */
         {
            const float ma = fmaxf(fabsf(x), fmaxf(fabsf(y), fabsf(z)));
            const float dx0 = beside[0] - x, dx1 = beside[1] - y, dx2 = beside[2] - z;
            const float dy0 = below[0] - x, dy1 = below[1] - y, dy2 = below[2] - z;
            (void)ax; (void)ay; (void)bx; (void)by;
            rho = 0.5f * w * fmaxf(sqrtf(dx0 * dx0 + dx1 * dx1 + dx2 * dx2),
                  sqrtf(dy0 * dy0 + dy1 * dy1 + dy2 * dy2)) / (ma > 0.0f ? ma : 1.0f);
         }
         lambda = (rho > 0.0f ? log2f(rho) : -100.0f) + lod;
      }
   }
   sample_lod(t, sm, face, u, v, lambda, out);
}

/* --- drawing ------------------------------------------------------------ */

#define MAX_OUTS 12
typedef struct { float v[MAX_OUTS][4]; } sim_vertex_t;    /* a vertex function's results, the position first */

static float blend_factor(unsigned f, const float *src, const float *dst, int c)
{
   switch (f)
   {
      case 0:  return 0.0f;
      case 1:  return 1.0f;
      case 2:  return src[c];
      case 3:  return 1.0f - src[c];
      case 4:  return src[3];
      case 5:  return 1.0f - src[3];
      case 6:  return dst[c];
      case 7:  return 1.0f - dst[c];
      case 8:  return dst[3];
      case 9:  return 1.0f - dst[3];
      case 10: return c == 3 ? 1.0f : fminf(src[3], 1.0f - dst[3]);
      default: break;
   }
   return 1.0f;
}

static int compare(unsigned func, double a, double b)
{
   switch (func)
   {
      case 0:  return 0;
      case 1:  return a < b;
      case 2:  return a == b;
      case 3:  return a <= b;
      case 4:  return a > b;
      case 5:  return a != b;
      case 6:  return a >= b;
      default: break;
   }
   return 1;
}

static unsigned stencil_op(unsigned op, unsigned old, unsigned ref)
{
   switch (op)
   {
      case 1:  return 0;
      case 2:  return ref & 255;
      case 3:  return old < 255 ? old + 1 : 255;
      case 4:  return old > 0 ? old - 1 : 0;
      case 5:  return ~old & 255;
      case 6:  return (old + 1) & 255;
      case 7:  return (old - 1) & 255;
      default: break;
   }
   return old;
}

static void run_vertex(const sim_op_t *op, unsigned index, sim_vertex_t *out)
{
   const sim_pso_t *p = op->st.pso;
   const mtlsim_function_t *f = p->vs;
   float in[16][4], res[MAX_OUTS][4];
   void *ptr[8];
   unsigned i, nin = 0, nptr = 0, k = 0;

   for (i = 0; i < f->num_args; i++)
   {
      const mtlsim_arg_t *a = &f->args[i];
      if (a->kind == MTLSIM_VERTEX_INPUT)
      {
         const sim_attr_t *at = &p->attr[a->index];
         const sim_buffer_t *b = op->st.vbuf[at->buffer];
         nsuint where = op->st.voff[at->buffer] + (nsuint)p->layout[at->buffer].stride * index + at->offset;
         int comps = attr_comps(at->format), c;
         float *v = in[nin++];
         v[0] = v[1] = v[2] = 0.0f; v[3] = 1.0f;
         if (where + (at->format == 9 ? 4u : 4u * (unsigned)comps) > b->length)
         {
            mtlsim_error("vertex %u is past the end of its buffer", index);
            continue;
         }
         if (at->format == 9)
            for (c = 0; c < 4; c++)
               v[c] = b->bytes[where + (unsigned)c] * (1.0f / 255.0f);
         else
            memcpy(v, b->bytes + where, 4u * (unsigned)comps);
      }
      else if (a->kind == MTLSIM_VERTEX_ID)
         memcpy(in[nin++], &index, 4);
      else if (a->kind == MTLSIM_BUFFER)
         ptr[nptr++] = op->st.vbuf[a->index]->bytes + op->st.voff[a->index];
   }
   memset(res, 0, sizeof(res));
   f->run(&in[0][0], ptr, &res[0][0]);
   /* the position first, whatever its place */
   for (i = 0; i < f->num_outs; i++)
      if (f->outs[i].kind == MTLSIM_POSITION)
         memcpy(out->v[0], res[i], 16);
      else
         memcpy(out->v[1 + k++], res[i], 16);
}

/* where a fragment function's varying is among sim_vertex_t's */
static int varying_slot(const mtlsim_function_t *vs, int out)
{
   int i, k = 0;
   for (i = 0; i < out; i++)
      if (vs->outs[i].kind != MTLSIM_POSITION)
         k++;
   return 1 + k;
}

static int64_t edge(int64_t ax, int64_t ay, int64_t bx, int64_t by, int64_t px, int64_t py)
{
   return (bx - ax) * (py - ay) - (by - ay) * (px - ax);
}

typedef struct
{
   const sim_op_t *op;
   const sim_vertex_t *tri[3];
   double sz[3], rw[3];
   int front;
   double zbias;
} sim_tri_t;

/* a fragment's function, where the triangle's plane is at that pixel */
static void shade(const sim_tri_t *t, int x, int y, double b0, double b1, double z, float out[2][4])
{
   const sim_op_t *op = t->op;
   const sim_pso_t *p = op->st.pso;
   const mtlsim_function_t *f = p->fs;
   const double b2 = 1.0 - b0 - b1;
   double q0 = b0 * t->rw[0], q1 = b1 * t->rw[1], q2 = b2 * t->rw[2];
   const double over_w = q0 + q1 + q2, pw = 1.0 / over_w;
   float in[32][4];
   void *ptr[32];
   unsigned a, nin = 0, nptr = 0;
   q0 *= pw; q1 *= pw; q2 *= pw;
   for (a = 0; a < f->num_args; a++)
   {
      const mtlsim_arg_t *arg = &f->args[a];
      if (arg->kind == MTLSIM_VARYING)
      {
         int slot = varying_slot(p->vs, p->link[a]), c;
         float *v = in[nin++];
         for (c = 0; c < 4; c++)
            v[c] = (float)(q0 * t->tri[0]->v[slot][c] + q1 * t->tri[1]->v[slot][c] + q2 * t->tri[2]->v[slot][c]);
      }
      else if (arg->kind == MTLSIM_POSITION)
      {
         float *v = in[nin++];
         v[0] = (float)x + 0.5f; v[1] = (float)y + 0.5f; v[2] = (float)z; v[3] = (float)over_w;
      }
      else if (arg->kind == MTLSIM_BUFFER)
         ptr[nptr++] = op->st.fbuf[arg->index]->bytes + op->st.foff[arg->index];
      else if (arg->kind == MTLSIM_TEXTURE)
         ptr[nptr++] = op->st.ftex[arg->index];
      else if (arg->kind == MTLSIM_SAMPLER)
         ptr[nptr++] = op->st.fsamp[arg->index];
   }
   discarded = 0;
   quad.call = 0;
   f->run(&in[0][0], ptr, &out[0][0]);
}

/* the stencil and depth tests of one fragment, and what they leave in
 * the stencil: 1 when the fragment goes on to be written */
static int tests(const sim_tri_t *t, int x, int y, double z)
{
   const sim_op_t *op = t->op;
   const sim_dss_t *dss = op->st.dss;
   sim_texture_t *depth = op->depth;
   const sim_stencil_t *st;
   size_t at;
   unsigned old, ref;
   int pass;
   if (!depth || !dss)
      return 1;
   at = (size_t)y * depth->w + (unsigned)x;
   st = t->front ? (dss->has_front ? &dss->front : NULL) : (dss->has_back ? &dss->back : NULL);
   old = depth->stencil[at];
   ref = op->st.stencil_ref & 255;
   if (st && !compare(st->compare, (double)(ref & st->read), (double)(old & st->read)))
   {
      depth->stencil[at] = (unsigned char)((old & ~st->write) | (stencil_op(st->fail, old, ref) & st->write));
      return 0;
   }
   pass = compare(dss->compare, (double)(float)z, (double)depth->px[0][0][at]);
   if (st)
      depth->stencil[at] = (unsigned char)((old & ~st->write)
            | (stencil_op(pass ? st->pass : st->zfail, old, ref) & st->write));
   if (pass && dss->write)
      depth->px[0][0][at] = (float)z;
   return pass;
}

static void write_color(const sim_op_t *op, int x, int y, float *src)
{
   const sim_pso_t *p = op->st.pso;
   sim_texture_t *color = op->color;
   float *dst = color->px[0][0] + ((size_t)y * color->w + (unsigned)x) * 4, out[4];
   int i;
   if (!p->color.mask)
      return;
   if (fmt_unorm(color->format))
      for (i = 0; i < 4; i++)
         src[i] = unit(src[i]);
   memcpy(out, src, 16);
   if (p->color.blend)
   {
      for (i = 0; i < 3; i++)
         out[i] = src[i] * blend_factor(p->color.src_rgb, src, dst, i)
                + dst[i] * blend_factor(p->color.dst_rgb, src, dst, i);
      out[3] = src[3] * blend_factor(p->color.src_a, src, dst, 3)
             + dst[3] * blend_factor(p->color.dst_a, src, dst, 3);
   }
   /* Metal's mask: red 8, green 4, blue 2, alpha 1 */
   for (i = 0; i < 4; i++)
      if (!(p->color.mask & (8u >> i)))
         out[i] = dst[i];
   fmt_keep(color->format, out);
   memcpy(dst, out, 16);
}

static void draw_triangle(const sim_op_t *op, const sim_vertex_t *tri[3])
{
   const sim_pso_t *p = op->st.pso;
   const mtl_viewport_t *vp = &op->st.vp;
   const mtl_rect_t *sc = &op->st.scissor;
   const int early = !p->discards && !p->depth_out;
   sim_tri_t t;
   int64_t X[3], Y[3], area, bias[3];
   double sx[3], sy[3], zlo, zhi;
   int minx, miny, maxx, maxy, x, y, i, k;

   t.op = op;
   for (i = 0; i < 3; i++)
   {
      double w = tri[i]->v[0][3];
      t.tri[i] = tri[i];
      t.rw[i] = 1.0 / w;
      sx[i] = vp->x + (tri[i]->v[0][0] * t.rw[i] + 1.0) * 0.5 * vp->width;
      sy[i] = vp->y + (1.0 - tri[i]->v[0][1] * t.rw[i]) * 0.5 * vp->height;
      t.sz[i] = vp->znear + tri[i]->v[0][2] * t.rw[i] * (vp->zfar - vp->znear);
      if (!(fabs(sx[i]) < 1e7) || !(fabs(sy[i]) < 1e7))
         return;           /* far outside: the planes at the sides are not clipped against */
      X[i] = (int64_t)floor(sx[i] * 256.0 + 0.5);
      Y[i] = (int64_t)floor(sy[i] * 256.0 + 0.5);
   }
   area = edge(X[0], Y[0], X[1], Y[1], X[2], Y[2]);
   if (!area)
      return;
   /* Clockwise is as the texture has it, its first row at the top: there
    * the area is positive.  The front is the winding that was set. */
   t.front = op->st.winding == 0 ? area > 0 : area < 0;
   if ((op->st.cull == 1 && t.front) || (op->st.cull == 2 && !t.front))
      return;
   if (area < 0)
   {
      const sim_vertex_t *tv; int64_t ti; double td;
#define SWAP(a, tmp) tmp = a[1]; a[1] = a[2]; a[2] = tmp
      SWAP(t.tri, tv); SWAP(X, ti); SWAP(Y, ti); SWAP(sx, td); SWAP(sy, td); SWAP(t.sz, td); SWAP(t.rw, td);
#undef SWAP
      area = -area;
   }
   /* the depth bias: of a float depth, in units of what the greatest
    * depth of the triangle can tell apart */
   t.zbias = 0.0;
   if (op->st.bias != 0.0f || op->st.slope != 0.0f)
   {
      const double ax = (double)(X[1] - X[0]) / 256.0, ay = (double)(Y[1] - Y[0]) / 256.0;
      const double bx = (double)(X[2] - X[0]) / 256.0, by = (double)(Y[2] - Y[0]) / 256.0;
      const double az = t.sz[1] - t.sz[0], bz = t.sz[2] - t.sz[0], det = ax * by - ay * bx;
      const double dzdx = (az * by - ay * bz) / det, dzdy = (ax * bz - az * bx) / det;
      const double most = fmax(fabs(t.sz[0]), fmax(fabs(t.sz[1]), fabs(t.sz[2])));
      int e = 0;
      frexp(most, &e);
      t.zbias = (double)op->st.slope * fmax(fabs(dzdx), fabs(dzdy))
              + (double)op->st.bias * ldexp(1.0, (most > 0.0 ? e - 1 : -126) - 23);
      if (op->st.clamp > 0.0f && t.zbias > op->st.clamp)
         t.zbias = op->st.clamp;
      if (op->st.clamp < 0.0f && t.zbias < op->st.clamp)
         t.zbias = op->st.clamp;
   }
   zlo = fmin(vp->znear, vp->zfar);
   zhi = fmax(vp->znear, vp->zfar);
   /* the top left rule: a pixel on an edge is the triangle's whose edge
    * is its top or its left one */
   for (i = 0; i < 3; i++)
   {
      int64_t dx = X[(i + 2) % 3] - X[(i + 1) % 3], dy = Y[(i + 2) % 3] - Y[(i + 1) % 3];
      bias[i] = (dy < 0 || (dy == 0 && dx > 0)) ? 0 : -1;
   }
   minx = (int)floor(fmin(sx[0], fmin(sx[1], sx[2])));
   maxx = (int)ceil(fmax(sx[0], fmax(sx[1], sx[2])));
   miny = (int)floor(fmin(sy[0], fmin(sy[1], sy[2])));
   maxy = (int)ceil(fmax(sy[0], fmax(sy[1], sy[2])));
   if (minx < (int)sc->x) minx = (int)sc->x;
   if (miny < (int)sc->y) miny = (int)sc->y;
   if (maxx > (int)(sc->x + sc->width) - 1) maxx = (int)(sc->x + sc->width) - 1;
   if (maxy > (int)(sc->y + sc->height) - 1) maxy = (int)(sc->y + sc->height) - 1;
   if (minx > maxx || miny > maxy)
      return;
   mtlsim_triangles++;

   /* two by two, so that a fragment has neighbours */
   for (y = miny & ~1; y <= maxy; y += 2)
      for (x = minx & ~1; x <= maxx; x += 2)
      {
         double b0[4], b1[4], z[4];
         float out[2][4];
         int live[4], any = 0;
         for (k = 0; k < 4; k++)
         {
            const int px = x + (k & 1), py = y + (k >> 1);
            const int64_t fx = (int64_t)px * 256 + 128, fy = (int64_t)py * 256 + 128;
            const int64_t e0 = edge(X[1], Y[1], X[2], Y[2], fx, fy);
            const int64_t e1 = edge(X[2], Y[2], X[0], Y[0], fx, fy);
            const int64_t e2 = edge(X[0], Y[0], X[1], Y[1], fx, fy);
            b0[k] = (double)e0 / (double)area;
            b1[k] = (double)e1 / (double)area;
            z[k]  = b0[k] * t.sz[0] + b1[k] * t.sz[1] + (1.0 - b0[k] - b1[k]) * t.sz[2] + t.zbias;
            z[k]  = z[k] < zlo ? zlo : z[k] > zhi ? zhi : z[k];
            live[k] = px >= minx && px <= maxx && py >= miny && py <= maxy
               && e0 + bias[0] >= 0 && e1 + bias[1] >= 0 && e2 + bias[2] >= 0;
            /* a fragment whose function cannot stop it or move it is
             * tested first, and not run where it fails */
            if (live[k] && early)
               live[k] = tests(&t, px, py, z[k]);
            any |= live[k];
         }
         if (!any)
            continue;
         quad.mode = 0;
         if (p->samples)
         {
            quad.mode = 1;
            for (k = 0; k < 4; k++)
            {
               quad.pixel = k;
               shade(&t, x + (k & 1), y + (k >> 1), b0[k], b1[k], z[k], out);
               quad.calls[k] = quad.call;
            }
            quad.mode = 2;
         }
         for (k = 0; k < 4; k++)
         {
            const int px = x + (k & 1), py = y + (k >> 1);
            if (!live[k])
               continue;
            quad.pixel = k;
            shade(&t, px, py, b0[k], b1[k], z[k], out);
            if (discarded)
               continue;
            if (p->depth_out)
            {
               z[k] = out[p->depth_out][0];
               z[k] = z[k] < zlo ? zlo : z[k] > zhi ? zhi : z[k];
            }
            if (!early && !tests(&t, px, py, z[k]))
               continue;
            write_color(op, px, py, out[0]);
         }
         quad.mode = 0;
      }
}

/* how far inside one of the six planes of clip space a point is */
static float clip_dist(const sim_vertex_t *v, int plane)
{
   const float *p = v->v[0];
   switch (plane)
   {
      case 0:  return p[2];            /* near: 0 <= z */
      case 1:  return p[3] - p[2];     /* far: z <= w */
      case 2:  return p[3] + p[0];
      case 3:  return p[3] - p[0];
      case 4:  return p[3] + p[1];
      default: break;
   }
   return p[3] - p[1];
}

/* a polygon, cut by a plane */
static int clip_plane(const sim_vertex_t **poly, int n, sim_vertex_t *made, int *nmade, int plane)
{
   const sim_vertex_t *out[16];
   int i, m = 0;
   for (i = 0; i < n; i++)
   {
      const sim_vertex_t *a = poly[i], *b = poly[(i + 1) % n];
      float da = clip_dist(a, plane), db = clip_dist(b, plane);
      if (da >= 0.0f)
         out[m++] = a;
      if ((da >= 0.0f) != (db >= 0.0f))
      {
         float t = da / (da - db);
         sim_vertex_t *v = &made[(*nmade)++];
         int k, c;
         for (k = 0; k < MAX_OUTS; k++)
            for (c = 0; c < 4; c++)
               v->v[k][c] = a->v[k][c] + (b->v[k][c] - a->v[k][c]) * t;
         out[m++] = v;
      }
   }
   memcpy(poly, out, sizeof(out[0]) * (size_t)m);
   return m;
}

/* A triangle, cut to clip space: a vertex may be behind the eye, or with
 * a w of 0 endlessly far away. */
static void draw_clipped(const sim_op_t *op, const sim_vertex_t *v[3])
{
   sim_vertex_t made[16];
   const sim_vertex_t *poly[16], *tri[3];
   int i, plane, n = 3, nmade = 0;

   poly[0] = v[0]; poly[1] = v[1]; poly[2] = v[2];
   for (plane = 0; plane < 6 && n >= 3; plane++)
      n = clip_plane(poly, n, made, &nmade, plane);
   for (i = 1; i + 1 < n; i++)
   {
      if (poly[0]->v[0][3] <= 0.0f || poly[i]->v[0][3] <= 0.0f || poly[i + 1]->v[0][3] <= 0.0f)
         continue;
      tri[0] = poly[0]; tri[1] = poly[i]; tri[2] = poly[i + 1];
      draw_triangle(op, tri);
   }
}

static void run_draw(const sim_op_t *op)
{
   /* a vertex many triangles share is run once */
   enum { CACHE = 256 };
   static __thread sim_vertex_t cache[CACHE];
   static __thread unsigned cached[CACHE];
   const sim_vertex_t *tri[3];
   nsuint i;
   unsigned k;
   if (op->st.fill)
   {
      static int said;
      if (!said)
         fprintf(stderr, "mtlsim: lines are drawn as the triangles they outline\n");
      said = 1;
   }
   for (k = 0; k < CACHE; k++)
      cached[k] = ~0u;
   for (i = 0; i + 2 < op->count; i += 3)
   {
      sim_vertex_t own[3];
      unsigned index[3];
      for (k = 0; k < 3; k++)
      {
         index[k] = (unsigned)(op->first + i + k);
         if (op->indexed && op->shorts)
         {
            unsigned short s;
            memcpy(&s, op->ibuf->bytes + op->ioff + (i + k) * 2, 2);
            index[k] = s;
         }
         else if (op->indexed)
            memcpy(&index[k], op->ibuf->bytes + op->ioff + (i + k) * 4, 4);
         if (cached[index[k] % CACHE] != index[k])
         {
            run_vertex(op, index[k], &cache[index[k] % CACHE]);
            cached[index[k] % CACHE] = index[k];
         }
         /* its own copy: two of a triangle may share a place in the cache */
         own[k] = cache[index[k] % CACHE];
         tri[k] = &own[k];
      }
      draw_clipped(op, tri);
   }
}

static void run_pass(const sim_op_t *op)
{
   sim_texture_t *c = op->color, *d = op->depth;
   size_t n = (size_t)c->w * c->h, i;
   mtlsim_passes++;
   if (op->color_load == LOAD_LOAD)
      mtlsim_loads++;
   if (op->color_load != LOAD_LOAD)
   {
      /* what was there is gone: with nothing asked for, something that
       * shows where it is read */
      float v[4] = { 1.0f, 0.0f, 1.0f, 1.0f };
      if (op->color_load == LOAD_CLEAR)
      {
         v[0] = (float)op->clear.red; v[1] = (float)op->clear.green;
         v[2] = (float)op->clear.blue; v[3] = (float)op->clear.alpha;
         if (fmt_unorm(c->format))
            for (i = 0; i < 4; i++)
               v[i] = unit(v[i]);
         fmt_keep(c->format, v);
      }
      for (i = 0; i < n; i++)
         memcpy(c->px[0][0] + i * 4, v, 16);
   }
   if (!d)
      return;
   n = (size_t)d->w * d->h;
   if (op->depth_load != LOAD_LOAD)
      for (i = 0; i < n; i++)
         d->px[0][0][i] = op->depth_load == LOAD_CLEAR ? (float)op->clear_depth : 0.25f;
   if (op->stencil_load != LOAD_LOAD)
      memset(d->stencil, op->stencil_load == LOAD_CLEAR ? (int)(op->clear_stencil & 255) : 0x5a, n);
}

/* what a pass did not store is not there after it */
static void run_pass_end(const sim_op_t *op)
{
   sim_texture_t *d = op->depth;
   size_t n, i;
   if (!d)
      return;
   n = (size_t)d->w * d->h;
   if (op->depth_store == STORE_DONT_CARE)
      for (i = 0; i < n; i++)
         d->px[0][0][i] = 0.25f;
   if (op->stencil_store == STORE_DONT_CARE)
      memset(d->stencil, 0x5a, n);
}

static void cmd_run(sim_cmd_t *c)
{
   unsigned i, y;
   for (i = 0; i < c->num_ops; i++)
   {
      const sim_op_t *op = &c->ops[i];
      switch (op->kind)
      {
         case OP_PASS:
            if (getenv("MTLSIM_TRACE"))
               fprintf(stderr, "pass %ux%u fmt %u load c%u d%u s%u clear depth %g stencil %u\n", op->color->w, op->color->h,
                     op->color->format, op->color_load, op->depth_load, op->stencil_load, op->clear_depth, op->clear_stencil);
            run_pass(op);
            break;
         case OP_PASS_END:
            if (getenv("MTLSIM_TRACE"))
               fprintf(stderr, "pass end store d%u s%u\n", op->depth_store, op->stencil_store);
            run_pass_end(op);
            break;
         case OP_DRAW:
            if (getenv("MTLSIM_TRACE"))
               fprintf(stderr, "draw %s/%s n %lu dss cmp %u write %u stencil %u/%u cull %u wind %u vp %g %g %g %g z %g %g sc %lu %lu %lu %lu bias %g %g\n",
                     op->st.pso->vs->name, op->st.pso->fs->name, op->count, op->st.dss ? op->st.dss->compare : 99,
                     op->st.dss ? op->st.dss->write : 99, op->st.dss ? op->st.dss->has_front : 0, op->st.dss ? op->st.dss->has_back : 0,
                     op->st.cull, op->st.winding, op->st.vp.x, op->st.vp.y, op->st.vp.width, op->st.vp.height, op->st.vp.znear, op->st.vp.zfar,
                     op->st.scissor.x, op->st.scissor.y, op->st.scissor.width, op->st.scissor.height, op->st.bias, op->st.slope);
            mtlsim_draws++;
            run_draw(op);
            break;
         case OP_BUF_TEX:
            texels_in(op->dtex, op->dlevel, op->dface, op->x, op->y, op->w, op->h,
                  op->sbuf->bytes + op->soff, op->pitch);
            break;
         case OP_TEX_TEX:
         {
            const sim_texture_t *a = op->stex;
            sim_texture_t *b = op->dtex;
            const unsigned aw = level_dim(a->w, op->slevel), bw = level_dim(b->w, op->dlevel);
            const size_t per = fmt_depth(a->format) ? sizeof(float) : 4 * sizeof(float);
            for (y = 0; y < op->h; y++)
            {
               memcpy((char *)b->px[op->dlevel][op->dface] + ((size_t)(op->y + y) * bw + op->x) * per,
                     (const char *)a->px[op->slevel][op->sface] + ((size_t)(op->sy + y) * aw + op->sx) * per,
                     (size_t)op->w * per);
               if (fmt_depth(a->format))
                  memcpy(b->stencil + (size_t)(op->y + y) * bw + op->x,
                        a->stencil + (size_t)(op->sy + y) * aw + op->sx, op->w);
            }
            break;
         }
         case OP_TEX_BUF:
            texels_out(op->stex, op->sx, op->sy, op->w, op->h, op->dbuf->bytes + op->doff, op->pitch);
            break;
         default:
            break;
      }
   }
   c->status = 4;
   cmd_done(c);
}

/* the GPU gets to all but the newest `lag` */
void mtlsim_advance(id queue, unsigned lag)
{
   sim_queue_t *q = (sim_queue_t *)queue;
   for (;;)
   {
      sim_cmd_t *c = NULL;
      sim_enter();
      if (q && q->num_pending > lag)
      {
         c = q->pending[0];
         memmove(q->pending, q->pending + 1, sizeof(q->pending[0]) * (q->num_pending - 1));
         q->num_pending--;
      }
      sim_leave();
      if (!c)
         return;
      cmd_run(c);
      drop(c);
   }
}

static void cmd_commit(id o, SEL s)
{
   sim_cmd_t *c = (sim_cmd_t *)o;
   sim_queue_t *q = c->queue;
   (void)s;
   if (c->status)
   {
      mtlsim_error("a command buffer committed twice");
      return;
   }
   if (c->encoding)
      mtlsim_error("a command buffer committed with an encoder open");
   c->status = 2;
   keep(c);
   sim_enter();
   if (q->num_pending == q->cap_pending)
      q->pending = (sim_cmd_t **)realloc(q->pending, sizeof(q->pending[0]) * (q->cap_pending = q->cap_pending * 2 + 16));
   q->pending[q->num_pending++] = c;
   sim_leave();
}
static nsuint cmd_status(id o, SEL s) { (void)s; return (nsuint)((sim_cmd_t *)o)->status; }
static void cmd_wait(id o, SEL s)
{
   (void)o; (void)s;
   /* the renderer's rule, and so the stand-in's */
   mtlsim_error("waitUntilCompleted: nothing waits for the GPU");
}

/* --- the device --------------------------------------------------------- */

static BOOL device_bc(id dev, SEL s)
{
   (void)dev; (void)s;
   return (BOOL)sim_bc();
}

static id device_name(id dev, SEL s)
{
   (void)dev; (void)s;
   return string_make("mtlsim");
}

id MTLCreateSystemDefaultDevice(void)
{
   return (id)obj_new(K_DEVICE, sizeof(struct objc_object), NULL);
}

static void method(sim_class_t *c, const char *sel, void *imp)
{
   c->imps[sel_registerName(sel)->index] = (imp_t)imp;
}

static void sim_setup(void)
{
   static const char *const part_names[8] =
   {
      "colour attachment array", "colour attachment", "attribute array", "attribute",
      "layout array", "layout", "pass attachment array", "pass attachment"
   };
   sim_class_t *parts[8];
   sim_class_t *c;
   unsigned i;
   if (set_up)
      return;
   set_up = 1;
   parts[0] = &cls_color_array; parts[1] = &cls_color; parts[2] = &cls_attr_array; parts[3] = &cls_attr;
   parts[4] = &cls_layout_array; parts[5] = &cls_layout; parts[6] = &cls_pass_array; parts[7] = &cls_att;
   for (i = 0; i < K_COUNT; i++)
   {
      classes[i].name = kind_name[i];
      method(&classes[i], "retain", m_retain);
      method(&classes[i], "release", m_release);
      method(&classes[i], "respondsToSelector:", m_responds);
   }
   for (i = 0; i < 8; i++)
      parts[i]->name = part_names[i];
   for (i = 0; i < NUM_CLASSES; i++)
   {
      metas[i].name  = class_names[i];
      class_objs[i].isa  = &metas[i];
      class_objs[i].kind = K_CLASS;
      class_objs[i].refs = 1;
   }
   method(&metas[0], "new", pool_new);
   method(&classes[K_POOL], "drain", pool_drain);
   method(&metas[1], "stringWithUTF8String:", string_with);
   method(&classes[K_STRING], "UTF8String", string_utf8);
   method(&classes[K_STRING], "localizedDescription", string_self);
   method(&metas[2], "new", texdesc_new);
   method(&metas[3], "new", psodesc_new);
   method(&metas[4], "vertexDescriptor", vtxdesc_make);
   method(&metas[4], "new", vtxdesc_new);
   method(&metas[5], "new", dsdesc_new);
   method(&metas[6], "new", sampdesc_new);
   method(&metas[7], "renderPassDescriptor", passdesc_make);
   method(&metas[8], "new", stencildesc_new);

   c = &classes[K_DEVICE];
   method(c, "name", device_name);
   method(c, "newBufferWithLength:options:", device_new_buffer);
   method(c, "newTextureWithDescriptor:", device_new_texture);
   method(c, "newLibraryWithData:error:", device_new_library);
   method(c, "newRenderPipelineStateWithDescriptor:error:", device_new_pso);
   method(c, "newDepthStencilStateWithDescriptor:", device_new_dss);
   method(c, "newSamplerStateWithDescriptor:", device_new_sampler);
   method(c, "newCommandQueue", device_new_queue);
   method(c, "supportsBCTextureCompression", device_bc);
   method(&classes[K_LIBRARY], "newFunctionWithName:", library_new_function);
   method(&classes[K_BUFFER], "contents", buffer_contents);
   method(&classes[K_BUFFER], "length", buffer_length);
   method(&classes[K_TEXTURE], "width", texture_width);
   method(&classes[K_TEXTURE], "height", texture_height);
   method(&classes[K_TEXTURE], "pixelFormat", texture_format);

   c = &classes[K_TEXDESC];
   method(c, "setTextureType:", texdesc_type);
   method(c, "setPixelFormat:", texdesc_format);
   method(c, "setWidth:", texdesc_width);
   method(c, "setHeight:", texdesc_height);
   method(c, "setMipmapLevelCount:", texdesc_levels);
   method(c, "setStorageMode:", texdesc_storage);
   method(c, "setUsage:", texdesc_usage);
   c = &classes[K_PSODESC];
   method(c, "setVertexFunction:", psodesc_vs);
   method(c, "setFragmentFunction:", psodesc_fs);
   method(c, "setVertexDescriptor:", psodesc_layout);
   method(c, "setDepthAttachmentPixelFormat:", psodesc_depth);
   method(c, "setStencilAttachmentPixelFormat:", psodesc_stencil);
   method(c, "colorAttachments", psodesc_colors);
   method(&cls_color_array, "objectAtIndexedSubscript:", color_array_at);
   c = &cls_color;
   method(c, "setPixelFormat:", color_format);
   method(c, "setWriteMask:", color_mask);
   method(c, "setBlendingEnabled:", color_blend);
   method(c, "setSourceRGBBlendFactor:", color_src_rgb);
   method(c, "setDestinationRGBBlendFactor:", color_dst_rgb);
   method(c, "setSourceAlphaBlendFactor:", color_src_a);
   method(c, "setDestinationAlphaBlendFactor:", color_dst_a);
   method(c, "setRgbBlendOperation:", color_op_rgb);
   method(c, "setAlphaBlendOperation:", color_op_a);
   c = &classes[K_VTXDESC];
   method(c, "attributes", vtxdesc_attrs);
   method(c, "layouts", vtxdesc_layouts);
   method(&cls_attr_array, "objectAtIndexedSubscript:", attr_array_at);
   method(&cls_layout_array, "objectAtIndexedSubscript:", layout_array_at);
   method(&cls_attr, "setFormat:", attr_format);
   method(&cls_attr, "setOffset:", attr_offset);
   method(&cls_attr, "setBufferIndex:", attr_buffer);
   method(&cls_layout, "setStride:", layout_stride);
   c = &classes[K_DSDESC];
   method(c, "setDepthCompareFunction:", dsdesc_compare);
   method(c, "setDepthWriteEnabled:", dsdesc_write);
   method(c, "setFrontFaceStencil:", dsdesc_front);
   method(c, "setBackFaceStencil:", dsdesc_back);
   c = &classes[K_STENCILDESC];
   method(c, "setStencilCompareFunction:", stencil_compare);
   method(c, "setStencilFailureOperation:", stencil_fail);
   method(c, "setDepthFailureOperation:", stencil_zfail);
   method(c, "setDepthStencilPassOperation:", stencil_pass);
   method(c, "setReadMask:", stencil_read);
   method(c, "setWriteMask:", stencil_write);
   c = &classes[K_SAMPDESC];
   method(c, "setMinFilter:", sampdesc_min);
   method(c, "setMagFilter:", sampdesc_mag);
   method(c, "setMipFilter:", sampdesc_mip);
   method(c, "setSAddressMode:", sampdesc_s);
   method(c, "setTAddressMode:", sampdesc_t);
   method(c, "setRAddressMode:", sampdesc_r);
   method(c, "setMaxAnisotropy:", sampdesc_aniso);
   if (!sim_old())
      method(c, "setBorderColor:", sampdesc_border);
   c = &classes[K_PASSDESC];
   method(c, "colorAttachments", passdesc_colors);
   method(c, "depthAttachment", passdesc_depth);
   method(c, "stencilAttachment", passdesc_stencil);
   method(&cls_pass_array, "objectAtIndexedSubscript:", pass_array_at);
   c = &cls_att;
   method(c, "setTexture:", att_texture);
   method(c, "setLoadAction:", att_load);
   method(c, "setStoreAction:", att_store);
   method(c, "setClearColor:", att_clear);
   method(c, "setClearDepth:", att_clear_depth);
   method(c, "setClearStencil:", att_clear_stencil);

   method(&classes[K_QUEUE], "commandBuffer", queue_command_buffer);
   c = &classes[K_CMD];
   method(c, "blitCommandEncoder", cmd_blit);
   method(c, "renderCommandEncoderWithDescriptor:", cmd_render);
   method(c, "commit", cmd_commit);
   method(c, "status", cmd_status);
   method(c, "waitUntilCompleted", cmd_wait);
   c = &classes[K_BLIT];
   method(c, "copyFromBuffer:sourceOffset:sourceBytesPerRow:sourceBytesPerImage:sourceSize:"
         "toTexture:destinationSlice:destinationLevel:destinationOrigin:", blit_buf_tex);
   method(c, "copyFromTexture:sourceSlice:sourceLevel:sourceOrigin:sourceSize:"
         "toTexture:destinationSlice:destinationLevel:destinationOrigin:", blit_tex_tex);
   method(c, "copyFromTexture:sourceSlice:sourceLevel:sourceOrigin:sourceSize:"
         "toBuffer:destinationOffset:destinationBytesPerRow:destinationBytesPerImage:", blit_tex_buf);
   method(c, "endEncoding", enc_end);
   c = &classes[K_RENDER];
   method(c, "setRenderPipelineState:", render_pso);
   method(c, "setDepthStencilState:", render_dss);
   method(c, "setViewport:", render_viewport);
   method(c, "setScissorRect:", render_scissor);
   method(c, "setCullMode:", render_cull);
   method(c, "setFrontFacingWinding:", render_winding);
   method(c, "setTriangleFillMode:", render_fill);
   method(c, "setDepthBias:slopeScale:clamp:", render_bias);
   method(c, "setStencilReferenceValue:", render_stencil_ref);
   method(c, "setVertexBuffer:offset:atIndex:", render_vbuf);
   method(c, "setVertexBufferOffset:atIndex:", render_voff);
   method(c, "setFragmentBuffer:offset:atIndex:", render_fbuf);
   method(c, "setFragmentBufferOffset:atIndex:", render_foff);
   method(c, "setFragmentTexture:atIndex:", render_ftex);
   method(c, "setFragmentSamplerState:atIndex:", render_fsamp);
   method(c, "drawIndexedPrimitives:indexCount:indexType:indexBuffer:indexBufferOffset:", render_draw_indexed);
   method(c, "drawPrimitives:vertexStart:vertexCount:", render_draw);
   method(c, "endEncoding", enc_end);
   if (!sim_old())
   {
      method(c, "setDepthStoreAction:", render_depth_store);
      method(c, "setStencilStoreAction:", render_stencil_store);
   }
}
