/* Video translation layer ("bridge") for qcdxkm8280 on SM8250.
 * The phone's signed video firmware has no Windows (DXVA) VP9 decoder, but a complete Android one. The driver writes
 * every command to the firmware through one function and reads every reply through another; both have a hook slot
 * (build_render_only.py --vidhook). For sessions of a bridged codec the bridge opens an Android session instead:
 *   Windows frame command 0x111001 (picture index, bitstream address, length)  ->  EMPTY_BUFFER (whole frame) +
 * FILL_BUFFER (the program's own picture surface, no copy) FILL_BUFFER_DONE ->  Windows frame-done message 0x121001
 *   fence commands 0x110003/0x110004 wait here until the frames before them are really finished.
 * The firmware chooses at SYS_INIT, once per start, between a Windows command loop (2) and the Android one (1); in the
 * Windows loop Android commands stop it (assertion dxva_venus.c:1006). So the bridge starts it in Android mode and
 * carries out the Windows fence commands itself, exactly as the Windows loop does (measured): 0x110004 {n, address,
 * domain} -> memory[1] = n;   0x110003 {2, n, 0, 0, i, address, domain} -> memory[0] = n, memory[2] = i, interrupt
 * (here: a version query whose answer is swallowed). 0x110003 {4, ...} marks a preemption (Windows interrupts the video
 * engine): only memory[2] changes; memory[0] must keep the last finished number, or Windows stops with bug check 0x119.
 * In Android mode the firmware only raises an interrupt when the reader of the reply queue has asked for it (header
 * word 8 = 1 while the queue is empty), which the Windows driver never does. Included by umi-display.c and by
 * vidbridge-dev.c (development). Needs: VB_REC(dir, packet), KeXxx from ntddk. */
#ifndef VB_WAKE
#define VB_WAKE() ((void)0) /* asks the owner to call VbWork at PASSIVE_LEVEL soon */
#endif
#define VB_WR_SLOT 0x2E7E08u
#define VB_RD_SLOT 0x2E7E10u
#define VB_IS_SLOT 0x2E7E18u
#define VB_WR_ORG  0x17E5A0u
#define VB_RD_ORG  0x17E5C0u
typedef ULONG (*VB_WR)(PULONG q, PULONG buf, PULONG pkt, PULONG kick);
typedef ULONG (*VB_RD)(PULONG q, PULONG buf, PULONG pkt, ULONG max, PULONG kick);

enum { VB_FREE, VB_OPEN, VB_WAIT, VB_RUN, VB_STOP, VB_REL, VB_END };

#define VB_SES  8u
#define VB_FR   64u
#define VB_HOLD 256u
#define VB_RPL  64u

typedef struct {
    ULONG St, Closing, Sid, Codec, Fmt, Plane[16], PlaneN, Fmt2, Pl2[16], Pl2N, Two, Dead, Flush, Hold[24], HoldN, QN,
        Qd[64], Sp[16], SpN, W, H, Dpb[64], DpbSize, Ib[3][2], Tag, EndSeq, HdrVa, HdrN, Mbaff, FieldIdx;
    PUCHAR volatile Hdr;
    UCHAR Last[0x1400];
    BOOLEAN Enc; /* encoder session (H.264, H.265) */
} VBS; /* Ib: 0 persist (motion), 1 line buffers, 2 bin */

enum { VB_FRAME, VB_INIT, VB_CLOSE, VB_EOS }; /* VB_EOS: encoder, "all pictures given" */

typedef struct {
    VBS *S;
    ULONG Kind, Seq, Sid, Idx, Bs, BsMax, BsLen, Out, Out2, W, H;
    BOOLEAN Hidden, Sent, Eaten, Done, Second, Fresh, Fed;
    ULONG P[320];
} VBF;

static struct {
    KSPIN_LOCK L;
    PUCHAR Img;
    volatile UCHAR *Reg, *Wrap;
    PULONG Qm;
    VB_WR Wr;
    VB_RD Rd;
    PULONG Q, Buf;
    VBS S[VB_SES];
    VBF F[VB_FR];
    ULONG FHead, FTail;

    struct {
        ULONG Need, P[12];
    } H[VB_HOLD];

    ULONG HHead, HTail;
    volatile ULONG FVa;
    PULONG volatile Fence;
    PUCHAR Bk;
    PULONG QmBuf;
    KDPC RD;
    ULONG Tmp[0x800];
    ULONG R[VB_RPL][40], RHead, RTail, Kick, MaxFly, Lost, Late, Idle, Got, Again, Why[8], Pings, Opt;
    KTIMER T, WT;
    KDPC D, WD;
    PVOID Old[16];
    ULONG OldN;

    struct {
        PVOID V;
        PMDL M;
    } Mp[VB_SES + 4];

    UCHAR HB[0x1400];
    ULONG SysErr, SfrWant;
    ULONG Dump; /* development: device address of one encoder input surface to save */
    PUCHAR Ctx; /* development: the driver's device record (its reply buffer is at +0x3290) */
    ULONG64 SfrPa; /* development: the firmware's crash note */
    PULONG Dq, DqBuf; /* development: the firmware's log queue */
    ULONG Cfg[1200], CfgN; /* the encoder's settings and work buffers, held back until the first picture */
    volatile LONG In;
} VB;
#ifndef VB_NOTE
#define VB_NOTE(...) ((void)0)
#endif
#define VB_RR(b, o) READ_REGISTER_ULONG((PULONG)((b) + (o)))
static ULONG VbNotes, VbPics; /* the first messages and pictures after a start or a new encoder go into the log */
#define VB_SAY(way, p)                                                                                \
    do {                                                                                              \
        if (VbNotes < 90) {                                                                           \
            ++VbNotes;                                                                                \
            VB_NOTE("video %s %x session=%x %x %x %x", way, (p)[1], (p)[2], (p)[0] > 12 ? (p)[3] : 0, \
                    (p)[0] > 16 ? (p)[4] : 0, (p)[0] > 20 ? (p)[5] : 0);                              \
        }                                                                                             \
    } while (0)

/* ---- sending ---- */
static ULONG VbSend(PULONG p, ULONG dir)
{
    ULONG k = 0, r = VB.Wr(VB.Q, VB.Buf, p, &k);
    VB_REC(dir, p);
    VB_SAY(r ? "NOT SENT" : "to firmware", p);
    VB.Kick |= k;
    if (r && dir == 2)
        ++VB.Lost;
    return r;
}

static VOID VbCmd(ULONG type, ULONG sid, ULONG n, const ULONG *d)
{
    ULONG p[40];
    p[0] = (n + 3) * 4;
    p[1] = type;
    p[2] = sid;
    for (ULONG i = 0; i < n; ++i)
        p[3 + i] = d[i];
    VbSend(p, 2);
}

static VOID VbProp(ULONG sid, ULONG id, ULONG n, ULONG a, ULONG b, ULONG c)
{
    ULONG d[5] = {1, id, a, b, c};
    VbCmd(0x11001, sid, 2 + n, d);
}

static VOID VbIntBuf(ULONG sid, ULONG type, const ULONG *b)
{
    ULONG d[6] = {type, b[1], 0, b[1], 1, b[0]};
    VbCmd(0x11002, sid, 6, d);
}

static VOID VbBell(VOID)
{
    if (VB.Kick) {
        VB.Kick = 0;
        if (VB.SysErr)
            return; /* the firmware died and the block may lose power: a register write could hang the phone */
        __dsb(_ARM64_BARRIER_SY);
        WRITE_REGISTER_ULONG((PULONG)(VB.Reg + 0x148), 1);
        __dsb(_ARM64_BARRIER_SY);
        WRITE_REGISTER_ULONG((PULONG)(VB.Reg + 0x150), 1);
        __dsb(_ARM64_BARRIER_SY);
    }
}

/* An interrupt for the driver: ask for the firmware version (as the driver does once at start); the answer 0x2000A is
 * swallowed in VbReply. */
static VOID VbPing(VOID)
{
    ULONG p[4] = {16, 0x10006, 1, 6};
    __dmb(_ARM64_BARRIER_SY);
    if (!VbSend(p, 2))
        ++VB.Pings;
}

static VOID VbPoke(ULONG sid)
{
    UNREFERENCED_PARAMETER(sid);
    if (VB.RTail != VB.RHead)
        VbPing();
}

/* The fence memory is known by its device address only: walk the page table of the video SMMU bank (10) and map the
 * page. PASSIVE_LEVEL. */
static BOOLEAN VbPhys(ULONG64 pa, PVOID b, ULONG n)
{
    MM_COPY_ADDRESS c;
    SIZE_T g = 0;
    c.PhysicalAddress.QuadPart = pa;
    return NT_SUCCESS(MmCopyMemory(b, c, n, MM_COPY_MEMORY_PHYSICAL, &g)) && g == n;
}

#define VB_BK(o) READ_REGISTER_ULONG((PULONG)(VB.Bk + (o)))

static ULONG64 VbDva(ULONG a)
{
    ULONG64 t = (VB_BK(0x20) | (ULONG64)VB_BK(0x24) << 32) & 0xFFFFFFFFF000ull, e;
    ULONG lv = (64 - (VB_BK(0x30) & 63)) > 39 ? 0 : 1;
    if (!t)
        return 0;
    for (;; ++lv) {
        ULONG sh = 39 - 9 * lv;
        if (!VbPhys(t + (((ULONG64)a >> sh) & 511) * 8, &e, 8) || !(e & 1))
            return 0;
        if (lv == 3 || (e & 3) == 1)
            return (e & 0xFFFFFFFFF000ull & ~(((ULONG64)1 << sh) - 1)) | (a & (((ULONG64)1 << sh) - 1));
        t = e & 0xFFFFFFFFF000ull;
    }
}

static VOID VbMapBank(VOID)
{
    PHYSICAL_ADDRESS a;
    PUCHAR s;
    a.QuadPart = 0x15000000;
    if ((s = MmMapIoSpaceEx(a, 0x1000, PAGE_READWRITE | PAGE_NOCACHE)) == NULL)
        return;
    ULONG i1 = READ_REGISTER_ULONG((PULONG)(s + 0x24)), sh = (i1 >> 31) ? 16 : 12;
    a.QuadPart += ((ULONG64)1 << (((i1 >> 28) & 7) + 1 + sh)) + ((ULONG64)10 << sh);
    VB.Bk = MmMapIoSpaceEx(a, 0x1000, PAGE_READWRITE | PAGE_NOCACHE);
    MmUnmapIoSpace(s, 0x1000);
}

static VBS *VbFind(ULONG sid, BOOLEAN reply)
{
    VBS *n = NULL;
    for (ULONG i = 0; i < VB_SES; ++i)
        if (VB.S[i].St != VB_FREE && VB.S[i].Sid == sid) {
            if (VB.S[i].Closing) {
                if (reply)
                    return &VB.S[i];
            } else
                n = &VB.S[i];
        }
    return n;
}

