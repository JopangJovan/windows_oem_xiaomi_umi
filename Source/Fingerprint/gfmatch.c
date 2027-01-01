/* gfmatch: persistent fingerprint match service for the Mi 10. Keeps the Goodix trusted app loaded and answers "match once" requests. */
#include <ntddk.h>
#include <ntstrsafe.h>

static HANDLE Log;
static int Has(const char *h, const char *n) { for (; *h; h++) { const char *a = h, *b = n; while (*a && *b && *a == *b) { a++; b++; } if (!*b) return 1; } return 0; }
static void Say(const char *fmt, ...)
{
    char s[256]; IO_STATUS_BLOCK io; va_list a;
    va_start(a, fmt); RtlStringCbVPrintfA(s, sizeof s, fmt, a); va_end(a);
    if (Log) ZwWriteFile(Log, NULL, NULL, NULL, &io, s, (ULONG)strlen(s), NULL, NULL);
}

static void Smc(ULONG64 r[7])
{
    register ULONG64 x0 __asm__("x0") = r[0], x1 __asm__("x1") = r[1], x2 __asm__("x2") = r[2], x3 __asm__("x3") = r[3],
        x4 __asm__("x4") = r[4], x5 __asm__("x5") = r[5], x6 __asm__("x6") = r[6];
    __asm__ volatile("smc #0" : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3), "+r"(x4), "+r"(x5), "+r"(x6) :
                     : "x7", "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17", "memory");
    r[0] = x0; r[1] = x1; r[2] = x2; r[3] = x3; r[4] = x4; r[5] = x5; r[6] = x6;
}

static void Clean(const void *p, SIZE_T n)
{
    for (const char *c = p; c < (const char *)p + n; c += 64)
        __asm__ volatile("dc civac, %0" :: "r"(c) : "memory");
    __asm__ volatile("dsb sy" ::: "memory");
}

/* Every return is on disk before TrustZone is entered again: the log survives a reset. The thread stays on one core. */
/* A paused (interrupted) call is resumed with exactly the registers TrustZone returned, x0 = 1 among them, as Linux does.
 * Sending the request again starts a second one and hangs the phone. Every return is on disk before going back in. */
static void Call(ULONG64 r[7], ULONG64 id, ULONG64 info, ULONG64 a, ULONG64 b, ULONG64 c)
{
    ULONG tries = 0;
    r[0] = id; r[1] = info; r[2] = a; r[3] = b; r[4] = c; r[5] = 0; r[6] = 0;
    do {
        Smc(r);
        if (tries < 8 || !(tries % 64))
            Say("    back %u: x0 0x%llx x1 0x%llx x6 0x%llx\r\n", tries, r[0], r[1], r[6]);
    } while (r[0] == 1 && ++tries < 100000);
}

/* Sensor pins of the Mi 10 (device tree): power GPIO 10, reset 24, interrupt 23. TLMM: north 0x0F900000, south 0x0F500000,
 * 0x1000 per pin; +0 config (bit 9 output enable, bits 2..5 function, 6..8 drive), +4 level (bit 0 in, bit 1 out). */
static volatile ULONG *Pin(ULONG pa)
{
    PHYSICAL_ADDRESS a; a.QuadPart = pa;
    return MmMapIoSpaceEx(a, 0x10, PAGE_READWRITE | PAGE_NOCACHE);
}
static void Wait(LONG ms) { LARGE_INTEGER t; t.QuadPart = -10000LL * ms; KeDelayExecutionThread(KernelMode, FALSE, &t); }
static void Drive(volatile ULONG *p, int high) { p[1] = high ? 2 : 0; p[0] = 0x2C0; KeMemoryBarrier(); }

#include "fsrv.h"
/* GP file service (listener 0x7000): requests name the file by path */
#define GP_SIZE 516096
static unsigned char *Gp;
/* Request: +0 command (0 read, 1 write, 2 remove), +4 path, +260 offset, +264 length, +268 truncate, +272 data.
 * Reply: +4 error, +8 bytes; read data at +12. As Android's libdrmfs. */
