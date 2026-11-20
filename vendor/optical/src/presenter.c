#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#include <windows.h>
#include <d3d12.h>
#include <inttypes.h>
#include <stdio.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "presenter.h"
#include "placement.h"
#include "gpu/pi4_gpu_copy.c"
#include "gpu/viewer_graphics.h"

/* With one packet per list, a short upload is submitted to the COPY queue
   before the subsequent readback even when the backing buffer is larger. */
_Static_assert(UPLOAD_BATCH == 1, "one frame packet per immediate upload");

struct FractalPresenter {
    Pi4GpuCopy *copy;
    ViewerGraphics graphics;
    ID3D12Resource *readback;
    ID3D12CommandAllocator *allocator;
    ID3D12GraphicsCommandList *read_list;
    ID3D12Fence *verify_fence;
    HANDLE verify_event;
    int max_width, max_height;
    size_t capacity_bytes, active_bytes;
    uint64_t verify_tick;
    int ready, failed, verify_inflight;
};

static size_t source_bytes(int width, int height)
{
    if (width <= 0 || height <= 0) return 0;
    uint64_t pixels = (uint64_t)width * (uint64_t)height;
    /* The pixel shader addresses its ByteAddressBuffer with a uint offset. */
    if (pixels > UINT32_MAX / sizeof(uint32_t)) return 0;
    return (size_t)pixels * sizeof(uint32_t);
}

static int report_error(FractalPresenter *p, const char *step, HRESULT hr)
{
    p->failed = 1;
    fprintf(stderr, "QFT_GPU_ERROR=%s HRESULT=0x%08lx\n",step,(unsigned long)hr);
    return 0;
}

/* Independent readback fence. An extra signal also covers cleanup if a
   previous Signal failed after a readback command list had been dispatched. */
static int finish_readback(FractalPresenter *p)
{
    uint64_t tick = ++p->verify_tick;
    HRESULT hr = ID3D12CommandQueue_Signal(p->copy->queue, p->verify_fence, tick);
    if (FAILED(hr)) return report_error(p,"signal_readback",hr);
    uint64_t done = ID3D12Fence_GetCompletedValue(p->verify_fence);
    if (done < tick) {
        hr = ID3D12Fence_SetEventOnCompletion(p->verify_fence, tick, p->verify_event);
        if (FAILED(hr)) return report_error(p,"arm_readback_event",hr);
        DWORD wait = WaitForSingleObject(p->verify_event, WAIT_MS);
        if (wait != WAIT_OBJECT_0)
            return report_error(p,"wait_readback",HRESULT_FROM_WIN32(
                                   wait == WAIT_TIMEOUT ? ERROR_TIMEOUT : GetLastError()));
        done = ID3D12Fence_GetCompletedValue(p->verify_fence);
    }
    if (done == UINT64_MAX || done < tick)
        return report_error(p,"incomplete_readback",E_FAIL);
    p->verify_inflight = 0;
    return 1;
}

FractalPresenter *presenter_open(void *window, int width, int height)
{
    size_t bytes = source_bytes(width,height);
    if (!window || !bytes) return NULL;
    FractalPresenter *p = calloc(1, sizeof(*p));
    if (!p) return NULL;
    p->max_width = width;
    p->max_height = height;
    p->capacity_bytes = p->active_bytes = bytes;
    p->copy = pi4_gpu_open(p->capacity_bytes, p->capacity_bytes);
    if (!p->copy) goto fail;
    D3D12_FEATURE_DATA_ARCHITECTURE arch = {0};
    HRESULT hr = ID3D12Device_CheckFeatureSupport(p->copy->device,
            D3D12_FEATURE_ARCHITECTURE,&arch,sizeof(arch));
    if (FAILED(hr) || arch.UMA) {
        report_error(p,"discrete_adapter_required",FAILED(hr) ? hr : DXGI_ERROR_UNSUPPORTED);
        goto fail;
    }
    if (!vg_open(&p->graphics,p->copy->device,(HWND)window,(unsigned)width,(unsigned)height))
        goto fail;
    presenter_set_spectrum(p,spectrum_default());
    hr = make_buffer(p->copy,D3D12_HEAP_TYPE_READBACK,p->capacity_bytes,
                     D3D12_RESOURCE_STATE_COPY_DEST,&p->readback);
    if (SUCCEEDED(hr)) hr = ID3D12Device_CreateCommandAllocator(p->copy->device,
            D3D12_COMMAND_LIST_TYPE_COPY,&IID_ID3D12CommandAllocator,(void **)&p->allocator);
    if (SUCCEEDED(hr)) hr = ID3D12Device_CreateCommandList(p->copy->device,0,
            D3D12_COMMAND_LIST_TYPE_COPY,p->allocator,NULL,&IID_ID3D12GraphicsCommandList,
            (void **)&p->read_list);
    if (SUCCEEDED(hr)) hr = ID3D12GraphicsCommandList_Close(p->read_list);
    if (SUCCEEDED(hr)) hr = ID3D12Device_CreateFence(p->copy->device,0,
            D3D12_FENCE_FLAG_NONE,&IID_ID3D12Fence,(void **)&p->verify_fence);
    if (FAILED(hr)) { report_error(p,"create_readback",hr); goto fail; }
    p->verify_event = CreateEventW(NULL,FALSE,FALSE,NULL);
    if (!p->verify_event) { report_error(p,"create_readback_event",HRESULT_FROM_WIN32(GetLastError())); goto fail; }
    printf("GPU_FRAME_BYTES=%zu GPU_CAPACITY_BYTES_PER_BUFFER=%zu GPU_RETAINED_FRAMES=1 FORMAT=0xFFRRGGBB SOURCE=%dx%d CLIENT=%ux%u VERIFY=per_uploaded_frame_byte_readback PRESENT_SYNC_INTERVAL=0\n",
           p->active_bytes,p->capacity_bytes,width,height,p->graphics.width,p->graphics.height);
    vg_report_mapping(&p->graphics);
    return p;
fail:
    presenter_close(p);
    return NULL;
}

