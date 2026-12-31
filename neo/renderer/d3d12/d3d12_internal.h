/*
 * d3d12_internal: what the D3D12 backend's own modules share.
 *
 * Nothing outside neo/renderer/d3d12 includes this; the engine side sees
 * d3d12_backend.h alone.
 *
 * C89, and MSVC builds it: declarations at the top of a block, no // and
 * no long long.
 */
#ifndef D3D12_INTERNAL_H
#define D3D12_INTERNAL_H

#include <stddef.h>

#define COBJMACROS
#include <d3d12.h>

#include <retro_atomic.h>

#include "d3d12_backend.h"

/* frames in flight: the ring's segments and the command allocators, as the
 * Vulkan backend has them */
#define DX12_FRAMES 4
/* the frontend's sync indices: one present texture each */
#define DX12_MAX_SYNC 8

#define DX12_MAX_IMAGES 4096
#define DX12_MAX_SAMPLERS 64
#define DX12_MAX_STATIC_BUFFERS 64
#define DX12_STATIC_BUFFER_BYTES (16u * 1024u * 1024u)
/* what one frame's own data is written into: the Vulkan backend's figure */
#define DX12_RING_BYTES (8738u * 3840u)
/* the largest block a program reads; a constant view is this long, so this
 * much is kept in hand at the end of the ring */
#define DX12_BLOCK_RANGE 1024u
#define DX12_BLOCK_ALIGN 256u

/* The sampled images a program takes: image[6] at t2..t7, and the in-place
 * pass's own target at t8, where the shaders read the Vulkan input
 * attachment. */
#define DX12_MAX_TEXTURES 6
#define DX12_TABLE_SRVS   7
#define DX12_REGISTER0    2

/* The descriptor tables of a frame's slot.  A scene samples the same
 * images frame after frame, so a table written once is kept and found
 * again by the views in it, and none is written over while the slot is in
 * flight: all of them are given up at once, when a frame would begin with
 * more than DX12_TABLES_CLEAR. */
#define DX12_FRAME_TABLES 16384
#define DX12_TABLES_CLEAR 8192
#define DX12_TABLE_SLOTS  32768   /* where they are looked up: a power of two, never full */
/* the sampler heap is 2048 descriptors at most, which D3D12 fixes */
#define DX12_SAMPLER_TABLES (2048 / DX12_MAX_TEXTURES)

/* What cannot be asked of an image format in one switch: how it is stored,
 * how a shader reads it, and the swizzle that makes the two agree - D3D12
 * has one in the view, as Vulkan has, so nothing is widened on upload. */
typedef struct dx12_format
{
   DXGI_FORMAT   stored;
   DXGI_FORMAT   view;
   UINT          mapping;      /* Shader4ComponentMapping */
   unsigned char texelBytes;   /* a texel, or a 4x4 block */
   unsigned char block;        /* block compressed */
} dx12_format_t;

typedef struct dx12_table_entry
{
   unsigned key[DX12_TABLE_SRVS];   /* the views' serials, 0 for the null view */
   unsigned table;                  /* the table's number and 1; 0 is an empty slot */
} dx12_table_entry_t;

typedef struct dx12_image
{
   ID3D12Resource       *resource;
   D3D12_RESOURCE_STATES state;      /* as the commands recorded so far leave it */
   unsigned              width;
   unsigned              height;
   int                   levels;
   unsigned char         cube;
   unsigned char         format;     /* enum vkb_format */
   unsigned char         target;     /* made by d3d12_image_create_target */
   unsigned char         used;
   unsigned char         sampler;    /* index into the sampler cache */
   unsigned              viewSerial; /* names the view: no other, before or after, has it */
   unsigned              rtv;        /* slot in the target view heap, a colour target's */
   unsigned              dsv;        /* a depth target's: writable, and dsv + 1 read-only */
} dx12_image_t;

/* One frame in flight: its commands, its ring and its descriptor tables. */
typedef struct dx12_frame_slot
{
   ID3D12CommandAllocator *allocator;
   ID3D12Resource         *ring;        /* an upload buffer, mapped for good */
   unsigned char          *ringMap;
   D3D12_GPU_VIRTUAL_ADDRESS ringVA;
   retro_atomic_int_t      ringUsed;    /* both sides take from one ring when no other slot is free */
   dx12_table_entry_t     *tables;      /* DX12_TABLE_SLOTS of them */
   unsigned                tablesUsed;
   UINT64                  fenceValue;  /* the queue has finished it past this */
} dx12_frame_slot_t;

