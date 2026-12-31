/*
 * d3d12_device: the D3D12 backend on the frontend's device and queue.
 *
 * What every other module of the backend stands on: the image formats, the
 * descriptor heaps, the root signature all the programs share, the fence
 * the queue's progress is read from, and the one list a frame records on.
 *
 * The frontend owns the device and the queue (libretro_d3d12.h).  The
 * backend makes nothing of its own beside them, and submits on that queue.
 *
 * C89, and MSVC builds it.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "d3d12_internal.h"
/* the render thread is the engine side's: who is asking */
#include "../vk/vk_thread.h"

#include "../../sys/libretro-common/include/libretro.h"
#include "../../sys/libretro-common/include/libretro_d3d12.h"

dx12_state_t dx12;

const GUID dx12_iid_allocator =
   { 0x6102dee4, 0xaf59, 0x4b09, { 0xb9, 0x99, 0xb4, 0x4d, 0x73, 0xf0, 0x9b, 0x24 } };
const GUID dx12_iid_list =
   { 0x5b160d0f, 0xac1b, 0x4185, { 0x8b, 0xa8, 0xb3, 0xae, 0x42, 0xa5, 0xa4, 0x55 } };
const GUID dx12_iid_heap =
   { 0x8efb471d, 0x616c, 0x4f49, { 0x90, 0xf7, 0x12, 0x7b, 0xb7, 0x63, 0xfa, 0x51 } };
const GUID dx12_iid_resource =
   { 0x696442be, 0xa72e, 0x4059, { 0xbc, 0x79, 0x5b, 0x5c, 0x98, 0x04, 0x0f, 0xad } };
const GUID dx12_iid_pipeline =
   { 0x765a30f3, 0xf624, 0x4c6f, { 0xa8, 0x28, 0xac, 0xe9, 0x48, 0x62, 0x24, 0x45 } };
const GUID dx12_iid_root =
   { 0xc54a6b66, 0x72df, 0x4ee8, { 0x8b, 0xe5, 0xa9, 0x46, 0xa1, 0x42, 0x92, 0x14 } };
const GUID dx12_iid_signature =
   { 0xc36a797c, 0xec80, 0x4f0a, { 0x89, 0x85, 0xa7, 0xb2, 0x47, 0x50, 0x82, 0xd1 } };
const GUID dx12_iid_list1 =
   { 0x553103fb, 0x1fe7, 0x4557, { 0xbb, 0x38, 0x94, 0x6d, 0x7d, 0x0e, 0x7c, 0xa7 } };
const GUID dx12_iid_device2 =
   { 0x30baa41e, 0xb15b, 0x475c, { 0xa0, 0xbb, 0x1a, 0xf5, 0xc5, 0xb6, 0x43, 0x28 } };
const GUID dx12_iid_fence =
   { 0x0a753dcf, 0xc4d8, 0x4b91, { 0xad, 0xf6, 0xbe, 0x5a, 0x60, 0xd9, 0x5a, 0x76 } };

/*
================
The image formats

A8, I16 and LA16 are stored as narrow as the engine hands them over and
read through the view's component mapping, as the Vulkan backend reads them
through its view swizzle: (1, 1, 1, a), (i, i, i, i) and (l, l, l, a).
================
*/
#define DX12_MAP(r, g, b, a) \
   ((UINT)((r) | ((g) << 3) | ((b) << 6) | ((a) << 9) | (1 << 12)))
#define DX12_MAP_DEFAULT DX12_MAP(0, 1, 2, 3)
/* a mapping's sources: components 0..3 of the stored texel, 4 zero, 5 one */
#define DX12_SRC_ONE 5

