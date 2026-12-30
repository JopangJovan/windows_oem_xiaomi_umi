"""Writes the 32-bit D3D11 and D3D12 drivers and shader compilers (ARM and x86) with the changes of wow32_650.py, signed. Used by build_render_only.py --wow."""
import subprocess
from pathlib import Path

import pefile
import wow32_650


def write(source, out, cert):
    for name, table in wow32_650.FILES.items():
        pe = pefile.PE(str(source / name), fast_load=True)
        data = bytearray(pe.__data__[:])
        text = pe.sections[0]
        end = text.VirtualAddress + text.Misc_VirtualSize
        for rva, old, new, _ in table:
            o = text.PointerToRawData + rva - text.VirtualAddress
            old, new = bytes.fromhex(old), bytes.fromhex(new)
            assert data[o : o + len(old)] == old, (name, hex(rva))
            data[o : o + len(new)] = new
            end = max(end, rva + len(new))
        assert end - text.VirtualAddress <= text.SizeOfRawData
        h = text.get_file_offset() + 8
        data[h : h + 4] = (end - text.VirtualAddress).to_bytes(4, 'little')  # the section now also covers the added code
        fixed = pefile.PE(data=bytes(data), fast_load=True)
        fixed.OPTIONAL_HEADER.CheckSum = fixed.generate_checksum()
        fixed.write('/tmp/p.dll')
        Path('/tmp/s.dll').unlink(missing_ok=True)  # osslsigncode does not overwrite
        subprocess.run(['osslsigncode', 'sign', *cert, '-in', '/tmp/p.dll', '-out', '/tmp/s.dll'], check=True, stdout=subprocess.DEVNULL)
        (out / name).write_bytes(Path('/tmp/s.dll').read_bytes())
        print('[+] 32-bit', name, len(table), 'changes')
    # x86 programs look for the compiler under this name next to the driver. Qualcomm's INF puts the ARM64-code version there only in SyChpe32; the plain
    # x86 file is unpatched (structured buffer reads came back wrong) and runs emulated.
    (out / 'qcdxx86compiler8280.dll').write_bytes((out / 'qcdxchpecompiler8280.dll').read_bytes())
