/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Xiaomi Mi 10 (umi) SM8250 SLPI FastRPC (SENSORS_PD + adsp_listener_next2 + apps_std) */

#include "umi_sensors.h"

typedef struct _UMI_FILE_DIR_INFO {
    ULONG NextEntryOffset;
    ULONG FileIndex;
    LARGE_INTEGER CreationTime;
    LARGE_INTEGER LastAccessTime;
    LARGE_INTEGER LastWriteTime;
    LARGE_INTEGER ChangeTime;
    LARGE_INTEGER EndOfFile;
    LARGE_INTEGER AllocationSize;
    ULONG FileAttributes;
    ULONG FileNameLength;
    WCHAR FileName[1];
} UMI_FILE_DIR_INFO;

NTSYSAPI NTSTATUS NTAPI ZwQueryDirectoryFile(HANDLE FileHandle, HANDLE Event, PIO_APC_ROUTINE ApcRoutine,
                                             PVOID ApcContext, PIO_STATUS_BLOCK IoStatusBlock, PVOID FileInformation,
                                             ULONG Length, FILE_INFORMATION_CLASS FileInformationClass,
                                             BOOLEAN ReturnSingleEntry, PUNICODE_STRING FileName, BOOLEAN RestartScan);

#define SMMU_PHYS        0x15000000ULL
#define SMMU_SIZE        0x000D0000u
#define SLPI_FASTRPC_SID 0x1001u /* cdsprpc compute-cb 1 in kona.dtsi */
#define SID_MASK         0x0460u /* one process uses several numbers (kona.dtsi: iommus = <&apps_smmu 0x1001 0x0460>) */
#define SLPI_FASTRPC_SID_SHIFT (1ULL << 32)

#define FASTRPC_INIT_HANDLE     1u
#define FASTRPC_LISTENER_HANDLE 3u
#define SENSORS_PD              2u
#define APPS_STD_HANDLE         0x100u
#define SNS_REG_HANDLE          0x101u

#define FASTRPC_MAX_FDLIST  16u
#define FASTRPC_MAX_CRCLIST 64u
#define FASTRPC_ALIGN       128u
#define FRPC_BUF_SZ         131072u
#define LISTENER_BUF_SZ     65536u

#pragma pack(push, 1)

typedef struct {
    s32 client_id;
    s32 tid;
    u64 ctx;
    u32 handle;
    u32 sc;
    u64 addr;
    u64 size;
} FASTRPC_MSG;

typedef struct {
    u64 ctx;
    s32 retval;
} FASTRPC_RSP;

typedef struct {
    u64 pv;
    u64 len;
} FASTRPC_REMOTE_BUF;

typedef struct {
    u32 num;
    u32 pgidx;
} FASTRPC_INVOKE_BUF;

typedef struct {
    u64 addr;
    u64 size;
} FASTRPC_PHY_PAGE;

typedef struct {
    u64 tsz, dev, ino;
    u32 mode, nlink;
    u64 rdev, size;
    s64 atime, atimensec, mtime, mtimensec, ctime, ctimensec;
} APPS_STD_STAT;

#pragma pack(pop)

typedef struct {
    void *ptr;
    u32 len;
    u64 pa;
} FRPC_ARG; /* pa: big buffer passed in place (contiguous, uncached) */

/* Open file table for apps_std */
#define MAX_FILES 32

typedef struct {
    BOOLEAN used;
    u8 *data;
    u32 size;
    u32 pos;
    BOOLEAN eof;
} STD_FILE;

static STD_FILE g_files[MAX_FILES];

/* Open directory table for apps_std */
#define MAX_DIRS 8

typedef struct {
    BOOLEAN used;
    HANDLE hDir;
    BOOLEAN first;
} STD_DIR;

static STD_DIR g_dirs[MAX_DIRS];

static u8 *g_frpc_va = NULL, *g_lst_va = NULL; /* second one: only for the listener, both run at the same time */
static u64 g_lst_dma = 0;
static u8 *g_ctl_va = NULL; /* third one: control calls (memory), also while a normal call is running */
static u64 g_ctl_dma = 0;
static volatile BOOLEAN g_rev_pending = FALSE;
static s32 mem_map(u32 flags, u64 len, u64 *dsp_addr);
static s32 mem_unmap(u64 dsp_addr, u64 len);
static u64 g_frpc_pa = 0;
static u64 g_frpc_dma = 0;
static u32 g_frpc_seq = 1;
static volatile BOOLEAN g_rsp_got = FALSE;
static u64 g_rsp_ctx = 0;
static s32 g_rsp_val = 0;

/* Async listener state machine */
static BOOLEAN g_frpc_started = FALSE;
static BOOLEAN g_listener_ready = FALSE;
static BOOLEAN g_next2_pending = FALSE;
static u64 g_next2_ctx = 0;
static u32 g_next2_in_scalars[4];
static u32 g_next2_out_scalars[4];
static u8 *g_next2_in_buf = NULL;  /* prevbufs sent TO DSP */
static u8 *g_next2_out_buf = NULL; /* inBufs received FROM DSP */
static u32 g_next2_out_va_off[2];  /* offsets in g_frpc_va for out_scalars & out_buf */