/* Layout of the Windows picture surface: brightness, colour and their two compression planes, each {stride, lines} */
static VOID VbPlanes(VBS *s)
{
    ULONG d[18];
    if (s->Codec != 0x4000)
        return;
    d[0] = 1;
    d[1] = 0x1002;
    if (s->PlaneN) {
        for (ULONG i = 0; i < s->PlaneN; ++i)
            d[2 + i] = s->Plane[i];
        VbCmd(0x11001, s->Sid, 2 + s->PlaneN, d);
    }
    if (s->Two && s->Pl2N) {
        for (ULONG i = 0; i < s->Pl2N; ++i)
            d[2 + i] = s->Pl2[i];
        VbCmd(0x11001, s->Sid, 2 + s->Pl2N, d);
    }
}

/* The other decoders refuse the exact layout (video_decoder_utils.c:3195) and take rules: {stride multiple, largest
 * stride, lines multiple, alignment} for brightness and colour. The multiples are found from the Windows layout: the
 * smallest power of two that leads from the picture size to its stride and lines (Windows surfaces have a multiple of
 * 64 lines, Android's own rule is 32). */
static ULONG VbMul(ULONG v, ULONG want, ULONG m)
{
    while (m < 4096 && ((v + m - 1) & ~(m - 1)) < want)
        m <<= 1;
    return m;
}

static VOID VbRule(VBS *s, ULONG fmt, const ULONG *pl, ULONG n)
{
    ULONG w = s->W, d[12] = {1, 0x201002, pl[0], 2};
    if (n < 6)
        return;
    if (fmt == 0xC002)
        w = (w + 191) / 192 * 256;
    else if (fmt & 0x4000)
        w *= 2;
    for (ULONG k = 0; k < 2; ++k) {
        d[4 + k * 4] = VbMul(w, pl[2 + k * 2], 128);
        d[5 + k * 4] = 16384;
        d[6 + k * 4] = VbMul(k ? (s->H + 1) / 2 : s->H, pl[3 + k * 2], 16);
        d[7 + k * 4] = 256;
    }
    VbCmd(0x11001, s->Sid, 12, d);
}

static VOID VbRules(VBS *s)
{
    if (s->Codec == 0x4000)
        return;
    VbRule(s, s->Fmt, s->Plane, s->PlaneN);
    if (s->Two)
        VbRule(s, s->Fmt2, s->Pl2, s->Pl2N);
}

/* ---- H.264: Windows gives the picture parameters as a structure (DXVA_PicParams_H264, packet words 4..60) and the
 * scaling lists (words 69..124); the Android decoder wants the stream's own SPS and PPS, which Windows never hands
 * down. So they are written anew from the structure. The number of the PPS the slices refer to is not in the structure:
 * the same PPS is sent under every number. ---- */
typedef struct {
    PUCHAR B;
    ULONG N, Max, Z;
    ULONG Acc, Bits;
} VBB;

static VOID VbByte(VBB *b, ULONG v)
{
    if (b->N + 2 > b->Max)
        return;
    if (b->Z >= 2 && v <= 3) {
        b->B[b->N++] = 3;
        b->Z = 0;
    }
    b->B[b->N++] = (UCHAR)v;
    b->Z = v ? 0 : b->Z + 1;
}

static VOID VbU(VBB *b, ULONG n, ULONG v)
{
    while (n--) {
        b->Acc = b->Acc << 1 | (v >> n & 1);
        if (++b->Bits == 8) {
            VbByte(b, b->Acc & 255);
            b->Acc = b->Bits = 0;
        }
    }
}

static VOID VbUe(VBB *b, ULONG v)
{
    ULONG k = 0;
    if (v > 0x7FFFFFFE)
        v = 0x7FFFFFFE;
    ++v;
    while (k < 31 && v >> (k + 1))
        ++k;
    VbU(b, k, 0);
    VbU(b, k + 1, v);
}

static VOID VbSe(VBB *b, LONG v)
{
    VbUe(b, v > 0 ? 2 * (ULONG)v - 1 : 2 * (ULONG)-v);
}

static VOID VbNal(VBB *b, ULONG head)
{
    b->B[b->N++] = 0;
    b->B[b->N++] = 0;
    b->B[b->N++] = 0;
    b->B[b->N++] = 1;
    b->B[b->N++] = (UCHAR)head;
    b->Z = b->Acc = b->Bits = 0;
}

static VOID VbTrail(VBB *b)
{
    VbU(b, 1, 1);
    while (b->Bits)
        VbU(b, 1, 0);
}

static VOID VbList(VBB *b, const UCHAR *l, ULONG n)
{
    LONG last = 8;
    VbU(b, 1, 1);
    for (ULONG i = 0; i < n; ++i) {
        LONG d = (LONG)l[i] - last;
        if (d > 127)
            d -= 256;
        if (d < -128)
            d += 256;
        VbSe(b, d);
        last = l[i];
    }
}

static ULONG VbH264(VBS *s, const ULONG *p, PUCHAR out, ULONG max)
{
    VBB b = {out, 0, max};
    const UCHAR *c = (const UCHAR *)p, *q = (const UCHAR *)&p[69];
    ULONG f = p[5] >> 16, w = p[4] & 0xFFFF, h = p[4] >> 16, refs = p[5] >> 8 & 255, fmo = f >> 12 & 1,
          t8 = f >> 13 & 1;
    const UCHAR *g = &c[58 * 4];
    BOOLEAN flat = TRUE;
    /* g: log2_max_frame_num-4, poc type, log2_max_poc_lsb-4, delta_pic_order_always_zero, direct_8x8, cabac,
     * pic_order_present, slice groups-1, group type, deblocking control, redundant count */
    if (!(f & 1))
        s->Mbaff = f >> 1 & 1;
    for (ULONG i = 0; i < 224; ++i)
        if (q[i] != 16)
            flat = FALSE;
    VbNal(&b, 0x67);
    VbU(&b, 8, 100);
    VbU(&b, 8, 0);
    VbU(&b, 8, (w + 1) * (h + 1) > 36864 ? 60 : 51);
    VbUe(&b, 0);
    VbUe(&b, f >> 4 & 3);
    VbUe(&b, p[6] & 255);
    VbUe(&b, p[6] >> 8 & 255);
    VbU(&b, 1, 0);
    VbU(&b, 1, 0);
    VbUe(&b, g[0]);
    VbUe(&b, g[1]);
    if (g[1] == 0)
        VbUe(&b, g[2]);
    else if (g[1] == 1) {
        VbU(&b, 1, g[3]);
        VbSe(&b, 0);
        VbSe(&b, 0);
        VbUe(&b, 0);
    }
    VbUe(&b, refs);
    VbU(&b, 1, 1);
    VbUe(&b, w);
    VbUe(&b, fmo ? h : (h + 1) / 2 - 1);
    VbU(&b, 1, fmo);
    if (!fmo)
        VbU(&b, 1, s->Mbaff);
    VbU(&b, 1, fmo ? g[4] : 1);
    VbU(&b, 1, 0);
    VbU(&b, 1, 1);
    VbU(&b, 8, 0);
    VbU(&b, 1, 1);
    VbU(&b, 1, 1);
    VbUe(&b, 0);
    VbUe(&b, 0);
    VbUe(&b, 16);
    VbUe(&b, 16);
    VbUe(&b, refs);
    VbUe(&b, refs ? refs : 1); /* VUI: only the picture memory restriction */
    VbTrail(&b);
    for (ULONG id = 0; id < 32 && b.N + 1024 < max; ++id) {
        VbNal(&b, 0x68);
        VbUe(&b, id);
        VbUe(&b, 0);
        VbU(&b, 1, g[5]);
        VbU(&b, 1, g[6]);
        VbUe(&b, 0);
        VbUe(&b, c[47 * 4 + 1]);
        VbUe(&b, c[47 * 4 + 2]);
        VbU(&b, 1, f >> 8 & 1);
        VbU(&b, 2, f >> 9 & 3);
        VbSe(&b, (signed char)c[47 * 4]);
        VbSe(&b, (signed char)c[46 * 4]);
        VbSe(&b, (signed char)c[46 * 4 + 1]);
        VbU(&b, 1, g[9]);
        VbU(&b, 1, f >> 7 & 1);
        VbU(&b, 1, g[10]);
        VbU(&b, 1, t8);
        VbU(&b, 1, !flat);
        if (!flat) {
            for (ULONG i = 0; i < 6; ++i)
                VbList(&b, q + 16 * i, 16);
            if (t8)
                for (ULONG i = 0; i < 2; ++i)
                    VbList(&b, q + 96 + 64 * i, 64);
        }
        VbSe(&b, (signed char)c[46 * 4 + 2]);
        VbTrail(&b);
    }
    return b.N;
}

/* ---- H.265: the same with DXVA_PicParams_HEVC (packet words 4..61) and DXVA_Qmatrix_HEVC (from word 70, only when
 * word 3 is 1). The contents of the SPS's list of short-term reference sets are not handed down, only their number:
 * every entry gets the set of the present picture, which is right for the picture that refers to one. ---- */
static VOID VbNal5(VBB *b, ULONG type)
{
    VbNal(b, type << 1);
    VbByte(b, 1);
}

/* the smallest level that fits: the firmware derives the number of reference pictures it insists on from it (level 5.1
 * at 1080p: 18, level 4.1: 8) */
static ULONG VbLev5(ULONG ps, ULONG buf)
{
    static const struct {
        ULONG Ps, L;
    } v[] = {{122880, 60}, {245760, 63}, {552960, 90}, {983040, 93}, {2228224, 123}, {8912896, 153}, {35651584, 183}};

    for (ULONG i = 0; i < 7; ++i) {
        ULONG m = v[i].Ps, d;
        if (ps > m)
            continue;
        d = ps <= m / 4 ? 16 : ps <= m / 2 ? 12 : ps <= m / 4 * 3 ? 8 : 6;
        if (buf <= d)
            return v[i].L;
    }
    return 183;
}

static VOID VbLevel(VBB *b, ULONG main10, ULONG lev)
{
    VbU(b, 3, 0);
    VbU(b, 5, main10 ? 2 : 1);
    VbU(b, 32, main10 ? 0x20000000 : 0x60000000);
    VbU(b, 4, 9);
    VbU(b, 32, 0);
    VbU(b, 12, 0);
    VbU(b, 8, lev);
}

