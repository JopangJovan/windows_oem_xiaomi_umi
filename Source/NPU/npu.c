/* npu.exe: speed and correctness test for the compute DSP. Multiplies random matrices on the DSP and checks every result on the processor. */
#include <windows.h>
#include <stdio.h>
#include "npu.h"

static BYTE A[64 * 256], B[256 * 128], In[sizeof(NPU_CALL) + 16 + sizeof A + sizeof B], Out[8 + 16 + 64 * 512];
static DWORD Ref[64 * 128];

int main(void)
{
    HANDLE h = CreateFileW(L"\\\\.\\cdsprpc", GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    NPU_INFO info = {0};
    NPU_CALL *c = (NPU_CALL *)In;
    DWORD n, id = 0, *w, seed = GetTickCount(), lv, total = 0;
    static const DWORD level[3] = {1, 4, 6};
    if (h == INVALID_HANDLE_VALUE) {
        printf("no NPU driver (error %lu)\n", GetLastError());
        return 1;
    }
    if (!DeviceIoControl(h, NPU_IOCTL_OPEN, "umi_npu", 8, &id, 4, &n, NULL)) {
        printf("program not loaded (error %lu), see C:\\Windows\\Temp\\qcadsprpc.log\n", GetLastError());
        return 1;
    }
    DeviceIoControl(h, NPU_IOCTL_INFO, NULL, 0, &info, sizeof info, &n, NULL);
    printf("DSP running, started in %u ms\n", info.StartMs);
    for (n = 0; n < sizeof A; n++)
        A[n] = (BYTE)((seed = seed * 1664525u + 1013904223u) >> 24);
    for (n = 0; n < sizeof B; n++)
        B[n] = (BYTE)((seed = seed * 1664525u + 1013904223u) >> 24);
    for (DWORD i = 0; i < 64; i++)
        for (DWORD j = 0; j < 128; j++)
            for (DWORD k = 0; k < 256; k++)
                Ref[i * 128 + j] += (DWORD)A[i * 256 + k] * B[(k / 4) * 512 + j * 4 + (k & 3)];
    for (lv = 0; lv < 3; lv++) {
        DWORD bad = 0, t;
        ZeroMemory(In, sizeof In); /* clock level */
        c->Handle = id, c->Method = 0, c->Inputs = 1, c->Outputs = 1, c->Length[0] = 4, c->Length[1] = 8;
        w = (DWORD *)(c + 1);
        w[0] = level[lv];
        if (!DeviceIoControl(h, NPU_IOCTL_CALL, In, sizeof *c + 8, Out, 16, &n, NULL) || *(DWORD *)Out) {
            printf("clock level %lu failed (error %lu, result %lx)\n", level[lv], GetLastError(), *(DWORD *)Out);
            return 1;
        }
        ZeroMemory(In, sizeof In); /* 500 x (64x256 * 256x128) */
        c->Handle = id, c->Method = 1, c->Inputs = 3, c->Outputs = 2;
        c->Length[0] = 12, c->Length[1] = sizeof A, c->Length[2] = sizeof B, c->Length[3] = 16, c->Length[4] = 64 * 512;
        w = (DWORD *)(c + 1);
        w[0] = 64, w[1] = 256, w[2] = 500;
        CopyMemory((BYTE *)(c + 1) + 16, A, sizeof A);
        CopyMemory((BYTE *)(c + 1) + 16 + sizeof A, B, sizeof B);
        t = GetTickCount();
        if (!DeviceIoControl(h, NPU_IOCTL_CALL, In, sizeof In, Out, sizeof Out, &n, NULL) || *(DWORD *)Out) {
            printf("matrix job failed (error %lu, result %lx)\n", GetLastError(), *(DWORD *)Out);
            return 1;
        }
        t = GetTickCount() - t;
        for (DWORD i = 0; i < 64 * 128; i++)
            bad += ((DWORD *)(Out + 24))[i] != Ref[i];
        total += bad;
        n = *(DWORD *)(Out + 8); /* microseconds on the DSP */
        printf("clock level %lu: %.1f billion multiplications/s, %lu us (%lu ms with the call), %lu of 8192 results wrong\n", level[lv],
               n ? 500.0 * 64 * 256 * 128 / n / 1000 : 0.0, n, t, bad);
    }
    ZeroMemory(In, sizeof In);
    c->Handle = id, c->Method = 2; /* vector unit off */
    DeviceIoControl(h, NPU_IOCTL_CALL, In, sizeof *c, Out, 8, &n, NULL);
    CloseHandle(h);
    printf(total ? "FAILED\n" : "GOOD\n");
    return total != 0;
}