static BOOLEAN smmu_setup_slpi_bypass(void)
{
    volatile u8 *smmu = (volatile u8 *)umi_map_io(SMMU_PHYS, SMMU_SIZE, FALSE);
    if (!smmu)
        return FALSE;
    u32 idr0 = umi_rd32(smmu, 0x020), idr1 = umi_rd32(smmu, 0x024);
    u32 matches = idr0 & 0xffu, num_cb = idr1 & 0xffu;
    u32 page_sz = (idr1 >> 31) ? 0x10000u : 0x1000u;
    u32 num_pages = 2u << ((idr1 >> 28) & 7u);
    BOOLEAN used_cb[128];
    RtlZeroMemory(used_cb, sizeof(used_cb));
    u32 free_idx = 0xFFFFFFFFu;
    BOOLEAN covered = FALSE;
    for (u32 n = 0; n < matches && n < 128u; n++) {
        u32 smr = umi_rd32(smmu, 0x800 + 4 * n), s2cr = umi_rd32(smmu, 0xc00 + 4 * n);
        if (smr & UMI_BIT(31)) {
            if ((s2cr & 0xffu) < 128u)
                used_cb[s2cr & 0xffu] = TRUE;
            u32 id = smr & 0x7fffu, mask = (smr >> 16) & 0x7fffu;
            if (((id ^ SLPI_FASTRPC_SID) & ~mask) == 0 && (mask & SID_MASK) == SID_MASK)
                covered = TRUE;
            else if (((id ^ SLPI_FASTRPC_SID) & ~(mask | SID_MASK)) == 0) {
                umi_log("npu: stream entry %u (0x%x mask 0x%x) overlaps, stopping\n", n, id, mask);
                umi_unmap_io((void *)smmu, SMMU_SIZE);
                return FALSE;
            }
        } else if (free_idx == 0xFFFFFFFFu) {
            free_idx = n;
        }
    }
    BOOLEAN ok = covered;
    if (!covered && free_idx != 0xFFFFFFFFu) {
        u32 free_cb = 0xFFFFFFFFu;
        for (u32 cb = 0; cb < num_cb && cb < 128u; cb++) {
            u32 cb_off = (num_pages + cb) * page_sz;
            if (cb_off + 0x1000u > SMMU_SIZE)
                break;
            if (!used_cb[cb] && (umi_rd32(smmu, cb_off) & 1u) == 0) {
                free_cb = cb;
                break;
            }
        }
        if (free_cb != 0xFFFFFFFFu) {
            u32 cb_off = (num_pages + free_cb) * page_sz;
            umi_wr32(smmu, cb_off, 0u);
            umi_wr32(smmu, page_sz + 0x800u + 4u * free_cb, 1u);
            umi_wr32(smmu, page_sz + 4u * free_cb, 0x00210000u);
            umi_wr32(smmu, 0xc00u + 4u * free_idx, free_cb);
            umi_wr32(smmu, 0x800u + 4u * free_idx, 0x80000000u | (SID_MASK << 16) | SLPI_FASTRPC_SID);
            u32 rb_smr = umi_rd32(smmu, 0x800u + 4u * free_idx);
            u32 rb_s2cr = umi_rd32(smmu, 0xc00u + 4u * free_idx);
            umi_log("frpc: SMMU SID 0x%x idx=%u cb=%u SMR=0x%x S2CR=0x%x\n", SLPI_FASTRPC_SID, free_idx, free_cb,
                    rb_smr, rb_s2cr);
            ok = (rb_smr & UMI_BIT(31)) != 0;
        }
    }
    umi_unmap_io((void *)smmu, SMMU_SIZE);
    return ok;
}

static BOOLEAN str_starts_with(const char *s, const char *pfx)
{
    while (*pfx) {
        if (*s++ != *pfx++)
            return FALSE;
    }
    return TRUE;
}

static void map_dsp_path(const char *p, WCHAR *w, u32 cap)
{
    const WCHAR *base = L"\\??\\C:\\umi-haptics\\cdsp\\";
    const char *b = p;
    u32 i = 0;
    for (; *p; p++)
        if (*p == '/')
            b = p + 1;
    while (*base && i + 1 < cap)
        w[i++] = *base++;
    while (*b && *b != '?' && i + 1 < cap)
        w[i++] = (WCHAR)*b++;
    w[i] = 0;
}

static u8 *load_nt_file(const WCHAR *wpath, u32 *out_sz)
{
    UNICODE_STRING path;
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK iosb;
    HANDLE h = NULL;
    FILE_STANDARD_INFORMATION fsi;
    *out_sz = 0;

    RtlInitUnicodeString(&path, wpath);
    InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    NTSTATUS st = ZwCreateFile(&h, FILE_GENERIC_READ | SYNCHRONIZE, &oa, &iosb, NULL, FILE_ATTRIBUTE_NORMAL,
                               FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_OPEN,
                               FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE, NULL, 0);
    if (!NT_SUCCESS(st))
        return NULL;
    st = ZwQueryInformationFile(h, &iosb, &fsi, sizeof(fsi), FileStandardInformation);
    if (!NT_SUCCESS(st) || fsi.EndOfFile.QuadPart < 0 || fsi.EndOfFile.QuadPart > 4 * 1024 * 1024) {
        ZwClose(h);
        return NULL;
    }
    u32 sz = (u32)fsi.EndOfFile.QuadPart;
    u8 *buf = (u8 *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sz ? sz : 1, UMI_TAG);
    if (!buf) {
        ZwClose(h);
        return NULL;
    }
    if (sz > 0) {
        st = ZwReadFile(h, NULL, NULL, NULL, &iosb, buf, sz, NULL, NULL);
        if (!NT_SUCCESS(st)) {
            ExFreePoolWithTag(buf, UMI_TAG);
            ZwClose(h);
            return NULL;
        }
        sz = (u32)iosb.Information;
    }
    ZwClose(h);
    *out_sz = sz;
    return buf;
}

static BOOLEAN stat_nt_path(const WCHAR *wpath, BOOLEAN *is_dir, u64 *size)
{
    UNICODE_STRING path;
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK iosb;
    HANDLE h = NULL;
    FILE_STANDARD_INFORMATION fsi;
    RtlInitUnicodeString(&path, wpath);
    InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    NTSTATUS st = ZwCreateFile(&h, FILE_READ_ATTRIBUTES | SYNCHRONIZE, &oa, &iosb, NULL, FILE_ATTRIBUTE_NORMAL,
                               FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_OPEN, FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0);
    if (!NT_SUCCESS(st))
        return FALSE;
    st = ZwQueryInformationFile(h, &iosb, &fsi, sizeof(fsi), FileStandardInformation);
    ZwClose(h);
    if (!NT_SUCCESS(st))
        return FALSE;
    *is_dir = fsi.Directory;
    *size = (u64)fsi.EndOfFile.QuadPart;
    return TRUE;
}

static const char *lookup_virtual_sysfs(const char *path)
{
    (void)path;
    return NULL;
}

static u32 g_fopen_ok = 0, g_fopen_fail = 0, g_stat_ok = 0, g_stat_fail = 0;

