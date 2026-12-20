// d3d12probe - minimal headless D3D12 validation over vkd3d-proton + Turnip.
// T1: DXGI adapter enumeration -> D3D12CreateDevice(FL11_0) -> command queue/allocator/list
//     -> committed UPLOAD/DEFAULT/READBACK buffers (4096 B) -> CopyBufferRegion + barrier
//     -> ExecuteCommandLists -> fence signal + SetEventOnCompletion wait (15 s)
//     -> Map readback and verify 1024 u32 pattern.
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <d3dcompiler.h>
#include <stdio.h>
#include <string.h>

static int g_pass = 0, g_fail = 0;

static void print_addr(void *a)
{
    HMODULE m = nullptr;
    char name[MAX_PATH] = "?";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCSTR)a, &m)) {
        GetModuleFileNameA(m, name, sizeof(name));
    }
    const char *base = strrchr(name, '\\');
    printf("  %s+0x%llx\n", base ? base + 1 : name, (unsigned long long)((char *)a - (char *)m));
}

static LONG WINAPI crash_handler(EXCEPTION_POINTERS *ep)
{
    printf("EXCEPTION %08lx at", (unsigned long)ep->ExceptionRecord->ExceptionCode);
    print_addr(ep->ExceptionRecord->ExceptionAddress);
    if (ep->ExceptionRecord->NumberParameters >= 2) {
        printf("  access %llu addr %llx\n", (unsigned long long)ep->ExceptionRecord->ExceptionInformation[0],
               (unsigned long long)ep->ExceptionRecord->ExceptionInformation[1]);
    }
    CONTEXT c = *ep->ContextRecord;
    for (int i = 0; i < 48 && c.Pc; i++) {
        print_addr((void *)c.Pc);
        DWORD64 image = 0;
        PRUNTIME_FUNCTION f = RtlLookupFunctionEntry(c.Pc, &image, nullptr);
        if (!f) {
            c.Pc = c.Lr;
            c.Lr = 0;
            continue;
        }
        void *handler_data;
        DWORD64 frame;
        RtlVirtualUnwind(UNW_FLAG_NHANDLER, image, c.Pc, f, &c, &handler_data, &frame, nullptr);
    }
    fflush(stdout);
    return EXCEPTION_CONTINUE_SEARCH;
}

static void result(const char *name, bool ok)
{
    printf("-- %s -> %s\n", name, ok ? "PASS" : "FAIL");
    if (ok) g_pass++; else g_fail++;
    fflush(stdout);
}

static D3D12_HEAP_PROPERTIES heap_props(D3D12_HEAP_TYPE type)
{
    D3D12_HEAP_PROPERTIES p = {};
    p.Type = type;
    return p;
}

static D3D12_RESOURCE_DESC buf_desc(UINT64 size)
{
    D3D12_RESOURCE_DESC d = {};
    d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    d.Alignment = 0;
    d.Width = size;
    d.Height = 1;
    d.DepthOrArraySize = 1;
    d.MipLevels = 1;
    d.Format = DXGI_FORMAT_UNKNOWN;
    d.SampleDesc.Count = 1;
    d.SampleDesc.Quality = 0;
    d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    d.Flags = D3D12_RESOURCE_FLAG_NONE;
    return d;
}

