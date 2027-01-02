/* umi-display.sys - display half of the Qualcomm qcdx8280 port on Xiaomi Mi 10 (SM8250, DPU 6.0, 1080x2340 @ 60 Hz, one
 * internal panel). qcdxkm8280.sys calls HookInit() instead of DxgkInitialize() (pointer placed at image+0x2E7E00 when
 * the image loads). The GPU side stays Qualcomm's; the display DDIs are ours. Flips are done by pointing the pipe at
 * the buffer itself through the display's own SMMU bank (no copy). */
#include <ntddk.h>
#include <windef.h>
#include <dispmprt.h>
#include <d3dkmdt.h>
#include <ntstrsafe.h>
#include "dsi.h"
#include "panel90.h"
static BOOLEAN g_Hdr; /* offer HDR (on unless UmiHdr of the service is 0); Windows' own "Use HDR" switches it on */
#define QCDX_SLOT_RVA 0x2E7E00u
#define SEG_MAX       8u
#ifndef LOGNAME
#define LOGNAME L"\\??\\C:\\umi-haptics\\umi-display.log"
#endif
#define TAG 'DimU'
typedef NTSTATUS (*PFN_DXGKINIT)(PDRIVER_OBJECT, PUNICODE_STRING, PDRIVER_INITIALIZATION_DATA);

/* ---------- log: any IRQL -> memory ring; a thread writes it to disk ---------- */
#define LOG_N 4096u

static struct {
    volatile LONG Ready;
    CHAR T[220];
} *g_Log;

static volatile LONG g_LogW;
static LONG g_LogR;
static HANDLE g_LogH;
static LONG64 g_Qf;

static VOID L(const char *f, ...)
{
    if (!g_Log)
        return;
    LONG i = InterlockedIncrement(&g_LogW) - 1;
    va_list a;
    size_t n = 0;
    CHAR *t = g_Log[i & (LOG_N - 1)].T;
    RtlStringCbPrintfA(t, 220, "%08u ", (ULONG)(KeQueryPerformanceCounter(NULL).QuadPart * 1000 / g_Qf));
    RtlStringCbLengthA(t, 220, &n);
    va_start(a, f);
    RtlStringCbVPrintfA(t + n, 216 - n, f, a);
    va_end(a);
    RtlStringCbCatA(t, 220, "\r\n");
    InterlockedExchange(&g_Log[i & (LOG_N - 1)].Ready, i + 1);
}

#define ONCE(n)       \
    static LONG once; \
    if (InterlockedIncrement(&once) <= (n))

static VOID LogThread(PVOID c)
{
    UNREFERENCED_PARAMETER(c);
    LARGE_INTEGER t;
    t.QuadPart = -300000;
    IO_STATUS_BLOCK io;
    size_t n;
    for (;;) {
        while (g_LogR < g_LogW) {
            LONG i = g_LogR;
            if (g_LogW - i > (LONG)LOG_N) {
                g_LogR = g_LogW - LOG_N / 2;
                continue;
            }
            if (g_Log[i & (LOG_N - 1)].Ready != i + 1)
                break;
            RtlStringCbLengthA(g_Log[i & (LOG_N - 1)].T, 220, &n);
            ZwWriteFile(g_LogH, NULL, NULL, NULL, &io, g_Log[i & (LOG_N - 1)].T, (ULONG)n, NULL, NULL);
            g_LogR = i + 1;
        }
        KeDelayExecutionThread(KernelMode, FALSE, &t);
    }
}

/* ---------- state ---------- */
static UMI_DPU D;
static BOOLEAN g_DpuOk, g_Started;
static DXGKRNL_INTERFACE K;
static DXGK_DISPLAY_INFORMATION g_Post;
static DRIVER_INITIALIZATION_DATA O; /* O: Qualcomm's own entry points */
static volatile UCHAR *g_Fb;

static struct {
    ULONG64 Base, Size;
    ULONG Flags;
    BOOLEAN Aper;
    ULONG *Pfn;
    ULONG Pages;
} g_Seg[SEG_MAX + 1];

static struct {
    ULONG64 Key;
    ULONG Seg, Gen, Pages;
} g_Win[WIN_CNT];

static ULONG g_WinNext;
static volatile LONG g_MapGen;
static volatile LONG g_FlipSeq, g_FlipBusy, g_VsyncOn, g_Fail;
static volatile LONG64 g_PendAddr, g_ShownAddr;
static ULONG g_CurWin = ~0u, g_PendWin = ~0u, g_Pitch = UMI_PITCH;
static PEX_TIMER g_Timer;
static LONG g_Early;
static volatile LONG64 g_LastVs;
static volatile LONG g_Ticks, g_Flips, g_Late;

/* ---------- flips ---------- */
static ULONG WindowFor(ULONG seg, ULONG64 addr, ULONG pages)
{ /* returns window index or ~0; any IRQL */
    ULONG w, i;
    if (!seg || seg > SEG_MAX || pages > WIN_PAGES)
        return ~0u;
    LONG gen = g_MapGen;
    for (w = 0; w < WIN_CNT; ++w)
        if (g_Win[w].Key == addr && g_Win[w].Seg == seg && g_Win[w].Gen == (ULONG)gen && g_Win[w].Pages >= pages)
            return w;
    do {
        w = g_WinNext++ % WIN_CNT;
    } while (w == g_CurWin || w == g_PendWin);
    ULONG64 *pte = WinPte(&D, w), first = (addr - g_Seg[seg].Base) >> 12;
    if (addr < g_Seg[seg].Base || addr + ((ULONG64)pages << 12) > g_Seg[seg].Base + g_Seg[seg].Size)
        return ~0u;
    if (g_Seg[seg].Aper) {
        if (!g_Seg[seg].Pfn || first + pages > g_Seg[seg].Pages)
            return ~0u;
        for (i = 0; i < pages; ++i)
            if (!g_Seg[seg].Pfn[first + i])
                return ~0u;
    }
    g_Win[w].Key = ~0ull;
    for (i = 0; i < pages; ++i)
        pte[i] =
            (g_Seg[seg].Aper ? ((ULONG64)g_Seg[seg].Pfn[first + i] << 12) : (addr & ~0xFFFull) + ((ULONG64)i << 12)) |
            PTE_PAGE;
    if (!DpuTlbFlush(&D))
        return ~0u;
    g_Win[w].Seg = seg;
    g_Win[w].Gen = gen;
    g_Win[w].Pages = pages;
    g_Win[w].Key = addr;
    return w;
}

static volatile LONG g_ModeRgba; /* the mode Windows committed shows RGBA surfaces */

static VOID ToFramebuffer(VOID)
{
    if (g_DpuOk) {
        InterlockedExchange(&g_Rgba, 0);
        InterlockedExchange(&g_Pq, 0);
        InterlockedExchange(&g_Ten, 0);
        DpuFlip(&D, (ULONG)UMI_FB_PA, UMI_PITCH);
        g_CurWin = g_PendWin = ~0u;
    }
}

static ULONG PitchOf(const ULONG *al)
{ /* first plausible 32-bit pitch in Qualcomm's allocation record */
    static const ULONG k[] = {4320, 4352, 4416, 4480, 4608};
    for (ULONG j = 0; j < RTL_NUMBER_OF(k); ++j)
        for (ULONG i = 0; i < 96; ++i)
            if (al[i] == k[j])
                return k[j];
    return 0;
}

static volatile LONG64 g_PendId, g_ShownId;
static volatile LONG g_ShownSeq, g_VsType = DXGK_INTERRUPT_CRTC_VSYNC;

static VOID PanelKick(VOID);
static volatile LONG g_LightWant = 1, g_LightDone = 1; /* panel picture on or off, from Windows' display power state */
static volatile LONG g_ModePq, g_PlanePq = -1, g_ModeTen;
static VOID Flip(ULONG seg, ULONG64 ad, const ULONG *al, LONG64 id, ULONG flags, const char *how)
{
    ULONG p = al ? PitchOf(al) : 0, pitch = p ? p : g_Pitch;
    LONG n = InterlockedIncrement(&g_Flips);
    if (n <= 12 || !(n % 1800))
        L("FLIP #%d %s seg=%u addr=%llx alloc=%p pitch=%u(%u) id=%lld flags=%x irql=%u", n, how, seg, ad, al, pitch, p,
          id, flags, KeGetCurrentIrql());
    InterlockedExchange(&g_FlipBusy, 1);
    if (g_DpuOk) {
        ULONG off = (ULONG)(ad & 0xFFF), pages = (off + pitch * UMI_H + 4095) >> 12, w = WindowFor(seg, ad, pages);
        if (w == ~0u) {
            if (InterlockedIncrement(&g_Fail) <= 12)
                L("FLIP no pages for seg=%u addr=%llx", seg, ad);
        } else {
            InterlockedExchange(&g_Rgba, g_ModeRgba);
            /* without overlay support declared Windows labels the HDR10 picture as ordinary RGB: the mode set says
             * what it holds */
            LONG pq = g_ModePq || g_PlanePq == 1;
            if (pq != g_Pq)
                L("HDR picture: %d (plane %d, mode %d), format %x, dspp %x %x %x", pq, g_PlanePq, g_ModePq,
                  RegR(D.Mdss, REG_FORMAT), RegR(D.Mdss, DSPP(0)), RegR(D.Mdss, DSPP(0) + 0x1700),
                  RegR(D.Mdss, DSPP(0) + 0x17C0));
            InterlockedExchange(&g_Pq, g_Hdr ? pq : 0);
            InterlockedExchange(&g_Ten, g_ModeTen);
            DpuFlip(&D, IOVA_WIN_BASE + w * WIN_SIZE + off, pitch);
            static LONG seen = -1;
            if (seen != g_Pq) /* read back after the change */
                L("HDR on screen %d: format %x dspp %x pcc %x gc %x", seen = g_Pq, RegR(D.Mdss, REG_FORMAT),
                  RegR(D.Mdss, DSPP(0)), RegR(D.Mdss, DSPP(0) + 0x1700), RegR(D.Mdss, DSPP(0) + 0x17C0));
            g_PendWin = w;
        }
    }
    InterlockedExchange64(&g_PendAddr, ad);
    InterlockedExchange64(&g_PendId, id);
    InterlockedIncrement(&g_FlipSeq);
    InterlockedExchange(&g_FlipBusy, 0);
}

static NTSTATUS APIENTRY DSetSourceAddress(IN_CONST_HANDLE h, IN_CONST_PDXGKARG_SETVIDPNSOURCEADDRESS a)
{
    UNREFERENCED_PARAMETER(h);
    g_PlanePq = -1;
    Flip(a->PrimarySegment, a->PrimaryAddress.QuadPart, a->hAllocation, g_PendId, a->Flags.Value, "legacy");
    return STATUS_SUCCESS;
}

/* One plane only, but this entry point is mandatory: DisableMPOPlanes uses it before a surface is destroyed (NULL =
 * bugcheck 3B) */
