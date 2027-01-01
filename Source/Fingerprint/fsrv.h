/* File service (listener 10) with the wire format of Android's libdrmfs. Paths are flattened to their file name inside
 * C:\umi-haptics\fp\store, so the secure app can only ever touch that folder.
 * Request: +0 command. Reply: +0 command, +4 result (read: data at +4, byte count at +20004). */
static unsigned char *Fs;
static struct { HANDLE h; LONGLONG pos; } Files[8];
static LONG FsErrno;

static BOOLEAN StorePath(const unsigned char *p, WCHAR *out, ULONG cch)
{
    ULONG len = 0, base = 0;
    while (len < 255 && p[len]) { if (p[len] == '/') base = len + 1; len++; }
    if (len >= 255 || base >= len) return FALSE;
    char name[96]; ULONG n = 0;
    for (ULONG i = base; i < len && n < sizeof name - 1; i++) {
        char c = (char)p[i];
        if (!(c == '.' || c == '_' || c == '-' || (c >= '0' && c <= '9') || ((c | 32) >= 'a' && (c | 32) <= 'z'))) return FALSE;
        name[n++] = c;
    }
    name[n] = 0;
    if (name[0] == '.') return FALSE;
    return NT_SUCCESS(RtlStringCchPrintfW(out, cch, L"\\??\\C:\\umi-haptics\\fp\\store\\%S", name));
}

static LONG FsOpen(const unsigned char *path, ULONG flags)
{
    WCHAR w[160]; UNICODE_STRING u; OBJECT_ATTRIBUTES oa; IO_STATUS_BLOCK io; int fd;
    for (fd = 0; fd < 8 && Files[fd].h; fd++) ;
    if (fd == 8 || !StorePath(path, w, 160)) { FsErrno = 13; return -1; }
    RtlInitUnicodeString(&u, w);
    InitializeObjectAttributes(&oa, &u, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
    ULONG disp = (flags & 0x40) ? ((flags & 0x200) ? FILE_OVERWRITE_IF : FILE_OPEN_IF) : ((flags & 0x200) ? FILE_OVERWRITE : FILE_OPEN);
    NTSTATUS st = ZwCreateFile(&Files[fd].h, GENERIC_READ | GENERIC_WRITE | SYNCHRONIZE, &oa, &io, NULL, FILE_ATTRIBUTE_NORMAL,
                               FILE_SHARE_READ, disp, FILE_SYNCHRONOUS_IO_NONALERT | FILE_WRITE_THROUGH, NULL, 0);
    if (!NT_SUCCESS(st)) { Files[fd].h = NULL; FsErrno = 2; return -1; }
    Files[fd].pos = 0;
    return fd + 3;
}

static void FsRequest(void)
{
    ULONG *r = (ULONG *)Fs; LONG *res = (LONG *)(Fs + 4);
    ULONG cmd = r[0]; LONG fd = (LONG)r[1] - 3; BOOLEAN ok = fd >= 0 && fd < 8 && Files[fd].h;
    IO_STATUS_BLOCK io; LARGE_INTEGER at;
    ULONG a1 = r[1], a2 = r[2], a3 = r[3];
    switch (cmd) {
    case 514: { LONG f = FsOpen(Fs + 4, r[65]); Say("  file open %x '%s' -> %d\r\n", r[65], (char *)Fs + 4 + 0, f); *res = f; break; }
    case 519: {
        ULONG n = r[2]; static unsigned char tmp[20000];
        if (!ok || n > sizeof tmp) { FsErrno = 9; *(LONG *)(Fs + 20004) = -1; break; }
        at.QuadPart = Files[fd].pos;
        NTSTATUS st = ZwReadFile(Files[fd].h, NULL, NULL, NULL, &io, tmp, n, &at, NULL);
        ULONG got = NT_SUCCESS(st) ? (ULONG)io.Information : 0;
        RtlCopyMemory(Fs + 4, tmp, got);
        *(LONG *)(Fs + 20004) = (NT_SUCCESS(st) || st == STATUS_END_OF_FILE) ? (LONG)got : -1;
        Files[fd].pos += got;
        break;
    }
    case 520: {
        ULONG n = *(ULONG *)(Fs + 20008); static unsigned char tmp[20000];
        if (!ok || n > sizeof tmp) { FsErrno = 9; *res = -1; break; }
        RtlCopyMemory(tmp, Fs + 8, n);
        at.QuadPart = Files[fd].pos;
        NTSTATUS st = ZwWriteFile(Files[fd].h, NULL, NULL, NULL, &io, tmp, n, &at, NULL);
        *res = NT_SUCCESS(st) ? (LONG)io.Information : -1;
        if (NT_SUCCESS(st)) Files[fd].pos += io.Information;
        break;
    }
    case 521: if (ok) { ZwClose(Files[fd].h); Files[fd].h = NULL; *res = 0; } else { FsErrno = 9; *res = -1; } break;
    case 522: {
        FILE_STANDARD_INFORMATION si; LONG off = (LONG)r[2]; ULONG whence = r[3];
        if (!ok || !NT_SUCCESS(ZwQueryInformationFile(Files[fd].h, &io, &si, sizeof si, FileStandardInformation))) { *res = -1; break; }
        LONGLONG p = (whence == 0 ? 0 : whence == 1 ? Files[fd].pos : si.EndOfFile.QuadPart) + off;
        if (p < 0) { *res = -1; break; }
        Files[fd].pos = p; *res = (LONG)p;
        break;
    }
    case 524: {
        WCHAR w[160]; UNICODE_STRING u; OBJECT_ATTRIBUTES oa;
        if (!StorePath(Fs + 4, w, 160)) { FsErrno = 13; *res = -1; break; }
        RtlInitUnicodeString(&u, w);
        InitializeObjectAttributes(&oa, &u, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL, NULL);
        *res = NT_SUCCESS(ZwDeleteFile(&oa)) ? 0 : -1; FsErrno = 2;
        break;
    }
    case 534: *res = ok ? 0 : -1; break; /* every write is already written through */
    case 540: *res = FsErrno; break;
    default: Say("  file request %u not handled: %x %x %x\r\n", cmd, r[1], r[2], r[3]); FsErrno = 38; *res = -1; break;
    }
    Say("    fs %u (%x %x %x) -> %d, read %d\r\n", cmd, a1, a2, a3, *res, *(LONG *)(Fs + 20004));
}
