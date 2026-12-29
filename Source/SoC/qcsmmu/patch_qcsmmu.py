#!/usr/bin/env python3
"""Patch Kona qcsmmu8250.sys (an 8180 build) for SM8250.
Its chip-info code reads the SC8180X JTAG ID at 0x03998010. On SM8250 that read raises an SError (bugcheck 0x124).
Return 0 instead: "unknown chip", which the driver itself maps to its default path (its table has no SM8250 entry)."""

import struct, sys

RVA_TO_OFF = 0x1000 - 0x400
PATCHES = [
    (0x3E9E8, 0xB9400115, 0x52800015, "ldr w21,[x8] -> mov w21,#0 (skip JTAG ID read)"),
    # ConfigurePRR (0x1b918): writing the PRR base (SMMU page 6 + 8) stalls the CPU on SM8250 as soon as qcdx8280 asks for it.
    # Report success without touching PRR_CFG or the per-context ACTLR.PRR bits. PRR is only needed for sparse/tiled resources.
    (0x1B9EC, 0x97FFDD35, 0x1400001D, "bl WritePrrBase -> b 0x1ba60 (skip PRR setup, return success)"),
    # AllocateVA (0x2d4d8) refuses contexts that are not attached yet (message 172). qcdx8280 reserves address space first and
    # attaches later. Reservation only uses the VA allocator made at context creation, so allow it. Map calls keep their check.
    (0x2D6E8, 0x54000360, 0x1400001B, "b.eq -> b 0x2d754 (allow VA reservation before attach)"),
]
# WriteTCR2 (0x128c0), called when a page table is attached: also write MAIR0/MAIR1 (context bank + 0x38 / + 0x3c).
# The driver writes them once when it creates the context, but they do not survive the later GPU power-up, so the
# memory types of all GPU pages were random power-on data. Same values as the driver's own function 0x210f8 (MAIR0 = 0x774447E4,
# MAIR1 = 0xEFFFF44F), except index 4 = 0xFF instead of 0x4F: SM8250 only looks into the CPU caches when the outer level is
# write-back too (Xiaomi's kernel uses 0xFF for shared pages). With 0x4F the CPU and the GPU read stale data.
MAIR_OLD = (
    0xA9BE7BFD,
    0x910003FD,
    0xF9000FE0,
    0x53001C28,
    0x390043E8,
    0xB90017E2,
    0xF9400FE8,
    0x9100A108,
    0x91006108,
    0x394043E9,
    0x2A0903E9,
    0xB9400108,
    0x0B090101,
    0xF9400FE9,
)
MAIR_NEW = (
    0xB9404008,
    0x0B210108,
    0xF9482809,
    0x8B083129,
    0x5288FC8A,
    0x72AEE88A,
    0x529E9FEB,
    0x72BDFFEB,
    0xD5033F9F,
    0xB900392A,
    0xB9003D2B,
    0xB9001122,
    0xD5033F9F,
    0xD65F03C0,
)
PATCHES += [
    (0x128C0 + 4 * k, a, b, "WriteTCR2: also set MAIR0/MAIR1") for k, (a, b) in enumerate(zip(MAIR_OLD, MAIR_NEW))
]
d = bytearray(open(sys.argv[1], 'rb').read())
for rva, old, new, why in PATCHES:
    o = rva - RVA_TO_OFF
    cur = struct.unpack_from('<I', d, o)[0]
    if cur == new:
        print(hex(rva), 'already patched')
        continue
    assert cur == old, (hex(rva), hex(cur))
    struct.pack_into('<I', d, o, new)
    print(hex(rva), why)
pe = struct.unpack_from('<I', d, 0x3C)[0]
sec = pe + 24 + 112 + 8 * 4
va, sz = struct.unpack_from('<II', d, sec)
if va:
    d = d[:va]
    struct.pack_into('<II', d, sec, 0, 0)  # drop the old signature; sign again afterwards
open(sys.argv[2], 'wb').write(d)