static s32 std_open_file(const char *unix_path, const char *mode)
{
    BOOLEAN is_write = (mode && (mode[0] == 'w' || mode[0] == 'a'));
    u32 fsz = 0;
    u8 *fdata = NULL;
    const char *virt = is_write ? NULL : lookup_virtual_sysfs(unix_path);
    if (virt) {
        while (virt[fsz])
            fsz++;
        fdata = (u8 *)ExAllocatePool2(POOL_FLAG_NON_PAGED, fsz + 1, UMI_TAG);
        if (fdata)
            RtlCopyMemory(fdata, virt, fsz);
    } else if (!is_write) {
        WCHAR wp[260];
        map_dsp_path(unix_path, wp, 260);
        fdata = load_nt_file(wp, &fsz);
        if (!fdata) {
            const char *b = unix_path;
            for (const char *p = unix_path; *p; p++)
                if (*p == '/')
                    b = p + 1;
            map_dsp_path(b, wp, 260);
            fdata = load_nt_file(wp, &fsz);
        }
    }
    if (!is_write && !fdata) {
        g_fopen_fail++;
        if (g_fopen_fail <= 60)
            umi_log("apps_std: fopen FAIL '%s' mode='%s'\n", unix_path, mode ? mode : "");
        return -1;
    }
    g_fopen_ok++;
    if (g_fopen_ok <= 60)
        umi_log("apps_std: fopen OK '%s' sz=%u\n", unix_path, fsz);
    for (s32 i = 1; i < MAX_FILES; i++) {
        if (!g_files[i].used) {
            g_files[i].used = TRUE;
            g_files[i].data = fdata;
            g_files[i].size = fsz;
            g_files[i].pos = 0;
            g_files[i].eof = FALSE;
            return i;
        }
    }
    if (fdata)
        ExFreePoolWithTag(fdata, UMI_TAG);
    return -1;
}

static u32 align8(u32 v)
{
    return (v + 7u) & ~7u;
}

