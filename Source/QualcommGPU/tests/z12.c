// z12.exe [runN]: shader-readable D32 depth checked through every route: draw, shader read, compute read, copy, copy of
// the copy, draw again after reading, upload. Direct (small draws) and tiled (many triangles).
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
    va_start(a, f);
    int n = wvsprintfA(b, f, a);
    va_end(a);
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

#define W  2340
#define H  1080
#define CX 20
#define CY 15
static ID3D12Device *d;
static ID3D12GraphicsCommandList *l;
static ID3D12DescriptorHeap *hs, *hr, *hd;
static UINT is, ir, id_;

static ID3D12Resource *mk(UINT heap, UINT dim, UINT w, UINT h, UINT fmt, UINT fl, UINT st, D3D12_CLEAR_VALUE *cv)
{
    D3D12_HEAP_PROPERTIES hp = {heap};
    D3D12_RESOURCE_DESC r = {dim, 0, w, h, 1, 1, fmt, {1, 0}, dim == 1 ? D3D12_TEXTURE_LAYOUT_ROW_MAJOR : 0, fl};
    ID3D12Resource *o = 0;
    HRESULT x = ID3D12Device_CreateCommittedResource(d, &hp, 0, &r, st, cv, &IID_ID3D12Resource, (void **)&o);
    if (x) {
        pr("CreateCommittedResource %08x\r\n", x);
        ExitProcess(2);
    }
    return o;
}

static int g_z;

static ID3D12Resource *mkz(UINT st, D3D12_CLEAR_VALUE *cv)
{
    if (!g_z || g_z == 5)
        return mk(1, 3, W, H, 39, 2, st, g_z ? 0 : cv);
    if (g_z == 6)
        return mk(1, 3, W, H, 19, 2, st, 0);
    if (g_z == 1)
        return mk(1, 3, W, H, 40, 2, st, cv);
    if (g_z >= 7) {
        D3D12_RESOURCE_DESC q = {3, g_z == 8 ? 65536 : 0, W, H, 1, 1, g_z > 12 ? 41 : 39, {1, 0}, 0, 2};
        D3D12_HEAP_DESC h = {0};
        D3D12_RESOURCE_ALLOCATION_INFO a = {0};
        ((void (*)(void *, void *, UINT, UINT, void *))d->lpVtbl->GetResourceAllocationInfo)(d, &a, 0, 1, &q);
        h.SizeInBytes = (a.SizeInBytes * 2 + 65535) & ~65535ull;
        h.Properties.Type = 1;
        if (g_z == 9) {
            h.Properties.Type = 4;
            h.Properties.CPUPageProperty = 1;
            h.Properties.MemoryPoolPreference = 1;
        }
        h.Flags = 0x84;
        if (g_z == 9)
            h.Flags = 0;
        ID3D12Heap *hh = 0;
        HRESULT r = ID3D12Device_CreateHeap(d, &h, &IID_ID3D12Heap, (void **)&hh);
        ID3D12Resource *o = 0;
        if (g_z > 13) {
            static const GUID g10 = {0x517f8718, 0xaa66, 0x49f9, {0xb0, 0x2b, 0xa7, 0xab, 0x89, 0xc0, 0x60, 0x31}};
            ID3D12Device10 *x = 0;
            r = ID3D12Device_QueryInterface(d, &g10, (void **)&x);
            D3D12_RESOURCE_DESC1 q1 = {3, 65536, W, H, 1, 1, 41, {1, 0}, 0, 2};
            DXGI_FORMAT cf[] = {41, 40};
            if (!r)
                r = ID3D12Device10_CreatePlacedResource2(x, hh, 0, &q1, 0, 0, g_z == 14 ? 1 : 2, cf,
                                                         &IID_ID3D12Resource, (void **)&o);
        } else if (!r)
            r = ID3D12Device_CreatePlacedResource(d, hh, 0, &q, 0, 0, &IID_ID3D12Resource, (void **)&o);
        if (r) {
            pr("placed %08x\r\n", r);
            ExitProcess(6);
        }
        return o;
    }
    static const GUID g10 = {0x517f8718, 0xaa66, 0x49f9, {0xb0, 0x2b, 0xa7, 0xab, 0x89, 0xc0, 0x60, 0x31}};
    ID3D12Device10 *x = 0;
    HRESULT r = ID3D12Device_QueryInterface(d, &g10, (void **)&x);
    if (r) {
        pr("no ID3D12Device10 %08x\r\n", r);
        ExitProcess(6);
    }
    D3D12_HEAP_PROPERTIES hp = {1};
    D3D12_RESOURCE_DESC1 q = {3, 0, W, H, 1, 1, g_z == 3 ? 39 : g_z == 4 ? 41 : 40, {1, 0}, 0, 2};
    DXGI_FORMAT cf[] = {40, 41};
    ID3D12Resource *o = 0;
    r = ID3D12Device10_CreateCommittedResource3(x, &hp, 0, &q, 0, cv, 0, 2, cf, &IID_ID3D12Resource, (void **)&o);
    if (r) {
        pr("CreateCommittedResource3 %08x\r\n", r);
        ExitProcess(6);
    }
    return o;
}