static void GpRequest(void)
{
    ULONG *w = (ULONG *)Gp;
    ULONG cmd = w[0], off = w[65], len = w[66], trunc = w[67], err = 0, done = 0;
    WCHAR path[160]; UNICODE_STRING u; OBJECT_ATTRIBUTES oa; IO_STATUS_BLOCK io; HANDLE h; LARGE_INTEGER at;
    static unsigned char tmp[0x80000];
    if (!StorePath(Gp + 4, path, 160)) err = 13;
    else {
        RtlInitUnicodeString(&u, path);
        InitializeObjectAttributes(&oa, &u, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
        at.QuadPart = off;
        if (cmd == 0) {
            NTSTATUS st = ZwCreateFile(&h, GENERIC_READ | SYNCHRONIZE, &oa, &io, NULL, 0, FILE_SHARE_READ, FILE_OPEN,
                                       FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0);
            if (!NT_SUCCESS(st)) err = 2;
            else {
                if (len > sizeof tmp) len = sizeof tmp;
                st = ZwReadFile(h, NULL, NULL, NULL, &io, tmp, len, &at, NULL);
                if (NT_SUCCESS(st)) { done = (ULONG)io.Information; RtlCopyMemory(Gp + 12, tmp, done); }
                else if (st != STATUS_END_OF_FILE) err = 5;
                ZwClose(h);
            }
        } else if (cmd == 1) {
            if (len > sizeof tmp || len > GP_SIZE - 272) err = 27;
            else {
                RtlCopyMemory(tmp, Gp + 272, len);
                NTSTATUS st = ZwCreateFile(&h, GENERIC_WRITE | SYNCHRONIZE, &oa, &io, NULL, FILE_ATTRIBUTE_NORMAL, 0,
                                           trunc ? FILE_OVERWRITE_IF : FILE_OPEN_IF,
                                           FILE_SYNCHRONOUS_IO_NONALERT | FILE_WRITE_THROUGH, NULL, 0);
                if (!NT_SUCCESS(st)) err = 2;
                else {
                    st = ZwWriteFile(h, NULL, NULL, NULL, &io, tmp, len, &at, NULL);
                    if (NT_SUCCESS(st)) done = (ULONG)io.Information; else err = 5;
                    ZwClose(h);
                }
            }
        } else if (cmd == 2) {
            if (!NT_SUCCESS(ZwDeleteFile(&oa))) err = 2;
        } else err = 38;
    }
    Say("  gp %u off %u len %u trunc %u -> err %u, %u\r\n", cmd, off, len, trunc, err, done);
    w[1] = err; w[2] = done;
}
static struct { ULONG id, size; unsigned char *buf; } Stub[] = {{0x2000, 0x6400, NULL}, {0x3000, 0x5000, NULL}};
static void Serve(ULONG64 q[7])
{
    for (int k = 0; k < 200 && q[0] == 0 && (ULONG)q[1] == 1; k++) {
        ULONG64 lid = q[3], status = 0xFFFFFFFF;
        if (lid == 0x7000 && Gp) {
            Clean(Gp, GP_SIZE);
            GpRequest();
            Clean(Gp, GP_SIZE);
            status = 0;
        } else if (lid == 10 && Fs) {
            Clean(Fs, 20480);
            FsRequest();
            Clean(Fs, 20480);
            status = 0;
        } else if ((lid == 0x2000 && Stub[0].buf) || (lid == 0x3000 && Stub[1].buf)) {
            int i = lid == 0x3000;
            const ULONG *w = (const ULONG *)Stub[i].buf;
            Clean(Stub[i].buf, Stub[i].size);
            Say("  service 0x%llx asked: %x %x %x %x (refused)\r\n", lid, w[0], w[1], w[2], w[3]);
        } else {
            Say("  asks for service 0x%llx: not available\r\n", lid);
        }
        Call(q, 0x72000203, 2, lid, status, 0);
    }
}

/* Keymaster: find the loaded app and fetch the auth-token HMAC key (command 517, type 2 = fingerprint).
 * The key stays in memory: only status words are logged. */
static unsigned char AuthKey[256];
static ULONG64 KmId;
#define QLOG_SIZE 0x8000
static unsigned char *Qlog;
static USHORT QlogAt;
static void QlogDump(const char *when)
{
    if (!Qlog) return;
    Clean(Qlog, QLOG_SIZE);
    USHORT at = *(volatile USHORT *)(Qlog + 2);
    Say("qsee log %s: wrap %u pos %u\r\n", when, *(volatile USHORT *)Qlog, at);
    char line[201]; ULONG n = 0;
    for (ULONG k = QlogAt; k != at; k = (k + 1) % (QLOG_SIZE - 4)) {
        char ch = (char)Qlog[4 + k];
        if (ch >= 32 && ch < 127) line[n++] = ch;
        if (n && (ch == '\n' || !ch || n == 200)) { line[n] = 0; Say("Q %s\r\n", line); n = 0; }
    }
    if (n) { line[n] = 0; Say("Q %s\r\n", line); }
    QlogAt = at;
}
/* One request to the keymaster app (it also serves gatekeeper). rsp gets 512 bytes. */
static int Km(const void *req, ULONG len, void *rsp)
{
    PHYSICAL_ADDRESS lo = {0}, hi, none = {0}; hi.QuadPart = 0xFFFFFFFFll;
    unsigned char *b = MmAllocateContiguousMemorySpecifyCache(PAGE_SIZE, lo, hi, none, MmCached);
    if (!b) return 0;
    ULONG64 pa = (ULONG64)MmGetPhysicalAddress(b).QuadPart;
    RtlZeroMemory(b, PAGE_SIZE);
    RtlCopyMemory(b + 256, req, len);
    ULONG64 *ext = (ULONG64 *)(b + 2048);
    ext[0] = pa + 1024; ext[1] = 512;
    Clean(b, PAGE_SIZE);
    ULONG64 q[7] = {0x70000001, 0x885, KmId, pa + 256, len, pa + 2048, 0};
    ULONG t = 0;
    do { Smc(q); } while (q[0] == 1 && ++t < 100000);
    Serve(q);
    Clean(b, PAGE_SIZE);
    RtlCopyMemory(rsp, b + 1024, 512);
    RtlSecureZeroMemory(b, PAGE_SIZE); Clean(b, PAGE_SIZE);
    MmFreeContiguousMemory(b);
    return q[0] == 0 && (ULONG)q[1] == 0;
}
/* Keymaster 4.1 gatekeeper messages: u32 command, then a CBOR map with numbered entries.
 * Reply: u32 status, u32 length, CBOR map. */
static unsigned char *CborHead(unsigned char *o, int major, ULONG64 v)
{
    if (v < 24) *o++ = (unsigned char)(major << 5 | v);
    else if (v < 256) { *o++ = (unsigned char)(major << 5 | 24); *o++ = (unsigned char)v; }
    else { *o++ = (unsigned char)(major << 5 | 27); for (int i = 56; i >= 0; i -= 8) *o++ = (unsigned char)(v >> i); }
    return o;
}
static unsigned char *CborBytes(unsigned char *o, ULONG key, const void *d, ULONG n)
{
    o = CborHead(CborHead(o, 0, key), 2, n);
    RtlCopyMemory(o, d, n);
    return o + n;
}
static int CborRead(const unsigned char **p, const unsigned char *end, int *major, ULONG64 *v)
{
    if (*p >= end) return 0;
    unsigned char c = *(*p)++, ai = c & 31;
    *major = c >> 5;
    if (ai < 24) { *v = ai; return 1; }
    if (ai > 27) return 0;
    int n = 1 << (ai - 24);
    if (end - *p < n) return 0;
    for (*v = 0; n; n--) *v = *v << 8 | *(*p)++;
    return 1;
}
/* Finds entry `key` in the reply's map: a number in *num, or a byte string in *d/*n. */
static int CborFind(const ULONG *rsp, ULONG key, ULONG64 *num, const unsigned char **d, ULONG *n)
{
    if (rsp[1] > 504) return 0;
    const unsigned char *p = (const unsigned char *)rsp + 8, *end = p + rsp[1];
    int major; ULONG64 count, k, v;
    if (!CborRead(&p, end, &major, &count) || major != 5) return 0;
    for (; count; count--) {
        if (!CborRead(&p, end, &major, &k) || major != 0 || !CborRead(&p, end, &major, &v)) return 0;
        if (major == 2 || major == 3) {
            if (v > (ULONG64)(end - p)) return 0;
            if (k == key && d) { *d = p; *n = (ULONG)v; return 1; }
            p += v;
        } else if (major == 0) {
            if (k == key && num) { *num = v; return 1; }
        } else return 0;
    }
    return 0;
}
/* A throwaway password registered under our own user number (90, not an Android user), then verified with the
 * fingerprint app's challenge so that gatekeeper signs the token. Nothing secret is logged. */
static int SignedToken(ULONG64 challenge, unsigned char token[69])
{
    static ULONG rsp[128];
    unsigned char req[256], pwd[32], handle[128], *o;
    ULONG *w = (ULONG *)req, hlen = 0, n = 0, seed = (ULONG)KeQueryPerformanceCounter(NULL).QuadPart;
    const unsigned char *d = NULL;
    for (int i = 0; i < 32; i++) pwd[i] = (unsigned char)RtlRandomEx(&seed);
    /* as Android's library on start: announce the caller's version (0x207), then read keymaster's */
    static const ULONG setv[6] = {0x207, 4, 5, 4, 5, 0};
    if (Km(setv, 24, rsp)) Say("set version: status %d\r\n", rsp[0]);
    w[0] = 512;
    ULONG newer = 0;
    if (Km(req, 4, rsp)) { Say("keymaster version: status %d, %u.%u\r\n", rsp[0], rsp[1], rsp[2]); newer = !rsp[0] && (rsp[1] > 4 || rsp[2]); }
    QlogDump("before");
    /* older format first; the newer one if that is refused */
    int sent = 0;
    for (int pass = 0; pass < 2 && !hlen; pass++) {
        int cbor = newer ? !pass : pass;
        RtlZeroMemory(req, sizeof req);
        if (!cbor) {
            w[0] = 4097; w[1] = 90; w[6] = 32; w[7] = 32;
            RtlCopyMemory(req + 32, pwd, 32);
            sent = Km(req, 64, rsp);
            Say("gatekeeper register (old format): sent %d, status %d, handle %u bytes\r\n", sent, rsp[0], rsp[2]);
            if (sent && !rsp[0] && rsp[2] && rsp[2] <= sizeof handle && rsp[1] <= 512 - rsp[2]) {
                hlen = rsp[2]; RtlCopyMemory(handle, (unsigned char *)rsp + rsp[1], hlen);
            }
        } else {
            w[0] = 0x21001;
            o = CborHead(req + 4, 5, 2);
            o = CborHead(CborHead(o, 0, 3), 0, 90);
            o = CborBytes(o, 8, pwd, 32);
            sent = Km(req, (ULONG)(o - req), rsp);
            int have = sent && !rsp[0] && CborFind(rsp, 6, NULL, &d, &n) && n && n <= sizeof handle;
            Say("gatekeeper register (new format): sent %d, status %d, handle %u bytes\r\n", sent, rsp[0], have ? n : 0);
            if (have) { hlen = n; RtlCopyMemory(handle, d, hlen); }
        }
    }
    QlogDump("after register");
    if (!hlen) return 0;
    RtlZeroMemory(req, sizeof req);
    w[0] = 0x21002;
    o = CborHead(req + 4, 5, 4);
    o = CborHead(CborHead(o, 0, 3), 0, 90);
    o = CborHead(CborHead(o, 0, 4), 0, challenge);
    o = CborBytes(o, 6, handle, hlen);
    o = CborBytes(o, 9, pwd, 32);
    sent = Km(req, (ULONG)(o - req), rsp);
    ULONG64 ver = 0, ch = 0, uid = 0, aid = 0, type = 0, when = 0;
    int ok = sent && !rsp[0] && CborFind(rsp, 11, &ver, NULL, NULL) && CborFind(rsp, 4, &ch, NULL, NULL) &&
             CborFind(rsp, 12, &uid, NULL, NULL) && CborFind(rsp, 13, &aid, NULL, NULL) && CborFind(rsp, 14, &type, NULL, NULL) &&
             CborFind(rsp, 15, &when, NULL, NULL) && CborFind(rsp, 16, NULL, &d, &n) && n == 32;
    Say("gatekeeper verify: sent %d, status %d, reply %u bytes, token %s\r\n", sent, rsp[0], rsp[1], ok ? "complete" : "none");
    RtlSecureZeroMemory(pwd, sizeof pwd); RtlSecureZeroMemory(req, sizeof req);
    if (!ok) return 0;
    token[0] = (unsigned char)ver;
    RtlCopyMemory(token + 1, &ch, 8); RtlCopyMemory(token + 9, &uid, 8); RtlCopyMemory(token + 17, &aid, 8);
    ULONG t32 = (ULONG)type;
    RtlCopyMemory(token + 25, &t32, 4); RtlCopyMemory(token + 29, &when, 8);
    RtlCopyMemory(token + 37, d, 32);
    RtlSecureZeroMemory(rsp, sizeof rsp);
    return 1;
}
static int FetchAuthKey(void)
{
    PHYSICAL_ADDRESS lo = {0}, hi, none = {0}; hi.QuadPart = 0xFFFFFFFFll;
    unsigned char *b = MmAllocateContiguousMemorySpecifyCache(PAGE_SIZE, lo, hi, none, MmCached);
    if (!b) return 0;
    ULONG64 pa = (ULONG64)MmGetPhysicalAddress(b).QuadPart, r[7], id = 0;
    static const char *const names[] = {"keymaster64", "keymaster"};
    for (int k = 0; k < 2 && !id; k++) {
        RtlZeroMemory(b, PAGE_SIZE);
        RtlStringCbCopyA((char *)b, 64, names[k]);
        Clean(b, PAGE_SIZE);
        Call(r, 0x72000103, 0x22, pa, 64, 0);
        Say("lookup %s: status 0x%llx result 0x%llx id %llu\r\n", names[k], r[0], r[1], r[3]);
        if (r[0] == 0 && (ULONG)r[1] == 0) id = r[3];
    }
    int ok = 0;
    KmId = id;
    if (id) {
        {   /* as Android at boot: version, own HMAC sharing parameters (526), then the shared key from them (527) */
            static ULONG rsp[128];
            static const ULONG setv[6] = {0x207, 4, 5, 4, 5, 0};
            ULONG get = 526, comp[19] = {527, 12, 1};
            if (Km(setv, 24, rsp)) Say("set version: status %d\r\n", rsp[0]);
            if (Km(&get, 4, rsp)) {
                Say("hmac parameters: status %d\r\n", rsp[0]);
                if (!rsp[0]) {
                    RtlCopyMemory(comp + 3, rsp + 1, 64);
                    if (Km(comp, 76, rsp)) Say("hmac agreement: status %d\r\n", rsp[0]);
                }
            }
        }
        ULONG *req = (ULONG *)(b + 256); ULONG64 *ext = (ULONG64 *)(b + 1024);
        RtlZeroMemory(b, PAGE_SIZE);
        req[0] = 517; req[1] = 2;
        ext[0] = pa + 512; ext[1] = 256;
        Clean(b, PAGE_SIZE);
        ULONG64 q[7] = {0x70000001, 0x885, id, pa + 256, 8, pa + 1024, 0};
        ULONG t = 0;
        do { Smc(q); } while (q[0] == 1 && ++t < 100000);
        Serve(q);
        Clean(b, PAGE_SIZE);
        const ULONG *rsp = (const ULONG *)(b + 512);
        ULONG any = 0; for (int i = 1; i < 64; i++) any |= rsp[i];
        Say("key request: status 0x%llx result 0x%llx, keymaster says %u, data %s\r\n", q[0], q[1], rsp[0], any ? "present" : "empty");
        if (q[0] == 0 && (ULONG)q[1] == 0 && rsp[0] == 0 && any) { RtlCopyMemory(AuthKey, rsp, 256); ok = 1; }
        RtlSecureZeroMemory(b, PAGE_SIZE); Clean(b, PAGE_SIZE);
    }
    MmFreeContiguousMemory(b);
    return ok;
}


/* ---------------- persistent service ---------------- */
#define IOCTL_GF_OPEN    CTL_CODE(FILE_DEVICE_UNKNOWN, 0x800, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_GF_ATTEMPT CTL_CODE(FILE_DEVICE_UNKNOWN, 0x801, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_GF_CLOSE   CTL_CODE(FILE_DEVICE_UNKNOWN, 0x802, METHOD_BUFFERED, FILE_ANY_ACCESS)
typedef struct { ULONG Status, Matched, FingerId, Quality, Flags, Reserved[3]; } GF_RESULT;

static struct {
    int Open; ULONG64 AppId; char *Buf, *M, *W;
    volatile ULONG *Pwr, *Rst; ULONG Was[4]; ULONG Seq;
} G;
static const ULONG MsgSize = 0x10000, Area = 0x400000;
static ULONG LastQuality;

/* One command to the fingerprint app. The reply stays in G.M. Returns 1 when TrustZone accepted it. */
static int SendCmd(ULONG grp, ULONG cmd, ULONG len)
{
    char *m = G.M; ULONG *msg = (ULONG *)m, *hdr = (ULONG *)(m + MsgSize);
    ULONG64 *ext = (ULONG64 *)(m + MsgSize + PAGE_SIZE);
    ULONG msgPa = (ULONG)MmGetPhysicalAddress(msg).QuadPart;
    ULONG64 hdrPa = (ULONG64)MmGetPhysicalAddress(hdr).QuadPart;
    RtlZeroMemory(m, MsgSize + 2 * PAGE_SIZE);
    msg[1] = grp; msg[2] = cmd;
    if (grp == 1000 && cmd == 10) { if (!FetchAuthKey()) return 0; RtlCopyMemory(m + 28, AuthKey, 256); RtlSecureZeroMemory(AuthKey, sizeof AuthKey); }
    if (grp == 1000 && cmd == 0) RtlCopyMemory(m + 32, "/data/vendor_de/0/fpdata", 25);
    if (grp == 1002 && cmd == 3) { msg[8] = 1; *(ULONG64 *)(m + 40) = 1; *(ULONG *)(m + 60) = 2; m[64] = 1; }   /* auth capture, highlight */
    if (grp == 1002 && cmd == 101) { ULONG *t = (ULONG *)m; t[8] = 1; t[9] = 0; t[11] = 539; t[12] = 1906; t[13] = 539; t[17] = 1906; t[25] = 98; t[26] = 200; t[27] = 200; t[28] = 0; }
    if (grp == 1001 && cmd == 2) { *(ULONG64 *)(m + 136) = 1; *(ULONG *)(m + 148) = 30; }   /* one sensor; temperature */
    if (grp == 1001 && cmd == 0) { RtlCopyMemory(m + 40, "01f60bb90c4e", 12); *(ULONG *)(m + 552) = 12; }
    hdr[0] = msgPa; hdr[1] = len; hdr[2] = ++G.Seq; hdr[6] = 20;
    hdr[8] = (ULONG)MmGetPhysicalAddress(G.W).QuadPart; hdr[9] = Area;
    ext[0] = hdrPa; ext[1] = 64;
    ULONG *tab = (ULONG *)(m + MsgSize + PAGE_SIZE + 128);
    tab[0] = 0x80000000u; tab[1] = MsgSize; tab[2] = 0x80000000u | 32; tab[3] = Area;
    ext[2] = (ULONG64)MmGetPhysicalAddress(tab).QuadPart; ext[3] = 32;
    Clean(m, MsgSize + 2 * PAGE_SIZE);
    ULONG64 q[7] = {0x70000006, 0x8887, G.AppId, hdrPa, 64, (ULONG64)MmGetPhysicalAddress(ext).QuadPart, 0};
    ULONG t = 0;
    do { Smc(q); } while (q[0] == 1 && ++t < 100000);
    Serve(q);
    if (grp == 1002 && cmd == 3) Wait(300);
    Clean(m, MsgSize + 2 * PAGE_SIZE);
    if (grp == 1001 && cmd == 2) {   /* image quality from the app's log */
        const unsigned char *log = (const unsigned char *)m + len;
        LastQuality = 0;
        for (ULONG k = 8; k < 0x7F00; k++)
            if (!memcmp(log + k, "img_quality=", 12)) { ULONG v = 0; for (const unsigned char *p = log + k + 12; *p >= '0' && *p <= '9'; p++) v = v * 10 + (*p - '0'); LastQuality = v; break; }
    }
    return q[0] == 0 && (ULONG)q[1] == 0;
}

static void GfClose(void)
{
    ULONG64 r[7];
    if (G.Open || G.AppId) {
        if (G.Rst) { G.Rst[1] = G.Was[3]; G.Rst[0] = G.Was[2]; }
        if (G.Pwr) { G.Pwr[1] = G.Was[1]; G.Pwr[0] = G.Was[0]; }
        if (G.AppId) Call(r, 0x72000102, 1, G.AppId, 0, 0);
    }
    for (int i = 0; i < 2; i++) if (Stub[i].buf) {
        Call(r, 0x72000202, 1, Stub[i].id, 0, 0);
        if (r[0] == 0 && (ULONG)r[1] == 0) MmFreeContiguousMemory(Stub[i].buf);
        Stub[i].buf = NULL;
    }
    if (Gp) { Call(r, 0x72000202, 1, 0x7000, 0, 0); if (r[0] == 0 && (ULONG)r[1] == 0) MmFreeContiguousMemory(Gp); Gp = NULL; }
    if (Fs) { Call(r, 0x72000202, 1, 10, 0, 0); if (r[0] == 0 && (ULONG)r[1] == 0) MmFreeContiguousMemory(Fs); Fs = NULL; }
    if (G.M) MmFreeContiguousMemory(G.M);
    if (G.W) MmFreeContiguousMemory(G.W);
    if (G.Buf) MmFreeContiguousMemory(G.Buf);
    RtlZeroMemory(&G, sizeof G);
    Say("closed\r\n");
    if (Log) { ZwClose(Log); Log = NULL; }
}

static NTSTATUS GfOpen(void)
{
    if (G.Open) return STATUS_SUCCESS;
    IO_STATUS_BLOCK io;
#ifdef GF_DEBUG /* off by default: the log holds lines from the fingerprint vendor's trusted app */
    UNICODE_STRING path = RTL_CONSTANT_STRING(L"\\SystemRoot\\Temp\\gfmatch.log");
    OBJECT_ATTRIBUTES oa;
    InitializeObjectAttributes(&oa, &path, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
    ZwCreateFile(&Log, GENERIC_WRITE | SYNCHRONIZE, &oa, &io, NULL, FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ,
                 FILE_OVERWRITE_IF, FILE_SYNCHRONOUS_IO_NONALERT | FILE_WRITE_THROUGH, NULL, 0);
#endif
    PHYSICAL_ADDRESS lo = {0}, hi, none = {0}; hi.QuadPart = 0xFFFFFFFFll;
    const ULONG mdt = 7464, img = 8817341;
    UNICODE_STRING fp = RTL_CONSTANT_STRING(L"\\??\\C:\\umi-haptics\\fp\\gfumi.img");
    OBJECT_ATTRIBUTES fo; HANDLE f;
    G.Buf = MmAllocateContiguousMemorySpecifyCache(img, lo, hi, none, MmCached);
    if (!G.Buf) { Say("no memory\r\n"); GfClose(); return STATUS_INSUFFICIENT_RESOURCES; }
    InitializeObjectAttributes(&fo, &fp, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
    NTSTATUS st = ZwCreateFile(&f, GENERIC_READ | SYNCHRONIZE, &fo, &io, NULL, 0, FILE_SHARE_READ, FILE_OPEN, FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0);
    if (!NT_SUCCESS(st)) { Say("open 0x%x\r\n", st); GfClose(); return st; }
    st = ZwReadFile(f, NULL, NULL, NULL, &io, G.Buf, img, NULL, NULL); ZwClose(f);
    if (!NT_SUCCESS(st) || io.Information != img) { Say("read 0x%x\r\n", st); GfClose(); return STATUS_UNSUCCESSFUL; }
    Clean(G.Buf, img);
    {   /* log buffer the app writes its lines into */
        unsigned char *q = MmAllocateContiguousMemorySpecifyCache(QLOG_SIZE, lo, hi, none, MmCached);
        if (q) { ULONG64 l[7]; RtlZeroMemory(q, QLOG_SIZE); Clean(q, QLOG_SIZE); Call(l, 0x72000106, 0x22, (ULONG64)MmGetPhysicalAddress(q).QuadPart, QLOG_SIZE, 0); if (l[0] == 0 && (ULONG)l[1] == 0) Qlog = q; else MmFreeContiguousMemory(q); }
    }
    ULONG64 r[7], reg2[7];
    Fs = MmAllocateContiguousMemorySpecifyCache(20480, lo, hi, none, MmCached);
    if (Fs) { RtlZeroMemory(Fs, 20480); Clean(Fs, 20480); Call(reg2, 0x72000201, 0x83, 10, (ULONG64)MmGetPhysicalAddress(Fs).QuadPart, 20480); }
    Gp = MmAllocateContiguousMemorySpecifyCache(GP_SIZE, lo, hi, none, MmCached);
    if (Gp) { RtlZeroMemory(Gp, GP_SIZE); Clean(Gp, GP_SIZE); Call(reg2, 0x72000201, 0x83, 0x7000, (ULONG64)MmGetPhysicalAddress(Gp).QuadPart, GP_SIZE); }
    for (int i = 0; i < 2; i++) {
        Stub[i].buf = MmAllocateContiguousMemorySpecifyCache(Stub[i].size, lo, hi, none, MmCached);
        if (!Stub[i].buf) continue;
        RtlZeroMemory(Stub[i].buf, Stub[i].size); Clean(Stub[i].buf, Stub[i].size);
        Call(reg2, 0x72000201, 0x83, Stub[i].id, (ULONG64)MmGetPhysicalAddress(Stub[i].buf).QuadPart, Stub[i].size);
        if (reg2[0] || (ULONG)reg2[1]) { MmFreeContiguousMemory(Stub[i].buf); Stub[i].buf = NULL; }
    }
    Call(r, 0x72000101, 3, mdt, img, (ULONG64)MmGetPhysicalAddress(G.Buf).QuadPart);
    Serve(r);
    if (!(r[0] == 0 && (ULONG)r[1] == 0)) { Say("app start failed 0x%llx 0x%llx\r\n", r[0], r[1]); GfClose(); return STATUS_UNSUCCESSFUL; }
    G.AppId = r[3];
    G.M = MmAllocateContiguousMemorySpecifyCache(MsgSize + 2 * PAGE_SIZE, lo, hi, none, MmCached);
    G.W = MmAllocateContiguousMemorySpecifyCache(Area, lo, hi, none, MmCached);
    if (!G.M || !G.W) { Say("no buffers\r\n"); GfClose(); return STATUS_INSUFFICIENT_RESOURCES; }
    RtlZeroMemory(G.W, Area); Clean(G.W, Area);
    G.Pwr = Pin(0x0F90A000); G.Rst = Pin(0x0F518000);
    G.Was[0] = G.Pwr[0]; G.Was[1] = G.Pwr[1]; G.Was[2] = G.Rst[0]; G.Was[3] = G.Rst[1];
    Drive(G.Rst, 0); Drive(G.Pwr, 1); Wait(10); Drive(G.Rst, 1); Wait(120);
    static const ULONG pre[][3] = {{1002,0,28},{1002,1,44},{1002,9,32},{1002,2,84},{1001,0,556},{1000,13,28},{1000,10,284},{1000,0,288},{1000,1,40}};
    for (int i = 0; i < 9; i++) if (!SendCmd(pre[i][0], pre[i][1], pre[i][2])) { Say("start-up step %d failed\r\n", i); GfClose(); return STATUS_UNSUCCESSFUL; }
    G.Open = 1;
    Say("open\r\n");
    return STATUS_SUCCESS;
}

/* One capture and match attempt (the sequence Android's HAL uses). */
static void GfAttempt(GF_RESULT *out)
{
    static const ULONG cyc[][3] = {{1002,8,28},{1002,9,32},{1000,1,40},{1002,5,32},{1001,15,48},{1002,3,72},{1002,101,120},{1001,2,176}};
    RtlZeroMemory(out, sizeof *out);
    for (int i = 0; i < 8; i++) if (!SendCmd(cyc[i][0], cyc[i][1], cyc[i][2])) { out->Status = 1 + i; return; }
    const ULONG *msg = (const ULONG *)G.M;
    out->Quality = LastQuality;
    out->Matched = msg[10] == 1;
    out->FingerId = out->Matched ? msg[12] : 0;
}


static void IoLog(const char *fmt, ULONG a, ULONG b, ULONG c)
{
#ifndef GF_DEBUG
    UNREFERENCED_PARAMETER(fmt); UNREFERENCED_PARAMETER(a); UNREFERENCED_PARAMETER(b); UNREFERENCED_PARAMETER(c);
    return;
#endif
    UNICODE_STRING path = RTL_CONSTANT_STRING(L"\\SystemRoot\\Temp\\gfio.log");
    OBJECT_ATTRIBUTES oa; IO_STATUS_BLOCK io; HANDLE h; char s[128];
    InitializeObjectAttributes(&oa, &path, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
    if (!NT_SUCCESS(ZwCreateFile(&h, FILE_APPEND_DATA | SYNCHRONIZE, &oa, &io, NULL, FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_OPEN_IF, FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0))) return;
    RtlStringCbPrintfA(s, sizeof s, fmt, a, b, c);
    ZwWriteFile(h, NULL, NULL, NULL, &io, s, (ULONG)strlen(s), NULL, NULL);
    ZwClose(h);
}
/* The standard requests of a Windows biometric reader. Layouts: winbio_ioctl.h (all fields are 32 bit). */
static NTSTATUS WinBioRequest(ULONG code, unsigned char *out, ULONG len, ULONG_PTR *info)
{
    ULONG *w = (ULONG *)out, need = code == 0x440004 ? 1580 : code == 0x440010 ? 20 : 8;
    if (code != 0x440004 && code != 0x440008 && code != 0x440010) return STATUS_INVALID_DEVICE_REQUEST;
    if (len < sizeof(ULONG)) return STATUS_BUFFER_TOO_SMALL;
    if (len < need) { w[0] = need; *info = sizeof(ULONG); return STATUS_SUCCESS; }
    RtlZeroMemory(out, need);
    w[0] = need; w[1] = 0;                       /* PayloadSize, WinBioHresult */
    if (code == 0x440004) {
        w[2] = 1; w[3] = 0;                      /* WinBio version 1.0 */
        w[4] = 8; w[5] = 2; w[6] = 1;            /* fingerprint, touch sensor, capability: sensor */
        RtlStringCbCopyW((PWSTR)(out + 28), 512, L"Goodix");
        RtlStringCbCopyW((PWSTR)(out + 540), 512, L"Mi 10 optical fingerprint");
        RtlStringCbCopyW((PWSTR)(out + 1052), 512, L"0");
        w[1564 / 4] = 1; w[1568 / 4] = 0;        /* firmware version */
        w[1572 / 4] = 1;                         /* one format: owner 0x001B, type 0x0401 */
        *(USHORT *)(out + 1576) = 0x001B; *(USHORT *)(out + 1578) = 0x0401;
    }
    if (code == 0x440010) w[2] = 3;              /* sensor ready */
    *info = need;
    return STATUS_SUCCESS;
}
static PDEVICE_OBJECT Dev;
static KMUTEX Lock;
static NTSTATUS Dispatch(PDEVICE_OBJECT d, PIRP irp)
{
    UNREFERENCED_PARAMETER(d);
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(irp);
    NTSTATUS st = STATUS_SUCCESS; ULONG_PTR info = 0;
    IoLog("major %u ioctl 0x%x out %u\r\n", sp->MajorFunction, sp->MajorFunction == IRP_MJ_DEVICE_CONTROL ? sp->Parameters.DeviceIoControl.IoControlCode : 0, sp->MajorFunction == IRP_MJ_DEVICE_CONTROL ? sp->Parameters.DeviceIoControl.OutputBufferLength : 0);
    if (sp->MajorFunction == IRP_MJ_DEVICE_CONTROL) {
        ULONG code = sp->Parameters.DeviceIoControl.IoControlCode;
        KeWaitForSingleObject(&Lock, Executive, KernelMode, FALSE, NULL);
        switch (code) {
        case IOCTL_GF_OPEN: st = GfOpen(); break;
        case IOCTL_GF_ATTEMPT:
            if (sp->Parameters.DeviceIoControl.OutputBufferLength < sizeof(GF_RESULT)) { st = STATUS_BUFFER_TOO_SMALL; break; }
            st = GfOpen();
            if (NT_SUCCESS(st)) { GfAttempt((GF_RESULT *)irp->AssociatedIrp.SystemBuffer); info = sizeof(GF_RESULT); }
            break;
        case IOCTL_GF_CLOSE: GfClose(); break;
        default: st = WinBioRequest(code, irp->AssociatedIrp.SystemBuffer, sp->Parameters.DeviceIoControl.OutputBufferLength, &info);
        }
        KeReleaseMutex(&Lock, FALSE);
    }
    irp->IoStatus.Status = st; irp->IoStatus.Information = info;
    IoCompleteRequest(irp, IO_NO_INCREMENT);
    return st;
}
static VOID Unload(PDRIVER_OBJECT drv)
{
    UNREFERENCED_PARAMETER(drv);
    UNICODE_STRING link = RTL_CONSTANT_STRING(L"\\DosDevices\\GfMatch");
    KeWaitForSingleObject(&Lock, Executive, KernelMode, FALSE, NULL); GfClose(); KeReleaseMutex(&Lock, FALSE);
    IoDeleteSymbolicLink(&link);
    if (Dev) IoDeleteDevice(Dev);
}

/* ---------------- PnP: exposes the biometric reader interface so Windows Biometric Framework finds the sensor ---------------- */
static const GUID GfBioReader = {0xe2b5183a, 0x99ea, 0x4cc3, {0xad, 0x6b, 0x80, 0xca, 0x8d, 0x71, 0x5b, 0x80}};
typedef struct { PDEVICE_OBJECT Lower; UNICODE_STRING Link; KEVENT Started; } GF_EXT;
static NTSTATUS Forward(PDEVICE_OBJECT d, PIRP irp)
{
    GF_EXT *x = d->DeviceExtension;
    IoSkipCurrentIrpStackLocation(irp);
    return IoCallDriver(x->Lower, irp);
}
static NTSTATUS PowerDispatch(PDEVICE_OBJECT d, PIRP irp)
{
    GF_EXT *x = d->DeviceExtension;
    IoSkipCurrentIrpStackLocation(irp);
    return PoCallDriver(x->Lower, irp);
}
static NTSTATUS StartDone(PDEVICE_OBJECT d, PIRP irp, PVOID ctx)
{
    UNREFERENCED_PARAMETER(d);
    if (irp->PendingReturned) KeSetEvent((PKEVENT)ctx, IO_NO_INCREMENT, FALSE);
    return STATUS_MORE_PROCESSING_REQUIRED;
}
static NTSTATUS PnpDispatch(PDEVICE_OBJECT d, PIRP irp)
{
    GF_EXT *x = d->DeviceExtension;
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(irp);
    NTSTATUS st;
    switch (sp->MinorFunction) {
    case IRP_MN_START_DEVICE:
        KeInitializeEvent(&x->Started, NotificationEvent, FALSE);
        IoCopyCurrentIrpStackLocationToNext(irp);
        IoSetCompletionRoutine(irp, StartDone, &x->Started, TRUE, TRUE, TRUE);
        st = IoCallDriver(x->Lower, irp);
        if (st == STATUS_PENDING) { KeWaitForSingleObject(&x->Started, Executive, KernelMode, FALSE, NULL); st = irp->IoStatus.Status; }
        if (NT_SUCCESS(st)) IoSetDeviceInterfaceState(&x->Link, TRUE);
        irp->IoStatus.Status = st; IoCompleteRequest(irp, IO_NO_INCREMENT);
        return st;
    case IRP_MN_REMOVE_DEVICE:
        IoSetDeviceInterfaceState(&x->Link, FALSE);
        RtlFreeUnicodeString(&x->Link);
        IoSkipCurrentIrpStackLocation(irp);
        st = IoCallDriver(x->Lower, irp);
        IoDetachDevice(x->Lower);
        IoDeleteDevice(d);
        return st;
    default:
        return Forward(d, irp);
    }
}
static NTSTATUS AddDevice(PDRIVER_OBJECT drv, PDEVICE_OBJECT pdo)
{
    PDEVICE_OBJECT fdo; GF_EXT *x;
    NTSTATUS st = IoCreateDevice(drv, sizeof(GF_EXT), NULL, FILE_DEVICE_BIOMETRIC, FILE_DEVICE_SECURE_OPEN, FALSE, &fdo);
    if (!NT_SUCCESS(st)) return st;
    x = fdo->DeviceExtension; RtlZeroMemory(x, sizeof *x);
    x->Lower = IoAttachDeviceToDeviceStack(fdo, pdo);
    if (!x->Lower) { IoDeleteDevice(fdo); return STATUS_UNSUCCESSFUL; }
    st = IoRegisterDeviceInterface(pdo, &GfBioReader, NULL, &x->Link);
    if (!NT_SUCCESS(st)) { IoDetachDevice(x->Lower); IoDeleteDevice(fdo); return st; }
    fdo->Flags |= DO_BUFFERED_IO | DO_POWER_PAGABLE;
    fdo->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}
NTSTATUS DriverEntry(PDRIVER_OBJECT drv, PUNICODE_STRING reg)
{
    UNREFERENCED_PARAMETER(reg);
    UNICODE_STRING name = RTL_CONSTANT_STRING(L"\\Device\\GfMatch"), link = RTL_CONSTANT_STRING(L"\\DosDevices\\GfMatch");
    KeInitializeMutex(&Lock, 0);
    NTSTATUS st = IoCreateDevice(drv, 0, &name, FILE_DEVICE_UNKNOWN, FILE_DEVICE_SECURE_OPEN, FALSE, &Dev);
    if (!NT_SUCCESS(st)) return st;
    st = IoCreateSymbolicLink(&link, &name);
    if (!NT_SUCCESS(st)) { IoDeleteDevice(Dev); return st; }
    drv->MajorFunction[IRP_MJ_CREATE] = drv->MajorFunction[IRP_MJ_CLOSE] = drv->MajorFunction[IRP_MJ_DEVICE_CONTROL] = Dispatch;
    drv->DriverUnload = Unload;
    drv->DriverExtension->AddDevice = AddDevice;
    drv->MajorFunction[IRP_MJ_PNP] = PnpDispatch;
    drv->MajorFunction[IRP_MJ_POWER] = PowerDispatch;
    Dev->Flags &= ~DO_DEVICE_INITIALIZING;
    return STATUS_SUCCESS;
}