/* Dispatch one reverse-RPC from SLPI and pack reply into g_next2_in_buf */
static s32 dispatch_reverse_rpc(u32 handle, u32 sc, const u8 *in_raw, u32 in_raw_len, u32 *out_packed_len)
{
    u32 mid = (sc >> 24) & 0x1Fu;
    u32 n_in = (sc >> 16) & 0xFFu;
    u32 n_out = (sc >> 8) & 0xFFu;
    *out_packed_len = 0;
    if (n_in > 8 || n_out > 8)
        return -1;

    const u8 *in_ptr[8] = {0};
    u32 in_len[8] = {0};
    u32 out_len[8] = {0};

    u32 pos = 0;
    for (u32 i = 0; i < n_in; i++) {
        if (pos + 4 > in_raw_len)
            return -1;
        RtlCopyMemory(&in_len[i], in_raw + pos, 4);
        pos += 4;
        if (in_len[i]) {
            pos = align8(pos);
            if (pos + in_len[i] > in_raw_len)
                return -1;
            in_ptr[i] = in_raw + pos;
            pos += in_len[i];
        }
    }
    for (u32 i = 0; i < n_out; i++) {
        if (pos + 4 > in_raw_len)
            return -1;
        RtlCopyMemory(&out_len[i], in_raw + pos, 4);
        pos += 4;
    }

    /* Pre-allocate output buffers inside g_next2_in_buf using listener_buf.h layout */
    u8 *out_ptr[8] = {0};
    u32 opos = 0;
    for (u32 i = 0; i < n_out; i++) {
        u32 l = out_len[i];
        if (opos + 4 > LISTENER_BUF_SZ)
            return -1;
        RtlCopyMemory(g_next2_in_buf + opos, &l, 4);
        opos += 4;
        if (l) {
            opos = align8(opos);
            if (opos + l > LISTENER_BUF_SZ)
                return -1;
            out_ptr[i] = g_next2_in_buf + opos;
            RtlZeroMemory(out_ptr[i], l);
            opos += l;
        }
    }
    *out_packed_len = opos;

    if (handle == 0) {
        if (mid == 0 && n_in >= 2 && n_out >= 1 && out_len[0] >= 8) {
            const char *name = (const char *)in_ptr[1];
            u32 h = 0;
            s32 dlerr = -1;
            if (name && RtlCompareMemory(name, "apps_std", 9) == 9) {
                h = APPS_STD_HANDLE;
                dlerr = 0;
            } else if (name && RtlCompareMemory(name, "apps_mem", 9) == 9) {
                h = SNS_REG_HANDLE;
                dlerr = 0;
            }
            umi_log("frpc: rev remotectl_open('%s') -> handle=0x%x dlerr=%d\n", name ? name : "", h, dlerr);
            RtlCopyMemory(out_ptr[0], &h, 4);
            RtlCopyMemory(out_ptr[0] + 4, &dlerr, 4);
            return 0;
        }
        if (mid == 1 && n_out >= 1 && out_len[0] >= 4) {
            u32 dlerr = 0;
            RtlCopyMemory(out_ptr[0], &dlerr, 4);
            return 0;
        }
        return 0;
    }

    if (handle == SNS_REG_HANDLE) {
        /* apps_mem: 2 = map {heap, lflags, rflags, -, u64 address, s64 length} -> {u64 app address, u64 dsp address}, 3
         * = unmap {u64 dsp address, s64 length} */
        const u32 *w = (const u32 *)in_ptr[0];
        s32 rc = 20;
        u64 v[2] = {0, 0};
        if (mid == 2 && in_len[0] >= 32 && n_out && out_len[0] >= 16) {
            rc = mem_map(w[2], w[6] | (u64)w[7] << 32, &v[1]);
            v[0] = v[1];
            RtlCopyMemory(out_ptr[0], v, 16);
        } else if (mid == 3 && in_len[0] >= 16)
            rc = mem_unmap(w[0] | (u64)w[1] << 32, w[2] | (u64)w[3] << 32);
        else
            umi_log("apps_mem: method %u in %u out %u not known\n", mid, in_len[0], n_out ? out_len[0] : 0);
        return rc;
    }

    if (handle != APPS_STD_HANDLE) {
        umi_log("frpc: rev unknown handle=0x%x mid=%u sc=0x%x\n", handle, mid, sc);
        return -1;
    }

    /* Handle apps_std methods (from apps_std_skel.c) */
    switch (mid) {
    case 0: { /* fopen(name, mode, rout FILE) */
        const char *name = (n_in >= 2 && in_ptr[1]) ? (const char *)in_ptr[1] : "";
        const char *mode = (n_in >= 3 && in_ptr[2]) ? (const char *)in_ptr[2] : "r";
        s32 fd = std_open_file(name, mode);
        if (fd < 0)
            return 2; /* ENOENT */
        if (n_out >= 1 && out_len[0] >= 4)
            RtlCopyMemory(out_ptr[0], &fd, 4);
        return 0;
    }
    case 19: { /* fopen_with_env(env, delim, name, mode, rout FILE) */
        const char *name = (n_in >= 4 && in_ptr[3]) ? (const char *)in_ptr[3] : "";
        const char *mode = (n_in >= 5 && in_ptr[4]) ? (const char *)in_ptr[4] : "r";
        s32 fd = std_open_file(name, mode);
        if (fd < 0)
            return 2;
        if (n_out >= 1 && out_len[0] >= 4)
            RtlCopyMemory(out_ptr[0], &fd, 4);
        return 0;
    }
    case 2:  /* fflush */
    case 23: /* fsync */
    case 14: /* clearerr */ return 0;
    case 3: { /* fclose(fd) */
        s32 fd = (n_in >= 1 && in_len[0] >= 4) ? *(const s32 *)in_ptr[0] : -1;
        if (fd > 0 && fd < MAX_FILES && g_files[fd].used) {
            if (g_files[fd].data)
                ExFreePoolWithTag(g_files[fd].data, UMI_TAG);
            RtlZeroMemory(&g_files[fd], sizeof(STD_FILE));
        }
        return 0;
    }
    case 4: { /* fread(fd, rout buf, rout bytesRead, rout bEOF) */
        s32 fd = (n_in >= 1 && in_len[0] >= 4) ? *(const s32 *)in_ptr[0] : -1;
        if (fd <= 0 || fd >= MAX_FILES || !g_files[fd].used)
            return 9; /* EBADF */
        u32 req = (n_out >= 2) ? out_len[1] : 0;
        u32 avail = (g_files[fd].pos < g_files[fd].size) ? (g_files[fd].size - g_files[fd].pos) : 0;
        u32 rd = (req < avail) ? req : avail;
        if (rd && g_files[fd].data && out_ptr[1]) {
            RtlCopyMemory(out_ptr[1], g_files[fd].data + g_files[fd].pos, rd);
            g_files[fd].pos += rd;
        }
        s32 eof = (g_files[fd].pos >= g_files[fd].size) ? 1 : 0;
        g_files[fd].eof = (eof != 0);
        if (n_out >= 1 && out_len[0] >= 8) {
            RtlCopyMemory(out_ptr[0], &rd, 4);
            RtlCopyMemory(out_ptr[0] + 4, &eof, 4);
        }
        return 0;
    }
    case 5: { /* fwrite */
        u32 wlen = (n_in >= 2) ? in_len[1] : 0;
        s32 eof = 0;
        if (n_out >= 1 && out_len[0] >= 8) {
            RtlCopyMemory(out_ptr[0], &wlen, 4);
            RtlCopyMemory(out_ptr[0] + 4, &eof, 4);
        }
        return 0;
    }
    case 8: { /* ftell */
        s32 fd = (n_in >= 1 && in_len[0] >= 4) ? *(const s32 *)in_ptr[0] : -1;
        if (fd <= 0 || fd >= MAX_FILES || !g_files[fd].used)
            return 9;
        s32 p = (s32)g_files[fd].pos;
        if (n_out >= 1 && out_len[0] >= 4)
            RtlCopyMemory(out_ptr[0], &p, 4);
        return 0;
    }
    case 9: { /* fseek(fd, off, whence) */
        if (n_in < 1 || in_len[0] < 12)
            return 22;
        s32 fd = ((const s32 *)in_ptr[0])[0];
        s32 off = ((const s32 *)in_ptr[0])[1];
        s32 wh = ((const s32 *)in_ptr[0])[2];
        if (fd <= 0 || fd >= MAX_FILES || !g_files[fd].used)
            return 9;
        s64 np = (wh == 0) ? off : ((wh == 1) ? ((s64)g_files[fd].pos + off) : ((s64)g_files[fd].size + off));
        if (np < 0)
            np = 0;
        if (np > (s64)g_files[fd].size)
            np = g_files[fd].size;
        g_files[fd].pos = (u32)np;
        g_files[fd].eof = FALSE;
        return 0;
    }
    case 10: { /* flen(fd) -> u64 */
        s32 fd = (n_in >= 1 && in_len[0] >= 4) ? *(const s32 *)in_ptr[0] : -1;
        if (fd <= 0 || fd >= MAX_FILES || !g_files[fd].used)
            return 9;
        u64 sz = g_files[fd].size;
        if (n_out >= 1 && out_len[0] >= 8)
            RtlCopyMemory(out_ptr[0], &sz, 8);
        return 0;
    }
    case 11: { /* rewind */
        s32 fd = (n_in >= 1 && in_len[0] >= 4) ? *(const s32 *)in_ptr[0] : -1;
        if (fd > 0 && fd < MAX_FILES && g_files[fd].used) {
            g_files[fd].pos = 0;
            g_files[fd].eof = FALSE;
        }
        return 0;
    }
    case 12: { /* feof */
        s32 fd = (n_in >= 1 && in_len[0] >= 4) ? *(const s32 *)in_ptr[0] : -1;
        s32 eof = (fd > 0 && fd < MAX_FILES && g_files[fd].used && g_files[fd].eof) ? 1 : 0;
        if (n_out >= 1 && out_len[0] >= 4)
            RtlCopyMemory(out_ptr[0], &eof, 4);
        return 0;
    }
    case 13: { /* ferror */
        s32 err = 0;
        if (n_out >= 1 && out_len[0] >= 4)
            RtlCopyMemory(out_ptr[0], &err, 4);
        return 0;
    }
    case 15: { /* print_string */
        const char *s = (n_in >= 2 && in_ptr[1]) ? (const char *)in_ptr[1] : "";
        umi_log("cdsp_dsp: %s\n", s);
        return 0;
    }
    case 16: { /* getenv */ return 2; /* ENOENT */
    }
    case 22: { /* fileExists(path, rout bool) */
        const char *p = (n_in >= 2 && in_ptr[1]) ? (const char *)in_ptr[1] : "";
        WCHAR wp[260];
        map_dsp_path(p, wp, 260);
        BOOLEAN is_dir = FALSE;
        u64 sz = 0;
        BOOLEAN ex = stat_nt_path(wp, &is_dir, &sz);
        umi_log("apps_std: fileExists('%s') -> %u\n", p, ex);
        if (n_out >= 1 && out_len[0] >= 1)
            out_ptr[0][0] = ex ? 1 : 0;
        return 0;
    }
    case 26: { /* opendir(path, rout DIR) */
        const char *p = (n_in >= 2 && in_ptr[1]) ? (const char *)in_ptr[1] : "";
        WCHAR wp[260];
        map_dsp_path(p, wp, 260);
        UNICODE_STRING path;
        OBJECT_ATTRIBUTES oa;
        IO_STATUS_BLOCK iosb;
        HANDLE h = NULL;
        RtlInitUnicodeString(&path, wp);
        InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
        NTSTATUS st = ZwCreateFile(&h, FILE_LIST_DIRECTORY | SYNCHRONIZE, &oa, &iosb, NULL, FILE_ATTRIBUTE_DIRECTORY,
                                   FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_OPEN,
                                   FILE_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0);
        if (!NT_SUCCESS(st)) {
            umi_log("apps_std: opendir('%s') failed 0x%x\n", p, (u32)st);
            return 2;
        }
        for (u32 i = 1; i < MAX_DIRS; i++) {
            if (!g_dirs[i].used) {
                g_dirs[i].used = TRUE;
                g_dirs[i].hDir = h;
                g_dirs[i].first = TRUE;
                u64 dh = i;
                if (n_out >= 1 && out_len[0] >= 8)
                    RtlCopyMemory(out_ptr[0], &dh, 8);
                umi_log("apps_std: opendir('%s') -> dir=%u\n", p, i);
                return 0;
            }
        }
        ZwClose(h);
        return 24;
    }
    case 27: { /* closedir(DIR) */
        u64 dh = (n_in >= 1 && in_len[0] >= 8) ? *(const u64 *)in_ptr[0] : 0;
        if (dh > 0 && dh < MAX_DIRS && g_dirs[dh].used) {
            ZwClose(g_dirs[dh].hDir);
            RtlZeroMemory(&g_dirs[dh], sizeof(STD_DIR));
        }
        return 0;
    }
    case 28: { /* readdir(DIR, rout DIRENT, rout bEOF) */
        u64 dh = (n_in >= 1 && in_len[0] >= 8) ? *(const u64 *)in_ptr[0] : 0;
        if (dh == 0 || dh >= MAX_DIRS || !g_dirs[dh].used)
            return 9;
        u8 fbuf[600];
        IO_STATUS_BLOCK iosb;
        NTSTATUS st = ZwQueryDirectoryFile(g_dirs[dh].hDir, NULL, NULL, NULL, &iosb, fbuf, sizeof(fbuf),
                                           FileDirectoryInformation, TRUE, NULL, g_dirs[dh].first);
        g_dirs[dh].first = FALSE;
        if (!NT_SUCCESS(st)) {
            s32 eof = 1;
            if (n_out >= 1 && out_len[0] >= 264)
                RtlCopyMemory(out_ptr[0] + 260, &eof, 4);
            return 0;
        }
        UMI_FILE_DIR_INFO *info = (UMI_FILE_DIR_INFO *)fbuf;
        u32 nchars = info->FileNameLength / 2u;
        if (nchars > 254)
            nchars = 254;
        if (n_out >= 1 && out_len[0] >= 264) {
            s32 ino = 1, eof = 0;
            RtlCopyMemory(out_ptr[0], &ino, 4);
            for (u32 k = 0; k < nchars; k++)
                out_ptr[0][4 + k] = (u8)info->FileName[k];
            out_ptr[0][4 + nchars] = 0;
            RtlCopyMemory(out_ptr[0] + 260, &eof, 4);
        }
        return 0;
    }
    case 29: /* mkdir */
    case 30: /* rmdir */
    case 24: /* fremove */ return 0;
    case 31: { /* Extended methods: sub_mid = in[0][0] */
        u32 sub = (n_in >= 1 && in_len[0] >= 4) ? *(const u32 *)in_ptr[0] : 0;
        if (sub == 31 && n_in >= 2 && in_ptr[1]) { /* apps_std_stat(path, rout STAT) */
            const char *p = (const char *)in_ptr[1];
            const char *virt = lookup_virtual_sysfs(p);
            BOOLEAN is_dir = FALSE;
            u64 sz = 0;
            if (virt) {
                while (virt[sz])
                    sz++;
            } else {
                WCHAR wp[260];
                map_dsp_path(p, wp, 260);
                if (!stat_nt_path(wp, &is_dir, &sz)) {
                    g_stat_fail++;
                    if (g_stat_fail <= 10)
                        umi_log("apps_std: stat FAIL '%s'\n", p);
                    return 2;
                }
            }
            g_stat_ok++;
            APPS_STD_STAT st;
            RtlZeroMemory(&st, sizeof(st));
            st.tsz = sizeof(st);
            st.ino = 1;
            st.mode = is_dir ? 0040755u : 0100644u;
            st.nlink = 1;
            st.size = sz;
            st.mtime = 1230768000; /* matches persist_sensors/registry/registry/sns_reg_config */
            st.ctime = 1230768000;
            st.atime = 1230768000;
            if (n_out >= 1 && out_len[0] >= sizeof(st))
                RtlCopyMemory(out_ptr[0], &st, sizeof(st));
            return 0;
        }
        return 0; /* sub=33 (rename) etc. */
    }
    default: umi_log("apps_std: unhandled mid=%u sc=0x%x\n", mid, sc); return 20;
    }
}

