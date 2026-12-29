/* DEBUG ONLY: make PS_HOLD resets WARM (PM8150 PON 0x85A=1, enable in 0x85B bit7) so DDR/ramoops survives a crash.
 * Same sequence as Linux qpnp_pon_reset_config(). SPMI arbiter v5, EE 0. Returns 0 or a step number on failure. */
static ULONG wr_xfer(volatile UCHAR *ch, ULONG opc, ULONG reg, ULONG *val)
{
    if (opc == 0)
        WRITE_REGISTER_ULONG((PULONG)(ch + 0x10), *val);
    WRITE_REGISTER_ULONG((PULONG)(ch + 0x00), (opc << 27) | ((reg & 0xff) << 4)); /* 1 byte */
    for (int i = 0; i < 1000; ++i) {
        ULONG s = READ_REGISTER_ULONG((PULONG)(ch + 0x08));
        if (s & 1) {
            if (s & 0xE)
                return 1;
            if (opc == 1)
                *val = READ_REGISTER_ULONG((PULONG)(ch + 0x18)) & 0xff;
            return 0;
        }
        KeStallExecutionProcessor(1);
    }
    return 2;
}

static ULONG umi_set_warm_reset(ULONG *before, ULONG *after)
{
    PHYSICAL_ADDRESS a;
    ULONG apid = ~0u, rc = 10, v, c1, c2;
    a.QuadPart = 0x0C440000;
    volatile UCHAR *core = MmMapIoSpaceEx(a, 0x2000, PAGE_READWRITE | PAGE_NOCACHE);
    a.QuadPart = 0x0C40A000;
    volatile UCHAR *cnfg = MmMapIoSpaceEx(a, 0x2000, PAGE_READWRITE | PAGE_NOCACHE);
    volatile UCHAR *ch = NULL, *ob = NULL;
    if (!core || !cnfg)
        goto out;
    for (ULONG n = 0; 0x900 + 4 * n < 0x1100; ++n) {
        v = READ_REGISTER_ULONG((PULONG)(core + 0x900 + 4 * n));
        if (v && ((v >> 8) & 0xFFF) == 0x008 && (READ_REGISTER_ULONG((PULONG)(cnfg + 0x700 + 4 * n)) & 7) == 0)
            apid = n;
    }
    rc = 11;
    if (apid == ~0u)
        goto out;
    a.QuadPart = 0x0C600000 + 0x10000ull * apid;
    ch = MmMapIoSpaceEx(a, 0x1000, PAGE_READWRITE | PAGE_NOCACHE);
    a.QuadPart = 0x0E600000 + (0x80ull * apid & ~0xFFFull);
    ob = MmMapIoSpaceEx(a, 0x1000, PAGE_READWRITE | PAGE_NOCACHE);
    rc = 12;
    if (!ch || !ob)
        goto out;
    volatile UCHAR *o = ob + (0x80 * apid & 0xFFF);
    rc = 13;
    if (wr_xfer(o, 1, 0x5A, &c1) || wr_xfer(o, 1, 0x5B, &c2))
        goto out;
    *before = c1 << 8 | c2;
    v = c2 & ~0x80u;
    rc = 14;
    if (wr_xfer(ch, 0, 0x5B, &v))
        goto out;
    KeStallExecutionProcessor(500);
    v = (c1 & ~0xFu) | 1;
    rc = 15;
    if (wr_xfer(ch, 0, 0x5A, &v))
        goto out;
    v = c2 | 0x80;
    rc = 16;
    if (wr_xfer(ch, 0, 0x5B, &v))
        goto out;
    rc = 17;
    if (wr_xfer(o, 1, 0x5A, &c1) || wr_xfer(o, 1, 0x5B, &c2))
        goto out;
    *after = c1 << 8 | c2;
    rc = (*after & 0xF8F) == ((1 << 8) | (*after & 0x0F) | 0x80) ? 0 : 18;
out:
    if (ob)
        MmUnmapIoSpace((PVOID)ob, 0x1000);
    if (ch)
        MmUnmapIoSpace((PVOID)ch, 0x1000);
    if (cnfg)
        MmUnmapIoSpace((PVOID)cnfg, 0x2000);
    if (core)
        MmUnmapIoSpace((PVOID)core, 0x2000);
    return rc;
}
