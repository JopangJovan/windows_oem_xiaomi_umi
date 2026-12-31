#!/usr/bin/env python3
"""patch-mftenc.py in.dll out.dll mftcopy.obj: put the rewritten picture copy (mftcopy*.s) into an encoder plugin.
The object file must be the one for the plugin's processor (ARM64, x86 or ARM32)."""
import struct, sys, uuid, pefile

d = bytearray(open(sys.argv[1], 'rb').read())
p = pefile.PE(data=bytes(d))
obj = open(sys.argv[3], 'rb').read()  # COFF object: take only the machine code of .text (llvm-objcopy -O binary keeps the headers)
machine, n, _, _, _, opt, _ = struct.unpack_from('<HHIIIHH', obj)
assert machine == p.FILE_HEADER.Machine or machine == 0xAA64 and p.FILE_HEADER.Machine == 0xAA64 and opt == 0, 'wrong object file'
text = [s for s in (struct.unpack_from('<8sIIIIIIHHI', obj, 20 + opt + 40 * i) for i in range(n)) if s[0].rstrip(b'\0') == b'.text']
assert len(text) == 1 and text[0][7] == 0, 'expected one .text without relocations'
code = obj[text[0][4]:text[0][4] + text[0][3]]

# the copy function(s) per plugin; the H.265 plugin is the same code a little further on. {machine: (H.264, H.265, first bytes)}
AT = {
    0xAA64: ((0x368a8, 0xa0fd0), (0x368d8, 0xa0ff0), '7f2303d5'),  # ARM64 copy and ARM64EC copy (x64 programs)
    0x014C: ((0x2b9b0,), (0x2ba10,), '558bec83'),
    0x01C4: ((0x28ca4,), (0x28cec,), '2de9f04f'),
}
h264, h265, head = AT[p.FILE_HEADER.Machine]
relocs = [e for b in getattr(p, 'DIRECTORY_ENTRY_BASERELOC', []) for e in b.entries if e.type]
for start in h265 if 'hevc' in sys.argv[1] else h264:
    o = p.get_offset_from_rva(start)
    assert d[o:o + 4] == bytes.fromhex(head), 'not the expected function'
    d[o:o + len(code)] = code
    # load-time address fixups of the old code must not change the new code (32-bit plugins)
    for e in relocs:
        if start - 7 <= e.rva < start + len(code):
            struct.pack_into('<H', d, e.struct.get_file_offset(), 0)
    print('patched', len(code), 'bytes at', hex(start))


def rename(guid, count, what):
    """Change an interface or attribute name the plugin looks for, so that it no longer finds it."""
    b = uuid.UUID(guid).bytes_le
    assert d.count(b) == count, 'expected %s %d time(s)' % (what, count)
    while b in d:
        d[d.find(b)] ^= 0xFF


# The plugin must not use the Direct3D device itself: with its own graphics path active, Windows' recording pipeline
# resets the phone, with or without a video decoder running. It still says it takes a device (without that the pipeline
# stalls on decoder pictures); it just no longer recognises the device it is handed.
rename('eb533d5d-2db6-40f8-97a9-494692014f07', 1, 'IMFDXGIDeviceManager')
# Without the device it cannot use its texture path, so it must not see a picture as a texture either: it then locks every
# picture as plain memory, which Windows does for textures too.
rename('e7174cfa-1c9e-48b1-8866-626226bfc258', 2 if p.FILE_HEADER.Machine == 0xAA64 else 1, 'IMFDXGIBuffer')
# The Camera app asks for two B-frames (AVEncMPVDefaultBPictureCount); once that is set the plugin refuses every
# output format and Windows encodes on the CPU instead. Unknown to the plugin, the property is reported as unsupported
# and the app leaves it out.
rename('8d390aac-dc5c-4200-b57f-814d04babab2', 1, 'AVEncMPVDefaultBPictureCount')
open(sys.argv[2], 'wb').write(d)
