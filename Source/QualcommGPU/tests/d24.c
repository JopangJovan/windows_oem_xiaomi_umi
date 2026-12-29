// D3D11: clear a D24S8 depth buffer, copy it back and check the value, many times (looks for the lost depth clear while
// a video plays)
#define COBJMACROS
#include <windows.h>
#include <d3d11.h>
int _fltused = 0;
#pragma function(memset)

void *memset(void *p, int v, size_t n)
{
    volatile char *q = p;
    while (n--)
        *q++ = (char)v;
    return p;
}

static void pr(const char *f, ...)
{
    char b[400];
    va_list a;
    __builtin_va_start(a, f);
    int n = wvsprintfA(b, f, a);
    __builtin_va_end(a);
    DWORD w;
    WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), b, n, &w, 0);
}

void start(void)
{
    HMODULE m = LoadLibraryA("d3d11.dll");
    PFN_D3D11_CREATE_DEVICE cr = (void *)GetProcAddress(m, "D3D11CreateDevice");
    ID3D11Device *d = 0;
    ID3D11DeviceContext *c = 0;
    D3D_FEATURE_LEVEL fl = 0;
    HRESULT r = cr(0, D3D_DRIVER_TYPE_HARDWARE, 0, 0, 0, 0, D3D11_SDK_VERSION, &d, &fl, &c);
    pr("device %08x level %x\r\n", r, fl);
    if (r)
        ExitProcess(1);
    char *a = GetCommandLineA();
    while (*a)
        a++;
    if (a[-1] == 'p') { // last letter p: try the fix inside this process
        static const UINT P[][3] = {{0x93248, 0x35000008 | ((0x9326c - 0x93248) >> 2) << 5, 0xD503201F},
                                    {0x9324c, 0x34000000 | ((0x9326c - 0x9324c) >> 2) << 5 | 13, 0xD503201F},
                                    {0x62ca4, 0x52801220 | 10, 0x52800600 | 10},
                                    {0x6af68, 0x52801220 | 12, 0x52800600 | 12},
                                    {0xfcac0, 0x52801220, 0x52800600},
                                    {0x12b870, 0x52801220, 0x52800600},
                                    {0x133490, 0x52801220, 0x52800600},
                                    {0x1401c + 0x120000, 0x52801220 | 10, 0x52800600 | 10}};
        char *q = (void *)GetModuleHandleA("qcdx11arm64xum8280.dll");
        if (!q) {
            pr("driver module not found\r\n");
            ExitProcess(3);
        }
        for (int i = 0; i < 8; i++) {
            UINT *x = (void *)(q + P[i][0]);
            DWORD o;
            if (*x != P[i][1]) {
                pr("%x: found %08x, expected %08x\r\n", P[i][0], *x, P[i][1]);
                ExitProcess(4);
            }
            VirtualProtect(x, 4, PAGE_EXECUTE_READWRITE, &o);
            *x = P[i][2];
            VirtualProtect(x, 4, o, &o);
            FlushInstructionCache(GetCurrentProcess(), x, 4);
        }
        pr("8 trial patches in\r\n");
    }
    for (int t = 0; t < 3; t++) { // 0: depth only, 1: also readable by shaders, 2: D32 for comparison
        D3D11_TEXTURE2D_DESC td = {1920,
                                   1080,
                                   1,
                                   1,
                                   t == 1   ? DXGI_FORMAT_R24G8_TYPELESS
                                   : t == 2 ? DXGI_FORMAT_D32_FLOAT
                                            : DXGI_FORMAT_D24_UNORM_S8_UINT,
                                   {1, 0},
                                   D3D11_USAGE_DEFAULT,
                                   D3D11_BIND_DEPTH_STENCIL | (t == 1 ? D3D11_BIND_SHADER_RESOURCE : 0),
                                   0,
                                   0};
        ID3D11Texture2D *z = 0, *s = 0;
        r = ID3D11Device_CreateTexture2D(d, &td, 0, &z);
        td.Usage = D3D11_USAGE_STAGING;
        td.BindFlags = 0;
        td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        HRESULT r2 = ID3D11Device_CreateTexture2D(d, &td, 0, &s);
        D3D11_DEPTH_STENCIL_VIEW_DESC vd;
        memset(&vd, 0, sizeof vd);
        vd.Format = t == 2 ? DXGI_FORMAT_D32_FLOAT : DXGI_FORMAT_D24_UNORM_S8_UINT;
        vd.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
        ID3D11DepthStencilView *v = 0;
        HRESULT r3 = ID3D11Device_CreateDepthStencilView(d, (void *)z, &vd, &v);
        if (r || r2 || r3) {
            pr("case %d: create failed %08x %08x %08x\r\n", t, r, r2, r3);
            continue;
        }
        UINT bad = 0, mixed = 0, last = 0;
        for (int n = 0; n < 300; n++) {
            int k = n % 3;
            float f = k == 0 ? 1.f : k == 1 ? .5f : 0.f;
            UINT want = t == 2 ? (k == 0   ? 0x3f800000
                                  : k == 1 ? 0x3f000000
                                           : 0)
                               : (k == 0   ? 0xffffff
                                  : k == 1 ? 0x800000
                                           : 0);
            ID3D11DeviceContext_ClearDepthStencilView(c, v, D3D11_CLEAR_DEPTH | ((n & 1) ? D3D11_CLEAR_STENCIL : 0), f,
                                                      0);
            ID3D11DeviceContext_CopyResource(c, (void *)s, (void *)z);
            D3D11_MAPPED_SUBRESOURCE q;
            if (ID3D11DeviceContext_Map(c, (void *)s, 0, D3D11_MAP_READ, 0, &q)) {
                pr("map failed, removed %08x\r\n", ID3D11Device_GetDeviceRemovedReason(d));
                ExitProcess(2);
            }
            UINT w = 0, x = 0;
            for (UINT y = 0; y < 1080; y += 27)
                for (UINT i = 0; i < 1920; i += 16) {
                    UINT g = ((UINT *)((char *)q.pData + y * q.RowPitch))[i];
                    if (t != 2)
                        g &= 0xffffff;
                    UINT e = g > want ? g - want : want - g;
                    if (e > 1) {
                        w++;
                        x = g;
                    }
                }
            ID3D11DeviceContext_Unmap(c, (void *)s, 0);
            if (w) {
                bad++;
                last = x;
                if (w < 40 * 120)
                    mixed++;
            }
        }
        pr("case %d (%s): %u bad clears of 300, %u partly, last wrong value %06x\r\n", t,
           t == 0   ? "D24 depth only"
           : t == 1 ? "D24 shader-readable"
                    : "D32",
           bad, mixed, last);
    }
    pr("done, removed reason %08x\r\n", ID3D11Device_GetDeviceRemovedReason(d));
    ExitProcess(0);
}
