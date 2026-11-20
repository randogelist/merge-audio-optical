/* Windows hardware GPU packet mirror. One copy queue; no compute work. */
#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_2.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pi4_gpu_copy.h"

enum { UPLOAD_BATCH = 1, UPLOAD_GROUPS = 1, WAIT_MS = 5000 };

typedef struct {
    ID3D12CommandAllocator *allocator;
    ID3D12GraphicsCommandList *list;
    ID3D12Resource *upload;
    unsigned char *mapped;
    uint64_t packets, bytes;
} UploadGroup;

struct Pi4GpuCopy {
    ID3D12Device *device;
    ID3D12CommandQueue *queue;
    ID3D12Resource *destination;
    ID3D12Fence *fence;
    HANDLE event;
    UploadGroup groups[UPLOAD_GROUPS];
    size_t frame_bytes, max_packet_bytes;
    uint64_t issued, retired, submitted_packets, completed_packets, completed_bytes;
    int fault, dispatch_unfenced;
};

static int gpu_error(Pi4GpuCopy *g, const char *operation, HRESULT hr)
{
    fprintf(stderr, "GPU_COPY_ERROR operation=%s HRESULT=0x%08lx\n",
            operation, (unsigned long)hr);
    g->fault = 1;
    return 0;
}

static int pick_adapter(Pi4GpuCopy *g)
{
    IDXGIFactory1 *factory = NULL;
    HRESULT hr = CreateDXGIFactory1(&IID_IDXGIFactory1, (void **)&factory);
    if (FAILED(hr)) return gpu_error(g, "CreateDXGIFactory1", hr);
    DXGI_ADAPTER_DESC1 best_desc = {0};
    int best_rank = -1, best_uma = -1;
    for (UINT index = 0; ; ++index) {
        IDXGIAdapter1 *adapter = NULL;
        hr = IDXGIFactory1_EnumAdapters1(factory, index, &adapter);
        if (hr == DXGI_ERROR_NOT_FOUND) break;
        if (FAILED(hr)) {
            IDXGIFactory1_Release(factory);
            return gpu_error(g, "EnumAdapters1", hr);
        }
        DXGI_ADAPTER_DESC1 desc;
        ID3D12Device *device = NULL;
        hr = IDXGIAdapter1_GetDesc1(adapter, &desc);
        if (SUCCEEDED(hr) && !(desc.Flags & (DXGI_ADAPTER_FLAG_SOFTWARE | DXGI_ADAPTER_FLAG_REMOTE)))
            hr = D3D12CreateDevice((IUnknown *)adapter, D3D_FEATURE_LEVEL_11_0,
                                   &IID_ID3D12Device, (void **)&device);
        IDXGIAdapter1_Release(adapter);
        if (FAILED(hr) || !device) continue;
        D3D12_FEATURE_DATA_ARCHITECTURE arch = {0};
        hr = ID3D12Device_CheckFeatureSupport(device, D3D12_FEATURE_ARCHITECTURE,
                                              &arch, sizeof(arch));
        int uma = SUCCEEDED(hr) ? (arch.UMA != FALSE) : -1;
        int rank = uma == 0 ? 2 : (uma < 0 ? 1 : 0);
        if (rank > best_rank || (rank == best_rank &&
                desc.DedicatedVideoMemory > best_desc.DedicatedVideoMemory)) {
            if (g->device) ID3D12Device_Release(g->device);
            g->device = device;
            best_desc = desc;
            best_rank = rank;
            best_uma = uma;
        } else {
            ID3D12Device_Release(device);
        }
    }
    IDXGIFactory1_Release(factory);
    if (!g->device) return gpu_error(g, "no_hardware_D3D12_adapter", DXGI_ERROR_UNSUPPORTED);
    char name[512];
    if (!WideCharToMultiByte(CP_UTF8, 0, best_desc.Description, -1, name, sizeof(name), NULL, NULL))
        strcpy(name, "unknown");
    printf("GPU_ADAPTER=\"%s\" VENDOR_ID=0x%04x DEVICE_ID=0x%04x UMA=%s "
           "DEDICATED_VIDEO_BYTES=%llu GPU_QUEUE=COPY UPLOAD_GROUPS=%d PACKETS_PER_BATCH=%d\n",
           name, best_desc.VendorId, best_desc.DeviceId, best_uma < 0 ? "unknown" :
           (best_uma ? "yes" : "no"), (unsigned long long)best_desc.DedicatedVideoMemory,
           UPLOAD_GROUPS, UPLOAD_BATCH);
    return 1;
}

static HRESULT make_buffer(Pi4GpuCopy *g, D3D12_HEAP_TYPE type, size_t bytes,
                           D3D12_RESOURCE_STATES state, ID3D12Resource **out)
{
    D3D12_HEAP_PROPERTIES heap = {0};
    heap.Type = type;
    heap.CreationNodeMask = 1;
    heap.VisibleNodeMask = 1;
    D3D12_RESOURCE_DESC desc = {0};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width = bytes;
    desc.Height = 1;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    return ID3D12Device_CreateCommittedResource(g->device, &heap, D3D12_HEAP_FLAG_NONE,
                &desc, state, NULL, &IID_ID3D12Resource, (void **)out);
}