static VOID VbLists5(VBB *b, const UCHAR *q)
{
    static const USHORT at[4] = {0, 96, 480, 864};
    for (ULONG z = 0; z < 4; ++z)
        for (ULONG m = 0; m < (z == 3 ? 2u : 6u); ++m) {
            const UCHAR *l = q + at[z] + m * (z ? 64 : 16);
            LONG last = 8;
            VbU(b, 1, 1);
            if (z > 1) {
                last = q[992 + (z - 2) * 6 + m];
                VbSe(b, last - 8);
            }
            for (ULONG i = 0; i < (z ? 64u : 16u); ++i) {
                LONG d = (LONG)l[i] - last;
                if (d > 127)
                    d -= 256;
                if (d < -128)
                    d += 256;
                VbSe(b, d);
                last = l[i];
            }
        }
}

static VOID VbRps(VBB *b, const ULONG *p, ULONG idx)
{
    const UCHAR *l = (const UCHAR *)&p[35], *cur = (const UCHAR *)&p[54];
    LONG n[2][16], c[2] = {0, 0};
    ULONG used[2] = {0, 0};
    for (ULONG i = 0; i < 15; ++i) {
        if (l[i] == 0xFF || l[i] & 0x80)
            continue;
        LONG d = (LONG)p[39 + i] - (LONG)p[34];
        ULONG s = d > 0, u = 0, k;
        if (!d)
            continue;
        for (ULONG j = 0; j < 16; ++j)
            if (cur[j] == i)
                u = 1;
        for (k = (ULONG)c[s]; k && (s ? n[s][k - 1] > d : n[s][k - 1] < d); --k) {
            n[s][k] = n[s][k - 1];
            used[s] = (used[s] & ~(1u << k)) | (used[s] >> (k - 1) & 1) << k;
        }
        n[s][k] = d;
        used[s] = (used[s] & ~(1u << k)) | u << k;
        ++c[s];
    }
    /* A picture without references (the first one) says nothing about the sets. Phone encoders keep one set, "the
     * picture before", in the header: write that, so the header does not change at the second picture, which the
     * firmware does not take (everything after the first picture came out green). */
    if (!c[0] && !c[1]) {
        n[0][0] = -1;
        used[0] = 1;
        c[0] = 1;
    }
    if (idx)
        VbU(b, 1, 0);
    VbUe(b, (ULONG)c[0]);
    VbUe(b, (ULONG)c[1]);
    for (ULONG s = 0; s < 2; ++s) {
        LONG last = 0;
        for (LONG k = 0; k < c[s]; ++k) {
            VbUe(b, (ULONG)(s ? n[s][k] - last : last - n[s][k]) - 1);
            VbU(b, 1, used[s] >> k & 1);
            last = n[s][k];
        }
    }
}

static ULONG VbH265(const ULONG *p, const UCHAR *q, PUCHAR out, ULONG max)
{
    VBB b = {out, 0, max};
    const UCHAR *c = (const UCHAR *)&p[4];
    ULONG f = p[5] & 0xFFFF, t = p[10], g = p[11], m = 3 + c[8], buf = c[7], ten = (f >> 3 & 63) != 0,
          lev = VbLev5(((p[4] & 0xFFFF) << m) * ((p[4] >> 16) << m), buf + 1);
    const signed char *sc = (const signed char *)c;
    VbNal5(&b, 32);
    VbU(&b, 4, 0);
    VbU(&b, 2, 3);
    VbU(&b, 6, 0);
    VbU(&b, 3, 0);
    VbU(&b, 1, 1);
    VbU(&b, 16, 0xFFFF);
    VbLevel(&b, ten, lev);
    VbU(&b, 1, 1);
    VbUe(&b, buf);
    VbUe(&b, f >> 13 & 1 ? 0 : buf);
    VbUe(&b, 0);
    VbU(&b, 6, 0);
    VbUe(&b, 0);
    VbU(&b, 1, 0);
    VbU(&b, 1, 0);
    VbTrail(&b);
    VbNal5(&b, 33);
    VbU(&b, 4, 0);
    VbU(&b, 3, 0);
    VbU(&b, 1, 1);
    VbLevel(&b, ten, lev);
    VbUe(&b, 0);
    VbUe(&b, f & 3);
    if ((f & 3) == 3)
        VbU(&b, 1, f >> 2 & 1);
    VbUe(&b, (p[4] & 0xFFFF) << m);
    VbUe(&b, (p[4] >> 16) << m);
    VbU(&b, 1, 0);
    VbUe(&b, f >> 3 & 7);
    VbUe(&b, f >> 6 & 7);
    VbUe(&b, f >> 9 & 15);
    VbU(&b, 1, 1);
    VbUe(&b, buf);
    VbUe(&b, f >> 13 & 1 ? 0 : buf);
    VbUe(&b, 0);
    for (ULONG i = 8; i < 14; ++i)
        VbUe(&b, c[i]);
    VbU(&b, 1, t & 1);
    if (t & 1) {
        VbU(&b, 1, q != NULL);
        if (q)
            VbLists5(&b, q);
    }
    VbU(&b, 1, t >> 1 & 1);
    VbU(&b, 1, t >> 2 & 1);
    VbU(&b, 1, t >> 3 & 1);
    if (t >> 3 & 1) {
        VbU(&b, 4, t >> 4 & 15);
        VbU(&b, 4, t >> 8 & 15);
        VbUe(&b, t >> 12 & 3);
        VbUe(&b, t >> 14 & 3);
        VbU(&b, 1, t >> 16 & 1);
    }
    VbUe(&b, c[14]);
    for (ULONG i = 0; i < c[14] && i < 64; ++i)
        VbRps(&b, p, i);
    VbU(&b, 1, t >> 17 & 1);
    if (t >> 17 & 1) {
        VbUe(&b, c[15]);
        for (ULONG i = 0; i < c[15]; ++i) {
            VbU(&b, 4 + (f >> 9 & 15), 0);
            VbU(&b, 1, 0);
        }
    }
    VbU(&b, 1, t >> 18 & 1);
    VbU(&b, 1, t >> 19 & 1);
    VbU(&b, 1, 0);
    VbU(&b, 1, 0);
    VbTrail(&b);
    /* PPS: c[16], c[17] list lengths, c[18] first QP, c[32..33] colour QP offsets, c[34..35] tile grid, then column
     * widths, row heights and four bytes at c[116] */
    for (ULONG id = 0; id < 64 && b.N + 256 < max; ++id) {
        VbNal5(&b, 34);
        VbUe(&b, id);
        VbUe(&b, 0);
        VbU(&b, 1, t >> 20 & 1);
        VbU(&b, 1, t >> 21 & 1);
        VbU(&b, 3, t >> 22 & 7);
        VbU(&b, 1, t >> 25 & 1);
        VbU(&b, 1, t >> 26 & 1);
        VbUe(&b, c[16]);
        VbUe(&b, c[17]);
        VbSe(&b, sc[18]);
        VbU(&b, 1, g & 1);
        VbU(&b, 1, g >> 1 & 1);
        VbU(&b, 1, g >> 2 & 1);
        if (g >> 2 & 1)
            VbUe(&b, c[116]);
        VbSe(&b, sc[32]);
        VbSe(&b, sc[33]);
        VbU(&b, 1, g >> 3 & 1);
        VbU(&b, 1, g >> 4 & 1);
        VbU(&b, 1, g >> 5 & 1);
        VbU(&b, 1, g >> 6 & 1);
        VbU(&b, 1, g >> 7 & 1);
        VbU(&b, 1, g >> 8 & 1);
        if (g >> 7 & 1) {
            const USHORT *w = (const USHORT *)(c + 36);
            VbUe(&b, c[34]);
            VbUe(&b, c[35]);
            VbU(&b, 1, g >> 9 & 1);
            if (!(g >> 9 & 1)) {
                for (ULONG i = 0; i < c[34] && i < 19; ++i)
                    VbUe(&b, w[i]);
                for (ULONG i = 0; i < c[35] && i < 21; ++i)
                    VbUe(&b, w[19 + i]);
            }
            VbU(&b, 1, g >> 10 & 1);
        }
        VbU(&b, 1, g >> 11 & 1);
        {
            ULONG dc = (g >> 12 & 3) || sc[117] || sc[118];
            VbU(&b, 1, dc);
            if (dc) {
                VbU(&b, 1, g >> 12 & 1);
                VbU(&b, 1, g >> 13 & 1);
                if (!(g >> 13 & 1)) {
                    VbSe(&b, sc[117]);
                    VbSe(&b, sc[118]);
                }
            }
        }
        VbU(&b, 1, 0);
        VbU(&b, 1, g >> 14 & 1);
        VbUe(&b, c[119]);
        VbU(&b, 1, g >> 15 & 1);
        VbU(&b, 1, 0);
        VbTrail(&b);
    }
    return b.N;
}

static ULONG VbSize2(const VBS *s)
{
    return s->Fmt2 == s->Fmt ? s->DpbSize : s->Pl2[2] * s->Pl2[3] + s->Pl2[4] * s->Pl2[5];
}

/* Pictures the firmware still needs as references: it returns them with flag 0x200 and lets go of them later with event
 * 0x1000006. Handing one over while it is held stops the firmware (vbuffer.c:657). Windows does exactly that after a
 * jump in the video, when it starts with a picture without references: then the firmware has to forget everything first
 * (FLUSH). In normal play a held picture is no problem: the firmware lets go of it while it decodes the picture that
 * takes its place. */
static VOID VbHold(VBS *s, ULONG va, BOOLEAN on)
{
    for (ULONG i = 0; i < s->HoldN; ++i)
        if (s->Hold[i] == va) {
            if (!on)
                s->Hold[i] = s->Hold[--s->HoldN];
            return;
        }
    if (on && s->HoldN < 24)
        s->Hold[s->HoldN++] = va;
}

static BOOLEAN VbHeld(const VBS *s, ULONG va)
{
    for (ULONG i = 0; i < s->HoldN; ++i)
        if (s->Hold[i] == va)
            return TRUE;
    return FALSE;
}

