/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* One reader at a time on the PMIC arbiter observer. umi-buttons and umi-battery both use it; without a lock each could
 * get the other's answer: battery level 0xff arrived as button status = "power and volume-down pressed", button status
 * 0x04/0x01 arrived as battery level. The lock is a named auto-reset event, created signaled by whichever driver comes
 * first. PASSIVE_LEVEL only. */
#pragma once
#include <ntddk.h>
static PKEVENT g_SpmiLock;
static HANDLE g_SpmiLockHandle;

static void SpmiLockOpen(void)
{
    UNICODE_STRING n;
    if (g_SpmiLock)
        return;
    RtlInitUnicodeString(&n, L"\\KernelObjects\\UmiSpmiObserver");
    g_SpmiLock = IoCreateSynchronizationEvent(&n, &g_SpmiLockHandle);
}

static void SpmiLockClose(void)
{
    if (g_SpmiLockHandle)
        ZwClose(g_SpmiLockHandle);
    g_SpmiLockHandle = NULL;
    g_SpmiLock = NULL;
}

/* FALSE = not obtained in time: the caller skips this read. */
static BOOLEAN SpmiLockTake(void)
{
    LARGE_INTEGER t;
    t.QuadPart = -100LL * 10000LL;
    if (!g_SpmiLock)
        return TRUE; /* could not be created: go on without it, the callers still check what they read */
    KeEnterCriticalRegion();
    if (KeWaitForSingleObject(g_SpmiLock, Executive, KernelMode, FALSE, &t) == STATUS_SUCCESS)
        return TRUE;
    KeLeaveCriticalRegion();
    return FALSE;
}

static void SpmiLockGive(void)
{
    if (!g_SpmiLock)
        return;
    KeSetEvent(g_SpmiLock, IO_NO_INCREMENT, FALSE);
    KeLeaveCriticalRegion();
}