static HRESULT make_group(Pi4GpuCopy *g, UploadGroup *s)
{
    HRESULT hr = make_buffer(g, D3D12_HEAP_TYPE_UPLOAD, UPLOAD_BATCH * g->max_packet_bytes,
                             D3D12_RESOURCE_STATE_GENERIC_READ, &s->upload);
    if (FAILED(hr)) return hr;
    D3D12_RANGE no_reads = {0, 0};
    hr = ID3D12Resource_Map(s->upload, 0, &no_reads, (void **)&s->mapped);
    if (FAILED(hr)) return hr;
    hr = ID3D12Device_CreateCommandAllocator(g->device, D3D12_COMMAND_LIST_TYPE_COPY,
                     &IID_ID3D12CommandAllocator, (void **)&s->allocator);
    if (FAILED(hr)) return hr;
    hr = ID3D12Device_CreateCommandList(g->device, 0, D3D12_COMMAND_LIST_TYPE_COPY,
                    s->allocator, NULL, &IID_ID3D12GraphicsCommandList, (void **)&s->list);
    if (FAILED(hr)) return hr;
    return ID3D12GraphicsCommandList_Close(s->list);
}

Pi4GpuCopy *pi4_gpu_open(size_t frame_bytes, size_t max_packet_bytes)
{
    if (!max_packet_bytes || !frame_bytes || max_packet_bytes > SIZE_MAX / UPLOAD_BATCH) {
        fputs("GPU_COPY_ERROR invalid_frame_or_packet_size\n", stderr);
        return NULL;
    }
    Pi4GpuCopy *g = calloc(1, sizeof(*g));
    if (!g) return NULL;
    g->frame_bytes = frame_bytes;
    g->max_packet_bytes = max_packet_bytes;
    if (!pick_adapter(g)) goto fail;
    D3D12_COMMAND_QUEUE_DESC queue = {0};
    queue.Type = D3D12_COMMAND_LIST_TYPE_COPY;
    HRESULT hr = ID3D12Device_CreateCommandQueue(g->device, &queue, &IID_ID3D12CommandQueue,
                                                  (void **)&g->queue);
    if (FAILED(hr)) { gpu_error(g, "CreateCommandQueue", hr); goto fail; }
    hr = ID3D12Device_CreateFence(g->device, 0, D3D12_FENCE_FLAG_NONE,
                                   &IID_ID3D12Fence, (void **)&g->fence);
    if (FAILED(hr)) { gpu_error(g, "CreateFence", hr); goto fail; }
    g->event = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!g->event) { gpu_error(g, "CreateEvent", HRESULT_FROM_WIN32(GetLastError())); goto fail; }
    /* Copy queues implicitly promote a COMMON buffer to COPY_DEST and it
       decays to COMMON at the ExecuteCommandLists boundary. */
    hr = make_buffer(g, D3D12_HEAP_TYPE_DEFAULT, frame_bytes, D3D12_RESOURCE_STATE_COMMON,
                     &g->destination);
    if (FAILED(hr)) { gpu_error(g, "CreateDestinationBuffer", hr); goto fail; }
    for (size_t i = 0; i < UPLOAD_GROUPS; ++i) {
        hr = make_group(g, &g->groups[i]);
        if (FAILED(hr)) { gpu_error(g, "CreateUploadGroup", hr); goto fail; }
    }
    return g;
fail:
    pi4_gpu_close(g);
    return NULL;
}

/* Called only after a copy-queue signal was issued. A finite wait and
   explicit UINT64_MAX handling prevent a removed GPU from reporting success. */
static int wait_fence(Pi4GpuCopy *g, uint64_t value)
{
    uint64_t done = ID3D12Fence_GetCompletedValue(g->fence);
    if (done != UINT64_MAX && done < value) {
        HRESULT hr = ID3D12Fence_SetEventOnCompletion(g->fence, value, g->event);
        if (FAILED(hr)) return gpu_error(g, "SetEventOnCompletion", hr);
        DWORD w = WaitForSingleObject(g->event, WAIT_MS);
        if (w != WAIT_OBJECT_0)
            return gpu_error(g, "WaitForCopyFence", HRESULT_FROM_WIN32(
                             w == WAIT_TIMEOUT ? ERROR_TIMEOUT : GetLastError()));
        done = ID3D12Fence_GetCompletedValue(g->fence);
    }
    if (done == UINT64_MAX) {
        HRESULT reason = ID3D12Device_GetDeviceRemovedReason(g->device);
        return gpu_error(g, "GPU_removed", FAILED(reason) ? reason : DXGI_ERROR_DEVICE_REMOVED);
    }
    if (done < value) return gpu_error(g, "short_fence_completion", E_FAIL);
    return 1;
}

