#!/usr/bin/env python3
"""Fixes WoA's CellularLineAdapter.dll for the phone service of Windows build 22621.

That service asks every line provider for the cellular factory (IID 85fa6a70-...) and crashes when
none has it. The adapter wraps the real provider but does not pass this request on. The same change
as source is in line_adapter.patch.

usage: patch_line_adapter.py ORIGINAL.dll PATCHED.dll     (needs clang, llvm-objcopy and pefile)
"""
import hashlib, os, struct, subprocess, sys, tempfile
import pefile

QUERY_END = 0x41A8          # Factory::QueryInterface, "not one of mine": str xzr, [x20]
CAVE = 0x4F750              # free space behind the last function of .text
SHA256 = '611f348a2c1b819c0c68b03fd9eb44c8729498a29eecd3fa4658e491afdf9df8'

ASM = '''
.text
.org 0x1120
compare:
.org 0x21260
create_provider:
.org 0x%x
    str   xzr, [x20]
    movz  x2, #0x10
    adr   x1, iid
    mov   x0, x21
    bl    compare
    cbnz  w0, 2f
    ldr   x0, [x19, #0x10]
    cbnz  x0, 1f
    add   x0, x19, #0x10
    bl    create_provider
    tbnz  w0, #31, 3f
    ldr   x0, [x19, #0x10]
1:  ldr   x9, [x0]
    ldr   x9, [x9]
    mov   x1, x21
    mov   x2, x20
    blr   x9
    b     3f
2:  movz  w0, #0x4002
    movk  w0, #0x8000, lsl #16
3:  ldp   x29, x30, [sp], #0x10
    ldr   x21, [sp, #0x10]
    ldp   x19, x20, [sp], #0x20
    ret
.balign 4
iid: .word 0x85fa6a70
     .hword 0x4f13, 0x49a5
     .byte 0xa4, 0x40, 0x31, 0x89, 0xfb, 0x53, 0x28, 0x36
end:
''' % CAVE

data = open(sys.argv[1], 'rb').read()
if hashlib.sha256(data).hexdigest() != SHA256:
    sys.exit('this is not the CellularLineAdapter.dll the patch was made for')
pe = pefile.PE(data=data)
text = pe.sections[0]
with tempfile.TemporaryDirectory() as d:
    s, o, b = (os.path.join(d, n) for n in ('a.s', 'a.o', 'a.bin'))
    open(s, 'w').write(ASM)
    subprocess.check_call(['clang', '--target=aarch64-linux-gnu', '-c', s, '-o', o])
    subprocess.check_call(['llvm-objcopy', '-O', 'binary', '-j', '.text', o, b])
    code = open(b, 'rb').read()[CAVE:]

out = bytearray(data)
at = pe.get_offset_from_rva(QUERY_END)
assert out[at:at + 4] == bytes.fromhex('9f0200f9')
cave = CAVE - text.VirtualAddress + text.PointerToRawData
assert cave + len(code) <= text.PointerToRawData + text.SizeOfRawData
assert not any(out[cave:cave + len(code)])
out[cave:cave + len(code)] = code
struct.pack_into('<I', out, at, 0x14000000 | (CAVE - QUERY_END) >> 2)
struct.pack_into('<I', out, text.get_field_absolute_offset('Misc_VirtualSize'),
                 CAVE - text.VirtualAddress + len(code))
# The old signature no longer fits; the package gets a new one.
entry = pe.OPTIONAL_HEADER.DATA_DIRECTORY[4]
start = entry.VirtualAddress
struct.pack_into('<II', out, entry.get_file_offset(), 0, 0)
if start:
    del out[start:]
pe = pefile.PE(data=bytes(out))
pe.OPTIONAL_HEADER.CheckSum = pe.generate_checksum()
pe.write(sys.argv[2])
print('patched,', len(code), 'bytes added')
