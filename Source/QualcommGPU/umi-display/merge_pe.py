"""merge_pe.py <qcdxkm8280.sys> <helper.sys> <out.sys>: appends our helper code to Qualcomm's GPU driver, so that one file does everything.
Nothing in Qualcomm's sections is changed. The helper image is kept in one piece (its code uses distances between its own sections) as two new sections: .umi (code) and .umid (data, imports, tables).
The import, exception and relocation tables are copied there and extended; the entry point becomes MergedEntry, which calls Qualcomm's own entry point (see umi-display.c).
"""

import sys, struct, pefile

A, B = (bytearray(open(x, 'rb').read()) for x in sys.argv[1:3])
pa, pb = pefile.PE(data=bytes(A)), pefile.PE(data=bytes(B))
D = pefile.DIRECTORY_ENTRY
u32 = lambda d, o: struct.unpack_from('<I', d, o)[0]
up = lambda v, a: (v + a - 1) & ~(a - 1)
END = up(max(s.VirtualAddress + s.Misc_VirtualSize for s in pa.sections), 0x1000)
T = pb.sections[0]
assert T.Name.startswith(b'.text') and T.VirtualAddress == 0x1000
DL = END - 0x1000
img = bytearray(pb.get_memory_mapped_image())
size = up(pb.OPTIONAL_HEADER.SizeOfImage, 0x1000)
img += bytes(size - len(img))
assert pb.OPTIONAL_HEADER.SectionAlignment == 0x1000
tend = up(T.VirtualAddress + T.Misc_VirtualSize, 0x1000)
dirA, dirB = pa.OPTIONAL_HEADER.DATA_DIRECTORY, pb.OPTIONAL_HEADER.DATA_DIRECTORY
mapped = lambda pe: bytes(pe.get_memory_mapped_image())
ma = mapped(pa)
# 1. addresses stored in the helper's data (relocations): move them, and collect them for the new table
base, relB = pa.OPTIONAL_HEADER.ImageBase - pb.OPTIONAL_HEADER.ImageBase, []
for blk in getattr(pb, 'DIRECTORY_ENTRY_BASERELOC', []):
    for e in blk.entries:
        if e.type == 0:
            continue
        assert e.type == 10, e.type
        v = struct.unpack_from('<Q', img, e.rva)[0]
        struct.pack_into('<Q', img, e.rva, v + base + DL)
        relB.append(e.rva + DL)
# 2. imports: descriptor, name table and address table entries hold RVAs
ib = b''
for d in pb.DIRECTORY_ENTRY_IMPORT:
    s = d.struct
    for tab in {s.OriginalFirstThunk, s.FirstThunk}:
        k = tab
        while v := struct.unpack_from('<Q', img, k)[0]:
            if not v >> 63:
                struct.pack_into('<Q', img, k, v + DL)
            k += 8
    ib += struct.pack('<5I', s.OriginalFirstThunk + DL, 0, 0, s.Name + DL, s.FirstThunk + DL)
ia = b''.join(
    struct.pack(
        '<5I',
        d.struct.OriginalFirstThunk,
        d.struct.TimeDateStamp,
        d.struct.ForwarderChain,
        d.struct.Name,
        d.struct.FirstThunk,
    )
    for d in pa.DIRECTORY_ENTRY_IMPORT
)
# 3. exception table: 8 bytes each on ARM64 (function, packed data or RVA of unwind data)
xa = ma[dirA[3].VirtualAddress :][: dirA[3].Size]
xb = b''
for o in range(dirB[3].VirtualAddress, dirB[3].VirtualAddress + dirB[3].Size, 8):
    f, w = struct.unpack_from('<2I', img, o)
    if not f:
        continue
    if not w & 3:  # unwind data may name a handler: none expected in this code
        assert not u32(img, w) >> 20 & 1, 'exception handler in helper'
        w += DL
    xb += struct.pack('<2I', f + DL, w)
# 4. relocations
ra = ma[dirA[5].VirtualAddress :][: dirA[5].Size]
rb = b''
for pg in sorted({r & ~0xFFF for r in relB}):
    e = [0xA000 | (r & 0xFFF) for r in sorted(relB) if r & ~0xFFF == pg]
    e += [0] * (len(e) & 1)
    rb += struct.pack('<2I', pg, 8 + 2 * len(e)) + struct.pack(f'<{len(e)}H', *e)
