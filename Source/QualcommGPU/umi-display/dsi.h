/* Mi 10 panel link (DSI0, command mode): DCS writes, brightness, refresh rate, colour matrix. PASSIVE_LEVEL only. */
#pragma once
#include "dpu.h"
#define DSI0_PA   0x0AE94000ull
#define REG_INTF1 0x6B800u
#define REG_DSPP0 0x55000u
#define REG_PCC   (REG_DSPP0 + 0x1700u)

typedef struct {
    volatile UCHAR *R;
    PUCHAR Buf;
    ULONG Pa;
    KMUTEX M;
    ULONG Fail;
} UMI_DSI;

static NTSTATUS DsiOpen(UMI_DSI *s)
{
    PHYSICAL_ADDRESS a, lo, hi, z;
    RtlZeroMemory(s, sizeof *s);
    KeInitializeMutex(&s->M, 0);
    a.QuadPart = DSI0_PA;
    s->R = MmMapIoSpaceEx(a, 0x400, PAGE_READWRITE | PAGE_NOCACHE);
    lo.QuadPart = 0x80000000;
    hi.QuadPart = 0xFFFFFFFF;
    z.QuadPart = 0;
    s->Buf = MmAllocateContiguousMemorySpecifyCache(4096, lo, hi, z, MmNonCached);
    if (!s->R || !s->Buf)
        return STATUS_INSUFFICIENT_RESOURCES; /* inside the display's one-to-one window */
    s->Pa = (ULONG)MmGetPhysicalAddress(s->Buf).QuadPart;
    return STATUS_SUCCESS;
}

static VOID DsiClose(UMI_DSI *s)
{
    if (s->Buf)
        MmFreeContiguousMemory(s->Buf);
    if (s->R)
        MmUnmapIoSpace((PVOID)s->R, 0x400);
}

/* one DCS write (1 command byte + parameters), sent between frames by the controller */
static BOOLEAN DsiWrite(UMI_DSI *s, const UCHAR *d, ULONG n)
{
    BOOLEAN ok = FALSE;
    ULONG i, len = 4;
    PUCHAR b = s->Buf;
    if (!n || n > 1024)
        return FALSE;
    KeWaitForSingleObject(&s->M, Executive, KernelMode, FALSE, NULL);
    for (i = 0; i < 500 && (RegR(s->R, 8) & 2); ++i)
        KeStallExecutionProcessor(20); /* command DMA of somebody else */
    if (n <= 2) {
        b[0] = d[0];
        b[1] = n == 2 ? d[1] : 0;
        b[2] = n == 2 ? 0x15 : 0x05;
        b[3] = 0x80;
    } /* short packet, last */
    else {
        b[0] = (UCHAR)n;
        b[1] = (UCHAR)(n >> 8);
        b[2] = 0x39;
        b[3] = 0xC0;
        for (i = 0; i < n; ++i)
            b[4 + i] = d[i];
        for (len = 4 + n; len & 3; ++len)
            b[len] = 0xFF;
    }
    __dsb(_ARM64_BARRIER_SY);
    ULONG c = RegR(s->R, 0x3C), t = RegR(s->R, 0x110);
    RegW(s->R, 0x3C, (c | 1u << 28) & ~(1u << 26));
    RegW(s->R, 0x110, (t & 0xAAAAAAAA) | 1);
    RegW(s->R, 0x48, s->Pa);
    RegW(s->R, 0x4C, len);
    __dsb(_ARM64_BARRIER_SY);
    RegW(s->R, 0x90, 1);
    __dsb(_ARM64_BARRIER_SY);
    LARGE_INTEGER w;
    w.QuadPart = -5000;
    for (i = 0; i < 100; ++i) {
        if (RegR(s->R, 0x110) & 1) {
            ok = TRUE;
            break;
        }
        KeDelayExecutionThread(KernelMode, FALSE, &w);
    }
    t = RegR(s->R, 0x110);
    RegW(s->R, 0x110, (t & 0xAAAAAAAA) | 1);
    RegW(s->R, 0x3C, c);
    if (!ok)
        ++s->Fail;
    KeReleaseMutex(&s->M, FALSE);
    return ok;
}

static BOOLEAN PanelDbv(UMI_DSI *s, ULONG v)
{
    UCHAR c[3] = {0x51, (UCHAR)(v >> 8 & 7), (UCHAR)v};
    return DsiWrite(s, c, 3);
}

/* 3x3 colour matrix in the display pipe, m[out][in] in 1/0x8000; NULL = off. Takes effect at the next flush of the DSPP
 */
static VOID DpuMatrix(UMI_DPU *d, const ULONG *m)
{
    if (m)
        for (ULONG o = 0; o < 3; ++o) {
            for (ULONG k = 0; k < 11; ++k)
                RegW(d->Mdss, REG_PCC + o * 4 + 4 + k * 12, 0);
            for (ULONG i = 0; i < 3; ++i)
                RegW(d->Mdss, REG_PCC + o * 4 + 0x10 + i * 12, m[o * 3 + i]);
        }
    RegW(d->Mdss, REG_PCC, m ? 1 : 0);
    __dsb(_ARM64_BARRIER_SY);
}

/* 1D table in the display pipe: 1024 entries of 10 bits per channel, two per register write; input = Windows' 256 x 16
 * bit ramps, NULL = off. Channel order c0 = green, c1 = blue, c2 = red is ASSUMED from older Qualcomm display code:
 * check by eye with paneltest Op 3 */
#define REG_GC (REG_DSPP0 + 0x17C0u)

static ULONG Gc10(const USHORT *t, ULONG i)
{
    ULONG p = i * 255, k = p / 1023, f = p % 1023, a = t[k], b = t[k < 255 ? k + 1 : 255];
    ULONG v = (a * (1023 - f) + b * f) / 1023;
    v = (v * 1023 + 32767) / 65535;
    return v;
}

static VOID DpuGamma(UMI_DPU *d, const USHORT *r, const USHORT *g, const USHORT *b)
{
    const USHORT *c[3] = {g, b, r};
    if (r) {
        for (ULONG k = 0; k < 3; ++k) {
            RegW(d->Mdss, REG_GC + 8 + k * 8, 0);
            for (ULONG i = 0; i < 1024; i += 2)
                RegW(d->Mdss, REG_GC + 4 + k * 8, Gc10(c[k], i) | Gc10(c[k], i + 1) << 16);
        }
        RegW(d->Mdss, REG_GC + 0x1C, 1);
    }
    RegW(d->Mdss, REG_GC, r ? 1 : 0);
    __dsb(_ARM64_BARRIER_SY);
}

/* tear check line clock: 19.2 MHz / (2352 lines x rate); keeps the write position behind the panel's scan */
static VOID DpuLineClock(UMI_DPU *d, ULONG hz)
{
    RegW(d->Mdss, REG_INTF1 + 0x288, (RegR(d->Mdss, REG_INTF1 + 0x288) & ~0x7FFFFu) | (hz == 90 ? 91u : 136u));
}