static BOOLEAN frpc_submit_async(BOOLEAN is_kernel, u32 handle, u32 sc, FRPC_ARG *args, u32 n_in, u32 n_out,
                                 u64 *out_ctx)
{
    BOOLEAN lst = handle == FASTRPC_LISTENER_HANDLE && n_in;
    u8 *va = lst ? g_lst_va : is_kernel ? g_ctl_va : g_frpc_va;
    u64 dma = lst ? g_lst_dma : is_kernel ? g_ctl_dma : g_frpc_dma;
    u32 cap = lst ? 2u * FRPC_BUF_SZ : FRPC_BUF_SZ;
    if (!va || !umi_fastrpc_ready())
        return FALSE;
    u32 n = n_in + n_out;
    u32 meta_sz = (u32)((sizeof(FASTRPC_REMOTE_BUF) + sizeof(FASTRPC_INVOKE_BUF) + sizeof(FASTRPC_PHY_PAGE)) * n +
                        sizeof(u64) * FASTRPC_MAX_FDLIST + sizeof(u32) * FASTRPC_MAX_CRCLIST + sizeof(u32));
    u32 off = (meta_sz + FASTRPC_ALIGN - 1u) & ~(FASTRPC_ALIGN - 1u);

    RtlZeroMemory(va, cap);
    FASTRPC_REMOTE_BUF *rpra = (FASTRPC_REMOTE_BUF *)va;
    FASTRPC_INVOKE_BUF *list = (FASTRPC_INVOKE_BUF *)(rpra + n);
    FASTRPC_PHY_PAGE *pages = (FASTRPC_PHY_PAGE *)(list + n);

    for (u32 i = 0; i < n; i++) {
        u32 alen = args[i].len;
        rpra[i].len = alen;
        list[i].num = alen ? 1u : 0u;
        list[i].pgidx = i;
        if (!alen)
            continue;
        if (args[i].pa) {
            rpra[i].pv = SLPI_FASTRPC_SID_SHIFT | args[i].pa;
            pages[i].addr = rpra[i].pv & ~0xFFFULL;
            pages[i].size = (((args[i].pa & 0xFFFu) + alen + 4095u) >> 12) * 4096ull;
            continue;
        }
        off = (off + FASTRPC_ALIGN - 1u) & ~(FASTRPC_ALIGN - 1u);
        if (off + alen > cap)
            return FALSE;
        u64 buf_dma = dma + off;
        rpra[i].pv = buf_dma;
        pages[i].addr = buf_dma & ~0xFFFULL;
        u64 pg_start = buf_dma >> 12;
        u64 pg_end = (buf_dma + alen - 1u) >> 12;
        pages[i].size = (pg_end - pg_start + 1u) * 4096u;
        if (i < n_in && args[i].ptr) {
            RtlCopyMemory(va + off, args[i].ptr, alen);
        }
        if (handle == FASTRPC_LISTENER_HANDLE && i >= n_in && (i - n_in) < 2) {
            g_next2_out_va_off[i - n_in] = off;
        }
        off += alen;
    }

    u32 pkt_sz = (off + 4095u) & ~4095u;
    umi_dsb();

    u64 ctx = ((u64)(g_frpc_seq++) << 16) | (1ULL << 8) | 1u; /* 1 = own process */
    FASTRPC_MSG msg;
    RtlZeroMemory(&msg, sizeof(msg));
    msg.client_id = is_kernel ? 0 : 100;
    msg.tid = lst ? 101 : 100;
    msg.ctx = ctx;
    msg.handle = handle;
    msg.sc = sc;
    msg.addr = dma;
    msg.size = pkt_sz;

    if (out_ctx)
        *out_ctx = ctx;
    return umi_fastrpc_send(&msg, sizeof(msg));
}

