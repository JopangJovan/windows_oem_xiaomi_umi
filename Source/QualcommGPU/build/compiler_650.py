# Adreno 650 patches for qcdxarm64xcompiler8280.dll (shader compiler of 64-bit D3D11 and D3D12 programs): (address, original, new, reason)
# The compiler joins neighbouring reads from a read-only structured/raw buffer into one read that returns 2-4 values. The 660, 635 and 690
# can do that; the 650 returns only the first value and 0 for the rest (Mesa: has_isam_v is false for the 650). In Minecraft the water got
# the texture offset (1, 0, 0, 0) instead of (1, 1, 0.031, 0) and showed the first row of another texture as stripes. The compiler has its own
# switch "Disable Read Only Buffer vectorization"; this makes it always act as set. Test: gpu-port/d3dtest/matlk.exe (must equal " w", the software renderer).
_T = 'Shader compiler: read the values of a structured/raw buffer one by one (the 650 returns only the first value of a joined read)'
PATCHES = [
    (0x86F718, 0x350006A8, 0x14000035, _T + ', arm64 copy'),
    (0x1469164, 0x350006A8, 0x14000035, _T + ', arm64ec copy (x64 programs)'),
]