static NTSTATUS APIENTRY DSetSourceAddress3(IN_CONST_HANDLE h, DXGKARG_SETVIDPNSOURCEADDRESSWITHMULTIPLANEOVERLAY3 *a)
{
    UNREFERENCED_PARAMETER(h);
    a->OutputFlags.Value = 0;
    for (UINT i = 0; i < a->PlaneCount; ++i) {
        DXGK_MULTIPLANE_OVERLAY_PLANE3 *q = a->ppPlanes[i];
        q->OutputFlags.Value = 0;
        if (q->LayerIndex)
            continue;
        if (q->InputFlags.Enabled && q->ContextCount) {
            const DXGK_PRIMARYCONTEXTDATA *c = q->ppContextData[0];
            if (g_Hdr) {
                static LONG last = -1;
                LONG cs = q->PlaneAttributes.ColorSpaceType;
                if (cs != last)
                    L("plane colour space %d, SDR white %u", last = cs, q->PlaneAttributes.SDRWhiteLevel);
                g_PlanePq = cs == 12; /* RGB full PQ BT.2020 */
            }
            Flip(c->SegmentId, c->SegmentAddress.QuadPart, c->hAllocation, q->PresentId, q->InputFlags.Value, "plane");
        } else {
            ONCE(12) L("plane 0 off id=%lld", q->PresentId);
            InterlockedExchange(&g_FlipBusy, 1);
            ToFramebuffer();
            InterlockedExchange64(&g_PendAddr, 0);
            InterlockedExchange64(&g_PendId, q->PresentId);
            InterlockedIncrement(&g_FlipSeq);
            InterlockedExchange(&g_FlipBusy, 0);
        }
    }
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY DPostPresent(IN_CONST_HANDLE h, IN_CONST_PDXGKARG_POSTMULTIPLANEOVERLAYPRESENT a)
{
    UNREFERENCED_PARAMETER(h);
    UNREFERENCED_PARAMETER(a);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY DCheckPlanes(IN_CONST_HANDLE h, DXGKARG_CHECKMULTIPLANEOVERLAYSUPPORT3 *a)
{
    UNREFERENCED_PARAMETER(h);
    a->Supported = FALSE;
    RtlZeroMemory(&a->ReturnInfo, sizeof a->ReturnInfo);
    if (g_Hdr && a->PlaneCount == 1) { /* one full-screen picture: 8-bit or HDR10 */
        const DXGK_MULTIPLANE_OVERLAY_ATTRIBUTES3 *p = &a->ppPlanes[0]->PlaneAttributes;
        a->Supported = !a->ppPlanes[0]->LayerIndex && (p->ColorSpaceType == 0 || p->ColorSpaceType == 12) &&
                       p->Rotation <= D3DDDI_ROTATION_IDENTITY && p->DstRect.right == UMI_W &&
                       p->DstRect.bottom == UMI_H && p->SrcRect.right == UMI_W && p->SrcRect.bottom == UMI_H;
        static LONG last = -1;
        if (last != (LONG)p->ColorSpaceType * 2 + a->Supported) {
            last = (LONG)p->ColorSpaceType * 2 + a->Supported;
            L("layer check: colour space %d -> %d", p->ColorSpaceType, a->Supported);
        }
    }
    return STATUS_SUCCESS;
}

#define ONE_F(x) (*(ULONG *)&(x) = 0x3F800000) /* 1.0f without touching the FPU */

static NTSTATUS APIENTRY DPlaneCaps(IN_CONST_HANDLE h, DXGKARG_GETMULTIPLANEOVERLAYCAPS *a)
{
    UNREFERENCED_PARAMETER(h);
    a->MaxPlanes = 1;
    a->MaxRGBPlanes = 1;
    a->MaxYUVPlanes = 0;
    RtlZeroMemory(&a->OverlayCaps, sizeof a->OverlayCaps);
    ONE_F(a->MaxStretchFactor);
    ONE_F(a->MaxShrinkFactor);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY DPostCaps(IN_CONST_HANDLE h, DXGKARG_GETPOSTCOMPOSITIONCAPS *a)
{
    UNREFERENCED_PARAMETER(h);
    ONE_F(a->MaxStretchFactor);
    ONE_F(a->MaxShrinkFactor);
    return STATUS_SUCCESS;
}

/* ---------- panel worker: brightness, refresh rate and night light are applied from one PASSIVE_LEVEL thread, so
 * commands never overlap ---------- */
static const USHORT kDbv[101] = {4,    5,    6,    7,    8,    9,    10,   11,   12,   14,   17,   20,   23,
                                 27,   31,   35,   40,   45,   51,   57,   63,   70,   77,   85,   92,   101,
                                 109,  119,  128,  138,  149,  159,  171,  182,  194,  207,  220,  233,  247,
                                 261,  276,  291,  307,  323,  340,  357,  374,  392,  410,  429,  449,  468,
                                 489,  509,  531,  552,  575,  597,  620,  644,  668,  693,  718,  743,  769,
                                 796,  823,  851,  879,  907,  936,  966,  996,  1026, 1057, 1089, 1121, 1154,
                                 1187, 1220, 1254, 1289, 1324, 1360, 1396, 1433, 1470, 1508, 1546, 1585, 1624,
                                 1664, 1705, 1746, 1787, 1829, 1872, 1915, 1958, 2002, 2047}; /* 0..100 % -> panel
                                                                                                 level, gamma 2.2 */
static UMI_DSI P;
static BOOLEAN g_PanelOk;
static KEVENT g_Kick;
static volatile LONG g_Pct = 73, g_Hz = 60, g_PctDone = -1, g_HzDone = 0 /* unknown: UEFI leaves the panel at 90 */,
                     g_RampGen, g_RampDone;
static KSPIN_LOCK g_RampLock;
static USHORT g_Ramp[768], g_RampWork[768];
static BOOLEAN g_RampOn;

static VOID PanelKick(VOID)
{
    if (g_PanelOk)
        KeSetEvent(&g_Kick, IO_NO_INCREMENT, FALSE);
}

static VOID PanelThread(PVOID c)
{
    UNREFERENCED_PARAMETER(c);
    for (;;) {
        KeWaitForSingleObject(&g_Kick, Executive, KernelMode, FALSE, NULL);
        LONG v;
        if ((v = g_LightWant) != g_LightDone) {
            UCHAR c = v ? 0x29 : 0x28; /* display on / off, as Android */
            if (!v && g_Fb) /* the start logo lies there and would show up under the removed Windows picture */
                for (ULONG i = 0; i < UMI_PITCH * UMI_H / 4; ++i)
                    ((volatile ULONG *)g_Fb)[i] = 0;
            BOOLEAN ok = DsiWrite(&P, &c, 1);
            L("panel %s -> %u", v ? "on" : "off", ok);
            if (ok)
                g_LightDone = v;
        }
        if ((v = g_Hz) != g_HzDone) {
            BOOLEAN ok = PanelHz(&P, v);
            L("panel %d Hz -> %u", v, ok);
            if (ok) {
                if (g_DpuOk)
                    DpuLineClock(&D, v);
                g_HzDone = v;
            } else
                g_Hz = g_HzDone;
        }
        if ((v = g_Pct) != g_PctDone) {
            BOOLEAN ok = PanelDbv(&P, kDbv[v]);
            if (ok)
                g_PctDone = v;
            ONCE(20) L("brightness %d%% (%u) -> %u", v, kDbv[v], ok);
        }
        if ((v = g_RampGen) != g_RampDone && g_DpuOk) {
            KIRQL q;
            KeAcquireSpinLock(&g_RampLock, &q);
            RtlCopyMemory(g_RampWork, g_Ramp, sizeof g_Ramp);
            BOOLEAN on = g_RampOn;
            KeReleaseSpinLock(&g_RampLock, q);
            const USHORT *t = g_RampWork;
            /* Night light only scales the channels: the pipe's colour matrix does exactly that, from the end point of
             * each ramp */
            ULONG m[9] = {0};
            for (ULONG i = 0; i < 3; ++i)
                m[i * 4] = (t[i * 256 + 255] * 0x8000u + 32767) / 65535;
            for (ULONG i = 0; i < 3; ++i)
                g_NightEnc[i] = on ? m[i * 4] : 0x8000;
            if (g_PqNow) { /* the block holds the HDR conversion: night light is folded into it */
                DspPcc(D.Mdss, 0, TRUE);
                DspPcc(D.Mdss, 1, TRUE);
                RegW(D.Mdss, REG_FLUSH, FLUSH_DSPP);
            } else {
                DpuMatrix(&D, on ? m : NULL);
                RegW(D.Mdss, REG_FLUSH, 1u << 13);
            }
            g_RampDone = v;
            ONCE(20) L("night light %u: r=%x g=%x b=%x mid=%x/%x/%x", on, m[0], m[4], m[8], t[128], t[384], t[640]);
        }
    }
}

static VOID PanelStart(VOID)
{
    HANDLE th;
    if (g_PanelOk)
        return;
    KeInitializeEvent(&g_Kick, SynchronizationEvent, FALSE);
    KeInitializeSpinLock(&g_RampLock);
    NTSTATUS st = DsiOpen(&P);
    if (NT_SUCCESS(st))
        st = PsCreateSystemThread(&th, THREAD_ALL_ACCESS, NULL, NULL, NULL, PanelThread, NULL);
    if (NT_SUCCESS(st)) {
        ZwClose(th);
        g_PanelOk = TRUE;
    } else
        DsiClose(&P);
    L("panel control -> %08x", st);
}

/* x^(1/2.2) for a channel gain x in 0..1: the y with y^11 = x^5 */
static float Encoded(float x)
{
    float lo = 0, hi = 1, t = x * x * x * x * x;
    for (int i = 0; i < 20; ++i) {
        float y = (lo + hi) / 2, y2 = y * y, y4 = y2 * y2;
        if (y4 * y4 * y2 * y > t)
            hi = y;
        else
            lo = y;
    }
    return lo;
}

static float Unit(float x)
{
    return x > 0 ? x < 1 ? x : 1 : 0; /* also for "not a number" */
}

static VOID SetRamp(const D3DKMDT_GAMMA_RAMP *g)
{
    KIRQL q;
    if (g->Type == D3DDDI_GAMMARAMP_UNINITIALIZED)
        return;
    /* with HDR on offer Windows sends night light as a matrix and a curve on light: take what they make of white */
    if (g->Type == D3DDDI_GAMMARAMP_MATRIX_3x4 && g->Data.pRaw) {
        const D3DKMDT_3x4_COLORSPACE_TRANSFORM *x = g->Data.pRaw;
        float lin[3], enc[3];
        for (ULONG i = 0; i < 3; ++i) {
            const float *r = x->ColorMatrix3x4[i];
            float w = Unit((r[0] + r[1] + r[2] + r[3]) * x->ScalarMultiplier);
            const D3DDDI_DXGI_RGB *e = &x->LookupTable1D[(ULONG)(w * 4095 + 0.5f)];
            lin[i] = Unit(i == 0 ? e->Red : i == 1 ? e->Green : e->Blue);
            enc[i] = Encoded(lin[i]);
        }
        ONCE(40) L("colour matrix: gains %u %u %u of 1000", (ULONG)(lin[0] * 1000), (ULONG)(lin[1] * 1000),
                   (ULONG)(lin[2] * 1000));
        if (!g_PanelOk)
            return;
        KeAcquireSpinLock(&g_RampLock, &q);
        g_RampOn = TRUE;
        for (ULONG i = 0; i < 3; ++i) {
            g_Ramp[i * 256 + 255] = (USHORT)(enc[i] * 65535 + 0.5f);
            g_NightLin[i] = (ULONG)(lin[i] * 0x8000 + 0.5f);
        }
        InterlockedIncrement(&g_RampGen);
        KeReleaseSpinLock(&g_RampLock, q);
        PanelKick();
        return;
    }
    if (g->Type != D3DDDI_GAMMARAMP_DEFAULT && (g->Type != D3DDDI_GAMMARAMP_RGB256x3x16 || !g->Data.pRgb256x3x16)) {
        L("ramp type %u ignored", g->Type);
        return;
    }
    if (!g_PanelOk)
        return;
    KeAcquireSpinLock(&g_RampLock, &q);
    g_RampOn = g->Type == D3DDDI_GAMMARAMP_RGB256x3x16;
    if (g_RampOn)
        RtlCopyMemory(g_Ramp, g->Data.pRgb256x3x16, sizeof g_Ramp);
    for (ULONG i = 0; i < 3; ++i) { /* the same gain on light, for an HDR picture */
        float e = g_RampOn ? g_Ramp[i * 256 + 255] / 65535.0f : 1;
        g_NightLin[i] = (ULONG)(e * e * 0x8000 + 0.5f); /* gamma 2 is near enough */
    }
    InterlockedIncrement(&g_RampGen);
    KeReleaseSpinLock(&g_RampLock, q);
    PanelKick();
}

static VOID BRef(PVOID c)
{
    UNREFERENCED_PARAMETER(c);
}

static NTSTATUS BPossible(PVOID c, ULONG n, PUCHAR cnt, PUCHAR lv)
{
    UNREFERENCED_PARAMETER(c);
    if (!cnt)
        return STATUS_INVALID_PARAMETER;
    *cnt = 101;
    if (n < 101 || !lv)
        return STATUS_BUFFER_TOO_SMALL;
    for (UCHAR i = 0; i < 101; ++i)
        lv[i] = i;
    return STATUS_SUCCESS;
}

static NTSTATUS BSet(PVOID c, UCHAR b)
{
    UNREFERENCED_PARAMETER(c);
    InterlockedExchange(&g_Pct, min(b, 100));
    PanelKick();
    return STATUS_SUCCESS;
}

static NTSTATUS BGet(PVOID c, PUCHAR b)
{
    UNREFERENCED_PARAMETER(c);
    if (!b)
        return STATUS_INVALID_PARAMETER;
    *b = (UCHAR)g_Pct;
    return STATUS_SUCCESS;
}

static NTSTATUS BCaps(PVOID c, DXGK_BRIGHTNESS_CAPS *b)
{
    UNREFERENCED_PARAMETER(c);
    b->Value = 0;
    return STATUS_SUCCESS;
}

static NTSTATUS BState(PVOID c, DXGK_BRIGHTNESS_STATE *b)
{
    UNREFERENCED_PARAMETER(c);
    UNREFERENCED_PARAMETER(b);
    return STATUS_SUCCESS;
}

static NTSTATUS Brightness(PQUERY_INTERFACE q, USHORT ver)
{
    if (!g_PanelOk)
        return STATUS_NOT_SUPPORTED;
    DXGK_BRIGHTNESS_INTERFACE_2 *i = (PVOID)q->Interface;
    USHORT need = ver == 2 ? sizeof(DXGK_BRIGHTNESS_INTERFACE_2) : sizeof(DXGK_BRIGHTNESS_INTERFACE);
    if (q->Version != ver || q->Size < need)
        return STATUS_NOT_SUPPORTED;
    i->Size = need;
    i->Version = ver;
    i->Context = NULL;
    i->InterfaceReference = BRef;
    i->InterfaceDereference = BRef;
    i->GetPossibleBrightness = BPossible;
    i->SetBrightness = BSet;
    i->GetBrightness = BGet;
    if (ver == 2) {
        i->GetBrightnessCaps = BCaps;
        i->SetBrightnessState = BState;
    }
    L("brightness interface %u ready", ver);
    return STATUS_SUCCESS;
}

#define FRAME100 (g_HzDone == 90 ? 111111 : 166667)

/* ---------- vsync: one-shot timer that keeps itself just behind the panel's real latch point ---------- */
static BOOLEAN VsNotify(PVOID c)
{
    DXGKARGCB_NOTIFY_INTERRUPT_DATA d;
    UNREFERENCED_PARAMETER(c);
    DXGK_MULTIPLANE_OVERLAY_VSYNC_INFO2 v;
    RtlZeroMemory(&d, sizeof d);
    RtlZeroMemory(&v, sizeof v);
    d.InterruptType = g_VsType; /* answer in the format Windows enabled */
    if (g_VsType == DXGK_INTERRUPT_CRTC_VSYNC_WITH_MULTIPLANE_OVERLAY2) {
        v.PresentId = g_ShownId;
        d.CrtcVsyncWithMultiPlaneOverlay2.PhysicalAdapterMask = 1;
        d.CrtcVsyncWithMultiPlaneOverlay2.MultiPlaneOverlayVsyncInfoCount = 1;
        d.CrtcVsyncWithMultiPlaneOverlay2.pMultiPlaneOverlayVsyncInfo = &v;
        d.CrtcVsyncWithMultiPlaneOverlay2.GpuFrequency = g_Qf;
        d.CrtcVsyncWithMultiPlaneOverlay2.GpuClockCounter = g_LastVs;
    } else
        d.CrtcVsync.PhysicalAddress.QuadPart = g_ShownAddr;
    K.DxgkCbNotifyInterrupt(K.DeviceHandle, &d);
    K.DxgkCbQueueDpc(K.DeviceHandle);
    return TRUE;
}

/* The tear line counter restarts at 2340 with every panel refresh, so it tells exactly how long ago (100 ns units) the
 * panel started this frame */
static LONG SinceTear(VOID)
{
    ULONG c = RegR(D.Mdss, REG_INTF1 + 0x298) & 0xFFFF, k = RegR(D.Mdss, REG_INTF1 + 0x288) & 0x7FFFF;
    return c < UMI_H ? 0 : (LONG)((ULONG64)(c - UMI_H) * k * 10000 / 19200);
}

#define VS_AFTER 3000 /* report 0.3 ms after the panel's refresh: by then the pipe has taken a waiting flip */

static VOID VsTimer(PEX_TIMER t, PVOID c)
{
    UNREFERENCED_PARAMETER(c);
    BOOLEAN r;
    if (!g_Started || !g_VsyncOn)
        return;
    LONG frame = FRAME100, ago = g_DpuOk ? SinceTear() : VS_AFTER;
    if (ago < VS_AFTER - 1500) {
        ExSetTimer(t, -(VS_AFTER - ago), 0, NULL);
        ++g_Early;
        return;
    } /* woke just before the refresh was due */
    if (ago > frame)
        ago = frame;
    LONG next = frame + VS_AFTER - ago;
    if (next < 5000)
        next = 5000;
    ExSetTimer(t, -next, 0, NULL);
    LONG s = g_FlipSeq;
    LONG64 p = g_PendAddr,
           id = g_PendId; /* a flip the pipe has not taken yet stays pending; the refresh is reported all the same */
    if (s != g_ShownSeq) {
        if (!g_FlipBusy && (!g_DpuOk || DpuLatched(&D)) && s == g_FlipSeq) {
            g_CurWin = g_PendWin;
            InterlockedExchange64(&g_ShownAddr, p);
            InterlockedExchange64(&g_ShownId, id);
            g_ShownSeq = s;
        } else
            InterlockedIncrement(&g_Late);
    }
    g_LastVs = KeQueryPerformanceCounter(NULL).QuadPart - (LONG64)ago * g_Qf / 10000000;
    LONG n = InterlockedIncrement(&g_Ticks);
    if (n <= 3 || !(n % 3600))
        L("VSYNC #%d type=%d id=%lld shown=%llx flips=%d late=%d early=%d fail=%d fsr=%x", n, g_VsType, g_ShownId,
          g_ShownAddr, g_Flips, g_Late, g_Early, g_Fail, g_DpuOk ? RegR(D.Smmu, CBR(&D, 0x58)) : 0);
    static LONG64 rt;
    static LONG rf, rn, rl;
    ++rn;
    LONG64 dt = g_LastVs - rt;
    if (dt > 2 * g_Qf) {
        LONG f = g_Flips - rf;
        if (rt && dt < 3 * g_Qf && f > 20) {
            L("FPS: %u flips/s x10, %u vsyncs/s x10, late checks %d", (ULONG)(f * 10ll * g_Qf / dt),
              (ULONG)(rn * 10ll * g_Qf / dt), g_Late - rl);
        }
        rt = g_LastVs;
        rf = g_Flips;
        rn = 0;
        rl = g_Late;
    }
    K.DxgkCbSynchronizeExecution(K.DeviceHandle, VsNotify, NULL, 0, &r);
}

static VOID VsEnable(BOOLEAN on)
{
    LONG o = InterlockedExchange(&g_VsyncOn, on);
    if (on && !o && g_Timer && g_Started)
        ExSetTimer(g_Timer, -160000, 0, NULL);
}

static NTSTATUS DCtl(DXGK_INTERRUPT_TYPE t, ULONG st, const char *who)
{
    {
        ONCE(12) L("%s type=%u state=%u", who, t, st);
    }
    if (t != DXGK_INTERRUPT_CRTC_VSYNC && t != DXGK_INTERRUPT_CRTC_VSYNC_WITH_MULTIPLANE_OVERLAY2)
        return STATUS_NOT_SUPPORTED;
    if (st == 0)
        g_VsType = t;
    VsEnable(st == 0);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY DControlInterrupt(IN_CONST_HANDLE h, IN_CONST_DXGK_INTERRUPT_TYPE t, IN_BOOLEAN e)
{
    UNREFERENCED_PARAMETER(h);
    return DCtl(t, !e, "ControlInterrupt");
}

static NTSTATUS APIENTRY DControlInterrupt2(IN_CONST_HANDLE h, IN_CONST_DXGKARG_CONTROLINTERRUPT2 a)
{
    UNREFERENCED_PARAMETER(h);
    return DCtl(a.InterruptType, a.CrtcVsyncState, "ControlInterrupt2");
}

static NTSTATUS APIENTRY DControlInterrupt3(IN_CONST_HANDLE h, CONST DXGKARG_CONTROLINTERRUPT3 *a)
{
    UNREFERENCED_PARAMETER(h);
    return DCtl(a->InterruptType, a->CrtcVsyncState, "ControlInterrupt3");
}

static NTSTATUS APIENTRY DGetScanLine(IN_CONST_HANDLE h, INOUT_PDXGKARG_GETSCANLINE a)
{
    UNREFERENCED_PARAMETER(h);
    LONG64 d = (KeQueryPerformanceCounter(NULL).QuadPart - g_LastVs) * 10000000 / g_Qf % FRAME100;
    ULONG l = (ULONG)(d * 2400 / FRAME100);
    a->InVerticalBlank = l >= UMI_H;
    a->ScanLine = l;
    return STATUS_SUCCESS;
}

/* ---------- modes: one source, one target, 1080x2340 at 90 and 60 Hz ---------- */
static VOID Signal(D3DKMDT_VIDEO_SIGNAL_INFO *v, ULONG hz)
{
    RtlZeroMemory(v, sizeof *v);
    v->VideoStandard = D3DKMDT_VSS_OTHER;
    v->TotalSize.cx = UMI_W + 120;
    v->TotalSize.cy = UMI_H + 60;
    v->ActiveSize.cx = UMI_W;
    v->ActiveSize.cy = UMI_H;
    v->VSyncFreq.Numerator = hz;
    v->VSyncFreq.Denominator = 1;
    v->HSyncFreq.Numerator = 2400 * hz;
    v->HSyncFreq.Denominator = 1;
    v->PixelRate = 1200ull * 2400 * hz;
    v->ScanLineOrdering = D3DDDI_VSSLO_PROGRESSIVE;
}

static VOID Source(D3DKMDT_VIDPN_SOURCE_MODE *m, D3DDDIFORMAT f)
{
    m->Type = D3DKMDT_RMT_GRAPHICS;
    m->Format.Graphics.PrimSurfSize.cx = UMI_W;
    m->Format.Graphics.PrimSurfSize.cy = UMI_H;
    m->Format.Graphics.VisibleRegionSize = m->Format.Graphics.PrimSurfSize;
    m->Format.Graphics.Stride = UMI_PITCH;
    m->Format.Graphics.PixelFormat = f;
    m->Format.Graphics.ColorBasis = D3DKMDT_CB_SRGB;
    m->Format.Graphics.PixelValueAccessMode = D3DKMDT_PVAM_DIRECT;
}

static NTSTATUS SourceSet(const DXGK_VIDPN_INTERFACE *V, D3DKMDT_HVIDPN v, UINT id, BOOLEAN pin)
{
    static const D3DDDIFORMAT f[5] = {D3DDDIFMT_A8R8G8B8, D3DDDIFMT_X8R8G8B8, D3DDDIFMT_A8B8G8R8,
                                      /* only with HDR on offer. With 10-bit scanout and no FP16, Windows offers HDR
                                       * only if there is an A2R10G10B10 mode (dxgkrnl, GetPreferredHdrPixelFormat) */
                                      D3DDDIFMT_A2R10G10B10, D3DDDIFMT_A2B10G10R10}; /* RGBA too: DXGI gives games an empty mode list otherwise */
    D3DKMDT_HVIDPNSOURCEMODESET h;
    const DXGK_VIDPNSOURCEMODESET_INTERFACE *I;
    const D3DKMDT_VIDPN_SOURCE_MODE *p = NULL;
    D3DKMDT_VIDPN_SOURCE_MODE *m;
    NTSTATUS st;
    if (!pin) {
        st = V->pfnAcquireSourceModeSet(v, id, &h, &I);
        if (!NT_SUCCESS(st))
            return st;
        I->pfnAcquirePinnedModeInfo(h, &p);
        if (p)
            I->pfnReleaseModeInfo(h, p);
        V->pfnReleaseSourceModeSet(v, h);
        if (p)
            return STATUS_SUCCESS;
    }
    st = V->pfnCreateNewSourceModeSet(v, id, &h, &I);
    if (!NT_SUCCESS(st))
        return st;
    for (ULONG i = 0; i < (pin ? 1u : g_Hdr ? 5u : 3u); ++i) {
        st = I->pfnCreateNewModeInfo(h, &m);
        if (!NT_SUCCESS(st))
            break;
        Source(m, f[i]);
        D3DKMDT_VIDEO_PRESENT_SOURCE_MODE_ID mid = m->Id;
        st = I->pfnAddMode(h, m);
        if (!NT_SUCCESS(st)) {
            I->pfnReleaseModeInfo(h, m);
            break;
        }
        if (pin)
            st = I->pfnPinMode(h, mid);
    }
    if (NT_SUCCESS(st))
        st = V->pfnAssignSourceModeSet(v, id, h);
    if (!NT_SUCCESS(st))
        V->pfnReleaseSourceModeSet(v, h);
    return st;
}

static NTSTATUS TargetSet(const DXGK_VIDPN_INTERFACE *V, D3DKMDT_HVIDPN v, UINT id, BOOLEAN pin)
{
    D3DKMDT_HVIDPNTARGETMODESET h;
    const DXGK_VIDPNTARGETMODESET_INTERFACE *I;
    const D3DKMDT_VIDPN_TARGET_MODE *p = NULL;
    D3DKMDT_VIDPN_TARGET_MODE *m;
    NTSTATUS st;
    if (!pin) {
        st = V->pfnAcquireTargetModeSet(v, id, &h, &I);
        if (!NT_SUCCESS(st))
            return st;
        I->pfnAcquirePinnedModeInfo(h, &p);
        if (p)
            I->pfnReleaseModeInfo(h, p);
        V->pfnReleaseTargetModeSet(v, h);
        if (p)
            return STATUS_SUCCESS;
    }
    st = V->pfnCreateNewTargetModeSet(v, id, &h, &I);
    if (!NT_SUCCESS(st))
        return st;
    for (ULONG i = g_PanelOk ? 0 : 1; i < (pin && g_PanelOk ? 1u : 2u); ++i) {
        st = I->pfnCreateNewModeInfo(h, &m);
        if (!NT_SUCCESS(st))
            break;
        Signal(&m->VideoSignalInfo, i ? 60 : 90);
        m->Preference = i && g_PanelOk ? D3DKMDT_MP_NOTPREFERRED : D3DKMDT_MP_PREFERRED;
        if (g_Hdr) /* Windows offers HDR only for a target that can carry 10 bits */
            m->WireFormatAndPreference.Rgb = D3DKMDT_BITS_PER_COMPONENT_08 | D3DKMDT_BITS_PER_COMPONENT_10;
        D3DKMDT_VIDEO_PRESENT_TARGET_MODE_ID mid = m->Id;
        st = I->pfnAddMode(h, m);
        if (!NT_SUCCESS(st)) {
            I->pfnReleaseModeInfo(h, m);
            break;
        }
        if (pin)
            st = I->pfnPinMode(h, mid);
    }
    if (NT_SUCCESS(st))
        st = V->pfnAssignTargetModeSet(v, id, h);
    if (!NT_SUCCESS(st))
        V->pfnReleaseTargetModeSet(v, h);
    return st;
}

static NTSTATUS Topo(D3DKMDT_HVIDPN v, const DXGK_VIDPN_INTERFACE **V, D3DKMDT_HVIDPNTOPOLOGY *t,
                     const DXGK_VIDPNTOPOLOGY_INTERFACE **T)
{
    NTSTATUS st = K.DxgkCbQueryVidPnInterface(v, DXGK_VIDPN_INTERFACE_VERSION_V1, V);
    return NT_SUCCESS(st) ? (*V)->pfnGetTopology(v, t, T) : st;
}

static NTSTATUS AddPath(D3DKMDT_HVIDPNTOPOLOGY t, const DXGK_VIDPNTOPOLOGY_INTERFACE *T, BOOLEAN pin)
{
    D3DKMDT_VIDPN_PRESENT_PATH *p;
    D3DDDI_VIDEO_PRESENT_SOURCE_ID s;
    if (NT_SUCCESS(T->pfnGetPathSourceFromTarget(t, 0, &s)))
        return STATUS_SUCCESS;
    NTSTATUS st = T->pfnCreateNewPathInfo(t, &p);
    if (!NT_SUCCESS(st))
        return st;
    p->VidPnSourceId = 0;
    p->VidPnTargetId = 0;
    p->ImportanceOrdinal = D3DKMDT_VPPI_PRIMARY;
    p->ContentTransformation.Scaling = pin ? D3DKMDT_VPPS_IDENTITY : D3DKMDT_VPPS_UNPINNED;
    RtlZeroMemory(&p->ContentTransformation.ScalingSupport, sizeof p->ContentTransformation.ScalingSupport);
    p->ContentTransformation.ScalingSupport.Identity = 1;
    p->ContentTransformation.Rotation = pin ? D3DKMDT_VPPR_IDENTITY : D3DKMDT_VPPR_UNPINNED;
    RtlZeroMemory(&p->ContentTransformation.RotationSupport, sizeof p->ContentTransformation.RotationSupport);
    p->ContentTransformation.RotationSupport.Identity = 1;
    p->ContentTransformation.RotationSupport.Offset0 = 1;
    p->VidPnTargetColorBasis = D3DKMDT_CB_SRGB;
    p->VidPnTargetColorCoeffDynamicRanges.FirstChannel = p->VidPnTargetColorCoeffDynamicRanges.SecondChannel =
        p->VidPnTargetColorCoeffDynamicRanges.ThirdChannel = g_Hdr ? 10 : 8;
    p->Content = D3DKMDT_VPPC_GRAPHICS;
    p->CopyProtection.CopyProtectionType = D3DKMDT_VPPMT_NOPROTECTION;
    p->GammaRamp.Type = D3DDDI_GAMMARAMP_DEFAULT;
    st = T->pfnAddPath(t, p);
    if (!NT_SUCCESS(st))
        T->pfnReleasePathInfo(t, p);
    return st;
}

static NTSTATUS APIENTRY DIsSupported(IN_CONST_HANDLE h, INOUT_PDXGKARG_ISSUPPORTEDVIDPN a)
{
    UNREFERENCED_PARAMETER(h);
    {
        ONCE(10) L("IsSupportedVidPn");
    }
    a->IsVidPnSupported = TRUE;
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY DRecFunctional(IN_CONST_HANDLE h, IN_CONST_PDXGKARG_RECOMMENDFUNCTIONALVIDPN_CONST a)
{
    UNREFERENCED_PARAMETER(h);
    const DXGK_VIDPN_INTERFACE *V;
    D3DKMDT_HVIDPNTOPOLOGY t;
    const DXGK_VIDPNTOPOLOGY_INTERFACE *T;
    if (a->RequestReason == DXGK_RFVR_HOTKEY)
        return STATUS_GRAPHICS_NO_RECOMMENDED_FUNCTIONAL_VIDPN;
    NTSTATUS st = Topo(a->hRecommendedFunctionalVidPn, &V, &t, &T);
    if (NT_SUCCESS(st))
        st = AddPath(t, T, TRUE);
    if (NT_SUCCESS(st))
        st = SourceSet(V, a->hRecommendedFunctionalVidPn, 0, TRUE);
    if (NT_SUCCESS(st))
        st = TargetSet(V, a->hRecommendedFunctionalVidPn, 0, TRUE);
    L("RecommendFunctionalVidPn reason=%u -> %08x", a->RequestReason, st);
    return st;
}

static NTSTATUS APIENTRY DRecTopology(IN_CONST_HANDLE h, IN_CONST_PDXGKARG_RECOMMENDVIDPNTOPOLOGY_CONST a)
{
    UNREFERENCED_PARAMETER(h);
    UNREFERENCED_PARAMETER(a);
    return STATUS_GRAPHICS_NO_RECOMMENDED_VIDPN_TOPOLOGY;
}

static NTSTATUS APIENTRY DEnumCofunc(IN_CONST_HANDLE h, IN_CONST_PDXGKARG_ENUMVIDPNCOFUNCMODALITY_CONST a)
{
    UNREFERENCED_PARAMETER(h);
    const DXGK_VIDPN_INTERFACE *V;
    D3DKMDT_HVIDPNTOPOLOGY t;
    const DXGK_VIDPNTOPOLOGY_INTERFACE *T;
    const D3DKMDT_VIDPN_PRESENT_PATH *p, *n;
    D3DKMDT_HVIDPN v = a->hConstrainingVidPn;
    NTSTATUS st = Topo(v, &V, &t, &T);
    if (!NT_SUCCESS(st))
        goto done;
    st = T->pfnAcquireFirstPathInfo(t, &p);
    if (st == STATUS_GRAPHICS_DATASET_IS_EMPTY)
        return STATUS_SUCCESS;
    while (NT_SUCCESS(st)) {
        D3DKMDT_VIDPN_PRESENT_PATH u = *p;
        BOOLEAN ch = FALSE;
        if (!(a->EnumPivotType == D3DKMDT_EPT_VIDPNSOURCE && a->EnumPivot.VidPnSourceId == p->VidPnSourceId))
            st = SourceSet(V, v, p->VidPnSourceId, FALSE);
        if (NT_SUCCESS(st) &&
            !(a->EnumPivotType == D3DKMDT_EPT_VIDPNTARGET && a->EnumPivot.VidPnTargetId == p->VidPnTargetId))
            st = TargetSet(V, v, p->VidPnTargetId, FALSE);
        if (a->EnumPivotType != D3DKMDT_EPT_SCALING && p->ContentTransformation.Scaling == D3DKMDT_VPPS_UNPINNED) {
            RtlZeroMemory(&u.ContentTransformation.ScalingSupport, sizeof u.ContentTransformation.ScalingSupport);
            u.ContentTransformation.ScalingSupport.Identity = 1;
            ch = TRUE;
        }
        if (a->EnumPivotType != D3DKMDT_EPT_ROTATION && p->ContentTransformation.Rotation == D3DKMDT_VPPR_UNPINNED) {
            RtlZeroMemory(&u.ContentTransformation.RotationSupport, sizeof u.ContentTransformation.RotationSupport);
            u.ContentTransformation.RotationSupport.Identity = 1;
            u.ContentTransformation.RotationSupport.Offset0 = 1;
            ch = TRUE;
        }
        if (NT_SUCCESS(st) && ch)
            st = T->pfnUpdatePathSupportInfo(t, &u);
        NTSTATUS s2 = T->pfnAcquireNextPathInfo(t, p, &n);
        T->pfnReleasePathInfo(t, p);
        if (!NT_SUCCESS(st)) {
            if (s2 == STATUS_SUCCESS)
                T->pfnReleasePathInfo(t, n);
            break;
        }
        if (s2 != STATUS_SUCCESS)
            break;
        p = n;
    }
done:
    {
        ONCE(10) L("EnumCofunc pivot=%u -> %08x", a->EnumPivotType, st);
    }
    return st;
}

static NTSTATUS APIENTRY DRecMonitor(IN_CONST_HANDLE h, IN_CONST_PDXGKARG_RECOMMENDMONITORMODES_CONST a)
{
    UNREFERENCED_PARAMETER(h);
    D3DKMDT_MONITOR_SOURCE_MODE *m;
    const DXGK_MONITORSOURCEMODESET_INTERFACE *I = a->pMonitorSourceModeSetInterface;
    NTSTATUS st = STATUS_SUCCESS;
    for (ULONG i = g_PanelOk ? 0 : 1; i < 2; ++i) {
        st = I->pfnCreateNewModeInfo(a->hMonitorSourceModeSet, &m);
        if (!NT_SUCCESS(st))
            return st;
        Signal(&m->VideoSignalInfo, i ? 60 : 90);
        m->ColorBasis = D3DKMDT_CB_SRGB;
        m->ColorCoeffDynamicRanges.FirstChannel = m->ColorCoeffDynamicRanges.SecondChannel =
            m->ColorCoeffDynamicRanges.ThirdChannel = g_Hdr ? 10 : 8;
        m->ColorCoeffDynamicRanges.FourthChannel = 0;
        m->Origin = D3DKMDT_MCO_DRIVER;
        m->Preference = i && g_PanelOk ? D3DKMDT_MP_NOTPREFERRED : D3DKMDT_MP_PREFERRED;
        st = I->pfnAddMode(a->hMonitorSourceModeSet, m);
        if (!NT_SUCCESS(st)) {
            I->pfnReleaseModeInfo(a->hMonitorSourceModeSet, m);
            if (st == STATUS_GRAPHICS_MODE_ALREADY_IN_MODESET)
                st = STATUS_SUCCESS;
        }
    }
    L("RecommendMonitorModes -> %08x", st);
    return st;
}

static NTSTATUS APIENTRY DCommit(IN_CONST_HANDLE h, IN_CONST_PDXGKARG_COMMITVIDPN_CONST a)
{
    UNREFERENCED_PARAMETER(h);
    const DXGK_VIDPN_INTERFACE *V;
    D3DKMDT_HVIDPNTOPOLOGY t;
    const DXGK_VIDPNTOPOLOGY_INTERFACE *T;
    SIZE_T n = 0;
    NTSTATUS st = Topo(a->hFunctionalVidPn, &V, &t, &T);
    if (NT_SUCCESS(st))
        T->pfnGetNumPaths(t, &n);
    ULONG cx = 0, cy = 0, str = 0, fmt = 0;
    if (n) {
        D3DKMDT_HVIDPNSOURCEMODESET s;
        const DXGK_VIDPNSOURCEMODESET_INTERFACE *I;
        const D3DKMDT_VIDPN_SOURCE_MODE *m = NULL;
        if (NT_SUCCESS(V->pfnAcquireSourceModeSet(a->hFunctionalVidPn, 0, &s, &I))) {
            I->pfnAcquirePinnedModeInfo(s, &m);
            if (m) {
                cx = m->Format.Graphics.PrimSurfSize.cx;
                cy = m->Format.Graphics.PrimSurfSize.cy;
                str = m->Format.Graphics.Stride;
                fmt = m->Format.Graphics.PixelFormat;
                I->pfnReleaseModeInfo(s, m);
            }
            V->pfnReleaseSourceModeSet(a->hFunctionalVidPn, s);
        }
    }
    ULONG hz = 0;
    if (n) {
        D3DKMDT_HVIDPNTARGETMODESET s;
        const DXGK_VIDPNTARGETMODESET_INTERFACE *I;
        const D3DKMDT_VIDPN_TARGET_MODE *m = NULL;
        if (NT_SUCCESS(V->pfnAcquireTargetModeSet(a->hFunctionalVidPn, 0, &s, &I))) {
            I->pfnAcquirePinnedModeInfo(s, &m);
            if (m) {
                const D3DDDI_RATIONAL *f = &m->VideoSignalInfo.VSyncFreq;
                hz = f->Denominator ? (f->Numerator + f->Denominator / 2) / f->Denominator : 0;
                I->pfnReleaseModeInfo(s, m);
            }
            V->pfnReleaseTargetModeSet(a->hFunctionalVidPn, s);
        }
        const D3DKMDT_VIDPN_PRESENT_PATH *p;
        if (NT_SUCCESS(T->pfnAcquirePathInfo(t, 0, 0, &p))) {
            SetRamp(&p->GammaRamp);
            T->pfnReleasePathInfo(t, p);
        }
    }
    if (hz == 60 || hz == 90) {
        g_Hz = hz;
        PanelKick();
    }
    L("CommitVidPn paths=%u %ux%u @%u stride=%u fmt=%u flags=%x", (ULONG)n, cx, cy, hz, str, fmt, a->Flags);
    if (str >= UMI_PITCH)
        g_Pitch = str;
    if (fmt)
        InterlockedExchange(&g_ModeRgba, fmt == D3DDDIFMT_A8B8G8R8 || fmt == D3DDDIFMT_A2B10G10R10);
    if (fmt) {
        InterlockedExchange(&g_ModeTen, fmt == D3DDDIFMT_A2R10G10B10 || fmt == D3DDDIFMT_A2B10G10R10);
        InterlockedExchange(&g_ModePq, 0); /* the signal is named by the plane or by SetTimingsFromVidPn */
        g_PlanePq = -1;
    }
    return STATUS_SUCCESS;
}

/* The mode set of WDDM 2.2, used only with HDR on offer: it also names the signal to send (PQ BT.2020 or the usual) */
static NTSTATUS APIENTRY DSetTimings(IN_CONST_HANDLE h, IN_OUT_PDXGKARG_SETTIMINGSFROMVIDPN a)
{
    DXGKARG_COMMITVIDPN c;
    RtlZeroMemory(&c, sizeof c);
    c.hFunctionalVidPn = a->hFunctionalVidPn;
    c.AffectedVidPnSourceId = D3DDDI_ID_ALL;
    NTSTATUS st = a->hFunctionalVidPn ? DCommit(h, &c) : STATUS_SUCCESS; /* none with every path off */
    for (UINT i = 0; i < a->PathCount; ++i) {
        DXGK_SET_TIMING_PATH_INFO *p = &a->pSetTimingPathInfo[i];
        L("SetTimings target=%u flags %x colour space %u wire format %x link id %llu state %u -> %08x", p->VidPnTargetId,
          p->InputFlags, p->OutputWireColorSpace, p->SelectedWireFormat.Value, p->TargetState.ConnectionChangeId,
          (ULONG)p->TargetState.ConnectionStatus, st);
        g_PlanePq = -1;
        InterlockedExchange(&g_ModePq, p->Input.Active && p->OutputWireColorSpace == D3DDDI_OUTPUT_WIRE_COLOR_SPACE_G2084_P2020);
        /* Windows fails the whole mode set unless each path reports its link: an id that is not zero and a
         * "link configuration" status (dxgkrnl, CheckDdiSetTimingsViolationOnPathInfo). A removed path (update 3)
         * must not say "succeeded" */
        p->TargetState.TargetId = p->VidPnTargetId;
        if (!p->TargetState.ConnectionChangeId)
            p->TargetState.ConnectionChangeId = 1;
        p->TargetState.ConnectionStatus = p->Input.VidPnPathUpdates == 3 ? 12 /* LinkConfigurationStarted */ : 14 /* ...Succeeded */;
        p->OutputFlags = 0;
        /* with this call registered, "screen off" arrives here as a path that is no longer active: no power state and
         * no other call switches the panel off */
        InterlockedExchange(&g_LightWant, p->Input.Active);
        PanelKick();
    }
    return st;
}

static NTSTATUS APIENTRY DContentType(IN_CONST_HANDLE h, IN_CONST_PDXGKARG_SETTARGETCONTENTTYPE a)
{
    UNREFERENCED_PARAMETER(h);
    UNREFERENCED_PARAMETER(a);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY DCopyProtection(IN_CONST_HANDLE h, IN_CONST_PDXGKARG_SETTARGETANALOGCOPYPROTECTION a)
{
    UNREFERENCED_PARAMETER(h);
    UNREFERENCED_PARAMETER(a);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY DVisibility(IN_CONST_HANDLE h, IN_CONST_PDXGKARG_SETVIDPNSOURCEVISIBILITY a)
{
    UNREFERENCED_PARAMETER(h);
    L("SourceVisibility src=%u vis=%u", a->VidPnSourceId, a->Visible);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY DUpdatePath(IN_CONST_HANDLE h, IN_CONST_PDXGKARG_UPDATEACTIVEVIDPNPRESENTPATH_CONST a)
{
    UNREFERENCED_PARAMETER(h);
    {
        ONCE(20) L("UpdatePath ramp type=%u", a->VidPnPresentPathInfo.GammaRamp.Type);
    }
    SetRamp(&a->VidPnPresentPathInfo.GammaRamp);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY DHwCap(IN_CONST_HANDLE h, INOUT_PDXGKARG_QUERYVIDPNHWCAPABILITY a)
{
    UNREFERENCED_PARAMETER(h);
    RtlZeroMemory(&a->VidPnHWCaps, sizeof a->VidPnHWCaps);
    return STATUS_SUCCESS;
}

/* ---------- children ---------- */
static NTSTATUS DChildRel(IN_CONST_PVOID c, PDXGK_CHILD_DESCRIPTOR r, ULONG n)
{
    UNREFERENCED_PARAMETER(c);
    if (n < 2 * sizeof *r)
        return STATUS_BUFFER_TOO_SMALL;
    r[0].ChildDeviceType = TypeVideoOutput;
    r[0].ChildCapabilities.Type.VideoOutput.InterfaceTechnology = D3DKMDT_VOT_INTERNAL;
    r[0].ChildCapabilities.Type.VideoOutput.MonitorOrientationAwareness = D3DKMDT_MOA_NONE;
    r[0].ChildCapabilities.Type.VideoOutput.SupportsSdtvModes = FALSE;
    r[0].ChildCapabilities.HpdAwareness = HpdAwarenessAlwaysConnected;
    r[0].AcpiUid = 0;
    r[0].ChildUid = 0;
    L("QueryChildRelations size=%u", n);
    return STATUS_SUCCESS;
}

static NTSTATUS DChildStatus(IN_CONST_PVOID c, INOUT_PDXGK_CHILD_STATUS s, IN_BOOLEAN nd)
{
    UNREFERENCED_PARAMETER(c);
    UNREFERENCED_PARAMETER(nd);
    {
        ONCE(20) L("QueryChildStatus type=%u uid=%u", s->Type, s->ChildUid);
    }
    if (s->Type == StatusConnection)
        s->HotPlug.Connected = TRUE;
    else if (s->Type == StatusRotation)
        s->Rotation.Angle = 0;
    else
        return STATUS_NOT_SUPPORTED;
    return STATUS_SUCCESS;
}

/* HDR, offered unless the service key has UmiHdr = 0: tell Windows what the panel can show (an EDID with BT.2020
 * and an HDR block; the panel itself has none) */
static const UCHAR kEdid[256] = {
    0x00, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x00, 0x55, 0xa9, 0x10, 0x0a, 0x01, 0x00, 0x00, 0x00,
    0x01, 0x25, 0x01, 0x04, 0xb0, 0x07, 0x0f, 0x78, 0x02, 0x0f, 0x91, 0xae, 0x52, 0x43, 0xb0, 0x26,
    0x0f, 0x50, 0x54, 0x00, 0x00, 0x00, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01,
    0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x40, 0x65, 0x38, 0x78, 0x40, 0x24, 0x3c, 0x90, 0x10, 0x08,
    0x44, 0x00, 0x47, 0x99, 0x00, 0x00, 0x00, 0x18, 0x80, 0x43, 0x38, 0x78, 0x40, 0x24, 0x3c, 0x90,
    0x10, 0x08, 0x44, 0x00, 0x47, 0x99, 0x00, 0x00, 0x00, 0x18, 0x00, 0x00, 0x00, 0xfc, 0x00, 0x4d,
    0x69, 0x31, 0x30, 0x20, 0x70, 0x61, 0x6e, 0x65, 0x6c, 0x0a, 0x20, 0x20, 0x00, 0x00, 0x00, 0x10,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x98,
    0x02, 0x03, 0x0f, 0x00, 0xe3, 0x05, 0x80, 0x00, 0xe6, 0x06, 0x05, 0x01, 0x6a, 0x60, 0x03, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc5,
};

static BOOLEAN ServiceFlag(PUNICODE_STRING path, PCWSTR name, BOOLEAN absent)
{
    OBJECT_ATTRIBUTES a;
    UNICODE_STRING n;
    HANDLE key;
    ULONG got = 0;
    UCHAR buf[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + 4];
    KEY_VALUE_PARTIAL_INFORMATION *v = (PVOID)buf;
    InitializeObjectAttributes(&a, path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (!NT_SUCCESS(ZwOpenKey(&key, KEY_READ, &a)))
        return absent;
    RtlInitUnicodeString(&n, name);
    NTSTATUS st = ZwQueryValueKey(key, &n, KeyValuePartialInformation, v, sizeof buf, &got);
    ZwClose(key);
    if (st == STATUS_OBJECT_NAME_NOT_FOUND)
        return absent;
    return NT_SUCCESS(st) && v->Type == REG_DWORD && v->DataLength == 4 && *(ULONG *)v->Data == 1;
}

static NTSTATUS DDescriptor(IN_CONST_PVOID c, IN_ULONG u, INOUT_PDXGK_DEVICE_DESCRIPTOR d)
{
    UNREFERENCED_PARAMETER(c);
    if (g_Hdr && u == 0 && d->DescriptorOffset < sizeof kEdid) {
        ULONG n = min(d->DescriptorLength, (ULONG)sizeof kEdid - d->DescriptorOffset);
        RtlCopyMemory(d->DescriptorBuffer, kEdid + d->DescriptorOffset, n);
        ONCE(10) L("QueryDeviceDescriptor offset=%u length=%u", d->DescriptorOffset, d->DescriptorLength);
        return STATUS_SUCCESS;
    }
    ONCE(10) L("QueryDeviceDescriptor uid=%u -> none", u);
    return STATUS_MONITOR_NO_DESCRIPTOR;
}

/* ---------- wrapped Qualcomm functions ---------- */
static VOID SegAdd(ULONG id, ULONG64 base, ULONG64 size, ULONG64 commit, ULONG fl, BOOLEAN aper, ULONG64 cpu)
{
    L("SEGMENT %u base=%llx cpu=%llx size=%llx commit=%llx flags=%x aper=%u", id, base, cpu, size, commit, fl, aper);
    if (id > SEG_MAX)
        return;
    if (aper && !g_Seg[id].Pfn) {
        ULONG64 pg = size >> 12;
        if (pg > 0x400000)
            pg = 0x400000;
        g_Seg[id].Pfn = ExAllocatePool2(POOL_FLAG_NON_PAGED, pg * 4, TAG);
        g_Seg[id].Pages = g_Seg[id].Pfn ? (ULONG)pg : 0;
    }
    g_Seg[id].Base = base;
    g_Seg[id].Size = size;
    g_Seg[id].Flags = fl;
    g_Seg[id].Aper = aper;
}

static NTSTATUS APIENTRY WQueryAdapterInfo(IN_CONST_HANDLE h, IN_CONST_PDXGKARG_QUERYADAPTERINFO a)
{
    if (a->Type == DXGKQAITYPE_INTEGRATED_DISPLAY_DESCRIPTOR || a->Type == DXGKQAITYPE_INTEGRATED_DISPLAY_DESCRIPTOR2 ||
        a->Type == DXGKQAITYPE_DISPLAYID_DESCRIPTOR || a->Type == DXGKQAITYPE_QUERYCOLORIMETRYOVERRIDES ||
        a->Type == DXGKQAITYPE_QUERYTARGETGAMMACAPS || a->Type == DXGKQAITYPE_SCANOUT_CAPS) {
        L("QAI display type %u declined", a->Type);
        return STATUS_NOT_SUPPORTED;
    }
    NTSTATUS st = O.DxgkDdiQueryAdapterInfo(h, a);
    {
        ONCE(80) L("QAI type=%u out=%u -> %08x", a->Type, a->OutputDataSize, st);
    }
    if (!NT_SUCCESS(st))
        return st;
    if (a->Type == DXGKQAITYPE_DISPLAY_DRIVERCAPS_EXTENSION && a->OutputDataSize >= 4) {
        DXGK_DISPLAY_DRIVERCAPS_EXTENSION *x = a->pOutputData;
        L("display caps extension %x", *(ULONG *)x);
        if (g_Hdr)
            x->HdrARGB10ScanoutSupport = 1;
    } else if (a->Type == DXGKQAITYPE_DRIVERCAPS) {
        DXGK_DRIVERCAPS *c = a->pOutputData;
        const ULONG *w = a->pOutputData;
        for (ULONG i = 0; i + 8 <= a->OutputDataSize / 4; i += 8)
            L("  caps+%03x %x %x %x %x %x %x %x %x", i * 4, w[i], w[i + 1], w[i + 2], w[i + 3], w[i + 4], w[i + 5],
              w[i + 6], w[i + 7]);
        L("caps before: wddm=%x flip=%x maxq=%u nonvga=%u rot=%u direct=%u mpo=%u planes=%u ptr=%ux%u/%x",
          c->WDDMVersion, c->FlipCaps.Value, c->MaxQueuedFlipOnVSync, c->SupportNonVGA, c->SupportSmoothRotation,
          c->SupportDirectFlip, c->SupportMultiPlaneOverlay, c->MaxOverlayPlanes, c->MaxPointerWidth,
          c->MaxPointerHeight, c->PointerCaps.Value);
        c->MaxPointerWidth = c->MaxPointerHeight = 0;
        c->PointerCaps.Value = 0;
        c->MaxOverlays = 0;
        c->FlipCaps.Value = 0;
        c->FlipCaps.FlipOnVSyncMmIo = 1;
        c->MaxQueuedFlipOnVSync = 1;
        c->SupportNonVGA = TRUE;
        L("colour transform caps %x", c->ColorTransformCaps.Value);
        if (g_Hdr) {
            c->ColorTransformCaps.Transform_3x4Matrix = 1;
            c->ColorTransformCaps.Transform_3x4Matrix_WideColor = 1;
            c->ColorTransformCaps.Transform_3x4Matrix_HighColor = 1;
        }
        c->SupportSmoothRotation = TRUE;
        c->SupportDirectFlip = TRUE;
        c->SupportMultiPlaneOverlay = FALSE;
        c->SupportMultiPlaneOverlayImmediateFlip = FALSE;
        c->MaxOverlayPlanes = 0;
        c->MaxQueuedMultiPlaneOverlayFlipVSync = 0;
    } else if (a->Type == DXGKQAITYPE_QUERYSEGMENT4) {
        DXGK_QUERYSEGMENTOUT4 *s = a->pOutputData;
        if (s->pSegmentDescriptor)
            for (ULONG i = 0; i < s->NbSegment; ++i) {
                DXGK_SEGMENTDESCRIPTOR4 *d = (PVOID)((PUCHAR)s->pSegmentDescriptor + i * s->SegmentDescriptorStride);
                SegAdd(i + 1, d->BaseAddress.QuadPart, d->Size, d->CommitLimit, d->Flags.Value, d->Flags.Aperture,
                       d->CpuTranslatedAddress.QuadPart);
            }
    } else if (a->Type == DXGKQAITYPE_QUERYSEGMENT3) {
        DXGK_QUERYSEGMENTOUT3 *s = a->pOutputData;
        if (s->pSegmentDescriptor)
            for (ULONG i = 0; i < s->NbSegment; ++i) {
                DXGK_SEGMENTDESCRIPTOR3 *d = &s->pSegmentDescriptor[i];
                SegAdd(i + 1, d->BaseAddress.QuadPart, d->Size, d->CommitLimit, d->Flags.Value, d->Flags.Aperture,
                       d->CpuTranslatedAddress.QuadPart);
            }
    } else if (a->Type == DXGKQAITYPE_GPUMMUCAPS) {
        DXGK_GPUMMUCAPS *c = a->pOutputData;
        L("MMU caps %x", c->Value);
        c->InvalidTlbEntriesNotCached = 0;
    } /* empty addresses are blank pages here (UpdatePt), so Windows must flush when it maps them */
    return st;
}

static VOID MapPages(ULONG seg, ULONG64 first, ULONG64 n, const PFN_NUMBER *pf, ULONG64 contig)
{
    if (seg > SEG_MAX || !g_Seg[seg].Pfn)
        return;
    for (ULONG64 i = 0; i < n && first + i < g_Seg[seg].Pages; ++i)
        g_Seg[seg].Pfn[first + i] = pf ? (ULONG)pf[i] : contig ? (ULONG)(contig + i) : 0;
    InterlockedIncrement(&g_MapGen);
}

/* Freed GPU memory points at a blank 64 KB block instead of nothing. The 650's colour cache can still touch a surface
 * after Windows has freed it (closing or opening browser tabs); with no page behind the address the GPU faults,
 * Qualcomm's driver stops it, and the failed reset is a bugcheck. 64 KB, aligned, because the driver marks large-page
 * entries as contiguous. */
static ULONG64 g_BlankPfn, g_BlankPt;
static volatile LONG g_BlankN;
static PUCHAR g_Img;

static VOID BlankInit(VOID)
{
    PHYSICAL_ADDRESS lo, hi, no;
    lo.QuadPart = no.QuadPart = 0;
    hi.QuadPart = 0xFFFFFFFFFll;
    if (g_BlankPfn)
        return;
    PUCHAR p = MmAllocateContiguousMemorySpecifyCache(
        0x30000, lo, hi, no, MmWriteCombined); /* write-combined: nothing stays in the CPU cache */
    if (p && g_Img && *(ULONG *)(g_Img + 0x311080) == 0xF940002D) {
        ULONG64 pa = MmGetPhysicalAddress(p).QuadPart, b = (pa + 0xFFFF) & ~0xFFFFull;
        DXGK_PTE e;
        RtlZeroMemory(p, 0x30000);
        e.Flags = 0;
        e.Valid = e.CacheCoherent = e.NoExecute = 1;
        e.PageAddress = b >> 12;
        ULONG64 hw = ((ULONG64 (*)(PVOID, DXGK_PTE *, ULONG))(g_Img + 0x311080))(NULL, &e, 0),
                *t = (ULONG64 *)(p + (b - pa) + 0x10000);
        if (b + 0x14000 <= pa + 0x30000 && (hw & 0xFFFFFFFFF003ull) == (b | 3)) {
            for (ULONG i = 0; i < 2048; ++i)
                t[i] = hw;
            KeMemoryBarrier();
            g_BlankPt = (b >> 12) + 16;
            g_BlankPfn = b >> 12;
        }
        L("blank block: page %llx, table %llx, entry %llx", g_BlankPfn, g_BlankPt, hw);
    }
}

/* level 0: single pages; level 1: whole 2 MB regions, which get a table full of blank pages (Qualcomm's function at
 * 311080 makes the hardware entry) */
static NTSTATUS UpdatePt(HANDLE h, IN_PDXGKARG_BUILDPAGINGBUFFER a)
{
    DXGK_BUILDPAGINGBUFFER_UPDATEPAGETABLE *u = &a->UpdatePageTable;
    DXGK_PTE *old = u->pPageTableEntries, *t;
    ULONG n = u->Flags.Repeat ? 1 : u->NumPageTableEntries, i, c = 0, v = u->PageTableLevel;
    if (g_BlankPfn && v < 2 && old && u->NumPageTableEntries)
        for (i = 0; i < n; ++i)
            c += !old[i].Valid;
    {
        ONCE(24)
        L("PT level=%u n=%u flags=%x empty=%u first=%llx/%llx va=%llx", v, u->NumPageTableEntries, *(UINT *)&u->Flags,
          c, old ? old[0].Flags : 0, old ? old[0].PageAddress : 0, u->FirstPteVirtualAddress);
    }
    if (!c || !(t = ExAllocatePool2(POOL_FLAG_NON_PAGED, n * sizeof *t, TAG)))
        return O.DxgkDdiBuildPagingBuffer(h, a);
    for (i = 0; i < n; ++i) {
        t[i] = old[i];
        if (!t[i].Valid) {
            t[i].Flags = 0;
            t[i].Valid = 1;
            if (v)
                t[i].PageTableAddress = g_BlankPt;
            else {
                t[i].CacheCoherent = 1;
                t[i].NoExecute = 1;
                t[i].PageAddress = g_BlankPfn;
            }
        }
    }
    InterlockedAdd(&g_BlankN, (LONG)c);
    u->pPageTableEntries = t;
    NTSTATUS st = O.DxgkDdiBuildPagingBuffer(h, a);
    u->pPageTableEntries = old;
    ExFreePool(t);
    return st;
}

static NTSTATUS APIENTRY WBuildPaging(IN_CONST_HANDLE h, IN_PDXGKARG_BUILDPAGINGBUFFER a)
{
    switch (a->Operation) {
    case DXGK_OPERATION_MAP_APERTURE_SEGMENT: {
        ONCE(24)
        L("MAPAPER al=%p seg=%u off=%llx n=%llx mdl=%p mo=%x fl=%x", a->MapApertureSegment.hAllocation,
          a->MapApertureSegment.SegmentId, (ULONG64)a->MapApertureSegment.OffsetInPages,
          (ULONG64)a->MapApertureSegment.NumberOfPages, a->MapApertureSegment.pMdl, a->MapApertureSegment.MdlOffset,
          a->MapApertureSegment.Flags.Value);
    }
        MapPages(a->MapApertureSegment.SegmentId, a->MapApertureSegment.OffsetInPages,
                 a->MapApertureSegment.NumberOfPages,
                 MmGetMdlPfnArray(a->MapApertureSegment.pMdl) + a->MapApertureSegment.MdlOffset, 0);
        break;
    case DXGK_OPERATION_UNMAP_APERTURE_SEGMENT:
        MapPages(a->UnmapApertureSegment.SegmentId, a->UnmapApertureSegment.OffsetInPages,
                 a->UnmapApertureSegment.NumberOfPages, NULL, 0);
        break;
    case DXGK_OPERATION_MAP_APERTURE_SEGMENT2: {
        ONCE(24)
        L("MAPAPER2 al=%p seg=%u off=%llx n=%llx contig=%u ao=%x", a->MapApertureSegment2.hAllocation,
          a->MapApertureSegment2.SegmentId, (ULONG64)a->MapApertureSegment2.OffsetInPages,
          (ULONG64)a->MapApertureSegment2.NumberOfPages, a->MapApertureSegment2.Adl.Flags.Contiguous,
          a->MapApertureSegment2.AdlOffset);
    }
        if (a->MapApertureSegment2.Adl.Flags.Contiguous)
            MapPages(a->MapApertureSegment2.SegmentId, a->MapApertureSegment2.OffsetInPages,
                     a->MapApertureSegment2.NumberOfPages, NULL,
                     a->MapApertureSegment2.Adl.BasePageNumber + a->MapApertureSegment2.AdlOffset);
        else
            MapPages(a->MapApertureSegment2.SegmentId, a->MapApertureSegment2.OffsetInPages,
                     a->MapApertureSegment2.NumberOfPages,
                     (const PFN_NUMBER *)a->MapApertureSegment2.Adl.Pages + a->MapApertureSegment2.AdlOffset, 0);
        break;
    case DXGK_OPERATION_UPDATE_PAGE_TABLE: return UpdatePt(h, a);
    default: {
        ONCE(30) L("PAGING op=%u", a->Operation);
    }
    }
    return O.DxgkDdiBuildPagingBuffer(h, a);
}
#ifdef TEST_GUARD /* test builds: QCDX is started by hand once per boot, so that a crash never repeats at the next \
                     boot. Not before StartDevice: AddDevice insists on Start == 3 */
static VOID Guard(VOID)
{
    UNICODE_STRING n, v;
    OBJECT_ATTRIBUTES oa;
    HANDLE h;
    ULONG four = 4;
    RtlInitUnicodeString(&n, L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\QCDX");
    RtlInitUnicodeString(&v, L"Start");
    InitializeObjectAttributes(&oa, &n, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (NT_SUCCESS(ZwOpenKey(&h, KEY_ALL_ACCESS, &oa))) {
        NTSTATUS st = ZwSetValueKey(h, &v, 0, REG_DWORD, &four, 4);
        ZwFlushKey(h);
        ZwClose(h);
        L("test guard: QCDX start disabled for next boot -> %08x", st);
    }
}
#elif defined(UMI_MERGED) /* the merged driver counts failed starts instead: see StartAllowed() */
#define Guard()
#else
#define Guard()
#endif
static VOID VbTellFwd(VOID);

static VOID QcErrors(const char *who)
{
    static ULONG seen;
    ULONG n = g_Img ? *(ULONG *)(g_Img + 0x2E7F20) : 0;
    if (n > seen + 16)
        seen = n - 16; /* ring of 16 */
    for (; seen < n; ++seen)
        L("%s: Qualcomm error line %u at %x", who, *(ULONG *)(g_Img + 0x2E7F28 + (seen & 15) * 8),
          *(ULONG *)(g_Img + 0x2E7F2C + (seen & 15) * 8));
}

/* GPU state at a hang, before Windows resets it (dword register numbers from Linux a6xx.xml; SMMU context bank 0 at
 * 0x03DA8000) */
static PUCHAR g_Gpu, g_GSmmu;
/* Command buffers at a hang -> C:\umi-haptics\gpuhang.bin: records { 'UMIB', kind, va, dwords, 0 } + data. Kind 0 =
 * ring tail, 1.. = nesting depth, 9 = draw state, 10 = shader code, 11 = resource table (bindless base), 12 = memory a
 * table entry points to */
static PPHYSICAL_MEMORY_RANGE
    g_Ram; /* RAM owned by Windows: firmware carve-outs and registers can reset the phone when read */

static BOOLEAN IsRam(ULONG64 pa, SIZE_T n)
{
    for (PPHYSICAL_MEMORY_RANGE r = g_Ram; r && (r->BaseAddress.QuadPart || r->NumberOfBytes.QuadPart); ++r)
        if (pa >= (ULONG64)r->BaseAddress.QuadPart &&
            pa + n <= (ULONG64)(r->BaseAddress.QuadPart + r->NumberOfBytes.QuadPart))
            return TRUE;
    return FALSE;
}

static BOOLEAN PhysRead(ULONG64 pa, PVOID b, SIZE_T n)
{
    if (!IsRam(pa, n))
        return FALSE;
    MM_COPY_ADDRESS s;
    SIZE_T g = 0;
    s.PhysicalAddress.QuadPart = pa;
    return NT_SUCCESS(MmCopyMemory(b, s, n, MM_COPY_MEMORY_PHYSICAL, &g)) && g == n;
}

static ULONG64 g_SnapT0; /* nonzero: page table of the program being recorded, the live one switches between programs */

static ULONG64 GpuPa(ULONG64 va)
{ /* 4 KB granule, 39-bit input, walk starts at level 1 */
    ULONG r = (va >> 39) & 1 ? 0x28 : 0x20;
    ULONG64 t = ((ULONG64)RegR(g_GSmmu, r + 4) << 32 | RegR(g_GSmmu, r)) & 0xFFFFFFFFF000ull, e;
    if (g_SnapT0 && r == 0x20)
        t = g_SnapT0 & 0xFFFFFFFFF000ull;

    static struct {
        ULONG64 K, T;
    } c[256];

    ULONG ci = (ULONG)(va >> 21) & 255;
    BOOLEAN lo = g_SnapT0 && r == 0x20;
    ULONG64 key = (va >> 21) + 1 + (g_SnapT0 << 20); /* while recording: remember the last-level tables */
    if (lo && c[ci].K == key) {
        if (!PhysRead(c[ci].T + ((va >> 12) & 511) * 8, &e, 8) || !(e & 1))
            return 0;
        return (e & 0xFFFFFFFFF000ull) | (va & 4095);
    }
    for (int s = 30;; s -= 9) {
        if (lo && s == 12) {
            c[ci].T = t;
            c[ci].K = key;
        }
        if (!PhysRead(t + ((va >> s) & 511) * 8, &e, 8) || !(e & 1))
            return 0;
        ULONG64 m = (1ull << s) - 1;
        if (s == 12 || !(e & 2))
            return (e & 0xFFFFFFFFF000ull & ~m) | (va & m);
        t = e & 0xFFFFFFFFF000ull;
    }
}

static BOOLEAN GpuRead(ULONG64 va, PUCHAR b, ULONG n)
{
    while (n) {
        ULONG c = min(n, 4096 - (ULONG)(va & 4095));
        ULONG64 pa = GpuPa(va);
        if (!pa || !PhysRead(pa, b, c))
            return FALSE;
        va += c;
        b += c;
        n -= c;
    }
    return TRUE;
}

#define Q_MAX  60000u
#define H_CNT  0x20000u
#define IB_MAX 0x10000u

typedef struct {
    ULONG64 Va;
    ULONG Dw, Kind;
} IBQ;

static ULONG *g_H; /* hash table: queue index + 1 */

static BOOLEAN Known(const IBQ *q, ULONG n, ULONG64 va, ULONG dw, ULONG kind)
{
    ULONG h = (ULONG)((va >> 2) * 0x9E3779B1u ^ dw * 0x85EBCA6Bu ^ kind * 77) &
              (H_CNT - 1); /* TRUE = already queued, else reserved for entry n */
    while (g_H[h]) {
        const IBQ *e = &q[g_H[h] - 1];
        if (e->Va == va && e->Kind == kind && (kind >= 10 || e->Dw == dw))
            return TRUE;
        h = (h + 1) & (H_CNT - 1);
    }
    g_H[h] = n + 1;
    return FALSE;
}

static ULONG AddQ(IBQ *q, ULONG n, ULONG64 va, ULONG dw, ULONG kind)
{
    if (!va || (va >> 39) || n >= Q_MAX || !GpuPa(va))
        return n;
    if (Known(q, n, va, kind >= 10 ? 0 : dw, kind))
        return n;
    q[n].Va = va;
    q[n].Dw = dw;
    q[n].Kind = kind;
    return n + 1;
}

#define SNAP_MAX 0x6000000u /* 96 MB */

/* snap: record one normal frame on request (memory first, file afterwards, because the program reuses its buffers) ->
 * gpuframe.bin */
static ULONG Put(PUCHAR sb, ULONG sn, ULONG64 va, ULONG n, ULONG k)
{
    struct {
        ULONG M, K;
        ULONG64 Va;
        ULONG Dw, Z;
    } r = {0x42494D55, k, va, n, 0};

    if (sn + sizeof r + n * 4 > SNAP_MAX || !GpuRead(va, sb + sn + sizeof r, n * 4))
        return sn;
    RtlCopyMemory(sb + sn, &r, sizeof r);
    return sn + sizeof r + n * 4;
}

/* A draw's small root table and the constants it points to, copied at once: the program overwrites them soon */
static ULONG PutTable(PUCHAR sb, ULONG sn, IBQ *q, ULONG *qn, ULONG64 va)
{
    ULONG64 e[64];
    if (*qn + 70 > Q_MAX || Known(q, *qn, va, 0, 13))
        return sn;
    q[*qn].Va = va;
    q[*qn].Dw = 0;
    q[(*qn)++].Kind = 13;
    if (!GpuRead(va, (PUCHAR)e, sizeof e))
        return sn;
    for (ULONG64 g = va & ~0xFFFull; g < va + sizeof e; g += 4096)
        if (!Known(q, *qn, g, 0, 15)) {
            q[*qn].Va = g;
            q[*qn].Dw = 0;
            q[(*qn)++].Kind = 15;
            sn = Put(sb, sn, g, 1024, 15);
        } /* whole pages: the root constants sit just before the table */
    for (ULONG i = 0; i < 64; ++i) {
        ULONG64 a = e[i] & 0x1FFFFFFFFFFFFull;
        if (a < 0x100000 || (a & 15) || (a >> 39) || !(e[i] >> 49) || (e[i] >> 49) > 4096)
            continue;
        if (Known(q, *qn, a, 0, 14))
            continue;
        q[*qn].Va = a;
        q[*qn].Dw = 0;
        q[(*qn)++].Kind = 14;
        sn = Put(sb, sn, a, 512, 14);
        if (*qn + 8 > Q_MAX)
            break;
    }
    return sn;
}

static VOID DumpCommands(BOOLEAN snap)
{
    PUCHAR sb = NULL;
    ULONG sn = 0;
    if (!snap && !KeGetCurrentIrql()) {
        LARGE_INTEGER t;
        t.QuadPart = -1500000;
        KeDelayExecutionThread(KernelMode, FALSE, &t);
    } /* let the log reach the disk first */
    ULONG64 rb = (ULONG64)RegR(g_Gpu, 0x801 * 4) << 32 | RegR(g_Gpu, 0x800 * 4);
    ULONG size = (8u << (RegR(g_Gpu, 0x802 * 4) & 63)) / 4, wp = RegR(g_Gpu, 0x807 * 4), bad = 0, total = 0, qn = 0;
    L("  ring %llx dwords=%x wptr=%x ttbr0=%08x%08x ttbr1=%08x%08x tcr=%08x", rb, size, wp, RegR(g_GSmmu, 0x24),
      RegR(g_GSmmu, 0x20), RegR(g_GSmmu, 0x2C), RegR(g_GSmmu, 0x28), RegR(g_GSmmu, 0x30));
    if (KeGetCurrentIrql() || size < 1024 || size > 0x100000)
        return;
    if (!g_H)
        g_H = ExAllocatePool2(POOL_FLAG_NON_PAGED, H_CNT * 4, TAG);
    if (!g_H)
        return;
    RtlZeroMemory(g_H, H_CNT * 4);
    ULONG *b = ExAllocatePool2(POOL_FLAG_NON_PAGED, IB_MAX * 4, TAG);
    IBQ *q = ExAllocatePool2(POOL_FLAG_NON_PAGED, Q_MAX * sizeof(IBQ), TAG);
    if (snap)
        sb = ExAllocatePool2(POOL_FLAG_NON_PAGED, SNAP_MAX, TAG);
    if (!b || !q || snap && !sb) {
        if (b)
            ExFreePool(b);
        if (q)
            ExFreePool(q);
        if (sb)
            ExFreePool(sb);
        return;
    }
    UNICODE_STRING u;
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK io;
    HANDLE f;
    RtlInitUnicodeString(&u, snap ? L"\\??\\C:\\umi-haptics\\gpuframe.bin" : L"\\??\\C:\\umi-haptics\\gpuhang.bin");
    InitializeObjectAttributes(&oa, &u, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
    if (!NT_SUCCESS(ZwCreateFile(&f, FILE_APPEND_DATA | SYNCHRONIZE, &oa, &io, NULL, FILE_ATTRIBUTE_NORMAL,
                                 FILE_SHARE_READ, FILE_OVERWRITE_IF,
                                 FILE_SYNCHRONOUS_IO_NONALERT | (snap ? 0 : FILE_WRITE_THROUGH), NULL, 0))) {
        ExFreePool(b);
        ExFreePool(q);
        if (sb)
            ExFreePool(sb);
        return;
    }
    q[qn].Va = rb;
    q[qn].Dw = 0;
    q[qn++].Kind = 0;
    for (ULONG j = 0x928; j <= 0x92B; j += 3) {
        q[qn].Va = ((ULONG64)RegR(g_Gpu, (j + 1) * 4) << 32 | RegR(g_Gpu, j * 4)) & ~0xFFFull;
        q[qn].Dw = 2048;
        q[qn++].Kind = 8;
    } /* pages the command processor was reading */
    for (ULONG i = 0; i < qn && total < (snap ? 0x1800000u : 0x800000u); ++i) {
        if (q[i].Kind >= 13)
            continue; /* already copied */
        ULONG n = q[i].Dw, k = q[i].Kind;
        BOOLEAN ok = TRUE;
        if (!k) {
            n = snap ? 4096 : 1024;
            if (n > size)
                n = size;
            for (ULONG j = 0; j < n && ok; ++j)
                ok = GpuRead(rb + ((wp - n + j) & (size - 1)) * 4ull, (PUCHAR)&b[j], 4);
        } else if (k >= 10) {
            ULONG g = 0;
            while (g < n) {
                ULONG c = min(n - g, 1024 - (ULONG)(((q[i].Va >> 2) + g) & 1023));
                if (!GpuRead(q[i].Va + g * 4ull, (PUCHAR)&b[g], c * 4))
                    break;
                g += c;
            }
            n = g;
            ok = g != 0;
        } else {
            if (n > IB_MAX)
                n = IB_MAX;
            ok = GpuRead(q[i].Va, (PUCHAR)b, n * 4);
        }
        if (!ok) {
            if (++bad <= 4)
                L("  cannot read %llx (%u dwords, kind %u)", q[i].Va, n, k);
            continue;
        }

        struct {
            ULONG M, K;
            ULONG64 Va;
            ULONG Dw, Z;
        } r = {0x42494D55, k, q[i].Va, n, 0};

        if (sb) {
            if (sn + sizeof r + n * 4 > SNAP_MAX)
                break;
            RtlCopyMemory(sb + sn, &r, sizeof r);
            RtlCopyMemory(sb + sn + sizeof r, b, n * 4);
            sn += sizeof r + n * 4;
        } else {
            ZwWriteFile(f, NULL, NULL, NULL, &io, &r, sizeof r, NULL, NULL);
            ZwWriteFile(f, NULL, NULL, NULL, &io, b, n * 4, NULL, NULL);
        }
        total += n;
        if (k == 11)
            for (ULONG j = 0; j + 16 <= n && qn < Q_MAX - 300; j += 16) {
                static ULONG un;
                ULONG64 da = ((ULONG64)(b[j + 5] & 0x1FFFF) << 32 | b[j + 4]) & ~0x3Full;
                if (!(q[i].Va & 0xFFF) && da && un < 60 && !((da >> 39) == 0 && GpuPa(da))) {
                    ++un;
                    L("  table %llx slot %u -> %llx NOT MAPPED (%08x %08x %08x %08x)", q[i].Va, j / 16, da, b[j],
                      b[j + 1], b[j + 2], b[j + 3]);
                }
                qn = AddQ(q, qn, ((ULONG64)(b[j + 1] & 0xFFFF) << 32 | b[j]) & ~0x3Full, 256, 12);
                qn = AddQ(q, qn, ((ULONG64)(b[j + 5] & 0xFFFF) << 32 | b[j + 4]) & ~0x3Full, 256, 12);
            }
        if (k == 9 || k && k < 8)
            for (ULONG j = 0; j < n;) {
                ULONG h = b[j], ty = h >> 28, c = ty == 7 ? h & 0x3FFF : ty == 4 ? h & 0x7F : 0;
                if (j + c >= n)
                    break;
                if (ty == 4)
                    for (ULONG x = 0; x + 1 < c; ++x) {
                        ULONG g = ((h >> 8) & 0x3FFFF) + x;
                        ULONG64 va = (ULONG64)b[j + 2 + x] << 32 | b[j + 1 + x];
                        if (g == 0xA81C || g == 0xA834 || g == 0xA85C || g == 0xA88D || g == 0xA983 || g == 0xA9B4)
                            qn = AddQ(q, qn, va, 16384, 10);
                        if (g >= 0xAB10 && g <= 0xAB18 && !(g & 1) || g >= 0xA9E8 && g <= 0xA9F0 && !(g & 1))
                            if (sb && (va & 0xFC0))
                                sn = PutTable(sb, sn, q, &qn, va & ~0x3Full);
                            else
                                qn = AddQ(q, qn, va & ~0x3Full, va & 0xFC0 ? 1024 : IB_MAX, 11);
                    } /* a whole heap (4096 entries) when page aligned, else a small root table */
                if (ty == 7 && ((h >> 16) & 0x7F) == 0x5C)
                    for (ULONG x = 0; x + 3 < c; x += 2) {
                        ULONG g = b[j + 1 + x]; /* CP_CONTEXT_REG_BUNCH: register/value pairs; shader base addresses */
                        if ((g == 0xA81C || g == 0xA834 || g == 0xA85C || g == 0xA88D || g == 0xA983) &&
                            b[j + 3 + x] == g + 1)
                            qn = AddQ(q, qn, (ULONG64)b[j + 4 + x] << 32 | b[j + 2 + x], 16384, 10);
                    }
                j += c + 1;
            }
        if (k >= 8)
            continue;
        for (ULONG j = 0; j < n;) {
            ULONG h = b[j], ty = h >> 28, c = ty == 7 ? h & 0x3FFF : ty == 4 ? h & 0x7F : 0, op = (h >> 16) & 0x7F;
            if (ty != 7 && ty != 4) {
                ++j;
                continue;
            }
            if (j + c >= n)
                break;
            if (ty == 7 && (op == 0x3F || op == 0x37) && c >= 3 || ty == 7 && op == 0x43)
                for (ULONG x = 0; x + 3 <= c; x += 3) {
                    const ULONG *a = &b[j + 1 + x];
                    IBQ e;
                    if (op == 0x43) {
                        e.Dw = a[0] & 0xFFFF;
                        e.Va = (ULONG64)a[2] << 32 | a[1];
                        e.Kind = 9;
                    } else {
                        e.Dw = a[2] & 0xFFFFF;
                        e.Va = (ULONG64)a[1] << 32 | a[0];
                        e.Kind = k + 1;
                    }
                    if (!e.Dw || !e.Va || e.Kind == 4)
                        continue;
                    if (qn < Q_MAX && !Known(q, qn, e.Va, e.Dw, e.Kind))
                        q[qn++] = e;
                    if (op != 0x43)
                        break;
                }
            j += !k && ty == 7 && op == 0x10 && c > 4 ? 1 : c + 1;
        }
    } /* ring: the real commands sit inside CP_NOP bodies */
    for (ULONG o = 0; sb && o < sn; o += 0x100000)
        ZwWriteFile(f, NULL, NULL, NULL, &io, sb + o, min(sn - o, 0x100000), NULL, NULL);
    if (sb)
        ExFreePool(sb);
    ZwClose(f);
    L("  command dump: %u buffers, %u dwords, %u unreadable", qn, total, bad);
    ExFreePool(b);
    ExFreePool(q);
}

static VOID Hang(const char *who)
{
    L("GPU HANG: %s", who);
    QcErrors(who);
    if (!g_Gpu || !g_GSmmu)
        return;

    static const struct {
        USHORT r;
        const char *n;
    } k[] = {{0x210, "RBBM_STATUS"}, {0x213, "RBBM_STATUS3"}, {0x201, "RBBM_INT_0"},    {0x806, "CP_RB_RPTR"},
             {0x807, "CP_RB_WPTR"},  {0x821, "CP_HW_FAULT"},  {0x823, "CP_INT_STATUS"}, {0x824, "CP_PROTECT"},
             {0x825, "CP_STATUS_1"}, {0x928, "IB1_LO"},       {0x929, "IB1_HI"},        {0x92A, "IB1_REM"},
             {0x92B, "IB2_LO"},      {0x92C, "IB2_HI"},       {0x92D, "IB2_REM"}};

    for (ULONG i = 0; i < RTL_NUMBER_OF(k); ++i)
        L("  %s = %08x", k[i].n, RegR(g_Gpu, (ULONG)k[i].r * 4));
    L("  SMMU CB0 fsr=%08x fsynr0=%08x far=%08x%08x", RegR(g_GSmmu, 0x58), RegR(g_GSmmu, 0x68), RegR(g_GSmmu, 0x64),
      RegR(g_GSmmu, 0x60));
    L("  fsynr1=%08x uche client=%08x sctlr=%08x", RegR(g_GSmmu, 0x6C), RegR(g_Gpu, 0xE19 * 4), RegR(g_GSmmu, 0));
    ULONG64 bad = ((ULONG64)RegR(g_GSmmu, 0x64) << 32 | RegR(g_GSmmu, 0x60)) & ~0xFFFull;
    static BOOLEAN done;
    if (done)
        return;
    done = TRUE;
    if (bad && KeGetCurrentIrql() < DISPATCH_LEVEL) {
        ULONG64 a, b;
        ULONG n;
        BOOLEAN m = GpuPa(bad) != 0;
        for (n = 0, a = bad; n < 0x4000 && (GpuPa(a - 4096) != 0) == m; ++n)
            a -= 4096;
        ULONG lo = n;
        for (n = 0, b = bad; n < 0x4000 && (GpuPa(b + 4096) != 0) == m; ++n)
            b += 4096; /* the whole mapped or unmapped range around the bad address */
        L("  fault page mapped=%u, same state from %llx (%u pages before) to %llx (%u after)", m, a, lo, b, n);
        if (!m) {
            ULONG64 e = a;
            for (n = 0; n < 0x8000 && GpuPa(e - 4096); ++n)
                e -= 4096;
            L("  buffer before it: %llx, %u pages", e, n);
        }
    }
    DumpCommands(FALSE);
}

static ULONG64 g_LastT0;

/* Debug: copies memory of the last recorded program, as the GPU sees it, to gpumem.bin. Request = { va, dwords }[];
 * only administrators can write to the device */
static VOID ReadMem(const ULONG64 *a, ULONG n)
{
    UNICODE_STRING u;
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK io;
    HANDLE f;
    PUCHAR b;
    if (!g_LastT0 || !g_GSmmu || !(b = ExAllocatePool2(POOL_FLAG_NON_PAGED, 0x100000, TAG)))
        return;
    RtlInitUnicodeString(&u, L"\\??\\C:\\umi-haptics\\gpumem.bin");
    InitializeObjectAttributes(&oa, &u, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
    if (NT_SUCCESS(ZwCreateFile(&f, FILE_APPEND_DATA | SYNCHRONIZE, &oa, &io, NULL, FILE_ATTRIBUTE_NORMAL,
                                FILE_SHARE_READ, FILE_OVERWRITE_IF, FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0))) {
        g_SnapT0 = g_LastT0;
        for (ULONG i = 0; i + 1 < n; i += 2) {
            ULONG64 va = a[i] & ~3ull, left = min(a[i + 1], 0x1000000ull) * 4;
            while (left) {
                ULONG c = (ULONG)min(left, 0x100000ull - (va & 4095)), ok = 0;
                for (ULONG o = 0; o < c;) {
                    ULONG m = min(c - o, 4096 - (ULONG)((va + o) & 4095));
                    if (GpuRead(va + o, b + o, m))
                        ok += m;
                    else
                        RtlZeroMemory(b + o, m);
                    o += m;
                }

                struct {
                    ULONG M, K;
                    ULONG64 Va;
                    ULONG Dw, Z;
                } r = {0x42494D55, 20, va, c / 4, ok};

                ZwWriteFile(f, NULL, NULL, NULL, &io, &r, sizeof r, NULL, NULL);
                ZwWriteFile(f, NULL, NULL, NULL, &io, b, c, NULL, NULL);
                va += c;
                left -= c;
            }
        }
        g_SnapT0 = 0;
        ZwClose(f);
    }
    ExFreePool(b);
}

static VOID Snapshot(VOID)
{
    static volatile LONG busy;
    if (!g_Gpu || !g_GSmmu || !g_Started || InterlockedExchange(&busy, 1))
        return;
    LARGE_INTEGER t;
    t.QuadPart = -10000;
    for (ULONG i = 0; i < 200 && !(RegR(g_Gpu, 0x210 * 4) & 0x7FFFFE); ++i)
        KeDelayExecutionThread(KernelMode, FALSE, &t); /* wait until the GPU is drawing */
    g_SnapT0 = (ULONG64)RegR(g_GSmmu, 0x24) << 32 | RegR(g_GSmmu, 0x20);
    g_LastT0 = g_SnapT0;
    L("SNAPSHOT status=%08x ttbr0=%llx", RegR(g_Gpu, 0x210 * 4), g_SnapT0);
    DumpCommands(TRUE);
    g_SnapT0 = 0;
    InterlockedExchange(&busy, 0);
}

/* Stages of the GPU (re)start: merge_pe.py puts these functions in place of the driver's own calls. The line is on the disk before the
 * stage runs. */
static VOID Stage(const char *n, PUCHAR dev)
{
    LARGE_INTEGER t;
    L("  start: %s (flag %x)", n, *(ULONG *)(dev + 0x1520));
    if (!(*(ULONG *)(dev + 0x1520) & 8) || KeGetCurrentIrql() != PASSIVE_LEVEL)
        return;
    t.QuadPart = -400000;
    KeDelayExecutionThread(KernelMode, FALSE, &t);
}

/* ---- GPU speed ----
 * Qualcomm's driver can ask the power controller for another speed step (0x358D08), but on this phone nothing did so after the start. This thread
 * measures how busy the GPU is and asks. The power controller sets the voltage along (measured: 548 mV at 305 MHz, 688 mV at 587 MHz).
 * Fields of the adapter: +0x1950 mutex and +0x13F0 "stopped", both used by Qualcomm's start and stop, so the registers are only read while the power
 * controller is on. */
#define DEV32(o) (*(volatile ULONG *)(dev + (o)))
static PUCHAR volatile g_Adapter;

/* For tests: value UmiGpuStep of the service, read every second. 254 = only measure, a step number = always that one */
static ULONG SpeedSetting(VOID)
{
    extern PUNICODE_STRING g_Reg;
    UNICODE_STRING v;
    OBJECT_ATTRIBUTES oa;
    HANDLE h;
    ULONG b[8], got, n = 255; /* automatic */
    PKEY_VALUE_PARTIAL_INFORMATION i = (PVOID)b;
    RtlInitUnicodeString(&v, L"UmiGpuStep");
    InitializeObjectAttributes(&oa, g_Reg, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (NT_SUCCESS(ZwOpenKey(&h, KEY_READ, &oa))) {
        if (NT_SUCCESS(ZwQueryValueKey(h, &v, KeyValuePartialInformation, i, sizeof b, &got)) && i->Type == REG_DWORD)
            n = *(ULONG *)i->Data;
        ZwClose(h);
    }
    return n;
}

/* GPU idle power-down, on unless UmiGpuIdle = 0. The port turns Qualcomm's idle settings off with three patched instructions; this puts
 * Qualcomm's own back, in memory, before the driver starts: 1 = the two that switch the GMU's power-down between frames
 * off, 2 = the graphics rail kept on after start. Value UmiGpuIdleOnce of the service applies to one start only (it is
 * cleared first, so that a hang cannot repeat itself); UmiGpuIdle (default 3) to every start. */
static ULONG ServiceNumber(PCWSTR name, BOOLEAN clear, ULONG missing)
{
    UNICODE_STRING v;
    OBJECT_ATTRIBUTES oa;
    HANDLE h;
    extern PUNICODE_STRING g_Reg;
    ULONG b[8], got, n = missing, zero = 0;
    PKEY_VALUE_PARTIAL_INFORMATION i = (PVOID)b;
    RtlInitUnicodeString(&v, name);
    InitializeObjectAttributes(&oa, g_Reg, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (!NT_SUCCESS(ZwOpenKey(&h, KEY_ALL_ACCESS, &oa)))
        return 0;
    if (NT_SUCCESS(ZwQueryValueKey(h, &v, KeyValuePartialInformation, i, sizeof b, &got)) && i->Type == REG_DWORD)
        n = *(ULONG *)i->Data;
    if (clear && n) {
        if (!NT_SUCCESS(ZwSetValueKey(h, &v, 0, REG_DWORD, &zero, sizeof zero)))
            n = 0;
        else
            ZwFlushKey(h); /* fails this early in a start: the start guard covers a hang before the next write */
    }
    ZwClose(h);
    return n;
}

static VOID PatchCode(PUCHAR at, ULONG from, ULONG to)
{
    if (*(ULONG *)at != from) {
        L("idle: unexpected code %x at %p", *(ULONG *)at, at);
        return;
    }
    PMDL m = IoAllocateMdl(at, 4, FALSE, FALSE, NULL);
    if (!m)
        return;
    MmProbeAndLockPages(m, KernelMode, IoReadAccess); /* stays locked: a discarded page would come back patched */
    PUCHAR w = MmMapLockedPagesSpecifyCache(m, KernelMode, MmCached, NULL, FALSE, NormalPagePriority | MdlMappingNoExecute);
    if (!w || !NT_SUCCESS(MmProtectMdlSystemAddress(m, PAGE_READWRITE)))
        return;
    *(volatile ULONG *)w = to;
    __asm__ volatile("dc cvau, %0\n dsb ish\n ic ivau, %1\n dsb ish\n isb" ::"r"(w), "r"(at) : "memory");
    MmUnmapLockedPages(w, m);
}

static VOID IdlePatch(PUCHAR img)
{
    ULONG mode = ServiceNumber(L"UmiGpuIdleOnce", TRUE, 0) | ServiceNumber(L"UmiGpuIdle", FALSE, 3);
    L("idle: power-down mode %u", mode);
    if (mode & 1) {
        PatchCode(img + 0x357C08, 0xD503201F, 0x1A890149);
        PatchCode(img + 0x357C14, 0x2A0803EB, 0x1A88012B);
    }
    if (mode & 2)
        PatchCode(img + 0x34FCC0, 0xD503201F, 0x97F35DC6);
}

static VOID SpeedThread(PVOID c)
{
    PUCHAR img = c, dev = g_Adapter;
    ULONG(*ask)(PUCHAR, ULONG, ULONG, ULONG, ULONG) = (PVOID)(img + 0x358D08);
    PHYSICAL_ADDRESS pa;
    LARGE_INTEGER t;
    ULONG i, n, set = SpeedSetting(), low = 0, votes = 0, f[16];
    ULONG64 last = 0, sum = 0, span = 0, looked = 0;
    ULONG samples = 0, off = 0, seen = 0;
    LONG64 q0 = 0, checked = 0, said = 0;
    ULONG64 rsum = 0, rspan = 0;
    LONG seen_flips = 0, window_flips = 0;
    LONG64 window = 0, boost_end = 0;
    t.QuadPart = -50000000;
    KeDelayExecutionThread(KernelMode, FALSE, &t); /* 5 s: let the start finish */
    pa.QuadPart = 0x3D7E000;
    PUCHAR gmu = MmMapIoSpaceEx(pa, 0x1000, PAGE_READWRITE | PAGE_NOCACHE);
    if (!gmu)
        return;
    n = DEV32(0x17CC);
    if (n > 16)
        n = 16;
    ULONG least = n; /* slowest step for work (the ones below are off and the idle clock) */
    for (i = 0; i < n; ++i) {
        f[i] = DEV32(DEV32(0x1070) & 0x800 ? 0x17E8 + 12 * i : 0x17E4 + 8 * i); /* same choice as Qualcomm's function */
        if (f[i] >= 300000 && least == n)
            least = i;
        L("speed: step %u = %u kHz", i, f[i]);
    }
    L("speed: count %u, now %u, min %u/%u, cx %x bw %x, flags %x, counter %x sel %x", n, DEV32(0x1988), DEV32(0x194C), DEV32(0x1380),
      DEV32(0x198C), DEV32(0x1990), DEV32(0x1070), RegR(gmu, 0x100), RegR(gmu, 0x104));
    for (;;) {
        t.QuadPart = g_VsyncOn ? -150000 : -2000000;
        KeDelayExecutionThread(KernelMode, FALSE, &t);
        if (!g_Started)
            continue;
        ULONG64 busy = 0;
        BOOLEAN on;
        KeWaitForSingleObject(dev + 0x1950, Executive, KernelMode, FALSE, NULL);
        on = !DEV32(0x13F0);
        LONG64 q = KeQueryPerformanceCounter(NULL).QuadPart;
        if (on) {
            ULONG h, l;
            do {
                h = RegR(gmu, 0x114);
                l = RegR(gmu, 0x110);
            } while (h != RegR(gmu, 0x114));
            busy = (ULONG64)h << 32 | l;
        }
        KeReleaseMutex((PKMUTEX)(dev + 0x1950), FALSE);
        if (on) { /* how often the graphics part is powered off: bits 6 and 7 of the GMU's status */
            ULONG st = RegR(gmu, 0x340);
            seen |= st;
            ++samples;
            if (st & 0xC0)
                ++off;
        }
        if ((ULONG64)(q - looked) > 60ull * g_Qf && samples) {
            L("idle: off in %u of %u looks, control %x, status bits %x", off, samples, RegR(gmu, 0x300), seen);
            looked = q;
            samples = off = seen = 0;
        }
        if (!on) {
            last = 0;
            continue;
        }
        if (last && busy >= last && q > q0) {
            ULONG64 us = (ULONG64)(q - q0) * 1000000 / g_Qf, b = (busy - last) * 10 / 192;
            ULONG load = us ? (ULONG)(b * 100 / us) : 0, cur = DEV32(0x1988), want = cur;
            sum += b;
            span += us;
            rsum += b;
            rspan += us;
            if ((ULONG64)(q - checked) > (ULONG64)g_Qf) {
                checked = q;
                set = SpeedSetting();
            }
            if ((ULONG64)(q - said) > 5ull * g_Qf && rspan) { /* what the GPU does while it is being used */
                if (rsum * 20 > rspan)
                    L("speed: busy %u%% at step %u, setting %u", (ULONG)(rsum * 100 / rspan), DEV32(0x1988), set);
                rsum = rspan = 0;
                said = q;
            }
            /* The busy counter alone raises the speed too late for an animation: while the picture is changing (3 new
             * frames within 0.1 s) run at full speed, and for half a second after. */
            LONG flips = g_Flips;
            window_flips += flips - seen_flips;
            seen_flips = flips;
            if ((ULONG64)(q - window) > (ULONG64)g_Qf / 10) {
                if (window_flips >= 3)
                    boost_end = q + g_Qf / 2;
                window_flips = 0;
                window = q;
            }
            if (set == 255 && least < n && q < boost_end) {
                want = n - 1;
                low = 0;
            } else if (set == 255 && cur < n && least < n) {
                ULONG need = load > 85 ? f[n - 1] : (ULONG)((ULONG64)f[cur] * load / 70);
                for (want = least; want < n - 1 && f[want] < need; ++want)
                    ;
                if (want < cur && ++low < 12) /* slower only after about 0.2 s with little to do */
                    want = cur;
                else
                    low = 0;
            } else if (set < n && set >= least)
                want = set;
            if (want != cur) {
                ULONG r = ask(dev, want, DEV32(0x198C), DEV32(0x1990), 0);
                if (++votes <= 10 || !r)
                    L("speed: step %u -> %u at %u%% -> %u", cur, want, load, r);
            }
            if (span > 600000000) { /* every 10 minutes */
                L("speed: load %u%%, step %u, %u changes", (ULONG)(sum * 100 / span), DEV32(0x1988), votes);
                sum = span = 0;
            }
        }
        last = busy;
        q0 = q;
    }
}

#define STAGE(rva, name)                                                                     \
    __declspec(dllexport) ULONG64 S_##rva(PUCHAR dev, ULONG64 a, ULONG64 b, ULONG64 c)        \
    {                                                                                         \
        PUCHAR img = (PUCHAR)(ULONG_PTR)MergedEntry - g_Merge.SelfRva;                         \
        Stage(name, dev);                                                                     \
        return ((ULONG64(*)(PUCHAR, ULONG64, ULONG64, ULONG64))(img + 0x##rva))(dev, a, b, c); \
    }

NTSTATUS MergedEntry(PDRIVER_OBJECT, PUNICODE_STRING);
extern volatile const struct UMI_MERGE {
    ULONG64 Magic;
    ULONG SelfRva, OrigEntry;
} g_Merge;
STAGE(34EAF0, "register protection")
STAGE(34E550, "command processor")
STAGE(350FB0, "interrupts")
STAGE(34C260, "queues")
STAGE(353670, "memory registers")

/* The security firmware starts the GPU's security program (image 13) once, at the first start. After a reset it is still there, as on Android
 * (zap_loaded in adreno_a6xx.c). */
__declspec(dllexport) VOID S_Secure(PUCHAR dev)
{
    static BOOLEAN done;
    register ULONG64 x0 __asm__("x0") = 0x42000205, x1 __asm__("x1") = 1, x2 __asm__("x2") = 13, x3 __asm__("x3") = 0,
                     x4 __asm__("x4") = 0, x5 __asm__("x5") = 0, x6 __asm__("x6") = 0;
    Stage(done ? "GPU registers" : "security program", dev);
    if (!g_Adapter) {
        HANDLE h;
        g_Adapter = dev;
        if (NT_SUCCESS(PsCreateSystemThread(&h, THREAD_ALL_ACCESS, NULL, NULL, NULL, SpeedThread, (PUCHAR)(ULONG_PTR)MergedEntry - g_Merge.SelfRva)))
            ZwClose(h);
    }
    if (done)
        return;
    /* 1 = interrupted: called again with every register as the firmware left it (x6 is its session number) */
    __asm__ volatile("1: smc #0\n cmp x0, #1\n b.eq 1b"
                     : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3), "+r"(x4), "+r"(x5), "+r"(x6)
                     :
                     : "x7", "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17", "cc", "memory");
    L("  start: security program -> %x", (ULONG)x0);
    done = TRUE;
}

/* Records the power controller's registers while the GPU is reset (they can be read while the GPU core is off) */
static VOID ResetWatch(PVOID c)
{
    UNREFERENCED_PARAMETER(c);
    static const struct {
        ULONG Pa;
        const char *n;
    } k[] = {{0x3D9100C, "gx"},        {0x3D9106C, "cx"},     {0x3D7E000, "cm3 reset"}, {0x3D7E070, "fw"},
             {0x3D7E600, "hfi"},       {0x3D7E648, "irq"},    {0x3D7E64C, "mask"},      {0x3D7E340, "gx state"},
             {0x3D8EC1C, "rsc req"},   {0x3D8EC20, "rsc ack"}};
    static PUCHAR p[RTL_NUMBER_OF(k)];
    ULONG old[RTL_NUMBER_OF(k)] = {0}, i, n;
    LARGE_INTEGER t;
    t.QuadPart = -20000;
    for (i = 0; i < RTL_NUMBER_OF(k); ++i) {
        PHYSICAL_ADDRESS a;
        a.QuadPart = k[i].Pa;
        if (!p[i])
            p[i] = MmMapIoSpaceEx(a, 4, PAGE_READWRITE | PAGE_NOCACHE);
    }
    for (n = 0; n < 4000; ++n) {
        for (i = 0; i < RTL_NUMBER_OF(k); ++i) {
            ULONG v = p[i] ? RegR(p[i], 0) : 0;
            if (!n || v != old[i])
                L("  reset: %s = %08x", k[i].n, v);
            old[i] = v;
        }
        KeDelayExecutionThread(KernelMode, FALSE, &t);
    }
    L("  reset: watch ends");
}

static VOID StartResetWatch(VOID)
{
    HANDLE h;
    if (NT_SUCCESS(PsCreateSystemThread(&h, THREAD_ALL_ACCESS, NULL, NULL, NULL, ResetWatch, NULL)))
        ZwClose(h);
}

static NTSTATUS APIENTRY WResetEngine(IN_CONST_HANDLE h, INOUT_PDXGKARG_RESETENGINE a)
{
    VbTellFwd();
    Hang("ResetEngine");
    StartResetWatch();
    NTSTATUS st = O.DxgkDdiResetEngine(h, a);
    L("ResetEngine -> %08x", st);
    QcErrors("ResetEngine");
    return st;
}

static NTSTATUS APIENTRY WResetTimeout(IN_CONST_HANDLE h)
{
    Hang("ResetFromTimeout");
    StartResetWatch();
    NTSTATUS st = O.DxgkDdiResetFromTimeout(h);
    L("ResetFromTimeout -> %08x", st);
    QcErrors("ResetFromTimeout");
    return st;
}

static NTSTATUS WAdd(IN_CONST_PDEVICE_OBJECT p, OUT_PPVOID c)
{
    NTSTATUS st = O.DxgkDdiAddDevice(p, c);
    L("AddDevice -> %08x ctx=%p", st, *c);
    QcErrors("AddDevice");
    return st;
}

static NTSTATUS WStart(IN_CONST_PVOID c, IN_PDXGK_START_INFO si, IN_PDXGKRNL_INTERFACE k, OUT_PULONG ns, OUT_PULONG nc)
{
    L("StartDevice...");
#ifdef UMI_MERGED
    {
        extern NTSTATUS GpuPwrWait(VOID);
        NTSTATUS z = GpuPwrWait();
        L("GPU power and security firmware ready -> %08x", z);
    }
#endif
    if (!g_Ram)
        g_Ram = MmGetPhysicalMemoryRanges();
    Guard();
    BlankInit();
    PHYSICAL_ADDRESS a;
    NTSTATUS st = O.DxgkDdiStartDevice(c, si, k, ns, nc);
    L("Qualcomm StartDevice -> %08x sources=%u children=%u", st, *ns, *nc);
    QcErrors("StartDevice");
    if (!NT_SUCCESS(st))
        return st;
    RtlCopyMemory(&K, k, min(k->Size, sizeof K));
    NTSTATUS s2 = K.DxgkCbAcquirePostDisplayOwnership(K.DeviceHandle, &g_Post);
    L("POST -> %08x %ux%u pitch=%u fmt=%u pa=%llx", s2, g_Post.Width, g_Post.Height, g_Post.Pitch, g_Post.ColorFormat,
      g_Post.PhysicAddress.QuadPart);
    if (!g_Post.Width) {
        g_Post.Width = UMI_W;
        g_Post.Height = UMI_H;
        g_Post.Pitch = UMI_PITCH;
        g_Post.ColorFormat = D3DDDIFMT_X8R8G8B8;
        g_Post.PhysicAddress.QuadPart = UMI_FB_PA;
        g_Post.TargetId = 0;
        g_Post.AcpiId = 0;
    }
    a.QuadPart = UMI_FB_PA;
    if (!g_Fb)
        g_Fb = MmMapIoSpaceEx(a, UMI_PITCH * UMI_H, PAGE_READWRITE | PAGE_WRITECOMBINE);
    if (!g_DpuOk) {
        s2 = DpuOpen(&D);
        L("DPU open -> %08x bank=%u src0=%x stride=%u", s2, D.Cb, D.Mdss ? RegR(D.Mdss, REG_SRC0) : 0,
          D.Mdss ? RegR(D.Mdss, REG_STRIDE) : 0);
        if (NT_SUCCESS(s2)) {
            s2 = DpuMmuOn(&D);
            L("display mapping on -> %08x", s2);
            g_DpuOk = NT_SUCCESS(s2);
        }
        if (!g_DpuOk) {
            DpuClose(&D);
            RtlZeroMemory(&D, sizeof D);
        }
    }
    a.QuadPart = 0x03D00000;
    if (!g_Gpu)
        g_Gpu = MmMapIoSpaceEx(a, 0x4000, PAGE_READWRITE | PAGE_NOCACHE);
    a.QuadPart = 0x03DA8000;
    if (!g_GSmmu)
        g_GSmmu = MmMapIoSpaceEx(a, 0x1000, PAGE_READWRITE | PAGE_NOCACHE);
    PanelStart();
    if (!g_Timer)
        g_Timer = ExAllocateTimer(VsTimer, NULL, EX_TIMER_HIGH_RESOLUTION);
    *ns = 1;
    *nc = 1;
    g_PendAddr = g_ShownAddr = 0;
    g_Started = TRUE;
    return STATUS_SUCCESS;
}

/* Why did Windows stop us? The call chain (rva inside its image) and the NTSTATUS errors still on this thread's stack
 */
NTSYSAPI USHORT NTAPI RtlCaptureStackBackTrace(ULONG Skip, ULONG Count, PVOID *Frames, PULONG Hash);
NTSYSAPI PVOID NTAPI RtlPcToFileHeader(PVOID Pc, PVOID *Base);

static VOID WhyStopped(VOID)
{
    PVOID f[24], b;
    ULONG_PTR lo, hi;
    USHORT n = RtlCaptureStackBackTrace(0, 24, f, NULL);
    ULONG k = 0;
    for (USHORT i = 0; i < n; ++i) {
        b = NULL;
        RtlPcToFileHeader(f[i], &b);
        L("  stop stack %2u base=%p rva=%x", i, b, (ULONG)((PUCHAR)f[i] - (PUCHAR)b));
    }
    if (KeGetCurrentIrql() > APC_LEVEL)
        return;
    IoGetStackLimits(&lo, &hi);
    /* each return address on the stack is followed by the callee-saved registers. In
     * DpiFdoStopDeviceAndReleasePostDisplayOwnership (returns to dxgkrnl+1848bc): x19 x20 x21 x22 x23, x23 =
     * DpiFdoStartAdapter's status */
    for (ULONG_PTR *s = (ULONG_PTR *)(((ULONG_PTR)&k + 7) & ~7ull); (ULONG_PTR)(s + 10) <= hi && k < 12; ++s)
        for (USHORT i = 1; i < n; ++i)
            if (*s == (ULONG_PTR)f[i]) {
                ++k;
                L("  frame of stack %u: %llx %llx %llx %llx %llx %llx %llx %llx", i, (ULONG64)s[1], (ULONG64)s[2],
                  (ULONG64)s[3], (ULONG64)s[4], (ULONG64)s[5], (ULONG64)s[6], (ULONG64)s[7], (ULONG64)s[8]);
            }
}

static VOID Quiet(VOID)
{
    g_Started = FALSE;
    InterlockedExchange(&g_LightWant, 1);
    PanelKick();
    g_VsyncOn = 0;
    if (g_Timer)
        ExCancelTimer(g_Timer, NULL);
    ToFramebuffer();
}

static NTSTATUS WStop(IN_CONST_PVOID c)
{
    L("StopDevice");
    WhyStopped();
    Quiet();
    return O.DxgkDdiStopDevice(c);
}

static NTSTATUS WStopPost(PVOID c, D3DDDI_VIDEO_PRESENT_TARGET_ID t, PDXGK_DISPLAY_INFORMATION i)
{
    UNREFERENCED_PARAMETER(t);
    L("StopDeviceAndReleasePost");
    WhyStopped();
    Quiet();
    *i = g_Post;
    return O.DxgkDdiStopDevice(c);
}

static VOID WReset(IN_CONST_PVOID c)
{
    ToFramebuffer();
    if (O.DxgkDdiResetDevice)
        O.DxgkDdiResetDevice(c);
}

static NTSTATUS APIENTRY WSysEnable(PVOID c, D3DDDI_VIDEO_PRESENT_TARGET_ID t, PDXGKARG_SYSTEM_DISPLAY_ENABLE_FLAGS f,
                                    UINT *w, UINT *hh, D3DDDIFORMAT *fm)
{
    UNREFERENCED_PARAMETER(c);
    UNREFERENCED_PARAMETER(t);
    UNREFERENCED_PARAMETER(f);
    g_Started = FALSE;
    InterlockedExchange(&g_LightWant, 1);
    PanelKick();
    ToFramebuffer();
    *w = UMI_W;
    *hh = UMI_H;
    *fm = D3DDDIFMT_X8R8G8B8;
    return g_Fb ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL;
}

static VOID APIENTRY WSysWrite(PVOID c, PVOID s, UINT w, UINT h, UINT st, UINT x, UINT y)
{
    UNREFERENCED_PARAMETER(c);
    if (!g_Fb)
        return;
    for (UINT r = 0; r < h && y + r < UMI_H; ++r)
        for (UINT i = 0; i < w && x + i < UMI_W; ++i)
            ((volatile ULONG *)(g_Fb + (y + r) * UMI_PITCH))[x + i] = ((ULONG *)((PUCHAR)s + r * st))[i];
}

static NTSTATUS WPower(IN_CONST_PVOID c, IN_ULONG u, IN_DEVICE_POWER_STATE p, IN_POWER_ACTION ac)
{
    L("SetPowerState uid=%x D%d action=%u", u, (int)p - 1, ac);
    if (u == 0) {
        InterlockedExchange(&g_LightWant, p == PowerDeviceD0);
        PanelKick();
    }
    return u == 0 ? STATUS_SUCCESS : O.DxgkDdiSetPowerState(c, u, p, ac);
}

static NTSTATUS WQueryInterface(IN_CONST_PVOID c, IN_PQUERY_INTERFACE q)
{
    const GUID *g = q->InterfaceType;
    static const ULONG no[] = {0x2564AA4F /*I2C*/, 0x197A4A6E /*BRIGHTNESS_3*/, 0xBF4672DE /*OPM*/,
                               0x7F098726 /*OPM_2*/};
    if (g->Data1 == 0xFDE5BBA4 || g->Data1 == 0x148A3C98) {
        NTSTATUS b = Brightness(q, g->Data1 == 0x148A3C98 ? 2 : 1);
        L("QueryInterface brightness %08x v%u -> %08x", g->Data1, q->Version, b);
        return b;
    }
    for (ULONG i = 0; i < RTL_NUMBER_OF(no); ++i)
        if (g->Data1 == no[i]) {
            L("QueryInterface %08x declined", g->Data1);
            return STATUS_NOT_SUPPORTED;
        }
    NTSTATUS st = O.DxgkDdiQueryInterface(c, q);
    L("QueryInterface %08x -> %08x", g->Data1, st);
    return st;
}

/* No hardware cursor (PointerCaps = 0), but both must exist: ADAPTER_DISPLAY::CreateDisplayCore takes a driver without
 * them for render-only and then refuses it for having VidPn functions */
static NTSTATUS APIENTRY DPointerPos(IN_CONST_HANDLE h, IN_CONST_PDXGKARG_SETPOINTERPOSITION a)
{
    UNREFERENCED_PARAMETER(h);
    UNREFERENCED_PARAMETER(a);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY DPointerShape(IN_CONST_HANDLE h, IN_CONST_PDXGKARG_SETPOINTERSHAPE a)
{
    UNREFERENCED_PARAMETER(h);
    UNREFERENCED_PARAMETER(a);
    return STATUS_NOT_SUPPORTED;
}

/* Mandatory since WDDM 2.1: DXGMONITOR::_UpdateLinkInfo turns "missing" into C00000BB, which fails the monitor and with
 * it the whole adapter. Plain 8-bit SDR panel, no optional link features */
static NTSTATUS APIENTRY DLinkInfo(IN_CONST_HANDLE h, INOUT_PDXGKARG_UPDATEMONITORLINKINFO a)
{
    UNREFERENCED_PARAMETER(h);
    a->MonitorLinkInfo.Capabilities.Value = 0;
    RtlZeroMemory(&a->MonitorLinkInfo.DitheringSupport, sizeof a->MonitorLinkInfo.DitheringSupport);
    L("UpdateMonitorLinkInfo target=%u hints=%x", a->VideoPresentTargetId, a->MonitorLinkInfo.UsageHints.Value);
    if (g_Hdr) {
        a->MonitorLinkInfo.Capabilities.WideColorSpace = 1;
        a->MonitorLinkInfo.Capabilities.HighColorSpace = 1;
        a->MonitorLinkInfo.DitheringSupport.Rgb = D3DKMDT_BITS_PER_COMPONENT_10; /* the panel takes 8 */
    }
    return STATUS_SUCCESS;
}

/* with HDR on offer Windows sends night light here, as a colour matrix */
static NTSTATUS APIENTRY DTargetGamma(IN_CONST_HANDLE h, IN_CONST_PDXGKARG_SETTARGETGAMMA a)
{
    UNREFERENCED_PARAMETER(h);
    static LONG n;
    if (InterlockedIncrement(&n) <= 20)
        L("SetTargetGamma type %u", a->GammaRamp.Type);
    SetRamp(&a->GammaRamp);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY DColorimetry(IN_CONST_HANDLE h, D3DDDI_VIDEO_PRESENT_TARGET_ID t, DXGK_COLORIMETRY c)
{
    UNREFERENCED_PARAMETER(h);
    UNREFERENCED_PARAMETER(t);
    UNREFERENCED_PARAMETER(c);
    L("SetTargetAdjustedColorimetry");
    return STATUS_SUCCESS;
}

/* Primary surface creation is Qualcomm's: log its answers */
static NTSTATUS APIENTRY WStdAlloc(IN_CONST_HANDLE h, INOUT_PDXGKARG_GETSTANDARDALLOCATIONDRIVERDATA a)
{
    NTSTATUS st = O.DxgkDdiGetStandardAllocationDriverData(h, a);
    static LONG n;
    LONG c = InterlockedIncrement(&n);
    if (c <= 40 || !NT_SUCCESS(st)) {
        L("StandardAllocation type=%u -> %08x priv=%u/%u", a->StandardAllocationType, st,
          a->AllocationPrivateDriverDataSize, a->ResourcePrivateDriverDataSize);
        if (a->StandardAllocationType == D3DKMDT_STANDARDALLOCATION_SHAREDPRIMARYSURFACE &&
            a->pCreateSharedPrimarySurfaceData)
            L("  shared primary %ux%u fmt=%u src=%u", a->pCreateSharedPrimarySurfaceData->Width,
              a->pCreateSharedPrimarySurfaceData->Height, a->pCreateSharedPrimarySurfaceData->Format,
              a->pCreateSharedPrimarySurfaceData->VidPnSourceId);
    }
    QcErrors("StandardAllocation");
    return st;
}

static NTSTATUS APIENTRY WCreateAlloc(IN_CONST_HANDLE h, INOUT_PDXGKARG_CREATEALLOCATION a)
{
    NTSTATUS st = O.DxgkDdiCreateAllocation(h, a);
    if (!NT_SUCCESS(st))
        L("CreateAllocation n=%u flags=%x -> %08x", a->NumAllocations, a->Flags.Value, st);
    QcErrors("CreateAllocation");
    return st;
}

static NTSTATUS APIENTRY WOpenAlloc(IN_CONST_HANDLE h, IN_CONST_PDXGKARG_OPENALLOCATION a)
{
    NTSTATUS st = O.DxgkDdiOpenAllocation(h, a);
    if (!NT_SUCCESS(st))
        L("OpenAllocation n=%u -> %08x", a->NumAllocations, st);
    QcErrors("OpenAllocation");
    return st;
}

/* ---------- attach ---------- */
static NTSTATUS HookInit(PDRIVER_OBJECT drv, PUNICODE_STRING reg, PDRIVER_INITIALIZATION_DATA d, PFN_DXGKINIT real)
{
    L("HookInit drv=%p version=%x", drv, d->Version);
    RtlCopyMemory(&O, d, FIELD_OFFSET(DRIVER_INITIALIZATION_DATA, DxgkDdiSetInterruptTargetPresentId));
#define S(f, v) d->DxgkDdi##f = (PVOID)(v)
    g_Hdr = ServiceFlag(reg, L"UmiHdr", TRUE);
    S(AddDevice, WAdd);
    S(StartDevice, WStart);
    S(StopDevice, WStop);
    S(ResetDevice, WReset);
    S(SetPowerState, WPower);
    S(QueryInterface, WQueryInterface);
    S(QueryAdapterInfo, WQueryAdapterInfo);
    S(BuildPagingBuffer, WBuildPaging);
    S(QueryChildRelations, DChildRel);
    S(QueryChildStatus, DChildStatus);
    S(QueryDeviceDescriptor, DDescriptor);
    S(IsSupportedVidPn, DIsSupported);
    S(RecommendFunctionalVidPn, DRecFunctional);
    S(EnumVidPnCofuncModality, DEnumCofunc);
    S(SetVidPnSourceAddress, DSetSourceAddress);
    S(SetVidPnSourceVisibility, DVisibility);
    S(CommitVidPn, DCommit);
    S(UpdateActiveVidPnPresentPath, DUpdatePath);
    S(RecommendMonitorModes, DRecMonitor);
    S(RecommendVidPnTopology, DRecTopology);
    S(GetScanLine, DGetScanLine);
    S(ControlInterrupt, DControlInterrupt);
    S(ControlInterrupt2, DControlInterrupt2);
    S(ControlInterrupt3, DControlInterrupt3);
    S(QueryVidPnHWCapability, DHwCap);
    S(StopDeviceAndReleasePostDisplayOwnership, WStopPost);
    S(SystemDisplayEnable, WSysEnable);
    S(SystemDisplayWrite, WSysWrite);
    S(GetStandardAllocationDriverData, WStdAlloc);
    S(CreateAllocation, WCreateAlloc);
    S(OpenAllocation, WOpenAlloc);
    if (O.DxgkDdiResetEngine)
        S(ResetEngine, WResetEngine);
    if (O.DxgkDdiResetFromTimeout)
        S(ResetFromTimeout, WResetTimeout);
    S(StopCapture, 0);
    S(SetPalette, 0);
    S(SetPointerPosition, DPointerPos);
    S(SetPointerShape, DPointerShape);
    S(CreateOverlay, 0);
    S(UpdateOverlay, 0);
    S(FlipOverlay, 0);
    S(DestroyOverlay, 0);
    S(SetDisplayPrivateDriverFormat, 0);
    S(GetChildContainerId, 0);
    S(SetVidPnSourceAddressWithMultiPlaneOverlay, 0);
    S(CheckMultiPlaneOverlaySupport, 0);
    S(CheckMultiPlaneOverlaySupport2, 0);
    S(SetVidPnSourceAddressWithMultiPlaneOverlay2, 0);
    S(CheckMultiPlaneOverlaySupport3, DCheckPlanes);
    S(SetVidPnSourceAddressWithMultiPlaneOverlay3, DSetSourceAddress3);
    S(PostMultiPlaneOverlayPresent, DPostPresent);
    S(CreatePeriodicFrameNotification, 0);
    S(DestroyPeriodicFrameNotification, 0);
    S(GetMultiPlaneOverlayCaps, DPlaneCaps);
    S(GetPostCompositionCaps, DPostCaps);
    S(UpdateMonitorLinkInfo, DLinkInfo);
    S(SetTimingsFromVidPn, g_Hdr ? DSetTimings : 0); /* the only mode set that names the signal: HDR needs it */
    S(SetTargetGamma, g_Hdr ? DTargetGamma : 0);
    S(SetTargetContentType, g_Hdr ? DContentType : 0);
    S(SetTargetAnalogCopyProtection, g_Hdr ? DCopyProtection : 0);
    S(SetTargetAdjustedColorimetry, DColorimetry);
    S(SetTargetAdjustedColorimetry2, 0);
    S(DisplayDetectControl, 0);
    S(QueryConnectionChange, 0);
    S(ExchangePreStartInfo, 0);
    NTSTATUS st = real(drv, reg, d);
    L("DxgkInitialize -> %08x", st);
    return st;
}

/* ---- hardware video: the phone's signed video firmware decodes VP9 and H.265 correctly only through its Android
 * commands. vidbridge.h translates the GPU driver's Windows video commands. Used only with a qcdxkm8280 that has the
 * video hooks (build option --vidhook); with any other the video part stays off. ---- */
static KEVENT g_VidEvt;
static BOOLEAN g_VidTh;
#define VB_WAKE()      KeSetEvent(&g_VidEvt, IO_NO_INCREMENT, FALSE)
#define VB_REC(dir, p) ((void)0)
#define VB_NOTE(...)   L(__VA_ARGS__)
#include "../vidbridge/vidbridge.h"

static VOID VbTellFwd(VOID)
{
    VbTell();
}

static VOID VidThread(PVOID c)
{
    ULONG lost = 0, late = 0;
    UNREFERENCED_PARAMETER(c);
    KeSetPriorityThread(KeGetCurrentThread(), LOW_REALTIME_PRIORITY);
    for (;;) {
        KeWaitForSingleObject(&g_VidEvt, Executive, KernelMode, FALSE, NULL);
        for (ULONG k = 0; k < 20 && VbWork(); ++k) {
            LARGE_INTEGER w;
            w.QuadPart = -100000;
            KeDelayExecutionThread(KernelMode, FALSE, &w);
        }
        if (VB.Lost != lost || VB.Late != late) {
            lost = VB.Lost;
            late = VB.Late;
            L("video: %u frames without an answer, %u replies fetched late; frame %x session %x codec %x, %u entries, %u fences, %u pings",
              lost, late, VB.Why[0], VB.Why[1], VB.Why[2], VB.Why[3], VB.Why[4], VB.Why[5]);
        }
    }
}

static VOID VideoStart(PUCHAR img, SIZE_T size)
{
    HANDLE th;
    NTSTATUS st;
    if (size < VB_IS_SLOT + 8)
        return;
    if (!g_VidTh) {
        KeInitializeEvent(&g_VidEvt, SynchronizationEvent, FALSE);
        if (!NT_SUCCESS(PsCreateSystemThread(&th, THREAD_ALL_ACCESS, NULL, NULL, NULL, VidThread, NULL)))
            return;
        ZwClose(th);
        g_VidTh = TRUE;
    }
    st = VbAttach(img);
    L("video translation: %s (%x)", NT_SUCCESS(st) ? "on" : "off, this GPU driver has no video hooks", st);
}

static VOID ImageLoaded(PUNICODE_STRING n, HANDLE pid, PIMAGE_INFO i)
{
    static const WCHAR t[] = L"qcdxkm8280.sys";
    ULONG k = RTL_NUMBER_OF(t) - 1;
    if (pid || !n || n->Length < k * 2)
        return;
    const WCHAR *p = n->Buffer + n->Length / 2 - k;
    for (ULONG j = 0; j < k; ++j)
        if ((p[j] | 0x20) != (t[j] | 0x20))
            return;
    PVOID *slot = (PVOID *)((PUCHAR)i->ImageBase + QCDX_SLOT_RVA);
    if (i->ImageSize < QCDX_SLOT_RVA + 8)
        return;
    *slot = (PVOID)HookInit;
    g_Img = i->ImageBase;
    L("attached to qcdxkm8280 at %p", i->ImageBase);
    VideoStart(i->ImageBase, i->ImageSize);
}

/* \\.\UmiFps: read-only counters for the FPS overlay (gpu-port/umifps) */
static NTSTATUS FpsIrp(PDEVICE_OBJECT o, PIRP q)
{
    UNREFERENCED_PARAMETER(o);
    PIO_STACK_LOCATION s = IoGetCurrentIrpStackLocation(q);
    NTSTATUS st = STATUS_SUCCESS;
    ULONG_PTR n = 0;
#ifdef UMI_DEBUG /* these two write GPU memory to a file: never in a normal build */
    if (s->MajorFunction == IRP_MJ_READ && s->Parameters.Read.Length == 4096)
        Snapshot(); /* a read of exactly 4096 bytes records a frame */
    else if (s->MajorFunction == IRP_MJ_WRITE) {
        if (q->AssociatedIrp.SystemBuffer)
            ReadMem(q->AssociatedIrp.SystemBuffer, s->Parameters.Write.Length / 8);
        n = s->Parameters.Write.Length;
    } else
#endif
        if (s->MajorFunction == IRP_MJ_READ) {
        struct {
            ULONG Flips, Vsyncs;
            LONG64 Qpc;
        } v = {(ULONG)g_Flips, (ULONG)g_Ticks, KeQueryPerformanceCounter(NULL).QuadPart};

        if (s->Parameters.Read.Length < sizeof v || !q->AssociatedIrp.SystemBuffer)
            st = STATUS_BUFFER_TOO_SMALL;
        else {
            RtlCopyMemory(q->AssociatedIrp.SystemBuffer, &v, sizeof v);
            n = sizeof v;
        }
    }
    q->IoStatus.Status = st;
    q->IoStatus.Information = n;
    IoCompleteRequest(q, IO_NO_INCREMENT);
    return st;
}

static VOID FpsDevice(PDRIVER_OBJECT d)
{
    UNICODE_STRING n, l;
    PDEVICE_OBJECT o;
    RtlInitUnicodeString(&n, L"\\Device\\UmiFps");
    RtlInitUnicodeString(&l, L"\\DosDevices\\UmiFps");
    if (!NT_SUCCESS(IoCreateDevice(d, 0, &n, FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN, FALSE, &o)))
        return;
    o->Flags |= DO_BUFFERED_IO;
    d->MajorFunction[IRP_MJ_CREATE] = d->MajorFunction[IRP_MJ_CLOSE] = d->MajorFunction[IRP_MJ_READ] = FpsIrp;
#ifdef UMI_DEBUG
    d->MajorFunction[IRP_MJ_WRITE] = FpsIrp;
#endif
    IoCreateSymbolicLink(&l, &n);
    o->Flags &= ~DO_DEVICE_INITIALIZING;
}
#ifndef UMI_MERGED
NTSTATUS DriverEntry(PDRIVER_OBJECT d, PUNICODE_STRING r)
{
    UNREFERENCED_PARAMETER(r);
    UNICODE_STRING n;
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK io;
    HANDLE th;
    LARGE_INTEGER f;
    KeQueryPerformanceCounter(&f);
    g_Qf = f.QuadPart;
    g_Log = ExAllocatePool2(POOL_FLAG_NON_PAGED, LOG_N * sizeof *g_Log, TAG);
    if (!g_Log)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlInitUnicodeString(&n, LOGNAME);
    InitializeObjectAttributes(&oa, &n, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (NT_SUCCESS(ZwCreateFile(
            &g_LogH, FILE_APPEND_DATA | SYNCHRONIZE, &oa, &io, NULL, FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ,
            FILE_OVERWRITE_IF, FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE | FILE_WRITE_THROUGH, NULL, 0)) &&
        NT_SUCCESS(PsCreateSystemThread(&th, THREAD_ALL_ACCESS, NULL, NULL, NULL, LogThread, NULL)))
        ZwClose(th);
    L("umi-display loaded");
    NTSTATUS st = PsSetLoadImageNotifyRoutine(ImageLoaded);
    if (NT_SUCCESS(st))
        FpsDevice(d);
    return st;
} /* no unload: qcdx keeps pointers into this image */
#else
/* ---- one file: this code is appended to qcdxkm8280.sys by merge_pe.py and MergedEntry is the entry point of the
 * driver. It prepares the hardware, puts the display functions in place and then runs Qualcomm's own entry point. The
 * order is the one used by hand before: video power, GPU power, display, GPU. The system cache belongs to qcsyscache
 * since 5613. ---- */
NTSTATUS VidPwrEntry(PDRIVER_OBJECT, PUNICODE_STRING), GpuPwrEntry(PDRIVER_OBJECT, PUNICODE_STRING);
NTKERNELAPI NTSTATUS IoCreateDriver(PUNICODE_STRING, PDRIVER_INITIALIZE);

volatile const struct UMI_MERGE g_Merge = {0x4547524D494D55ULL, 0, 0}; /* filled in by merge_pe.py */

PUNICODE_STRING g_Reg;

/* Start guard: Services\\QCDX\\UmiFailedStarts goes up at every load and back to 0 after 90 good seconds or a normal
 * shutdown. After two crashes in a row the GPU stays off for one start (Windows draws on the processor, so the phone can
 * still be used and repaired) and is tried again at the next one. One crash alone changes nothing. */
static VOID SetFailed(ULONG n)
{
    UNICODE_STRING v;
    OBJECT_ATTRIBUTES oa;
    HANDLE h;
    RtlInitUnicodeString(&v, L"UmiFailedStarts");
    InitializeObjectAttributes(&oa, g_Reg, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (!NT_SUCCESS(ZwOpenKey(&h, KEY_ALL_ACCESS, &oa)))
        return;
    ZwSetValueKey(h, &v, 0, REG_DWORD, &n, sizeof n);
    ZwFlushKey(h);
    ZwClose(h);
}

static BOOLEAN StartAllowed(VOID)
{
    UNICODE_STRING v;
    OBJECT_ATTRIBUTES oa;
    HANDLE h;
    ULONG b[8], got, n = 0;
    PKEY_VALUE_PARTIAL_INFORMATION i = (PVOID)b;
    RtlInitUnicodeString(&v, L"UmiFailedStarts");
    InitializeObjectAttributes(&oa, g_Reg, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (NT_SUCCESS(ZwOpenKey(&h, KEY_READ, &oa))) {
        if (NT_SUCCESS(ZwQueryValueKey(h, &v, KeyValuePartialInformation, i, sizeof b, &got)) && i->Type == REG_DWORD)
            n = *(ULONG *)i->Data;
        ZwClose(h);
    }
    SetFailed(n >= 2 ? 0 : n + 1);
    return n < 2;
}

static VOID GoodThread(PVOID c)
{
    UNREFERENCED_PARAMETER(c);
    LARGE_INTEGER t;
    t.QuadPart = -900000000LL;
    KeDelayExecutionThread(KernelMode, FALSE, &t);
    SetFailed(0);
    L("start guard: 90 good seconds");
}

static NTSTATUS ShutIrp(PDEVICE_OBJECT o, PIRP q)
{
    UNREFERENCED_PARAMETER(o);
    SetFailed(0);
    q->IoStatus.Status = STATUS_SUCCESS;
    q->IoStatus.Information = 0;
    IoCompleteRequest(q, IO_NO_INCREMENT);
    return STATUS_SUCCESS;
}

static NTSTATUS FpsDrv(PDRIVER_OBJECT d, PUNICODE_STRING r)
{
    UNREFERENCED_PARAMETER(r);
    FpsDevice(d);
    d->MajorFunction[IRP_MJ_SHUTDOWN] = ShutIrp;
    if (d->DeviceObject)
        IoRegisterShutdownNotification(d->DeviceObject);
    return STATUS_SUCCESS;
} /* own driver objects: the one of the GPU driver belongs to dxgkrnl */

static NTSTATUS PwrDrv(PDRIVER_OBJECT d, PUNICODE_STRING r)
{
    UNREFERENCED_PARAMETER(r);
    return GpuPwrEntry(d, g_Reg);
}

/* umi-display.log of the last start -> umi-display-old.log, so that a crash can be read afterwards */
static VOID KeepOldLog(VOID)
{
    static const WCHAR to[] = L"umi-display-old.log";
    typedef struct { /* FILE_RENAME_INFORMATION: only declared in ntifs.h */
        BOOLEAN ReplaceIfExists;
        HANDLE RootDirectory;
        ULONG FileNameLength;
        WCHAR FileName[1];
    } RENAME;
    UNICODE_STRING n;
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK io;
    HANDLE h;
    DECLSPEC_ALIGN(8) UCHAR b[sizeof(RENAME) + sizeof to];
    RENAME *i = (PVOID)b;
    RtlInitUnicodeString(&n, LOGNAME);
    InitializeObjectAttributes(&oa, &n, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (!NT_SUCCESS(ZwOpenFile(&h, DELETE | SYNCHRONIZE, &oa, &io, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               FILE_SYNCHRONOUS_IO_NONALERT)))
        return;
    RtlZeroMemory(b, sizeof b);
    i->ReplaceIfExists = TRUE;
    i->FileNameLength = sizeof to - sizeof(WCHAR);
    RtlCopyMemory(i->FileName, to, i->FileNameLength);
    ZwSetInformationFile(h, &io, i, sizeof b, FileRenameInformation);
    ZwClose(h);
}

NTSTATUS MergedEntry(PDRIVER_OBJECT d, PUNICODE_STRING r)
{
    UNICODE_STRING n;
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK io;
    HANDLE th;
    LARGE_INTEGER f;
    NTSTATUS st;
    DRIVER_OBJECT dummy;
    KeQueryPerformanceCounter(&f);
    g_Qf = f.QuadPart;
    static UNICODE_STRING reg; /* the caller's string is gone after this function */
    if (!(reg.Buffer = ExAllocatePool2(POOL_FLAG_PAGED, r->Length + sizeof(WCHAR), TAG)))
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlCopyMemory(reg.Buffer, r->Buffer, r->Length);
    reg.Length = r->Length;
    reg.MaximumLength = r->Length + sizeof(WCHAR);
    g_Reg = &reg;
    if (!StartAllowed()) { /* before anything of this driver runs: it is unloaded again */
        ExFreePool(reg.Buffer);
        return STATUS_UNSUCCESSFUL;
    }
    PUCHAR img = (PUCHAR)(ULONG_PTR)MergedEntry - g_Merge.SelfRva;
    PDRIVER_INITIALIZE real = (PDRIVER_INITIALIZE)(img + g_Merge.OrigEntry);
    KeepOldLog();
    if ((g_Log = ExAllocatePool2(POOL_FLAG_NON_PAGED, LOG_N * sizeof *g_Log, TAG))) {
        RtlInitUnicodeString(&n, LOGNAME);
        InitializeObjectAttributes(&oa, &n, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
        if (NT_SUCCESS(ZwCreateFile(&g_LogH, FILE_APPEND_DATA | SYNCHRONIZE, &oa, &io, NULL, FILE_ATTRIBUTE_NORMAL,
                                    FILE_SHARE_READ, FILE_OVERWRITE_IF,
                                    FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE | FILE_WRITE_THROUGH, NULL,
                                    0)) &&
            NT_SUCCESS(PsCreateSystemThread(&th, THREAD_ALL_ACCESS, NULL, NULL, NULL, LogThread, NULL)))
            ZwClose(th);
    }
    L("merged driver at %p", img);
    IdlePatch(img);
    if (NT_SUCCESS(PsCreateSystemThread(&th, THREAD_ALL_ACCESS, NULL, NULL, NULL, GoodThread, NULL)))
        ZwClose(th);
    L("video power...");
    VidPwrEntry(&dummy, r);
    L("GPU power...");
    st = IoCreateDriver(NULL, PwrDrv);
    L("GPU power -> %08x", st);
    st = IoCreateDriver(NULL, FpsDrv);
    L("counters -> %08x", st);
    *(PVOID *)(img + QCDX_SLOT_RVA) = (PVOID)HookInit;
    g_Img = img;
    VideoStart(img, VB_IS_SLOT + 8);
    st = real(d, r);
    L("Qualcomm DriverEntry -> %08x", st);
    d->DriverUnload = NULL; /* threads and callbacks live in this image: never unload it */
    return STATUS_SUCCESS;
}
#endif