static int retire_through(Pi4GpuCopy *g, uint64_t value)
{
    if (value <= g->retired) return 1;
    if (!wait_fence(g, value)) return 0;
    while (g->retired < value) {
        UploadGroup *s = &g->groups[g->retired % UPLOAD_GROUPS];
        g->completed_packets += s->packets;
        g->completed_bytes += s->bytes;
        s->packets = s->bytes = 0;
        ++g->retired;
    }
    return 1;
}

static int flush_group(Pi4GpuCopy *g, UploadGroup *s)
{
    HRESULT hr = ID3D12GraphicsCommandList_Close(s->list);
    if (FAILED(hr)) return gpu_error(g, "CloseCopyList", hr);
    ID3D12CommandList *lists[] = {(ID3D12CommandList *)s->list};
    ID3D12CommandQueue_ExecuteCommandLists(g->queue, 1, lists);
    g->dispatch_unfenced = 1;
    hr = ID3D12CommandQueue_Signal(g->queue, g->fence, g->issued + 1);
    if (FAILED(hr)) return gpu_error(g, "SignalCopyFence", hr);
    g->dispatch_unfenced = 0;
    ++g->issued;
    g->submitted_packets += s->packets;
    return 1;
}

int pi4_gpu_submit(Pi4GpuCopy *g, size_t offset_bytes, const void *data, size_t bytes)
{
    if (!g || g->fault) return 0;
    if (!data || !bytes || bytes > g->max_packet_bytes || offset_bytes > g->frame_bytes ||
        bytes > g->frame_bytes - offset_bytes || g->issued == UINT64_MAX - 1)
        return gpu_error(g, "invalid_copy_region", E_INVALIDARG);

    /* Before reusing storage or allocator, wait for its previous occupant.
       Before accepting the first packet into each group, open its copy list. */
    if (g->issued - g->retired == UPLOAD_GROUPS &&
        !retire_through(g, g->retired + 1)) return 0;
    UploadGroup *s = &g->groups[g->issued % UPLOAD_GROUPS];
    if (!s->packets) {
        HRESULT hr = ID3D12CommandAllocator_Reset(s->allocator);
        if (FAILED(hr)) return gpu_error(g, "ResetCopyAllocator", hr);
        hr = ID3D12GraphicsCommandList_Reset(s->list, s->allocator, NULL);
        if (FAILED(hr)) return gpu_error(g, "ResetCopyList", hr);
    }
    memcpy(s->mapped + s->bytes, data, bytes);
    ID3D12GraphicsCommandList_CopyBufferRegion(s->list, g->destination, offset_bytes,
                                                s->upload, s->bytes, bytes);
    ++s->packets;
    s->bytes += bytes;
    if (s->packets == UPLOAD_BATCH || offset_bytes + bytes == g->frame_bytes)
        return flush_group(g, s);
    return 1;
}

int pi4_gpu_drain(Pi4GpuCopy *g)
{
    if (!g || g->fault) return 0;
    /* All groups can already be submitted. In that case the modulo
       index refers to the oldest occupied group, with no pending commands. */
    if (g->issued - g->retired < UPLOAD_GROUPS) {
        UploadGroup *s = &g->groups[g->issued % UPLOAD_GROUPS];
        if (s->packets && !flush_group(g, s)) return 0;
    }
    return retire_through(g, g->issued);
}

uint64_t pi4_gpu_submitted_packets(const Pi4GpuCopy *g) { return g->submitted_packets; }
uint64_t pi4_gpu_completed_packets(const Pi4GpuCopy *g) { return g->completed_packets; }
uint64_t pi4_gpu_completed_bytes(const Pi4GpuCopy *g) { return g->completed_bytes; }

void pi4_gpu_close(Pi4GpuCopy *g)
{
    if (!g) return;
    if (g->dispatch_unfenced || g->issued != g->retired) {
        /* A failure between dispatch and Signal leaves GPU work potentially
           live. Signal again before releasing a resource it can still access. */
        uint64_t target = g->issued;
        HRESULT hr = S_OK;
        if (g->dispatch_unfenced)
            hr = ID3D12CommandQueue_Signal(g->queue, g->fence, ++target);
        if ((FAILED(hr) || !wait_fence(g, target)) &&
                SUCCEEDED(ID3D12Device_GetDeviceRemovedReason(g->device))) {
            fputs("GPU_COPY_ERROR live resources retained until process exit\n", stderr);
            return;
        }
    }
    for (size_t i = 0; i < UPLOAD_GROUPS; ++i) {
        UploadGroup *s = &g->groups[i];
        if (s->list) ID3D12GraphicsCommandList_Release(s->list);
        if (s->allocator) ID3D12CommandAllocator_Release(s->allocator);
        if (s->mapped) ID3D12Resource_Unmap(s->upload, 0, NULL);
        if (s->upload) ID3D12Resource_Release(s->upload);
    }
    if (g->destination) ID3D12Resource_Release(g->destination);
    if (g->fence) ID3D12Fence_Release(g->fence);
    if (g->event) CloseHandle(g->event);
    if (g->queue) ID3D12CommandQueue_Release(g->queue);
    if (g->device) ID3D12Device_Release(g->device);
    free(g);
}
