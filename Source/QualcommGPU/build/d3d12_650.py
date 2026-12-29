# Adreno 650 patches for qcdx12arm64xum8280.dll: (address, original, new, reason), for the arm64 copy and the arm64ec copy (x64 programs)
N = 0xD503201F
_ROWS = [  # arm64, arm64ec, original (arm64[, arm64ec]), new (arm64[, arm64ec]), reason
    (
        0xC2EE0,
        0x215310,
        0x540007E0,
        0x1400003F,
        'Start without the D3D12 video engine. It only accepts SoC family 0x57 (SC8280XP); this phone reports 0x71 and the whole driver gave up with E_OUTOFMEMORY',
    ),
    (
        0x95D20,
        0x1DA8F0,
        0xB90CE41F,
        0x5280006B,
        '3 render units instead of 2 (also makes the colour/depth cache 3 x 64 KB). The replaced store wrote 0 to memory that is already 0',
    ),
    (
        0xB0EDC,
        0x1F9B2C,
        0x540005A1,
        N,
        'Shader compiler: let the 650 reach the next line instead of leaving the target unset (every pipeline failed with E_FAIL)',
    ),
    (0xB0EE0, 0x1F9B30, 0x5280A008, 0x52A0C0A8, 'Shader compiler: build for GPU 0x6050000 (Adreno 650)'),
    (0xB0EE4, 0x1F9B34, 0x72A0C068, N, 'Shader compiler: second half of the old target number, not needed'),
    (0x87B38, 0x18DC98, 0x540000C1, N, 'Reserve the colour/depth cache in tile memory on the 650 too'),
    (
        0x429D8,
        0x1D8328,
        0x540000E0,
        (0x52A0006D, 0x52A0006F),
        'RB_CCU_CNTL: cache size 0x30000 (3 x 64 KB) for the 650; it was 0',
    ),
    (0x429DC, 0x1D832C, 0x52805648, 0x14000007, 'RB_CCU_CNTL: skip the checks for other GPUs'),
    (
        0x40E10,
        0x18D070,
        (0x6B0E015F, 0x6B07015F),
        0x1400000B,
        'Wave sizes 64 to 128 as on the other Adreno 6xx GPUs (it reported 4)',
    ),
    (0x40E4C, 0x18D0AC, 0x531D712A, 0x0B09052A, 'Total wave lanes: 128 x 3 units = 384'),
    (0x40E7C, 0x18D0DC, 0xB9411668, 0x14000009, 'Skip settings meant for the Adreno 680/690 only'),
    (
        0x8A65C,
        0x1E0DEC,
        0x54000B48,
        0x14000010,
        'Hardware workarounds: use the list of the Adreno 635, the closest relative; the 650 got every workaround of every GPU',
    ),
    (0x428A8, 0x1D81F8, (0xB94645E8, 0xB94644C8), 0x5290000A, 'TPL1_DBG_ECO_CNTL = 0x01008000 (low half)'),
    (0x428AC, 0x1D81FC, 0x3206010A, 0x72A0200A, 'TPL1_DBG_ECO_CNTL = 0x01008000 (high half)'),
    (0x4272C, 0x1D807C, 0x52808008, 0x52800008, 'VPC_DBG_ECO_CNTL = 0x02000000'),
    (0x427AC, 0x1D80FC, 0x52820009, 0x52828009, 'SP_CHICKEN_BITS = 0x1400'),
    (0x427B4, 0x1D8104, (0x5282000D, 0x5282000F), (0x5282800D, 0x5282800F), 'SP_CHICKEN_BITS = 0x1400 (second copy)'),
    (
        0x41E90,
        0x1D774C,
        0x36000068,
        N,
        'Largest tile = 1024 x 1024. The 650 was missing in the list of chips, so the limit stayed 0, every tile layout came out as 0 x 0 and tiled passes hung the GPU (Minecraft, boot #191)',
    ),
    (
        0x7FEE4,
        0x19583C,
        0x54000080,
        N,
        'Never compress 24-bit depth (D24S8). The driver already did this for depth that shaders can read; now always, needed for the next line',
    ),
    (
        0x1E6D38,
        None,
        0x52801220,
        0x52800600,
        'Fill and copy D24S8 as ordinary RGBA8 (0x30) instead of the special format 0x91. With 0x91 the GPU could still apply the colour conversion of a playing video to the depth clear: 1 in 5 clears became 0x101010 and the frame stayed empty. One copy, shared by arm64 and x64',
    ),
    (
        0x8E7B8,
        0x1E4818,
        (0x370005A8, 0x37000648),
        N,
        'Tiling choice: Qualcomm skips its own "few or small draws -> draw directly" rules as soon as one draw blends, so a 42-vertex menu was drawn in 20 tiles with the whole picture loaded and stored. Use the rules for every pass (Minecraft Java: GPU 65 % -> 57 % at the same 60 fps)',
    ),
    (
        0x7FF50,
        0x1958A8,
        (0xB94BC662, 0xB94BC6A2),
        0x0A2B0D42,
        'Compressed depth also when the depth buffer was made as R32_FLOAT, which is what Mesa Dozen (Vulkan) does; D32/R32_TYPELESS already was. Only for depth buffers',
    ),
    (
        0x7FF68,
        0x1958C0,
        0x360801EB,
        0x1400000F,
        'Second half: the list of colour formats does not apply to depth buffers (GPU 57 % -> 50 %). Checked with d3dtest/z12.c',
    ),
    (0x74578, 0x199428, 0x321F0509, 0x32080109, 'SP_DBG_ECO_CNTL = 0x01200000, the value the D3D11 driver runs with'),
]
_g = lambda v, k: v[k] if isinstance(v, tuple) else v
PATCHES = [
    (r[k], _g(r[2], k), _g(r[3], k), f'{r[4]} ({n})')
    for k, n in ((0, 'arm64'), (1, 'arm64ec'))
    for r in _ROWS
    if r[k] is not None
]

