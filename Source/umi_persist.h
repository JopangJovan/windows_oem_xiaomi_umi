/*
 * Read-only access to Android's "persist" partition (ext4), which holds the calibration made for this one phone.
 * Windows has no file system for it and gives it no drive letter. Nothing is ever written: the disk is opened for reading only.
 * PASSIVE_LEVEL, one thread at a time in each driver.
 */
#pragma once
#include <ntdddisk.h>

NTSYSAPI NTSTATUS NTAPI ZwDeviceIoControlFile(HANDLE file, HANDLE event, PIO_APC_ROUTINE apc, PVOID context,
                                              PIO_STATUS_BLOCK iosb, ULONG code, PVOID in, ULONG in_size, PVOID out,
                                              ULONG out_size);

#define PERSIST_BLOCK    4096u /* the only block size read here, also the sector size of the UFS storage */
#define PERSIST_MAX_FILE (4u * 1024u * 1024u)
#define PERSIST_INCOMPAT 0x02C6u /* file types, journal, extents, 64 bit, flexible groups */

typedef struct _PERSIST_NODE {
    u8 raw[128];
    u64 size;
    BOOLEAN dir;
} PERSIST_NODE;

static struct {
    HANDLE disk;
    u64 start, length;
    u32 inode_size, inodes_per_group, desc_size, inodes;
    BOOLEAN tried;
    u8 *block; /* one block for everything except file contents */
} g_persist;

static u32 persist_u16(const u8 *p) { return p[0] | ((u32)p[1] << 8); }
static u32 persist_u32(const u8 *p) { return persist_u16(p) | (persist_u16(p + 2) << 16); }

static BOOLEAN persist_block(u64 number, u8 *to)
{
    IO_STATUS_BLOCK io;
    LARGE_INTEGER at;
    if (number >= g_persist.length / PERSIST_BLOCK)
        return FALSE;
    at.QuadPart = (LONGLONG)(g_persist.start + number * PERSIST_BLOCK);
    return NT_SUCCESS(ZwReadFile(g_persist.disk, NULL, NULL, NULL, &io, to, PERSIST_BLOCK, &at, NULL)) &&
           io.Information == PERSIST_BLOCK;
}

/* Find the partition by its name. */
static BOOLEAN persist_find(void)
{
    static const WCHAR name[] = L"persist";
    const ULONG size = 65536;
    DRIVE_LAYOUT_INFORMATION_EX *layout = (DRIVE_LAYOUT_INFORMATION_EX *)ExAllocatePool2(POOL_FLAG_NON_PAGED, size, UMI_TAG);
    if (!layout)
        return FALSE;
    for (WCHAR n = 0; n < 10; n++) {
        WCHAR text[] = L"\\Device\\Harddisk0\\Partition0";
        UNICODE_STRING path;
        OBJECT_ATTRIBUTES oa;
        IO_STATUS_BLOCK io;
        HANDLE h;
        text[16] = (WCHAR)(L'0' + n);
        RtlInitUnicodeString(&path, text);
        InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
        if (!NT_SUCCESS(ZwCreateFile(&h, FILE_READ_DATA | SYNCHRONIZE, &oa, &io, NULL, 0, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                     FILE_OPEN, FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0)))
            continue;
        if (NT_SUCCESS(ZwDeviceIoControlFile(h, NULL, NULL, NULL, &io, IOCTL_DISK_GET_DRIVE_LAYOUT_EX, NULL, 0, layout, size)) &&
            layout->PartitionStyle == PARTITION_STYLE_GPT) {
            for (ULONG i = 0; i < layout->PartitionCount; i++) {
                const PARTITION_INFORMATION_EX *p = &layout->PartitionEntry[i];
                if (RtlCompareMemory(p->Gpt.Name, name, sizeof(name)) != sizeof(name))
                    continue;
                g_persist.disk = h;
                g_persist.start = (u64)p->StartingOffset.QuadPart;
                g_persist.length = (u64)p->PartitionLength.QuadPart;
                ExFreePoolWithTag(layout, UMI_TAG);
                return TRUE;
            }
        }
        ZwClose(h);
    }
    ExFreePoolWithTag(layout, UMI_TAG);
    return FALSE;
}

