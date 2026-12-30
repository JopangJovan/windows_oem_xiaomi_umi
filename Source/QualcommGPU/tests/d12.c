// d12.exe / d12x64.exe [opN] [runN]: draw a D3D12 scene (clear, depth, two triangles, copy) and check every pixel.
// Taken from p12.c, without its hooks.
#define COBJMACROS
#define INITGUID
#include <windows.h>
#include <dxgi1_4.h>
#include <d3d12.h>
int _fltused = 1;
#pragma function(memset)

void *memset(void *p, int v, size_t n)
{
    volatile char *q = p;
    while (n--)
        *q++ = (char)v;
    return p;
}

#pragma function(memcpy)

void *memcpy(void *d, const void *s, size_t n)
{
    volatile char *q = d;
    const char *r = s;
    while (n--)
        *q++ = *r++;
    return d;
}

static void pr(const char *f, ...)
{
    char b[900];
    DWORD w;
    va_list a;
    __builtin_va_start(a, f);
    int n = wvsprintfA(b, f, a);
    __builtin_va_end(a);
    WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), b, n, &w, 0);
}

static UINT hx(char **z)
{
    UINT v = 0;
    for (;; (*z)++) {
        char c = **z;
        if (c >= '0' && c <= '9')
            v = v * 16 + c - '0';
        else if (c >= 'a' && c <= 'f')
            v = v * 16 + c - 'a' + 10;
        else
            return v;
    }
}

#include <d3dcompiler.h>
static int g_run, g_o;
static UINT g_w = 2340, g_h = 1080;

static ID3D12Resource *mkres(ID3D12Device *d, UINT heap, UINT dim, UINT w, UINT h, UINT fmt, UINT fl, UINT st,
                             D3D12_CLEAR_VALUE *cv)
{
    D3D12_HEAP_PROPERTIES hp = {heap};
    D3D12_RESOURCE_DESC r = {dim, 0, w, h, 1, 1, fmt, {1, 0}, dim == 1 ? D3D12_TEXTURE_LAYOUT_ROW_MAJOR : 0, fl};
    ID3D12Resource *o = 0;
    HRESULT x = ID3D12Device_CreateCommittedResource(d, &hp, 0, &r, st, cv, &IID_ID3D12Resource, (void **)&o);
    if (x)
        pr("CreateCommittedResource %08x\r\n", x);
    return o;
}

static void scanmem(void)
{
}