void cdsp_rpc_poll(void);

static s32 frpc_invoke_sync(BOOLEAN is_kernel, u32 handle, u32 sc, FRPC_ARG *args, u32 n_in, u32 n_out, u32 timeout_ms)
{
    u64 ctx = 0;
    u8 *va = is_kernel ? g_ctl_va : g_frpc_va;
    u64 dma = is_kernel ? g_ctl_dma : g_frpc_dma;
    g_rsp_got = FALSE;
    if (!frpc_submit_async(is_kernel, handle, sc, args, n_in, n_out, &ctx))
        return -3;

    for (u64 end = umi_now_us() + timeout_ms * 1000ull; umi_now_us() < end;) {
        umi_slpi_pump();
        cdsp_rpc_poll();
        if (g_rsp_got && g_rsp_ctx == ctx) {
            FASTRPC_REMOTE_BUF *rpra = (FASTRPC_REMOTE_BUF *)va;
            for (u32 i = n_in; i < n_in + n_out; i++) {
                if (args[i].ptr && args[i].len && !args[i].pa && rpra[i].pv >= dma) {
                    u32 boff = (u32)(rpra[i].pv - dma);
                    if (boff + args[i].len <= FRPC_BUF_SZ) {
                        RtlCopyMemory(args[i].ptr, va + boff, args[i].len);
                    }
                }
            }
            return g_rsp_val;
        }
        umi_sleep_ms(1);
    }
    return -4;
}

static void submit_next2(u32 prev_ctx, s32 prev_res, u32 prev_len)
{
    g_next2_in_scalars[0] = prev_ctx;
    g_next2_in_scalars[1] = (u32)prev_res;
    g_next2_in_scalars[2] = prev_len;
    g_next2_in_scalars[3] = LISTENER_BUF_SZ;
    FRPC_ARG a[4] = {
        {g_next2_in_scalars, sizeof(g_next2_in_scalars)},
        {g_next2_in_buf, prev_len},
        {g_next2_out_scalars, sizeof(g_next2_out_scalars)},
        {g_next2_out_buf, LISTENER_BUF_SZ},
    };
    g_next2_pending =
        frpc_submit_async(FALSE, FASTRPC_LISTENER_HANDLE, (4u << 24) | (2u << 16) | (2u << 8), a, 2, 2, &g_next2_ctx);
}

void cdsp_rpc_rx(const u8 *data, u32 len)
{
    if (len < sizeof(FASTRPC_RSP))
        return;
    FASTRPC_RSP rsp;
    RtlCopyMemory(&rsp, data, sizeof(rsp));
    if (!(g_listener_ready && g_next2_pending && rsp.ctx == g_next2_ctx)) {
        g_rsp_ctx = rsp.ctx;
        g_rsp_val = rsp.retval;
        g_rsp_got = TRUE;
        return;
    }
    if (g_listener_ready && g_next2_pending && rsp.ctx == g_next2_ctx) {
        g_next2_pending = FALSE;
        if (rsp.retval != 0) {
            umi_log("frpc: next2 rsp err=%d (0x%x)\n", rsp.retval, (u32)rsp.retval);
            return;
        }
        g_rev_pending = TRUE;
    }
}

/* the DSP asked for something: answered here, outside the receive path, because some answers need calls of their own */
void cdsp_rpc_poll(void)
{
    if (g_rev_pending) {
        g_rev_pending = FALSE;
        /* Copy out_scalars and out_buf from g_frpc_va */
        RtlCopyMemory(g_next2_out_scalars, g_lst_va + g_next2_out_va_off[0], sizeof(g_next2_out_scalars));
        u32 req_ctx = g_next2_out_scalars[0];
        u32 req_h = g_next2_out_scalars[1];
        u32 req_sc = g_next2_out_scalars[2];
        u32 req_len = g_next2_out_scalars[3];
        if (req_len > LISTENER_BUF_SZ)
            req_len = LISTENER_BUF_SZ;
        if (req_len)
            RtlCopyMemory(g_next2_out_buf, g_lst_va + g_next2_out_va_off[1], req_len);

        u32 reply_len = 0;
        s32 res = dispatch_reverse_rpc(req_h, req_sc, g_next2_out_buf, req_len, &reply_len);
        if (res != 0)
            reply_len = 0;
        submit_next2(req_ctx, res, reply_len);
    }
}

