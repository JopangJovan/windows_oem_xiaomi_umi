#!/usr/bin/env python3
"""patch-mftenc.py in.dll out.dll mftcopy.obj: put the rewritten picture copy (mftcopy.s) into the encoder plugin."""
import struct, sys, pefile

# the function in qcvidencarm64xmfth2648280.dll of package 31.0.x (checked below): ARM64 copy and ARM64EC copy
COPIES = ((0x368a8, 0x36be0), (0xa0fd0, None))
d = bytearray(open(sys.argv[1], 'rb').read())
obj = open(sys.argv[3], 'rb').read()  # COFF object: take only the machine code of .text (llvm-objcopy -O binary keeps the headers)
machine, n, _, _, _, opt, _ = struct.unpack_from('<HHIIIHH', obj)
assert machine == 0xAA64 and opt == 0, 'not an ARM64 object file'
text = [s for s in (struct.unpack_from('<8sIIIIIIHHI', obj, 20 + 40 * i) for i in range(n)) if s[0].rstrip(b'\0') == b'.text']
assert len(text) == 1 and text[0][7] == 0, 'expected one .text without relocations'
code = obj[text[0][4]:text[0][4] + text[0][3]]
assert code[-4:] == bytes.fromhex('c0035fd6'), 'code does not end in ret'
p = pefile.PE(data=bytes(d), fast_load=True)
for start, end in COPIES:
    o = p.get_offset_from_rva(start)
    assert d[o:o + 4] == bytes.fromhex('7f2303d5'), 'not the expected function (no pacibsp at the start)'
    if end:
        assert d[p.get_offset_from_rva(end):][:4] == bytes.fromhex('57000780'), 'not the expected function end'
    ret = d.find(bytes.fromhex('ff2303d5c0035fd6'), o)  # autibsp, ret
    assert o < ret and len(code) <= ret - o, 'routine does not fit'
    d[o:o + len(code)] = code
    print('patched', len(code), 'bytes at', hex(start))
open(sys.argv[2], 'wb').write(d)