static const dx12_format_t dx12_formats[VKB_FORMAT_COUNT] =
{
   /* RGBA8    */ { DXGI_FORMAT_R8G8B8A8_UNORM,     DXGI_FORMAT_R8G8B8A8_UNORM,     DX12_MAP_DEFAULT,  4, 0 },
   /* BGRA8    */ { DXGI_FORMAT_B8G8R8A8_UNORM,     DXGI_FORMAT_B8G8R8A8_UNORM,     DX12_MAP_DEFAULT,  4, 0 },
   /* A8       */ { DXGI_FORMAT_R8_UNORM,           DXGI_FORMAT_R8_UNORM,
                    DX12_MAP(DX12_SRC_ONE, DX12_SRC_ONE, DX12_SRC_ONE, 0),                             1, 0 },
   /* I16      */ { DXGI_FORMAT_R16_UNORM,          DXGI_FORMAT_R16_UNORM,          DX12_MAP(0, 0, 0, 0), 2, 0 },
   /* LA16     */ { DXGI_FORMAT_R16G16_UNORM,       DXGI_FORMAT_R16G16_UNORM,       DX12_MAP(0, 0, 0, 1), 4, 0 },
   /* BC1      */ { DXGI_FORMAT_BC1_UNORM,          DXGI_FORMAT_BC1_UNORM,          DX12_MAP_DEFAULT,  8, 1 },
   /* BC2      */ { DXGI_FORMAT_BC2_UNORM,          DXGI_FORMAT_BC2_UNORM,          DX12_MAP_DEFAULT, 16, 1 },
   /* BC3      */ { DXGI_FORMAT_BC3_UNORM,          DXGI_FORMAT_BC3_UNORM,          DX12_MAP_DEFAULT, 16, 1 },
   /* BC7      */ { DXGI_FORMAT_BC7_UNORM,          DXGI_FORMAT_BC7_UNORM,          DX12_MAP_DEFAULT, 16, 1 },
   /* RGBA16F  */ { DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_R16G16B16A16_FLOAT, DX12_MAP_DEFAULT,  8, 0 },
   /* RGB10A2  */ { DXGI_FORMAT_R10G10B10A2_UNORM,  DXGI_FORMAT_R10G10B10A2_UNORM,  DX12_MAP_DEFAULT,  4, 0 },
   /* RGBA32F  */ { DXGI_FORMAT_R32G32B32A32_FLOAT, DXGI_FORMAT_R32G32B32A32_FLOAT, DX12_MAP_DEFAULT, 16, 0 },
   /* RGBA16   */ { DXGI_FORMAT_R16G16B16A16_UNORM, DXGI_FORMAT_R16G16B16A16_UNORM, DX12_MAP_DEFAULT,  8, 0 },
   /* DEPTH    */ { DXGI_FORMAT_R24G8_TYPELESS,     DXGI_FORMAT_R24_UNORM_X8_TYPELESS, DX12_MAP_DEFAULT, 4, 0 },
   /* RG32F    */ { DXGI_FORMAT_R32G32_FLOAT,       DXGI_FORMAT_R32G32_FLOAT,       DX12_MAP_DEFAULT,  8, 0 }
};

const dx12_format_t *d3d12_format(enum vkb_format format)
{
   if ((unsigned)format >= VKB_FORMAT_COUNT)
      return &dx12_formats[VKB_FORMAT_RGBA8];
   return &dx12_formats[format];
}

/*
================
d3d12_heap_cpu
d3d12_heap_gpu

A descriptor heap's handles.  The two calls return a small struct, which
the C declarations of the Windows SDK and of mingw-w64 spell differently;
the call itself takes the result's address after This, and is made that
way here whichever header is in use.
================
*/
typedef void (STDMETHODCALLTYPE *dx12_cpu_handle_fn)(ID3D12DescriptorHeap *, D3D12_CPU_DESCRIPTOR_HANDLE *);
typedef void (STDMETHODCALLTYPE *dx12_gpu_handle_fn)(ID3D12DescriptorHeap *, D3D12_GPU_DESCRIPTOR_HANDLE *);

D3D12_CPU_DESCRIPTOR_HANDLE d3d12_heap_cpu(ID3D12DescriptorHeap *heap, UINT index, UINT size)
{
   D3D12_CPU_DESCRIPTOR_HANDLE handle;

   handle.ptr = 0;
   if (heap)
   {
      ((dx12_cpu_handle_fn)(void (*)(void))heap->lpVtbl->GetCPUDescriptorHandleForHeapStart)(heap, &handle);
      handle.ptr += (SIZE_T)index * size;
   }
   return handle;
}