void umi_cdsp_diag(void);

static void diag(void) /* what the memory unit and the DSP say after a failure (reads only) */
{
    volatile u8 *s = (volatile u8 *)umi_map_io(SMMU_PHYS, SMMU_SIZE, FALSE);
    if (s) {
        umi_log("npu: SMMU global fault 0x%x address 0x%x_%x syn 0x%x stream 0x%x\n", umi_rd32(s, 0x48),
                umi_rd32(s, 0x44), umi_rd32(s, 0x40), umi_rd32(s, 0x50), umi_rd32(s, 0x54));
        umi_unmap_io((void *)s, SMMU_SIZE);
    }
    umi_cdsp_diag();
    {
        static u32 n, a[6];
        s32 rc;
        n = 6;
        FRPC_ARG arg[2] = {{&n, 4}, {a, sizeof a}};
        rc = frpc_invoke_sync(TRUE, 2u, (1u << 16) | (1u << 8), arg, 1, 1, 1000);
        umi_log("npu: still answers a simple query? rc=%d arch 0x%x\n", rc, a[5]);
    }
}

static u8 *big(u32 n, u64 *pa)
{
    PHYSICAL_ADDRESS low = {0}, high, bound = {0};
    u8 *p;
    high.QuadPart = 0xFFFFFFFFLL;
    bound.QuadPart = n > 0x100000u ? n : 0; /* power of two => aligned to its own size */
    p = (u8 *)MmAllocateContiguousMemorySpecifyCache(n, low, high, bound, MmNonCached);
    if (p) {
        *pa = (u64)MmGetPhysicalAddress(p).QuadPart;
        RtlZeroMemory(p, n);
    }
    return p;
}

static struct {
    u8 *va;
    u64 dsp;
    u32 len;
} g_map[64];

static s32 mem_map(u32 flags, u64 len, u64 *dsp)
{
    struct {
        s32 pid;
        u32 flags;
        u64 va;
        s32 num;
        u32 pad;
    } in = {100, flags, 0, sizeof(FASTRPC_PHY_PAGE) /* bytes, not pages */, 0};

    FASTRPC_PHY_PAGE pg;
    u64 pa = 0, out = 0;
    u32 i, n = (u32)((len + 4095u) & ~4095ull);
    s32 rc;
    if ((flags != 0x1000u && flags != 0x3000u) || !len || len > 0x2000000ull) {
        umi_log("npu: memory request flags 0x%x len 0x%llx refused\n", flags, len);
        return 14;
    }
    for (i = 0; i < 64 && g_map[i].va; i++)
        ;
    if (i == 64)
        return 12;
    {
        PHYSICAL_ADDRESS low = {0}, high, bound = {0};
        high.QuadPart = 0xFFFFFFFFLL;
        g_map[i].va = (u8 *)MmAllocateContiguousMemorySpecifyCache(n, low, high, bound, MmNonCached);
    }
    if (!g_map[i].va)
        return 12;
    RtlZeroMemory(g_map[i].va, n);
    umi_dsb();
    pa = (u64)MmGetPhysicalAddress(g_map[i].va).QuadPart;
    pg.addr = SLPI_FASTRPC_SID_SHIFT | pa;
    pg.size = n;
    {
        FRPC_ARG a[3] = {{&in, sizeof in}, {&pg, sizeof pg}, {&out, 8}};
        rc = frpc_invoke_sync(TRUE, FASTRPC_INIT_HANDLE, (4u << 24) | (2u << 16) | (1u << 8), a, 2, 1, 2000);
    }
    umi_log("npu: memory +0x%x -> 0x%llx rc=%d\n", n, out, rc);
    if (rc == -4)
        return rc; /* no answer: the DSP may still use it, keep */
    if (rc) {
        MmFreeContiguousMemorySpecifyCache(g_map[i].va, n, MmNonCached);
        g_map[i].va = NULL;
        return rc;
    }
    g_map[i].dsp = out;
    g_map[i].len = n;
    *dsp = out;
    return 0;
}

static s32 mem_unmap(u64 dsp, u64 len)
{
    struct {
        s32 pid;
        u32 pad;
        u64 va, size;
    } in = {100, 0, dsp, len};

    FRPC_ARG a[1] = {{&in, sizeof in}};
    u32 i;
    s32 rc;
    for (i = 0; i < 64 && !(g_map[i].va && g_map[i].dsp == dsp); i++)
        ;
    if (i == 64)
        return 14;
    in.size = g_map[i].len;
    rc = frpc_invoke_sync(TRUE, FASTRPC_INIT_HANDLE, (5u << 24) | (1u << 16), a, 1, 0, 2000);
    umi_log("npu: memory -0x%x rc=%d\n", g_map[i].len, rc);
    if (!rc) {
        MmFreeContiguousMemorySpecifyCache(g_map[i].va, g_map[i].len, MmNonCached);
        g_map[i].va = NULL;
    }
    return rc;
}

static u32 rnd(u32 *s)
{
    *s = *s * 1664525u + 1013904223u;
    return *s >> 24;
}

static s32 open_module(const char *name, u32 *h)
{
    static char es[256];
    u32 n = 0, in[2], out[2] = {0, 0};
    s32 rc;
    while (name[n])
        n++;
    n++;
    in[0] = n;
    in[1] = sizeof es;
    RtlZeroMemory(es, sizeof es);
    FRPC_ARG a[4] = {{in, 8}, {(void *)name, n}, {out, 8}, {es, sizeof es}};
    rc = frpc_invoke_sync(FALSE, 0u, (2u << 16) | (2u << 8), a, 2, 2, 5000);
    *h = out[0];
    umi_log("npu: open '%s' rc=%d handle=0x%x error=0x%x\n", name, rc, out[0], out[1]);
    es[255] = 0;
    for (u32 i = 0; i < 255 && es[i]; i += 200) {
        char part[201];
        RtlCopyMemory(part, es + i, i + 200 < 256 ? 200 : 256 - i);
        part[i + 200 < 256 ? 200 : 255 - i] = 0;
        umi_log("npu:   %s\n", part);
    }
    return rc ? rc : (s32)out[1];
}