int presenter_set_side(FractalPresenter *p, int width, int height)
{
    size_t bytes = source_bytes(width,height);
    if (!p || p->failed || !bytes || width > p->max_width ||
        height > p->max_height || bytes > p->capacity_bytes) return 0;
    /* Quiesce both queues, including a draw whose Present was skipped.
       The current swapchain image stays visible through the trial handoff. */
    if (!vg_quiesce(&p->graphics)) return report_error(p,"finish_trial_draw",E_FAIL);
    if (p->verify_inflight && !finish_readback(p)) return 0;
    if (!pi4_gpu_drain(p->copy)) return report_error(p,"finish_trial_upload",E_FAIL);
    HRESULT hr = ID3D12Device_GetDeviceRemovedReason(p->copy->device);
    if (FAILED(hr)) return report_error(p,"device_removed_at_trial_change",hr);
    p->ready = 0;
    p->active_bytes = bytes;
    int changed=p->graphics.image_width!=(UINT)width || p->graphics.image_height!=(UINT)height;
    p->graphics.image_width = (UINT)width;
    p->graphics.image_height = (UINT)height;
    if (changed && !ccd6_trials_quiet()) vg_report_mapping(&p->graphics);
    if (!ccd6_trials_quiet())
        printf("GPU_ACTIVE_SOURCE=%dx%d GPU_ACTIVE_FRAME_BYTES=%zu GPU_CAPACITY_BYTES_PER_BUFFER=%zu\n",
               width,height,p->active_bytes,p->capacity_bytes);
    return 1;
}

int presenter_upload(FractalPresenter *p, const unsigned char *pixels,
                     size_t bytes, uint64_t *readback_hash)
{
    if (!p || p->failed || !pixels || bytes != p->active_bytes || !readback_hash) return 0;
    p->ready = 0;
    HRESULT hr = S_OK;
    /* A skipped Present may still have submitted a draw. The graphics
       fence covers that draw too, so replacement never tears a held frame. */
    if (p->graphics.issued) {
        hr = ID3D12CommandQueue_Wait(p->copy->queue,p->graphics.fence,p->graphics.issued);
        if (FAILED(hr)) return report_error(p,"wait_for_previous_draw",hr);
    }
    if (!pi4_gpu_submit(p->copy,0,pixels,bytes)) return report_error(p,"submit_frame",E_FAIL);
    hr = ID3D12CommandAllocator_Reset(p->allocator);
    if (SUCCEEDED(hr)) hr = ID3D12GraphicsCommandList_Reset(p->read_list,p->allocator,NULL);
    if (FAILED(hr)) return report_error(p,"reset_readback",hr);
    /* Upload and readback are separate ExecuteCommandLists operations on
       the same COPY queue. Buffer states decay to COMMON between them. */
    ID3D12GraphicsCommandList_CopyBufferRegion(p->read_list,p->readback,0,
                                                 p->copy->destination,0,bytes);
    hr = ID3D12GraphicsCommandList_Close(p->read_list);
    if (FAILED(hr)) return report_error(p,"close_readback",hr);
    ID3D12CommandList *lists[] = {(ID3D12CommandList *)p->read_list};
    ID3D12CommandQueue_ExecuteCommandLists(p->copy->queue,1,lists);
    p->verify_inflight = 1;
    if (!finish_readback(p)) return 0;
    D3D12_RANGE read = {0,bytes}, no_write = {0,0};
    unsigned char *gpu_bytes = NULL;
    hr = ID3D12Resource_Map(p->readback,0,&read,(void **)&gpu_bytes);
    if (FAILED(hr)) return report_error(p,"map_readback",hr);
    int equal = memcmp(gpu_bytes,pixels,bytes) == 0;
    uint64_t hash = UINT64_C(14695981039346656037);
    for (size_t i=0; i<bytes; ++i) hash = (hash ^ gpu_bytes[i]) * UINT64_C(1099511628211);
    ID3D12Resource_Unmap(p->readback,0,&no_write);
    if (!equal) return report_error(p,"mismatched_frame_readback",E_FAIL);
    *readback_hash = hash;
    p->ready = 1;
    return 1;
}