D3D12_GPU_DESCRIPTOR_HANDLE d3d12_heap_gpu(ID3D12DescriptorHeap *heap, UINT index, UINT size)
{
   D3D12_GPU_DESCRIPTOR_HANDLE handle;

   handle.ptr = 0;
   if (heap)
   {
      ((dx12_gpu_handle_fn)(void (*)(void))heap->lpVtbl->GetGPUDescriptorHandleForHeapStart)(heap, &handle);
      handle.ptr += (UINT64)index * size;
   }
   return handle;
}

/*
================
d3d12_fence_reached
d3d12_fence_wait
d3d12_submit

The queue's progress.  Every submit is followed by a signal of the next
value, so "the queue has finished this list" is a comparison; the wait is
on the fence's own event and is taken only by a frame slot that is still
in flight when its turn comes round again.
================
*/
int d3d12_fence_reached(UINT64 value)
{
   return !value || ID3D12Fence_GetCompletedValue(dx12.fence) >= value;
}

void d3d12_fence_wait(UINT64 value)
{
   if (d3d12_fence_reached(value))
      return;
   if (SUCCEEDED(ID3D12Fence_SetEventOnCompletion(dx12.fence, value, dx12.fenceEvent)))
      WaitForSingleObject(dx12.fenceEvent, INFINITE);
}

UINT64 d3d12_submit(ID3D12GraphicsCommandList *list)
{
   ID3D12CommandList *lists[1];
   UINT64 value;

   ID3D12GraphicsCommandList_Close(list);
   lists[0] = (ID3D12CommandList *)list;
   ID3D12CommandQueue_ExecuteCommandLists(dx12.queue, 1, lists);
   value = dx12.fenceNext++;
   ID3D12CommandQueue_Signal(dx12.queue, dx12.fence, value);
   return value;
}

/*
================
d3d12_owner

The two threads of the core record commands in turn: the one that runs the
core until a frame is handed over, the render thread until the join.  A
call that records from the wrong side is counted, for the host's gate.
================
*/
int d3d12_owner(void)
{
   if (vkt_busy() && !vkt_on_render_thread())
   {
      dx12.ownerViolations++;
      return 0;
   }
   return 1;
}

/*
================
dx12_heap_make
================
*/
static ID3D12DescriptorHeap *dx12_heap_make(D3D12_DESCRIPTOR_HEAP_TYPE type, UINT count, int visible)
{
   D3D12_DESCRIPTOR_HEAP_DESC desc;
   ID3D12DescriptorHeap *heap = NULL;

   memset(&desc, 0, sizeof(desc));
   desc.Type           = type;
   desc.NumDescriptors = count;
   desc.Flags          = visible ? D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE
                                 : D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
   if (FAILED(ID3D12Device_CreateDescriptorHeap(dx12.device, &desc, &dx12_iid_heap, (void **)&heap)))
      return NULL;
   return heap;
}

/*
================
dx12_root_make

One root signature for every program, in the registers the shaders were
compiled to: the view block at b0 and the draw's block at b1, as root
descriptors - a block is an address in the frame's ring, with no
descriptor to write - and two tables for the pixel shader, the textures
from t2 and the samplers from s2.

The serializer is d3d12.dll's, found at run time: the core must still load
on a system with no d3d12.dll at all, where this renderer is never asked
for.
================
*/
typedef HRESULT (WINAPI *dx12_serialize_fn)(const D3D12_ROOT_SIGNATURE_DESC *,
      D3D_ROOT_SIGNATURE_VERSION, ID3DBlob **, ID3DBlob **);

ID3D12RootSignature *d3d12_root_create(const D3D12_ROOT_SIGNATURE_DESC *desc)
{
   ID3D12RootSignature *root = NULL;
   ID3DBlob *blob = NULL;
   HMODULE module;
   dx12_serialize_fn serialize;
   HRESULT hr;

   module = GetModuleHandleA("d3d12.dll");
   if (!module)
      module = LoadLibraryA("d3d12.dll");
   if (!module)
      return NULL;
   serialize = (dx12_serialize_fn)(void (*)(void))GetProcAddress(module, "D3D12SerializeRootSignature");
   if (!serialize)
      return NULL;

   hr = serialize(desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, NULL);
   if (FAILED(hr) || !blob)
      return NULL;
   hr = ID3D12Device_CreateRootSignature(dx12.device, 0, ID3D10Blob_GetBufferPointer(blob),
         ID3D10Blob_GetBufferSize(blob), &dx12_iid_root, (void **)&root);
   ID3D10Blob_Release(blob);
   return SUCCEEDED(hr) ? root : NULL;
}