# 5. where the helper wants to know itself
exp = pb.DIRECTORY_ENTRY_EXPORT.symbols if hasattr(pb, 'DIRECTORY_ENTRY_EXPORT') else []
ENTRY = pb.OPTIONAL_HEADER.AddressOfEntryPoint
m = img.find(struct.pack('<Q', 0x4547524D494D55))
assert m > 0 and img.find(struct.pack('<Q', 0x4547524D494D55), m + 1) < 0
struct.pack_into('<2I', img, m + 8, ENTRY + DL, pa.OPTIONAL_HEADER.AddressOfEntryPoint)
data = bytearray(img[tend:size])
tab = {}
for k, v in (('imp', ia + ib + bytes(20)), ('exc', xa + xb), ('rel', ra + rb)):
    data += bytes(-len(data) % 16)
    tab[k] = (tend + DL + len(data), len(v))
    data += v
code = img[0x1000:tend]
# 6. write: two section headers fit in the free part of the header; drop the old signature
# calls in Qualcomm's code that go through a function of ours first (S_<address of the function> or a name)
SITES = {b'S_34EAF0': 0x34FB60, b'S_34E550': 0x34FB8C, b'S_350FB0': 0x3515A4, b'S_34C260': 0x3459F4, b'S_353670': 0x34F9C0}
rva = {e.name: e.address + DL for e in exp}
fo = lambda r: pa.get_offset_from_rva(r)
bl = lambda pc, to: 0x94000000 | (((to - pc) >> 2) & 0x3FFFFFF)
for name, site in SITES.items():
    assert u32(A, fo(site)) == bl(site, int(name[2:], 16)), name
    struct.pack_into('<I', A, fo(site), bl(site, rva[name]))
# 0x34F578: "smc" for the security program -> S_Secure(device), then on with the register clean-up at 0x34F5A4
assert u32(A, fo(0x34F598)) == 0xD4000003
struct.pack_into('<3I', A, fo(0x34F578), 0xAA1603E0, bl(0x34F57C, rva[b'S_Secure']), 0x14000000 | (0x34F5A4 - 0x34F580) >> 2)
so = pa.sections[0].get_file_offset()
n = pa.FILE_HEADER.NumberOfSections
assert so + 40 * (n + 2) <= pa.OPTIONAL_HEADER.SizeOfHeaders and not any(A[so + 40 * n : so + 40 * (n + 2)])
A = A[: max(s.PointerToRawData + s.SizeOfRawData for s in pa.sections)]
assert len(A) % 512 == 0
oh = pa.OPTIONAL_HEADER.get_file_offset()
hd = so + 40 * n
for nm, va, raw, ch in ((b'.umi', END, code, 0x68000020), (b'.umid', tend + DL, data, 0xC8000040)):
    vs = len(raw)
    raw = bytes(raw) + bytes(-len(raw) % 512)
    A[hd : hd + 40] = struct.pack('<8s6I2HI', nm, vs, va, len(raw), len(A), 0, 0, 0, 0, ch)
    A += raw
    hd += 40
struct.pack_into('<H', A, pa.FILE_HEADER.get_file_offset() + 2, n + 2)
struct.pack_into('<I', A, oh + 16, ENTRY + DL)
struct.pack_into('<I', A, oh + 56, up(tend + DL + len(data), 0x1000))
for i, v in ((1, tab['imp']), (3, tab['exc']), (4, (0, 0)), (5, tab['rel'])):
    struct.pack_into('<2I', A, oh + 112 + 8 * i, *v)
struct.pack_into('<I', A, oh + 64, 0)
pe = pefile.PE(data=bytes(A))
struct.pack_into('<I', A, oh + 64, pe.generate_checksum())
open(sys.argv[3], 'wb').write(A)
print(
    f'[+] helper code merged at {END:x}, entry {ENTRY + DL:x} -> Qualcomm {pa.OPTIONAL_HEADER.AddressOfEntryPoint:x}, {len(relB)} addresses, {len(xb) // 8} functions'
)