/* ---- the Android session: set up at the first frame, when everything is known ---- */
static VOID VbStart(VBS *s)
{
    ULONG id = s->Sid;
    VbProp(id, 0x1001, 3, 1, s->W, s->H);      /* FRAME_SIZE input */
    VbProp(id, 0x201001, 3, 1, 16, 4);         /* BUFFER_COUNT_ACTUAL input */
    VbProp(id, 0x1203005, 1, 0x1000002, 0, 0); /* OUTPUT_ORDER decode */
    VbProp(id, 0x1003, 2, 2, s->Fmt, 0);       /* UNCOMPRESSED_FORMAT_SELECT output */
    if (s->Two) {
        VbProp(id, 0x1001, 3, 3, s->W, s->H);
        VbProp(id, 0x1003, 2, 3, s->Fmt2, 0);
    } /* 10 bit: packed compressed reference pictures (2) and a plain P010 picture for the program (3) */
    VbPlanes(s);
    VbRules(s);
    VbProp(id, 0x1003001, 2, 2, !s->Two, 0);
    VbProp(id, 0x1003001, 2, 3, s->Two, 0);                                 /* which output the program gets */
    VbProp(id, 0x201001, 3, 2, 32, s->Codec == 0x4000 || s->Two ? 10 : 20); /* BUFFER_COUNT_ACTUAL output */
    VbProp(id, 0x1015, 1, s->Mbaff > 1 ? 1 : 2, 0, 0);                      /* WORK_MODE two stages */
    VbProp(id, 0x1017, 1, s->Mbaff > 1 ? 1 : 4, 0, 0);                      /* WORK_ROUTE four pipes */
    if (s->Two) {
        VbProp(id, 0x201001, 3, 3, 32, 20);
        VbProp(id, 0x20100C, 2, 3, VbSize2(s), 0);
    }
    VbProp(id, 0x20100C, 2, 2, s->DpbSize, 0); /* BUFFER_SIZE_MINIMUM */
    {
        ULONG x = s->Codec != 0x4000 && s->Ib[0][1] > s->Ib[1][1];
        ULONG b7[2] = {s->Ib[1 - x][0], s->Ib[1 - x][1]}, b5[2] = {s->Ib[x][0], s->Ib[x][1]};
        s->SpN = 0;
        /* (type 7 holds motion vectors: 256 bytes per 16x16 block and picture, for the declared 10 pictures.) Two
         * outputs: the firmware keeps its own stock of reference pictures (at least 7 at 1080p) next to the program's
         * pictures, Windows' work buffers are several times larger than the Android decoder needs, so the stock comes
         * out of their unused ends. (Buffer type 8 does not exist in this decoder: error 0x1010.) */
        if (s->Two && s->Codec != 0x4000 && b5[1] >= 0x800000) {
            ULONG k7 = (((s->W + 15) / 16) * ((s->H + 15) / 16) * 256 * 10 + 0x400000 + s->W * s->H * 4 + 0xFFFF) &
                       ~0xFFFFu,
                  e5 = b5[0] + b5[1], z = (s->DpbSize + 0xFFFF) & ~0xFFFFu;
            b5[1] = 0x400000;
            for (ULONG o = b5[0] + 0x400000; o + z <= e5 && s->SpN < 10; o += z)
                s->Sp[s->SpN++] = o;
            if (b7[1] > k7) {
                ULONG e7 = b7[0] + b7[1];
                b7[1] = k7;
                for (ULONG o = b7[0] + k7; o + z <= e7 && s->SpN < 10; o += z)
                    s->Sp[s->SpN++] = o;
            }
        }
        VbIntBuf(id, 6, s->Ib[2]);
        VbIntBuf(id, 7, b7);
        VbIntBuf(id, 5, b5);
    } /* H.264: motion vectors belong to type 7, so it gets the larger one */
    VbCmd(0x211001, id, 0, NULL);
    s->St = VB_WAIT;
} /* load; the start follows when the firmware has answered, as Android does */

/* the firmware has started the session: pictures may follow */
static VOID VbGo(VBS *s)
{
    s->St = VB_RUN;
    for (ULONG i = 0; i < s->SpN; ++i) {
        ULONG o[8] = {0, 0, s->DpbSize, 0, 64 + i, s->Sp[i], 0, 0};
        VbCmd(0x211005, s->Sid, 8, o);
    }
}

static VOID VbArm(VOID)
{
    LARGE_INTEGER w;
    w.QuadPart = -600000;
    VB.Idle = 0;
    KeSetTimer(&VB.WT, w, &VB.WD);
}

static BOOLEAN VbReady(const VBS *s)
{
    return s->Fmt && s->DpbSize && s->Ib[0][0] && s->Ib[1][0] && s->Ib[2][0];
}

static VOID VbSay(ULONG sid, ULONG idx)
{
    ULONG *r = VB.R[VB.RHead++ % VB_RPL];
    r[0] = 0x14;
    r[1] = 0x121001;
    r[2] = sid;
    r[3] = 0;
    r[4] = idx;
}

/* Encoder ----------------------------------------------------------------------------------------------------------
 * Windows: open 10007 (domain 0x101), settings 11001 and work buffers 11002 with Android's own numbers, per picture
 * 111002 {time hi, lo, width, height, brightness, colour, 0, 0, output size, output, 0, number}; answer 121002 (read by
 * qcdxkm8280+0x7E168, then qcvidencum8280+0xF7C8): {error, picture type, bytes, output, 0, time hi, lo, 0, output, 0, 0,
 * number, 0, 0}. */
static VOID VbEncSay(const VBF *f, const ULONG *p) /* p = Android's "output filled", NULL = nothing came */
{
    ULONG *r = VB.R[VB.RHead++ % VB_RPL];
    RtlZeroMemory(r, 0x44);
    r[0] = 0x44;
    r[1] = 0x121002;
    r[2] = f->Sid;
    r[4] = p ? p[15] : 0;
    r[5] = p ? p[12] : 0;
    r[6] = f->P[12]; /* the output buffer: Qualcomm's encoder library finds its picture by this */
    r[8] = f->P[3];
    r[9] = f->P[4];
    r[10] = f->P[3]; /* the picture's time (100 ns units), high and low: the library takes the output sample's time from here */
    r[11] = f->P[4];
    r[14] = f->P[14];
    r[12] = f->P[7]; /* the input picture, which the library now takes back: its address, and a length that is not 0 */
    r[13] = (f->P[8] - f->P[7]) * 3 / 2;
    r[15] = f->P[12]; /* "the library may let this address go": without it the Media Foundation plugin keeps every
                          * input picture, and after its six no further one is asked for */
}

static VOID VbDone(VBF *f, BOOLEAN say)
{
    if (f->Done)
        return;
    f->Done = TRUE;
    if (say && f->Kind == VB_FRAME) {
        if (f->S->Enc)
            VbEncSay(f, NULL);
        else
            VbSay(f->Sid, f->Idx);
    }
}

/* the open/close entry of a session is finished */
static VOID VbMark(VBS *s, ULONG kind)
{
    for (ULONG i = VB.FTail; i != VB.FHead; ++i) {
        VBF *f = &VB.F[i % VB_FR];
        if (f->S == s && f->Kind == kind && f->Sent && !f->Done) {
            f->Done = TRUE;
            return;
        }
    }
}

/* Parameters come from programs, so nothing in them is trusted: a picture whose parameters are impossible, larger than
 * its surface or without memory is not given to the firmware, only reported as finished. */
static BOOLEAN VbSane(const VBS *s, const VBF *f)
{
    const UCHAR *c = (const UCHAR *)&f->P[4];
    ULONG l;
    if (f->W < 16 || f->H < 16 || f->W > 8192 || f->H > 8192 || !f->Out || !f->Bs || !f->BsLen || f->BsLen > f->BsMax ||
        s->PlaneN < 4 || f->W > s->Plane[2] || f->H > s->Plane[3] + 15)
        return FALSE;
    if (s->Two && !f->Out2 && !f->Hidden)
        return FALSE;
    if (s->Codec != 0x2000)
        return TRUE;
    l = 3 + c[8] + c[9];
    if (c[8] > 3 || l < 4 || l > 6 || c[10] > 3 || c[11] > 3 || 2 + c[10] + c[11] > 5 || 2 + c[10] >= 3 + c[8] ||
        c[12] > 4 || c[13] > 4 || c[7] > 15 || c[14] > 64 || c[15] > 32 || c[16] > 14 || c[17] > 14 || c[34] > 19 ||
        c[35] > 21)
        return FALSE;
    return ((*(const USHORT *)&c[4]) & 3) == 1;
} /* 4:2:0 */

/* hands over the surface(s) for a picture */
static VOID VbFeed(VBF *f)
{
    VBS *s = f->S;
    ULONG o[8] = {0, 0, s->DpbSize, 0, f->Idx, f->Out, 0, 0};
    BOOLEAN had = s->SpN >= 8;
    f->Fed = TRUE;
    if (f->Second)
        return;
    if (s->Two)
        for (ULONG k = 0; k < s->QN; ++k)
            if (s->Qd[k] == f->Out)
                had = TRUE; /* two outputs: the firmware keeps the reference pictures and reuses them itself, so each is
                               handed over once (its queue holds about 32), and none if there is a stock from VbStart */
    if (!had) {
        VbCmd(0x211005, s->Sid, 8, o);
        if (!s->Two)
            VbHold(s, f->Out, TRUE);
        if (s->Two && s->QN < 64)
            s->Qd[s->QN++] = f->Out;
    }
    if (s->Two && f->Out2) {
        o[0] = 1;
        o[2] = VbSize2(s);
        o[5] = f->Out2;
        VbCmd(0x211005, s->Sid, 8, o);
    }
}

static VOID VbEncStart(VBS *s)
{
    ULONG id = s->Sid;
    /* The input pictures are Windows surfaces: rows a multiple of 512 bytes (1280 wide lies 1536 apart), 32 rows.
     * The firmware obeys this only when it comes before every other setting (measured). */
    {
        ULONG f[4] = {1, 0x1003, 1, 2};
        ULONG d[12] = {1, 0x201002, 1, 2, 512, 16384, 32, 512, 512, 16384, 16, 256};
        VbCmd(0x11001, id, 4, f);
        VbCmd(0x11001, id, 12, d);
    }
    for (ULONG k = 0; k < VB.CfgN; k += VB.Cfg[k] / 4)
    {
        if (VB.Cfg[k + 1] == 0x11002)
            VB.Cfg[k + 6] = VB.Cfg[k + 4]; /* smallest size the firmware may count on: Android gives the size */
        if (VB.Cfg[k + 1] == 0x11001) /* rate control mode: Windows counts from 0x2000000, Android from 0x1000000 */
            for (ULONG j = 4; j + 1 < VB.Cfg[k] / 4; ++j)
                if (VB.Cfg[k + j] == 0x2005004 && (VB.Cfg[k + j + 1] & 0xFFFFFF00) == 0x2000000)
                    VB.Cfg[k + j + 1] = VB.Cfg[k + j + 1] == 0x2000001 ? 0x1000003 : VB.Cfg[k + j + 1] - 0x1000000;
        VbSend(VB.Cfg + k, 2);
    }
    VbProp(id, 0x201001, 3, 1, 8, 4); /* BUFFER_COUNT_ACTUAL input and output */
    VbProp(id, 0x201001, 3, 2, 8, 4);
    VbProp(id, 0x1015, 1, 2, 0, 0); /* WORK_MODE, WORK_ROUTE */
    VbProp(id, 0x1017, 1, 4, 0, 0);
    VbCmd(0x211001, id, 0, NULL);
    s->St = VB_WAIT;
    VB_NOTE("encoder session %u: %u words of settings sent", id, VB.CfgN);
}