static int dx12_root_make(void)
{
   D3D12_ROOT_PARAMETER params[4];
   D3D12_DESCRIPTOR_RANGE srvs, samplers;
   D3D12_ROOT_SIGNATURE_DESC desc;

   memset(params, 0, sizeof(params));
   params[0].ParameterType             = D3D12_ROOT_PARAMETER_TYPE_CBV;
   params[0].Descriptor.ShaderRegister = 0;
   params[0].ShaderVisibility          = D3D12_SHADER_VISIBILITY_ALL;
   params[1].ParameterType             = D3D12_ROOT_PARAMETER_TYPE_CBV;
   params[1].Descriptor.ShaderRegister = 1;
   params[1].ShaderVisibility          = D3D12_SHADER_VISIBILITY_ALL;

   memset(&srvs, 0, sizeof(srvs));
   srvs.RangeType          = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
   srvs.NumDescriptors     = DX12_TABLE_SRVS;
   srvs.BaseShaderRegister = DX12_REGISTER0;
   params[2].ParameterType                       = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
   params[2].DescriptorTable.NumDescriptorRanges = 1;
   params[2].DescriptorTable.pDescriptorRanges   = &srvs;
   params[2].ShaderVisibility                    = D3D12_SHADER_VISIBILITY_PIXEL;

   memset(&samplers, 0, sizeof(samplers));
   samplers.RangeType          = D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER;
   samplers.NumDescriptors     = DX12_MAX_TEXTURES;
   samplers.BaseShaderRegister = DX12_REGISTER0;
   params[3].ParameterType                       = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
   params[3].DescriptorTable.NumDescriptorRanges = 1;
   params[3].DescriptorTable.pDescriptorRanges   = &samplers;
   params[3].ShaderVisibility                    = D3D12_SHADER_VISIBILITY_PIXEL;

   memset(&desc, 0, sizeof(desc));
   desc.NumParameters = 4;
   desc.pParameters   = params;
   desc.Flags         = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

   dx12.rootSignature = d3d12_root_create(&desc);
   return dx12.rootSignature != NULL;
}

/*
================
dx12_depth_bounds_find

The depth bounds test is set on a list's second interface and asked for in
a pipeline state made by the device's third.  A device with the test and
both interfaces has it; any other draws without the early-out, as before.
================
*/
static void dx12_depth_bounds_find(void)
{
   D3D12_FEATURE_DATA_D3D12_OPTIONS2 options;
   IUnknown *device2 = NULL;

   dx12.depthBounds = 0;
   memset(&options, 0, sizeof(options));
   if (     FAILED(ID3D12Device_CheckFeatureSupport(dx12.device, D3D12_FEATURE_D3D12_OPTIONS2,
               &options, sizeof(options)))
         || !options.DepthBoundsTestSupported)
      return;
   if (     FAILED(ID3D12Device_QueryInterface(dx12.device, &dx12_iid_device2, (void **)&device2))
         || !device2)
      return;
   if (     FAILED(ID3D12GraphicsCommandList_QueryInterface(dx12.list, &dx12_iid_list1,
               (void **)&dx12.list1))
         || !dx12.list1)
   {
      IUnknown_Release(device2);
      dx12.list1 = NULL;
      return;
   }
   dx12.device2     = device2;
   dx12.depthBounds = 1;
}