static void scene(ID3D12Device *d)
{
    for (char *z = GetCommandLineA(); *z; z++)
        if (z[0] == ' ' && z[1] == 'o' && z[2] == 'p') {
            char *y = z + 3;
            g_o = hx(&y);
        }
    if (g_o & 4)
        g_w = g_h = 256;
    static const char hl[] =
        "struct O{float4 p:SV_Position;float4 c:C;};cbuffer B:register(b0){float4 o;float4 col;};O v(uint i:SV_VertexID){O r;r.p=float4(float2((i<<1)&2,i&2)*o.zw+o.xy,col.w,1);r.c=float4(col.xyz,1);return r;}float4 p(O i):SV_Target{return i.c;}O vf(uint i:SV_VertexID){O r;r.p=float4(i==1?3:-1,i==2?3:-1,.5,1);r.c=float4(0,1,0,1);return r;}float4 pf():SV_Target{return float4(0,1,0,1);}";
    HMODULE hc = LoadLibraryA("d3dcompiler_47.dll");
    HRESULT(WINAPI * comp)(LPCVOID, SIZE_T, LPCSTR, void *, void *, LPCSTR, LPCSTR, UINT, UINT, ID3DBlob **,
                           ID3DBlob **) = (void *)GetProcAddress(hc, "D3DCompile");
    ID3DBlob *v = 0, *p = 0, *sg = 0, *e = 0;
    HRESULT r;
    comp(hl, sizeof hl - 1, 0, 0, 0, g_o & 2 ? "vf" : "v", "vs_5_0", 0, 0, &v, &e);
    comp(hl, sizeof hl - 1, 0, 0, 0, g_o & 2 ? "pf" : "p", "ps_5_0", 0, 0, &p, &e);
    pr("shaders %p %p\r\n", v, p);
    D3D12_ROOT_PARAMETER rp = {D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS};
    rp.Constants.Num32BitValues = 8;
    D3D12_ROOT_SIGNATURE_DESC rd = {1, &rp, 0, 0, 0};
    r = D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1, &sg, &e);
    ID3D12RootSignature *rs = 0;
    r = ID3D12Device_CreateRootSignature(d, 0, ID3D10Blob_GetBufferPointer(sg), ID3D10Blob_GetBufferSize(sg),
                                         &IID_ID3D12RootSignature, (void **)&rs);
    pr("root signature %08x\r\n", r);
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd;
    memset(&pd, 0, sizeof pd);
    pd.pRootSignature = rs;
    pd.VS.pShaderBytecode = ID3D10Blob_GetBufferPointer(v);
    pd.VS.BytecodeLength = ID3D10Blob_GetBufferSize(v);
    pd.PS.pShaderBytecode = ID3D10Blob_GetBufferPointer(p);
    pd.PS.BytecodeLength = ID3D10Blob_GetBufferSize(p);
    pd.BlendState.RenderTarget[0].RenderTargetWriteMask = 15;
    pd.SampleMask = ~0u;
    pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pd.RasterizerState.DepthClipEnable = 1;
    pd.DepthStencilState.DepthEnable = !(g_o & 1);
    pd.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
    pd.DepthStencilState.DepthFunc = (g_o & 8)      ? D3D12_COMPARISON_FUNC_ALWAYS
                                     : (g_o & 0x10) ? D3D12_COMPARISON_FUNC_GREATER
                                                    : D3D12_COMPARISON_FUNC_LESS;
    pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pd.NumRenderTargets = 1;
    pd.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
    UINT df = (g_o & 0x20)   ? DXGI_FORMAT_D16_UNORM
              : (g_o & 0x40) ? DXGI_FORMAT_D24_UNORM_S8_UINT
                             : DXGI_FORMAT_D32_FLOAT;
    pd.DSVFormat = df;
    pd.SampleDesc.Count = 1;
    ID3D12PipelineState *ps = 0;
    r = ID3D12Device_CreateGraphicsPipelineState(d, &pd, &IID_ID3D12PipelineState, (void **)&ps);
    pr("pipeline %08x\r\n", r);
    if (r)
        return;
    D3D12_CLEAR_VALUE cv = {DXGI_FORMAT_R8G8B8A8_UNORM, {{0, 0, 1, 1}}}, dv = {df};
    dv.DepthStencil.Depth = (g_o & 0x80) ? 0.f : (g_o & 0x100) ? .5f : 1.f;
    ID3D12Resource *rt = mkres(d, 1, 3, g_w, g_h, 28, 1, D3D12_RESOURCE_STATE_RENDER_TARGET, &cv),
                   *ds = mkres(d, 1, 3, g_w, g_h, df, 2, D3D12_RESOURCE_STATE_DEPTH_WRITE, &dv);
    UINT pitch = (g_w * 4 + 255) & ~255;
    ID3D12Resource *rb = mkres(d, 3, 1, pitch * g_h, 1, 0, 0, D3D12_RESOURCE_STATE_COPY_DEST, 0);
    if (!rt || !ds || !rb)
        return;
    D3D12_DESCRIPTOR_HEAP_DESC hd = {D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1}, hd2 = {D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 1};
    ID3D12DescriptorHeap *h1 = 0, *h2 = 0;
    ID3D12Device_CreateDescriptorHeap(d, &hd, &IID_ID3D12DescriptorHeap, (void **)&h1);
    ID3D12Device_CreateDescriptorHeap(d, &hd2, &IID_ID3D12DescriptorHeap, (void **)&h2);
    D3D12_CPU_DESCRIPTOR_HANDLE c1 = {0}, c2 = {0};
    ((void (WINAPI *)(void *, void *))h1->lpVtbl->GetCPUDescriptorHandleForHeapStart)(h1, &c1);
    ((void (WINAPI *)(void *, void *))h2->lpVtbl->GetCPUDescriptorHandleForHeapStart)(h2, &c2);
    ID3D12Device_CreateRenderTargetView(d, rt, 0, c1);
    ID3D12Device_CreateDepthStencilView(d, ds, 0, c2);
    D3D12_COMMAND_QUEUE_DESC qd = {D3D12_COMMAND_LIST_TYPE_DIRECT};
    ID3D12CommandQueue *q = 0;
    r = ID3D12Device_CreateCommandQueue(d, &qd, &IID_ID3D12CommandQueue, (void **)&q);
    pr("queue %08x\r\n", r);
    ID3D12CommandAllocator *al = 0;
    ID3D12GraphicsCommandList *l = 0;
    ID3D12Device_CreateCommandAllocator(d, D3D12_COMMAND_LIST_TYPE_DIRECT, &IID_ID3D12CommandAllocator, (void **)&al);
    r = ID3D12Device_CreateCommandList(d, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, al, ps, &IID_ID3D12GraphicsCommandList,
                                       (void **)&l);
    pr("command list %08x\r\n", r);
    if (r)
        return;
    ID3D12GraphicsCommandList_OMSetRenderTargets(l, 1, &c1, 0, &c2);
    ID3D12GraphicsCommandList_ClearRenderTargetView(l, c1, cv.Color, 0, 0);
    ID3D12GraphicsCommandList_ClearDepthStencilView(l, c2, D3D12_CLEAR_FLAG_DEPTH,
                                                    (g_o & 0x80)    ? 0.f
                                                    : (g_o & 0x100) ? .5f
                                                                    : 1.f,
                                                    0, 0, 0);
    D3D12_VIEWPORT vp = {0, 0, (float)g_w, (float)g_h, 0, 1};
    D3D12_RECT sc = {0, 0, g_w, g_h};
    ID3D12GraphicsCommandList_RSSetViewports(l, 1, &vp);
    ID3D12GraphicsCommandList_RSSetScissorRects(l, 1, &sc);
    ID3D12GraphicsCommandList_SetGraphicsRootSignature(l, rs);
    ID3D12GraphicsCommandList_IASetPrimitiveTopology(l, D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    // green big triangle near, then red full-screen triangle behind it: red must stay hidden where green is
    static const float k1[8] = {-1, -1, 1, 1, 0, 1, 0, .3f}, k2[8] = {-1, -1, 2, 2, 1, 0, 0, .6f};
    ID3D12GraphicsCommandList_SetGraphicsRoot32BitConstants(l, 0, 8, k1, 0);
    ID3D12GraphicsCommandList_DrawInstanced(l, 3, 1, 0, 0);
    ID3D12GraphicsCommandList_SetGraphicsRoot32BitConstants(l, 0, 8, k2, 0);
    ID3D12GraphicsCommandList_DrawInstanced(l, 3, 1, 0, 0);
    D3D12_RESOURCE_BARRIER b = {0};
    b.Transition.pResource = rt;
    b.Transition.Subresource = ~0u;
    b.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
    b.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
    ID3D12GraphicsCommandList_ResourceBarrier(l, 1, &b);
    D3D12_TEXTURE_COPY_LOCATION s1 = {rt, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX},
                                s2 = {rb, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
    s2.PlacedFootprint.Footprint.Format = 28;
    s2.PlacedFootprint.Footprint.Width = g_w;
    s2.PlacedFootprint.Footprint.Height = g_h;
    s2.PlacedFootprint.Footprint.Depth = 1;
    s2.PlacedFootprint.Footprint.RowPitch = pitch;
    ID3D12GraphicsCommandList_CopyTextureRegion(l, &s2, 0, 0, 0, &s1, 0);
    r = ID3D12GraphicsCommandList_Close(l);
    pr("scene recorded, close %08x\r\n", r);
    if (r)
        return;
    if (!g_run) {
        scanmem();
        return;
    }
    ID3D12Fence *f = 0;
    ID3D12Device_CreateFence(d, 0, 0, &IID_ID3D12Fence, (void **)&f);
    ID3D12CommandList *cl = (void *)l;
    LARGE_INTEGER t0, t1, fr;
    QueryPerformanceFrequency(&fr);
    UINT bad = 0;
    for (int n = 1; n <= g_run; n++) {
        QueryPerformanceCounter(&t0);
        ID3D12CommandQueue_ExecuteCommandLists(q, 1, &cl);
        ID3D12CommandQueue_Signal(q, f, n);
        int w = 0;
        while (ID3D12Fence_GetCompletedValue(f) < (UINT64)n && w++ < 3000)
            Sleep(1);
        QueryPerformanceCounter(&t1);
        if (w >= 3000) {
            pr("frame %d: NOT FINISHED after 3 s, removed reason %08x\r\n", n, ID3D12Device_GetDeviceRemovedReason(d));
            return;
        }
        UINT *px = 0;
        ID3D12Resource_Map(rb, 0, 0, (void **)&px);
        UINT wrong = 0, fx = 0, fy = 0;
        for (UINT y = 0; y < g_h; y++)
            for (UINT x = 0; x < g_w; x++) {
                float X = (x + .5f) / g_w, Y = 1 - (y + .5f) / g_h;
                float ed = X + Y * 1.f - 1.f;
                (void)ed;
                UINT want;
                float s = X + Y;
                if (s < .998f)
                    want = 0xff00ff00;
                else if (s > 1.002f)
                    want = 0xff0000ff;
                else
                    continue;
                if (px[y * (pitch / 4) + x] != want) {
                    if (!wrong++) {
                        fx = x;
                        fy = y;
                    }
                }
            }
        if (wrong)
            bad++;
        if (n < 4 || wrong)
            pr("frame %d: %u us, %u wrong pixels (first %u,%u = %08x)\r\n", n,
               (UINT)((t1.QuadPart - t0.QuadPart) * 1000000 / fr.QuadPart), wrong, fx, fy,
               wrong ? px[fy * (pitch / 4) + fx] : 0);
        if (n == 1) {
            static struct {
                UINT v, c;
            } hc[8];

            UINT hn = 0;
            for (UINT y = 0; y < g_h; y++)
                for (UINT x = 0; x < g_w; x++) {
                    UINT v = px[y * (pitch / 4) + x], i = 0;
                    for (; i < hn; i++)
                        if (hc[i].v == v) {
                            hc[i].c++;
                            break;
                        }
                    if (i == hn && hn < 8) {
                        hc[hn].v = v;
                        hc[hn++].c = 1;
                    }
                }
            for (UINT i = 0; i < hn; i++)
                pr("   colour %08x: %u\r\n", hc[i].v, hc[i].c);
        }
        ID3D12Resource_Unmap(rb, 0, 0);
        if (bad > 5)
            break;
    }
    pr("RUN DONE: %u bad frames of %d, removed reason %08x\r\n", bad, g_run, ID3D12Device_GetDeviceRemovedReason(d));
}

void start(void)
{
    char *z = GetCommandLineA();
    g_run = 1;
    for (; *z; z++)
        if (z[0] == ' ' && z[1] == 'r' && z[2] == 'u' && z[3] == 'n') {
            g_run = 0;
            for (z += 4; *z >= '0' && *z <= '9'; z++)
                g_run = g_run * 10 + *z - '0';
            if (!g_run)
                g_run = 1;
            z--;
        }
    ID3D12Device *d = 0;
    HRESULT r = D3D12CreateDevice(0, D3D_FEATURE_LEVEL_11_0, &IID_ID3D12Device, (void **)&d);
    D3D_FEATURE_LEVEL l[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_12_0,
                             D3D_FEATURE_LEVEL_12_1};
    D3D12_FEATURE_DATA_FEATURE_LEVELS f = {4, l};
    D3D12_FEATURE_DATA_SHADER_MODEL m = {D3D_SHADER_MODEL_6_7};
    D3D12_FEATURE_DATA_D3D12_OPTIONS1 w = {0};
    D3D12_FEATURE_DATA_ARCHITECTURE ar = {0};
    if (d) {
        ID3D12Device_CheckFeatureSupport(d, D3D12_FEATURE_FEATURE_LEVELS, &f, sizeof f);
        for (int k = 0x67; k >= 0x60; k--) {
            m.HighestShaderModel = k;
            if (!ID3D12Device_CheckFeatureSupport(d, D3D12_FEATURE_SHADER_MODEL, &m, sizeof m))
                break;
        }
        ID3D12Device_CheckFeatureSupport(d, D3D12_FEATURE_D3D12_OPTIONS1, &w, sizeof w);
    }
    pr("D3D12 device %08x, highest feature level %x, shader model %x, wave ops %u lanes %u-%u total %u\r\n", r,
       f.MaxSupportedFeatureLevel, m.HighestShaderModel, w.WaveOps, w.WaveLaneCountMin, w.WaveLaneCountMax,
       w.TotalLaneCount);
    if (d)
        scene(d);
    ExitProcess(0);
}
