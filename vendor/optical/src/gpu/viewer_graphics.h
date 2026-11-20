#ifndef PI4_VIEWER_GRAPHICS_H
#define PI4_VIEWER_GRAPHICS_H

#include <dxgi1_4.h>
#include <d3dcompiler.h>
#include <stdint.h>
#include <limits.h>

enum { VG_BUFFERS = 2, VG_DRAW_CONSTANTS = 8 };

/* The direct queue draws a full-screen triangle with one buffer SRV. */
typedef struct {
    HWND hwnd;
    UINT palette_mapping;
    float color_adjust[4]; /* hue turns, saturation scale, exposure gain, contrast */
    UINT width, height, image_width, image_height, current;
    ID3D12Device *device; /* borrowed from upload backend */
    IDXGISwapChain3 *swap;
    ID3D12CommandQueue *queue;
    ID3D12RootSignature *root;
    ID3D12PipelineState *pipeline;
    ID3D12DescriptorHeap *heap;
    ID3D12Resource *buffers[VG_BUFFERS];
    D3D12_CPU_DESCRIPTOR_HANDLE rtv[VG_BUFFERS];
    ID3D12CommandAllocator *alloc[VG_BUFFERS];
    ID3D12GraphicsCommandList *list;
    ID3D12Fence *fence;
    HANDLE event, latency;
    uint64_t issued, buffer_tick[VG_BUFFERS];
    int unfenced, has_latency_grant;
} ViewerGraphics;

/* Pixel-center coordinates come directly from the render target. The scissor
   includes only pixels whose translated source indices are in range. */
static const char vg_shader[] =
    "ByteAddressBuffer frame:register(t0);\n"
    "cbuffer Display:register(b0){uint nx;int x0;int y0;uint mapping;float4 adjust;}\n"
    "float4 vs(uint n:SV_VertexID):SV_Position{float2 uv=float2((n<<1)&2,n&2);"
    "return float4(uv.x*2-1,1-uv.y*2,0,1);}\n"
    /* Integer luma weights sum to 10000. The Binary midpoint test is exact
       on the packed raster. The gradients interpolate in source display RGB. */
    "float3 ramp4(float t,float3 a,float3 b,float3 c,float3 d){\n"
    "    float x=3.0*t;\n"
    "    if(x<1.0) return lerp(a,b,x);\n"
    "    if(x<2.0) return lerp(b,c,x-1.0);\n"
    "    return lerp(c,d,x-2.0);\n"
    "}\n"
    "float3 map_color(uint3 code,uint mode){\n"
    "    float3 original=float3(code)*(1.0f/255.0f);\n"
    "    if(mode==0u) return original;\n"
    "    uint y=2126u*code.r+7152u*code.g+722u*code.b;\n"
    "    float t=float(y)/2550000.0;\n"
    "    if(mode==1u) return ramp4(t,float3(0,0,0),float3(.55,.025,.08),float3(1,.34,.035),float3(1,.97,.72));\n"
    "    if(mode==2u) return ramp4(t,float3(.015,.035,.13),float3(.025,.22,.46),float3(.015,.67,.68),float3(.84,1,.96));\n"
    "    if(mode==3u){\n"
    "        float3 middle=float3(.96,.97,1);\n"
    "        if(t<.5) return lerp(float3(.055,.16,.50),middle,2.0*t);\n"
    "        return lerp(middle,float3(.74,.055,.065),2.0*t-1.0);\n"
    "    }\n"
    "    if(mode==4u) return t.xxx;\n"
    "    if(mode==5u) return (y<1275000u)?float3(1,1,1):float3(0,0,0);\n"
    "    return original;\n"
    "}\n"
    /* HSV hue/saturation operates on the verified 8-bit display colors.
       Exposure scales RGB before contrast about 0.5 and final range limiting. */
    "float3 recolor(float3 rgb){\n"
    "    if(adjust.x!=0.0 || adjust.y!=1.0){\n"
    "        float v=max(rgb.r,max(rgb.g,rgb.b));\n"
    "        float chroma=v-min(rgb.r,min(rgb.g,rgb.b));\n"
    "        if(chroma>0.0){\n"
    "            float sector;\n"
    "            if(v==rgb.r) sector=(rgb.g-rgb.b)/chroma;\n"
    "            else if(v==rgb.g) sector=2.0+(rgb.b-rgb.r)/chroma;\n"
    "            else sector=4.0+(rgb.r-rgb.g)/chroma;\n"
    "            float h=frac(sector/6.0+adjust.x);\n"
    "            float s=saturate((chroma/v)*adjust.y);\n"
    "            float3 phase=frac(h+float3(0.0,2.0/3.0,1.0/3.0));\n"
    "            float3 wheel=saturate(abs(phase*6.0-3.0)-1.0);\n"
    "            rgb=v*lerp(float3(1.0,1.0,1.0),wheel,s);\n"
    "        }\n"
    "    }\n"
    "    if(adjust.z!=1.0) rgb*=adjust.z;\n"
    "    if(adjust.w!=1.0) rgb=(rgb-0.5)*adjust.w+0.5;\n"
    "    return saturate(rgb);\n"
    "}\n"
    "float4 ps(float4 pos:SV_Position):SV_Target{"
    "uint2 xy=uint2(int2(pos.xy)-int2(x0,y0));"
    "uint ix=xy.y*nx+xy.x;uint word=frame.Load(ix*4u);"
    "uint3 rgb=uint3((word>>16u)&255u,(word>>8u)&255u,word&255u);"
    "return float4(recolor(map_color(rgb,mapping)),1.0f);}\n";