/*
================
dx12_device_objects
================
*/
static int dx12_device_objects(void)
{
   unsigned i;

   dx12.srvSize     = ID3D12Device_GetDescriptorHandleIncrementSize(dx12.device,
         D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
   dx12.rtvSize     = ID3D12Device_GetDescriptorHandleIncrementSize(dx12.device,
         D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
   dx12.dsvSize     = ID3D12Device_GetDescriptorHandleIncrementSize(dx12.device,
         D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
   dx12.samplerSize = ID3D12Device_GetDescriptorHandleIncrementSize(dx12.device,
         D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);

   dx12.imageHeap    = dx12_heap_make(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, DX12_MAX_IMAGES, 0);
   dx12.targetHeap   = dx12_heap_make(D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 256, 0);
   dx12.depthHeap    = dx12_heap_make(D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 64, 0);
   dx12.tableHeap    = dx12_heap_make(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,
         DX12_FRAMES * DX12_FRAME_TABLES * DX12_TABLE_SRVS, 1);
   dx12.samplerHeap  = dx12_heap_make(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER,
         DX12_SAMPLER_TABLES * DX12_MAX_TEXTURES, 1);
   dx12.samplerCache = dx12_heap_make(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER, DX12_MAX_SAMPLERS, 0);
   if (     !dx12.imageHeap || !dx12.targetHeap || !dx12.depthHeap
         || !dx12.tableHeap || !dx12.samplerHeap || !dx12.samplerCache)
      return 0;

   if (FAILED(ID3D12Device_CreateFence(dx12.device, 0, D3D12_FENCE_FLAG_NONE,
         &dx12_iid_fence, (void **)&dx12.fence)))
      return 0;
   dx12.fenceNext  = 1;
   dx12.fenceEvent = CreateEventA(NULL, FALSE, FALSE, NULL);
   if (!dx12.fenceEvent)
      return 0;

   for (i = 0; i < DX12_FRAMES; i++)
   {
      if (FAILED(ID3D12Device_CreateCommandAllocator(dx12.device, D3D12_COMMAND_LIST_TYPE_DIRECT,
            &dx12_iid_allocator, (void **)&dx12.frames[i].allocator)))
         return 0;
      dx12.frames[i].tables = (dx12_table_entry_t *)calloc(DX12_TABLE_SLOTS,
            sizeof(*dx12.frames[i].tables));
      if (!dx12.frames[i].tables)
         return 0;
   }
   /* created open; closed until a frame resets it */
   if (FAILED(ID3D12Device_CreateCommandList(dx12.device, 0, D3D12_COMMAND_LIST_TYPE_DIRECT,
         dx12.frames[0].allocator, NULL, &dx12_iid_list, (void **)&dx12.list)))
      return 0;
   ID3D12GraphicsCommandList_Close(dx12.list);

   dx12_depth_bounds_find();
   return dx12_root_make();
}

/*
================
d3d12_start
================
*/
int d3d12_start(const struct retro_hw_render_interface_d3d12 *iface,
      unsigned width, unsigned height)
{
   memset(&dx12, 0, sizeof(dx12));

   if (     !iface
         || iface->interface_type != RETRO_HW_RENDER_INTERFACE_D3D12
         || iface->interface_version < RETRO_HW_RENDER_INTERFACE_D3D12_VERSION_2
         || !iface->device
         || !iface->queue)
      return 0;

   dx12.iface          = iface;
   dx12.device         = iface->device;
   dx12.queue          = iface->queue;
   dx12.frontState    = iface->required_state;
   dx12.maxTextureSize = 16384;   /* D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION */
   dx12.hasBC7         = 1;       /* every D3D12 device is feature level 11.0 or above */
   dx12.frameWidth     = width;
   dx12.frameHeight    = height;
   strcpy(dx12.deviceName, "Direct3D 12 device");

   if (     !dx12_device_objects()
         || !d3d12_images_init()
         || !d3d12_buffers_init()
         || !d3d12_states_init()
         || !d3d12_targets_init()
         || !d3d12_frames_init()
         || !d3d12_draws_init()
         || !d3d12_pipelines_probe()
         || !d3d12_shadows_init())
   {
      d3d12_shutdown();
      return 0;
   }

   dx12.ready = 1;
   return 1;
}

/*
================
d3d12_restarted

A process has one D3D12 device per adapter for as long as anything holds
it, and what the backend made does: a driver that makes its device again
gets the same one.  The queue is another.  The last value is waited for,
as the two queues are not in order with each other; the old driver waited
for its queue before it let go of it, so there is nothing left to wait for.
================
*/
int d3d12_restarted(const struct retro_hw_render_interface_d3d12 *iface)
{
   D3D12_RESOURCE_STATES state;

   if (     !dx12.ready
         || !iface
         || iface->interface_type != RETRO_HW_RENDER_INTERFACE_D3D12
         || iface->interface_version < RETRO_HW_RENDER_INTERFACE_D3D12_VERSION_2)
      return 0;

   state      = dx12.frontState;
   dx12.iface = iface;
   if (     iface->device != dx12.device
         || !iface->queue
         || FAILED(ID3D12Device_GetDeviceRemovedReason(dx12.device)))
      return 0;
   if (dx12.fenceNext > 1)
      d3d12_fence_wait(dx12.fenceNext - 1);
   dx12.queue       = iface->queue;
   dx12.frontState = iface->required_state;
   return d3d12_frames_restarted(state != iface->required_state);
}

/*
================
d3d12_shutdown

Nothing may be released while the queue still reads it: the last signalled
value is waited for first.  This is teardown, not a frame.
================
*/
void d3d12_shutdown(void)
{
   unsigned i;

   if (dx12.fence && dx12.fenceEvent && dx12.fenceNext > 1)
      d3d12_fence_wait(dx12.fenceNext - 1);

   d3d12_shadows_shutdown();
   d3d12_draws_shutdown();
   d3d12_frames_shutdown();
   d3d12_targets_shutdown();
   d3d12_states_shutdown();
   d3d12_buffers_shutdown();
   d3d12_images_shutdown();

   if (dx12.rootSignature)
      ID3D12RootSignature_Release(dx12.rootSignature);
   if (dx12.list1)
      ID3D12GraphicsCommandList1_Release(dx12.list1);
   if (dx12.device2)
      IUnknown_Release((IUnknown *)dx12.device2);
   dx12.list1       = NULL;
   dx12.device2     = NULL;
   dx12.depthBounds = 0;
   if (dx12.list)
      ID3D12GraphicsCommandList_Release(dx12.list);
   for (i = 0; i < DX12_FRAMES; i++)
   {
      if (dx12.frames[i].allocator)
         ID3D12CommandAllocator_Release(dx12.frames[i].allocator);
      free(dx12.frames[i].tables);
   }
   if (dx12.fence)
      ID3D12Fence_Release(dx12.fence);
   if (dx12.fenceEvent)
      CloseHandle(dx12.fenceEvent);
   if (dx12.imageHeap)
      ID3D12DescriptorHeap_Release(dx12.imageHeap);
   if (dx12.targetHeap)
      ID3D12DescriptorHeap_Release(dx12.targetHeap);
   if (dx12.depthHeap)
      ID3D12DescriptorHeap_Release(dx12.depthHeap);
   if (dx12.tableHeap)
      ID3D12DescriptorHeap_Release(dx12.tableHeap);
   if (dx12.samplerHeap)
      ID3D12DescriptorHeap_Release(dx12.samplerHeap);
   if (dx12.samplerCache)
      ID3D12DescriptorHeap_Release(dx12.samplerCache);

   memset(&dx12, 0, sizeof(dx12));
}

/*
================
What the engine asks of the device
================
*/
int d3d12_ready(void)
{
   return dx12.ready;
}

unsigned d3d12_max_texture_size(void)
{
   return dx12.maxTextureSize;
}

int d3d12_has_bc(void)
{
   return dx12.ready;
}

int d3d12_has_anisotropy(void)
{
   return 1;
}

const char *d3d12_device_name(void)
{
   return dx12.deviceName;
}

unsigned d3d12_depth_bounds_dropped(void)
{
   return dx12.depthBoundsDropped;
}

unsigned d3d12_owner_violations(void)
{
   return dx12.ownerViolations;
}

unsigned d3d12_upload_spills(void)
{
   return dx12.stagingSpills;
}

/*
================
d3d12_negotiation
d3d12_init

The two entries of the shared list that are Vulkan's own: its context
negotiation and its render interface.  This backend comes up through
d3d12_start.
================
*/
const struct retro_hw_render_context_negotiation_interface_vulkan *d3d12_negotiation(void)
{
   return NULL;
}

int d3d12_init(const struct retro_hw_render_interface_vulkan *iface,
      unsigned width, unsigned height)
{
   (void)iface;
   (void)width;
   (void)height;
   return 0;
}