static void umi_persist_close(void)
{
    if (g_persist.disk)
        ZwClose(g_persist.disk);
    if (g_persist.block)
        ExFreePoolWithTag(g_persist.block, UMI_TAG);
    RtlZeroMemory(&g_persist, sizeof(g_persist));
}

static BOOLEAN persist_open(void)
{
    if (g_persist.tried)
        return g_persist.disk != NULL;
    g_persist.block = (u8 *)ExAllocatePool2(POOL_FLAG_NON_PAGED, PERSIST_BLOCK, UMI_TAG);
    const u8 *sb = g_persist.block + 1024;
    if (g_persist.block && persist_find() && persist_block(0, g_persist.block) && persist_u16(sb + 0x38) == 0xEF53u &&
        persist_u32(sb + 0x18) == 2u && !(persist_u32(sb + 0x60) & ~PERSIST_INCOMPAT)) {
        g_persist.inodes = persist_u32(sb);
        g_persist.inodes_per_group = persist_u32(sb + 0x28);
        g_persist.inode_size = persist_u16(sb + 0x58);
        g_persist.desc_size = (persist_u32(sb + 0x60) & 0x80u) ? persist_u16(sb + 0xFE) : 32u;
        if (g_persist.inodes_per_group && g_persist.inode_size >= 128u && g_persist.inode_size <= PERSIST_BLOCK &&
            !(PERSIST_BLOCK % g_persist.inode_size) && g_persist.desc_size >= 32u && !(PERSIST_BLOCK % g_persist.desc_size)) {
            g_persist.tried = TRUE;
            umi_log("persist: calibration partition found\n");
            return TRUE;
        }
    }
    umi_persist_close();
    g_persist.tried = TRUE;
    umi_log("persist: no readable calibration partition\n");
    return FALSE;
}

static BOOLEAN persist_node(u32 number, PERSIST_NODE *node)
{
    u32 index = number - 1u, group = index / g_persist.inodes_per_group;
    if (!number || number > g_persist.inodes)
        return FALSE;
    u64 at = (u64)group * g_persist.desc_size;
    if (!persist_block(1u + at / PERSIST_BLOCK, g_persist.block))
        return FALSE;
    const u8 *d = g_persist.block + at % PERSIST_BLOCK;
    u64 table = persist_u32(d + 8) | (g_persist.desc_size >= 64u ? (u64)persist_u32(d + 0x28) << 32 : 0);
    at = (u64)(index % g_persist.inodes_per_group) * g_persist.inode_size;
    if (!persist_block(table + at / PERSIST_BLOCK, g_persist.block))
        return FALSE;
    RtlCopyMemory(node->raw, g_persist.block + at % PERSIST_BLOCK, sizeof(node->raw));
    u32 type = persist_u16(node->raw) & 0xF000u;
    node->dir = type == 0x4000u;
    node->size = persist_u32(node->raw + 4) | (type == 0x8000u ? (u64)persist_u32(node->raw + 0x6C) << 32 : 0);
    /* plain files and folders with extents only */
    return (node->dir || type == 0x8000u) && (persist_u32(node->raw + 0x20) & 0x10080000u) == 0x80000u;
}