# Compiler-made constant buffer (slot 18): six shader stages, one part that reserves room and one that writes
_SLOT18 = [
    (0x8B2F4, 0x540000E1, 0xD503201F, 'gate'),
    (0x8B2F8, 0xF9401688, 0xF9401E88, 'addr'),
    (0x8B370, 0x54000261, 0xD503201F, 'gate'),
    (0x8B374, 0xF9401689, 0xF9401E89, 'addr'),
    (0x8B37C, 0xB9403288, 0x52A00028, 'size'),
    (0x8B388, 0x528003C4, 0x52800484, 'slot'),
    (0x8B394, 0xB9403289, 0x52A00029, 'size'),
    (0x8C21C, 0x540000E1, 0xD503201F, 'gate'),
    (0x8C220, 0xF9401688, 0xF9401E88, 'addr'),
    (0x8C320, 0x54000261, 0xD503201F, 'gate'),
    (0x8C324, 0xF9401689, 0xF9401E89, 'addr'),
    (0x8C32C, 0xB9403288, 0x52A00028, 'size'),
    (0x8C338, 0x528003C4, 0x52800484, 'slot'),
    (0x8C344, 0xB9403289, 0x52A00029, 'size'),
    (0x918F8, 0x540000E1, 0xD503201F, 'gate'),
    (0x918FC, 0xF9401688, 0xF9401E88, 'addr'),
    (0x91A4C, 0x54000261, 0xD503201F, 'gate'),
    (0x91A50, 0xF9401689, 0xF9401E89, 'addr'),
    (0x91A58, 0xB9403288, 0x52A00028, 'size'),
    (0x91A64, 0x528003C4, 0x52800484, 'slot'),
    (0x91A70, 0xB9403289, 0x52A00029, 'size'),
    (0x92A1C, 0x540000E1, 0xD503201F, 'gate'),
    (0x92A20, 0xF9401688, 0xF9401E88, 'addr'),
    (0x92B10, 0x54000261, 0xD503201F, 'gate'),
    (0x92B14, 0xF9401689, 0xF9401E89, 'addr'),
    (0x92B1C, 0xB9403288, 0x52A00028, 'size'),
    (0x92B28, 0x528003C4, 0x52800484, 'slot'),
    (0x92B34, 0xB9403289, 0x52A00029, 'size'),
    (0x93E48, 0x540000E1, 0xD503201F, 'gate'),
    (0x93E4C, 0xF9401688, 0xF9401E88, 'addr'),
    (0x93F74, 0x54000261, 0xD503201F, 'gate'),
    (0x93F78, 0xF9401689, 0xF9401E89, 'addr'),
    (0x93F80, 0xB9403288, 0x52A00028, 'size'),
    (0x93F8C, 0x528003C4, 0x52800484, 'slot'),
    (0x93F98, 0xB9403289, 0x52A00029, 'size'),
    (0x94A80, 0x540000E1, 0xD503201F, 'gate'),
    (0x94A84, 0xF9401688, 0xF9401E88, 'addr'),
    (0x94B64, 0x54000261, 0xD503201F, 'gate'),
    (0x94B68, 0xF9401689, 0xF9401E89, 'addr'),
    (0x94B70, 0xB9403288, 0x52A00028, 'size'),
    (0x94B7C, 0x528003C4, 0x52800484, 'slot'),
    (0x94B88, 0xB9403289, 0x52A00029, 'size'),
    (0x1DB8C8, 0x540000E1, 0xD503201F, 'gate'),
    (0x1DB8CC, 0xF9401668, 0xF9401E68, 'addr'),
    (0x1DB9CC, 0x54000261, 0xD503201F, 'gate'),
    (0x1DB9D0, 0xF9401669, 0xF9401E69, 'addr'),
    (0x1DB9D8, 0xB9403268, 0x52A00028, 'size'),
    (0x1DB9E4, 0x528003C4, 0x52800484, 'slot'),
    (0x1DB9F0, 0xB9403269, 0x52A00029, 'size'),
    (0x1DC480, 0x540000E1, 0xD503201F, 'gate'),
    (0x1DC484, 0xF9401668, 0xF9401E68, 'addr'),
    (0x1DC564, 0x54000261, 0xD503201F, 'gate'),
    (0x1DC568, 0xF9401669, 0xF9401E69, 'addr'),
    (0x1DC570, 0xB9403268, 0x52A00028, 'size'),
    (0x1DC57C, 0x528003C4, 0x52800484, 'slot'),
    (0x1DC588, 0xB9403269, 0x52A00029, 'size'),
    (0x1DD4CC, 0x540000E1, 0xD503201F, 'gate'),
    (0x1DD4D0, 0xF9401668, 0xF9401E68, 'addr'),
    (0x1DD5F8, 0x54000261, 0xD503201F, 'gate'),
    (0x1DD5FC, 0xF9401669, 0xF9401E69, 'addr'),
    (0x1DD604, 0xB9403268, 0x52A00028, 'size'),
    (0x1DD610, 0x528003C4, 0x52800484, 'slot'),
    (0x1DD61C, 0xB9403269, 0x52A00029, 'size'),
    (0x1DDFE0, 0x540000E1, 0xD503201F, 'gate'),
    (0x1DDFE4, 0xF9401668, 0xF9401E68, 'addr'),
    (0x1DE05C, 0x54000261, 0xD503201F, 'gate'),
    (0x1DE060, 0xF9401669, 0xF9401E69, 'addr'),
    (0x1DE068, 0xB9403268, 0x52A00028, 'size'),
    (0x1DE074, 0x528003C4, 0x52800484, 'slot'),
    (0x1DE080, 0xB9403269, 0x52A00029, 'size'),
    (0x1DF5F8, 0x540000E1, 0xD503201F, 'gate'),
    (0x1DF5FC, 0xF9401668, 0xF9401E68, 'addr'),
    (0x1DF6EC, 0x54000261, 0xD503201F, 'gate'),
    (0x1DF6F0, 0xF9401669, 0xF9401E69, 'addr'),
    (0x1DF6F8, 0xB9403268, 0x52A00028, 'size'),
    (0x1DF704, 0x528003C4, 0x52800484, 'slot'),
    (0x1DF710, 0xB9403269, 0x52A00029, 'size'),
    (0x1E0B0C, 0x540000E1, 0xD503201F, 'gate'),
    (0x1E0B10, 0xF9401668, 0xF9401E68, 'addr'),
    (0x1E0C60, 0x54000261, 0xD503201F, 'gate'),
    (0x1E0C64, 0xF9401669, 0xF9401E69, 'addr'),
    (0x1E0C6C, 0xB9403268, 0x52A00028, 'size'),
    (0x1E0C78, 0x528003C4, 0x52800484, 'slot'),
    (0x1E0C84, 0xB9403269, 0x52A00029, 'size'),
]
_R18 = {
    'gate': 'Large lookup tables in shaders: run the routine that tells the GPU where a constant buffer is (it was only used in the old "legacy" mode)',
    'addr': "... for the table the compiler made (+0x38) instead of the shader's own immediate buffer (+0x28)",
    'size': '... size 64 KB (the driver does not keep the real size)',
    'slot': '... in constant buffer slot 18, where shaders built for the 650 read it, instead of 15 (the code takes twice the number: 36 instead of 30). Without this the GPU followed an old pointer: page fault and BSOD while a Minecraft world loaded (boots #226, #228)',
}
PATCHES += [(r, o, n, f"{_R18[k]} ({'arm64' if r < 0x14A000 else 'arm64ec'})") for r, o, n, k in _SLOT18]