static VOID VbEncFeed(VBF *f)
{
    ULONG y = f->P[7], size = (f->P[8] - y) * 3 / 2; /* one NV12 picture: brightness, then colour */
    ULONG o[8] = {0, 0, f->P[11], 0, f->Seq, f->P[12], 0, 0};
    ULONG e[13] = {0, f->P[3], f->P[4], 0, 0, 0, size, size, 0, f->Seq, y, 0, 0};
    VbCmd(0x211005, f->S->Sid, 8, o);
    VbCmd(0x211004, f->S->Sid, 13, e);
}

/* Everything that can move, moves. Called with the lock held. */
static VOID VbPump(VOID)
{
    ULONG fly = 0;
    BOOLEAN ping = FALSE;
    while (VB.FTail != VB.FHead && VB.F[VB.FTail % VB_FR].Done)
        ++VB.FTail;
    for (ULONG i = VB.FTail; i != VB.FHead; ++i) {
        VBF *f = &VB.F[i % VB_FR];
        if (f->Done)
            continue;
        if (f->Sent) {
            if (!fly && f->Kind == VB_FRAME && !f->Fed) {
                VbFeed(f);
                VbArm();
            }
            ++fly;
            continue;
        }
        VBS *s = f->S;
        /* 4K: the data of the next picture goes to the firmware early, so its first stage (reading the bits) runs
         * beside the second stage (making the picture) of the present one; needed for 60 pictures a second. Its surface
         * follows when the present one is finished: with two surfaces waiting the firmware chooses by itself which
         * picture goes where. */
        if (fly >= (s->W * s->H > 6000000 && !s->Two ? 2 : VB.MaxFly) ||
            fly && (f->Kind != VB_FRAME || f->Second || s->Codec == 2 && f->Hidden || VB.F[VB.FTail % VB_FR].S != s ||
                    VB.F[VB.FTail % VB_FR].Kind != VB_FRAME))
            break;
        if (s->St == VB_WAIT || s->Flush)
            break;
        if (f->Kind == VB_EOS) { /* every picture before it is answered: the plugin waits for this to end its drain */
            ULONG *e;
            if (fly)
                break;
            e = VB.R[VB.RHead++ % VB_RPL];
            e[0] = 0x14;
            e[1] = 0x121004;
            e[2] = f->Sid;
            e[3] = e[4] = 0;
            f->Done = TRUE;
            continue;
        }
        if (s->Enc && f->Kind == VB_FRAME) {
            /* P[5] x P[6] picture, P[7] brightness, P[8] colour. The firmware gets the address and 1.5 times the
             * distance of the two as the size: a distance outside one plain picture would let it read elsewhere. */
            ULONG w = f->P[5], h = f->P[6], uv = f->P[8] - f->P[7];
            BOOLEAN bad = !w || !h || w > 4096 || h > 4096 || f->P[8] <= f->P[7] || uv < w * h ||
                          uv > ((w + 511) & ~511u) * ((h + 511) & ~511u);
            if (VbPics < 24 || bad && VbPics < 64) {
                ++VbPics;
                VB_NOTE("encoder picture %s: %ux%u y=%x colour=+%x out=%x len=%x", bad ? "REFUSED" : "in", w, h,
                        f->P[7], uv, f->P[12], f->P[11]);
            }
            if (bad) {
                if (fly)
                    break;
                f->Sent = TRUE;
                VbDone(f, TRUE);
                continue;
            }
            if (s->St == VB_OPEN) {
                if (!fly) {
                    VbEncStart(s);
                    VbArm();
                }
                break;
            }
            VbEncFeed(f);
            f->Sent = f->Fed = TRUE;
            VbArm();
            ++fly;
            continue;
        }
        if (f->Kind == VB_FRAME && !VbSane(s, f)) {
            VbDone(f, TRUE);
            continue;
        }
        if (f->Kind == VB_FRAME && s->St == VB_RUN && f->Fresh && !f->Second &&
            (s->Dead > 1 || !s->Two && VbHeld(s, f->Out))) {
            ULONG all = 0x1000004;
            if (fly)
                break;
            s->Flush = 1;
            s->HdrN = 0;
            s->Dead = 0;
            VbCmd(0x211008, s->Sid, 1, &all);
            VbArm();
            break;
        }
        if (f->Kind == VB_FRAME && (s->Codec == 2 || s->Codec == 0x2000)) {
            if (!VbReady(s)) {
                f->Sent = TRUE;
                VbDone(f, TRUE);
                continue;
            }
            if (!s->Hdr)
                break; /* waits for VbWork */
            ULONG m = s->Codec == 2 ? VbH264(s, f->P, VB.HB, sizeof VB.HB)
                                    : VbH265(f->P, f->P[3] == 1 ? (const UCHAR *)&f->P[70] : NULL, VB.HB, sizeof VB.HB);
            if (s->St == VB_OPEN) {
                ULONG mb = s->Mbaff;
                if (fly)
                    break;
                s->W = f->W;
                s->H = f->H;
                if (s->Codec == 2 && !(f->P[5] >> 28 & 1))
                    s->Mbaff = 2;
                VbStart(s);
                s->Mbaff = mb;
                VbArm();
                break;
            }
            if (m != s->HdrN || RtlCompareMemory(VB.HB, s->Last, m) != m) {
                if (fly)
                    break;
                RtlCopyMemory(s->Last, VB.HB, m);
                s->HdrN = m;
                for (ULONG k = 0; k < m; ++k)
                    ((volatile UCHAR *)s->Hdr)[k] = VB.HB[k];
                __dsb(_ARM64_BARRIER_SY);
                {
                    ULONG e[12] = {0, 0, 0x80, 0, 0, 0, 0x2000, m, 0xFFFFFFF0, s->HdrVa, 0, 0};
                    VbCmd(0x211004, s->Sid, 12, e);
                }
            }
        }
        if (s->Dead > 1 && s->St == VB_RUN) {
            f->Sent = TRUE;
            VbDone(f, TRUE);
            continue;
        } /* no answer twice in a row: do not let Windows wait any more (it would reset the GPU after 2 s) */
        f->Sent = TRUE;
        if (f->Kind == VB_INIT) {
            ULONG c[2] = {s->Enc ? 1 : 2, s->Codec};
            VbCmd(0x10007, s->Sid, 2, c);
            ++fly;
            continue;
        }
        if (f->Kind == VB_CLOSE) {
            if (s->St == VB_RUN) {
                s->St = VB_STOP;
                VbCmd(0x211003, s->Sid, 0, NULL);
            } else {
                s->St = VB_END;
                VbCmd(0x10008, s->Sid, 0, NULL);
            }
            ++fly;
            continue;
        }
        if (s->St == VB_OPEN) {
            if (!VbReady(s)) {
                VbDone(f, TRUE);
                continue;
            }
            f->Sent = FALSE;
            s->W = f->W;
            s->H = f->H;
            VbStart(s);
            VbArm();
            break;
        }
        if (!fly)
            VbFeed(f);
        {
            ULONG64 ts = (ULONG64)s->Tag++ * 16667;
            ULONG e[12] = {(ULONG)(ts >> 32), (ULONG)ts, 0, 0, 0, 0, f->BsMax, f->BsLen, f->Seq, f->Bs, 0, 0};
            VbCmd(0x211004, s->Sid, 12, e);
        }
        VbArm();
        ++fly;
    }
    while (VB.FTail != VB.FHead && VB.F[VB.FTail % VB_FR].Done)
        ++VB.FTail;
    {
        ULONG low = VB.FTail; /* every frame before this number is finished */
        while (VB.HTail != VB.HHead && (LONG)(VB.H[VB.HTail % VB_HOLD].Need - low) <= 0 && VB.Fence) {
            PULONG h = VB.H[VB.HTail % VB_HOLD].P;
            if (h[1] == 0x110004)
                VB.Fence[1] = h[2];
            else {
                if (h[2] == 2)
                    VB.Fence[0] = h[3];
                __dmb(_ARM64_BARRIER_SY);
                VB.Fence[2] = h[6];
                ping = TRUE;
            }
            ++VB.HTail;
        }
    }
    if (ping)
        VbPing();
}

static VBF *VbNew(VBS *s, ULONG kind)
{
    VBF *f = &VB.F[VB.FHead % VB_FR];
    RtlZeroMemory(f, sizeof *f);
    f->Seq = VB.FHead++;
    f->S = s;
    f->Kind = kind;
    f->Sid = s->Sid;
    if (kind != VB_FRAME)
        VbArm(); /* the interrupt for this answer can get lost (first session after a start): fetch it from the timer,
                    or Windows resets the GPU after 2 s */
    return f;
}

/* the mapping of a closed session's header page is removed later, at PASSIVE_LEVEL */
static VOID VbForget(VBS *s)
{
    if (s->Hdr && VB.OldN < 16)
        VB.Old[VB.OldN++] = s->Hdr;
    s->Hdr = NULL;
}