/* Block "number" of a file into "to"; a hole reads as zeros. */
static BOOLEAN persist_data(const PERSIST_NODE *node, u32 number, u8 *to)
{
    const u8 *e = node->raw + 0x28;
    u32 room = 60u;
    for (u32 step = 0; step < 6u; step++) {
        u32 count = persist_u16(e + 2), depth = persist_u16(e + 6);
        const u8 *hit = NULL;
        if (persist_u16(e) != 0xF30Au || 12u + count * 12u > room)
            return FALSE;
        for (u32 i = 0; i < count && persist_u32(e + 12u + 12u * i) <= number; i++)
            hit = e + 12u + 12u * i;
        if (hit && depth) {
            u64 next = persist_u32(hit + 4) | ((u64)persist_u16(hit + 8) << 32);
            if (!persist_block(next, g_persist.block))
                return FALSE;
            e = g_persist.block;
            room = PERSIST_BLOCK;
            continue;
        }
        if (hit) {
            u32 offset = number - persist_u32(hit), length = persist_u16(hit + 4);
            if (offset < length && length <= 32768u) /* longer = reserved, not written yet */
                return persist_block((persist_u32(hit + 8) | ((u64)persist_u16(hit + 6) << 32)) + offset, to);
        }
        RtlZeroMemory(to, PERSIST_BLOCK);
        return TRUE;
    }
    return FALSE;
}

/*
 * Walk through a folder. With "want": number of the entry of that name. Without: the entry at "position", its name goes to
 * "name" (256 bytes). 0 = none.
 */
static u32 persist_entry(const PERSIST_NODE *dir, const char *want, u32 want_length, u32 position, char *name)
{
    u32 found = 0;
    u8 *b = (u8 *)ExAllocatePool2(POOL_FLAG_NON_PAGED, PERSIST_BLOCK, UMI_TAG);
    if (!b)
        return 0;
    for (u32 n = 0; !found && n < dir->size / PERSIST_BLOCK && persist_data(dir, n, b); n++) {
        for (u32 at = 0; !found && at + 8u <= PERSIST_BLOCK;) {
            u32 number = persist_u32(b + at), step = persist_u16(b + at + 4), length = b[at + 6];
            if (step < 8u || at + step > PERSIST_BLOCK || 8u + length > step)
                break;
            const char *text = (const char *)b + at + 8;
            BOOLEAN dots = (length == 1u && text[0] == '.') || (length == 2u && text[0] == '.' && text[1] == '.');
            if (number && want) {
                if (length == want_length && RtlCompareMemory(text, want, length) == length)
                    found = number;
            } else if (number && !dots && !position--) {
                RtlCopyMemory(name, text, length);
                name[length] = 0;
                found = number;
            }
            at += step;
        }
    }
    ExFreePoolWithTag(b, UMI_TAG);
    return found;
}

/* "path" starts at the top of the partition, e.g. "audio/cs35l41_cal.bin"; ".." works. */
static BOOLEAN persist_path(const char *path, PERSIST_NODE *node)
{
    if (!persist_open() || !persist_node(2u, node))
        return FALSE;
    for (;;) {
        u32 length = 0;
        while (*path == '/')
            path++;
        while (path[length] && path[length] != '/')
            length++;
        if (!length)
            return TRUE;
        u32 number = node->dir ? persist_entry(node, path, length, 0, NULL) : 0;
        if (!number || !persist_node(number, node))
            return FALSE;
        path += length;
    }
}

static BOOLEAN umi_persist_stat(const char *path, BOOLEAN *dir, u64 *size)
{
    PERSIST_NODE node;
    if (!persist_path(path, &node))
        return FALSE;
    *dir = node.dir;
    *size = node.size;
    return TRUE;
}

/* The whole file in pool memory (UMI_TAG), NULL if it is not there. */
static u8 *umi_persist_read(const char *path, u32 *size)
{
    PERSIST_NODE node;
    *size = 0;
    if (!persist_path(path, &node) || node.dir || node.size > PERSIST_MAX_FILE)
        return NULL;
    u32 blocks = (u32)((node.size + PERSIST_BLOCK - 1u) / PERSIST_BLOCK);
    u8 *data = (u8 *)ExAllocatePool2(POOL_FLAG_NON_PAGED, (SIZE_T)(blocks ? blocks : 1u) * PERSIST_BLOCK, UMI_TAG);
    if (!data)
        return NULL;
    for (u32 n = 0; n < blocks; n++) {
        if (!persist_data(&node, n, data + (SIZE_T)n * PERSIST_BLOCK)) {
            ExFreePoolWithTag(data, UMI_TAG);
            return NULL;
        }
    }
    *size = (u32)node.size;
    return data;
}