static int vg_error(const char *operation, HRESULT hr)
{
    fprintf(stderr, "VIEW_ERROR operation=%s HRESULT=0x%08lx\n", operation, (unsigned long)hr);
    return -1;
}

/* Integer division leaves an odd extra pixel on the right or bottom for both
   letterboxing and clipping. All sizes are bounded by the swapchain and grid. */
static RECT vg_visible_rect(const ViewerGraphics *v, LONG *x0, LONG *y0)
{
    *x0=((LONG)v->width-(LONG)v->image_width)/2;
    *y0=((LONG)v->height-(LONG)v->image_height)/2;
    LONG right=*x0+(LONG)v->image_width;
    LONG bottom=*y0+(LONG)v->image_height;
    RECT rect={*x0>0?*x0:0, *y0>0?*y0:0,
               right<(LONG)v->width?right:(LONG)v->width,
               bottom<(LONG)v->height?bottom:(LONG)v->height};
    return rect;
}

static void vg_report_mapping(const ViewerGraphics *v)
{
    LONG x0,y0;
    RECT r=vg_visible_rect(v,&x0,&y0);
    printf("PIXEL_MAPPING=1:1 SOURCE=%ux%u CLIENT=%ux%u VISIBLE_PX=%ldx%ld "
           "DEST_XY=%ld,%ld SOURCE_XY=%ld,%ld\n",
           v->image_width,v->image_height,v->width,v->height,
           r.right-r.left,r.bottom-r.top,r.left,r.top,r.left-x0,r.top-y0);
}

static HRESULT vg_compile(const char *entry, const char *target, ID3DBlob **out)
{
    ID3DBlob *error = NULL;
    HRESULT hr = D3DCompile(vg_shader, sizeof(vg_shader)-1, "qft-commutator-color", NULL, NULL, entry,
                            target, D3DCOMPILE_ENABLE_STRICTNESS, 0, out, &error);
    if (error) {
        if (FAILED(hr)) fwrite(ID3D10Blob_GetBufferPointer(error), 1,
                               ID3D10Blob_GetBufferSize(error), stderr);
        ID3D10Blob_Release(error);
    }
    return hr;
}