/* ---- from the driver ---- */
static ULONG VbWrite(PULONG q, PULONG buf, PULONG p, PULONG kick)
{
    KIRQL i;
    ULONG r = 0, n = p[0] / 4;
    VBS *s;
    BOOLEAN mine = FALSE;
    InterlockedIncrement(&VB.In);
    KeAcquireSpinLock(&VB.L, &i);
    VB_REC(0, p);
    VB.Q = q;
    VB.Buf = buf;
    VB_SAY("driver sends", p);
#ifdef VB_FWLOG
    if (p[1] == 0x10005 && p[2] == 1 && p[3] == 1 && n == 6)
        p[4] = 0x3F; /* development: the firmware logs everything */
#endif
    if (p[1] == 0x10007 && p[3] == 0x101 && (p[4] == 2 || p[4] == 0x2000)) {
        for (ULONG k = 0; k < VB_SES; ++k)
            if (VB.S[k].St == VB_FREE) {
                s = &VB.S[k];
                RtlZeroMemory(s, sizeof *s);
                s->St = VB_OPEN;
                s->Sid = p[2];
                s->Codec = p[4];
                s->Enc = TRUE;
                VbNotes = VbPics = 0;
                VB_NOTE("encoder session %u opens", p[2]);
                VB.CfgN = 0;
                VbNew(s, VB_INIT);
                mine = TRUE;
                break;
            }
    } else if (p[1] >= 0x10008 && p[1] != 0x110003 && p[1] != 0x110004 && (s = VbFind(p[2], FALSE)) != NULL &&
               s->Enc) {
        mine = TRUE;
        if ((p[1] == 0x11001 || p[1] == 0x11002) && s->St == VB_OPEN) {
            if (VB.CfgN + n <= RTL_NUMBER_OF(VB.Cfg)) {
                RtlCopyMemory(VB.Cfg + VB.CfgN, p, n * 4);
                VB.CfgN += n;
            }
        } else if (p[1] == 0x111005) { /* flush: before the first picture Windows then sends all settings again */
            ULONG *e = VB.R[VB.RHead++ % VB_RPL];
            if (s->St == VB_OPEN)
                VB.CfgN = 0;
            e[0] = 0x14;
            e[1] = 0x121005;
            e[2] = p[2];
            e[3] = e[4] = 0;
        } else if (p[1] == 0x111004) { /* end of stream; Windows repeats it until answered */
            VbNew(s, VB_EOS);
        } else if (p[1] == 0x111002 && n >= 15) {
            VBF *f = VbNew(s, VB_FRAME);
            RtlCopyMemory(f->P, p, (n < 26 ? n : 26) * 4);
        } else if (p[1] == 0x10008) {
            VbNew(s, VB_CLOSE);
            s->Closing = 1;
        }
    } else if (p[1] == 0x10007 && p[3] == 0x102 && (p[4] == 0x4000 || p[4] == 2 || p[4] == 0x2000)) {
        for (ULONG k = 0; k < VB_SES; ++k)
            if (VB.S[k].St == VB_FREE) {
                s = &VB.S[k];
                RtlZeroMemory(s, sizeof *s);
                s->St = VB_OPEN;
                s->Sid = p[2];
                s->Codec = p[4];
                s->FieldIdx = 255;
                VbNew(s, VB_INIT);
                mine = TRUE;
                break;
            }
    } else if ((p[1] == 0x110003 && n == 9 || p[1] == 0x110004 && n == 5)) {
        VB.FVa = p[n - 2];
        if (VB.HHead - VB.HTail < VB_HOLD) {
            VB.H[VB.HHead % VB_HOLD].Need = VB.FHead;
            RtlCopyMemory(VB.H[VB.HHead % VB_HOLD].P, p, n * 4);
            ++VB.HHead;
            mine = TRUE;
        }
    } else if ((p[1] >> 16) != 0x11 && p[1] >= 0x10008 && p[1] != 0x10005 && p[1] != 0x10006 || p[1] == 0x111001)
        if ((s = VbFind(p[2], FALSE)) != NULL) {
            mine = TRUE;
            if (p[1] == 0x11001) {
                if (p[4] == 0x1003 && p[5] == 2)
                    s->Fmt = p[6];
                if (p[4] == 0x1003 && p[5] == 3)
                    s->Fmt2 = p[6];
                if (p[4] == 0x1003001 && p[5] == 3)
                    s->Two = p[6] & 1;
                if (p[4] == 0x1002 && p[5] == 3 && n - 5 <= 16) {
                    s->Pl2N = n - 5;
                    for (ULONG k = 0; k < s->Pl2N; ++k)
                        s->Pl2[k] = p[5 + k];
                }
                if (p[4] == 0x1002 && p[5] == 2 && n - 5 <= 16) {
                    s->PlaneN = n - 5;
                    for (ULONG k = 0; k < s->PlaneN; ++k)
                        s->Plane[k] = p[5 + k];
                }
            } else if (p[1] == 0x11002) {
                ULONG t = p[3];
                if (t == 2) {
                    s->DpbSize = p[4];
                    for (ULONG k = 0; k < 64 && 8 + k * 2 < n; ++k)
                        s->Dpb[k] = p[8 + k * 2];
                } else {
                    if (t == 0x2000102)
                        s->HdrVa = p[8];
                    ULONG j = t == 0x2000001 ? 0 : t == 4 ? 1 : t == 6 ? 2 : 3;
                    if (j < 3) {
                        s->Ib[j][0] = p[8];
                        s->Ib[j][1] = p[4];
                    }
                }
            } else if (p[1] == 0x111001 && s->Codec == 2 && n >= 125) {
                VBF *f = VbNew(s, VB_FRAME);
                RtlCopyMemory(f->P, p, 125 * 4);
                f->Idx = p[5] & 0x7F;
                f->W = ((p[4] & 0xFFFF) + 1) * 16;
                f->H = ((p[4] >> 16) + 1) * 16;
                f->Bs = p[64];
                f->BsMax = p[65];
                f->BsLen = p[66];
                f->Out2 = p[68];
                f->Out = s->Dpb[f->Idx & 63];
                f->Fresh = (p[8] & p[9] & p[10] & p[11]) == 0xFFFFFFFF;
                if (p[5] >> 16 & 1) {
                    if (s->FieldIdx == f->Idx) {
                        f->Second = TRUE;
                        s->FieldIdx = 255;
                    } else {
                        f->Hidden = TRUE;
                        s->FieldIdx = f->Idx;
                    }
                } else
                    s->FieldIdx = 255;
            } /* two fields: one picture, finished with the second */
            else if (p[1] == 0x111001 && s->Codec == 0x2000 && n >= 70) {
                VBF *f = VbNew(s, VB_FRAME);
                RtlCopyMemory(f->P, p, (n < 320 ? n : 320) * 4);
                if (n < 320)
                    f->P[3] = 0;
                {
                    ULONG m = 3 + ((const UCHAR *)&p[4])[8];
                    f->Idx = p[5] >> 16 & 0x7F;
                    f->W = (p[4] & 0xFFFF) << m;
                    f->H = (p[4] >> 16) << m;
                }
                f->Bs = p[65];
                f->BsMax = p[66];
                f->BsLen = p[67];
                f->Out2 = p[69];
                f->Fresh = (p[35] & p[36] & p[37] & (p[38] | 0xFF000000)) == 0xFFFFFFFF;
                f->Out = s->Dpb[f->Idx & 63];
            } else if (p[1] == 0x111001 && s->Codec == 0x4000 && n >= 78) {
                VBF *f = VbNew(s, VB_FRAME);
                f->Idx = p[3] & 0x7F;
                f->Hidden = !(p[3] >> 17 & 1);
                f->W = p[4];
                f->H = p[5];
                f->Bs = p[75];
                f->BsMax = p[76];
                f->BsLen = p[77];
                f->Out2 = n > 79 ? p[79] : 0;
                f->Fresh = (p[7] & p[8]) == 0xFFFFFFFF;
                f->Out = s->Dpb[f->Idx & 63];
            } else if (p[1] == 0x10008) {
                VbNew(s, VB_CLOSE);
                s->Closing = 1;
            }
        }
    if (p[1] == 0x10001) {
        VB.SysErr = 0; /* the driver has restarted the video block */
        for (ULONG k = 0; k < VB_SES; ++k) {
            VbForget(&VB.S[k]);
            VB.S[k].St = VB_FREE;
        }
        for (ULONG k = VB.FTail; k != VB.FHead; ++k)
            VB.F[k % VB_FR].Done = TRUE;
        VB.Pings = 0;
    } /* the firmware starts anew: nothing is under way any more */
    if (p[1] == 0x10001 && n == 3 && p[2] == 2) {
        ULONG c[3] = {12, 0x10001, 1};
        VbSend(c, 2);
        mine = TRUE;
    } /* SYS_INIT: Android command loop */
    if (!mine)
        r = VbSend(p, 0xFF);
    else {
        VbPump();
        VbPoke(p[2]);
    }
    {
        BOOLEAN w = VB.OldN || VB.FVa && !VB.Fence;
        for (ULONG k = 0; k < VB_SES; ++k)
            w |= VB.S[k].St != VB_FREE && !VB.S[k].Closing && VB.S[k].Codec != 0x4000 && VB.S[k].HdrVa && !VB.S[k].Hdr;
        if (w)
            VB_WAKE();
    }
    *kick = VB.Kick | (((volatile ULONG *)q)[8] == 1);
    VB.Kick = 0;
    KeReleaseSpinLock(&VB.L, i);
    InterlockedDecrement(&VB.In);
    return r;
}

