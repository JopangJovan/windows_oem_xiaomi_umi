/* The date at start-up. The UEFI gives Windows no time, so it starts in 2022 until the network corrects it. The PM8150's clock counts
 * seconds through every restart (it cannot be set from here, and Android keeps its own offset), so this keeps "Windows time minus
 * that counter" in the service's Parameters key while the date is right, and sets the date from it at the next start. */
#define PPID_PM8150_RTC 0x060u /* PM8150 (SID 0) peripheral 0x60 */
#define REG_RTC_CTRL    0x46u  /* bit 7 = counting */
#define REG_RTC_READ    0x48u  /* seconds, 4 bytes */
#define RTC_UNIT        10000000LL
#define RTC_EARLIEST    134116128000000000LL /* 2026-01-01: an earlier date is not a real one */

typedef NTSTATUS(NTAPI *PFN_SETTIME)(PLARGE_INTEGER, PLARGE_INTEGER);

static BOOLEAN RtcSeconds(PBATT_CTX c, ULONG *out)
{
    UCHAR ctrl = 0;
    ULONG a = 0, b = 0;
    if (!NT_SUCCESS(SpmiReadByte(c, PPID_PM8150_RTC, REG_RTC_CTRL, &ctrl)) || !(ctrl & 0x80))
        return FALSE;
    for (int i = 0; i < 3; i++) { /* read twice: the counter can carry between the bytes of one read */
        if (!NT_SUCCESS(SpmiReadBurst(c, PPID_PM8150_RTC, REG_RTC_READ, (UCHAR *)&a, 4)) ||
            !NT_SUCCESS(SpmiReadBurst(c, PPID_PM8150_RTC, REG_RTC_READ, (UCHAR *)&b, 4)))
            return FALSE;
        if (b - a <= 1) {
            *out = b;
            return TRUE;
        }
    }
    return FALSE;
}

/* start = set the date from the saved values; else save them from the date */
static void RtcClock(PBATT_CTX c, BOOLEAN start)
{
    DECLARE_CONST_UNICODE_STRING(nOffset, L"RtcOffset");
    DECLARE_CONST_UNICODE_STRING(nSeen, L"RtcSeen");
    LARGE_INTEGER now, t;
    LONG64 offset = 0, seen = 0;
    ULONG rtc, len = 0, type = 0;
    WDFKEY key;
    if (!RtcSeconds(c, &rtc) || !NT_SUCCESS(WdfDriverOpenParametersRegistryKey(WdfGetDriver(), KEY_READ | KEY_WRITE,
                                                                             WDF_NO_OBJECT_ATTRIBUTES, &key)))
        return;
    BOOLEAN have = NT_SUCCESS(WdfRegistryQueryValue(key, &nOffset, sizeof offset, &offset, &len, &type)) && type == REG_QWORD &&
                   NT_SUCCESS(WdfRegistryQueryValue(key, &nSeen, sizeof seen, &seen, &len, &type)) && type == REG_QWORD;
    KeQuerySystemTime(&now);
    if (start) {
        t.QuadPart = offset + (LONG64)rtc * RTC_UNIT;
        /* earlier than the last date seen = the counter started again from zero (battery removed) */
        if (have && t.QuadPart > RTC_EARLIEST && t.QuadPart > seen - 60 * RTC_UNIT &&
            (t.QuadPart - now.QuadPart > 60 * RTC_UNIT || now.QuadPart - t.QuadPart > 60 * RTC_UNIT)) {
            UNICODE_STRING fn;
            RtlInitUnicodeString(&fn, L"ZwSetSystemTime");
            PFN_SETTIME set = (PFN_SETTIME)MmGetSystemRoutineAddress(&fn);
            NTSTATUS st = set ? set(&t, NULL) : STATUS_PROCEDURE_NOT_FOUND;
            BattLog("rtc: date set from the PMIC clock (%u s), moved %lld s, st=0x%x\n", rtc,
                    (t.QuadPart - now.QuadPart) / RTC_UNIT, (ULONG)st);
        } else {
            BattLog("rtc: date kept (clock %u s, saved=%u)\n", rtc, have ? 1u : 0u);
        }
    } else if (now.QuadPart > RTC_EARLIEST) {
        LONG64 want = now.QuadPart - (LONG64)rtc * RTC_UNIT;
        if (!have || want - offset > 2 * RTC_UNIT || offset - want > 2 * RTC_UNIT || now.QuadPart - seen > 600 * RTC_UNIT) {
            WdfRegistryAssignValue(key, &nOffset, REG_QWORD, sizeof want, &want);
            WdfRegistryAssignValue(key, &nSeen, REG_QWORD, sizeof now.QuadPart, &now.QuadPart);
        }
    }
    WdfRegistryClose(key);
}