static bool test_compute(ID3D12Device *device, ID3D12CommandQueue *queue,
                         ID3D12CommandAllocator *alloc, ID3D12GraphicsCommandList *list,
                         ID3D12Fence *fence, HANDLE ev)
{
    static const char *hlsl =
        "RWStructuredBuffer<uint> dst : register(u0);\n"
        "[numthreads(16,1,1)]\n"
        "void main(uint3 dtid : SV_DispatchThreadID)\n"
        "{\n"
        "    dst[dtid.x] = (dtid.x * 2654435761u) ^ 0x12345678u;\n"
        "}\n";
    ID3DBlob *cs = nullptr, *err = nullptr, *sig = nullptr;
    ID3D12RootSignature *rootsig = nullptr;
    ID3D12DescriptorHeap *heap = nullptr;
    ID3D12PipelineState *pso = nullptr;
    ID3D12Resource *uav = nullptr, *rb = nullptr;
    bool ok = false;
    int mismatches = -1;
    DWORD wait_res = WAIT_FAILED;
    ULONGLONG t0 = 0;

    HRESULT hr = D3DCompile(hlsl, strlen(hlsl), "t2_cs.hlsl", nullptr, nullptr, "main", "cs_5_0",
                            D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &cs, &err);
    printf("T2 D3DCompile hr=%08lx cs=%p size=%llu\n", (unsigned long)hr, (void *)cs,
           cs ? (unsigned long long)cs->GetBufferSize() : 0ULL);
    if (err) {
        printf("  D3DCompile msg: %.*s\n", (int)err->GetBufferSize(), (const char *)err->GetBufferPointer());
        err->Release();
        err = nullptr;
    }
    if (FAILED(hr) || !cs) goto done;

    {
        D3D12_DESCRIPTOR_RANGE range = {};
        range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
        range.NumDescriptors = 1;
        range.BaseShaderRegister = 0;
        range.RegisterSpace = 0;
        range.OffsetInDescriptorsFromTableStart = 0;
        D3D12_ROOT_PARAMETER param = {};
        param.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        param.DescriptorTable.NumDescriptorRanges = 1;
        param.DescriptorTable.pDescriptorRanges = &range;
        param.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        D3D12_ROOT_SIGNATURE_DESC rsdesc = {};
        rsdesc.NumParameters = 1;
        rsdesc.pParameters = &param;
        rsdesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_NONE;
        hr = D3D12SerializeRootSignature(&rsdesc, D3D_ROOT_SIGNATURE_VERSION_1_0, &sig, &err);
        printf("T2 D3D12SerializeRootSignature hr=%08lx sig=%p size=%llu\n", (unsigned long)hr, (void *)sig,
               sig ? (unsigned long long)sig->GetBufferSize() : 0ULL);
        if (err) {
            printf("  serialize msg: %.*s\n", (int)err->GetBufferSize(), (const char *)err->GetBufferPointer());
            err->Release();
            err = nullptr;
        }
        if (FAILED(hr) || !sig) goto done;
        hr = device->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(), IID_PPV_ARGS(&rootsig));
        printf("T2 CreateRootSignature hr=%08lx rs=%p\n", (unsigned long)hr, (void *)rootsig);
        if (FAILED(hr) || !rootsig) goto done;
    }

    {
        D3D12_DESCRIPTOR_HEAP_DESC hd = {};
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
        hd.NumDescriptors = 1;
        hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        hr = device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&heap));
        printf("T2 CreateDescriptorHeap hr=%08lx heap=%p\n", (unsigned long)hr, (void *)heap);
        if (FAILED(hr) || !heap) goto done;
    }

    {
        D3D12_COMPUTE_PIPELINE_STATE_DESC cd = {};
        cd.pRootSignature = rootsig;
        cd.CS.pShaderBytecode = cs->GetBufferPointer();
        cd.CS.BytecodeLength = cs->GetBufferSize();
        hr = device->CreateComputePipelineState(&cd, IID_PPV_ARGS(&pso));
        printf("T2 CreateComputePipelineState hr=%08lx pso=%p\n", (unsigned long)hr, (void *)pso);
        if (FAILED(hr) || !pso) goto done;
    }

    {
        D3D12_HEAP_PROPERTIES hp = heap_props(D3D12_HEAP_TYPE_DEFAULT);
        D3D12_RESOURCE_DESC rd = buf_desc(4096);
        rd.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        hr = device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd,
                D3D12_RESOURCE_STATE_UNORDERED_ACCESS, nullptr, IID_PPV_ARGS(&uav));
        printf("T2 CreateCommittedResource(uav) hr=%08lx res=%p\n", (unsigned long)hr, (void *)uav);
        if (FAILED(hr) || !uav) goto done;

        hp = heap_props(D3D12_HEAP_TYPE_READBACK);
        rd = buf_desc(4096);
        rd.Flags = D3D12_RESOURCE_FLAG_NONE;
        hr = device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd,
                D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&rb));
        printf("T2 CreateCommittedResource(readback) hr=%08lx res=%p\n", (unsigned long)hr, (void *)rb);
        if (FAILED(hr) || !rb) goto done;

        D3D12_UNORDERED_ACCESS_VIEW_DESC ud = {};
        ud.Format = DXGI_FORMAT_UNKNOWN;
        ud.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
        ud.Buffer.FirstElement = 0;
        ud.Buffer.NumElements = 1024;
        ud.Buffer.StructureByteStride = 4;
        ud.Buffer.Flags = D3D12_BUFFER_UAV_FLAG_NONE;
        device->CreateUnorderedAccessView(uav, nullptr, &ud, heap->GetCPUDescriptorHandleForHeapStart());
        printf("T2 CreateUnorderedAccessView ok\n");
    }

    hr = alloc->Reset();
    printf("T2 alloc->Reset hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) goto done;
    hr = list->Reset(alloc, pso);
    printf("T2 list->Reset hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) goto done;
    list->SetComputeRootSignature(rootsig);
    {
        ID3D12DescriptorHeap *heaps[] = { heap };
        list->SetDescriptorHeaps(1, heaps);
    }
    list->SetComputeRootDescriptorTable(0, heap->GetGPUDescriptorHandleForHeapStart());
    list->Dispatch(64, 1, 1);
    printf("T2 Dispatch(64,1,1) ok\n");
    {
        D3D12_RESOURCE_BARRIER b = {};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource = uav;
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        b.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
        b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        list->ResourceBarrier(1, &b);
        printf("T2 ResourceBarrier(UAV->COPY_SOURCE) ok\n");
    }
    list->CopyBufferRegion(rb, 0, uav, 0, 4096);
    printf("T2 CopyBufferRegion(uav->readback) ok\n");
    hr = list->Close();
    printf("T2 list->Close hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) goto done;

    t0 = GetTickCount64();
    queue->ExecuteCommandLists(1, (ID3D12CommandList *const *)&list);
    printf("T2 ExecuteCommandLists ok\n");
    hr = queue->Signal(fence, 2);
    printf("T2 queue->Signal hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) goto done;
    hr = fence->SetEventOnCompletion(2, ev);
    printf("T2 SetEventOnCompletion hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) goto done;
    wait_res = WaitForSingleObject(ev, 15000);
    printf("T2 WaitForSingleObject res=%lu elapsed_ms=%llu completed=%llu\n",
           (unsigned long)wait_res, (unsigned long long)(GetTickCount64() - t0),
           (unsigned long long)fence->GetCompletedValue());
    if (wait_res != WAIT_OBJECT_0) goto done;

    {
        void *p = nullptr;
        D3D12_RANGE rr = {0, 4096};
        hr = rb->Map(0, &rr, &p);
        printf("T2 readback->Map hr=%08lx ptr=%p\n", (unsigned long)hr, p);
        if (FAILED(hr) || !p) goto done;
        UINT32 *u = (UINT32 *)p;
        mismatches = 0;
        for (UINT32 i = 0; i < 1024; i++) {
            UINT32 want = (i * 2654435761u) ^ 0x12345678u;
            if (u[i] != want) {
                if (mismatches < 8)
                    printf("  T2 mismatch[%u] got=%08x want=%08x\n", i, u[i], want);
                mismatches++;
            }
            if (i < 4) printf("  T2 sample[%u]=%08x\n", i, u[i]);
        }
        printf("T2 mismatches=%d/1024\n", mismatches);
        rb->Unmap(0, nullptr);
    }
    ok = (mismatches == 0);

done:
    if (rb) rb->Release();
    if (uav) uav->Release();
    if (pso) pso->Release();
    if (heap) heap->Release();
    if (rootsig) rootsig->Release();
    if (sig) sig->Release();
    if (cs) cs->Release();
    if (err) err->Release();
    result("T2", ok);
    return ok;
}

static D3D12_RESOURCE_DESC tex2d_desc(UINT64 w, UINT64 h, DXGI_FORMAT fmt, D3D12_RESOURCE_FLAGS flags)
{
    D3D12_RESOURCE_DESC d = {};
    d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    d.Alignment = 0;
    d.Width = w;
    d.Height = (UINT)h;
    d.DepthOrArraySize = 1;
    d.MipLevels = 1;
    d.Format = fmt;
    d.SampleDesc.Count = 1;
    d.SampleDesc.Quality = 0;
    d.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    d.Flags = flags;
    return d;
}

// T3: graphics pipeline + render target clear/draw + texture readback.
static bool test_graphics(ID3D12Device *device, ID3D12CommandQueue *queue,
                          ID3D12CommandAllocator *alloc, ID3D12GraphicsCommandList *list,
                          ID3D12Fence *fence, HANDLE ev)
{
    static const char *vs_hlsl =
        "struct V2O { float4 pos : SV_Position; float4 col : COLOR; };\n"
        "V2O vs_main(uint vid : SV_VertexID)\n"
        "{\n"
        "    float2 p;\n"
        "    if (vid == 0) p = float2(-1.0, -1.0);\n"
        "    else if (vid == 1) p = float2(-1.0, 3.0);\n"
        "    else p = float2(3.0, -1.0);\n"
        "    V2O o;\n"
        "    o.pos = float4(p, 0.0, 1.0);\n"
        "    o.col = float4(0.25, 0.5, 0.75, 1.0);\n"
        "    return o;\n"
        "}\n";
    static const char *ps_hlsl =
        "struct V2O { float4 pos : SV_Position; float4 col : COLOR; };\n"
        "float4 ps_main(V2O i) : SV_Target\n"
        "{\n"
        "    return i.col;\n"
        "}\n";
    const UINT W = 64, H = 64, ROWPITCH = 256;
    ID3DBlob *vs = nullptr, *ps = nullptr, *err = nullptr, *sig = nullptr;
    ID3D12RootSignature *rootsig = nullptr;
    ID3D12DescriptorHeap *rtvheap = nullptr;
    ID3D12PipelineState *pso = nullptr;
    ID3D12Resource *rtvres = nullptr, *rb = nullptr;
    bool ok = false;
    int mismatches = -1;
    DWORD wait_res = WAIT_FAILED;
    ULONGLONG t0 = 0;
    HRESULT hr;

    hr = D3DCompile(vs_hlsl, strlen(vs_hlsl), "t3_vs.hlsl", nullptr, nullptr, "vs_main", "vs_5_0",
                    D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &vs, &err);
    printf("T3 D3DCompile(vs) hr=%08lx size=%llu\n", (unsigned long)hr,
           vs ? (unsigned long long)vs->GetBufferSize() : 0ULL);
    if (err) {
        printf("  vs msg: %.*s\n", (int)err->GetBufferSize(), (const char *)err->GetBufferPointer());
        err->Release(); err = nullptr;
    }
    if (FAILED(hr) || !vs) goto done;
    hr = D3DCompile(ps_hlsl, strlen(ps_hlsl), "t3_ps.hlsl", nullptr, nullptr, "ps_main", "ps_5_0",
                    D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &ps, &err);
    printf("T3 D3DCompile(ps) hr=%08lx size=%llu\n", (unsigned long)hr,
           ps ? (unsigned long long)ps->GetBufferSize() : 0ULL);
    if (err) {
        printf("  ps msg: %.*s\n", (int)err->GetBufferSize(), (const char *)err->GetBufferPointer());
        err->Release(); err = nullptr;
    }
    if (FAILED(hr) || !ps) goto done;

    {
        D3D12_ROOT_SIGNATURE_DESC rsdesc = {};
        rsdesc.NumParameters = 0;
        rsdesc.pParameters = nullptr;
        rsdesc.NumStaticSamplers = 0;
        rsdesc.pStaticSamplers = nullptr;
        rsdesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
        hr = D3D12SerializeRootSignature(&rsdesc, D3D_ROOT_SIGNATURE_VERSION_1_0, &sig, &err);
        printf("T3 D3D12SerializeRootSignature hr=%08lx size=%llu\n", (unsigned long)hr,
               sig ? (unsigned long long)sig->GetBufferSize() : 0ULL);
        if (err) {
            printf("  serialize msg: %.*s\n", (int)err->GetBufferSize(), (const char *)err->GetBufferPointer());
            err->Release(); err = nullptr;
        }
        if (FAILED(hr) || !sig) goto done;
        hr = device->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(), IID_PPV_ARGS(&rootsig));
        printf("T3 CreateRootSignature hr=%08lx rs=%p\n", (unsigned long)hr, (void *)rootsig);
        if (FAILED(hr) || !rootsig) goto done;
    }

    {
        D3D12_DESCRIPTOR_HEAP_DESC hd = {};
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        hd.NumDescriptors = 1;
        hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
        hr = device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&rtvheap));
        printf("T3 CreateDescriptorHeap(rtv) hr=%08lx heap=%p\n", (unsigned long)hr, (void *)rtvheap);
        if (FAILED(hr) || !rtvheap) goto done;
    }

    {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC pd = {};
        pd.pRootSignature = rootsig;
        pd.VS.pShaderBytecode = vs->GetBufferPointer();
        pd.VS.BytecodeLength = vs->GetBufferSize();
        pd.PS.pShaderBytecode = ps->GetBufferPointer();
        pd.PS.BytecodeLength = ps->GetBufferSize();
        pd.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        pd.SampleMask = UINT_MAX;
        pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        pd.RasterizerState.DepthClipEnable = TRUE;
        pd.DepthStencilState.DepthEnable = FALSE;
        pd.DepthStencilState.StencilEnable = FALSE;
        pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        pd.NumRenderTargets = 1;
        pd.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
        pd.DSVFormat = DXGI_FORMAT_UNKNOWN;
        pd.SampleDesc.Count = 1;
        hr = device->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&pso));
        printf("T3 CreateGraphicsPipelineState hr=%08lx pso=%p\n", (unsigned long)hr, (void *)pso);
        if (FAILED(hr) || !pso) goto done;
    }

    {
        D3D12_HEAP_PROPERTIES hp = heap_props(D3D12_HEAP_TYPE_DEFAULT);
        D3D12_RESOURCE_DESC rd = tex2d_desc(W, H, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
        hr = device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd,
                D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr, IID_PPV_ARGS(&rtvres));
        printf("T3 CreateCommittedResource(rtv) hr=%08lx res=%p\n", (unsigned long)hr, (void *)rtvres);
        if (FAILED(hr) || !rtvres) goto done;

        hp = heap_props(D3D12_HEAP_TYPE_READBACK);
        D3D12_RESOURCE_DESC bd = buf_desc(ROWPITCH * H);
        hr = device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd,
                D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&rb));
        printf("T3 CreateCommittedResource(readback) hr=%08lx res=%p\n", (unsigned long)hr, (void *)rb);
        if (FAILED(hr) || !rb) goto done;

        device->CreateRenderTargetView(rtvres, nullptr, rtvheap->GetCPUDescriptorHandleForHeapStart());
        printf("T3 CreateRenderTargetView ok\n");
    }

    hr = alloc->Reset();
    printf("T3 alloc->Reset hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) goto done;
    hr = list->Reset(alloc, pso);
    printf("T3 list->Reset hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) goto done;
    list->SetGraphicsRootSignature(rootsig);
    list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    printf("T3 IASetPrimitiveTopology(TRIANGLELIST) ok\n");
    {
        D3D12_CPU_DESCRIPTOR_HANDLE rtv = rtvheap->GetCPUDescriptorHandleForHeapStart();
        list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
    }
    {
        D3D12_VIEWPORT vp = {0.0f, 0.0f, (float)W, (float)H, 0.0f, 1.0f};
        D3D12_RECT sc = {0, 0, (LONG)W, (LONG)H};
        list->RSSetViewports(1, &vp);
        list->RSSetScissorRects(1, &sc);
    }
    {
        const float clear[4] = {1.0f, 0.0f, 0.0f, 1.0f};
        list->ClearRenderTargetView(rtvheap->GetCPUDescriptorHandleForHeapStart(), clear, 0, nullptr);
        printf("T3 ClearRenderTargetView ok\n");
    }
    list->SetPipelineState(pso);
    list->DrawInstanced(3, 1, 0, 0);
    printf("T3 DrawInstanced(3,1) ok\n");
    {
        D3D12_RESOURCE_BARRIER b = {};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource = rtvres;
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
        b.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
        b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        list->ResourceBarrier(1, &b);
    }
    {
        D3D12_TEXTURE_COPY_LOCATION src = {};
        src.pResource = rtvres;
        src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        src.SubresourceIndex = 0;
        D3D12_TEXTURE_COPY_LOCATION dst = {};
        dst.pResource = rb;
        dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        dst.PlacedFootprint.Offset = 0;
        dst.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        dst.PlacedFootprint.Footprint.Width = W;
        dst.PlacedFootprint.Footprint.Height = H;
        dst.PlacedFootprint.Footprint.Depth = 1;
        dst.PlacedFootprint.Footprint.RowPitch = ROWPITCH;
        list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        printf("T3 CopyTextureRegion(rtv->readback) ok\n");
    }
    hr = list->Close();
    printf("T3 list->Close hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) goto done;

    t0 = GetTickCount64();
    queue->ExecuteCommandLists(1, (ID3D12CommandList *const *)&list);
    printf("T3 ExecuteCommandLists ok\n");
    hr = queue->Signal(fence, 3);
    printf("T3 queue->Signal hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) goto done;
    hr = fence->SetEventOnCompletion(3, ev);
    printf("T3 SetEventOnCompletion hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) goto done;
    wait_res = WaitForSingleObject(ev, 15000);
    printf("T3 WaitForSingleObject res=%lu elapsed_ms=%llu completed=%llu\n",
           (unsigned long)wait_res, (unsigned long long)(GetTickCount64() - t0),
           (unsigned long long)fence->GetCompletedValue());
    if (wait_res != WAIT_OBJECT_0) goto done;

    {
        void *p = nullptr;
        D3D12_RANGE rr = {0, ROWPITCH * H};
        hr = rb->Map(0, &rr, &p);
        printf("T3 readback->Map hr=%08lx ptr=%p\n", (unsigned long)hr, p);
        if (FAILED(hr) || !p) goto done;
        const UINT32 want = 0xFFBF8040u; /* R=64 G=128 B=191 A=255 */
        mismatches = 0;
        for (UINT y = 0; y < H; y++) {
            const UINT32 *row = (const UINT32 *)((const BYTE *)p + y * ROWPITCH);
            for (UINT x = 0; x < W; x++) {
                if (row[x] != want) {
                    if (mismatches < 8)
                        printf("  T3 mismatch[%u,%u] got=%08x want=%08x\n", x, y, row[x], want);
                    mismatches++;
                }
                if (y == 0 && x < 4) printf("  T3 sample[%u,%u]=%08x\n", x, y, row[x]);
            }
        }
        printf("T3 mismatches=%d/%u\n", mismatches, W * H);
        rb->Unmap(0, nullptr);
    }
    ok = (mismatches == 0);

done:
    if (rb) rb->Release();
    if (rtvres) rtvres->Release();
    if (pso) pso->Release();
    if (rtvheap) rtvheap->Release();
    if (rootsig) rootsig->Release();
    if (sig) sig->Release();
    if (ps) ps->Release();
    if (vs) vs->Release();
    if (err) err->Release();
    result("T3", ok);
    return ok;
}

// T4: swapchain + render to backbuffer + readback verify + Present.
static bool test_swapchain(ID3D12Device *device, ID3D12CommandQueue *queue,
                           ID3D12CommandAllocator *alloc, ID3D12GraphicsCommandList *list,
                           ID3D12Fence *fence, HANDLE ev, IDXGIFactory4 *factory)
{
    const UINT W = 64, H = 64, ROWPITCH = 256;
    static const char *wcname = "D3D12ProbeSwapWnd";
    IDXGISwapChain1 *swapchain = nullptr;
    ID3D12Resource *bb = nullptr, *rb = nullptr;
    ID3D12DescriptorHeap *rtvheap = nullptr;
    HWND hwnd = nullptr;
    bool ok = false;
    int mismatches = -1;
    DWORD wait_res = WAIT_FAILED;
    ULONGLONG t0 = 0;
    HRESULT hr;

    WNDCLASSEXA wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = DefWindowProcA;
    wc.hInstance = GetModuleHandleA(nullptr);
    wc.lpszClassName = wcname;
    ATOM at = RegisterClassExA(&wc);
    printf("T4 RegisterClassExA atom=%u err=%lu\n", (unsigned)at, (unsigned long)GetLastError());
    hwnd = CreateWindowExA(0, wcname, "D3D12Probe", WS_OVERLAPPEDWINDOW,
                           0, 0, 160, 160, nullptr, nullptr, wc.hInstance, nullptr);
    printf("T4 CreateWindowExA hwnd=%p err=%lu\n", (void *)hwnd, (unsigned long)GetLastError());
    if (!hwnd) goto done;
    ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    UpdateWindow(hwnd);

    {
        DXGI_SWAP_CHAIN_DESC1 sd = {};
        sd.Width = W;
        sd.Height = H;
        sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        sd.SampleDesc.Count = 1;
        sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        sd.BufferCount = 2;
        sd.Scaling = DXGI_SCALING_STRETCH;
        sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        sd.AlphaMode = DXGI_ALPHA_MODE_UNSPECIFIED;
        hr = factory->CreateSwapChainForHwnd((IUnknown *)queue, hwnd, &sd, nullptr, nullptr, &swapchain);
        printf("T4 CreateSwapChainForHwnd(FLIP_DISCARD 64x64 RGBA8 x2) hr=%08lx sc=%p\n",
               (unsigned long)hr, (void *)swapchain);
        if (FAILED(hr) || !swapchain) {
            sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
            hr = factory->CreateSwapChainForHwnd((IUnknown *)queue, hwnd, &sd, nullptr, nullptr, &swapchain);
            printf("T4 CreateSwapChainForHwnd(FLIP_SEQUENTIAL) hr=%08lx sc=%p\n",
                   (unsigned long)hr, (void *)swapchain);
        }
        if (FAILED(hr) || !swapchain) {
            sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
            sd.BufferCount = 1;
            hr = factory->CreateSwapChainForHwnd((IUnknown *)queue, hwnd, &sd, nullptr, nullptr, &swapchain);
            printf("T4 CreateSwapChainForHwnd(DISCARD) hr=%08lx sc=%p\n",
                   (unsigned long)hr, (void *)swapchain);
        }
        if (FAILED(hr) || !swapchain) goto done;
        factory->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);
    }

    hr = swapchain->GetBuffer(0, IID_PPV_ARGS(&bb));
    printf("T4 GetBuffer(0) hr=%08lx res=%p\n", (unsigned long)hr, (void *)bb);
    if (FAILED(hr) || !bb) goto done;
    {
        D3D12_RESOURCE_DESC bd = bb->GetDesc();
        printf("T4 backbuffer desc dim=%d %llux%u fmt=%d flags=%08x\n", (int)bd.Dimension,
               (unsigned long long)bd.Width, (unsigned)bd.Height, (int)bd.Format, (unsigned)bd.Flags);
    }

    {
        D3D12_DESCRIPTOR_HEAP_DESC hd = {};
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        hd.NumDescriptors = 1;
        hr = device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&rtvheap));
        printf("T4 CreateDescriptorHeap(rtv) hr=%08lx heap=%p\n", (unsigned long)hr, (void *)rtvheap);
        if (FAILED(hr) || !rtvheap) goto done;
        D3D12_HEAP_PROPERTIES hp = heap_props(D3D12_HEAP_TYPE_READBACK);
        D3D12_RESOURCE_DESC rd = buf_desc(ROWPITCH * H);
        hr = device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd,
                D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&rb));
        printf("T4 CreateCommittedResource(readback) hr=%08lx res=%p\n", (unsigned long)hr, (void *)rb);
        if (FAILED(hr) || !rb) goto done;
        device->CreateRenderTargetView(bb, nullptr, rtvheap->GetCPUDescriptorHandleForHeapStart());
        printf("T4 CreateRenderTargetView(backbuffer) ok\n");
    }

    hr = alloc->Reset();
    printf("T4 alloc->Reset hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) goto done;
    hr = list->Reset(alloc, nullptr);
    printf("T4 list->Reset hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) goto done;
    {
        D3D12_RESOURCE_BARRIER b = {};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource = bb;
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
        b.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
        b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        list->ResourceBarrier(1, &b);
    }
    {
        D3D12_CPU_DESCRIPTOR_HANDLE rtv = rtvheap->GetCPUDescriptorHandleForHeapStart();
        list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
        D3D12_VIEWPORT vp = {0.0f, 0.0f, (float)W, (float)H, 0.0f, 1.0f};
        D3D12_RECT sc = {0, 0, (LONG)W, (LONG)H};
        list->RSSetViewports(1, &vp);
        list->RSSetScissorRects(1, &sc);
        const float blue[4] = {0.0f, 0.0f, 1.0f, 1.0f};
        list->ClearRenderTargetView(rtv, blue, 0, nullptr);
        printf("T4 ClearRenderTargetView(blue) ok\n");
    }
    {
        D3D12_RESOURCE_BARRIER b = {};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource = bb;
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
        b.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
        b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        list->ResourceBarrier(1, &b);
    }
    {
        D3D12_TEXTURE_COPY_LOCATION src = {};
        src.pResource = bb;
        src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        src.SubresourceIndex = 0;
        D3D12_TEXTURE_COPY_LOCATION dst = {};
        dst.pResource = rb;
        dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        dst.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        dst.PlacedFootprint.Footprint.Width = W;
        dst.PlacedFootprint.Footprint.Height = H;
        dst.PlacedFootprint.Footprint.Depth = 1;
        dst.PlacedFootprint.Footprint.RowPitch = ROWPITCH;
        list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        printf("T4 CopyTextureRegion(bb->readback) ok\n");
    }
    {
        D3D12_RESOURCE_BARRIER b = {};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource = bb;
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
        b.Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
        b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        list->ResourceBarrier(1, &b);
    }
    hr = list->Close();
    printf("T4 list->Close hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) goto done;

    t0 = GetTickCount64();
    queue->ExecuteCommandLists(1, (ID3D12CommandList *const *)&list);
    printf("T4 ExecuteCommandLists ok\n");
    hr = queue->Signal(fence, 4);
    printf("T4 queue->Signal(4) hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) goto done;
    hr = fence->SetEventOnCompletion(4, ev);
    printf("T4 SetEventOnCompletion hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) goto done;
    wait_res = WaitForSingleObject(ev, 15000);
    printf("T4 WaitForSingleObject res=%lu elapsed_ms=%llu completed=%llu\n",
           (unsigned long)wait_res, (unsigned long long)(GetTickCount64() - t0),
           (unsigned long long)fence->GetCompletedValue());
    if (wait_res != WAIT_OBJECT_0) goto done;

    {
        void *p = nullptr;
        D3D12_RANGE rr = {0, ROWPITCH * H};
        hr = rb->Map(0, &rr, &p);
        printf("T4 readback->Map hr=%08lx ptr=%p\n", (unsigned long)hr, p);
        if (FAILED(hr) || !p) goto done;
        const UINT32 want = 0xFFFF0000u; /* R=0 G=0 B=255 A=255 */
        mismatches = 0;
        for (UINT y = 0; y < H; y++) {
            const UINT32 *row = (const UINT32 *)((const BYTE *)p + y * ROWPITCH);
            for (UINT x = 0; x < W; x++) {
                if (row[x] != want) {
                    if (mismatches < 8)
                        printf("  T4 mismatch[%u,%u] got=%08x want=%08x\n", x, y, row[x], want);
                    mismatches++;
                }
                if (y == 0 && x < 2) printf("  T4 sample[%u,%u]=%08x\n", x, y, row[x]);
            }
        }
        printf("T4 mismatches=%d/%u\n", mismatches, W * H);
        rb->Unmap(0, nullptr);
    }

    hr = swapchain->Present(1, 0);
    printf("T4 Present(1,0) hr=%08lx\n", (unsigned long)hr);
    {
        MSG msg;
        while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
    }
    if (FAILED(hr)) goto done;
    hr = swapchain->Present(0, 0);
    printf("T4 Present(0,0) hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) goto done;

    ok = (mismatches == 0);

done:
    if (rb) rb->Release();
    if (rtvheap) rtvheap->Release();
    if (bb) bb->Release();
    if (swapchain) swapchain->Release();
    if (hwnd) DestroyWindow(hwnd);
    UnregisterClassA(wcname, wc.hInstance);
    result("T4", ok);
    return ok;
}


// T5: root constants (b0), descriptor heaps (SRV t0 + Sampler s0), Texture2D upload + Sample.
static bool test_texture(ID3D12Device *device, ID3D12CommandQueue *queue,
                         ID3D12CommandAllocator *alloc, ID3D12GraphicsCommandList *list,
                         ID3D12Fence *fence, HANDLE ev)
{
    static const char *vs_hlsl =
        "struct V2O { float4 pos : SV_Position; float2 uv : TEXCOORD0; };\n"
        "V2O vs_main(uint vid : SV_VertexID)\n"
        "{\n"
        "    float2 p;\n"
        "    if (vid == 0) p = float2(-1.0, -1.0);\n"
        "    else if (vid == 1) p = float2(-1.0, 3.0);\n"
        "    else p = float2(3.0, -1.0);\n"
        "    V2O o;\n"
        "    o.pos = float4(p, 0.0, 1.0);\n"
        "    o.uv = float2(p.x * 0.5 + 0.5, 0.5 - p.y * 0.5);\n"
        "    return o;\n"
        "}\n";
    static const char *ps_hlsl =
        "struct V2O { float4 pos : SV_Position; float2 uv : TEXCOORD0; };\n"
        "Texture2D tex : register(t0);\n"
        "SamplerState smp : register(s0);\n"
        "cbuffer Params : register(b0) { float4 tint; };\n"
        "float4 ps_main(V2O i) : SV_Target\n"
        "{\n"
        "    return tex.Sample(smp, i.uv) * tint;\n"
        "}\n";
    const UINT W = 64, H = 64, ROWPITCH = 256, TEX_ROW = 256;
    ID3DBlob *vs = nullptr, *ps = nullptr, *err = nullptr, *sig = nullptr;
    ID3D12RootSignature *rootsig = nullptr;
    ID3D12DescriptorHeap *srvheap = nullptr, *smpheap = nullptr, *rtvheap = nullptr;
    ID3D12PipelineState *pso = nullptr;
    ID3D12Resource *tex = nullptr, *texup = nullptr, *rtvres = nullptr, *rb = nullptr;
    bool ok = false;
    int mismatches = -1;
    DWORD wait_res = WAIT_FAILED;
    ULONGLONG t0 = 0;
    HRESULT hr;

    hr = D3DCompile(vs_hlsl, strlen(vs_hlsl), "t5_vs.hlsl", nullptr, nullptr, "vs_main", "vs_5_0",
                    D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &vs, &err);
    printf("T5 D3DCompile(vs) hr=%08lx size=%llu\n", (unsigned long)hr,
           vs ? (unsigned long long)vs->GetBufferSize() : 0ULL);
    if (err) { printf("  vs msg: %.*s\n", (int)err->GetBufferSize(), (const char *)err->GetBufferPointer()); err->Release(); err = nullptr; }
    if (FAILED(hr) || !vs) goto done;
    hr = D3DCompile(ps_hlsl, strlen(ps_hlsl), "t5_ps.hlsl", nullptr, nullptr, "ps_main", "ps_5_0",
                    D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &ps, &err);
    printf("T5 D3DCompile(ps) hr=%08lx size=%llu\n", (unsigned long)hr,
           ps ? (unsigned long long)ps->GetBufferSize() : 0ULL);
    if (err) { printf("  ps msg: %.*s\n", (int)err->GetBufferSize(), (const char *)err->GetBufferPointer()); err->Release(); err = nullptr; }
    if (FAILED(hr) || !ps) goto done;

    {
        D3D12_DESCRIPTOR_RANGE ranges[2] = {};
        ranges[0].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        ranges[0].NumDescriptors = 1;
        ranges[0].BaseShaderRegister = 0;
        ranges[0].RegisterSpace = 0;
        ranges[0].OffsetInDescriptorsFromTableStart = 0;
        ranges[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER;
        ranges[1].NumDescriptors = 1;
        ranges[1].BaseShaderRegister = 0;
        ranges[1].RegisterSpace = 0;
        ranges[1].OffsetInDescriptorsFromTableStart = 0;
        D3D12_ROOT_PARAMETER params[3] = {};
        params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        params[0].Constants.ShaderRegister = 0;
        params[0].Constants.RegisterSpace = 0;
        params[0].Constants.Num32BitValues = 4;
        params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[1].DescriptorTable.NumDescriptorRanges = 1;
        params[1].DescriptorTable.pDescriptorRanges = &ranges[0];
        params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        params[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[2].DescriptorTable.NumDescriptorRanges = 1;
        params[2].DescriptorTable.pDescriptorRanges = &ranges[1];
        params[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        D3D12_ROOT_SIGNATURE_DESC rsdesc = {};
        rsdesc.NumParameters = 3;
        rsdesc.pParameters = params;
        rsdesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
        hr = D3D12SerializeRootSignature(&rsdesc, D3D_ROOT_SIGNATURE_VERSION_1_0, &sig, &err);
        printf("T5 D3D12SerializeRootSignature hr=%08lx size=%llu\n", (unsigned long)hr,
               sig ? (unsigned long long)sig->GetBufferSize() : 0ULL);
        if (err) { printf("  serialize msg: %.*s\n", (int)err->GetBufferSize(), (const char *)err->GetBufferPointer()); err->Release(); err = nullptr; }
        if (FAILED(hr) || !sig) goto done;
        hr = device->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(), IID_PPV_ARGS(&rootsig));
        printf("T5 CreateRootSignature hr=%08lx rs=%p\n", (unsigned long)hr, (void *)rootsig);
        if (FAILED(hr) || !rootsig) goto done;
    }

    {
        D3D12_DESCRIPTOR_HEAP_DESC hd = {};
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
        hd.NumDescriptors = 1;
        hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        hr = device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&srvheap));
        printf("T5 CreateDescriptorHeap(SRV) hr=%08lx heap=%p\n", (unsigned long)hr, (void *)srvheap);
        if (FAILED(hr) || !srvheap) goto done;
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER;
        hr = device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&smpheap));
        printf("T5 CreateDescriptorHeap(SAMPLER) hr=%08lx heap=%p\n", (unsigned long)hr, (void *)smpheap);
        if (FAILED(hr) || !smpheap) goto done;
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
        hr = device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&rtvheap));
        printf("T5 CreateDescriptorHeap(RTV) hr=%08lx heap=%p\n", (unsigned long)hr, (void *)rtvheap);
        if (FAILED(hr) || !rtvheap) goto done;
    }

    {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC pd = {};
        pd.pRootSignature = rootsig;
        pd.VS.pShaderBytecode = vs->GetBufferPointer();
        pd.VS.BytecodeLength = vs->GetBufferSize();
        pd.PS.pShaderBytecode = ps->GetBufferPointer();
        pd.PS.BytecodeLength = ps->GetBufferSize();
        pd.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        pd.SampleMask = UINT_MAX;
        pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        pd.DepthStencilState.DepthEnable = FALSE;
        pd.DepthStencilState.StencilEnable = FALSE;
        pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        pd.NumRenderTargets = 1;
        pd.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
        pd.SampleDesc.Count = 1;
        hr = device->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&pso));
        printf("T5 CreateGraphicsPipelineState hr=%08lx pso=%p\n", (unsigned long)hr, (void *)pso);
        if (FAILED(hr) || !pso) goto done;
    }

    {
        /* 2x2 RGBA8 texture: (0,0)=white (1,0)=red (0,1)=green (1,1)=blue */
        D3D12_RESOURCE_DESC td = tex2d_desc(2, 2, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_NONE);
        D3D12_HEAP_PROPERTIES hp = heap_props(D3D12_HEAP_TYPE_DEFAULT);
        hr = device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td,
                D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&tex));
        printf("T5 CreateCommittedResource(tex 2x2 RGBA8) hr=%08lx res=%p\n", (unsigned long)hr, (void *)tex);
        if (FAILED(hr) || !tex) goto done;
        D3D12_RESOURCE_DESC ud = buf_desc(TEX_ROW * 2);
        hp = heap_props(D3D12_HEAP_TYPE_UPLOAD);
        hr = device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &ud,
                D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&texup));
        printf("T5 CreateCommittedResource(tex upload) hr=%08lx res=%p\n", (unsigned long)hr, (void *)texup);
        if (FAILED(hr) || !texup) goto done;
        void *tp = nullptr;
        D3D12_RANGE tr = {0, TEX_ROW * 2};
        hr = texup->Map(0, &tr, &tp);
        printf("T5 tex upload->Map hr=%08lx ptr=%p\n", (unsigned long)hr, tp);
        if (FAILED(hr) || !tp) goto done;
        memset(tp, 0, TEX_ROW * 2);
        UINT32 *r0 = (UINT32 *)((BYTE *)tp + 0);
        UINT32 *r1 = (UINT32 *)((BYTE *)tp + TEX_ROW);
        r0[0] = 0xFFFFFFFFu; /* white */
        r0[1] = 0xFF0000FFu; /* red   (R=255) */
        r1[0] = 0xFF00FF00u; /* green (G=255) */
        r1[1] = 0xFFFF0000u; /* blue  (B=255) */
        texup->Unmap(0, nullptr);
        D3D12_SHADER_RESOURCE_VIEW_DESC sv = {};
        sv.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        sv.Texture2D.MipLevels = 1;
        device->CreateShaderResourceView(tex, &sv, srvheap->GetCPUDescriptorHandleForHeapStart());
        printf("T5 CreateShaderResourceView(tex t0) ok\n");
        D3D12_SAMPLER_DESC sd = {};
        sd.Filter = D3D12_FILTER_MIN_MAG_MIP_POINT;
        sd.AddressU = sd.AddressV = sd.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        sd.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
        sd.MaxLOD = D3D12_FLOAT32_MAX;
        device->CreateSampler(&sd, smpheap->GetCPUDescriptorHandleForHeapStart());
        printf("T5 CreateSampler(point clamp s0) ok\n");
    }

    {
        D3D12_RESOURCE_DESC rd = tex2d_desc(W, H, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
        D3D12_HEAP_PROPERTIES hp = heap_props(D3D12_HEAP_TYPE_DEFAULT);
        hr = device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd,
                D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr, IID_PPV_ARGS(&rtvres));
        printf("T5 CreateCommittedResource(rtv) hr=%08lx res=%p\n", (unsigned long)hr, (void *)rtvres);
        if (FAILED(hr) || !rtvres) goto done;
        D3D12_RESOURCE_DESC bd = buf_desc(ROWPITCH * H);
        hp = heap_props(D3D12_HEAP_TYPE_READBACK);
        hr = device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd,
                D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&rb));
        printf("T5 CreateCommittedResource(readback) hr=%08lx res=%p\n", (unsigned long)hr, (void *)rb);
        if (FAILED(hr) || !rb) goto done;
        device->CreateRenderTargetView(rtvres, nullptr, rtvheap->GetCPUDescriptorHandleForHeapStart());
        printf("T5 CreateRenderTargetView ok\n");
    }

    hr = alloc->Reset();
    printf("T5 alloc->Reset hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) goto done;
    hr = list->Reset(alloc, nullptr);
    printf("T5 list->Reset hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) goto done;
    {
        D3D12_TEXTURE_COPY_LOCATION src = {};
        src.pResource = texup;
        src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        src.PlacedFootprint.Offset = 0;
        src.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        src.PlacedFootprint.Footprint.Width = 2;
        src.PlacedFootprint.Footprint.Height = 2;
        src.PlacedFootprint.Footprint.Depth = 1;
        src.PlacedFootprint.Footprint.RowPitch = TEX_ROW;
        D3D12_TEXTURE_COPY_LOCATION dst = {};
        dst.pResource = tex;
        dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        dst.SubresourceIndex = 0;
        list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        printf("T5 CopyTextureRegion(upload->tex2x2) ok\n");
        D3D12_RESOURCE_BARRIER b = {};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource = tex;
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
        b.Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        list->ResourceBarrier(1, &b);
        printf("T5 ResourceBarrier(tex COPY_DEST->PIXEL_SHADER_RESOURCE) ok\n");
    }
    hr = list->Close();
    printf("T5 list->Close(upload) hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) goto done;
    {
        t0 = GetTickCount64();
        queue->ExecuteCommandLists(1, (ID3D12CommandList *const *)&list);
        hr = queue->Signal(fence, 5);
        printf("T5 queue->Signal(5) hr=%08lx\n", (unsigned long)hr);
        if (FAILED(hr)) goto done;
        hr = fence->SetEventOnCompletion(5, ev);
        if (FAILED(hr)) goto done;
        wait_res = WaitForSingleObject(ev, 15000);
        printf("T5 WaitUpload res=%lu elapsed_ms=%llu completed=%llu\n",
               (unsigned long)wait_res, (unsigned long long)(GetTickCount64() - t0),
               (unsigned long long)fence->GetCompletedValue());
        if (wait_res != WAIT_OBJECT_0) goto done;
    }

    hr = alloc->Reset();
    if (FAILED(hr)) { printf("T5 alloc->Reset(2) hr=%08lx\n", (unsigned long)hr); goto done; }
    hr = list->Reset(alloc, pso);
    printf("T5 list->Reset(draw) hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) goto done;
    list->SetGraphicsRootSignature(rootsig);
    {
        ID3D12DescriptorHeap *heaps[2] = { srvheap, smpheap };
        list->SetDescriptorHeaps(2, heaps);
    }
    {
        const float tint[4] = {0.25f, 0.5f, 0.75f, 1.0f};
        list->SetGraphicsRoot32BitConstants(0, 4, tint, 0);
        printf("T5 SetGraphicsRoot32BitConstants(b0 tint) ok\n");
    }
    list->SetGraphicsRootDescriptorTable(1, srvheap->GetGPUDescriptorHandleForHeapStart());
    list->SetGraphicsRootDescriptorTable(2, smpheap->GetGPUDescriptorHandleForHeapStart());
    printf("T5 SetGraphicsRootDescriptorTable(SRV t0, sampler s0) ok\n");
    list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    {
        D3D12_CPU_DESCRIPTOR_HANDLE rtv = rtvheap->GetCPUDescriptorHandleForHeapStart();
        list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
    }
    {
        D3D12_VIEWPORT vp = {0.0f, 0.0f, (float)W, (float)H, 0.0f, 1.0f};
        D3D12_RECT sc = {0, 0, (LONG)W, (LONG)H};
        list->RSSetViewports(1, &vp);
        list->RSSetScissorRects(1, &sc);
    }
    {
        const float clear[4] = {0.0f, 0.0f, 0.0f, 1.0f};
        list->ClearRenderTargetView(rtvheap->GetCPUDescriptorHandleForHeapStart(), clear, 0, nullptr);
        printf("T5 ClearRenderTargetView(black) ok\n");
    }
    list->SetPipelineState(pso);
    list->DrawInstanced(3, 1, 0, 0);
    printf("T5 DrawInstanced(3,1) ok\n");
    {
        D3D12_RESOURCE_BARRIER b = {};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource = rtvres;
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
        b.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
        b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        list->ResourceBarrier(1, &b);
    }
    {
        D3D12_TEXTURE_COPY_LOCATION src = {};
        src.pResource = rtvres;
        src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        src.SubresourceIndex = 0;
        D3D12_TEXTURE_COPY_LOCATION dst = {};
        dst.pResource = rb;
        dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        dst.PlacedFootprint.Offset = 0;
        dst.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        dst.PlacedFootprint.Footprint.Width = W;
        dst.PlacedFootprint.Footprint.Height = H;
        dst.PlacedFootprint.Footprint.Depth = 1;
        dst.PlacedFootprint.Footprint.RowPitch = ROWPITCH;
        list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        printf("T5 CopyTextureRegion(rtv->readback) ok\n");
    }
    hr = list->Close();
    printf("T5 list->Close(draw) hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) goto done;

    {
        t0 = GetTickCount64();
        queue->ExecuteCommandLists(1, (ID3D12CommandList *const *)&list);
        printf("T5 ExecuteCommandLists ok\n");
        hr = queue->Signal(fence, 6);
        printf("T5 queue->Signal(6) hr=%08lx\n", (unsigned long)hr);
        if (FAILED(hr)) goto done;
        hr = fence->SetEventOnCompletion(6, ev);
        if (FAILED(hr)) goto done;
        wait_res = WaitForSingleObject(ev, 15000);
        printf("T5 WaitForSingleObject res=%lu elapsed_ms=%llu completed=%llu\n",
               (unsigned long)wait_res, (unsigned long long)(GetTickCount64() - t0),
               (unsigned long long)fence->GetCompletedValue());
        if (wait_res != WAIT_OBJECT_0) goto done;
    }

    {
        void *p = nullptr;
        D3D12_RANGE rr = {0, ROWPITCH * H};
        hr = rb->Map(0, &rr, &p);
        printf("T5 readback->Map hr=%08lx ptr=%p\n", (unsigned long)hr, p);
        if (FAILED(hr) || !p) goto done;
        /* tint=(0.25,0.5,0.75,1), RGBA8 little-endian: white->FFBF8040 red->FF000040 green->FF008000 blue->FFBF0000 */
        const UINT32 quad[2][2] = { {0xFFBF8040u, 0xFF000040u}, {0xFF008000u, 0xFFBF0000u} };
        mismatches = 0;
        for (UINT y = 0; y < H; y++) {
            const UINT32 *row = (const UINT32 *)((const BYTE *)p + y * ROWPITCH);
            for (UINT x = 0; x < W; x++) {
                UINT32 want = quad[y >= H / 2 ? 1 : 0][x >= W / 2 ? 1 : 0];
                if (row[x] != want) {
                    if (mismatches < 8)
                        printf("  T5 mismatch[%u,%u] got=%08x want=%08x\n", x, y, row[x], want);
                    mismatches++;
                }
                if ((y == 0 || y == H - 1) && (x == 0 || x == W - 1))
                    printf("  T5 sample[%u,%u]=%08x\n", x, y, row[x]);
            }
        }
        printf("T5 mismatches=%d/%u\n", mismatches, W * H);
        rb->Unmap(0, nullptr);
    }
    ok = (mismatches == 0);

done:
    if (rb) rb->Release();
    if (rtvres) rtvres->Release();
    if (texup) texup->Release();
    if (tex) tex->Release();
    if (pso) pso->Release();
    if (rtvheap) rtvheap->Release();
    if (smpheap) smpheap->Release();
    if (srvheap) srvheap->Release();
    if (rootsig) rootsig->Release();
    if (sig) sig->Release();
    if (ps) ps->Release();
    if (vs) vs->Release();
    if (err) err->Release();
    result("T5", ok);
    return ok;
}


// T6: depth-stencil buffer + depth test (LESS) + alpha blend (SRC_ALPHA/INV_SRC_ALPHA) + root constants.
static bool test_depth_blend(ID3D12Device *device, ID3D12CommandQueue *queue,
                             ID3D12CommandAllocator *alloc, ID3D12GraphicsCommandList *list,
                             ID3D12Fence *fence, HANDLE ev)
{
    static const char *vs_hlsl =
        "cbuffer Params : register(b0) { float4 depthAndPad; float4 color; };\n"
        "struct V2O { float4 pos : SV_Position; };\n"
        "V2O vs_main(uint vid : SV_VertexID)\n"
        "{\n"
        "    float2 p;\n"
        "    if (vid == 0) p = float2(-1.0, -1.0);\n"
        "    else if (vid == 1) p = float2(-1.0, 3.0);\n"
        "    else p = float2(3.0, -1.0);\n"
        "    V2O o;\n"
        "    o.pos = float4(p, depthAndPad.x, 1.0);\n"
        "    return o;\n"
        "}\n";
    static const char *ps_hlsl =
        "cbuffer Params : register(b0) { float4 depthAndPad; float4 color; };\n"
        "struct V2O { float4 pos : SV_Position; };\n"
        "float4 ps_main(V2O i) : SV_Target\n"
        "{\n"
        "    return color;\n"
        "}\n";
    const UINT W = 64, H = 64, ROWPITCH = 256;
    ID3DBlob *vs = nullptr, *ps = nullptr, *err = nullptr, *sig = nullptr;
    ID3D12RootSignature *rootsig = nullptr;
    ID3D12DescriptorHeap *rtvheap = nullptr, *dsvheap = nullptr;
    ID3D12PipelineState *pso = nullptr;
    ID3D12Resource *rtvres = nullptr, *dsres = nullptr, *rb = nullptr;
    bool ok = false;
    int mismatches = -1;
    DWORD wait_res = WAIT_FAILED;
    ULONGLONG t0 = 0;
    HRESULT hr;

    hr = D3DCompile(vs_hlsl, strlen(vs_hlsl), "t6_vs.hlsl", nullptr, nullptr, "vs_main", "vs_5_0",
                    D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &vs, &err);
    printf("T6 D3DCompile(vs) hr=%08lx size=%llu\n", (unsigned long)hr,
           vs ? (unsigned long long)vs->GetBufferSize() : 0ULL);
    if (err) { printf("  vs msg: %.*s\n", (int)err->GetBufferSize(), (const char *)err->GetBufferPointer()); err->Release(); err = nullptr; }
    if (FAILED(hr) || !vs) goto done;
    hr = D3DCompile(ps_hlsl, strlen(ps_hlsl), "t6_ps.hlsl", nullptr, nullptr, "ps_main", "ps_5_0",
                    D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &ps, &err);
    printf("T6 D3DCompile(ps) hr=%08lx size=%llu\n", (unsigned long)hr,
           ps ? (unsigned long long)ps->GetBufferSize() : 0ULL);
    if (err) { printf("  ps msg: %.*s\n", (int)err->GetBufferSize(), (const char *)err->GetBufferPointer()); err->Release(); err = nullptr; }
    if (FAILED(hr) || !ps) goto done;

    {
        D3D12_ROOT_PARAMETER params[1] = {};
        params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        params[0].Constants.ShaderRegister = 0;
        params[0].Constants.RegisterSpace = 0;
        params[0].Constants.Num32BitValues = 8;
        params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        D3D12_ROOT_SIGNATURE_DESC rsdesc = {};
        rsdesc.NumParameters = 1;
        rsdesc.pParameters = params;
        rsdesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
        hr = D3D12SerializeRootSignature(&rsdesc, D3D_ROOT_SIGNATURE_VERSION_1_0, &sig, &err);
        printf("T6 D3D12SerializeRootSignature hr=%08lx size=%llu\n", (unsigned long)hr,
               sig ? (unsigned long long)sig->GetBufferSize() : 0ULL);
        if (err) { printf("  serialize msg: %.*s\n", (int)err->GetBufferSize(), (const char *)err->GetBufferPointer()); err->Release(); err = nullptr; }
        if (FAILED(hr) || !sig) goto done;
        hr = device->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(), IID_PPV_ARGS(&rootsig));
        printf("T6 CreateRootSignature hr=%08lx rs=%p\n", (unsigned long)hr, (void *)rootsig);
        if (FAILED(hr) || !rootsig) goto done;
    }
    {
        D3D12_DESCRIPTOR_HEAP_DESC hd = {};
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        hd.NumDescriptors = 1;
        hr = device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&rtvheap));
        printf("T6 CreateDescriptorHeap(RTV) hr=%08lx heap=%p\n", (unsigned long)hr, (void *)rtvheap);
        if (FAILED(hr) || !rtvheap) goto done;
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
        hr = device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&dsvheap));
        printf("T6 CreateDescriptorHeap(DSV) hr=%08lx heap=%p\n", (unsigned long)hr, (void *)dsvheap);
        if (FAILED(hr) || !dsvheap) goto done;
    }
    {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC pd = {};
        pd.pRootSignature = rootsig;
        pd.VS.pShaderBytecode = vs->GetBufferPointer();
        pd.VS.BytecodeLength = vs->GetBufferSize();
        pd.PS.pShaderBytecode = ps->GetBufferPointer();
        pd.PS.BytecodeLength = ps->GetBufferSize();
        pd.BlendState.RenderTarget[0].BlendEnable = TRUE;
        pd.BlendState.RenderTarget[0].SrcBlend = D3D12_BLEND_SRC_ALPHA;
        pd.BlendState.RenderTarget[0].DestBlend = D3D12_BLEND_INV_SRC_ALPHA;
        pd.BlendState.RenderTarget[0].BlendOp = D3D12_BLEND_OP_ADD;
        pd.BlendState.RenderTarget[0].SrcBlendAlpha = D3D12_BLEND_ONE;
        pd.BlendState.RenderTarget[0].DestBlendAlpha = D3D12_BLEND_INV_SRC_ALPHA;
        pd.BlendState.RenderTarget[0].BlendOpAlpha = D3D12_BLEND_OP_ADD;
        pd.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        pd.SampleMask = UINT_MAX;
        pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        pd.DepthStencilState.DepthEnable = TRUE;
        pd.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
        pd.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS;
        pd.DepthStencilState.StencilEnable = FALSE;
        pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        pd.NumRenderTargets = 1;
        pd.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
        pd.DSVFormat = DXGI_FORMAT_D32_FLOAT;
        pd.SampleDesc.Count = 1;
        hr = device->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&pso));
        printf("T6 CreateGraphicsPipelineState(depth LESS + alpha blend) hr=%08lx pso=%p\n", (unsigned long)hr, (void *)pso);
        if (FAILED(hr) || !pso) goto done;
    }
    {
        D3D12_RESOURCE_DESC rd = tex2d_desc(W, H, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
        D3D12_HEAP_PROPERTIES hp = heap_props(D3D12_HEAP_TYPE_DEFAULT);
        hr = device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd,
                D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr, IID_PPV_ARGS(&rtvres));
        printf("T6 CreateCommittedResource(rtv) hr=%08lx res=%p\n", (unsigned long)hr, (void *)rtvres);
        if (FAILED(hr) || !rtvres) goto done;
        D3D12_RESOURCE_DESC dd = tex2d_desc(W, H, DXGI_FORMAT_D32_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL);
        D3D12_CLEAR_VALUE dcv = {};
        dcv.Format = DXGI_FORMAT_D32_FLOAT;
        dcv.DepthStencil.Depth = 1.0f;
        hr = device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &dd,
                D3D12_RESOURCE_STATE_DEPTH_WRITE, &dcv, IID_PPV_ARGS(&dsres));
        printf("T6 CreateCommittedResource(depth D32_FLOAT) hr=%08lx res=%p\n", (unsigned long)hr, (void *)dsres);
        if (FAILED(hr) || !dsres) goto done;
        D3D12_RESOURCE_DESC bd = buf_desc(ROWPITCH * H);
        hp = heap_props(D3D12_HEAP_TYPE_READBACK);
        hr = device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd,
                D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&rb));
        printf("T6 CreateCommittedResource(readback) hr=%08lx res=%p\n", (unsigned long)hr, (void *)rb);
        if (FAILED(hr) || !rb) goto done;
        device->CreateRenderTargetView(rtvres, nullptr, rtvheap->GetCPUDescriptorHandleForHeapStart());
        D3D12_DEPTH_STENCIL_VIEW_DESC dsvd = {};
        dsvd.Format = DXGI_FORMAT_D32_FLOAT;
        dsvd.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
        device->CreateDepthStencilView(dsres, &dsvd, dsvheap->GetCPUDescriptorHandleForHeapStart());
        printf("T6 CreateRenderTargetView + CreateDepthStencilView(D32_FLOAT) ok\n");
    }
    hr = alloc->Reset();
    printf("T6 alloc->Reset hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) goto done;
    hr = list->Reset(alloc, pso);
    printf("T6 list->Reset hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) goto done;
    list->SetGraphicsRootSignature(rootsig);
    list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    {
        D3D12_CPU_DESCRIPTOR_HANDLE rtv = rtvheap->GetCPUDescriptorHandleForHeapStart();
        D3D12_CPU_DESCRIPTOR_HANDLE dsv = dsvheap->GetCPUDescriptorHandleForHeapStart();
        list->OMSetRenderTargets(1, &rtv, FALSE, &dsv);
    }
    {
        D3D12_VIEWPORT vp = {0.0f, 0.0f, (float)W, (float)H, 0.0f, 1.0f};
        D3D12_RECT sc = {0, 0, (LONG)W, (LONG)H};
        list->RSSetViewports(1, &vp);
        list->RSSetScissorRects(1, &sc);
    }
    {
        const float clear[4] = {0.0f, 0.0f, 0.0f, 1.0f};
        list->ClearRenderTargetView(rtvheap->GetCPUDescriptorHandleForHeapStart(), clear, 0, nullptr);
        list->ClearDepthStencilView(dsvheap->GetCPUDescriptorHandleForHeapStart(), D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);
        printf("T6 ClearRenderTargetView + ClearDepthStencilView(1.0) ok\n");
    }
    list->SetPipelineState(pso);
    {
        /* draw 1: far red depth 0.8 -> passes and writes red + depth 0.8 */
        const float c1[8] = {0.8f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f};
        list->SetGraphicsRoot32BitConstants(0, 8, c1, 0);
        list->DrawInstanced(3, 1, 0, 0);
        /* draw 2: near blue alpha 0.5 depth 0.2 -> passes, blends 50% blue over red, depth 0.2 */
        const float c2[8] = {0.2f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.5f};
        list->SetGraphicsRoot32BitConstants(0, 8, c2, 0);
        list->DrawInstanced(3, 1, 0, 0);
        /* draw 3: mid yellow depth 0.5 -> rejected (0.5 > 0.2) */
        const float c3[8] = {0.5f, 0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f};
        list->SetGraphicsRoot32BitConstants(0, 8, c3, 0);
        list->DrawInstanced(3, 1, 0, 0);
        printf("T6 Draw x3 (red d0.8, blue a0.5 d0.2, yellow d0.5 rejected) ok\n");
    }
    {
        D3D12_RESOURCE_BARRIER b = {};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource = rtvres;
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
        b.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
        b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        list->ResourceBarrier(1, &b);
    }
    {
        D3D12_TEXTURE_COPY_LOCATION src = {};
        src.pResource = rtvres;
        src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        src.SubresourceIndex = 0;
        D3D12_TEXTURE_COPY_LOCATION dst = {};
        dst.pResource = rb;
        dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        dst.PlacedFootprint.Offset = 0;
        dst.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        dst.PlacedFootprint.Footprint.Width = W;
        dst.PlacedFootprint.Footprint.Height = H;
        dst.PlacedFootprint.Footprint.Depth = 1;
        dst.PlacedFootprint.Footprint.RowPitch = ROWPITCH;
        list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        printf("T6 CopyTextureRegion(rtv->readback) ok\n");
    }
    hr = list->Close();
    printf("T6 list->Close hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) goto done;
    {
        t0 = GetTickCount64();
        queue->ExecuteCommandLists(1, (ID3D12CommandList *const *)&list);
        printf("T6 ExecuteCommandLists ok\n");
        hr = queue->Signal(fence, 7);
        printf("T6 queue->Signal(7) hr=%08lx\n", (unsigned long)hr);
        if (FAILED(hr)) goto done;
        hr = fence->SetEventOnCompletion(7, ev);
        if (FAILED(hr)) goto done;
        wait_res = WaitForSingleObject(ev, 15000);
        printf("T6 WaitForSingleObject res=%lu elapsed_ms=%llu completed=%llu\n",
               (unsigned long)wait_res, (unsigned long long)(GetTickCount64() - t0),
               (unsigned long long)fence->GetCompletedValue());
        if (wait_res != WAIT_OBJECT_0) goto done;
    }
    {
        void *p = nullptr;
        D3D12_RANGE rr = {0, ROWPITCH * H};
        hr = rb->Map(0, &rr, &p);
        printf("T6 readback->Map hr=%08lx ptr=%p\n", (unsigned long)hr, p);
        if (FAILED(hr) || !p) goto done;
        /* 50% blue over red -> (0.5,0,0.5,1) -> R/B ~128 (allow 127..128 due to UNORM blend rounding), G=0, A=255 */
        const UINT32 want = 0xFF800080u;
        mismatches = 0;
        for (UINT y = 0; y < H; y++) {
            const UINT32 *row = (const UINT32 *)((const BYTE *)p + y * ROWPITCH);
            for (UINT x = 0; x < W; x++) {
                UINT32 v = row[x];
                int rr = (int)(v & 0xff), gg = (int)((v >> 8) & 0xff), bb = (int)((v >> 16) & 0xff), aa = (int)((v >> 24) & 0xff);
                bool good = (rr == 127 || rr == 128) && gg == 0 && (bb == 127 || bb == 128) && aa == 255;
                if (!good) {
                    if (mismatches < 8)
                        printf("  T6 mismatch[%u,%u] got=%08x want~=%08x\n", x, y, v, want);
                    mismatches++;
                }
                if ((y == 0 || y == H - 1) && (x == 0 || x == W - 1))
                    printf("  T6 sample[%u,%u]=%08x\n", x, y, v);
            }
        }
        printf("T6 mismatches=%d/%u\n", mismatches, W * H);
        rb->Unmap(0, nullptr);
    }
    ok = (mismatches == 0);
done:
    if (rb) rb->Release();
    if (dsres) dsres->Release();
    if (rtvres) rtvres->Release();
    if (pso) pso->Release();
    if (dsvheap) dsvheap->Release();
    if (rtvheap) rtvheap->Release();
    if (rootsig) rootsig->Release();
    if (sig) sig->Release();
    if (ps) ps->Release();
    if (vs) vs->Release();
    if (err) err->Release();
    result("T6", ok);
    return ok;
}


// T7: input layout + vertex/index buffer + root CBV (upload cbuffer) + DrawIndexedInstanced.
static bool test_vi_cbv(ID3D12Device *device, ID3D12CommandQueue *queue,
                        ID3D12CommandAllocator *alloc, ID3D12GraphicsCommandList *list,
                        ID3D12Fence *fence, HANDLE ev)
{
    static const char *vs_hlsl =
        "cbuffer CB : register(b0) { float4 scale; float4 tint; };\n"
        "struct V2O { float4 pos : SV_Position; };\n"
        "V2O vs_main(float3 pos : POSITION)\n"
        "{\n"
        "    V2O o;\n"
        "    o.pos = float4(pos.xy * scale.xy + scale.zw, pos.z, 1.0);\n"
        "    return o;\n"
        "}\n";
    static const char *ps_hlsl =
        "cbuffer CB : register(b0) { float4 scale; float4 tint; };\n"
        "struct V2O { float4 pos : SV_Position; };\n"
        "float4 ps_main(V2O i) : SV_Target\n"
        "{\n"
        "    return tint;\n"
        "}\n";
    const UINT W = 64, H = 64, ROWPITCH = 256;
    ID3DBlob *vs = nullptr, *ps = nullptr, *err = nullptr, *sig = nullptr;
    ID3D12RootSignature *rootsig = nullptr;
    ID3D12DescriptorHeap *rtvheap = nullptr;
    ID3D12PipelineState *pso = nullptr;
    ID3D12Resource *rtvres = nullptr, *rb = nullptr, *vb = nullptr, *ib = nullptr, *cb = nullptr;
    bool ok = false;
    int mismatches = -1;
    DWORD wait_res = WAIT_FAILED;
    ULONGLONG t0 = 0;
    HRESULT hr;

    hr = D3DCompile(vs_hlsl, strlen(vs_hlsl), "t7_vs.hlsl", nullptr, nullptr, "vs_main", "vs_5_0",
                    D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &vs, &err);
    printf("T7 D3DCompile(vs) hr=%08lx size=%llu\n", (unsigned long)hr,
           vs ? (unsigned long long)vs->GetBufferSize() : 0ULL);
    if (err) { printf("  vs msg: %.*s\n", (int)err->GetBufferSize(), (const char *)err->GetBufferPointer()); err->Release(); err = nullptr; }
    if (FAILED(hr) || !vs) goto done;
    hr = D3DCompile(ps_hlsl, strlen(ps_hlsl), "t7_ps.hlsl", nullptr, nullptr, "ps_main", "ps_5_0",
                    D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &ps, &err);
    printf("T7 D3DCompile(ps) hr=%08lx size=%llu\n", (unsigned long)hr,
           ps ? (unsigned long long)ps->GetBufferSize() : 0ULL);
    if (err) { printf("  ps msg: %.*s\n", (int)err->GetBufferSize(), (const char *)err->GetBufferPointer()); err->Release(); err = nullptr; }
    if (FAILED(hr) || !ps) goto done;

    {
        D3D12_ROOT_PARAMETER params[1] = {};
        params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        params[0].Descriptor.ShaderRegister = 0;
        params[0].Descriptor.RegisterSpace = 0;
        params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        D3D12_ROOT_SIGNATURE_DESC rsdesc = {};
        rsdesc.NumParameters = 1;
        rsdesc.pParameters = params;
        rsdesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
        hr = D3D12SerializeRootSignature(&rsdesc, D3D_ROOT_SIGNATURE_VERSION_1_0, &sig, &err);
        printf("T7 D3D12SerializeRootSignature(root CBV b0) hr=%08lx size=%llu\n", (unsigned long)hr,
               sig ? (unsigned long long)sig->GetBufferSize() : 0ULL);
        if (err) { printf("  serialize msg: %.*s\n", (int)err->GetBufferSize(), (const char *)err->GetBufferPointer()); err->Release(); err = nullptr; }
        if (FAILED(hr) || !sig) goto done;
        hr = device->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(), IID_PPV_ARGS(&rootsig));
        printf("T7 CreateRootSignature hr=%08lx rs=%p\n", (unsigned long)hr, (void *)rootsig);
        if (FAILED(hr) || !rootsig) goto done;
    }
    {
        D3D12_DESCRIPTOR_HEAP_DESC hd = {};
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        hd.NumDescriptors = 1;
        hr = device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&rtvheap));
        printf("T7 CreateDescriptorHeap(RTV) hr=%08lx heap=%p\n", (unsigned long)hr, (void *)rtvheap);
        if (FAILED(hr) || !rtvheap) goto done;
    }
    {
        D3D12_INPUT_ELEMENT_DESC elems[1] = {};
        elems[0].SemanticName = "POSITION";
        elems[0].SemanticIndex = 0;
        elems[0].Format = DXGI_FORMAT_R32G32B32_FLOAT;
        elems[0].InputSlot = 0;
        elems[0].AlignedByteOffset = 0;
        elems[0].InputSlotClass = D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA;
        D3D12_GRAPHICS_PIPELINE_STATE_DESC pd = {};
        pd.pRootSignature = rootsig;
        pd.VS.pShaderBytecode = vs->GetBufferPointer();
        pd.VS.BytecodeLength = vs->GetBufferSize();
        pd.PS.pShaderBytecode = ps->GetBufferPointer();
        pd.PS.BytecodeLength = ps->GetBufferSize();
        pd.InputLayout.pInputElementDescs = elems;
        pd.InputLayout.NumElements = 1;
        pd.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        pd.SampleMask = UINT_MAX;
        pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        pd.DepthStencilState.DepthEnable = FALSE;
        pd.DepthStencilState.StencilEnable = FALSE;
        pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        pd.NumRenderTargets = 1;
        pd.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
        pd.SampleDesc.Count = 1;
        hr = device->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&pso));
        printf("T7 CreateGraphicsPipelineState(IL POSITION + CBV) hr=%08lx pso=%p\n", (unsigned long)hr, (void *)pso);
        if (FAILED(hr) || !pso) goto done;
    }
    {
        D3D12_HEAP_PROPERTIES hp = heap_props(D3D12_HEAP_TYPE_UPLOAD);
        D3D12_RESOURCE_DESC d = buf_desc(256);
        hr = device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d,
                D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&vb));
        printf("T7 CreateCommittedResource(vb) hr=%08lx res=%p\n", (unsigned long)hr, (void *)vb);
        if (FAILED(hr) || !vb) goto done;
        hr = device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d,
                D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&ib));
        printf("T7 CreateCommittedResource(ib) hr=%08lx res=%p\n", (unsigned long)hr, (void *)ib);
        if (FAILED(hr) || !ib) goto done;
        hr = device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d,
                D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&cb));
        printf("T7 CreateCommittedResource(cb 256B) hr=%08lx res=%p\n", (unsigned long)hr, (void *)cb);
        if (FAILED(hr) || !cb) goto done;
        D3D12_RANGE wr = {0, 256};
        void *vp = nullptr, *ip = nullptr, *cp = nullptr;
        hr = vb->Map(0, &wr, &vp); if (FAILED(hr) || !vp) { printf("T7 vb Map hr=%08lx\n", (unsigned long)hr); goto done; }
        hr = ib->Map(0, &wr, &ip); if (FAILED(hr) || !ip) { printf("T7 ib Map hr=%08lx\n", (unsigned long)hr); goto done; }
        hr = cb->Map(0, &wr, &cp); if (FAILED(hr) || !cp) { printf("T7 cb Map hr=%08lx\n", (unsigned long)hr); goto done; }
        memset(vp, 0, 256); memset(ip, 0, 256); memset(cp, 0, 256);
        float *v = (float *)vp;
        /* full-screen quad triangle list: 4 vertices (x,y,z) */
        v[0] = -1.0f; v[1] = -1.0f; v[2] = 0.5f;
        v[3] =  1.0f; v[4] = -1.0f; v[5] = 0.5f;
        v[6] = -1.0f; v[7] =  1.0f; v[8] = 0.5f;
        v[9] =  1.0f; v[10] = 1.0f; v[11] = 0.5f;
        WORD *idx = (WORD *)ip;
        idx[0] = 0; idx[1] = 1; idx[2] = 2;
        idx[3] = 2; idx[4] = 1; idx[5] = 3;
        float *c = (float *)cp;
        c[0] = 1.0f; c[1] = 1.0f; c[2] = 0.0f; c[3] = 0.0f;   /* scale.xy=1, scale.zw=0 */
        c[4] = 0.25f; c[5] = 0.5f; c[6] = 0.75f; c[7] = 1.0f; /* tint */
        vb->Unmap(0, nullptr); ib->Unmap(0, nullptr); cb->Unmap(0, nullptr);
        printf("T7 upload vb(4 verts)/ib(6 idx WORD)/cb(scale+tint) ok\n");
    }
    {
        D3D12_RESOURCE_DESC rd = tex2d_desc(W, H, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
        D3D12_HEAP_PROPERTIES hp = heap_props(D3D12_HEAP_TYPE_DEFAULT);
        hr = device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd,
                D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr, IID_PPV_ARGS(&rtvres));
        printf("T7 CreateCommittedResource(rtv) hr=%08lx res=%p\n", (unsigned long)hr, (void *)rtvres);
        if (FAILED(hr) || !rtvres) goto done;
        D3D12_RESOURCE_DESC bd = buf_desc(ROWPITCH * H);
        hp = heap_props(D3D12_HEAP_TYPE_READBACK);
        hr = device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd,
                D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&rb));
        printf("T7 CreateCommittedResource(readback) hr=%08lx res=%p\n", (unsigned long)hr, (void *)rb);
        if (FAILED(hr) || !rb) goto done;
        device->CreateRenderTargetView(rtvres, nullptr, rtvheap->GetCPUDescriptorHandleForHeapStart());
    }
    hr = alloc->Reset();
    printf("T7 alloc->Reset hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) goto done;
    hr = list->Reset(alloc, pso);
    printf("T7 list->Reset hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) goto done;
    list->SetGraphicsRootSignature(rootsig);
    list->SetGraphicsRootConstantBufferView(0, cb->GetGPUVirtualAddress());
    printf("T7 SetGraphicsRootConstantBufferView(0, cb) ok\n");
    {
        D3D12_VERTEX_BUFFER_VIEW vbv = {};
        vbv.BufferLocation = vb->GetGPUVirtualAddress();
        vbv.SizeInBytes = 4 * 12;
        vbv.StrideInBytes = 12;
        list->IASetVertexBuffers(0, 1, &vbv);
        D3D12_INDEX_BUFFER_VIEW ibv = {};
        ibv.BufferLocation = ib->GetGPUVirtualAddress();
        ibv.SizeInBytes = 6 * 2;
        ibv.Format = DXGI_FORMAT_R16_UINT;
        list->IASetIndexBuffer(&ibv);
        printf("T7 IASetVertexBuffers + IASetIndexBuffer(R16_UINT) ok\n");
    }
    list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    {
        D3D12_CPU_DESCRIPTOR_HANDLE rtv = rtvheap->GetCPUDescriptorHandleForHeapStart();
        list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
    }
    {
        D3D12_VIEWPORT vp = {0.0f, 0.0f, (float)W, (float)H, 0.0f, 1.0f};
        D3D12_RECT sc = {0, 0, (LONG)W, (LONG)H};
        list->RSSetViewports(1, &vp);
        list->RSSetScissorRects(1, &sc);
    }
    {
        const float clear[4] = {0.0f, 0.0f, 0.0f, 1.0f};
        list->ClearRenderTargetView(rtvheap->GetCPUDescriptorHandleForHeapStart(), clear, 0, nullptr);
    }
    list->SetPipelineState(pso);
    list->DrawIndexedInstanced(6, 1, 0, 0, 0);
    printf("T7 DrawIndexedInstanced(6,1) ok\n");
    {
        D3D12_RESOURCE_BARRIER b = {};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource = rtvres;
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
        b.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
        b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        list->ResourceBarrier(1, &b);
    }
    {
        D3D12_TEXTURE_COPY_LOCATION src = {};
        src.pResource = rtvres;
        src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        src.SubresourceIndex = 0;
        D3D12_TEXTURE_COPY_LOCATION dst = {};
        dst.pResource = rb;
        dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        dst.PlacedFootprint.Offset = 0;
        dst.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        dst.PlacedFootprint.Footprint.Width = W;
        dst.PlacedFootprint.Footprint.Height = H;
        dst.PlacedFootprint.Footprint.Depth = 1;
        dst.PlacedFootprint.Footprint.RowPitch = ROWPITCH;
        list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        printf("T7 CopyTextureRegion(rtv->readback) ok\n");
    }
    hr = list->Close();
    printf("T7 list->Close hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) goto done;
    {
        t0 = GetTickCount64();
        queue->ExecuteCommandLists(1, (ID3D12CommandList *const *)&list);
        printf("T7 ExecuteCommandLists ok\n");
        hr = queue->Signal(fence, 8);
        printf("T7 queue->Signal(8) hr=%08lx\n", (unsigned long)hr);
        if (FAILED(hr)) goto done;
        hr = fence->SetEventOnCompletion(8, ev);
        if (FAILED(hr)) goto done;
        wait_res = WaitForSingleObject(ev, 15000);
        printf("T7 WaitForSingleObject res=%lu elapsed_ms=%llu completed=%llu\n",
               (unsigned long)wait_res, (unsigned long long)(GetTickCount64() - t0),
               (unsigned long long)fence->GetCompletedValue());
        if (wait_res != WAIT_OBJECT_0) goto done;
    }
    {
        void *p = nullptr;
        D3D12_RANGE rr = {0, ROWPITCH * H};
        hr = rb->Map(0, &rr, &p);
        printf("T7 readback->Map hr=%08lx ptr=%p\n", (unsigned long)hr, p);
        if (FAILED(hr) || !p) goto done;
        const UINT32 want = 0xFFBF8040u;
        mismatches = 0;
        for (UINT y = 0; y < H; y++) {
            const UINT32 *row = (const UINT32 *)((const BYTE *)p + y * ROWPITCH);
            for (UINT x = 0; x < W; x++) {
                if (row[x] != want) {
                    if (mismatches < 8)
                        printf("  T7 mismatch[%u,%u] got=%08x want=%08x\n", x, y, row[x], want);
                    mismatches++;
                }
                if ((y == 0 || y == H - 1) && (x == 0 || x == W - 1))
                    printf("  T7 sample[%u,%u]=%08x\n", x, y, row[x]);
            }
        }
        printf("T7 mismatches=%d/%u\n", mismatches, W * H);
        rb->Unmap(0, nullptr);
    }
    ok = (mismatches == 0);
done:
    if (rb) rb->Release();
    if (rtvres) rtvres->Release();
    if (cb) cb->Release();
    if (ib) ib->Release();
    if (vb) vb->Release();
    if (pso) pso->Release();
    if (rtvheap) rtvheap->Release();
    if (rootsig) rootsig->Release();
    if (sig) sig->Release();
    if (ps) ps->Release();
    if (vs) vs->Release();
    if (err) err->Release();
    result("T7", ok);
    return ok;
}

// T8: 4x MSAA render target clear + ResolveSubresource -> non-MSAA + readback.
static bool test_msaa(ID3D12Device *device, ID3D12CommandQueue *queue,
                      ID3D12CommandAllocator *alloc, ID3D12GraphicsCommandList *list,
                      ID3D12Fence *fence, HANDLE ev)
{
    const UINT W = 64, H = 64, ROWPITCH = 256;
    ID3D12DescriptorHeap *rtvheap = nullptr;
    ID3D12Resource *msaa = nullptr, *res = nullptr, *rb = nullptr;
    bool ok = false;
    int mismatches = -1;
    DWORD wait_res = WAIT_FAILED;
    ULONGLONG t0 = 0;
    HRESULT hr;

    {
        D3D12_RESOURCE_DESC rd = tex2d_desc(W, H, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
        rd.SampleDesc.Count = 4;
        rd.SampleDesc.Quality = 0;
        D3D12_HEAP_PROPERTIES hp = heap_props(D3D12_HEAP_TYPE_DEFAULT);
        hr = device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd,
                D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr, IID_PPV_ARGS(&msaa));
        printf("T8 CreateCommittedResource(msaa 4x RGBA8 64x64) hr=%08lx res=%p\n", (unsigned long)hr, (void *)msaa);
        if (FAILED(hr) || !msaa) goto done;
        D3D12_RESOURCE_DESC rd2 = tex2d_desc(W, H, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
        hr = device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd2,
                D3D12_RESOURCE_STATE_RESOLVE_DEST, nullptr, IID_PPV_ARGS(&res));
        printf("T8 CreateCommittedResource(resolve target 64x64) hr=%08lx res=%p\n", (unsigned long)hr, (void *)res);
        if (FAILED(hr) || !res) goto done;
        hp = heap_props(D3D12_HEAP_TYPE_READBACK);
        D3D12_RESOURCE_DESC bd = buf_desc(ROWPITCH * H);
        hr = device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd,
                D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&rb));
        printf("T8 CreateCommittedResource(readback) hr=%08lx res=%p\n", (unsigned long)hr, (void *)rb);
        if (FAILED(hr) || !rb) goto done;
        D3D12_DESCRIPTOR_HEAP_DESC hd = {};
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        hd.NumDescriptors = 1;
        hr = device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&rtvheap));
        printf("T8 CreateDescriptorHeap(RTV) hr=%08lx heap=%p\n", (unsigned long)hr, (void *)rtvheap);
        if (FAILED(hr) || !rtvheap) goto done;
        device->CreateRenderTargetView(msaa, nullptr, rtvheap->GetCPUDescriptorHandleForHeapStart());
        printf("T8 CreateRenderTargetView(msaa) ok\n");
    }

    hr = alloc->Reset();
    printf("T8 alloc->Reset hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) goto done;
    hr = list->Reset(alloc, nullptr);
    printf("T8 list->Reset hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) goto done;
    {
        const float c[4] = {0.25f, 0.5f, 0.75f, 1.0f};
        list->ClearRenderTargetView(rtvheap->GetCPUDescriptorHandleForHeapStart(), c, 0, nullptr);
        printf("T8 ClearRenderTargetView(msaa 0.25,0.5,0.75,1) ok\n");
        D3D12_RESOURCE_BARRIER b = {};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource = msaa;
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
        b.Transition.StateAfter = D3D12_RESOURCE_STATE_RESOLVE_SOURCE;
        b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        list->ResourceBarrier(1, &b);
        list->ResolveSubresource(res, 0, msaa, 0, DXGI_FORMAT_R8G8B8A8_UNORM);
        printf("T8 ResolveSubresource(msaa->res) ok\n");
        D3D12_RESOURCE_BARRIER b2 = {};
        b2.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b2.Transition.pResource = res;
        b2.Transition.StateBefore = D3D12_RESOURCE_STATE_RESOLVE_DEST;
        b2.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
        b2.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        list->ResourceBarrier(1, &b2);
    }
    {
        D3D12_TEXTURE_COPY_LOCATION src = {};
        src.pResource = res;
        src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        src.SubresourceIndex = 0;
        D3D12_TEXTURE_COPY_LOCATION dst = {};
        dst.pResource = rb;
        dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        dst.PlacedFootprint.Offset = 0;
        dst.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        dst.PlacedFootprint.Footprint.Width = W;
        dst.PlacedFootprint.Footprint.Height = H;
        dst.PlacedFootprint.Footprint.Depth = 1;
        dst.PlacedFootprint.Footprint.RowPitch = ROWPITCH;
        list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        printf("T8 CopyTextureRegion(resolve->readback) ok\n");
    }
    hr = list->Close();
    printf("T8 list->Close hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) goto done;
    {
        t0 = GetTickCount64();
        queue->ExecuteCommandLists(1, (ID3D12CommandList *const *)&list);
        printf("T8 ExecuteCommandLists ok\n");
        hr = queue->Signal(fence, 9);
        printf("T8 queue->Signal(9) hr=%08lx\n", (unsigned long)hr);
        if (FAILED(hr)) goto done;
        hr = fence->SetEventOnCompletion(9, ev);
        if (FAILED(hr)) goto done;
        wait_res = WaitForSingleObject(ev, 15000);
        printf("T8 WaitForSingleObject res=%lu elapsed_ms=%llu completed=%llu\n",
               (unsigned long)wait_res, (unsigned long long)(GetTickCount64() - t0),
               (unsigned long long)fence->GetCompletedValue());
        if (wait_res != WAIT_OBJECT_0) goto done;
    }
    {
        void *p = nullptr;
        D3D12_RANGE rr = {0, ROWPITCH * H};
        hr = rb->Map(0, &rr, &p);
        printf("T8 readback->Map hr=%08lx ptr=%p\n", (unsigned long)hr, p);
        if (FAILED(hr) || !p) goto done;
        const UINT32 want = 0xFFBF8040u;
        mismatches = 0;
        for (UINT y = 0; y < H; y++) {
            const UINT32 *row = (const UINT32 *)((const BYTE *)p + y * ROWPITCH);
            for (UINT x = 0; x < W; x++) {
                if (row[x] != want) {
                    if (mismatches < 8)
                        printf("  T8 mismatch[%u,%u] got=%08x want=%08x\n", x, y, row[x], want);
                    mismatches++;
                }
                if ((y == 0 || y == H - 1) && (x == 0 || x == W - 1))
                    printf("  T8 sample[%u,%u]=%08x\n", x, y, row[x]);
            }
        }
        printf("T8 mismatches=%d/%u\n", mismatches, W * H);
        rb->Unmap(0, nullptr);
    }
    ok = (mismatches == 0);

done:
    if (rb) rb->Release();
    if (res) res->Release();
    if (msaa) msaa->Release();
    if (rtvheap) rtvheap->Release();
    result("T8", ok);
    return ok;
}

// T9: descriptor-heap CBV (b0) + SRV (t0) + sampler (s0) via root descriptor tables.
static bool test_heap_cbv_srv(ID3D12Device *device, ID3D12CommandQueue *queue,
                              ID3D12CommandAllocator *alloc, ID3D12GraphicsCommandList *list,
                              ID3D12Fence *fence, HANDLE ev)
{
    static const char *vs_hlsl =
        "struct V2O { float4 pos : SV_Position; float2 uv : TEXCOORD0; };\n"
        "V2O vs_main(uint vid : SV_VertexID)\n"
        "{\n"
        "    float2 p;\n"
        "    if (vid == 0) p = float2(-1.0, -1.0);\n"
        "    else if (vid == 1) p = float2(-1.0, 3.0);\n"
        "    else p = float2(3.0, -1.0);\n"
        "    V2O o;\n"
        "    o.pos = float4(p, 0.0, 1.0);\n"
        "    o.uv = float2(p.x * 0.5 + 0.5, 0.5 - p.y * 0.5);\n"
        "    return o;\n"
        "}\n";
    static const char *ps_hlsl =
        "struct V2O { float4 pos : SV_Position; float2 uv : TEXCOORD0; };\n"
        "cbuffer Params : register(b0) { float4 tint; };\n"
        "Texture2D tex : register(t0);\n"
        "SamplerState smp : register(s0);\n"
        "float4 ps_main(V2O i) : SV_Target\n"
        "{\n"
        "    return tex.Sample(smp, i.uv) * tint;\n"
        "}\n";
    const UINT W = 64, H = 64, ROWPITCH = 256, TEX_ROW = 256;
    ID3DBlob *vs = nullptr, *ps = nullptr, *err = nullptr, *sig = nullptr;
    ID3D12RootSignature *rootsig = nullptr;
    ID3D12DescriptorHeap *cbvheap = nullptr, *smpheap = nullptr, *rtvheap = nullptr;
    ID3D12PipelineState *pso = nullptr;
    ID3D12Resource *tex = nullptr, *texup = nullptr, *cb = nullptr, *rtvres = nullptr, *rb = nullptr;
    bool ok = false;
    int mismatches = -1;
    DWORD wait_res = WAIT_FAILED;
    ULONGLONG t0 = 0;
    HRESULT hr;

    hr = D3DCompile(vs_hlsl, strlen(vs_hlsl), "t9_vs.hlsl", nullptr, nullptr, "vs_main", "vs_5_0",
                    D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &vs, &err);
    printf("T9 D3DCompile(vs) hr=%08lx size=%llu\n", (unsigned long)hr,
           vs ? (unsigned long long)vs->GetBufferSize() : 0ULL);
    if (err) { printf("  vs msg: %.*s\n", (int)err->GetBufferSize(), (const char *)err->GetBufferPointer()); err->Release(); err = nullptr; }
    if (FAILED(hr) || !vs) goto done;
    hr = D3DCompile(ps_hlsl, strlen(ps_hlsl), "t9_ps.hlsl", nullptr, nullptr, "ps_main", "ps_5_0",
                    D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &ps, &err);
    printf("T9 D3DCompile(ps) hr=%08lx size=%llu\n", (unsigned long)hr,
           ps ? (unsigned long long)ps->GetBufferSize() : 0ULL);
    if (err) { printf("  ps msg: %.*s\n", (int)err->GetBufferSize(), (const char *)err->GetBufferPointer()); err->Release(); err = nullptr; }
    if (FAILED(hr) || !ps) goto done;

    {
        D3D12_DESCRIPTOR_RANGE ranges[2] = {};
        ranges[0].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_CBV;
        ranges[0].NumDescriptors = 1;
        ranges[0].BaseShaderRegister = 0;
        ranges[0].RegisterSpace = 0;
        ranges[0].OffsetInDescriptorsFromTableStart = 0;
        ranges[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        ranges[1].NumDescriptors = 1;
        ranges[1].BaseShaderRegister = 0;
        ranges[1].RegisterSpace = 0;
        ranges[1].OffsetInDescriptorsFromTableStart = 1;
        D3D12_DESCRIPTOR_RANGE sr = {};
        sr.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER;
        sr.NumDescriptors = 1;
        sr.BaseShaderRegister = 0;
        sr.RegisterSpace = 0;
        sr.OffsetInDescriptorsFromTableStart = 0;
        D3D12_ROOT_PARAMETER params[2] = {};
        params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[0].DescriptorTable.NumDescriptorRanges = 2;
        params[0].DescriptorTable.pDescriptorRanges = ranges;
        params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[1].DescriptorTable.NumDescriptorRanges = 1;
        params[1].DescriptorTable.pDescriptorRanges = &sr;
        params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        D3D12_ROOT_SIGNATURE_DESC rsdesc = {};
        rsdesc.NumParameters = 2;
        rsdesc.pParameters = params;
        rsdesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
        hr = D3D12SerializeRootSignature(&rsdesc, D3D_ROOT_SIGNATURE_VERSION_1_0, &sig, &err);
        printf("T9 D3D12SerializeRootSignature(CBV b0 + SRV t0 + Sampler s0 tables) hr=%08lx size=%llu\n", (unsigned long)hr,
               sig ? (unsigned long long)sig->GetBufferSize() : 0ULL);
        if (err) { printf("  serialize msg: %.*s\n", (int)err->GetBufferSize(), (const char *)err->GetBufferPointer()); err->Release(); err = nullptr; }
        if (FAILED(hr) || !sig) goto done;
        hr = device->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(), IID_PPV_ARGS(&rootsig));
        printf("T9 CreateRootSignature hr=%08lx rs=%p\n", (unsigned long)hr, (void *)rootsig);
        if (FAILED(hr) || !rootsig) goto done;
    }

    {
        D3D12_DESCRIPTOR_HEAP_DESC hd = {};
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
        hd.NumDescriptors = 2;
        hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        hr = device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&cbvheap));
        printf("T9 CreateDescriptorHeap(CBV_SRV_UAV x2) hr=%08lx heap=%p\n", (unsigned long)hr, (void *)cbvheap);
        if (FAILED(hr) || !cbvheap) goto done;
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER;
        hd.NumDescriptors = 1;
        hr = device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&smpheap));
        printf("T9 CreateDescriptorHeap(SAMPLER) hr=%08lx heap=%p\n", (unsigned long)hr, (void *)smpheap);
        if (FAILED(hr) || !smpheap) goto done;
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
        hd.NumDescriptors = 1;
        hr = device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&rtvheap));
        printf("T9 CreateDescriptorHeap(RTV) hr=%08lx heap=%p\n", (unsigned long)hr, (void *)rtvheap);
        if (FAILED(hr) || !rtvheap) goto done;
    }

    {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC pd = {};
        pd.pRootSignature = rootsig;
        pd.VS.pShaderBytecode = vs->GetBufferPointer();
        pd.VS.BytecodeLength = vs->GetBufferSize();
        pd.PS.pShaderBytecode = ps->GetBufferPointer();
        pd.PS.BytecodeLength = ps->GetBufferSize();
        pd.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        pd.SampleMask = UINT_MAX;
        pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        pd.DepthStencilState.DepthEnable = FALSE;
        pd.DepthStencilState.StencilEnable = FALSE;
        pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        pd.NumRenderTargets = 1;
        pd.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
        pd.SampleDesc.Count = 1;
        hr = device->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&pso));
        printf("T9 CreateGraphicsPipelineState(heap CBV table) hr=%08lx pso=%p\n", (unsigned long)hr, (void *)pso);
        if (FAILED(hr) || !pso) goto done;
    }

    {
        /* constant buffer 256B in UPLOAD */
        D3D12_HEAP_PROPERTIES hp = heap_props(D3D12_HEAP_TYPE_UPLOAD);
        D3D12_RESOURCE_DESC cd = buf_desc(256);
        hr = device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &cd,
                D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&cb));
        printf("T9 CreateCommittedResource(cb 256B upload) hr=%08lx res=%p\n", (unsigned long)hr, (void *)cb);
        if (FAILED(hr) || !cb) goto done;
        void *cp = nullptr;
        D3D12_RANGE cwr = {0, 256};
        hr = cb->Map(0, &cwr, &cp);
        printf("T9 cb->Map hr=%08lx ptr=%p\n", (unsigned long)hr, cp);
        if (FAILED(hr) || !cp) goto done;
        memset(cp, 0, 256);
        float *tint = (float *)cp;
        tint[0] = 0.25f; tint[1] = 0.5f; tint[2] = 0.75f; tint[3] = 1.0f;
        cb->Unmap(0, nullptr);
        D3D12_CONSTANT_BUFFER_VIEW_DESC cvd = {};
        cvd.BufferLocation = cb->GetGPUVirtualAddress();
        cvd.SizeInBytes = 256;
        printf("T9 cb GPUVA=%llx\n", (unsigned long long)cvd.BufferLocation);
        device->CreateConstantBufferView(&cvd, cbvheap->GetCPUDescriptorHandleForHeapStart());
        printf("T9 CreateConstantBufferView(b0 slot0) ok\n");
    }

    {
        /* 2x2 RGBA8 texture upload */
        D3D12_RESOURCE_DESC td = tex2d_desc(2, 2, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_NONE);
        D3D12_HEAP_PROPERTIES hp = heap_props(D3D12_HEAP_TYPE_DEFAULT);
        hr = device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td,
                D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&tex));
        printf("T9 CreateCommittedResource(tex 2x2 RGBA8) hr=%08lx res=%p\n", (unsigned long)hr, (void *)tex);
        if (FAILED(hr) || !tex) goto done;
        D3D12_RESOURCE_DESC ud = buf_desc(TEX_ROW * 2);
        hp = heap_props(D3D12_HEAP_TYPE_UPLOAD);
        hr = device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &ud,
                D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&texup));
        printf("T9 CreateCommittedResource(tex upload) hr=%08lx res=%p\n", (unsigned long)hr, (void *)texup);
        if (FAILED(hr) || !texup) goto done;
        void *tp = nullptr;
        D3D12_RANGE tr = {0, TEX_ROW * 2};
        hr = texup->Map(0, &tr, &tp);
        printf("T9 tex upload->Map hr=%08lx ptr=%p\n", (unsigned long)hr, tp);
        if (FAILED(hr) || !tp) goto done;
        memset(tp, 0, TEX_ROW * 2);
        UINT32 *r0 = (UINT32 *)((BYTE *)tp + 0);
        UINT32 *r1 = (UINT32 *)((BYTE *)tp + TEX_ROW);
        r0[0] = 0xFFFFFFFFu;
        r0[1] = 0xFF0000FFu;
        r1[0] = 0xFF00FF00u;
        r1[1] = 0xFFFF0000u;
        texup->Unmap(0, nullptr);
        UINT inc = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        D3D12_CPU_DESCRIPTOR_HANDLE srvh = cbvheap->GetCPUDescriptorHandleForHeapStart();
        srvh.ptr += inc;
        D3D12_SHADER_RESOURCE_VIEW_DESC sv = {};
        sv.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        sv.Texture2D.MipLevels = 1;
        device->CreateShaderResourceView(tex, &sv, srvh);
        printf("T9 CreateShaderResourceView(tex t0 slot1) ok inc=%u\n", inc);
        D3D12_SAMPLER_DESC sd = {};
        sd.Filter = D3D12_FILTER_MIN_MAG_MIP_POINT;
        sd.AddressU = sd.AddressV = sd.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        sd.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
        sd.MaxLOD = D3D12_FLOAT32_MAX;
        device->CreateSampler(&sd, smpheap->GetCPUDescriptorHandleForHeapStart());
        printf("T9 CreateSampler(point clamp s0) ok\n");
    }

    {
        D3D12_RESOURCE_DESC rd = tex2d_desc(W, H, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
        D3D12_HEAP_PROPERTIES hp = heap_props(D3D12_HEAP_TYPE_DEFAULT);
        hr = device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd,
                D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr, IID_PPV_ARGS(&rtvres));
        printf("T9 CreateCommittedResource(rtv) hr=%08lx res=%p\n", (unsigned long)hr, (void *)rtvres);
        if (FAILED(hr) || !rtvres) goto done;
        D3D12_RESOURCE_DESC bd = buf_desc(ROWPITCH * H);
        hp = heap_props(D3D12_HEAP_TYPE_READBACK);
        hr = device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd,
                D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&rb));
        printf("T9 CreateCommittedResource(readback) hr=%08lx res=%p\n", (unsigned long)hr, (void *)rb);
        if (FAILED(hr) || !rb) goto done;
        device->CreateRenderTargetView(rtvres, nullptr, rtvheap->GetCPUDescriptorHandleForHeapStart());
        printf("T9 CreateRenderTargetView ok\n");
    }

    hr = alloc->Reset();
    printf("T9 alloc->Reset hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) goto done;
    hr = list->Reset(alloc, pso);
    printf("T9 list->Reset hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) goto done;
    list->SetGraphicsRootSignature(rootsig);
    {
        ID3D12DescriptorHeap *heaps[2] = { cbvheap, smpheap };
        list->SetDescriptorHeaps(2, heaps);
    }
    {
        D3D12_TEXTURE_COPY_LOCATION src = {};
        src.pResource = texup;
        src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        src.PlacedFootprint.Offset = 0;
        src.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        src.PlacedFootprint.Footprint.Width = 2;
        src.PlacedFootprint.Footprint.Height = 2;
        src.PlacedFootprint.Footprint.Depth = 1;
        src.PlacedFootprint.Footprint.RowPitch = TEX_ROW;
        D3D12_TEXTURE_COPY_LOCATION dst = {};
        dst.pResource = tex;
        dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        dst.SubresourceIndex = 0;
        list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        printf("T9 CopyTextureRegion(upload->tex2x2) ok\n");
        D3D12_RESOURCE_BARRIER b = {};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource = tex;
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
        b.Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        list->ResourceBarrier(1, &b);
    }
    list->SetGraphicsRootDescriptorTable(0, cbvheap->GetGPUDescriptorHandleForHeapStart());
    list->SetGraphicsRootDescriptorTable(1, smpheap->GetGPUDescriptorHandleForHeapStart());
    printf("T9 SetGraphicsRootDescriptorTable(CBV+SRV, Sampler) ok\n");
    list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    {
        D3D12_CPU_DESCRIPTOR_HANDLE rtv = rtvheap->GetCPUDescriptorHandleForHeapStart();
        list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
    }
    {
        D3D12_VIEWPORT vp = {0.0f, 0.0f, (float)W, (float)H, 0.0f, 1.0f};
        D3D12_RECT sc = {0, 0, (LONG)W, (LONG)H};
        list->RSSetViewports(1, &vp);
        list->RSSetScissorRects(1, &sc);
    }
    {
        const float clear[4] = {0.0f, 0.0f, 0.0f, 1.0f};
        list->ClearRenderTargetView(rtvheap->GetCPUDescriptorHandleForHeapStart(), clear, 0, nullptr);
        printf("T9 ClearRenderTargetView(black) ok\n");
    }
    list->DrawInstanced(3, 1, 0, 0);
    printf("T9 DrawInstanced(3,1) ok\n");
    {
        D3D12_RESOURCE_BARRIER b = {};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource = rtvres;
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
        b.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
        b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        list->ResourceBarrier(1, &b);
    }
    {
        D3D12_TEXTURE_COPY_LOCATION src = {};
        src.pResource = rtvres;
        src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        src.SubresourceIndex = 0;
        D3D12_TEXTURE_COPY_LOCATION dst = {};
        dst.pResource = rb;
        dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        dst.PlacedFootprint.Offset = 0;
        dst.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        dst.PlacedFootprint.Footprint.Width = W;
        dst.PlacedFootprint.Footprint.Height = H;
        dst.PlacedFootprint.Footprint.Depth = 1;
        dst.PlacedFootprint.Footprint.RowPitch = ROWPITCH;
        list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        printf("T9 CopyTextureRegion(rtv->readback) ok\n");
    }
    hr = list->Close();
    printf("T9 list->Close hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) goto done;
    {
        t0 = GetTickCount64();
        queue->ExecuteCommandLists(1, (ID3D12CommandList *const *)&list);
        printf("T9 ExecuteCommandLists ok\n");
        hr = queue->Signal(fence, 10);
        printf("T9 queue->Signal(10) hr=%08lx\n", (unsigned long)hr);
        if (FAILED(hr)) goto done;
        hr = fence->SetEventOnCompletion(10, ev);
        if (FAILED(hr)) goto done;
        wait_res = WaitForSingleObject(ev, 15000);
        printf("T9 WaitForSingleObject res=%lu elapsed_ms=%llu completed=%llu\n",
               (unsigned long)wait_res, (unsigned long long)(GetTickCount64() - t0),
               (unsigned long long)fence->GetCompletedValue());
        if (wait_res != WAIT_OBJECT_0) goto done;
    }
    {
        void *p = nullptr;
        D3D12_RANGE rr = {0, ROWPITCH * H};
        hr = rb->Map(0, &rr, &p);
        printf("T9 readback->Map hr=%08lx ptr=%p\n", (unsigned long)hr, p);
        if (FAILED(hr) || !p) goto done;
        const UINT32 quad[2][2] = { {0xFFBF8040u, 0xFF000040u}, {0xFF008000u, 0xFFBF0000u} };
        mismatches = 0;
        for (UINT y = 0; y < H; y++) {
            const UINT32 *row = (const UINT32 *)((const BYTE *)p + y * ROWPITCH);
            for (UINT x = 0; x < W; x++) {
                UINT32 want = quad[y >= H / 2 ? 1 : 0][x >= W / 2 ? 1 : 0];
                if (row[x] != want) {
                    if (mismatches < 8)
                        printf("  T9 mismatch[%u,%u] got=%08x want=%08x\n", x, y, row[x], want);
                    mismatches++;
                }
                if ((y == 0 || y == H - 1) && (x == 0 || x == W - 1))
                    printf("  T9 sample[%u,%u]=%08x\n", x, y, row[x]);
            }
        }
        printf("T9 mismatches=%d/%u\n", mismatches, W * H);
        rb->Unmap(0, nullptr);
    }
    ok = (mismatches == 0);

done:
    if (rb) rb->Release();
    if (rtvres) rtvres->Release();
    if (texup) texup->Release();
    if (tex) tex->Release();
    if (cb) cb->Release();
    if (pso) pso->Release();
    if (rtvheap) rtvheap->Release();
    if (smpheap) smpheap->Release();
    if (cbvheap) cbvheap->Release();
    if (rootsig) rootsig->Release();
    if (sig) sig->Release();
    if (ps) ps->Release();
    if (vs) vs->Release();
    if (err) err->Release();
    result("T9", ok);
    return ok;
}

// T10: multiple render targets (2 RTVs, SV_Target0/SV_Target1) + readback both.
static bool test_mrt(ID3D12Device *device, ID3D12CommandQueue *queue,
                     ID3D12CommandAllocator *alloc, ID3D12GraphicsCommandList *list,
                     ID3D12Fence *fence, HANDLE ev)
{
    static const char *vs_hlsl =
        "struct V2O { float4 pos : SV_Position; };\n"
        "V2O vs_main(uint vid : SV_VertexID)\n"
        "{\n"
        "    float2 p;\n"
        "    if (vid == 0) p = float2(-1.0, -1.0);\n"
        "    else if (vid == 1) p = float2(-1.0, 3.0);\n"
        "    else p = float2(3.0, -1.0);\n"
        "    V2O o;\n"
        "    o.pos = float4(p, 0.0, 1.0);\n"
        "    return o;\n"
        "}\n";
    static const char *ps_hlsl =
        "struct V2O { float4 pos : SV_Position; };\n"
        "struct PSOut { float4 c0 : SV_Target0; float4 c1 : SV_Target1; };\n"
        "PSOut ps_main(V2O i)\n"
        "{\n"
        "    PSOut o;\n"
        "    o.c0 = float4(0.25, 0.5, 0.75, 1.0);\n"
        "    o.c1 = float4(1.0, 0.0, 0.5, 1.0);\n"
        "    return o;\n"
        "}\n";
    const UINT W = 64, H = 64, ROWPITCH = 256;
    ID3DBlob *vs = nullptr, *ps = nullptr, *err = nullptr, *sig = nullptr;
    ID3D12RootSignature *rootsig = nullptr;
    ID3D12DescriptorHeap *rtvheap = nullptr;
    ID3D12PipelineState *pso = nullptr;
    ID3D12Resource *rt0 = nullptr, *rt1 = nullptr, *rb0 = nullptr, *rb1 = nullptr;
    bool ok = false;
    int mismatches = -1;
    DWORD wait_res = WAIT_FAILED;
    ULONGLONG t0 = 0;
    HRESULT hr;

    hr = D3DCompile(vs_hlsl, strlen(vs_hlsl), "t10_vs.hlsl", nullptr, nullptr, "vs_main", "vs_5_0",
                    D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &vs, &err);
    printf("T10 D3DCompile(vs) hr=%08lx size=%llu\n", (unsigned long)hr,
           vs ? (unsigned long long)vs->GetBufferSize() : 0ULL);
    if (err) { printf("  vs msg: %.*s\n", (int)err->GetBufferSize(), (const char *)err->GetBufferPointer()); err->Release(); err = nullptr; }
    if (FAILED(hr) || !vs) goto done;
    hr = D3DCompile(ps_hlsl, strlen(ps_hlsl), "t10_ps.hlsl", nullptr, nullptr, "ps_main", "ps_5_0",
                    D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &ps, &err);
    printf("T10 D3DCompile(ps) hr=%08lx size=%llu\n", (unsigned long)hr,
           ps ? (unsigned long long)ps->GetBufferSize() : 0ULL);
    if (err) { printf("  ps msg: %.*s\n", (int)err->GetBufferSize(), (const char *)err->GetBufferPointer()); err->Release(); err = nullptr; }
    if (FAILED(hr) || !ps) goto done;

    {
        D3D12_ROOT_SIGNATURE_DESC rsdesc = {};
        rsdesc.NumParameters = 0;
        rsdesc.pParameters = nullptr;
        rsdesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
        hr = D3D12SerializeRootSignature(&rsdesc, D3D_ROOT_SIGNATURE_VERSION_1_0, &sig, &err);
        printf("T10 D3D12SerializeRootSignature(empty) hr=%08lx size=%llu\n", (unsigned long)hr,
               sig ? (unsigned long long)sig->GetBufferSize() : 0ULL);
        if (err) { printf("  serialize msg: %.*s\n", (int)err->GetBufferSize(), (const char *)err->GetBufferPointer()); err->Release(); err = nullptr; }
        if (FAILED(hr) || !sig) goto done;
        hr = device->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(), IID_PPV_ARGS(&rootsig));
        printf("T10 CreateRootSignature hr=%08lx rs=%p\n", (unsigned long)hr, (void *)rootsig);
        if (FAILED(hr) || !rootsig) goto done;
    }

    {
        D3D12_DESCRIPTOR_HEAP_DESC hd = {};
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        hd.NumDescriptors = 2;
        hr = device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&rtvheap));
        printf("T10 CreateDescriptorHeap(RTV x2) hr=%08lx heap=%p\n", (unsigned long)hr, (void *)rtvheap);
        if (FAILED(hr) || !rtvheap) goto done;
    }

    {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC pd = {};
        pd.pRootSignature = rootsig;
        pd.VS.pShaderBytecode = vs->GetBufferPointer();
        pd.VS.BytecodeLength = vs->GetBufferSize();
        pd.PS.pShaderBytecode = ps->GetBufferPointer();
        pd.PS.BytecodeLength = ps->GetBufferSize();
        pd.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        pd.BlendState.RenderTarget[1].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        pd.SampleMask = UINT_MAX;
        pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        pd.DepthStencilState.DepthEnable = FALSE;
        pd.DepthStencilState.StencilEnable = FALSE;
        pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        pd.NumRenderTargets = 2;
        pd.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
        pd.RTVFormats[1] = DXGI_FORMAT_R8G8B8A8_UNORM;
        pd.SampleDesc.Count = 1;
        hr = device->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&pso));
        printf("T10 CreateGraphicsPipelineState(2 RTVs) hr=%08lx pso=%p\n", (unsigned long)hr, (void *)pso);
        if (FAILED(hr) || !pso) goto done;
    }

    {
        D3D12_HEAP_PROPERTIES hp = heap_props(D3D12_HEAP_TYPE_DEFAULT);
        D3D12_RESOURCE_DESC rd = tex2d_desc(W, H, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
        hr = device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd,
                D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr, IID_PPV_ARGS(&rt0));
        printf("T10 CreateCommittedResource(rt0) hr=%08lx res=%p\n", (unsigned long)hr, (void *)rt0);
        if (FAILED(hr) || !rt0) goto done;
        hr = device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd,
                D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr, IID_PPV_ARGS(&rt1));
        printf("T10 CreateCommittedResource(rt1) hr=%08lx res=%p\n", (unsigned long)hr, (void *)rt1);
        if (FAILED(hr) || !rt1) goto done;
        hp = heap_props(D3D12_HEAP_TYPE_READBACK);
        D3D12_RESOURCE_DESC bd = buf_desc(ROWPITCH * H);
        hr = device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd,
                D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&rb0));
        printf("T10 CreateCommittedResource(rb0) hr=%08lx res=%p\n", (unsigned long)hr, (void *)rb0);
        if (FAILED(hr) || !rb0) goto done;
        hr = device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd,
                D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&rb1));
        printf("T10 CreateCommittedResource(rb1) hr=%08lx res=%p\n", (unsigned long)hr, (void *)rb1);
        if (FAILED(hr) || !rb1) goto done;
        UINT inc = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        D3D12_CPU_DESCRIPTOR_HANDLE h0 = rtvheap->GetCPUDescriptorHandleForHeapStart();
        D3D12_CPU_DESCRIPTOR_HANDLE h1 = h0;
        h1.ptr += inc;
        device->CreateRenderTargetView(rt0, nullptr, h0);
        device->CreateRenderTargetView(rt1, nullptr, h1);
        printf("T10 CreateRenderTargetView x2 ok inc=%u\n", inc);
    }

    hr = alloc->Reset();
    printf("T10 alloc->Reset hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) goto done;
    hr = list->Reset(alloc, pso);
    printf("T10 list->Reset hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) goto done;
    list->SetGraphicsRootSignature(rootsig);
    list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    {
        UINT inc = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        D3D12_CPU_DESCRIPTOR_HANDLE rtvs[2];
        rtvs[0] = rtvheap->GetCPUDescriptorHandleForHeapStart();
        rtvs[1] = rtvs[0];
        rtvs[1].ptr += inc;
        list->OMSetRenderTargets(2, rtvs, FALSE, nullptr);
        D3D12_VIEWPORT vp = {0.0f, 0.0f, (float)W, (float)H, 0.0f, 1.0f};
        D3D12_RECT sc = {0, 0, (LONG)W, (LONG)H};
        list->RSSetViewports(1, &vp);
        list->RSSetScissorRects(1, &sc);
        const float clear[4] = {0.0f, 0.0f, 0.0f, 1.0f};
        list->ClearRenderTargetView(rtvs[0], clear, 0, nullptr);
        list->ClearRenderTargetView(rtvs[1], clear, 0, nullptr);
        printf("T10 OMSetRenderTargets(2) + Clear x2 ok\n");
    }
    list->DrawInstanced(3, 1, 0, 0);
    printf("T10 DrawInstanced(3,1) ok\n");
    {
        D3D12_RESOURCE_BARRIER b[2] = {};
        b[0].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b[0].Transition.pResource = rt0;
        b[0].Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
        b[0].Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
        b[0].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        b[1] = b[0];
        b[1].Transition.pResource = rt1;
        list->ResourceBarrier(2, b);
    }
    {
        D3D12_TEXTURE_COPY_LOCATION src = {};
        src.pResource = rt0;
        src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        src.SubresourceIndex = 0;
        D3D12_TEXTURE_COPY_LOCATION dst = {};
        dst.pResource = rb0;
        dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        dst.PlacedFootprint.Offset = 0;
        dst.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        dst.PlacedFootprint.Footprint.Width = W;
        dst.PlacedFootprint.Footprint.Height = H;
        dst.PlacedFootprint.Footprint.Depth = 1;
        dst.PlacedFootprint.Footprint.RowPitch = ROWPITCH;
        list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        src.pResource = rt1;
        dst.pResource = rb1;
        list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        printf("T10 CopyTextureRegion(rt0->rb0, rt1->rb1) ok\n");
    }
    hr = list->Close();
    printf("T10 list->Close hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) goto done;
    {
        t0 = GetTickCount64();
        queue->ExecuteCommandLists(1, (ID3D12CommandList *const *)&list);
        printf("T10 ExecuteCommandLists ok\n");
        hr = queue->Signal(fence, 11);
        printf("T10 queue->Signal(11) hr=%08lx\n", (unsigned long)hr);
        if (FAILED(hr)) goto done;
        hr = fence->SetEventOnCompletion(11, ev);
        if (FAILED(hr)) goto done;
        wait_res = WaitForSingleObject(ev, 15000);
        printf("T10 WaitForSingleObject res=%lu elapsed_ms=%llu completed=%llu\n",
               (unsigned long)wait_res, (unsigned long long)(GetTickCount64() - t0),
               (unsigned long long)fence->GetCompletedValue());
        if (wait_res != WAIT_OBJECT_0) goto done;
    }
    {
        void *p0 = nullptr, *p1 = nullptr;
        D3D12_RANGE rr = {0, ROWPITCH * H};
        hr = rb0->Map(0, &rr, &p0);
        printf("T10 rb0->Map hr=%08lx ptr=%p\n", (unsigned long)hr, p0);
        if (FAILED(hr) || !p0) goto done;
        hr = rb1->Map(0, &rr, &p1);
        printf("T10 rb1->Map hr=%08lx ptr=%p\n", (unsigned long)hr, p1);
        if (FAILED(hr) || !p1) goto done;
        const UINT32 want0 = 0xFFBF8040u; /* (0.25,0.5,0.75,1) */
        const UINT32 want1 = 0xFF8000FFu; /* (1.0,0.0,0.5,1)  */
        mismatches = 0;
        for (UINT y = 0; y < H; y++) {
            const UINT32 *row0 = (const UINT32 *)((const BYTE *)p0 + y * ROWPITCH);
            const UINT32 *row1 = (const UINT32 *)((const BYTE *)p1 + y * ROWPITCH);
            for (UINT x = 0; x < W; x++) {
                if (row0[x] != want0) {
                    if (mismatches < 8)
                        printf("  T10 rt0 mismatch[%u,%u] got=%08x want=%08x\n", x, y, row0[x], want0);
                    mismatches++;
                }
                if (row1[x] != want1) {
                    if (mismatches < 8)
                        printf("  T10 rt1 mismatch[%u,%u] got=%08x want=%08x\n", x, y, row1[x], want1);
                    mismatches++;
                }
                if ((y == 0 || y == H - 1) && (x == 0 || x == W - 1)) {
                    printf("  T10 rt0 sample[%u,%u]=%08x\n", x, y, row0[x]);
                    printf("  T10 rt1 sample[%u,%u]=%08x\n", x, y, row1[x]);
                }
            }
        }
        printf("T10 mismatches=%d/%u\n", mismatches, W * H * 2);
        rb0->Unmap(0, nullptr);
        rb1->Unmap(0, nullptr);
    }
    ok = (mismatches == 0);

done:
    if (rb1) rb1->Release();
    if (rb0) rb0->Release();
    if (rt1) rt1->Release();
    if (rt0) rt0->Release();
    if (pso) pso->Release();
    if (rtvheap) rtvheap->Release();
    if (rootsig) rootsig->Release();
    if (sig) sig->Release();
    if (ps) ps->Release();
    if (vs) vs->Release();
    if (err) err->Release();
    result("T10", ok);
    return ok;
}

// T11: ExecuteIndirect compute dispatch via command signature + indirect arg buffer.
static bool test_execute_indirect(ID3D12Device *device, ID3D12CommandQueue *queue,
                                  ID3D12CommandAllocator *alloc, ID3D12GraphicsCommandList *list,
                                  ID3D12Fence *fence, HANDLE ev)
{
    static const char *hlsl =
        "RWStructuredBuffer<uint> dst : register(u0);\n"
        "[numthreads(8,1,1)]\n"
        "void main(uint3 dtid : SV_DispatchThreadID)\n"
        "{\n"
        "    dst[dtid.x] = (dtid.x * 3u) ^ 0xA5A55A5Au;\n"
        "}\n";
    const UINT NELEM = 256, NBYTES = NELEM * 4;
    ID3DBlob *cs = nullptr, *err = nullptr, *sig = nullptr;
    ID3D12RootSignature *rootsig = nullptr;
    ID3D12DescriptorHeap *heap = nullptr;
    ID3D12PipelineState *pso = nullptr;
    ID3D12Resource *uav = nullptr, *rb = nullptr, *argbuf = nullptr;
    ID3D12CommandSignature *cmdsig = nullptr;
    bool ok = false;
    int mismatches = -1;
    DWORD wait_res = WAIT_FAILED;
    ULONGLONG t0 = 0;
    HRESULT hr;

    hr = D3DCompile(hlsl, strlen(hlsl), "t11_cs.hlsl", nullptr, nullptr, "main", "cs_5_0",
                    D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &cs, &err);
    printf("T11 D3DCompile hr=%08lx size=%llu\n", (unsigned long)hr,
           cs ? (unsigned long long)cs->GetBufferSize() : 0ULL);
    if (err) { printf("  msg: %.*s\n", (int)err->GetBufferSize(), (const char *)err->GetBufferPointer()); err->Release(); err = nullptr; }
    if (FAILED(hr) || !cs) goto done;

    {
        D3D12_DESCRIPTOR_RANGE range = {};
        range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
        range.NumDescriptors = 1;
        range.BaseShaderRegister = 0;
        range.RegisterSpace = 0;
        range.OffsetInDescriptorsFromTableStart = 0;
        D3D12_ROOT_PARAMETER param = {};
        param.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        param.DescriptorTable.NumDescriptorRanges = 1;
        param.DescriptorTable.pDescriptorRanges = &range;
        param.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        D3D12_ROOT_SIGNATURE_DESC rsdesc = {};
        rsdesc.NumParameters = 1;
        rsdesc.pParameters = &param;
        rsdesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_NONE;
        hr = D3D12SerializeRootSignature(&rsdesc, D3D_ROOT_SIGNATURE_VERSION_1_0, &sig, &err);
        printf("T11 D3D12SerializeRootSignature hr=%08lx size=%llu\n", (unsigned long)hr,
               sig ? (unsigned long long)sig->GetBufferSize() : 0ULL);
        if (err) { printf("  serialize msg: %.*s\n", (int)err->GetBufferSize(), (const char *)err->GetBufferPointer()); err->Release(); err = nullptr; }
        if (FAILED(hr) || !sig) goto done;
        hr = device->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(), IID_PPV_ARGS(&rootsig));
        printf("T11 CreateRootSignature hr=%08lx rs=%p\n", (unsigned long)hr, (void *)rootsig);
        if (FAILED(hr) || !rootsig) goto done;
    }
    {
        D3D12_DESCRIPTOR_HEAP_DESC hd = {};
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
        hd.NumDescriptors = 1;
        hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        hr = device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&heap));
        printf("T11 CreateDescriptorHeap(UAV) hr=%08lx heap=%p\n", (unsigned long)hr, (void *)heap);
        if (FAILED(hr) || !heap) goto done;
    }
    {
        D3D12_COMPUTE_PIPELINE_STATE_DESC cd = {};
        cd.pRootSignature = rootsig;
        cd.CS.pShaderBytecode = cs->GetBufferPointer();
        cd.CS.BytecodeLength = cs->GetBufferSize();
        hr = device->CreateComputePipelineState(&cd, IID_PPV_ARGS(&pso));
        printf("T11 CreateComputePipelineState hr=%08lx pso=%p\n", (unsigned long)hr, (void *)pso);
        if (FAILED(hr) || !pso) goto done;
    }
    {
        D3D12_HEAP_PROPERTIES hp = heap_props(D3D12_HEAP_TYPE_DEFAULT);
        D3D12_RESOURCE_DESC rd = buf_desc(NBYTES);
        rd.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        hr = device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd,
                D3D12_RESOURCE_STATE_UNORDERED_ACCESS, nullptr, IID_PPV_ARGS(&uav));
        printf("T11 CreateCommittedResource(uav %uB) hr=%08lx res=%p\n", NBYTES, (unsigned long)hr, (void *)uav);
        if (FAILED(hr) || !uav) goto done;
        hp = heap_props(D3D12_HEAP_TYPE_READBACK);
        rd = buf_desc(NBYTES);
        rd.Flags = D3D12_RESOURCE_FLAG_NONE;
        hr = device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd,
                D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&rb));
        printf("T11 CreateCommittedResource(readback) hr=%08lx res=%p\n", (unsigned long)hr, (void *)rb);
        if (FAILED(hr) || !rb) goto done;
        hp = heap_props(D3D12_HEAP_TYPE_UPLOAD);
        rd = buf_desc(256);
        hr = device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd,
                D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&argbuf));
        printf("T11 CreateCommittedResource(argbuf 256B) hr=%08lx res=%p\n", (unsigned long)hr, (void *)argbuf);
        if (FAILED(hr) || !argbuf) goto done;
        void *ap = nullptr;
        D3D12_RANGE awr = {0, 256};
        hr = argbuf->Map(0, &awr, &ap);
        printf("T11 argbuf->Map hr=%08lx ptr=%p\n", (unsigned long)hr, ap);
        if (FAILED(hr) || !ap) goto done;
        memset(ap, 0, 256);
        D3D12_DISPATCH_ARGUMENTS *da = (D3D12_DISPATCH_ARGUMENTS *)ap;
        da->ThreadGroupCountX = NELEM / 8;
        da->ThreadGroupCountY = 1;
        da->ThreadGroupCountZ = 1;
        printf("T11 argbuf Dispatch(%u,%u,%u)\n", da->ThreadGroupCountX, da->ThreadGroupCountY, da->ThreadGroupCountZ);
        argbuf->Unmap(0, nullptr);
        D3D12_UNORDERED_ACCESS_VIEW_DESC ud = {};
        ud.Format = DXGI_FORMAT_UNKNOWN;
        ud.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
        ud.Buffer.FirstElement = 0;
        ud.Buffer.NumElements = NELEM;
        ud.Buffer.StructureByteStride = 4;
        ud.Buffer.CounterOffsetInBytes = 0;
        ud.Buffer.Flags = D3D12_BUFFER_UAV_FLAG_NONE;
        device->CreateUnorderedAccessView(uav, nullptr, &ud, heap->GetCPUDescriptorHandleForHeapStart());
        printf("T11 CreateUnorderedAccessView ok\n");
    }
    {
        D3D12_INDIRECT_ARGUMENT_DESC ia = {};
        ia.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH;
        D3D12_COMMAND_SIGNATURE_DESC csd = {};
        csd.ByteStride = sizeof(D3D12_DISPATCH_ARGUMENTS);
        csd.NumArgumentDescs = 1;
        csd.pArgumentDescs = &ia;
        csd.NodeMask = 0;
        hr = device->CreateCommandSignature(&csd, nullptr, IID_PPV_ARGS(&cmdsig));
        printf("T11 CreateCommandSignature(DISPATCH stride=%u) hr=%08lx sig=%p\n",
               (unsigned)csd.ByteStride, (unsigned long)hr, (void *)cmdsig);
        if (FAILED(hr) || !cmdsig) goto done;
    }

    hr = alloc->Reset();
    printf("T11 alloc->Reset hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) goto done;
    hr = list->Reset(alloc, pso);
    printf("T11 list->Reset hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) goto done;
    list->SetComputeRootSignature(rootsig);
    {
        ID3D12DescriptorHeap *heaps[1] = { heap };
        list->SetDescriptorHeaps(1, heaps);
    }
    list->SetComputeRootDescriptorTable(0, heap->GetGPUDescriptorHandleForHeapStart());
    list->ExecuteIndirect(cmdsig, 1, argbuf, 0, nullptr, 0);
    printf("T11 ExecuteIndirect(1) ok\n");
    {
        D3D12_RESOURCE_BARRIER b = {};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource = uav;
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        b.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
        b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        list->ResourceBarrier(1, &b);
    }
    list->CopyBufferRegion(rb, 0, uav, 0, NBYTES);
    printf("T11 CopyBufferRegion(uav->readback) ok\n");
    hr = list->Close();
    printf("T11 list->Close hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) goto done;
    {
        t0 = GetTickCount64();
        queue->ExecuteCommandLists(1, (ID3D12CommandList *const *)&list);
        printf("T11 ExecuteCommandLists ok\n");
        hr = queue->Signal(fence, 12);
        printf("T11 queue->Signal(12) hr=%08lx\n", (unsigned long)hr);
        if (FAILED(hr)) goto done;
        hr = fence->SetEventOnCompletion(12, ev);
        if (FAILED(hr)) goto done;
        wait_res = WaitForSingleObject(ev, 15000);
        printf("T11 WaitForSingleObject res=%lu elapsed_ms=%llu completed=%llu\n",
               (unsigned long)wait_res, (unsigned long long)(GetTickCount64() - t0),
               (unsigned long long)fence->GetCompletedValue());
        if (wait_res != WAIT_OBJECT_0) goto done;
    }
    {
        void *p = nullptr;
        D3D12_RANGE rr = {0, NBYTES};
        hr = rb->Map(0, &rr, &p);
        printf("T11 readback->Map hr=%08lx ptr=%p\n", (unsigned long)hr, p);
        if (FAILED(hr) || !p) goto done;
        const UINT32 *u = (const UINT32 *)p;
        mismatches = 0;
        for (UINT32 i = 0; i < NELEM; i++) {
            UINT32 want = (i * 3u) ^ 0xA5A55A5Au;
            if (u[i] != want) {
                if (mismatches < 8)
                    printf("  T11 mismatch[%u] got=%08x want=%08x\n", i, u[i], want);
                mismatches++;
            }
            if (i < 4) printf("  T11 sample[%u]=%08x\n", i, u[i]);
        }
        printf("T11 mismatches=%d/%u\n", mismatches, NELEM);
        rb->Unmap(0, nullptr);
    }
    ok = (mismatches == 0);

done:
    if (cmdsig) cmdsig->Release();
    if (argbuf) argbuf->Release();
    if (rb) rb->Release();
    if (uav) uav->Release();
    if (pso) pso->Release();
    if (heap) heap->Release();
    if (rootsig) rootsig->Release();
    if (sig) sig->Release();
    if (cs) cs->Release();
    if (err) err->Release();
    result("T11", ok);
    return ok;
}

// T12: root signature 1.1 (versioned serialization) + static sampler + SRV descriptor table.
static bool test_rs11_static_sampler(ID3D12Device *device, ID3D12CommandQueue *queue,
                                     ID3D12CommandAllocator *alloc, ID3D12GraphicsCommandList *list,
                                     ID3D12Fence *fence, HANDLE ev)
{
    static const char *vs_hlsl =
        "struct V2O { float4 pos : SV_Position; float2 uv : TEXCOORD0; };\n"
        "V2O vs_main(uint vid : SV_VertexID)\n"
        "{\n"
        "    float2 p;\n"
        "    if (vid == 0) p = float2(-1.0, -1.0);\n"
        "    else if (vid == 1) p = float2(-1.0, 3.0);\n"
        "    else p = float2(3.0, -1.0);\n"
        "    V2O o;\n"
        "    o.pos = float4(p, 0.0, 1.0);\n"
        "    o.uv = float2(p.x * 0.5 + 0.5, 0.5 - p.y * 0.5);\n"
        "    return o;\n"
        "}\n";
    static const char *ps_hlsl =
        "struct V2O { float4 pos : SV_Position; float2 uv : TEXCOORD0; };\n"
        "Texture2D tex : register(t0);\n"
        "SamplerState smp : register(s0);\n"
        "float4 ps_main(V2O i) : SV_Target\n"
        "{\n"
        "    return tex.Sample(smp, i.uv) * float4(0.25, 0.5, 0.75, 1.0);\n"
        "}\n";
    const UINT W = 64, H = 64, ROWPITCH = 256, TEX_ROW = 256;
    ID3DBlob *vs = nullptr, *ps = nullptr, *err = nullptr, *sig = nullptr;
    ID3D12RootSignature *rootsig = nullptr;
    ID3D12DescriptorHeap *srvheap = nullptr, *rtvheap = nullptr;
    ID3D12PipelineState *pso = nullptr;
    ID3D12Resource *tex = nullptr, *texup = nullptr, *rtvres = nullptr, *rb = nullptr;
    bool ok = false;
    int mismatches = -1;
    DWORD wait_res = WAIT_FAILED;
    ULONGLONG t0 = 0;
    HRESULT hr;

    hr = D3DCompile(vs_hlsl, strlen(vs_hlsl), "t12_vs.hlsl", nullptr, nullptr, "vs_main", "vs_5_0",
                    D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &vs, &err);
    printf("T12 D3DCompile(vs) hr=%08lx size=%llu\n", (unsigned long)hr,
           vs ? (unsigned long long)vs->GetBufferSize() : 0ULL);
    if (err) { printf("  vs msg: %.*s\n", (int)err->GetBufferSize(), (const char *)err->GetBufferPointer()); err->Release(); err = nullptr; }
    if (FAILED(hr) || !vs) goto done;
    hr = D3DCompile(ps_hlsl, strlen(ps_hlsl), "t12_ps.hlsl", nullptr, nullptr, "ps_main", "ps_5_0",
                    D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &ps, &err);
    printf("T12 D3DCompile(ps) hr=%08lx size=%llu\n", (unsigned long)hr,
           ps ? (unsigned long long)ps->GetBufferSize() : 0ULL);
    if (err) { printf("  ps msg: %.*s\n", (int)err->GetBufferSize(), (const char *)err->GetBufferPointer()); err->Release(); err = nullptr; }
    if (FAILED(hr) || !ps) goto done;

    {
        D3D12_DESCRIPTOR_RANGE1 range = {};
        range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        range.NumDescriptors = 1;
        range.BaseShaderRegister = 0;
        range.RegisterSpace = 0;
        range.Flags = D3D12_DESCRIPTOR_RANGE_FLAG_NONE;
        range.OffsetInDescriptorsFromTableStart = 0;
        D3D12_ROOT_PARAMETER1 param = {};
        param.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        param.DescriptorTable.NumDescriptorRanges = 1;
        param.DescriptorTable.pDescriptorRanges = &range;
        param.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        D3D12_STATIC_SAMPLER_DESC ss = {};
        ss.Filter = D3D12_FILTER_MIN_MAG_MIP_POINT;
        ss.AddressU = ss.AddressV = ss.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        ss.MipLODBias = 0.0f;
        ss.MaxAnisotropy = 1;
        ss.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
        ss.BorderColor = D3D12_STATIC_BORDER_COLOR_TRANSPARENT_BLACK;
        ss.MinLOD = 0.0f;
        ss.MaxLOD = D3D12_FLOAT32_MAX;
        ss.ShaderRegister = 0;
        ss.RegisterSpace = 0;
        ss.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        D3D12_VERSIONED_ROOT_SIGNATURE_DESC vd = {};
        vd.Version = D3D_ROOT_SIGNATURE_VERSION_1_1;
        vd.Desc_1_1.NumParameters = 1;
        vd.Desc_1_1.pParameters = &param;
        vd.Desc_1_1.NumStaticSamplers = 1;
        vd.Desc_1_1.pStaticSamplers = &ss;
        vd.Desc_1_1.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
        hr = D3D12SerializeVersionedRootSignature(&vd, &sig, &err);
        printf("T12 D3D12SerializeVersionedRootSignature(RS1.1 static sampler) hr=%08lx size=%llu\n", (unsigned long)hr,
               sig ? (unsigned long long)sig->GetBufferSize() : 0ULL);
        if (err) { printf("  serialize msg: %.*s\n", (int)err->GetBufferSize(), (const char *)err->GetBufferPointer()); err->Release(); err = nullptr; }
        if (FAILED(hr) || !sig) goto done;
        hr = device->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(), IID_PPV_ARGS(&rootsig));
        printf("T12 CreateRootSignature hr=%08lx rs=%p\n", (unsigned long)hr, (void *)rootsig);
        if (FAILED(hr) || !rootsig) goto done;
    }
    {
        D3D12_DESCRIPTOR_HEAP_DESC hd = {};
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
        hd.NumDescriptors = 1;
        hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        hr = device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&srvheap));
        printf("T12 CreateDescriptorHeap(SRV) hr=%08lx heap=%p\n", (unsigned long)hr, (void *)srvheap);
        if (FAILED(hr) || !srvheap) goto done;
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
        hr = device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&rtvheap));
        printf("T12 CreateDescriptorHeap(RTV) hr=%08lx heap=%p\n", (unsigned long)hr, (void *)rtvheap);
        if (FAILED(hr) || !rtvheap) goto done;
    }
    {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC pd = {};
        pd.pRootSignature = rootsig;
        pd.VS.pShaderBytecode = vs->GetBufferPointer();
        pd.VS.BytecodeLength = vs->GetBufferSize();
        pd.PS.pShaderBytecode = ps->GetBufferPointer();
        pd.PS.BytecodeLength = ps->GetBufferSize();
        pd.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        pd.SampleMask = UINT_MAX;
        pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        pd.DepthStencilState.DepthEnable = FALSE;
        pd.DepthStencilState.StencilEnable = FALSE;
        pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        pd.NumRenderTargets = 1;
        pd.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
        pd.SampleDesc.Count = 1;
        hr = device->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&pso));
        printf("T12 CreateGraphicsPipelineState(RS1.1 static sampler) hr=%08lx pso=%p\n", (unsigned long)hr, (void *)pso);
        if (FAILED(hr) || !pso) goto done;
    }
    {
        D3D12_RESOURCE_DESC td = tex2d_desc(2, 2, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_NONE);
        D3D12_HEAP_PROPERTIES hp = heap_props(D3D12_HEAP_TYPE_DEFAULT);
        hr = device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td,
                D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&tex));
        printf("T12 CreateCommittedResource(tex 2x2 RGBA8) hr=%08lx res=%p\n", (unsigned long)hr, (void *)tex);
        if (FAILED(hr) || !tex) goto done;
        D3D12_RESOURCE_DESC ud = buf_desc(TEX_ROW * 2);
        hp = heap_props(D3D12_HEAP_TYPE_UPLOAD);
        hr = device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &ud,
                D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&texup));
        printf("T12 CreateCommittedResource(tex upload) hr=%08lx res=%p\n", (unsigned long)hr, (void *)texup);
        if (FAILED(hr) || !texup) goto done;
        void *tp = nullptr;
        D3D12_RANGE tr = {0, TEX_ROW * 2};
        hr = texup->Map(0, &tr, &tp);
        printf("T12 tex upload->Map hr=%08lx ptr=%p\n", (unsigned long)hr, tp);
        if (FAILED(hr) || !tp) goto done;
        memset(tp, 0, TEX_ROW * 2);
        UINT32 *r0 = (UINT32 *)((BYTE *)tp + 0);
        UINT32 *r1 = (UINT32 *)((BYTE *)tp + TEX_ROW);
        r0[0] = 0xFFFFFFFFu;
        r0[1] = 0xFF0000FFu;
        r1[0] = 0xFF00FF00u;
        r1[1] = 0xFFFF0000u;
        texup->Unmap(0, nullptr);
        D3D12_SHADER_RESOURCE_VIEW_DESC sv = {};
        sv.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        sv.Texture2D.MipLevels = 1;
        device->CreateShaderResourceView(tex, &sv, srvheap->GetCPUDescriptorHandleForHeapStart());
        printf("T12 CreateShaderResourceView(tex t0) ok\n");
    }
    {
        D3D12_RESOURCE_DESC rd = tex2d_desc(W, H, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
        D3D12_HEAP_PROPERTIES hp = heap_props(D3D12_HEAP_TYPE_DEFAULT);
        hr = device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd,
                D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr, IID_PPV_ARGS(&rtvres));
        printf("T12 CreateCommittedResource(rtv) hr=%08lx res=%p\n", (unsigned long)hr, (void *)rtvres);
        if (FAILED(hr) || !rtvres) goto done;
        D3D12_RESOURCE_DESC bd = buf_desc(ROWPITCH * H);
        hp = heap_props(D3D12_HEAP_TYPE_READBACK);
        hr = device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd,
                D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&rb));
        printf("T12 CreateCommittedResource(readback) hr=%08lx res=%p\n", (unsigned long)hr, (void *)rb);
        if (FAILED(hr) || !rb) goto done;
        device->CreateRenderTargetView(rtvres, nullptr, rtvheap->GetCPUDescriptorHandleForHeapStart());
        printf("T12 CreateRenderTargetView ok\n");
    }
    hr = alloc->Reset();
    printf("T12 alloc->Reset hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) goto done;
    hr = list->Reset(alloc, pso);
    printf("T12 list->Reset hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) goto done;
    list->SetGraphicsRootSignature(rootsig);
    {
        ID3D12DescriptorHeap *heaps[1] = { srvheap };
        list->SetDescriptorHeaps(1, heaps);
    }
    {
        D3D12_TEXTURE_COPY_LOCATION src = {};
        src.pResource = texup;
        src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        src.PlacedFootprint.Offset = 0;
        src.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        src.PlacedFootprint.Footprint.Width = 2;
        src.PlacedFootprint.Footprint.Height = 2;
        src.PlacedFootprint.Footprint.Depth = 1;
        src.PlacedFootprint.Footprint.RowPitch = TEX_ROW;
        D3D12_TEXTURE_COPY_LOCATION dst = {};
        dst.pResource = tex;
        dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        dst.SubresourceIndex = 0;
        list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        D3D12_RESOURCE_BARRIER b = {};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource = tex;
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
        b.Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        list->ResourceBarrier(1, &b);
    }
    list->SetGraphicsRootDescriptorTable(0, srvheap->GetGPUDescriptorHandleForHeapStart());
    printf("T12 SetGraphicsRootDescriptorTable(SRV t0) ok\n");
    list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    {
        D3D12_CPU_DESCRIPTOR_HANDLE rtv = rtvheap->GetCPUDescriptorHandleForHeapStart();
        list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
        D3D12_VIEWPORT vp = {0.0f, 0.0f, (float)W, (float)H, 0.0f, 1.0f};
        D3D12_RECT sc = {0, 0, (LONG)W, (LONG)H};
        list->RSSetViewports(1, &vp);
        list->RSSetScissorRects(1, &sc);
        const float clear[4] = {0.0f, 0.0f, 0.0f, 1.0f};
        list->ClearRenderTargetView(rtv, clear, 0, nullptr);
    }
    list->DrawInstanced(3, 1, 0, 0);
    printf("T12 DrawInstanced(3,1) ok\n");
    {
        D3D12_RESOURCE_BARRIER b = {};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource = rtvres;
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
        b.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
        b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        list->ResourceBarrier(1, &b);
    }
    {
        D3D12_TEXTURE_COPY_LOCATION src = {};
        src.pResource = rtvres;
        src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        src.SubresourceIndex = 0;
        D3D12_TEXTURE_COPY_LOCATION dst = {};
        dst.pResource = rb;
        dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        dst.PlacedFootprint.Offset = 0;
        dst.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        dst.PlacedFootprint.Footprint.Width = W;
        dst.PlacedFootprint.Footprint.Height = H;
        dst.PlacedFootprint.Footprint.Depth = 1;
        dst.PlacedFootprint.Footprint.RowPitch = ROWPITCH;
        list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        printf("T12 CopyTextureRegion(rtv->readback) ok\n");
    }
    hr = list->Close();
    printf("T12 list->Close hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) goto done;
    {
        t0 = GetTickCount64();
        queue->ExecuteCommandLists(1, (ID3D12CommandList *const *)&list);
        printf("T12 ExecuteCommandLists ok\n");
        hr = queue->Signal(fence, 13);
        printf("T12 queue->Signal(13) hr=%08lx\n", (unsigned long)hr);
        if (FAILED(hr)) goto done;
        hr = fence->SetEventOnCompletion(13, ev);
        if (FAILED(hr)) goto done;
        wait_res = WaitForSingleObject(ev, 15000);
        printf("T12 WaitForSingleObject res=%lu elapsed_ms=%llu completed=%llu\n",
               (unsigned long)wait_res, (unsigned long long)(GetTickCount64() - t0),
               (unsigned long long)fence->GetCompletedValue());
        if (wait_res != WAIT_OBJECT_0) goto done;
    }
    {
        void *p = nullptr;
        D3D12_RANGE rr = {0, ROWPITCH * H};
        hr = rb->Map(0, &rr, &p);
        printf("T12 readback->Map hr=%08lx ptr=%p\n", (unsigned long)hr, p);
        if (FAILED(hr) || !p) goto done;
        const UINT32 quad[2][2] = { {0xFFBF8040u, 0xFF000040u}, {0xFF008000u, 0xFFBF0000u} };
        mismatches = 0;
        for (UINT y = 0; y < H; y++) {
            const UINT32 *row = (const UINT32 *)((const BYTE *)p + y * ROWPITCH);
            for (UINT x = 0; x < W; x++) {
                UINT32 want = quad[y >= H / 2 ? 1 : 0][x >= W / 2 ? 1 : 0];
                if (row[x] != want) {
                    if (mismatches < 8)
                        printf("  T12 mismatch[%u,%u] got=%08x want=%08x\n", x, y, row[x], want);
                    mismatches++;
                }
                if ((y == 0 || y == H - 1) && (x == 0 || x == W - 1))
                    printf("  T12 sample[%u,%u]=%08x\n", x, y, row[x]);
            }
        }
        printf("T12 mismatches=%d/%u\n", mismatches, W * H);
        rb->Unmap(0, nullptr);
    }
    ok = (mismatches == 0);

done:
    if (rb) rb->Release();
    if (rtvres) rtvres->Release();
    if (texup) texup->Release();
    if (tex) tex->Release();
    if (pso) pso->Release();
    if (rtvheap) rtvheap->Release();
    if (srvheap) srvheap->Release();
    if (rootsig) rootsig->Release();
    if (sig) sig->Release();
    if (ps) ps->Release();
    if (vs) vs->Release();
    if (err) err->Release();
    result("T12", ok);
    return ok;
}

// T13: Texture2DArray (2 slices, two subresource uploads) + Load(int4(x,y,slice,mip)).
static bool test_texture_array(ID3D12Device *device, ID3D12CommandQueue *queue,
                               ID3D12CommandAllocator *alloc, ID3D12GraphicsCommandList *list,
                               ID3D12Fence *fence, HANDLE ev)
{
    static const char *vs_hlsl =
        "struct V2O { float4 pos : SV_Position; };\n"
        "V2O vs_main(uint vid : SV_VertexID)\n"
        "{\n"
        "    float2 p;\n"
        "    if (vid == 0) p = float2(-1.0, -1.0);\n"
        "    else if (vid == 1) p = float2(-1.0, 3.0);\n"
        "    else p = float2(3.0, -1.0);\n"
        "    V2O o;\n"
        "    o.pos = float4(p, 0.0, 1.0);\n"
        "    return o;\n"
        "}\n";
    static const char *ps_hlsl =
        "struct V2O { float4 pos : SV_Position; };\n"
        "Texture2DArray tex : register(t0);\n"
        "float4 ps_main(V2O i) : SV_Target\n"
        "{\n"
        "    uint slice = (i.pos.x < 32.0) ? 0u : 1u;\n"
        "    return tex.Load(int4(0, 0, slice, 0));\n"
        "}\n";
    const UINT W = 64, H = 64, ROWPITCH = 256, TEX_ROW = 256, SLICE_BYTES = 512;
    ID3DBlob *vs = nullptr, *ps = nullptr, *err = nullptr, *sig = nullptr;
    ID3D12RootSignature *rootsig = nullptr;
    ID3D12DescriptorHeap *srvheap = nullptr, *rtvheap = nullptr;
    ID3D12PipelineState *pso = nullptr;
    ID3D12Resource *tex = nullptr, *texup = nullptr, *rtvres = nullptr, *rb = nullptr;
    bool ok = false;
    int mismatches = -1;
    DWORD wait_res = WAIT_FAILED;
    ULONGLONG t0 = 0;
    HRESULT hr;

    hr = D3DCompile(vs_hlsl, strlen(vs_hlsl), "t13_vs.hlsl", nullptr, nullptr, "vs_main", "vs_5_0",
                    D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &vs, &err);
    printf("T13 D3DCompile(vs) hr=%08lx size=%llu\n", (unsigned long)hr,
           vs ? (unsigned long long)vs->GetBufferSize() : 0ULL);
    if (err) { printf("  vs msg: %.*s\n", (int)err->GetBufferSize(), (const char *)err->GetBufferPointer()); err->Release(); err = nullptr; }
    if (FAILED(hr) || !vs) goto done;
    hr = D3DCompile(ps_hlsl, strlen(ps_hlsl), "t13_ps.hlsl", nullptr, nullptr, "ps_main", "ps_5_0",
                    D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &ps, &err);
    printf("T13 D3DCompile(ps) hr=%08lx size=%llu\n", (unsigned long)hr,
           ps ? (unsigned long long)ps->GetBufferSize() : 0ULL);
    if (err) { printf("  ps msg: %.*s\n", (int)err->GetBufferSize(), (const char *)err->GetBufferPointer()); err->Release(); err = nullptr; }
    if (FAILED(hr) || !ps) goto done;

    {
        D3D12_DESCRIPTOR_RANGE range = {};
        range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        range.NumDescriptors = 1;
        range.BaseShaderRegister = 0;
        range.RegisterSpace = 0;
        range.OffsetInDescriptorsFromTableStart = 0;
        D3D12_ROOT_PARAMETER param = {};
        param.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        param.DescriptorTable.NumDescriptorRanges = 1;
        param.DescriptorTable.pDescriptorRanges = &range;
        param.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        D3D12_ROOT_SIGNATURE_DESC rsdesc = {};
        rsdesc.NumParameters = 1;
        rsdesc.pParameters = &param;
        rsdesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
        hr = D3D12SerializeRootSignature(&rsdesc, D3D_ROOT_SIGNATURE_VERSION_1_0, &sig, &err);
        printf("T13 D3D12SerializeRootSignature(SRV t0) hr=%08lx size=%llu\n", (unsigned long)hr,
               sig ? (unsigned long long)sig->GetBufferSize() : 0ULL);
        if (err) { printf("  serialize msg: %.*s\n", (int)err->GetBufferSize(), (const char *)err->GetBufferPointer()); err->Release(); err = nullptr; }
        if (FAILED(hr) || !sig) goto done;
        hr = device->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(), IID_PPV_ARGS(&rootsig));
        printf("T13 CreateRootSignature hr=%08lx rs=%p\n", (unsigned long)hr, (void *)rootsig);
        if (FAILED(hr) || !rootsig) goto done;
    }
    {
        D3D12_DESCRIPTOR_HEAP_DESC hd = {};
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
        hd.NumDescriptors = 1;
        hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        hr = device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&srvheap));
        printf("T13 CreateDescriptorHeap(SRV) hr=%08lx heap=%p\n", (unsigned long)hr, (void *)srvheap);
        if (FAILED(hr) || !srvheap) goto done;
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
        hr = device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&rtvheap));
        printf("T13 CreateDescriptorHeap(RTV) hr=%08lx heap=%p\n", (unsigned long)hr, (void *)rtvheap);
        if (FAILED(hr) || !rtvheap) goto done;
    }
    {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC pd = {};
        pd.pRootSignature = rootsig;
        pd.VS.pShaderBytecode = vs->GetBufferPointer();
        pd.VS.BytecodeLength = vs->GetBufferSize();
        pd.PS.pShaderBytecode = ps->GetBufferPointer();
        pd.PS.BytecodeLength = ps->GetBufferSize();
        pd.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        pd.SampleMask = UINT_MAX;
        pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        pd.DepthStencilState.DepthEnable = FALSE;
        pd.DepthStencilState.StencilEnable = FALSE;
        pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        pd.NumRenderTargets = 1;
        pd.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
        pd.SampleDesc.Count = 1;
        hr = device->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&pso));
        printf("T13 CreateGraphicsPipelineState(tex array) hr=%08lx pso=%p\n", (unsigned long)hr, (void *)pso);
        if (FAILED(hr) || !pso) goto done;
    }
    {
        D3D12_RESOURCE_DESC td = tex2d_desc(2, 2, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_NONE);
        td.DepthOrArraySize = 2;
        D3D12_HEAP_PROPERTIES hp = heap_props(D3D12_HEAP_TYPE_DEFAULT);
        hr = device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td,
                D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&tex));
        printf("T13 CreateCommittedResource(tex 2x2 array x2) hr=%08lx res=%p\n", (unsigned long)hr, (void *)tex);
        if (FAILED(hr) || !tex) goto done;
        D3D12_RESOURCE_DESC ud = buf_desc(SLICE_BYTES * 2);
        hp = heap_props(D3D12_HEAP_TYPE_UPLOAD);
        hr = device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &ud,
                D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&texup));
        printf("T13 CreateCommittedResource(tex upload 1024B) hr=%08lx res=%p\n", (unsigned long)hr, (void *)texup);
        if (FAILED(hr) || !texup) goto done;
        void *tp = nullptr;
        D3D12_RANGE tr = {0, SLICE_BYTES * 2};
        hr = texup->Map(0, &tr, &tp);
        printf("T13 tex upload->Map hr=%08lx ptr=%p\n", (unsigned long)hr, tp);
        if (FAILED(hr) || !tp) goto done;
        memset(tp, 0, SLICE_BYTES * 2);
        /* slice0 pixel(0,0) = white; slice1 pixel(0,0) = green */
        ((UINT32 *)((BYTE *)tp + 0))[0] = 0xFFFFFFFFu;
        ((UINT32 *)((BYTE *)tp + SLICE_BYTES))[0] = 0xFF00FF00u;
        texup->Unmap(0, nullptr);
        D3D12_SHADER_RESOURCE_VIEW_DESC sv = {};
        sv.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
        sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        sv.Texture2DArray.MipLevels = 1;
        sv.Texture2DArray.FirstArraySlice = 0;
        sv.Texture2DArray.ArraySize = 2;
        sv.Texture2DArray.PlaneSlice = 0;
        device->CreateShaderResourceView(tex, &sv, srvheap->GetCPUDescriptorHandleForHeapStart());
        printf("T13 CreateShaderResourceView(tex array t0, 2 slices) ok\n");
    }
    {
        D3D12_RESOURCE_DESC rd = tex2d_desc(W, H, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
        D3D12_HEAP_PROPERTIES hp = heap_props(D3D12_HEAP_TYPE_DEFAULT);
        hr = device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd,
                D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr, IID_PPV_ARGS(&rtvres));
        printf("T13 CreateCommittedResource(rtv) hr=%08lx res=%p\n", (unsigned long)hr, (void *)rtvres);
        if (FAILED(hr) || !rtvres) goto done;
        D3D12_RESOURCE_DESC bd = buf_desc(ROWPITCH * H);
        hp = heap_props(D3D12_HEAP_TYPE_READBACK);
        hr = device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd,
                D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&rb));
        printf("T13 CreateCommittedResource(readback) hr=%08lx res=%p\n", (unsigned long)hr, (void *)rb);
        if (FAILED(hr) || !rb) goto done;
        device->CreateRenderTargetView(rtvres, nullptr, rtvheap->GetCPUDescriptorHandleForHeapStart());
        printf("T13 CreateRenderTargetView ok\n");
    }
    hr = alloc->Reset();
    printf("T13 alloc->Reset hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) goto done;
    hr = list->Reset(alloc, pso);
    printf("T13 list->Reset hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) goto done;
    list->SetGraphicsRootSignature(rootsig);
    {
        ID3D12DescriptorHeap *heaps[1] = { srvheap };
        list->SetDescriptorHeaps(1, heaps);
    }
    {
        for (UINT s = 0; s < 2; s++) {
            D3D12_TEXTURE_COPY_LOCATION src = {};
            src.pResource = texup;
            src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            src.PlacedFootprint.Offset = s * SLICE_BYTES;
            src.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            src.PlacedFootprint.Footprint.Width = 2;
            src.PlacedFootprint.Footprint.Height = 2;
            src.PlacedFootprint.Footprint.Depth = 1;
            src.PlacedFootprint.Footprint.RowPitch = TEX_ROW;
            D3D12_TEXTURE_COPY_LOCATION dst = {};
            dst.pResource = tex;
            dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            dst.SubresourceIndex = s;
            list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        }
        printf("T13 CopyTextureRegion(upload->array slice0,1) ok\n");
        D3D12_RESOURCE_BARRIER b = {};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource = tex;
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
        b.Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        list->ResourceBarrier(1, &b);
    }
    list->SetGraphicsRootDescriptorTable(0, srvheap->GetGPUDescriptorHandleForHeapStart());
    list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    {
        D3D12_CPU_DESCRIPTOR_HANDLE rtv = rtvheap->GetCPUDescriptorHandleForHeapStart();
        list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
        D3D12_VIEWPORT vp = {0.0f, 0.0f, (float)W, (float)H, 0.0f, 1.0f};
        D3D12_RECT sc = {0, 0, (LONG)W, (LONG)H};
        list->RSSetViewports(1, &vp);
        list->RSSetScissorRects(1, &sc);
        const float clear[4] = {0.0f, 0.0f, 0.0f, 1.0f};
        list->ClearRenderTargetView(rtv, clear, 0, nullptr);
    }
    list->DrawInstanced(3, 1, 0, 0);
    printf("T13 DrawInstanced(3,1) ok\n");
    {
        D3D12_RESOURCE_BARRIER b = {};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource = rtvres;
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
        b.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
        b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        list->ResourceBarrier(1, &b);
    }
    {
        D3D12_TEXTURE_COPY_LOCATION src = {};
        src.pResource = rtvres;
        src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        src.SubresourceIndex = 0;
        D3D12_TEXTURE_COPY_LOCATION dst = {};
        dst.pResource = rb;
        dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        dst.PlacedFootprint.Offset = 0;
        dst.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        dst.PlacedFootprint.Footprint.Width = W;
        dst.PlacedFootprint.Footprint.Height = H;
        dst.PlacedFootprint.Footprint.Depth = 1;
        dst.PlacedFootprint.Footprint.RowPitch = ROWPITCH;
        list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        printf("T13 CopyTextureRegion(rtv->readback) ok\n");
    }
    hr = list->Close();
    printf("T13 list->Close hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) goto done;
    {
        t0 = GetTickCount64();
        queue->ExecuteCommandLists(1, (ID3D12CommandList *const *)&list);
        printf("T13 ExecuteCommandLists ok\n");
        hr = queue->Signal(fence, 14);
        printf("T13 queue->Signal(14) hr=%08lx\n", (unsigned long)hr);
        if (FAILED(hr)) goto done;
        hr = fence->SetEventOnCompletion(14, ev);
        if (FAILED(hr)) goto done;
        wait_res = WaitForSingleObject(ev, 15000);
        printf("T13 WaitForSingleObject res=%lu elapsed_ms=%llu completed=%llu\n",
               (unsigned long)wait_res, (unsigned long long)(GetTickCount64() - t0),
               (unsigned long long)fence->GetCompletedValue());
        if (wait_res != WAIT_OBJECT_0) goto done;
    }
    {
        void *p = nullptr;
        D3D12_RANGE rr = {0, ROWPITCH * H};
        hr = rb->Map(0, &rr, &p);
        printf("T13 readback->Map hr=%08lx ptr=%p\n", (unsigned long)hr, p);
        if (FAILED(hr) || !p) goto done;
        mismatches = 0;
        for (UINT y = 0; y < H; y++) {
            const UINT32 *row = (const UINT32 *)((const BYTE *)p + y * ROWPITCH);
            for (UINT x = 0; x < W; x++) {
                UINT32 want = (x < W / 2) ? 0xFFFFFFFFu : 0xFF00FF00u;
                if (row[x] != want) {
                    if (mismatches < 8)
                        printf("  T13 mismatch[%u,%u] got=%08x want=%08x\n", x, y, row[x], want);
                    mismatches++;
                }
                if ((y == 0 || y == H - 1) && (x == 0 || x == W - 1))
                    printf("  T13 sample[%u,%u]=%08x\n", x, y, row[x]);
            }
        }
        printf("T13 mismatches=%d/%u\n", mismatches, W * H);
        rb->Unmap(0, nullptr);
    }
    ok = (mismatches == 0);

done:
    if (rb) rb->Release();
    if (rtvres) rtvres->Release();
    if (texup) texup->Release();
    if (tex) tex->Release();
    if (pso) pso->Release();
    if (rtvheap) rtvheap->Release();
    if (srvheap) srvheap->Release();
    if (rootsig) rootsig->Release();
    if (sig) sig->Release();
    if (ps) ps->Release();
    if (vs) vs->Release();
    if (err) err->Release();
    result("T13", ok);
    return ok;
}

// T14: Texture3D (2x2x2 RGBA8) single CopyTextureRegion Depth=2 footprint + SRV Texture3D + Load(z).
static bool test_texture_3d(ID3D12Device *device, ID3D12CommandQueue *queue,
                            ID3D12CommandAllocator *alloc, ID3D12GraphicsCommandList *list,
                            ID3D12Fence *fence, HANDLE ev)
{
    static const char *vs_hlsl =
        "struct V2O { float4 pos : SV_Position; };\n"
        "V2O vs_main(uint vid : SV_VertexID)\n"
        "{\n"
        "    float2 p;\n"
        "    if (vid == 0) p = float2(-1.0, -1.0);\n"
        "    else if (vid == 1) p = float2(-1.0, 3.0);\n"
        "    else p = float2(3.0, -1.0);\n"
        "    V2O o;\n"
        "    o.pos = float4(p, 0.0, 1.0);\n"
        "    return o;\n"
        "}\n";
    static const char *ps_hlsl =
        "struct V2O { float4 pos : SV_Position; };\n"
        "Texture3D tex : register(t0);\n"
        "float4 ps_main(V2O i) : SV_Target\n"
        "{\n"
        "    uint z = (i.pos.x < 32.0) ? 0u : 1u;\n"
        "    return tex.Load(int4(0, 0, z, 0));\n"
        "}\n";
    const UINT W = 64, H = 64, ROWPITCH = 256, TEX_ROW = 256, SLICE_BYTES = 512;
    ID3DBlob *vs = nullptr, *ps = nullptr, *err = nullptr, *sig = nullptr;
    ID3D12RootSignature *rootsig = nullptr;
    ID3D12DescriptorHeap *srvheap = nullptr, *rtvheap = nullptr;
    ID3D12PipelineState *pso = nullptr;
    ID3D12Resource *tex = nullptr, *texup = nullptr, *rtvres = nullptr, *rb = nullptr;
    bool ok = false;
    int mismatches = -1;
    DWORD wait_res = WAIT_FAILED;
    ULONGLONG t0 = 0;
    HRESULT hr;

    hr = D3DCompile(vs_hlsl, strlen(vs_hlsl), "t14_vs.hlsl", nullptr, nullptr, "vs_main", "vs_5_0",
                    D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &vs, &err);
    printf("T14 D3DCompile(vs) hr=%08lx size=%llu\n", (unsigned long)hr,
           vs ? (unsigned long long)vs->GetBufferSize() : 0ULL);
    if (err) { printf("  vs msg: %.*s\n", (int)err->GetBufferSize(), (const char *)err->GetBufferPointer()); err->Release(); err = nullptr; }
    if (FAILED(hr) || !vs) goto done;
    hr = D3DCompile(ps_hlsl, strlen(ps_hlsl), "t14_ps.hlsl", nullptr, nullptr, "ps_main", "ps_5_0",
                    D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &ps, &err);
    printf("T14 D3DCompile(ps) hr=%08lx size=%llu\n", (unsigned long)hr,
           ps ? (unsigned long long)ps->GetBufferSize() : 0ULL);
    if (err) { printf("  ps msg: %.*s\n", (int)err->GetBufferSize(), (const char *)err->GetBufferPointer()); err->Release(); err = nullptr; }
    if (FAILED(hr) || !ps) goto done;

    {
        D3D12_DESCRIPTOR_RANGE range = {};
        range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        range.NumDescriptors = 1;
        range.BaseShaderRegister = 0;
        range.RegisterSpace = 0;
        range.OffsetInDescriptorsFromTableStart = 0;
        D3D12_ROOT_PARAMETER param = {};
        param.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        param.DescriptorTable.NumDescriptorRanges = 1;
        param.DescriptorTable.pDescriptorRanges = &range;
        param.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        D3D12_ROOT_SIGNATURE_DESC rsdesc = {};
        rsdesc.NumParameters = 1;
        rsdesc.pParameters = &param;
        rsdesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
        hr = D3D12SerializeRootSignature(&rsdesc, D3D_ROOT_SIGNATURE_VERSION_1_0, &sig, &err);
        printf("T14 D3D12SerializeRootSignature(SRV t0) hr=%08lx size=%llu\n", (unsigned long)hr,
               sig ? (unsigned long long)sig->GetBufferSize() : 0ULL);
        if (err) { printf("  serialize msg: %.*s\n", (int)err->GetBufferSize(), (const char *)err->GetBufferPointer()); err->Release(); err = nullptr; }
        if (FAILED(hr) || !sig) goto done;
        hr = device->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(), IID_PPV_ARGS(&rootsig));
        printf("T14 CreateRootSignature hr=%08lx rs=%p\n", (unsigned long)hr, (void *)rootsig);
        if (FAILED(hr) || !rootsig) goto done;
    }
    {
        D3D12_DESCRIPTOR_HEAP_DESC hd = {};
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
        hd.NumDescriptors = 1;
        hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        hr = device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&srvheap));
        printf("T14 CreateDescriptorHeap(SRV) hr=%08lx heap=%p\n", (unsigned long)hr, (void *)srvheap);
        if (FAILED(hr) || !srvheap) goto done;
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
        hr = device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&rtvheap));
        printf("T14 CreateDescriptorHeap(RTV) hr=%08lx heap=%p\n", (unsigned long)hr, (void *)rtvheap);
        if (FAILED(hr) || !rtvheap) goto done;
    }
    {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC pd = {};
        pd.pRootSignature = rootsig;
        pd.VS.pShaderBytecode = vs->GetBufferPointer();
        pd.VS.BytecodeLength = vs->GetBufferSize();
        pd.PS.pShaderBytecode = ps->GetBufferPointer();
        pd.PS.BytecodeLength = ps->GetBufferSize();
        pd.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        pd.SampleMask = UINT_MAX;
        pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        pd.DepthStencilState.DepthEnable = FALSE;
        pd.DepthStencilState.StencilEnable = FALSE;
        pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        pd.NumRenderTargets = 1;
        pd.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
        pd.SampleDesc.Count = 1;
        hr = device->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&pso));
        printf("T14 CreateGraphicsPipelineState(tex3d) hr=%08lx pso=%p\n", (unsigned long)hr, (void *)pso);
        if (FAILED(hr) || !pso) goto done;
    }
    {
        D3D12_RESOURCE_DESC td = tex2d_desc(2, 2, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_NONE);
        td.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE3D;
        td.DepthOrArraySize = 2;
        D3D12_HEAP_PROPERTIES hp = heap_props(D3D12_HEAP_TYPE_DEFAULT);
        hr = device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &td,
                D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&tex));
        printf("T14 CreateCommittedResource(tex3d 2x2x2) hr=%08lx res=%p\n", (unsigned long)hr, (void *)tex);
        if (FAILED(hr) || !tex) goto done;
        D3D12_RESOURCE_DESC ud = buf_desc(SLICE_BYTES * 2);
        hp = heap_props(D3D12_HEAP_TYPE_UPLOAD);
        hr = device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &ud,
                D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&texup));
        printf("T14 CreateCommittedResource(tex upload 1024B) hr=%08lx res=%p\n", (unsigned long)hr, (void *)texup);
        if (FAILED(hr) || !texup) goto done;
        void *tp = nullptr;
        D3D12_RANGE tr = {0, SLICE_BYTES * 2};
        hr = texup->Map(0, &tr, &tp);
        printf("T14 tex upload->Map hr=%08lx ptr=%p\n", (unsigned long)hr, tp);
        if (FAILED(hr) || !tp) goto done;
        memset(tp, 0, SLICE_BYTES * 2);
        /* z=0 pixel(0,0) = white; z=1 pixel(0,0) = green */
        ((UINT32 *)((BYTE *)tp + 0))[0] = 0xFFFFFFFFu;
        ((UINT32 *)((BYTE *)tp + SLICE_BYTES))[0] = 0xFF00FF00u;
        texup->Unmap(0, nullptr);
        D3D12_SHADER_RESOURCE_VIEW_DESC sv = {};
        sv.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE3D;
        sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        sv.Texture3D.MostDetailedMip = 0;
        sv.Texture3D.MipLevels = 1;
        device->CreateShaderResourceView(tex, &sv, srvheap->GetCPUDescriptorHandleForHeapStart());
        printf("T14 CreateShaderResourceView(tex3d t0) ok\n");
    }
    {
        D3D12_RESOURCE_DESC rd = tex2d_desc(W, H, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
        D3D12_HEAP_PROPERTIES hp = heap_props(D3D12_HEAP_TYPE_DEFAULT);
        hr = device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd,
                D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr, IID_PPV_ARGS(&rtvres));
        printf("T14 CreateCommittedResource(rtv) hr=%08lx res=%p\n", (unsigned long)hr, (void *)rtvres);
        if (FAILED(hr) || !rtvres) goto done;
        D3D12_RESOURCE_DESC bd = buf_desc(ROWPITCH * H);
        hp = heap_props(D3D12_HEAP_TYPE_READBACK);
        hr = device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &bd,
                D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&rb));
        printf("T14 CreateCommittedResource(readback) hr=%08lx res=%p\n", (unsigned long)hr, (void *)rb);
        if (FAILED(hr) || !rb) goto done;
        device->CreateRenderTargetView(rtvres, nullptr, rtvheap->GetCPUDescriptorHandleForHeapStart());
        printf("T14 CreateRenderTargetView ok\n");
    }
    hr = alloc->Reset();
    printf("T14 alloc->Reset hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) goto done;
    hr = list->Reset(alloc, pso);
    printf("T14 list->Reset hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) goto done;
    list->SetGraphicsRootSignature(rootsig);
    {
        ID3D12DescriptorHeap *heaps[1] = { srvheap };
        list->SetDescriptorHeaps(1, heaps);
    }
    {
        D3D12_TEXTURE_COPY_LOCATION src = {};
        src.pResource = texup;
        src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        src.PlacedFootprint.Offset = 0;
        src.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        src.PlacedFootprint.Footprint.Width = 2;
        src.PlacedFootprint.Footprint.Height = 2;
        src.PlacedFootprint.Footprint.Depth = 2;
        src.PlacedFootprint.Footprint.RowPitch = TEX_ROW;
        D3D12_TEXTURE_COPY_LOCATION dst = {};
        dst.pResource = tex;
        dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        dst.SubresourceIndex = 0;
        list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        printf("T14 CopyTextureRegion(upload Depth=2 -> tex3d) ok\n");
        D3D12_RESOURCE_BARRIER b = {};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource = tex;
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
        b.Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        list->ResourceBarrier(1, &b);
    }
    list->SetGraphicsRootDescriptorTable(0, srvheap->GetGPUDescriptorHandleForHeapStart());
    list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    {
        D3D12_CPU_DESCRIPTOR_HANDLE rtv = rtvheap->GetCPUDescriptorHandleForHeapStart();
        list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
        D3D12_VIEWPORT vp = {0.0f, 0.0f, (float)W, (float)H, 0.0f, 1.0f};
        D3D12_RECT sc = {0, 0, (LONG)W, (LONG)H};
        list->RSSetViewports(1, &vp);
        list->RSSetScissorRects(1, &sc);
        const float clear[4] = {0.0f, 0.0f, 0.0f, 1.0f};
        list->ClearRenderTargetView(rtv, clear, 0, nullptr);
    }
    list->DrawInstanced(3, 1, 0, 0);
    printf("T14 DrawInstanced(3,1) ok\n");
    {
        D3D12_RESOURCE_BARRIER b = {};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource = rtvres;
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
        b.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
        b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        list->ResourceBarrier(1, &b);
    }
    {
        D3D12_TEXTURE_COPY_LOCATION src = {};
        src.pResource = rtvres;
        src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        src.SubresourceIndex = 0;
        D3D12_TEXTURE_COPY_LOCATION dst = {};
        dst.pResource = rb;
        dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        dst.PlacedFootprint.Offset = 0;
        dst.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        dst.PlacedFootprint.Footprint.Width = W;
        dst.PlacedFootprint.Footprint.Height = H;
        dst.PlacedFootprint.Footprint.Depth = 1;
        dst.PlacedFootprint.Footprint.RowPitch = ROWPITCH;
        list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        printf("T14 CopyTextureRegion(rtv->readback) ok\n");
    }
    hr = list->Close();
    printf("T14 list->Close hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) goto done;
    {
        t0 = GetTickCount64();
        queue->ExecuteCommandLists(1, (ID3D12CommandList *const *)&list);
        printf("T14 ExecuteCommandLists ok\n");
        hr = queue->Signal(fence, 15);
        printf("T14 queue->Signal(15) hr=%08lx\n", (unsigned long)hr);
        if (FAILED(hr)) goto done;
        hr = fence->SetEventOnCompletion(15, ev);
        if (FAILED(hr)) goto done;
        wait_res = WaitForSingleObject(ev, 15000);
        printf("T14 WaitForSingleObject res=%lu elapsed_ms=%llu completed=%llu\n",
               (unsigned long)wait_res, (unsigned long long)(GetTickCount64() - t0),
               (unsigned long long)fence->GetCompletedValue());
        if (wait_res != WAIT_OBJECT_0) goto done;
    }
    {
        void *p = nullptr;
        D3D12_RANGE rr = {0, ROWPITCH * H};
        hr = rb->Map(0, &rr, &p);
        printf("T14 readback->Map hr=%08lx ptr=%p\n", (unsigned long)hr, p);
        if (FAILED(hr) || !p) goto done;
        mismatches = 0;
        for (UINT y = 0; y < H; y++) {
            const UINT32 *row = (const UINT32 *)((const BYTE *)p + y * ROWPITCH);
            for (UINT x = 0; x < W; x++) {
                UINT32 want = (x < W / 2) ? 0xFFFFFFFFu : 0xFF00FF00u;
                if (row[x] != want) {
                    if (mismatches < 8)
                        printf("  T14 mismatch[%u,%u] got=%08x want=%08x\n", x, y, row[x], want);
                    mismatches++;
                }
                if ((y == 0 || y == H - 1) && (x == 0 || x == W - 1))
                    printf("  T14 sample[%u,%u]=%08x\n", x, y, row[x]);
            }
        }
        printf("T14 mismatches=%d/%u\n", mismatches, W * H);
        rb->Unmap(0, nullptr);
    }
    ok = (mismatches == 0);

done:
    if (rb) rb->Release();
    if (rtvres) rtvres->Release();
    if (texup) texup->Release();
    if (tex) tex->Release();
    if (pso) pso->Release();
    if (rtvheap) rtvheap->Release();
    if (srvheap) srvheap->Release();
    if (rootsig) rootsig->Release();
    if (sig) sig->Release();
    if (ps) ps->Release();
    if (vs) vs->Release();
    if (err) err->Release();
    result("T14", ok);
    return ok;
}

int main()
{
    SetUnhandledExceptionFilter(crash_handler);
    setvbuf(stdout, nullptr, _IONBF, 0);
    printf("d3d12probe start\n");

    HRESULT hr;
    IDXGIFactory4 *factory = nullptr;
    hr = CreateDXGIFactory1(IID_PPV_ARGS(&factory));
    printf("CreateDXGIFactory1 hr=%08lx factory=%p\n", (unsigned long)hr, (void *)factory);
    if (FAILED(hr) || !factory) { result("T1", false); return 1; }

    IDXGIAdapter1 *adapters[8] = {};
    IDXGIAdapter1 *chosen = nullptr;
    for (UINT i = 0; i < 8; i++) {
        IDXGIAdapter1 *a = nullptr;
        hr = factory->EnumAdapters1(i, &a);
        if (hr == DXGI_ERROR_NOT_FOUND) { printf("EnumAdapters1[%u] NOT_FOUND\n", i); break; }
        printf("EnumAdapters1[%u] hr=%08lx adapter=%p\n", i, (unsigned long)hr, (void *)a);
        if (FAILED(hr) || !a) break;
        adapters[i] = a;
        DXGI_ADAPTER_DESC1 desc = {};
        hr = a->GetDesc1(&desc);
        printf("  desc hr=%08lx name=%ls vendor=%04x device=%04x flags=%08x vram=%llu sys=%llu shared=%llu luid=%08lx:%08lx\n",
               (unsigned long)hr, desc.Description, desc.VendorId, desc.DeviceId, desc.Flags,
               (unsigned long long)desc.DedicatedVideoMemory, (unsigned long long)desc.DedicatedSystemMemory,
               (unsigned long long)desc.SharedSystemMemory, (unsigned long)desc.AdapterLuid.HighPart,
               (unsigned long)desc.AdapterLuid.LowPart);
        if (!(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) && !chosen)
            chosen = a;
    }

    ID3D12Device *device = nullptr;
    hr = D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device));
    printf("D3D12CreateDevice(NULL, FL11_0) hr=%08lx device=%p\n", (unsigned long)hr, (void *)device);
    if (FAILED(hr) && chosen) {
        hr = D3D12CreateDevice((IUnknown *)chosen, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device));
        printf("D3D12CreateDevice(chosen, FL11_0) hr=%08lx device=%p\n", (unsigned long)hr, (void *)device);
    }
    if (FAILED(hr) && adapters[0]) {
        hr = D3D12CreateDevice((IUnknown *)adapters[0], D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device));
        printf("D3D12CreateDevice(adapter0, FL11_0) hr=%08lx device=%p\n", (unsigned long)hr, (void *)device);
    }
    if (FAILED(hr) || !device) {
        for (int i = 0; i < 8; i++) if (adapters[i]) adapters[i]->Release();
        factory->Release();
        result("T1", false);
        printf("RESULT: FAIL pass=%d fail=%d\n", g_pass, g_fail);
        fflush(stdout);
        TerminateProcess(GetCurrentProcess(), 1);
        return 1;
    }

    D3D12_FEATURE_DATA_D3D12_OPTIONS opts = {};
    hr = device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS, &opts, sizeof(opts));
    printf("CheckFeatureSupport(OPTIONS) hr=%08lx bindingTier=%d resourceHeapTier=%d\n",
           (unsigned long)hr, (int)opts.ResourceBindingTier, (int)opts.ResourceHeapTier);
    printf("GetNodeCount=%u\n", device->GetNodeCount());

    ID3D12CommandQueue *queue = nullptr;
    ID3D12CommandAllocator *alloc = nullptr;
    ID3D12GraphicsCommandList *list = nullptr;
    ID3D12Fence *fence = nullptr;
    ID3D12Resource *upload = nullptr, *def = nullptr, *readback = nullptr;
    HANDLE ev = nullptr;
    int mismatches = -1;
    DWORD wait_res = WAIT_FAILED;
    ULONGLONG t0 = 0;
    bool t2_ok = false;

    D3D12_COMMAND_QUEUE_DESC qd = {};
    qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    qd.Priority = D3D12_COMMAND_QUEUE_PRIORITY_NORMAL;
    qd.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
    hr = device->CreateCommandQueue(&qd, IID_PPV_ARGS(&queue));
    printf("CreateCommandQueue hr=%08lx queue=%p\n", (unsigned long)hr, (void *)queue);
    if (FAILED(hr) || !queue) goto done;

    hr = device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc));
    printf("CreateCommandAllocator hr=%08lx alloc=%p\n", (unsigned long)hr, (void *)alloc);
    if (FAILED(hr) || !alloc) goto done;

    hr = device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc, nullptr, IID_PPV_ARGS(&list));
    printf("CreateCommandList hr=%08lx list=%p\n", (unsigned long)hr, (void *)list);
    if (FAILED(hr) || !list) goto done;
    /* CreateCommandList returns the list in the recording state; close it before Reset. */
    hr = list->Close();
    printf("initial list->Close hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) goto done;

    {
        D3D12_HEAP_PROPERTIES hp = heap_props(D3D12_HEAP_TYPE_UPLOAD);
        D3D12_RESOURCE_DESC rd = buf_desc(4096);
        hr = device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd,
                D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&upload));
        printf("CreateCommittedResource(upload) hr=%08lx res=%p\n", (unsigned long)hr, (void *)upload);
        if (FAILED(hr) || !upload) goto done;

        hp = heap_props(D3D12_HEAP_TYPE_DEFAULT);
        hr = device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd,
                D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&def));
        printf("CreateCommittedResource(default) hr=%08lx res=%p\n", (unsigned long)hr, (void *)def);
        if (FAILED(hr) || !def) goto done;

        hp = heap_props(D3D12_HEAP_TYPE_READBACK);
        hr = device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd,
                D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&readback));
        printf("CreateCommittedResource(readback) hr=%08lx res=%p\n", (unsigned long)hr, (void *)readback);
        if (FAILED(hr) || !readback) goto done;
    }

    void *p = nullptr;
    D3D12_RANGE wr = {0, 4096}, rr = {0, 4096};
    hr = upload->Map(0, &wr, &p);
    printf("upload->Map hr=%08lx ptr=%p\n", (unsigned long)hr, p);
    if (FAILED(hr) || !p) goto done;
    {
        UINT32 *u = (UINT32 *)p;
        for (UINT32 i = 0; i < 1024; i++) u[i] = (i * 2654435761u) ^ (0xA5A50000u + i);
    }
    upload->Unmap(0, nullptr);

    hr = list->Reset(alloc, nullptr);
    printf("list->Reset hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) goto done;
    list->CopyBufferRegion(def, 0, upload, 0, 4096);
    printf("CopyBufferRegion(upload->default) ok\n");
    {
        D3D12_RESOURCE_BARRIER b = {};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource = def;
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
        b.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
        b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        list->ResourceBarrier(1, &b);
        printf("ResourceBarrier(default COPY_DEST->COPY_SOURCE) ok\n");
    }
    list->CopyBufferRegion(readback, 0, def, 0, 4096);
    printf("CopyBufferRegion(default->readback) ok\n");
    hr = list->Close();
    printf("list->Close hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) goto done;

    t0 = GetTickCount64();
    queue->ExecuteCommandLists(1, (ID3D12CommandList *const *)&list);
    printf("ExecuteCommandLists ok\n");

    hr = device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence));
    printf("CreateFence hr=%08lx fence=%p\n", (unsigned long)hr, (void *)fence);
    if (FAILED(hr) || !fence) goto done;
    ev = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!ev) { printf("CreateEventW failed err=%lu\n", (unsigned long)GetLastError()); goto done; }
    hr = queue->Signal(fence, 1);
    printf("queue->Signal hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) goto done;
    hr = fence->SetEventOnCompletion(1, ev);
    printf("SetEventOnCompletion hr=%08lx\n", (unsigned long)hr);
    if (FAILED(hr)) goto done;
    wait_res = WaitForSingleObject(ev, 15000);
    printf("WaitForSingleObject res=%lu elapsed_ms=%llu completed=%llu\n",
           (unsigned long)wait_res, (unsigned long long)(GetTickCount64() - t0),
           (unsigned long long)fence->GetCompletedValue());
    if (wait_res != WAIT_OBJECT_0) goto done;

    hr = readback->Map(0, &rr, &p);
    printf("readback->Map hr=%08lx ptr=%p\n", (unsigned long)hr, p);
    if (FAILED(hr) || !p) goto done;
    {
        UINT32 *u = (UINT32 *)p;
        mismatches = 0;
        for (UINT32 i = 0; i < 1024; i++) {
            UINT32 want = (i * 2654435761u) ^ (0xA5A50000u + i);
            if (u[i] != want) {
                if (mismatches < 8)
                    printf("  mismatch[%u] got=%08x want=%08x\n", i, u[i], want);
                mismatches++;
            }
            if (i < 4) printf("  sample[%u]=%08x\n", i, u[i]);
        }
        printf("mismatches=%d/1024\n", mismatches);
    }
    readback->Unmap(0, nullptr);

    t2_ok = test_compute(device, queue, alloc, list, fence, ev);
    {
        bool t3_ok = test_graphics(device, queue, alloc, list, fence, ev);
        (void)t3_ok;
    }
    {
        bool t4_ok = test_swapchain(device, queue, alloc, list, fence, ev, factory);
        (void)t4_ok;
    }
    {
        bool t5_ok = test_texture(device, queue, alloc, list, fence, ev);
        (void)t5_ok;
    }
    {
        bool t6_ok = test_depth_blend(device, queue, alloc, list, fence, ev);
        (void)t6_ok;
    }
    {
        bool t7_ok = test_vi_cbv(device, queue, alloc, list, fence, ev);
        (void)t7_ok;
    }
    {
        bool t8_ok = test_msaa(device, queue, alloc, list, fence, ev);
        (void)t8_ok;
    }
    {
        bool t9_ok = test_heap_cbv_srv(device, queue, alloc, list, fence, ev);
        (void)t9_ok;
    }
    {
        bool t10_ok = test_mrt(device, queue, alloc, list, fence, ev);
        (void)t10_ok;
    }
    {
        bool t11_ok = test_execute_indirect(device, queue, alloc, list, fence, ev);
        (void)t11_ok;
    }
    {
        bool t12_ok = test_rs11_static_sampler(device, queue, alloc, list, fence, ev);
        (void)t12_ok;
    }
    {
        bool t13_ok = test_texture_array(device, queue, alloc, list, fence, ev);
        (void)t13_ok;
    }
    {
        bool t14_ok = test_texture_3d(device, queue, alloc, list, fence, ev);
        (void)t14_ok;
    }

done:
    if (ev) CloseHandle(ev);
    if (readback) readback->Release();
    if (def) def->Release();
    if (upload) upload->Release();
    if (list) list->Release();
    if (alloc) alloc->Release();
    if (fence) fence->Release();
    if (queue) queue->Release();
    if (device) device->Release();
    for (int i = 0; i < 8; i++) if (adapters[i]) adapters[i]->Release();
    factory->Release();

    bool ok = wait_res == WAIT_OBJECT_0 && mismatches == 0;
    result("T1", ok);
    (void)t2_ok;
    printf("RESULT: %s pass=%d fail=%d\n", g_fail == 0 ? "PASS" : "FAIL", g_pass, g_fail);
    fflush(stdout);
    /* Turnip/ICD process-exit teardown can hang while a VkDevice is live; avoid DLL detach. */
    TerminateProcess(GetCurrentProcess(), g_fail == 0 ? 0 : 1);
    return g_fail == 0 ? 0 : 1;
}