/* ---- from the firmware: TRUE = the driver sees this packet ---- */
static BOOLEAN VbReply(PULONG p)
{
    VBS *s;
    VB_SAY("reply", p);
    if (p[1] == 0x21001 && p[2] == 0xFF)
        VB.SysErr = 1;
    if (p[1] == 0x2000A && VB.Pings) {
        --VB.Pings;
        return FALSE;
    }
    if ((p[1] >> 16) == 2 && p[1] < 0x20006 || !(s = VbFind(p[2], TRUE)))
        return TRUE;
    switch (p[1]) {
    case 0x20006:
        p[0] = 0x18;
        p[4] = p[5] = 0;
#ifdef VB_FWLOG
        if (s->Enc)
            VB.SfrWant = 1; /* looked up by the recorder's thread */
#endif
        VbMark(s, VB_INIT);
        return TRUE; /* session open: short form */
    case 0x20007:
        VbMark(s, VB_CLOSE);
        VbForget(s);
        s->St = VB_FREE;
        p[3] = 0;
        return TRUE; /* session closed */
    case 0x221001:
        if (s->St == VB_WAIT)
            VbCmd(0x211002, s->Sid, 0, NULL);
        return FALSE;
    case 0x221002:
        if (s->St == VB_WAIT)
            VbGo(s);
        return FALSE;
    case 0x221006:
        s->Flush = 0;
        s->HoldN = 0;
        if (s->SpN)
            VbGo(s);
        return FALSE; /* the stock of reference pictures came back too */
    case 0x221003:
        if (s->St == VB_STOP) {
            s->St = VB_REL;
            VbCmd(0x21100C, s->Sid, 0, NULL);
        }
        return FALSE;
    case 0x22100A:
        if (s->St == VB_REL) {
            s->St = VB_END;
            VbCmd(0x10008, s->Sid, 0, NULL);
            for (ULONG i = VB.FTail; i != VB.FHead; ++i)
                if (VB.F[i % VB_FR].S == s && VB.F[i % VB_FR].Kind == VB_FRAME && VB.F[i % VB_FR].Sent)
                    VbDone(&VB.F[i % VB_FR], TRUE);
        }
        return FALSE;
    case 0x21001:
        if (p[3] == 0x1000003) {
            VbPlanes(s);
            VbCmd(0x21100D, s->Sid, 0, NULL);
        } /* picture format found. The firmware has just replaced the layout by its own: send ours again (720p: 768
             lines instead of 736), then go on */
        else if (p[3] == 0x1000006) {
            if (p[0] > 28)
                VbHold(s, p[6], FALSE);
        } else {
            for (ULONG i = VB.FTail; i != VB.FHead; ++i)
                if (VB.F[i % VB_FR].S == s && VB.F[i % VB_FR].Kind == VB_FRAME && VB.F[i % VB_FR].Sent)
                    VbDone(&VB.F[i % VB_FR], TRUE);
        }
        return FALSE;
    case 0x221007:
        if (s->Enc)
            return FALSE; /* the input picture was read */
        for (ULONG i = VB.FTail; i != VB.FHead; ++i) {
            VBF *f = &VB.F[i % VB_FR];
            if (f->Seq == p[6] && f->S == s) {
                if (f->Hidden || p[3]) {
                    f->Eaten = TRUE;
                    LARGE_INTEGER t;
                    t.QuadPart = -150000;
                    KeSetTimer(&VB.T, t, &VB.D);
                }
            }
        }
        return FALSE;
    case 0x221008:
        s->Dead = 0;
        if (s->Enc) {
            for (ULONG i = VB.FTail; i != VB.FHead; ++i) {
                VBF *f = &VB.F[i % VB_FR];
                if (f->S == s && f->Sent && f->Kind == VB_FRAME && !f->Done && f->Seq == p[14]) {
#ifdef VB_FWLOG
                    if (f->P[14] == 1)
                        VB.Dump = f->P[7];
#endif
                    VbEncSay(f, p);
                    f->Done = TRUE;
                    break;
                }
            }
            return FALSE;
        }
        if (!s->Two && p[0] > 24 * 4)
            VbHold(s, p[23], (p[8] & 0x200) != 0);
        if (s->Two && p[3] != 1)
            return FALSE;
        {
            ULONG tag = p[19];
            BOOLEAN hit = FALSE;
            for (ULONG i = VB.FTail; i != VB.FHead; ++i) {
                VBF *f = &VB.F[i % VB_FR];
                if (f->S != s || !f->Sent || f->Kind != VB_FRAME || f->Done)
                    continue;
                if (f->Seq == tag) {
                    VbDone(f, TRUE);
                    hit = TRUE;
                    break;
                }
                if (f->Hidden)
                    VbDone(f, TRUE);
            }
            if (!hit)
                for (ULONG i = VB.FTail; i != VB.FHead; ++i) {
                    VBF *f = &VB.F[i % VB_FR];
                    if (f->S == s && f->Sent && f->Kind == VB_FRAME && !f->Done) {
                        VbDone(f, TRUE);
                        break;
                    }
                }
            return FALSE;
        }
    default: return FALSE;
    }
}
#ifdef VB_FWLOG
static VOID VbState(ULONG why);
#endif
static ULONG VbRead(PULONG q, PULONG buf, PULONG p, ULONG max, PULONG kick)
{
    KIRQL i;
    ULONG r;
    if ((q[2] & 0xFFFF) != 1) { /* debug queue */
#ifdef VB_FWLOG
        VB.Dq = q;
        VB.DqBuf = buf;
#endif
        r = VB.Rd(q, buf, p, max, kick);
#ifdef VB_FWLOG
        if (!r)
            VB_REC(4, p);
#endif
        return r;
    }
    InterlockedIncrement(&VB.In);
    KeAcquireSpinLock(&VB.L, &i);
    VB.Qm = q;
    VB.QmBuf = buf;
    for (;;) {
        if (VB.RTail != VB.RHead) {
            {
                ULONG *e = VB.R[VB.RTail++ % VB_RPL];
                RtlCopyMemory(p, e, e[0]);
            }
            VB_REC(3, p);
#ifdef VB_FWLOG
            if (p[1] == 0x121002)
                VB.Ctx = (PUCHAR)p - 0x3290;
#endif
            *kick = 0;
            r = 0;
            break;
        }
        if ((r = VB.Rd(q, buf, p, max, kick)) != 0) {
            q[8] = 1;
            __dmb(_ARM64_BARRIER_SY);
            if (((volatile ULONG *)q)[12] != ((volatile ULONG *)q)[13])
                continue;
            break;
        }
        VB_REC(1, p);
        if (VbReply(p))
            break;
        if (*kick)
            VB.Kick = 1;
    }
    if (VB.Q)
        VbPump();
    VbBell();
#ifdef VB_FWLOG
    VbState(1);
#endif
    KeReleaseSpinLock(&VB.L, i);
    InterlockedDecrement(&VB.In);
    return r;
}

/* Interrupts without a new fence number: the driver ignores them, so fetch the replies here. What the driver has to see
 * waits in R until the next fence wakes it. */
static VOID VbFetch(VOID)
{
    ULONG k = 0;
    PULONG q;
    BOOLEAN on = FALSE;
    for (ULONG i = 0; i < VB_SES; ++i)
        on |= VB.S[i].St != VB_FREE;
    if (!on || !(q = VB.Qm) || !VB.Q)
        return;
    for (;;) {
        if (VB.Rd(q, VB.QmBuf, VB.Tmp, 0x800, &k)) {
            q[8] = 1;
            __dmb(_ARM64_BARRIER_SY);
            if (((volatile ULONG *)q)[12] != ((volatile ULONG *)q)[13])
                continue;
            break;
        }
        ++VB.Got;
        VB_REC(1, VB.Tmp);
        if (k)
            VB.Kick = 1;
        if (VbReply(VB.Tmp) && VB.Tmp[0] <= 160)
            RtlCopyMemory(VB.R[VB.RHead++ % VB_RPL], VB.Tmp, VB.Tmp[0]);
    }
    VbPump();
    VbBell();
}

static VOID VbDrain(PKDPC d, PVOID c, PVOID a, PVOID b)
{
    UNREFERENCED_PARAMETER(d);
    UNREFERENCED_PARAMETER(c);
    UNREFERENCED_PARAMETER(a);
    UNREFERENCED_PARAMETER(b);
    KeAcquireSpinLockAtDpcLevel(&VB.L);
    VbFetch();
    KeReleaseSpinLockFromDpcLevel(&VB.L);
}

static VOID VbIsr(VOID)
{
    KeInsertQueueDpc(&VB.RD, NULL, NULL);
}

static VOID VbTimer(PKDPC d, PVOID c, PVOID a, PVOID b)
{
    UNREFERENCED_PARAMETER(d);
    UNREFERENCED_PARAMETER(c);
    UNREFERENCED_PARAMETER(a);
    UNREFERENCED_PARAMETER(b);
    KeAcquireSpinLockAtDpcLevel(&VB.L); /* a frame that is never shown has no FILL_BUFFER_DONE */
    ULONG sid = 0;
    for (ULONG i = VB.FTail; i != VB.FHead; ++i)
        if (VB.F[i % VB_FR].Eaten && !VB.F[i % VB_FR].Done) {
            sid = VB.F[i % VB_FR].Sid;
            VbDone(&VB.F[i % VB_FR], TRUE);
        }
    VbPump();
    if (sid)
        VbPoke(sid);
    VbBell();
    KeReleaseSpinLockFromDpcLevel(&VB.L);
}

/* Every 60 ms while something is under way: fetch replies whose interrupt got lost. Nothing for 0.5 s (damaged data, or
 * a picture whose references are missing): report the oldest frame as finished, so the program goes on. */
