// feat2.exe <case>: one GPU feature per run. Draws/computes, checks the result, then lists what the driver told the GPU
// (scan of this program's own command memory).
#define COBJMACROS
#define INITGUID
#include <windows.h>
#include <d3d11_4.h>
#include <d3dcompiler.h>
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

static void die(const char *s, HRESULT h)
{
    pr("  FAILED %s %08x\r\n", s, h);
    ExitProcess(1);
}

#define T(x)              \
    do {                  \
        HRESULT h_ = (x); \
        if (FAILED(h_))   \
            die(#x, h_);  \
    } while (0)
#define RES(x) ((ID3D11Resource *)(x))
static ID3D11Device *d;
static ID3D11DeviceContext *c;
#define WW 1236
#define HH 564

static UINT par(UINT v)
{
    v ^= v >> 16;
    v ^= v >> 8;
    v ^= v >> 4;
    return (~(0x6996 >> (v & 15))) & 1;
}

static struct {
    UINT r;
    const char *n;
    UINT v[8], c[8];
} G[] = {{0x8801, "RB_RENDER_CNTL"},
         {0x8870, "RB_DEPTH_PLANE_CNTL(0=early 1=late 2=mixed)"},
         {0x8100, "GRAS_LRZ_CNTL"},
         {0xa800, "SP_VS_CNTL_0"},
         {0xa830, "SP_HS_CNTL_0"},
         {0xa840, "SP_DS_CNTL_0"},
         {0xa870, "SP_GS_CNTL_0"},
         {0xa980, "SP_PS_CNTL_0"},
         {0xa985, "SP_PS_PVT_MEM_PARAM"},
         {0xab05, "SP_PS_INSTR_SIZE"},
         {0xbb10, "SP_PS_CONST_CONFIG"},
         {0xa9b0, "SP_CS_CNTL_0"},
         {0xa9b1, "SP_CS_CNTL_1"},
         {0xa9b6, "SP_CS_PVT_MEM_PARAM"},
         {0xa9bc, "SP_CS_INSTR_SIZE"},
         {0xb987, "SP_CS_CONST_CONFIG"},
         {0xa995, "SP_PS/WAVE a995"},
         {0x9305, "VPC_SO_CNTL"},
         {0x88e3, "RB_RESOLVE_OPERATION"},
         {0x80a1, "GRAS_BIN_CONTROL"},
         {0x0c02, "VSC_BIN_SIZE"},
         {0x0c36, "VSC_DRAW_STRIDE"},
         {0x0c32, "VSC_PRIM_STRIDE"},
         {0x0c10, "VSC_PIPE0"},
         {0x8e07, "RB_CCU_CNTL"},
         {0x8c17, "RB_A2D_DEST_BUFFER_INFO"},
         {0, "CP_SET_MARKER"},
         {0, "packets"}};

static void add(int g, UINT v)
{
    for (int i = 0; i < 8; i++) {
        if (G[g].c[i] && G[g].v[i] != v)
            continue;
        G[g].v[i] = v;
        G[g].c[i]++;
        return;
    }
}

static HANDLE dumpf; /* "D case": all commands go to dump.bin next to the program's folder (header + data of every packet, in memory order) */

static void dump(const UINT *p, UINT n)
{
    DWORD w;
    if (dumpf)
        WriteFile(dumpf, p, n * 4, &w, 0);
}

static void scan(void)
{
    int N = sizeof G / sizeof *G;
    UINT desc[8][3], nd = 0;
    MEMORY_BASIC_INFORMATION m;
    char *a = 0;
    UINT dim = WW | HH << 15;
    while (VirtualQuery(a, &m, sizeof m)) {
        a = (char *)m.BaseAddress + m.RegionSize;
        if (m.State != MEM_COMMIT || m.Protect & (PAGE_GUARD | PAGE_NOACCESS) || !(m.Protect & PAGE_READWRITE) ||
            m.Type == MEM_IMAGE || m.RegionSize > 0x4000000)
            continue;
        UINT *p = m.BaseAddress, n = (UINT)(m.RegionSize / 4);
        for (UINT i = 0; i + 16 < n; i++) {
            UINT h = p[i];
            if ((p[i + 1] & 0x3fffffff) == dim && (p[i] >> 22 & 255) && p[i + 4] && !(p[i + 4] & 63) &&
                p[i + 5] & 0x1ffff) {
                UINT k;
                for (k = 0; k < nd; k++)
                    if (desc[k][0] == p[i] && desc[k][1] == p[i + 3])
                        break;
                if (k == nd && nd < 8) {
                    desc[nd][0] = p[i];
                    desc[nd][1] = p[i + 3];
                    desc[nd++][2] = p[i + 7];
                }
            }
            if (h >> 28 == 4) {
                UINT k = h & 127, r = h >> 8 & 0x3ffff;
                if (!k || (h >> 7 & 1) != par(k) || (h >> 27 & 1) != par(r) || r < 0x500 || r > 0xbfff)
                    continue;
                if (i + 1 + k < n)
                    dump(p + i, k + 1);
                for (int g = 0; g < N - 2; g++)
                    if (G[g].r >= r && G[g].r < r + k && i + 1 + G[g].r - r < n)
                        add(g, p[i + 1 + G[g].r - r]);
                i += k;
            } else if (h >> 28 == 7) {
                UINT k = h & 0x3fff, o = h >> 16 & 127;
                if (!k || (h >> 15 & 1) != par(k) || (h >> 23 & 1) != par(o) || h >> 24 & 15)
                    continue;
                if (i + 1 + k < n)
                    dump(p + i, k + 1);
                if (o == 0x65)
                    add(N - 2, p[i + 1]);
                if (o == 0x2c || o == 0x33 || o == 0x26 || o == 0x12)
                    add(N - 1, o);
            }
        }
    }
    for (int g = 0; g < N; g++)
        if (G[g].c[0]) {
            pr("    %s:", G[g].n);
            for (int i = 0; i < 8 && G[g].c[i]; i++)
                pr(" %x(x%u)", G[g].v[i], G[g].c[i]);
            pr("\r\n");
        }
    for (UINT k = 0; k < nd; k++)
        pr("    texture description: tiled=%u format=%x swap/ms=%08x UBWC=%s\r\n", desc[k][0] & 3,
           desc[k][0] >> 22 & 255, desc[k][0], desc[k][1] >> 28 & 1 ? "YES" : "no");
}

static ID3DBlob *comp(const char *s, const char *e, const char *t)
{
    ID3DBlob *b = 0, *er = 0;
    HRESULT h = D3DCompile(s, lstrlenA(s), 0, 0, 0, e, t, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &b, &er);
    if (FAILED(h)) {
        if (er)
            pr("%s\r\n", (char *)ID3D10Blob_GetBufferPointer(er));
        die("compile", h);
    }
    return b;
}

#define BP(b)     ID3D10Blob_GetBufferPointer(b), ID3D10Blob_GetBufferSize(b)
#define X(f, ...) f(__VA_ARGS__)

static ID3D11Texture2D *tex(DXGI_FORMAT f, UINT s, D3D11_USAGE u, UINT bind, UINT cpu)
{
    D3D11_TEXTURE2D_DESC t = {WW, HH, 1, 1, f, {s, 0}, u, bind, cpu, 0};
    ID3D11Texture2D *r;
    T(ID3D11Device_CreateTexture2D(d, &t, 0, &r));
    return r;
}

static UINT rb(ID3D11Texture2D *t, DXGI_FORMAT f, UINT x, UINT y)
{
    static ID3D11Texture2D *s;
    if (!s)
        s = tex(f, 1, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ);
    ID3D11DeviceContext_CopyResource(c, RES(s), RES(t));
    if (dumpf) { /* before the wait: after a hang the driver releases its command memory */
        ID3D11DeviceContext_Flush(c);
        scan();
        CloseHandle(dumpf);
        dumpf = 0;
    }
    D3D11_MAPPED_SUBRESOURCE m;
    T(ID3D11DeviceContext_Map(c, RES(s), 0, D3D11_MAP_READ, 0, &m));
    UINT v = ((UINT *)((char *)m.pData + y * m.RowPitch))[x];
    ID3D11DeviceContext_Unmap(c, RES(s), 0);
    return v;
}

static const char SRC[] =
    "cbuffer C:register(b0){float4 k;};struct O{float4 p:SV_Position;float2 u:T;};Texture2D<float4> tx:register(t0);Texture2DMS<float4> tm:register(t0);SamplerState sm;"
    "O vs(uint i:SV_VertexID){O o;float2 t=float2((i<<1)&2,i&2);o.u=t;o.p=float4(t*2-1,0.5,1);return o;}"
    "float4 one(O i):SV_Target{return float4(1,0.5,0.25,1);}"
    "float4 smp(O i):SV_Target{return tx.Sample(sm,i.u);}float4 smpms(O i):SV_Target{return (tm.Load(int2(i.p.xy),0)+tm.Load(int2(i.p.xy),1)+tm.Load(int2(i.p.xy),2)+tm.Load(int2(i.p.xy),3))/4;}"
    "float4 dis(O i):SV_Target{if(frac(i.p.x*0.25)<0.5)discard;return 1;}"
    "struct D{float4 c:SV_Target;float z:SV_Depth;};D dep(O i){D o;o.c=1;o.z=i.u.x*0.5;return o;}"
    "[maxvertexcount(6)]void gs(triangle O t[3],inout TriangleStream<O> s){for(int k=0;k<2;k++){for(int j=0;j<3;j++){O o=t[j];o.p.x=o.p.x*0.5+(k?0.5:-0.5);s.Append(o);}s.RestartStrip();}}"
    "struct HC{float e[3]:SV_TessFactor;float i:SV_InsideTessFactor;};HC hc(InputPatch<O,3> p){HC h;h.e[0]=h.e[1]=h.e[2]=h.i=8;return h;}"
    "[domain(\"tri\")][partitioning(\"integer\")][outputtopology(\"triangle_cw\")][outputcontrolpoints(3)][patchconstantfunc(\"hc\")]O hs(InputPatch<O,3> p,uint i:SV_OutputControlPointID){return p[i];}"
    "[domain(\"tri\")]O ds(HC h,float3 b:SV_DomainLocation,const OutputPatch<O,3> p){O o;o.p=p[0].p*b.x+p[1].p*b.y+p[2].p*b.z;o.u=p[0].u*b.x+p[1].u*b.y+p[2].u*b.z;return o;}"
    // many live values: needs more registers than the chip has -> spilling to memory
    "float4 spill(O i):SV_Target{float4 a[96];[unroll]for(int n=0;n<96;n++)a[n]=float4(i.u*(n+1),n*k.x,1)+tx.SampleLevel(sm,i.u+n*0.01,0);float4 r=0;[unroll]for(int m=95;m>=0;m--)r=r*0.5+a[m]*a[(m*37)%96];return r;}"
    "float4 idx(O i):SV_Target{float4 a[64];for(int n=0;n<64;n++)a[n]=i.u.xyxy*n;float4 r=0;for(int m=0;m<64;m++)r+=a[(m*7+int(i.p.x))&63];return r/4096;}"
    "float4 ubo(O i):SV_Target{return float4(sin(k.x)*cos(k.y)+sqrt(k.z)+exp2(k.w),k.yzw)*i.u.xyxy;}"
    "float4 m16(O i):SV_Target{min16float4 a=(min16float4)i.u.xyxy*(min16float4)k;return a*a+(min16float4)k;}"
    "RWStructuredBuffer<uint> uo:register(u0);RWTexture2D<float4> ut:register(u0);RWTexture2D<uint> uu:register(u0);groupshared uint g[1024];"
    "[numthreads(64,1,1)]void csg(uint i:SV_GroupIndex,uint3 gr:SV_GroupID){g[i]=i+gr.x;GroupMemoryBarrierWithGroupSync();uint s=0;for(uint n=0;n<64;n++)s+=g[n];uint o;InterlockedAdd(g[64+(i&1)],1,o);GroupMemoryBarrierWithGroupSync();if(i==0)uo[gr.x]=s+0*g[64];}"
    "[numthreads(8,8,1)]void cst(uint3 i:SV_DispatchThreadID){ut[i.xy]=float4(1,0.5,0.25,1);}[numthreads(8,8,1)]void csu(uint3 i:SV_DispatchThreadID){uu[i.xy]=i.x+i.y*65536;}";

static ID3D11PixelShader *ps(const char *e)
{
    ID3DBlob *b = comp(SRC, e, "ps_5_0");
    ID3D11PixelShader *p;
    T(X(ID3D11Device_CreatePixelShader, d, BP(b), 0, &p));
    return p;
}

static ID3D11ComputeShader *cs(const char *e)
{
    ID3DBlob *b = comp(SRC, e, "cs_5_0");
    ID3D11ComputeShader *p;
    T(X(ID3D11Device_CreateComputeShader, d, BP(b), 0, &p));
    return p;
}

static ID3D11RenderTargetView *rtv(ID3D11Texture2D *t, DXGI_FORMAT f, UINT ms)
{
    D3D11_RENDER_TARGET_VIEW_DESC q = {f, ms > 1 ? D3D11_RTV_DIMENSION_TEXTURE2DMS : D3D11_RTV_DIMENSION_TEXTURE2D};
    ID3D11RenderTargetView *v;
    T(ID3D11Device_CreateRenderTargetView(d, RES(t), &q, &v));
    return v;
}

static ID3D11ShaderResourceView *srv(ID3D11Texture2D *t, DXGI_FORMAT f, UINT ms)
{
    D3D11_SHADER_RESOURCE_VIEW_DESC q = {f, ms > 1 ? D3D11_SRV_DIMENSION_TEXTURE2DMS : D3D11_SRV_DIMENSION_TEXTURE2D};
    if (ms < 2)
        q.Texture2D.MipLevels = 1;
    ID3D11ShaderResourceView *v;
    T(ID3D11Device_CreateShaderResourceView(d, RES(t), &q, &v));
    return v;
}

static ID3D11Texture2D *out;
static ID3D11RenderTargetView *ov;

static void draw(ID3D11RenderTargetView *v, ID3D11DepthStencilView *z, ID3D11PixelShader *p,
                 ID3D11ShaderResourceView *s)
{
    ID3D11ShaderResourceView *n = 0;
    ID3D11DeviceContext_PSSetShaderResources(c, 0, 1, &n);
    ID3D11DeviceContext_OMSetRenderTargets(c, 1, &v, z);
    ID3D11DeviceContext_PSSetShaderResources(c, 0, 1, &s);
    ID3D11DeviceContext_PSSetShader(c, p, 0, 0);
    ID3D11DeviceContext_Draw(c, 3, 0);
}

void start(void)
{
    char *q = GetCommandLineA(), *e = q;
    while (*e)
        e++;
    while (e > q && e[-1] != ' ')
        e--;
#define IS(x) (!lstrcmpA(e, x))
    D3D_FEATURE_LEVEL l[] = {D3D_FEATURE_LEVEL_11_1}, g;
    BOOL warp = 0;
    for (char *z = q; *z; z++)
        if (z[0] == ' ' && z[1] == 'D' && z[2] == ' ')
            dumpf = CreateFileA("C:\\umi-haptics\\t32\\dump.bin", GENERIC_WRITE, 0, 0, CREATE_ALWAYS, 0, 0);
    for (char *z = q; *z; z++)
        if (z[0] == ' ' && z[1] == 'W' && z[2] == ' ')
            warp = 1;
    T(D3D11CreateDevice(0, warp ? D3D_DRIVER_TYPE_WARP : D3D_DRIVER_TYPE_HARDWARE, 0, 0, l, 1, 7, &d, &g, &c));
    pr("[%s]\r\n", e);
    if (IS("caps")) {
        static const struct {
            DXGI_FORMAT f;
            const char *n;
        } F[] = {{71, "BC1"},     {74, "BC2"},        {77, "BC3"},  {80, "BC4"},   {83, "BC5"},   {95, "BC6H"},
                 {98, "BC7"},     {85, "B5G6R5"},     {61, "R8"},   {49, "RG8"},   {54, "R16F"},  {10, "RGBA16F"},
                 {24, "RGB10A2"}, {26, "R11G11B10F"}, {41, "R32F"}, {103, "NV12"}, {104, "P010"}, {134, "ASTC 4x4"},
                 {45, "D24S8"},   {40, "D32F"},       {55, "D16"},  {20, "D32S8"}};

        for (int i = 0; i < sizeof F / sizeof *F; i++) {
            UINT s = 0, m4 = 0, m8 = 0;
            D3D11_FEATURE_DATA_FORMAT_SUPPORT2 s2 = {F[i].f};
            ID3D11Device_CheckFormatSupport(d, F[i].f, &s);
            ID3D11Device_CheckFeatureSupport(d, D3D11_FEATURE_FORMAT_SUPPORT2, &s2, sizeof s2);
            ID3D11Device_CheckMultisampleQualityLevels(d, F[i].f, 4, &m4);
            ID3D11Device_CheckMultisampleQualityLevels(d, F[i].f, 8, &m8);
            pr("  %-11s sample=%u render=%u depth=%u uav=%u uav-read=%u msaa4=%u msaa8=%u\r\n", F[i].n,
               !!(s & D3D11_FORMAT_SUPPORT_SHADER_SAMPLE), !!(s & D3D11_FORMAT_SUPPORT_RENDER_TARGET),
               !!(s & D3D11_FORMAT_SUPPORT_DEPTH_STENCIL), !!(s & D3D11_FORMAT_SUPPORT_TYPED_UNORDERED_ACCESS_VIEW),
               !!(s2.OutFormatSupport2 & D3D11_FORMAT_SUPPORT2_UAV_TYPED_LOAD), !!m4, !!m8);
        }
        D3D11_FEATURE_DATA_THREADING th = {0};
        ID3D11Device_CheckFeatureSupport(d, D3D11_FEATURE_THREADING, &th, sizeof th);
        D3D11_FEATURE_DATA_SHADER_CACHE sc = {0};
        HRESULT h = ID3D11Device_CheckFeatureSupport(d, D3D11_FEATURE_SHADER_CACHE, &sc, sizeof sc);
        D3D11_FEATURE_DATA_D3D11_OPTIONS3 o3 = {0};
        ID3D11Device_CheckFeatureSupport(d, D3D11_FEATURE_D3D11_OPTIONS3, &o3, sizeof o3);
        pr("  shaders created on several threads=%u, command lists in the driver=%u, shader cache flags=%x (%08x), layer from vertex shader=%u\r\n",
           th.DriverConcurrentCreates, th.DriverCommandLists, sc.SupportFlags, h,
           o3.VPAndRTArrayIndexFromAnyShaderFeedingRasterizer);
        ExitProcess(0);
    }
    if (IS("bw")) {
        LARGE_INTEGER F, a, b;
        QueryPerformanceFrequency(&F);
        D3D11_BUFFER_DESC q = {64 << 20, 0, D3D11_BIND_VERTEX_BUFFER, 0, 0, 0};
        ID3D11Buffer *x, *y;
        T(ID3D11Device_CreateBuffer(d, &q, 0, &x));
        T(ID3D11Device_CreateBuffer(d, &q, 0, &y));
        ID3D11Query *ev;
        D3D11_QUERY_DESC k = {D3D11_QUERY_EVENT, 0};
        T(ID3D11Device_CreateQuery(d, &k, &ev));
        for (int r = 0; r < 4; r++) {
            QueryPerformanceCounter(&a);
            for (int i = 0; i < 8; i++)
                ID3D11DeviceContext_CopyResource(c, RES(i & 1 ? x : y), RES(i & 1 ? y : x));
            ID3D11DeviceContext_End(c, (ID3D11Asynchronous *)ev);
            ID3D11DeviceContext_Flush(c);
            while (ID3D11DeviceContext_GetData(c, (ID3D11Asynchronous *)ev, 0, 0, 0) == S_FALSE)
                Sleep(0);
            QueryPerformanceCounter(&b);
            UINT us = (UINT)((b.QuadPart - a.QuadPart) * 1000000 / F.QuadPart);
            pr("  GPU copy 512 MB: %u us = %u MB/s copied (read + write: twice that)\r\n", us,
               (UINT)(536870912ull / us));
        }
        ExitProcess(0);
    }
    out = tex(28, 1, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0);
    D3D11_VIEWPORT vp = {0, 0, WW, HH, 0, 1};
    ID3D11DeviceContext_RSSetViewports(c, 1, &vp);
    {
        D3D11_RASTERIZER_DESC r = {3, 1, 0, 0, 0, 0, 1, 0, 0, 0};
        ID3D11RasterizerState *s;
        T(ID3D11Device_CreateRasterizerState(d, &r, &s));
        ID3D11DeviceContext_RSSetState(c, s);
    }
    {
        float k[4] = {.3f, .4f, .5f, .6f};
        D3D11_BUFFER_DESC b = {16, 0, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
        D3D11_SUBRESOURCE_DATA i = {k};
        ID3D11Buffer *o;
        T(ID3D11Device_CreateBuffer(d, &b, &i, &o));
        ID3D11DeviceContext_PSSetConstantBuffers(c, 0, 1, &o);
    }
    ID3DBlob *vb = comp(SRC, "vs", "vs_5_0");
    ID3D11VertexShader *v;
    T(X(ID3D11Device_CreateVertexShader, d, BP(vb), 0, &v));
    ID3D11DeviceContext_VSSetShader(c, v, 0, 0);
    ID3D11DeviceContext_IASetPrimitiveTopology(c, 4);
    UINT want = 0xff4080ff, got = 0;
    const char *what = "picture";
    UINT rf = 0, vf = 0, sf = 0, ms = 1;

    struct {
        const char *n;
        UINT t, r, s, m;
    } R[] = {{"rgba8", 28, 28, 28, 1},      {"typeless", 27, 29, 28, 1}, {"rgb565", 85, 85, 85, 1},
             {"r8", 61, 61, 61, 1},         {"rgba16f", 10, 10, 10, 1},  {"rgb10a2", 24, 24, 24, 1},
             {"r11g11b10f", 26, 26, 26, 1}, {"msaa4", 28, 28, 28, 4}};

    for (int i = 0; i < 8; i++)
        if (IS(R[i].n)) {
            ID3D11Texture2D *t = tex(R[i].t, R[i].m, 0, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0);
            ov = rtv(out, 28, 1);
            draw(rtv(t, R[i].r, R[i].m), 0, ps("one"), 0);
            draw(ov, 0, ps(R[i].m > 1 ? "smpms" : "smp"), srv(t, R[i].s, R[i].m));
            got = rb(out, 28, 600, 300);
            if (i == 1)
                want = 0xff89bcff;
            if (i == 2)
                want = 0xff4282ff;
            if (i == 3)
                want = 0xff0000ff;
            goto done;
        }
    ov = rtv(out, 28, 1);
    {
        struct {
            const char *n;
            UINT t, v, m;
        } Z[] = {{"d24s8", 45, 45, 1},    {"d32f", 40, 40, 1},          {"d16", 55, 55, 1},
                 {"d24s8ms4", 45, 45, 4}, {"latez-discard", 45, 45, 1}, {"latez-depth", 45, 45, 1}};

        for (int i = 0; i < 6; i++)
            if (IS(Z[i].n)) {
                ID3D11DepthStencilView *z;
                T(ID3D11Device_CreateDepthStencilView(d, RES(tex(Z[i].t, Z[i].m, 0, D3D11_BIND_DEPTH_STENCIL, 0)), 0,
                                                      &z));
                ID3D11DeviceContext_ClearDepthStencilView(c, z, 1, 1, 0);
                ID3D11RenderTargetView *r = ov;
                ID3D11Texture2D *mt = 0;
                if (Z[i].m > 1) {
                    mt = tex(28, 4, 0, D3D11_BIND_RENDER_TARGET, 0);
                    r = rtv(mt, 28, 4);
                }
                draw(r, z, ps(i == 4 ? "dis" : i == 5 ? "dep" : "one"), 0);
                if (mt)
                    ID3D11DeviceContext_ResolveSubresource(c, RES(out), 0, RES(mt), 0, 28);
                got = rb(out, 28, i == 4 ? 602 : 600, 300);
                if (i > 3)
                    want = ~0u;
                goto done;
            }
    }
    if (IS("gs") || IS("tess") || IS("so")) {
        if (IS("gs") || IS("so")) {
            ID3DBlob *b = comp(SRC, "gs", "gs_5_0");
            ID3D11GeometryShader *x;
            if (IS("gs")) {
                T(X(ID3D11Device_CreateGeometryShader, d, BP(b), 0, &x));
            } else {
                D3D11_SO_DECLARATION_ENTRY so = {0, "SV_Position", 0, 0, 4, 0};
                UINT st = 16;
                T(X(ID3D11Device_CreateGeometryShaderWithStreamOutput, d, BP(b), &so, 1, &st, 1, 0, 0, &x));
                D3D11_BUFFER_DESC bd = {4096, 0, D3D11_BIND_STREAM_OUTPUT, 0, 0, 0};
                ID3D11Buffer *o, *s;
                T(ID3D11Device_CreateBuffer(d, &bd, 0, &o));
                UINT z = 0;
                ID3D11DeviceContext_SOSetTargets(c, 1, &o, &z);
                ID3D11DeviceContext_GSSetShader(c, x, 0, 0);
                draw(ov, 0, ps("one"), 0);
                ID3D11DeviceContext_SOSetTargets(c, 0, 0, 0);
                bd.Usage = 3;
                bd.BindFlags = 0;
                bd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                T(ID3D11Device_CreateBuffer(d, &bd, 0, &s));
                ID3D11DeviceContext_CopyResource(c, RES(s), RES(o));
                D3D11_MAPPED_SUBRESOURCE m;
                T(ID3D11DeviceContext_Map(c, RES(s), 0, 1, 0, &m));
                float *f = m.pData;
                what = "stream output w of vertex 0 and 5";
                got = (f[3] == 1.f) + 2 * (f[23] == 1.f) + 4 * (f[2] == .5f);
                want = 7;
                goto done;
            }
            ID3D11DeviceContext_GSSetShader(c, x, 0, 0);
        } else {
            ID3DBlob *b = comp(SRC, "hs", "hs_5_0"), *b2 = comp(SRC, "ds", "ds_5_0");
            ID3D11HullShader *x;
            ID3D11DomainShader *y;
            T(X(ID3D11Device_CreateHullShader, d, BP(b), 0, &x));
            T(X(ID3D11Device_CreateDomainShader, d, BP(b2), 0, &y));
            ID3D11DeviceContext_HSSetShader(c, x, 0, 0);
            ID3D11DeviceContext_DSSetShader(c, y, 0, 0);
            ID3D11DeviceContext_IASetPrimitiveTopology(c, D3D11_PRIMITIVE_TOPOLOGY_3_CONTROL_POINT_PATCHLIST);
        }
        draw(ov, 0, ps("one"), 0);
        got = rb(out, 28, 600, 300);
        goto done;
    }
    {
        const char *P[] = {"spill", "idx", "ubo", "m16"};
        for (int i = 0; i < 4; i++)
            if (IS(P[i])) {
                ID3D11Texture2D *t = tex(28, 1, 0, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0);
                draw(rtv(t, 28, 1), 0, ps("one"), 0);
                draw(ov, 0, ps(P[i]), srv(t, 28, 1));
                got = rb(out, 28, 600, 300);
                want = got;
                what = "colour (not checked)";
                goto done;
            }
    }
    if (IS("cs-shared")) {
        D3D11_BUFFER_DESC b = {4096, 0, D3D11_BIND_UNORDERED_ACCESS, 0, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 4};
        ID3D11Buffer *o, *s;
        T(ID3D11Device_CreateBuffer(d, &b, 0, &o));
        ID3D11UnorderedAccessView *u;
        T(ID3D11Device_CreateUnorderedAccessView(d, RES(o), 0, &u));
        ID3D11DeviceContext_CSSetUnorderedAccessViews(c, 0, 1, &u, 0);
        ID3D11DeviceContext_CSSetShader(c, cs("csg"), 0, 0);
        ID3D11DeviceContext_Dispatch(c, 1000, 1, 1);
        D3D11_BUFFER_DESC r = {4096, 3, 0, D3D11_CPU_ACCESS_READ, 0, 0};
        T(ID3D11Device_CreateBuffer(d, &r, 0, &s));
        ID3D11DeviceContext_CopyResource(c, RES(s), RES(o));
        D3D11_MAPPED_SUBRESOURCE m;
        T(ID3D11DeviceContext_Map(c, RES(s), 0, 1, 0, &m));
        for (UINT i = 0; i < 1000; i++)
            got += ((UINT *)m.pData)[i] != 2016 + 64 * i;
        want = 0;
        what = "wrong group sums";
        goto done;
    }
    if (IS("uav-rgba8") || IS("uav-r32ui")) {
        int u = IS("uav-r32ui");
        ID3D11Texture2D *t = tex(u ? 42 : 28, 1, 0, D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE, 0);
        ID3D11UnorderedAccessView *x;
        T(ID3D11Device_CreateUnorderedAccessView(d, RES(t), 0, &x));
        ID3D11DeviceContext_CSSetUnorderedAccessViews(c, 0, 1, &x, 0);
        ID3D11DeviceContext_CSSetShader(c, cs(u ? "csu" : "cst"), 0, 0);
        ID3D11DeviceContext_Dispatch(c, (WW + 7) / 8, (HH + 7) / 8, 1);
        got = rb(t, u ? 42 : 28, 600, 300);
        if (u)
            want = 600 + 300 * 65536;
        goto done;
    }
    if (IS("upload")) {
        UINT *p = VirtualAlloc(0, WW * HH * 4, MEM_COMMIT, PAGE_READWRITE);
        for (UINT i = 0; i < WW * HH; i++)
            p[i] = want;
        D3D11_TEXTURE2D_DESC t = {WW, HH, 1, 1, 28, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0};
        D3D11_SUBRESOURCE_DATA i = {p, WW * 4};
        ID3D11Texture2D *x;
        T(ID3D11Device_CreateTexture2D(d, &t, &i, &x));
        draw(ov, 0, ps("smp"), srv(x, 28, 1));
        got = rb(out, 28, 600, 300);
        goto done;
    }
    if (IS("bc7") || IS("bc1")) {
        int s = IS("bc7");
        UINT bl = s ? 16 : 8, pt = (WW / 4) * bl;
        char *p = VirtualAlloc(0, pt * (HH / 4), MEM_COMMIT, PAGE_READWRITE);
        for (UINT i = 0; i < (WW / 4) * (HH / 4); i++) {
            if (s) {
                p[i * bl] = 0x40;
                for (int j = 1; j < 16; j++)
                    p[i * bl + j] = 0;
            } else {
                *(UINT *)(p + i * 8) = 0x07e007e0;
            }
        }
        D3D11_TEXTURE2D_DESC t = {WW, HH, 1, 1, s ? 98 : 71, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE,
                                  0,  0};
        D3D11_SUBRESOURCE_DATA i = {p, pt};
        ID3D11Texture2D *x;
        T(ID3D11Device_CreateTexture2D(d, &t, &i, &x));
        draw(ov, 0, ps("smp"), srv(x, t.Format, 1));
        got = rb(out, 28, 600, 300);
        want = s ? 0 : 0xff00ff00;
        goto done;
    }
    pr("  unknown case\r\n");
    ExitProcess(2);
done:
    pr("  %s %08x, expected %08x: %s\r\n", what, got, want, got == want ? "OK" : "DIFFERENT <<<<");
    if (!warp)
        scan();
    ExitProcess(0);
}