# Compressed texture arrays with large layers (found while looking for the Minecraft water stripes; those had another cause, see compiler_650.py): the driver keeps the compression flags of
# each layer next to its pixels, so the flag step from layer to layer is the whole layer size / 64. The texture descriptor has 17 bits
# for it; the 2048 x 2048 shadow map needs 0x20400 (18 bits), so layers 1 and 2 were decoded with the wrong flags. The driver's other
# layout (all flags together, bit 16 of +0x14, used for mipmaps and 3D textures) has a small step: use it for every array.
_b = lambda at, to, c=None: (
    (0x14000000 | (to - at >> 2 & 0x3FFFFFF)) if c is None else (0x54000000 | (to - at >> 2 & 0x7FFFF) << 5 | c)
)


def _arrays(at, cave, w, name):  # at: ldr w8,[x19,#0x10]; w: register with the depth of a 3D texture
    o, a = at + 0x20, at + 0x28
    EQ, HI, LS = 0, 8, 9
    t = f'Compressed texture arrays: keep the flags of all layers together ({name})'
    new = [
        (at, 0xB9401268, 0x2945AA68),
        (at + 4, 0x7100111F, 0x7100051F),
        (at + 8, 0x7A410804 | w << 5, 0x7A419942),
        (at + 0xC, _b(at + 0xC, o, HI), _b(at + 0xC, cave, HI)),
        (at + 0x10, 0xB9402E68, 0xB9401268),
        (at + 0x14, 0x120F7989, 0x7100111F),
        (at + 0x18, 0x7100051F, 0x7A410800 | w << 5),
        (at + 0x1C, _b(at + 0x1C, at + 0x2C, LS), _b(at + 0x1C, a, LS)),
    ]
    # cave: mipmaps as before; arrays only when it is not a video format (NV12/P010, bit 10), whose own layout code lacks this mode
    old = [0x72A00A08, 0x6B08015F, None, None, None]
    code = [0x7216019F, _b(cave + 4, o, EQ), 0x7100051F, _b(cave + 0xC, o, HI), _b(cave + 0x10, a)]
    return [(r, x, n, t) for r, x, n in new] + [
        (cave + 4 * i, old[i], c, t + ', extra check in unused code') for i, c in enumerate(code)
    ]