static HRESULT vg_make_pipeline(ViewerGraphics *v)
{
    D3D12_ROOT_PARAMETER parameter[2] = {0};
    parameter[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
    parameter[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    parameter[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    parameter[1].Constants.Num32BitValues = VG_DRAW_CONSTANTS;
    parameter[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    D3D12_ROOT_SIGNATURE_DESC desc = {0};
    desc.NumParameters = 2;
    desc.pParameters = parameter;
    ID3DBlob *root_blob = NULL, *errors = NULL, *vs = NULL, *ps = NULL;
    HRESULT hr = D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1,
                                            &root_blob, &errors);
    if (errors) {
        if (FAILED(hr)) fwrite(ID3D10Blob_GetBufferPointer(errors), 1,
                               ID3D10Blob_GetBufferSize(errors), stderr);
        ID3D10Blob_Release(errors);
    }
    if (SUCCEEDED(hr)) hr = ID3D12Device_CreateRootSignature(v->device, 0,
                ID3D10Blob_GetBufferPointer(root_blob), ID3D10Blob_GetBufferSize(root_blob),
                &IID_ID3D12RootSignature, (void **)&v->root);
    if (root_blob) ID3D10Blob_Release(root_blob);
    if (SUCCEEDED(hr)) hr = vg_compile("vs", "vs_5_0", &vs);
    if (SUCCEEDED(hr)) hr = vg_compile("ps", "ps_5_0", &ps);
    if (SUCCEEDED(hr)) {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC p = {0};
        p.pRootSignature = v->root;
        p.VS = (D3D12_SHADER_BYTECODE){ID3D10Blob_GetBufferPointer(vs), ID3D10Blob_GetBufferSize(vs)};
        p.PS = (D3D12_SHADER_BYTECODE){ID3D10Blob_GetBufferPointer(ps), ID3D10Blob_GetBufferSize(ps)};
        D3D12_RENDER_TARGET_BLEND_DESC *b = &p.BlendState.RenderTarget[0];
        b->SrcBlend = b->SrcBlendAlpha = D3D12_BLEND_ONE;
        b->DestBlend = b->DestBlendAlpha = D3D12_BLEND_ZERO;
        b->BlendOp = b->BlendOpAlpha = D3D12_BLEND_OP_ADD;
        b->LogicOp = D3D12_LOGIC_OP_NOOP;
        b->RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        p.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        p.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        p.RasterizerState.DepthClipEnable = TRUE;
        p.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
        p.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
        p.DepthStencilState.FrontFace = (D3D12_DEPTH_STENCILOP_DESC){
            D3D12_STENCIL_OP_KEEP,D3D12_STENCIL_OP_KEEP,D3D12_STENCIL_OP_KEEP,D3D12_COMPARISON_FUNC_ALWAYS};
        p.DepthStencilState.BackFace = p.DepthStencilState.FrontFace;
        p.SampleMask = UINT_MAX;
        p.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        p.NumRenderTargets = 1;
        p.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
        p.SampleDesc.Count = 1;
        hr = ID3D12Device_CreateGraphicsPipelineState(v->device, &p,
                         &IID_ID3D12PipelineState, (void **)&v->pipeline);
    }
    if (ps) ID3D10Blob_Release(ps);
    if (vs) ID3D10Blob_Release(vs);
    return hr;
}

static HRESULT vg_swapchain(ViewerGraphics *v)
{
    IDXGIFactory2 *factory = NULL;
    IDXGISwapChain1 *base = NULL;
    HRESULT hr = CreateDXGIFactory1(&IID_IDXGIFactory2, (void **)&factory);
    if (FAILED(hr)) return hr;
    DXGI_SWAP_CHAIN_DESC1 desc = {0};
    desc.Width = v->width;
    desc.Height = v->height;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = VG_BUFFERS;
    desc.SampleDesc.Count = 1;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    desc.Scaling = DXGI_SCALING_NONE;
    desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
    desc.Flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
    hr = IDXGIFactory2_CreateSwapChainForHwnd(factory, (IUnknown *)v->queue, v->hwnd,
                                                &desc, NULL, NULL, &base);
    if (SUCCEEDED(hr)) hr = IDXGISwapChain1_QueryInterface(base, &IID_IDXGISwapChain3,
                                                          (void **)&v->swap);
    if (SUCCEEDED(hr)) hr = IDXGIFactory2_MakeWindowAssociation(factory, v->hwnd, DXGI_MWA_NO_ALT_ENTER);
    if (base) IDXGISwapChain1_Release(base);
    IDXGIFactory2_Release(factory);
    if (FAILED(hr)) return hr;
    hr = IDXGISwapChain3_SetMaximumFrameLatency(v->swap, 1);
    if (SUCCEEDED(hr)) {
        v->latency = IDXGISwapChain3_GetFrameLatencyWaitableObject(v->swap);
        if (!v->latency) return E_FAIL;
    }
    return hr;
}

/* Caller invokes vg_close on partial initialization as well. */
static int vg_open(ViewerGraphics *v, ID3D12Device *device, HWND hwnd, unsigned nx, unsigned ny)
{
    memset(v, 0, sizeof(*v));
    RECT rect;
    if (!device || !hwnd || !nx || !ny || !GetClientRect(hwnd,&rect) ||
        rect.right<=rect.left || rect.bottom<=rect.top) {
        vg_error("window_bounds", E_INVALIDARG); return 0;
    }
    v->device = device;
    v->hwnd = hwnd;
    v->width = (UINT)(rect.right-rect.left);
    v->height = (UINT)(rect.bottom-rect.top);
    v->image_width = nx;
    v->image_height = ny;
    D3D12_COMMAND_QUEUE_DESC queue = {0};
    queue.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    HRESULT hr = ID3D12Device_CreateCommandQueue(device, &queue, &IID_ID3D12CommandQueue, (void **)&v->queue);
    if (FAILED(hr)) { vg_error("CreateGraphicsQueue",hr); return 0; }
    hr = vg_swapchain(v);
    if (FAILED(hr)) { vg_error("CreateWindowSwapchain",hr); return 0; }
    hr = vg_make_pipeline(v);
    if (FAILED(hr)) { vg_error("CreateViewerPipeline",hr); return 0; }
    D3D12_DESCRIPTOR_HEAP_DESC heap = {0};
    heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    heap.NumDescriptors = VG_BUFFERS;
    hr = ID3D12Device_CreateDescriptorHeap(device, &heap, &IID_ID3D12DescriptorHeap, (void **)&v->heap);
    if (FAILED(hr)) { vg_error("CreateRTVHeap",hr); return 0; }
    D3D12_CPU_DESCRIPTOR_HANDLE slot;
#ifdef __MINGW32__
    v->heap->lpVtbl->GetCPUDescriptorHandleForHeapStart(v->heap, &slot);
#else
    slot = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(v->heap);
#endif
    const UINT stride = ID3D12Device_GetDescriptorHandleIncrementSize(device,D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    for (int i=0; i<VG_BUFFERS; ++i) {
        hr = IDXGISwapChain3_GetBuffer(v->swap, (UINT)i, &IID_ID3D12Resource, (void **)&v->buffers[i]);
        if (FAILED(hr)) { vg_error("GetBackBuffer",hr); return 0; }
        v->rtv[i] = slot;
        ID3D12Device_CreateRenderTargetView(device,v->buffers[i],NULL,slot);
        slot.ptr += stride;
        hr = ID3D12Device_CreateCommandAllocator(device,D3D12_COMMAND_LIST_TYPE_DIRECT,
                          &IID_ID3D12CommandAllocator,(void **)&v->alloc[i]);
        if (FAILED(hr)) { vg_error("CreateGraphicsAllocator",hr); return 0; }
    }
    hr = ID3D12Device_CreateCommandList(device,0,D3D12_COMMAND_LIST_TYPE_DIRECT,
            v->alloc[0],v->pipeline,&IID_ID3D12GraphicsCommandList,(void **)&v->list);
    if (SUCCEEDED(hr)) hr = ID3D12GraphicsCommandList_Close(v->list);
    if (FAILED(hr)) { vg_error("CreateGraphicsList",hr); return 0; }
    hr = ID3D12Device_CreateFence(device,0,D3D12_FENCE_FLAG_NONE,&IID_ID3D12Fence,(void **)&v->fence);
    if (FAILED(hr)) { vg_error("CreateGraphicsFence",hr); return 0; }
    v->event = CreateEventW(NULL,FALSE,FALSE,NULL);
    if (!v->event) { vg_error("CreateGraphicsEvent",HRESULT_FROM_WIN32(GetLastError())); return 0; }
    return 1;
}

static int vg_ready(ViewerGraphics *v)
{
    if (IsIconic(v->hwnd) || !IsWindowVisible(v->hwnd)) return 0;
    uint64_t done = ID3D12Fence_GetCompletedValue(v->fence);
    if (done==UINT64_MAX) return vg_error("graphics_device_removed",DXGI_ERROR_DEVICE_REMOVED);
    RECT client;
    if (!GetClientRect(v->hwnd,&client)) return vg_error("client_bounds",HRESULT_FROM_WIN32(GetLastError()));
    UINT width=(UINT)(client.right-client.left),height=(UINT)(client.bottom-client.top);
    if (!width || !height) return 0;
    if (width!=v->width || height!=v->height) {
        if (done<v->issued) return 0;
        for (int i=0;i<VG_BUFFERS;++i) {
            ID3D12Resource_Release(v->buffers[i]);
            v->buffers[i]=NULL;
        }
        HRESULT hr=IDXGISwapChain3_ResizeBuffers(v->swap,VG_BUFFERS,width,height,
                DXGI_FORMAT_UNKNOWN,DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT);
        if (FAILED(hr)) return vg_error("resize_backbuffers",hr);
        for (int i=0;i<VG_BUFFERS;++i) {
            hr=IDXGISwapChain3_GetBuffer(v->swap,(UINT)i,&IID_ID3D12Resource,(void **)&v->buffers[i]);
            if (FAILED(hr)) return vg_error("resized_backbuffer",hr);
            ID3D12Device_CreateRenderTargetView(v->device,v->buffers[i],NULL,v->rtv[i]);
        }
        v->width=width;
        v->height=height;
        vg_report_mapping(v);
    }
    v->current = IDXGISwapChain3_GetCurrentBackBufferIndex(v->swap);
    if (v->current >= VG_BUFFERS) return vg_error("back_buffer_index",E_FAIL);
    if (done < v->buffer_tick[v->current]) return 0;
    if (!v->has_latency_grant) {
        DWORD w = WaitForSingleObject(v->latency,0);
        if (w==WAIT_TIMEOUT) return 0;
        if (w!=WAIT_OBJECT_0) return vg_error("frame_latency_wait",HRESULT_FROM_WIN32(GetLastError()));
        v->has_latency_grant = 1;
    }
    return 1;
}

static D3D12_RESOURCE_BARRIER vg_transition(ID3D12Resource *resource,
                   D3D12_RESOURCE_STATES before,D3D12_RESOURCE_STATES after)
{
    D3D12_RESOURCE_BARRIER b = {0};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = resource;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = before;
    b.Transition.StateAfter = after;
    return b;
}

static int vg_draw(ViewerGraphics *v, ID3D12Resource *source, ID3D12Fence *copy_fence,
                   uint64_t copy_tick, uint64_t *draw_tick, long long *present_qpc)
{
    *draw_tick = 0;
    const UINT i = v->current;
    ID3D12GraphicsCommandList *l = v->list;
    HRESULT hr = ID3D12CommandAllocator_Reset(v->alloc[i]);
    if (SUCCEEDED(hr)) hr = ID3D12GraphicsCommandList_Reset(l,v->alloc[i],v->pipeline);
    if (FAILED(hr)) return vg_error("ResetGraphicsList",hr);
    D3D12_RESOURCE_BARRIER in[2] = {
        vg_transition(source,D3D12_RESOURCE_STATE_COMMON,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE),
        vg_transition(v->buffers[i],D3D12_RESOURCE_STATE_PRESENT,D3D12_RESOURCE_STATE_RENDER_TARGET)};
    D3D12_RESOURCE_BARRIER out[2] = {
        vg_transition(source,D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,D3D12_RESOURCE_STATE_COMMON),
        vg_transition(v->buffers[i],D3D12_RESOURCE_STATE_RENDER_TARGET,D3D12_RESOURCE_STATE_PRESENT)};
    ID3D12GraphicsCommandList_ResourceBarrier(l,2,in);
    D3D12_VIEWPORT vp = {0,0,(float)v->width,(float)v->height,0,1};
    LONG x0,y0;
    RECT scissor=vg_visible_rect(v,&x0,&y0);
    if (v->image_width<v->width || v->image_height<v->height) {
        const float black[4]={0,0,0,1};
        ID3D12GraphicsCommandList_ClearRenderTargetView(l,v->rtv[i],black,0,NULL);
    }
    ID3D12GraphicsCommandList_RSSetViewports(l,1,&vp);
    ID3D12GraphicsCommandList_RSSetScissorRects(l,1,&scissor);
    ID3D12GraphicsCommandList_OMSetRenderTargets(l,1,&v->rtv[i],FALSE,NULL);
    ID3D12GraphicsCommandList_SetGraphicsRootSignature(l,v->root);
    ID3D12GraphicsCommandList_SetGraphicsRootShaderResourceView(l,0,ID3D12Resource_GetGPUVirtualAddress(source));
    const UINT shape[4]={v->image_width,(UINT)x0,(UINT)y0,v->palette_mapping};
    ID3D12GraphicsCommandList_SetGraphicsRoot32BitConstants(l,1,4,shape,0);
    ID3D12GraphicsCommandList_SetGraphicsRoot32BitConstants(l,1,4,v->color_adjust,4);
    ID3D12GraphicsCommandList_IASetPrimitiveTopology(l,D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D12GraphicsCommandList_DrawInstanced(l,3,1,0,0);
    ID3D12GraphicsCommandList_ResourceBarrier(l,2,out);
    hr = ID3D12GraphicsCommandList_Close(l);
    if (FAILED(hr)) return vg_error("CloseGraphicsList",hr);
    hr = ID3D12CommandQueue_Wait(v->queue,copy_fence,copy_tick);
    if (FAILED(hr)) return vg_error("WaitForUploadOnGraphicsQueue",hr);
    ID3D12CommandList *lists[] = {(ID3D12CommandList *)l};
    ID3D12CommandQueue_ExecuteCommandLists(v->queue,1,lists);
    v->unfenced = 1;
    *draw_tick = UINT64_MAX;
    HRESULT present = IDXGISwapChain3_Present(v->swap,0,DXGI_PRESENT_DO_NOT_WAIT);
    if (present == S_OK) {
        LARGE_INTEGER accepted;
        QueryPerformanceCounter(&accepted);
        *present_qpc = accepted.QuadPart;
    }
    hr = ID3D12CommandQueue_Signal(v->queue,v->fence,v->issued+1);
    if (FAILED(hr)) return vg_error("SignalGraphicsFence",hr);
    v->unfenced = 0;
    *draw_tick = ++v->issued;
    v->buffer_tick[i] = v->issued;
    if (present == DXGI_ERROR_WAS_STILL_DRAWING) return 0;
    v->has_latency_grant = 0;
    if (FAILED(present)) return vg_error("Present",present);
    return present==S_OK;
}

/* A live timeout leaves ownership with the caller through process exit. */
static int vg_quiesce(ViewerGraphics *v)
{
    if (!v->issued && !v->unfenced) return 1;
    if (v->unfenced) {
        HRESULT hr = ID3D12CommandQueue_Signal(v->queue,v->fence,v->issued+1);
        if (FAILED(hr)) return FAILED(ID3D12Device_GetDeviceRemovedReason(v->device));
        ++v->issued;
        v->unfenced = 0;
    }
    uint64_t done = ID3D12Fence_GetCompletedValue(v->fence);
    if (done==UINT64_MAX || done>=v->issued) return 1;
    HRESULT hr = ID3D12Fence_SetEventOnCompletion(v->fence,v->issued,v->event);
    if (SUCCEEDED(hr) && WaitForSingleObject(v->event,5000)==WAIT_OBJECT_0) {
        done = ID3D12Fence_GetCompletedValue(v->fence);
        if (done==UINT64_MAX || done>=v->issued) return 1;
    }
    return FAILED(ID3D12Device_GetDeviceRemovedReason(v->device));
}

static void vg_close(ViewerGraphics *v)
{
    if (!vg_quiesce(v)) return;
    if (v->event) CloseHandle(v->event);
    if (v->latency) CloseHandle(v->latency);
    if (v->list) ID3D12GraphicsCommandList_Release(v->list);
    for (int i=0; i<VG_BUFFERS; ++i) {
        if (v->alloc[i]) ID3D12CommandAllocator_Release(v->alloc[i]);
        if (v->buffers[i]) ID3D12Resource_Release(v->buffers[i]);
    }
    if (v->heap) ID3D12DescriptorHeap_Release(v->heap);
    if (v->pipeline) ID3D12PipelineState_Release(v->pipeline);
    if (v->root) ID3D12RootSignature_Release(v->root);
    if (v->swap) IDXGISwapChain3_Release(v->swap);
    if (v->fence) ID3D12Fence_Release(v->fence);
    if (v->queue) ID3D12CommandQueue_Release(v->queue);
    memset(v,0,sizeof(*v));
}

#endif