typedef struct dx12_state
{
   ID3D12Device              *device;
   ID3D12CommandQueue        *queue;
   const struct retro_hw_render_interface_d3d12 *iface;
   D3D12_RESOURCE_STATES      frontState;    /* the one the frontend reads the frame images in */

   ID3D12GraphicsCommandList *list;      /* the frame's */
   /* the depth bounds test: the list and the device as their later
    * interfaces, when the device has the test and both are there */
   ID3D12GraphicsCommandList1 *list1;
   void                      *device2;
   ID3D12Fence               *fence;
   UINT64                     fenceNext; /* the next value to signal */
   HANDLE                     fenceEvent;

   dx12_frame_slot_t          frames[DX12_FRAMES];
   unsigned                   allocIndex;   /* the slot the front end writes */
   unsigned                   frameIndex;   /* the slot the frame records from */

   /* descriptor heaps: the views kept for the images, and the two the
    * shaders are handed tables out of */
   ID3D12DescriptorHeap      *imageHeap;    /* one SRV per image id, CPU only */
   ID3D12DescriptorHeap      *targetHeap;   /* RTVs */
   ID3D12DescriptorHeap      *depthHeap;    /* DSVs */
   ID3D12DescriptorHeap      *tableHeap;    /* shader visible: SRV tables, by frame slot */
   ID3D12DescriptorHeap      *samplerHeap;  /* shader visible: sampler tables */
   ID3D12DescriptorHeap      *samplerCache; /* one per cached sampler, CPU only */
   UINT                       srvSize;
   UINT                       rtvSize;
   UINT                       dsvSize;
   UINT                       samplerSize;

   ID3D12RootSignature       *rootSignature;

   char                       deviceName[128];
   unsigned                   maxTextureSize;
   unsigned char              hasBC7;
   unsigned char              depthBounds;
   unsigned                   depthBoundsDropped;
   unsigned                   ownerViolations;
   unsigned                   stagingSpills;
   unsigned                   slotsShared;   /* handoffs that found no free slot */

   unsigned                   frameWidth;
   unsigned                   frameHeight;
   unsigned char              frameOpen;    /* between begin and end: the list is recording */
   unsigned char              ready;
} dx12_state_t;

extern dx12_state_t dx12;

/* --- the modules' init and teardown, in the order d3d12_start runs them -- */
int  d3d12_images_init(void);
void d3d12_images_shutdown(void);
int  d3d12_buffers_init(void);
void d3d12_buffers_shutdown(void);
int  d3d12_states_init(void);
void d3d12_states_shutdown(void);
int  d3d12_targets_init(void);
void d3d12_targets_shutdown(void);
int  d3d12_frames_init(void);
int  d3d12_frames_restarted(int stateChanged);
void d3d12_frames_shutdown(void);
int  d3d12_draws_init(void);
void d3d12_draws_shutdown(void);
int  d3d12_shadows_init(void);
void d3d12_shadows_shutdown(void);

/* --- device ------------------------------------------------------------- */
const dx12_format_t *d3d12_format(enum vkb_format format);
/* a descriptor heap's first handles: through the calls' real signature,
 * which the C declarations of two SDKs disagree about */
D3D12_CPU_DESCRIPTOR_HANDLE d3d12_heap_cpu(ID3D12DescriptorHeap *heap, UINT index, UINT size);
D3D12_GPU_DESCRIPTOR_HANDLE d3d12_heap_gpu(ID3D12DescriptorHeap *heap, UINT index, UINT size);
/* a root signature from its description, or NULL */
ID3D12RootSignature *d3d12_root_create(const D3D12_ROOT_SIGNATURE_DESC *desc);
/* the queue has reached a fence value; and the wait for it, which only a
 * slot still in flight after DX12_FRAMES frames ever takes */
int  d3d12_fence_reached(UINT64 value);
void d3d12_fence_wait(UINT64 value);
/* closes and executes a list, and returns the fence value that covers it */
UINT64 d3d12_submit(ID3D12GraphicsCommandList *list);
/* whether the caller is the side that may record commands now */
int  d3d12_owner(void);

/* --- images ------------------------------------------------------------- */
dx12_image_t *d3d12_image_get(unsigned id);
/* records the transition an image needs to be used in a state */
void d3d12_image_state(ID3D12GraphicsCommandList *list, dx12_image_t *im,
      D3D12_RESOURCE_STATES state);