void cdsp_rpc_info(void)
{
    static u32 par[3], res[4], clk[1], pw[2];
    u32 fsz = 0, h = 0, seed = 1, bad = 0, M = 64, K = 256;
    u64 fpa = 0, mpa = 0, apa = 0, bpa = 0, cpa = 0, t0, tc;
    s32 rc;
    u8 *f, *fb, *mem, *A, *B, *C;
    if (!smmu_setup_slpi_bypass()) {
        umi_log("npu: no stream entry\n");
        return;
    }
    g_frpc_va = big(FRPC_BUF_SZ, &g_frpc_pa);
    g_frpc_dma = SLPI_FASTRPC_SID_SHIFT | g_frpc_pa;
    g_lst_va = big(2 * FRPC_BUF_SZ, &g_lst_dma);
    g_lst_dma |= SLPI_FASTRPC_SID_SHIFT;
    g_ctl_va = big(FRPC_BUF_SZ, &g_ctl_dma);
    g_ctl_dma |= SLPI_FASTRPC_SID_SHIFT;
    g_next2_in_buf = (u8 *)ExAllocatePool2(POOL_FLAG_NON_PAGED, LISTENER_BUF_SZ, UMI_TAG);
    g_next2_out_buf = (u8 *)ExAllocatePool2(POOL_FLAG_NON_PAGED, LISTENER_BUF_SZ, UMI_TAG);
    f = load_nt_file(L"\\??\\C:\\umi-haptics\\cdsp\\fastrpc_shell_unsigned_3", &fsz);
    if (!f || !g_frpc_va || !g_lst_va || !g_ctl_va || !g_next2_in_buf || !g_next2_out_buf) {
        umi_log("npu: no shell file or memory (%u)\n", fsz);
        return;
    }
    fb = big((fsz + 4095u) & ~4095u, &fpa);
    mem = big(0x400000u, &mpa);
    A = big(M * K, &apa);
    B = big(K * 128u, &bpa);
    C = big(M * 512u, &cpa);
    if (!fb || !mem || !A || !B || !C) {
        umi_log("npu: no memory\n");
        return;
    }
    RtlCopyMemory(fb, f, fsz);
    ExFreePoolWithTag(f, UMI_TAG);
    umi_dsb();
    {
        struct {
            s32 pgid;
            u32 namelen, filelen, pageslen;
            s32 attrs, siglen;
        } ib = {100, 8, fsz, 1, 8 /* unsigned process */, 0};

        FASTRPC_PHY_PAGE pg = {SLPI_FASTRPC_SID_SHIFT | mpa, 0x400000u};
        FRPC_ARG a[6] = {{&ib, sizeof ib}, {(void *)"umi_npu", 8}, {fb, fsz, fpa},
                         {&pg, sizeof pg}, {&ib.attrs, 4},         {&ib.siglen, 4}};
        t0 = umi_now_us();
        rc = frpc_invoke_sync(TRUE, FASTRPC_INIT_HANDLE, (7u << 24) | (6u << 16), a, 6, 0, 5000);
        umi_log("npu: create process rc=%d (0x%x), %llu us\n", rc, (u32)rc, umi_now_us() - t0);
        if (rc) {
            diag();
            return;
        }
    }
    rc = frpc_invoke_sync(FALSE, FASTRPC_LISTENER_HANDLE, (3u << 24), NULL, 0, 0, 2000);
    umi_log("npu: listener init rc=%d (0x%x)\n", rc, (u32)rc);
    if (rc)
        return;
    g_listener_ready = TRUE;
    submit_next2(0, 0, 0);
    if (open_module("umi_npu", &h)) {
        u32 q = 0; /* cross-check with Qualcomm's own library from this phone */
        open_module("file:///libbenchmark_skel.so?benchmark_skel_handle_invoke&_modver=1.0", &q);
        open_module("loadalgo", &q);
        diag();
        return;
    }
    for (u32 i = 0; i < M * K; i++)
        A[i] = (u8)rnd(&seed);
    for (u32 i = 0; i < K * 128u; i++)
        B[i] = (u8)rnd(&seed);
    umi_dsb();
    for (u32 lv = 0; lv < 3; lv++) {
        static const u32 corner[3] = {1, 4, 6};
        clk[0] = corner[lv];
        {
            FRPC_ARG a[2] = {{clk, 4}, {pw, 8}};
            rc = frpc_invoke_sync(FALSE, h, (0u << 24) | (1u << 16) | (1u << 8), a, 1, 1, 2000);
        }
        umi_log("npu: clock level %u rc=%d power=0x%x HVX units 0x%x\n", clk[0], rc, pw[0], pw[1]);
        if (rc)
            return;
        par[0] = M;
        par[1] = K;
        par[2] = 500;
        RtlZeroMemory(C, M * 512u);
        res[0] = res[1] = 0;
        umi_dsb();
        {
            FRPC_ARG a[5] = {{par, 12}, {A, M * K, apa}, {B, K * 128u, bpa}, {res, 16}, {C, M * 512u, cpa}};
            t0 = umi_now_us();
            rc = frpc_invoke_sync(FALSE, h, (1u << 24) | (3u << 16) | (2u << 8), a, 3, 2, 10000);
            tc = umi_now_us() - t0;
        }
        bad = 0;
        if (!rc)
            for (u32 i = 0; i < M; i++)
                for (u32 c = 0; c < 128u; c++) {
                    u32 s = 0;
                    for (u32 k = 0; k < K; k++)
                        s += (u32)A[i * K + k] * B[(k / 4) * 512u + c * 4 + (k & 3)];
                    if (((u32 *)C)[i * 128u + c] != s)
                        bad++;
                }
        umi_log(
            "npu: matrix rc=%d (0x%x): 500 x (64x256 * 256x128), DSP %u us, %u cycles, whole call %llu us, wrong results %u of 8192, first %u\n",
            rc, (u32)rc, res[0], res[1], tc, bad, ((u32 *)C)[0]);
        if (rc) {
            diag();
            return;
        }
    }
    {
        FRPC_ARG a[1] = {{0}};
        rc = frpc_invoke_sync(FALSE, h, 2u << 24, a, 0, 0, 2000);
        umi_log("npu: vector unit off rc=%d\n", rc);
    }
    {
        s32 pid = 100;
        FRPC_ARG a[1] = {{&pid, 4}};
        g_listener_ready = FALSE;
        rc = frpc_invoke_sync(TRUE, FASTRPC_INIT_HANDLE, (1u << 24) | (1u << 16), a, 1, 0, 3000);
        umi_log("npu: process released rc=%d\n", rc);
    }
    umi_cdsp_diag();
}
