/* The calls of Qualcomm's generated stubs (remote.h) over our NPU driver qcadsprpc. */
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include "remote.h"
#include "npu.h"

static HANDLE dev = INVALID_HANDLE_VALUE;
static BYTE *in_buf, *out_buf;
static SRWLOCK lock = SRWLOCK_INIT;
#define ROOM (NPU_POOL + 4096)

int remote_handle64_open(const char *uri, remote_handle64 *h)
{
    DWORD n, id = 0;
    (void)uri; /* one program: the driver knows its address */
    if (dev == INVALID_HANDLE_VALUE)
        dev = CreateFileW(L"\\\\.\\cdsprpc", GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    if (!in_buf)
        in_buf = HeapAlloc(GetProcessHeap(), 0, ROOM), out_buf = HeapAlloc(GetProcessHeap(), 0, ROOM);
    if (dev == INVALID_HANDLE_VALUE || !in_buf || !out_buf ||
        !DeviceIoControl(dev, NPU_IOCTL_OPEN, "hexagon_nn", 11, &id, 4, &n, NULL))
        return -1;
    *h = id;
    return 0;
}

int remote_handle64_close(remote_handle64 h)
{
    (void)h; /* the driver closes with the file handle */
    if (dev != INVALID_HANDLE_VALUE)
        CloseHandle(dev), dev = INVALID_HANDLE_VALUE;
    return 0;
}

int remote_handle64_invoke(remote_handle64 h, uint32_t sc, remote_arg *a)
{
    NPU_CALL *c;
    DWORD i, n, at = sizeof *c, need = 8, n_in = (sc >> 16) & 0xFF, n_out = (sc >> 8) & 0xFF;
    int rc = -1;
    if (n_in + n_out > NPU_ARGS || (sc & 0xFF))
        return -2;
    AcquireSRWLockExclusive(&lock);
    c = (NPU_CALL *)in_buf;
    memset(c, 0, sizeof *c);
    c->Handle = (unsigned)h, c->Method = (sc >> 24) & 31, c->Inputs = n_in, c->Outputs = n_out;
    for (i = 0; i < n_in + n_out; i++) {
        size_t len = a[i].buf.nLen;
        if (len > NPU_POOL)
            goto done;
        c->Length[i] = (unsigned)len;
        if (i < n_in) {
            if (at + len > ROOM)
                goto done;
            if (len)
                memcpy(in_buf + at, a[i].buf.pv, len);
            at += (DWORD)((len + 7) & ~(size_t)7);
        } else {
            need += (DWORD)((len + 7) & ~(size_t)7);
            if (need > ROOM)
                goto done;
        }
    }
    if (!DeviceIoControl(dev, NPU_IOCTL_CALL, in_buf, at, out_buf, need, &n, NULL)) {
        fprintf(stderr, "npu: call refused by the driver (error %lu)\n", GetLastError());
        goto done;
    }
    rc = *(int *)out_buf;
    if (!rc)
        for (i = n_in, at = 8; i < n_in + n_out; i++) {
            if (a[i].buf.nLen)
                memcpy(a[i].buf.pv, out_buf + at, a[i].buf.nLen);
            at += (DWORD)((a[i].buf.nLen + 7) & ~(size_t)7);
        }
done:
    ReleaseSRWLockExclusive(&lock);
    return rc;
}