static SIZE_T cpu(ID3D12DescriptorHeap *h)
{
    D3D12_CPU_DESCRIPTOR_HANDLE c = {0};
    ((void (*)(void *, void *))h->lpVtbl->GetCPUDescriptorHandleForHeapStart)(h, &c);
    return c.ptr;
}

static UINT64 gpu(ID3D12DescriptorHeap *h)
{
    D3D12_GPU_DESCRIPTOR_HANDLE c = {0};
    ((void (*)(void *, void *))h->lpVtbl->GetGPUDescriptorHandleForHeapStart)(h, &c);
    return c.ptr;
}

static void bar(ID3D12Resource *r, UINT a, UINT b)
{
    D3D12_RESOURCE_BARRIER x = {0};
    x.Transition.pResource = r;
    x.Transition.Subresource = ~0u;
    x.Transition.StateBefore = a;
    x.Transition.StateAfter = b;
    ID3D12GraphicsCommandList_ResourceBarrier(l, 1, &x);
}

static void *heap(UINT t, UINT n, UINT f)
{
    D3D12_DESCRIPTOR_HEAP_DESC x = {t, n, f};
    ID3D12DescriptorHeap *h = 0;
    ID3D12Device_CreateDescriptorHeap(d, &x, &IID_ID3D12DescriptorHeap, (void **)&h);
    return h;
}

#define P (W * 4 + 255 & ~255)

