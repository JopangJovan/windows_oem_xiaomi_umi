/* File service for the modem: TFTP over the IPC router, service 4096, as Android's tftp_server offers it. The modem has
   no storage of its own; it loads its radio card module and settings from /readonly/... and keeps small files in
   /readwrite/... Everything runs in the worker thread with Lock held. File names are logged, contents never. */
#define FS_ROOT  L"\\SystemRoot\\System32\\drivers\\DriverData\\Qualcomm\\rfs"
#define PORT_FS  0x3FFEu
#define FS_BLOCK 7680u
#define FS_LIMIT (16 << 20)

static void FsClose(TFTP *t)
{
    if (t->H)
        ZwClose(t->H);
    RtlZeroMemory(t, sizeof *t);
}

static void FsReset(CTX *c)
{
    for (ULONG i = 0; i < MAX_TFTP; i++)
        FsClose(&c->Fs[i]);
    c->FsOffered = c->FsMain = FALSE;
}

static void FsOffer(CTX *c) /* at the first hello, and again when the main processor of the modem appears */
{
    static const ULONG inst[] = {1, 3,
                                 5}; /* the radio processor of the SDX55 looks for 3, its application processor for 5 */
    static const ULONG node[] = {
        2, 3}; /* the modem's router ignores the broadcast address: every processor gets its own */
    NTSTATUS s = STATUS_SUCCESS, one;
    if (!c->FsBuf)
        return;
    c->FsOffered = TRUE;
    for (ULONG n = 0; n < ARRAYSIZE(node); n++)
        for (ULONG i = 0; i < ARRAYSIZE(inst); i++) {
            CTRL m = {R_NEW_SERVER, 4096, inst[i], NODE_LOCAL, PORT_FS};
            one = RouterSend(c, R_NEW_SERVER, PORT_CTRL, node[n], PORT_CTRL, &m, sizeof m);
            if (!NT_SUCCESS(one))
                s = one;
        }
    Log(c, "files: service offered: %08x", s);
}

static void FsError(CTX *c, ULONG src, ULONG node, ULONG port, UCHAR code, const char *text)
{
    UCHAR b[40] = {0, 5, 0, code};
    ULONG n = (ULONG)strlen(text);
    RtlCopyMemory(b + 4, text, n);
    RouterSend(c, R_DATA, src, node, port, b, n + 5);
}

static void FsAck(CTX *c, TFTP *t)
{
    UCHAR b[4] = {0, 4, (UCHAR)(t->Done >> 8), (UCHAR)t->Done};
    RouterSend(c, R_DATA, t->Local, t->Node, t->Port, b, 4);
}