static VOID VbDog(PKDPC d, PVOID c, PVOID a, PVOID b)
{
    UNREFERENCED_PARAMETER(d);
    UNREFERENCED_PARAMETER(c);
    UNREFERENCED_PARAMETER(a);
    UNREFERENCED_PARAMETER(b);
    KeAcquireSpinLockAtDpcLevel(&VB.L);
    VBF *f;
    ULONG g = VB.Got, idle = VB.Idle + 1;
    VbFetch();
    if (VB.Got != g) {
        ++VB.Late;
        idle = 0;
        VbPoke(0);
        VbBell();
        VB_WAKE();
    }
    f = &VB.F[VB.FTail % VB_FR];
    if (VB.FTail != VB.FHead && idle >= 8) {
        BOOLEAN hit = TRUE;
        idle = 0;
        VB.Why[0] = f->Kind | f->Sent << 4 | f->Fed << 5 | f->Hidden << 6 | f->Eaten << 7 | f->Second << 8;
        VB.Why[1] = f->S->St | f->S->Flush << 4 | f->S->Dead << 8 | (f->S->Hdr != NULL) << 16;
        VB.Why[2] = f->S->Codec;
        VB.Why[3] = VB.FHead - VB.FTail;
        VB.Why[4] = VB.HHead - VB.HTail;
        VB.Why[5] = VB.Pings;
        if (!f->Sent && f->S->Flush) {
            f->S->Flush = 0;
            f->S->HoldN = 0;
        } else if (!f->Sent && f->S->St == VB_WAIT)
            VbGo(f->S); /* no answer to the flush or the start */
        else if (f->Sent && f->Kind == VB_FRAME && !f->Done) {
            VbDone(f, TRUE);
            ++f->S->Dead;
        } else if (f->Kind == VB_FRAME && !f->Done) {
            VbDone(f, TRUE);
        } else
            hit = FALSE; /* a picture that waits for anything else must not wait for ever either: Windows resets the GPU
                            after 2 s */
        if (hit) {
            ++VB.Lost;
            VbPump();
            VbPoke(0);
            VbBell();
            VB_WAKE();
        }
    }
    /* The last signal may be the one that got lost: repeat it (at most 5 times) until the firmware has answered. */
    if (VB.FTail == VB.FHead && VB.Pings && VB.Q) {
        if (idle >= 2 && VB.Again < 5) {
            ++VB.Again;
            idle = 0;
            VbPing();
            VbBell();
        }
    } else if (!VB.Pings)
        VB.Again = 0;
    if (VB.FTail != VB.FHead || VB.Pings && VB.Again < 5) {
        VbArm();
        VB.Idle = idle;
    }
    KeReleaseSpinLockFromDpcLevel(&VB.L);
}
#ifdef VB_FWLOG
static VOID VbState(ULONG why)
{
    ULONG p[17];
    BOOLEAN on = FALSE;
    for (ULONG k = 0; k < VB_SES; ++k)
        on |= VB.S[k].St != VB_FREE;
    static ULONG t[0x800];
    static ULONG seen;
    static ULONG told;
    if (why == 0 && VB.Ctx && MmIsAddressValid(VB.Ctx + 0xB * 0x30)) { /* the session's list of finished pictures */
        PUCHAR x = *(PUCHAR *)(VB.Ctx + 0xB * 0x30); /* session number 0 */
        static ULONG last[10];
        if (x && MmIsAddressValid(x + 0x12B0) && MmIsAddressValid(x + 0x12D4) && MmIsAddressValid(x + 0xD28)) {
            ULONG m[10] = {40, 0x57A82, (ULONG)((ULONG64)x >> 32), (ULONG)(ULONG64)x, *(PULONG)(x + 0x12B4),
                           *(PULONG)(x + 0x12B0), *(PULONG)(x + 0x12D0), *(PULONG)(x + 0x12D4), *(PULONG)(x + 0xD28),
                           on};
            if (RtlCompareMemory(m, last, sizeof m) != sizeof m) {
                RtlCopyMemory(last, m, sizeof m);
                VB_REC(3, m);
            }
        }
    }
    if (why == 0 && VB.Dump) { /* brightness and colour planes, 0x19E000 bytes at 1280x720 */
        ULONG va = VB.Dump;
        VB.Dump = 0;
        for (ULONG o = 0; o < 0x19E000; o += 0x1000) {
            ULONG64 pa = VbDva(va + o);
            t[0] = 0x1010;
            t[1] = 0x57A83;
            t[2] = o;
            t[3] = pa != 0;
            if (!pa || !VbPhys(pa, t + 4, 0x1000))
                t[3] = 0;
            VB_REC(3, t);
        }
    }
    if (why == 0 && VB.SfrWant && !VB.SysErr) {
        ULONG m[5] = {20, 0x57A81, VB_RR(VB.Reg, 0x5C), 0, 0};
        VB.SfrWant = 0;
        VB.SfrPa = m[2] ? VbDva(m[2]) : 0;
        m[3] = (ULONG)(VB.SfrPa >> 32);
        m[4] = (ULONG)VB.SfrPa;
        VB_REC(3, m);
    }
    if (why == 0 && VB.SysErr && !told && VB.SfrPa) { /* the firmware died: its own crash note */
        told = 1;
        RtlZeroMemory(t, 0x800);
        t[0] = 0x800;
        t[1] = 0x57A80;
        VbPhys(VB.SfrPa, t + 2, 0x780);
        VB_REC(4, t);
    }
    if (VB.Dq) {
        ULONG k = 0;
        for (ULONG i = 0; i < 64 && !VB.Rd(VB.Dq, VB.DqBuf, t, sizeof t / 4, &k); ++i)
            VB_REC(4, t);
    } else if (!seen++ && VB.Q) {
        ULONG m[6] = {24, 0x57A7F, (ULONG)((ULONG64)VB.Q >> 32), (ULONG)(ULONG64)VB.Q, (ULONG)(ULONG64)VB.Qm, (ULONG)(ULONG64)VB.Buf};
        VB_REC(3, m); /* the driver never read the log queue */
    }
    if (!on || VB.SysErr || !VB.Wrap || !VB.Qm || !VB.Q) /* a dead video block may be unpowered: no register access */
        return;
    p[0] = 68;
    p[1] = 0x57A7E;
    p[2] = why;
    p[3] = READ_REGISTER_ULONG((PULONG)(VB.Wrap + 0xC));
    p[4] = READ_REGISTER_ULONG((PULONG)(VB.Wrap + 0x10));
    p[5] = VB.Qm[8];
    p[6] = VB.Qm[9];
    p[7] = VB.Qm[12];
    p[8] = VB.Qm[13];
    p[9] = VB.Q[8];
    p[10] = VB.Q[9];
    p[11] = VB.Q[12];
    p[12] = VB.Q[13];
    p[13] = VB.FTail;
    p[14] = VB.FHead;
    p[15] = VB.HTail;
    p[16] = VB.HHead;
    VB_REC(3, p);
}
#endif
/* PASSIVE_LEVEL helper: maps the fence memory once and each session's header page, then lets what waited go. */
static PVOID VbMap(ULONG va, ULONG len)
{
    ULONG n = ((va & 0xFFF) + len + 0xFFF) >> 12;
    ULONG64 pa;
    PMDL m = IoAllocateMdl((PVOID)(ULONG_PTR)(va & 0xFFF), len, FALSE, FALSE, NULL);
    PVOID r;
    if (!m)
        return NULL;
    for (ULONG i = 0; i < n; ++i) {
        if (!(pa = VbDva((va & ~0xFFFu) + i * 0x1000))) {
            IoFreeMdl(m);
            return NULL;
        }
        MmGetMdlPfnArray(m)[i] = pa >> 12;
    }
    m->MdlFlags |= MDL_PAGES_LOCKED;
    r = MmMapLockedPagesSpecifyCache(m, KernelMode, MmNonCached, NULL, FALSE, NormalPagePriority | MdlMappingNoExecute);
    if (!r) {
        IoFreeMdl(m);
        return NULL;
    }
    for (ULONG k = 0; k < VB_SES + 4; ++k)
        if (!VB.Mp[k].V) {
            VB.Mp[k].V = r;
            VB.Mp[k].M = m;
            return r;
        }
    MmUnmapLockedPages(r, m);
    IoFreeMdl(m);
    return NULL;
}

static VOID VbUnmap(PVOID v)
{
    for (ULONG k = 0; k < VB_SES + 4; ++k)
        if (v && VB.Mp[k].V == v) {
            MmUnmapLockedPages(v, VB.Mp[k].M);
            IoFreeMdl(VB.Mp[k].M);
            VB.Mp[k].V = NULL;
            return;
        }
}

/* TRUE = something could not be mapped yet, try again soon */
static BOOLEAN VbWork(VOID)
{
    KIRQL i;
    BOOLEAN go = FALSE, more = FALSE;
    PVOID o;
    if (!VB.Bk)
        return FALSE;
    for (;;) {
        KeAcquireSpinLock(&VB.L, &i);
        o = VB.OldN ? VB.Old[--VB.OldN] : NULL;
        KeReleaseSpinLock(&VB.L, i);
        if (!o)
            break;
        VbUnmap(o);
    }
    if (VB.FVa && !VB.Fence) {
        PULONG f = VbMap(VB.FVa, 64);
        if (f) {
            KeAcquireSpinLock(&VB.L, &i);
            VB.Fence = f;
            KeReleaseSpinLock(&VB.L, i);
            go = TRUE;
        } else
            more = TRUE;
    }
    for (ULONG k = 0; k < VB_SES; ++k) {
        VBS *s = &VB.S[k];
        ULONG va = s->HdrVa;
        if (s->St == VB_FREE || s->Closing || s->Codec == 0x4000 || !va || s->Hdr)
            continue;
        PUCHAR h = VbMap(va, 0x1400);
        if (!h) {
            more = TRUE;
            continue;
        }
        KeAcquireSpinLock(&VB.L, &i);
        if (s->St != VB_FREE && s->HdrVa == va && !s->Hdr) {
            s->Hdr = h;
            h = NULL;
            go = TRUE;
        }
        KeReleaseSpinLock(&VB.L, i);
        VbUnmap(h);
    }
    if (go) {
        KeAcquireSpinLock(&VB.L, &i);
        if (VB.Q) {
            VbPump();
            VbBell();
        }
        KeReleaseSpinLock(&VB.L, i);
    }
    return more;
}

/* PASSIVE_LEVEL, when the GPU driver's image has been loaded (again), before it runs. Fails without any change if the
 * driver has no hooks. */
static NTSTATUS VbAttach(PUCHAR img)
{
    PHYSICAL_ADDRESS a;
    if (*(PULONG)(img + VB_WR_ORG) != 0xD503237F || *(PULONG)(img + VB_RD_ORG) != 0xD503237F ||
        *(PVOID *)(img + VB_WR_SLOT))
        return STATUS_REVISION_MISMATCH;
    if (!VB.Reg) {
        a.QuadPart = 0xAA00000 + 0xA0000;
        if (!(VB.Reg = MmMapIoSpaceEx(a, 0x1000, PAGE_READWRITE | PAGE_NOCACHE)))
            return STATUS_NO_MEMORY;
        a.QuadPart = 0xAAB0000;
        VB.Wrap = MmMapIoSpaceEx(a, 0x1000, PAGE_READWRITE | PAGE_NOCACHE);
        VbMapBank();
        KeInitializeSpinLock(&VB.L);
        KeInitializeTimer(&VB.T);
        KeInitializeDpc(&VB.D, VbTimer, NULL);
        KeInitializeDpc(&VB.RD, VbDrain, NULL);
        KeInitializeTimer(&VB.WT);
        KeInitializeDpc(&VB.WD, VbDog, NULL);
    } else {
        KIRQL q;
        PVOID f;
        KeCancelTimer(&VB.T);
        KeCancelTimer(&VB.WT);
        KeFlushQueuedDpcs();
        KeAcquireSpinLock(&VB.L, &q);
        for (ULONG k = 0; k < VB_SES; ++k) {
            VbForget(&VB.S[k]);
            VB.S[k].St = VB_FREE;
        }
        f = VB.Fence;
        VB.Fence = NULL;
        VB.FVa = 0;
        VB.FTail = VB.FHead;
        VB.HTail = VB.HHead;
        VB.RTail = VB.RHead;
        VB.Pings = VB.Kick = 0;
        VB.Q = VB.Qm = NULL;
        KeReleaseSpinLock(&VB.L, q);
        VbUnmap(f);
    }
    if (!VB.Bk)
        return STATUS_NO_MEMORY;
    VB.MaxFly = 1;
    VB.Img = img;
    VB.Wr = (VB_WR)(img + VB_WR_ORG);
    VB.Rd = (VB_RD)(img + VB_RD_ORG);
    InterlockedExchangePointer((PVOID *)(img + VB_IS_SLOT), (PVOID)VbIsr);
    InterlockedExchangePointer((PVOID *)(img + VB_RD_SLOT), (PVOID)VbRead);
    InterlockedExchangePointer((PVOID *)(img + VB_WR_SLOT), (PVOID)VbWrite);
    return STATUS_SUCCESS;
}

/* State of the video part when Windows resets the GPU: is the firmware running, did it take the commands, are replies
 * waiting */
static VOID VbTell(VOID)
{
    VBF *f = &VB.F[VB.FTail % VB_FR];
    if (!VB.Reg)
        return;
    VB_NOTE("video state: control %x status %x, wrapper %x/%x", VB_RR(VB.Reg, 0x48), VB_RR(VB.Reg, 0x4C),
            VB.Wrap ? VB_RR(VB.Wrap, 0) : 0, VB.Wrap ? VB_RR(VB.Wrap, 0xC) : 0);
    if (VB.Q)
        VB_NOTE("  commands: read %u written %u; replies: read %u written %u; pings %u", ((volatile ULONG *)VB.Q)[12],
                ((volatile ULONG *)VB.Q)[13], VB.Qm ? ((volatile ULONG *)VB.Qm)[12] : 0,
                VB.Qm ? ((volatile ULONG *)VB.Qm)[13] : 0, VB.Pings);
    VB_NOTE("  waiting: %u entries, first kind %u sent %u session state %u codec %x, lost %u late %u",
            VB.FHead - VB.FTail, f->Kind, f->Sent, f->S ? f->S->St : 99, f->S ? f->S->Codec : 0, VB.Lost, VB.Late);
    VbNotes = 0;
}