static void cpb(ID3D12Resource *dst, ID3D12Resource *src, UINT fmt, int up)
{
    D3D12_TEXTURE_COPY_LOCATION t = {up ? dst : src, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX},
                                b = {up ? src : dst, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
    b.PlacedFootprint.Footprint.Format = fmt;
    b.PlacedFootprint.Footprint.Width = W;
    b.PlacedFootprint.Footprint.Height = H;
    b.PlacedFootprint.Footprint.Depth = 1;
    b.PlacedFootprint.Footprint.RowPitch = P;
    ID3D12GraphicsCommandList_CopyTextureRegion(l, up ? &t : &b, 0, 0, 0, up ? &b : &t, 0);
}

// 'patch': new driver code only in this process, before anything is created
static void patch(void)
{
    static const UINT R[][3] = {
#ifdef _ARM64_
        {0x8E7B8, 0x370005A8, 0xD503201F}, {0x7FF50, 0xB94BC662, 0x0A2B0D42}, {0x7FF68, 0x360801EB, 0x1400000F}
#else
        {0x1E4818, 0, 0xD503201F}, {0x1958A8, 0, 0x0A2B0D42}, {0x1958C0, 0x360801EB, 0x1400000F}
#endif
    };
    char *m = (void *)GetModuleHandleA("qcdx12arm64xum8280.dll");
    pr("driver at %p\r\n", m);
    if (!m)
        ExitProcess(4);
    for (int i = 0; i < 3; i++) {
        UINT *p = (void *)(m + R[i][0]);
        DWORD o;
        pr("  %x: %08x -> %08x\r\n", R[i][0], *p, R[i][2]);
        if (R[i][1] && *p != R[i][1])
            ExitProcess(5);
        VirtualProtect(p, 4, PAGE_EXECUTE_READWRITE, &o);
        *p = R[i][2];
        VirtualProtect(p, 4, o, &o);
        FlushInstructionCache(GetCurrentProcess(), p, 4);
    }
}

static UINT par(UINT v)
{
    v ^= v >> 16;
    v ^= v >> 8;
    v ^= v >> 4;
    return (0x9669 >> (v & 15)) & 1;
}

static void scan(int sub)
{
    UINT on = 0, off = 0;
    MEMORY_BASIC_INFORMATION m;
    char *a = 0;
    while (VirtualQuery(a, &m, sizeof m)) {
        if (m.State == MEM_COMMIT && !(m.Protect & (PAGE_GUARD | PAGE_NOACCESS)) && (m.Protect & 4) &&
            m.Type != MEM_IMAGE && m.RegionSize < 0x8000000) {
            UINT *q = m.BaseAddress;
            SIZE_T n = m.RegionSize / 4;
            for (SIZE_T k = 12; k + 8 < n; k++) {
                UINT h = q[k], c = h & 0x7f;
                if (h >> 28 != 4 || ((h >> 8) & 0x3ffff) != 0x8900 || c < 2 || c > 3 || ((h >> 7) & 1) != par(c) ||
                    ((h >> 27) & 1) != par(0x8900))
                    continue;
                if (q[k + 1] | q[k + 2]) {
                    on++;
                    pr("    flag %x:%08x pitch %x | next %08x %08x %08x | before", q[k + 2], q[k + 1], q[k + 3],
                       q[k + 4], q[k + 5], q[k + 6]);
                    for (int z = -12; z < 0; z++)
                        pr(" %08x", q[k + z]);
                    pr("\r\n");
                } else
                    off++;
            }
        }
        a = (char *)m.BaseAddress + m.RegionSize;
    }
    pr("%s commands: depth compression buffer set %u times, empty %u times\r\n", sub == 1 ? "small draws" : "big draws",
       on, off);
}

static float cellz(UINT i, UINT f)
{
    return ((i * 7919u + f * 131u) % 997u + 1) / 1024.f;
}

static UINT cell(UINT x, UINT y)
{
    return y * CY / H * CX + x * CX / W;
}

static int edge(UINT x, UINT y)
{
    UINT a = x * CX % W, b = y * CY % H;
    return a < CX * 2 || a > W - CX * 2 || b < CY * 2 || b > H - CY * 2;
}

void start(void)
{
    UINT run = 20;
    for (char *z = GetCommandLineA(); *z; z++)
        if (z[0] == 'r' && z[1] == 'u' && z[2] == 'n') {
            run = 0;
            for (z += 3; *z >= '0' && *z <= '9'; z++)
                run = run * 10 + *z - '0';
            z--;
        }
    HRESULT r = D3D12CreateDevice(0, D3D_FEATURE_LEVEL_11_0, &IID_ID3D12Device, (void **)&d);
    if (r) {
        pr("device %08x\r\n", r);
        ExitProcess(1);
    }
    for (char *z = GetCommandLineA(); *z; z++)
        if (z[0] == 'p' && z[1] == 'a' && z[2] == 't' && z[3] == 'c')
            patch();
        else if (z[0] == 'f' && z[1] == 'm' && z[2] == 't') {
            g_z = z[3] - '0';
            if (z[4] >= '0' && z[4] <= '9')
                g_z = g_z * 10 + z[4] - '0';
        }
    {
        static const UINT F[] = {39, 41, 40, 19, 45, 28};
        static const UINT L[] = {2, 0, 10, 2, 2, 1};
        for (int i = 0; i < 6; i++) {
            D3D12_RESOURCE_DESC q = {3, 0, W, H, 1, 1, F[i], {1, 0}, 0, L[i]};
            D3D12_RESOURCE_ALLOCATION_INFO a = {0};
            ((void (*)(void *, void *, UINT, UINT, void *))d->lpVtbl->GetResourceAllocationInfo)(d, &a, 0, 1, &q);
            pr("size of format %u flags %x: %u KB\r\n", F[i], L[i], (UINT)(a.SizeInBytes >> 10));
        }
    }
    static const char hl[] =
        "cbuffer B:register(b0){float4 o;float z;uint n;};Texture2D<float> T:register(t0);RWByteAddressBuffer U:register(u0);"
        "float4 v(uint i:SV_VertexID):SV_Position{uint q=i/6,k=i%6;float2 c=float2(q%n,q/n)+float2(k==1||k==2||k==4,k==2||k==4||k==5);return float4(o.xy+o.zw*c/n,z,1);}float4 p():SV_Target{return float4(z,0,0,1);}"
        "float4 f(uint i:SV_VertexID):SV_Position{return float4(i==1?3:-1,i==2?3:-1,.5,1);}float4 s(float4 q:SV_Position):SV_Target{uint a=asuint(T.Load(int3(q.xy,0)));return float4(a&255,a>>8&255,a>>16&255,a>>24)/255.;}"
        "[numthreads(8,8,1)]void c(uint3 i:SV_DispatchThreadID){if(i.x<2340&&i.y<1080)U.Store(i.y*9472+i.x*4,asuint(T.Load(int3(i.xy,0))));}";
    HMODULE hc = LoadLibraryA("d3dcompiler_47.dll");
    HRESULT(WINAPI * comp)(LPCVOID, SIZE_T, LPCSTR, void *, void *, LPCSTR, LPCSTR, UINT, UINT, ID3DBlob **,
                           ID3DBlob **) = (void *)GetProcAddress(hc, "D3DCompile");
    ID3DBlob *b[5] = {0}, *e = 0, *sg = 0;
    static const char *en[] = {"v", "p", "f", "s", "c"}, *tg[] = {"vs_5_0", "ps_5_0", "vs_5_0", "ps_5_0", "cs_5_0"};
    for (int i = 0; i < 5; i++)
        if (comp(hl, sizeof hl - 1, 0, 0, 0, en[i], tg[i], 0, 0, b + i, &e)) {
            pr("compile %s: %s\r\n", en[i], e ? ID3D10Blob_GetBufferPointer(e) : "");
            ExitProcess(1);
        }
    D3D12_DESCRIPTOR_RANGE ra = {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 0, 0};
    D3D12_ROOT_PARAMETER rp[3];
    memset(rp, 0, sizeof rp);
    rp[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    rp[0].Constants.Num32BitValues = 6;
    rp[1].DescriptorTable.NumDescriptorRanges = 1;
    rp[1].DescriptorTable.pDescriptorRanges = &ra;
    rp[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
    D3D12_ROOT_SIGNATURE_DESC rd = {3, rp, 0, 0, 0};
    D3D12SerializeRootSignature(&rd, D3D_ROOT_SIGNATURE_VERSION_1, &sg, &e);
    ID3D12RootSignature *rs = 0;
    r = ID3D12Device_CreateRootSignature(d, 0, ID3D10Blob_GetBufferPointer(sg), ID3D10Blob_GetBufferSize(sg),
                                         &IID_ID3D12RootSignature, (void **)&rs);
    if (r) {
        pr("rootsig %08x\r\n", r);
        ExitProcess(1);
    }
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd;
    ID3D12PipelineState *ps[3] = {0};
    for (int k = 0; k < 2; k++) {
        memset(&pd, 0, sizeof pd);
        pd.pRootSignature = rs;
        ID3DBlob *v = b[k ? 2 : 0], *q = b[k ? 3 : 1];
        pd.VS.pShaderBytecode = ID3D10Blob_GetBufferPointer(v);
        pd.VS.BytecodeLength = ID3D10Blob_GetBufferSize(v);
        pd.PS.pShaderBytecode = ID3D10Blob_GetBufferPointer(q);
        pd.PS.BytecodeLength = ID3D10Blob_GetBufferSize(q);
        pd.BlendState.RenderTarget[0].RenderTargetWriteMask = 15;
        pd.SampleMask = ~0u;
        pd.RasterizerState.FillMode = 3;
        pd.RasterizerState.CullMode = 1;
        pd.RasterizerState.DepthClipEnable = 1;
        pd.DepthStencilState.DepthEnable = !k;
        pd.DepthStencilState.DepthWriteMask = 1;
        pd.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS;
        pd.PrimitiveTopologyType = 3;
        pd.NumRenderTargets = 1;
        pd.RTVFormats[0] = 28;
        pd.DSVFormat = k ? 0 : 40;
        pd.SampleDesc.Count = 1;
        r = ID3D12Device_CreateGraphicsPipelineState(d, &pd, &IID_ID3D12PipelineState, (void **)&ps[k]);
        if (r) {
            pr("pipeline %08x\r\n", r);
            ExitProcess(1);
        }
    }
    D3D12_COMPUTE_PIPELINE_STATE_DESC cd = {rs, {ID3D10Blob_GetBufferPointer(b[4]), ID3D10Blob_GetBufferSize(b[4])}};
    r = ID3D12Device_CreateComputePipelineState(d, &cd, &IID_ID3D12PipelineState, (void **)&ps[2]);
    if (r) {
        pr("compute %08x\r\n", r);
        ExitProcess(1);
    }
    D3D12_CLEAR_VALUE cv = {28}, dv = {40};
    dv.DepthStencil.Depth = 1;
    ID3D12Resource *rt = mk(1, 3, W, H, 28, 1, 4, &cv), *z1 = mkz(0x10, &dv), *z2 = mkz(0x400, &dv),
                   *s1 = mk(1, 3, W, H, 28, 1, 4, &cv), *uv = mk(1, 1, P * H, 1, 0, 4, 8, 0),
                   *up = mk(2, 1, P * H, 1, 0, 0, 0xAC3, 0), *rb[7];
    for (int i = 0; i < 7; i++)
        rb[i] = mk(3, 1, P * H, 1, 0, 0, 0x400, 0);
    hs = heap(0, 2, 1);
    hr = heap(2, 2, 0);
    hd = heap(3, 1, 0);
    UINT is = ID3D12Device_GetDescriptorHandleIncrementSize(d, 0),
         ir = ID3D12Device_GetDescriptorHandleIncrementSize(d, 2);
    D3D12_CPU_DESCRIPTOR_HANDLE c0 = {cpu(hr)}, c1 = {cpu(hr) + ir}, cz = {cpu(hd)}, sa = {cpu(hs)},
                                sb = {cpu(hs) + is};
    ID3D12Device_CreateRenderTargetView(d, rt, 0, c0);
    ID3D12Device_CreateRenderTargetView(d, s1, 0, c1);
    D3D12_DEPTH_STENCIL_VIEW_DESC vd = {40, D3D12_DSV_DIMENSION_TEXTURE2D};
    ID3D12Device_CreateDepthStencilView(d, z1, &vd, cz);
    D3D12_SHADER_RESOURCE_VIEW_DESC sd = {41, D3D12_SRV_DIMENSION_TEXTURE2D, D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING};
    sd.Texture2D.MipLevels = 1;
    ID3D12Device_CreateShaderResourceView(d, z1, &sd, sa);
    ID3D12Device_CreateShaderResourceView(d, z2, &sd, sb);
    float *u = 0;
    ID3D12Resource_Map(up, 0, 0, (void **)&u);
    for (UINT y = 0; y < H; y++)
        for (UINT x = 0; x < W; x++)
            u[y * (P / 4) + x] = ((x * 31 + y * 17) & 4095) / 4096.f;
    D3D12_COMMAND_QUEUE_DESC qd = {0};
    ID3D12CommandQueue *q = 0;
    ID3D12Device_CreateCommandQueue(d, &qd, &IID_ID3D12CommandQueue, (void **)&q);
    ID3D12CommandAllocator *al = 0;
    ID3D12Device_CreateCommandAllocator(d, 0, &IID_ID3D12CommandAllocator, (void **)&al);
    ID3D12Device_CreateCommandList(d, 0, 0, al, 0, &IID_ID3D12GraphicsCommandList, (void **)&l);
    ID3D12GraphicsCommandList_Close(l);
    ID3D12Fence *f = 0;
    ID3D12Device_CreateFence(d, 0, 0, &IID_ID3D12Fence, (void **)&f);
    static const char *nm[7] = {"shader read",
                                "compute read",
                                "copy to buffer",
                                "shader read of copied depth",
                                "shader read after drawing again",
                                "copy after drawing again",
                                "shader read of uploaded depth"};
    UINT64 fv = 0, g0 = gpu(hs);
    D3D12_VIEWPORT vp = {0, 0, W, H, 0, 1};
    D3D12_RECT sc = {0, 0, W, H};
    UINT tot = 0;
    for (int sub = 1; sub <= 16; sub *= 16) {
        UINT wrong[7] = {0}, fr[7] = {0}, big = 0;
        for (UINT n = 0; n < run; n++) {
            ID3D12CommandAllocator_Reset(al);
            ID3D12GraphicsCommandList_Reset(l, al, 0);
            ID3D12GraphicsCommandList_SetDescriptorHeaps(l, 1, &hs);
            ID3D12GraphicsCommandList_SetGraphicsRootSignature(l, rs);
            ID3D12GraphicsCommandList_SetComputeRootSignature(l, rs);
            ID3D12GraphicsCommandList_RSSetViewports(l, 1, &vp);
            ID3D12GraphicsCommandList_RSSetScissorRects(l, 1, &sc);
            ID3D12GraphicsCommandList_IASetPrimitiveTopology(l, 4);
            int o = 0;
            if (!fv && (g_z > 1 && g_z < 5 || g_z > 6)) {
                bar(z1, 0, 0x10);
                bar(z2, 0, 0x400);
            }
#define SAMPLE(ix)                                                         \
    {                                                                      \
        ID3D12GraphicsCommandList_OMSetRenderTargets(l, 1, &c1, 0, 0);     \
        ID3D12GraphicsCommandList_SetPipelineState(l, ps[1]);              \
        D3D12_GPU_DESCRIPTOR_HANDLE g = {g0 + (ix) * is};                  \
        ID3D12GraphicsCommandList_SetGraphicsRootDescriptorTable(l, 1, g); \
        ID3D12GraphicsCommandList_DrawInstanced(l, 3, 1, 0, 0);            \
        bar(s1, 4, 0x800);                                                 \
        cpb(rb[o++], s1, 28, 0);                                           \
        bar(s1, 0x800, 4);                                                 \
    }
#define CELLS(F, M)                                                                                                 \
    {                                                                                                               \
        ID3D12GraphicsCommandList_OMSetRenderTargets(l, 1, &c0, 0, &cz);                                            \
        ID3D12GraphicsCommandList_SetPipelineState(l, ps[0]);                                                       \
        for (UINT i = 0; i < CX * CY; i++)                                                                          \
            if (M) {                                                                                                \
                struct {                                                                                            \
                    float a[5];                                                                                     \
                    UINT n;                                                                                         \
                } k = {{-1 + 2.f * (i % CX) / CX, 1 - 2.f * (i / CX) / CY, 2.f / CX, -2.f / CY, cellz(i, F)}, sub}; \
                ID3D12GraphicsCommandList_SetGraphicsRoot32BitConstants(l, 0, 6, &k, 0);                            \
                ID3D12GraphicsCommandList_DrawInstanced(l, 6 * sub * sub, 1, 0, 0);                                 \
            }                                                                                                       \
    }
            ID3D12GraphicsCommandList_ClearDepthStencilView(l, cz, 1, 1.f, 0, 0, 0);
            CELLS(n, i % 5 != 4)
            bar(z1, 0x10, 0xC0);
            SAMPLE(0)
            {
                ID3D12GraphicsCommandList_SetPipelineState(l, ps[2]);
                D3D12_GPU_DESCRIPTOR_HANDLE g = {g0};
                ID3D12GraphicsCommandList_SetComputeRootDescriptorTable(l, 1, g);
                ID3D12GraphicsCommandList_SetComputeRootUnorderedAccessView(l, 2,
                                                                            ID3D12Resource_GetGPUVirtualAddress(uv));
                ID3D12GraphicsCommandList_Dispatch(l, (W + 7) / 8, (H + 7) / 8, 1);
                bar(uv, 8, 0x800);
                ID3D12GraphicsCommandList_CopyResource(l, rb[o++], uv);
                bar(uv, 0x800, 8);
            }
            bar(z1, 0xC0, 0x800);
            cpb(rb[o++], z1, 41, 0);
            ID3D12GraphicsCommandList_CopyResource(l, z2, z1);
            bar(z2, 0x400, 0xC0);
            SAMPLE(1)
            bar(z1, 0x800, 0x10);
            CELLS(n + 1, 1) bar(z1, 0x10, 0xC0);
            SAMPLE(0) bar(z1, 0xC0, 0x800);
            cpb(rb[o++], z1, 41, 0);
            bar(z1, 0x800, 0x10);
            bar(z2, 0xC0, 0x400);
            cpb(z2, up, 41, 1);
            bar(z2, 0x400, 0xC0);
            SAMPLE(1) bar(z2, 0xC0, 0x400);
            r = ID3D12GraphicsCommandList_Close(l);
            if (r) {
                pr("close %08x\r\n", r);
                ExitProcess(1);
            }
            if (!n)
                scan(sub);
            ID3D12CommandList *cl = (void *)l;
            ID3D12CommandQueue_ExecuteCommandLists(q, 1, &cl);
            ID3D12CommandQueue_Signal(q, f, ++fv);
            int w = 0;
            while (ID3D12Fence_GetCompletedValue(f) < fv && w++ < 5000)
                Sleep(1);
            if (w >= 5000) {
                pr("NOT FINISHED, removed %08x\r\n", ID3D12Device_GetDeviceRemovedReason(d));
                ExitProcess(3);
            }
            for (int k = 0; k < 7; k++) {
                float *px = 0;
                ID3D12Resource_Map(rb[k], 0, 0, (void **)&px);
                UINT bad = 0;
                for (UINT y = 0; y < H; y += 1)
                    for (UINT x = 0; x < W; x += 1) {
                        float g = px[y * (P / 4) + x], t;
                        if (k == 6)
                            t = ((x * 31 + y * 17) & 4095) / 4096.f;
                        else {
                            if (edge(x, y))
                                continue;
                            UINT i = cell(x, y);
                            t = i % 5 != 4 ? cellz(i, n) : 1.f;
                            if (k >= 4) {
                                float t2 = cellz(i, n + 1);
                                if (t2 < t)
                                    t = t2;
                            }
                        }
                        float df = g - t;
                        if (df < 0)
                            df = -df;
                        if (!(df < 1e-6f)) {
                            if (!bad && !wrong[k])
                                pr("  first wrong: %s frame %u at %u,%u got %08x want %08x\r\n", nm[k], n, x, y,
                                   *(UINT *)&g, *(UINT *)&t);
                            bad++;
                        }
                    }
                ID3D12Resource_Unmap(rb[k], 0, 0);
                wrong[k] += bad;
                fr[k] += bad != 0;
            }
        }
        for (int k = 0; k < 7; k++) {
            pr("%s %s: %u wrong pixels, %u of %u frames\r\n", sub == 1 ? "small draws" : "big draws  ", nm[k], wrong[k],
               fr[k], run);
            tot += wrong[k];
        }
    }
    pr("Z12 DONE: %u wrong in all, removed reason %08x\r\n", tot, ID3D12Device_GetDeviceRemovedReason(d));
    ExitProcess(tot != 0);
}