_Static_assert(PALETTE_ORIGINAL==0 && PALETTE_EMBER==1 && PALETTE_OCEAN==2 &&
               PALETTE_ICE_FIRE==3 && PALETTE_GRAYSCALE==4 && PALETTE_BINARY==5 &&
               PALETTE_COUNT==6,"Shader palette IDs must match Spectrum");

void presenter_set_spectrum(FractalPresenter *p, Spectrum spectrum)
{
    p->graphics.palette_mapping=(UINT)spectrum.mapping;
    float *adjust=p->graphics.color_adjust;
    adjust[0]=(float)spectrum.hue_degrees/360.0f;
    adjust[1]=(float)spectrum.saturation_pct/100.0f;
    adjust[2]=exp2f((float)spectrum.exposure_tenths/10.0f);
    adjust[3]=(float)spectrum.contrast_pct/100.0f;
}

int presenter_draw(FractalPresenter *p, long long *accepted_qpc)
{
    if (!p || p->failed || !accepted_qpc) return -1;
    *accepted_qpc = 0;
    if (!p->ready) return 0;
    int ready = vg_ready(&p->graphics);
    if (ready > 0) {
        uint64_t draw_tick;
        ready = vg_draw(&p->graphics,p->copy->destination,p->verify_fence,
                        p->verify_tick,&draw_tick,accepted_qpc);
    }
    if (ready < 0) p->failed = 1;
    return ready;
}

void presenter_close(FractalPresenter *p)
{
    if (!p) return;
    /* vg_quiesce may recover a missing signal. Only a removed device may
       release GPU-owned buffers without a completed fence. */
    int graphics_idle = vg_quiesce(&p->graphics);
    int read_idle = !p->verify_inflight || finish_readback(p);
    if ((!graphics_idle || !read_idle) && p->copy &&
        SUCCEEDED(ID3D12Device_GetDeviceRemovedReason(p->copy->device))) {
        fputs("GPU_FRAME_TEARDOWN=stalled_resources_retained_until_exit\n",stderr);
        return;
    }
    vg_close(&p->graphics);
    if (p->verify_event) CloseHandle(p->verify_event);
    if (p->verify_fence) ID3D12Fence_Release(p->verify_fence);
    if (p->read_list) ID3D12GraphicsCommandList_Release(p->read_list);
    if (p->allocator) ID3D12CommandAllocator_Release(p->allocator);
    if (p->readback) ID3D12Resource_Release(p->readback);
    pi4_gpu_close(p->copy);
    free(p);
}

void presenter_print_stats(uint64_t publications, uint64_t verified,
                           uint64_t accepted, double wall_seconds)
{
    printf("GPU_VERIFIED=%" PRIu64 " PRESENTS_ACCEPTED=%" PRIu64,
           verified, accepted);
    if (wall_seconds > 0.0)
        printf(" GPU_PRESENTS_PER_WALL_S=%.3f", (double)accepted / wall_seconds);
    else
        fputs(" GPU_PRESENTS_PER_WALL_S=NA", stdout);
    if (publications)
        printf(" PRESENT_COVERAGE_PCT=%.3f", 100.0 * (double)accepted / (double)publications);
    else
        fputs(" PRESENT_COVERAGE_PCT=NA", stdout);
    if (accepted <= verified && verified <= publications)
        printf(" PUBLICATIONS_UNVERIFIED=%" PRIu64 " VERIFIED_WITHOUT_PRESENT=%" PRIu64,
               publications - verified, verified - accepted);
    else
        fputs(" GPU_COUNT_CHECK=fail", stdout);
    putchar('\n');
}