_new = _arrays(0x7F800, 0x429E0, 26, 'arm64') + _arrays(0x195158, 0x1D8330, 21, 'arm64ec')
_old = {
    0x429E8: 0x54000081,
    0x429EC: 0x52A0010D,
    0x429F0: 0x14000002,
    0x1D8338: 0x54000081,
    0x1D833C: 0x52A0010F,
    0x1D8340: 0x14000002,
}
PATCHES += [(r, _old.get(r, o), n, t) for r, o, n, t in _new]

# D3D12 video decoding (build option --d3d12video): start the video engine on this phone instead of leaving it out, and offer only H.264, the one format the phone's signed video firmware
# decodes correctly for Windows (HEVC: partly green; VP9: no code in the firmware). Without the engine the driver still offered all five formats, and a program that picked one failed.
_ENGINE = {0xC2EE0, 0x215310}
VIDEO12 = [p for p in PATCHES if p[0] not in _ENGINE] + [
    (r[k], o, n, f'{t} ({a})')
    for k, a in ((0, 'arm64'), (1, 'arm64ec'))
    for r, o, n, t in (
        (
            (0xC2EF8, 0x215328),
            0x540001C0,
            0x1400000E,
            'D3D12 video engine: start it on every chip, not only on SoC family 0x57 (SC8280XP)',
        ),
        (
            (0xC028C, 0x216344),
            0x7100251F,
            0x7100069F,
            'D3D12 video formats: is it H.264 (number 1)? Replaces a "list full" check that one entry cannot reach',
        ),
        ((0xC0290, 0x216348), 0x540000E2, 0x54000461, 'D3D12 video formats: leave out everything else'),
    )
]
# TEST ONLY (--d3d12hevc): also offer H.265 (number 3) in D3D12
VIDEO12_HEVC = [(r, o, {0x7100069F: 0x71000E9F, 0x54000461: 0x54000468}.get(n, n), t) for r, o, n, t in VIDEO12]
# --d3d12all: with the video translation layer the driver's own format list works, so its check stays unpatched
VIDEO12_ALL = [p for p in VIDEO12 if 'video formats' not in p[3]]