/* name of the modem -> path below FS_ROOT; folders of a file to write are created */
static NTSTATUS FsOpen(CTX *c, const char *name, BOOLEAN put, BOOLEAN keep, HANDLE *h)
{
    static const char ro[] = "/readonly/", rw[] = "/readwrite/";
    WCHAR *w;
    ULONG n = sizeof(FS_ROOT) / sizeof(WCHAR) - 1, base = n, i;
    NTSTATUS s;
    UNICODE_STRING u;
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK io;
    if (strncmp(name, rw, sizeof rw - 1) && (put || strncmp(name, ro, sizeof ro - 1)))
        return STATUS_ACCESS_DENIED;
    w = ExAllocatePool2(POOL_FLAG_PAGED, 512 * sizeof(WCHAR), TAG);
    if (!w)
        return STATUS_INSUFFICIENT_RESOURCES;
    RtlCopyMemory(w, FS_ROOT, n * sizeof(WCHAR));
    for (i = 0; name[i] && n < 511; i++) {
        char x = name[i];
        if (x < 0x20 || x > 0x7E || x == ':' || x == '\\' || x == '*' || x == '?' || (x == '.' && name[i + 1] == '.')) {
            ExFreePoolWithTag(w, TAG);
            return STATUS_ACCESS_DENIED;
        }
        if (x == '/' && w[n - 1] == L'\\')
            continue;
        w[n++] = x == '/' ? L'\\' : (WCHAR)x;
    }
    u.Buffer = w;
    u.MaximumLength = 512 * sizeof(WCHAR);
    InitializeObjectAttributes(&oa, &u, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
    if (put)
        for (i = base + 1; i < n; i++)
            if (w[i] == L'\\') {
                HANDLE d;
                u.Length = (USHORT)(i * sizeof(WCHAR));
                if (NT_SUCCESS(ZwCreateFile(&d, FILE_LIST_DIRECTORY | SYNCHRONIZE, &oa, &io, NULL,
                                            FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_OPEN_IF,
                                            FILE_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0)))
                    ZwClose(d);
            }
    u.Length = (USHORT)(n * sizeof(WCHAR));
    s = ZwCreateFile(h, (put ? FILE_WRITE_DATA : FILE_READ_DATA) | FILE_READ_ATTRIBUTES | SYNCHRONIZE, &oa, &io, NULL,
                     FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ | FILE_SHARE_WRITE,
                     !put   ? FILE_OPEN
                     : keep ? FILE_OPEN_IF
                            : FILE_OVERWRITE_IF,
                     FILE_NON_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0);
    ExFreePoolWithTag(w, TAG);
    if (!NT_SUCCESS(s))
        *h = NULL;
    return s;
}

static ULONG FsPut(UCHAR *b, ULONG o, ULONG max, const char *k, LONGLONG v)
{
    char d[24];
    ULONG n = (ULONG)strlen(k) + 1, i = sizeof d;
    ULONGLONG u = v < 0 ? 0 : (ULONGLONG)v;
    d[--i] = 0;
    do
        d[--i] = (char)('0' + u % 10);
    while (u /= 10);
    if (o + n + sizeof d - i > max)
        return o;
    RtlCopyMemory(b + o, k, n);
    RtlCopyMemory(b + o + n, d + i, sizeof d - i);
    return o + n + sizeof d - i;
}

static void FsWindow(CTX *c, TFTP *t)
{
    for (LONGLONG k = t->Done + 1; k <= t->Done + t->Ws && k <= t->Last; k++) {
        LARGE_INTEGER at;
        LONGLONG off = (k - 1) * t->Bs;
        ULONG n = (ULONG)min((LONGLONG)t->Bs, t->Size - off);
        IO_STATUS_BLOCK io;
        NTSTATUS s = STATUS_SUCCESS;
        at.QuadPart = t->Seek + off;
        io.Information = 0;
        if (n)
            s = ZwReadFile(t->H, NULL, NULL, NULL, &io, c->FsBuf + 4, n, &at, NULL);
        if (!NT_SUCCESS(s) || io.Information != n) {
            Log(c, "files: read error %08x", s);
            FsError(c, t->Local, t->Node, t->Port, 0, "read error");
            FsClose(t);
            return;
        }
        c->FsBuf[0] = 0;
        c->FsBuf[1] = 3;
        c->FsBuf[2] = (UCHAR)(k >> 8);
        c->FsBuf[3] = (UCHAR)k;
        if (!NT_SUCCESS(RouterSend(c, R_DATA, t->Local, t->Node, t->Port, c->FsBuf, 4 + n)))
            return;
    }
}

static void FsRequest(CTX *c, ULONG node, ULONG port, UCHAR *p, ULONG n)
{
    TFTP *t = NULL;
    char *q = (char *)p + 2, *e = (char *)p + n;
    const char *name = q;
    ULONG i, o = 2;
    BOOLEAN put, opts = FALSE;
    NTSTATUS s;
    FILE_STANDARD_INFORMATION fi;
    IO_STATUS_BLOCK io;
    HANDLE h = NULL;
    LONGLONG blk = 512, win = 1, seek = 0, range = -1, tsize = -1, tmo = -1;
    if (n < 6 || p[0] || (p[1] != 1 && p[1] != 2) || p[n - 1]) {
        Log(c, "files: other request %u, %u bytes", n > 1 ? p[1] : 0, n);
        return;
    }
    put = p[1] == 2;
    q += strlen(q) + 1;
    if (q < e)
        q += strlen(q) + 1; /* name, mode */
    while (q < e && *q) {
        const char *k = q, *v;
        LONGLONG x = 0;
        q += strlen(q) + 1;
        if (q >= e)
            break;
        for (v = q; *v >= '0' && *v <= '9' && x < (1LL << 40); v++)
            x = x * 10 + (*v - '0');
        q += strlen(q) + 1;
        opts = TRUE;
        if (!_stricmp(k, "blksize"))
            blk = max(8, min(x, FS_BLOCK));
        else if (!_stricmp(k, "wsize"))
            win = max(1, min(x, 32));
        else if (!_stricmp(k, "seek"))
            seek = x;
        else if (!_stricmp(k, "rsize"))
            range = x;
        else if (!_stricmp(k, "tsize"))
            tsize = x;
        else if (!_stricmp(k, "timeoutms"))
            tmo = x;
    }
    s = FsOpen(c, name, put, seek > 0, &h);
    if (NT_SUCCESS(s))
        s = ZwQueryInformationFile(h, &io, &fi, sizeof fi, FileStandardInformation);
    Log(c, "files: node %u %s %s size %u: %08x", node, put ? "puts" : "gets", name,
        NT_SUCCESS(s) ? fi.EndOfFile.LowPart : 0, s);
    if (!NT_SUCCESS(s)) {
        if (h)
            ZwClose(h);
        FsError(c, PORT_FS, node, port, s == STATUS_ACCESS_DENIED ? 2 : 1,
                s == STATUS_ACCESS_DENIED ? "access violation" : "file not found");
        return;
    }
    for (i = 0; i < MAX_TFTP; i++) {
        if (!c->Fs[i].H) {
            t = &c->Fs[i];
            break;
        }
        if (!t || c->Fs[i].Time < t->Time)
            t = &c->Fs[i];
    }
    FsClose(t); /* free, or the one that was silent the longest */
    t->H = h;
    t->Put = put;
    t->Node = node;
    t->Port = port;
    t->Local = 0x6000 + (c->FsPort++ & 0xFFF);
    t->Bs = (ULONG)blk;
    t->Ws = (ULONG)win;
    t->Seek = seek;
    t->Time = NowMs();
    t->Size = max(0, fi.EndOfFile.QuadPart - seek);
    if (range > 0 && range < t->Size)
        t->Size = range;
    t->Last = t->Size / t->Bs + 1;
    t->First[1] = 6;
    if (blk != 512 || opts)
        o = FsPut(t->First, o, sizeof t->First, "blksize", blk);
    if (tsize >= 0)
        o = FsPut(t->First, o, sizeof t->First, "tsize", put ? tsize : fi.EndOfFile.QuadPart);
    if (tmo >= 0)
        o = FsPut(t->First, o, sizeof t->First, "timeoutms", tmo);
    if (range >= 0)
        o = FsPut(t->First, o, sizeof t->First, "rsize", range);
    o = win != 1 ? FsPut(t->First, o, sizeof t->First, "wsize", win) : o;
    if (seek > 0)
        o = FsPut(t->First, o, sizeof t->First, "seek", seek);
    t->FirstLen = opts ? o : 0;
    if (opts)
        RouterSend(c, R_DATA, t->Local, node, port, t->First, o);
    else if (put)
        FsAck(c, t);
    else
        FsWindow(c, t);
}

static BOOLEAN FsPacket(CTX *c, ULONG dport, const UCHAR *p, ULONG n)
{
    TFTP *t = NULL;
    ULONG i, b;
    for (i = 0; i < MAX_TFTP; i++)
        if (c->Fs[i].H && c->Fs[i].Local == dport)
            t = &c->Fs[i];
    if (!t || n < 4)
        return FALSE;
    t->Time = NowMs();
    b = p[2] << 8 | p[3];
    if (p[1] == 5) {
        Log(c, "files: port %x ended by the modem, code %u after %u blocks", dport, b, (ULONG)t->Done);
        FsClose(t);
        return TRUE;
    }
    if (!t->Put && p[1] == 4) {
        LONGLONG f = (t->Done & ~0xFFFFLL) | b;
        if (f < t->Done - 0x8000)
            f += 0x10000;
        else if (f > t->Done + 0x8000)
            f -= 0x10000;
        if (f < 0 || f > t->Last)
            return TRUE;
        t->Done = f;
        if (f == t->Last) {
            Log(c, "files: port %x sent %u bytes", dport, (ULONG)t->Size);
            FsClose(t);
        } else
            FsWindow(c, t);
    } else if (t->Put && p[1] == 3) {
        LARGE_INTEGER at;
        IO_STATUS_BLOCK io;
        NTSTATUS s;
        ULONG len = n - 4;
        if (b != ((t->Done + 1) & 0xFFFF)) {
            FsAck(c, t);
            return TRUE;
        }
        at.QuadPart = t->Seek + t->Done * t->Bs;
        s = len > t->Bs || at.QuadPart + len > FS_LIMIT ? STATUS_DISK_FULL
            : len ? ZwWriteFile(t->H, NULL, NULL, NULL, &io, (void *)(p + 4), len, &at, NULL)
                  : STATUS_SUCCESS;
        if (!NT_SUCCESS(s)) {
            Log(c, "files: write error %08x", s);
            FsError(c, t->Local, t->Node, t->Port, 3, "disk full");
            FsClose(t);
            return TRUE;
        }
        t->Done++;
        if (len < t->Bs || t->Done % t->Ws == 0)
            FsAck(c, t);
        if (len < t->Bs) {
            Log(c, "files: port %x stored, %u blocks", dport, (ULONG)t->Done);
            FsClose(t);
        }
    }
    return TRUE;
}