void d3d12_resource_state(ID3D12GraphicsCommandList *list, ID3D12Resource *resource,
      D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to);
D3D12_CPU_DESCRIPTOR_HANDLE d3d12_image_srv(unsigned id);
D3D12_CPU_DESCRIPTOR_HANDLE d3d12_sampler_cpu(unsigned sampler);
/* a resource the queue may still be reading: released once it is past
 * every list recorded so far */
void d3d12_resource_bury(ID3D12Resource *resource);
/* the uploads recorded between frames go onto the queue; called as a
 * frame begins, ahead of its own commands */
void d3d12_uploads_flush(void);
/* a slot in the target view heap for a view the frame module makes */
unsigned d3d12_target_view_slot(void);
/* a resource of another module's as an image a draw can sample; its state
 * is kept in the entry from then on */
unsigned d3d12_image_wrap(ID3D12Resource *resource, unsigned width, unsigned height,
      enum vkb_format format, D3D12_RESOURCE_STATES state);

/* --- buffers ------------------------------------------------------------ */
/* a draw's buffer number as a GPU address; 0 is the frame's ring */
D3D12_GPU_VIRTUAL_ADDRESS d3d12_buffer_va(unsigned buffer, unsigned *bytes);
void *d3d12_block_alloc(size_t bytes, D3D12_GPU_VIRTUAL_ADDRESS *va);

/* --- shadow volumes built on the GPU ------------------------------------ */
/* at a handoff: the volumes the front end queued become the frame's, and
 * the buffers they are built into are made large enough */
void d3d12_shadows_handoff(void);
/* the frame's list is open and nothing is bound on it: the builds */
void d3d12_shadows_record(void);
/* a draw with shadowVolume set, its pipeline and vertex buffer bound */
void d3d12_shadows_draw(const vkb_draw_t *draw);

/* --- pipeline states ---------------------------------------------------- */
ID3D12PipelineState *d3d12_pipeline(const vkb_draw_t *draw, DXGI_FORMAT color, int depth);

/* --- frame and targets -------------------------------------------------- */
ID3D12Resource *d3d12_frame_resource(void);
D3D12_RESOURCE_STATES *d3d12_frame_resource_state(void);
unsigned        d3d12_frame_rtv(void);
/* the frame image as an image to sample, when it is not being drawn into */
unsigned        d3d12_frame_sample_id(void);
unsigned        d3d12_frame_depth_id(void);
enum vkb_format d3d12_frame_engine_format(void);
void            d3d12_frame_extent(unsigned *width, unsigned *height);
void            d3d12_frame_target_extent(unsigned width, unsigned height);
void            d3d12_frame_scissor(D3D12_RECT *rect);
int  d3d12_target_begin_frame(enum vkb_target target, unsigned width, unsigned height,
      enum vkb_format sceneFormat);
void d3d12_target_end_frame(void);
/* the open pass, for the draws and the clears: its views, the colour
 * format its pipelines are made for, and whether it has depth */
void d3d12_target_open(D3D12_CPU_DESCRIPTOR_HANDLE *rtv, D3D12_CPU_DESCRIPTOR_HANDLE *dsv,
      int *haveDepth, DXGI_FORMAT *color);
/* what an in-place pass reads in place of an input attachment, or 0 */
unsigned d3d12_inplace_source(void);
/* a draw is about to write depth or stencil: the pass has it writable */
void d3d12_target_depth_writable(void);
/* the frame's captures: stamped with the fence value the frame went to the
 * queue under, and handed to the sink at a handoff once it is reached */
void d3d12_captures_submitted(UINT64 value);
void d3d12_captures_deliver(void);

/* --- draw --------------------------------------------------------------- */
/* a new list was opened: nothing is bound on it */
void d3d12_draw_list_reset(void);
/* whether a program takes its triangle from the vertex index */
int  d3d12_program_fullscreen(unsigned program);
int  d3d12_pipelines_probe(void);

/* the interface identifiers, the backend's own copies so that nothing is
 * linked for them */
extern const GUID dx12_iid_allocator;
extern const GUID dx12_iid_list;
extern const GUID dx12_iid_heap;
extern const GUID dx12_iid_resource;
extern const GUID dx12_iid_pipeline;
extern const GUID dx12_iid_root;
extern const GUID dx12_iid_fence;
extern const GUID dx12_iid_signature;
extern const GUID dx12_iid_list1;
extern const GUID dx12_iid_device2;

#endif
