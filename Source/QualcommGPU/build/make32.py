#!/usr/bin/env python3
"""Builds the change tables of the 32-bit D3D11 and D3D12 drivers (ARM and x86) and their shader compilers for the Adreno 650 (inside umi-woa-dev, workspace at /ws).
The x86 files hold ARM64 instructions (Windows calls this CHPE).

Every entry: address, the original instructions (checked), the new instructions, the reason, the same change in the 64-bit driver (PATCHES.md).
"s+0x..." is an address in the driver. The result is wow32_650.py: (address, old bytes, new bytes, reason).
"""
import re
import subprocess
from pathlib import Path

HERE = Path('/ws/gpu-port/a690/port32')
TILE = 'First tile width tried: window width rounded up to a multiple of the step by division (the original mask only works for powers of two)'
FORMAT = 'Fill and copy D24S8 as ordinary RGBA8 (0x30) instead of the special format 0x91'
CCU = 'Take 3 x 64 KB of tile memory for the colour/depth cache'
BASE = 'Buffers in tile memory start at multiples of 0x3000 (3 render units), by division; the mask only works for powers of two and tiled drawing hung the GPU (helper written as a loop over the 10 buffers, as in the 64-bit driver)'
CAVE = 0xEA1AC  # free space behind the last function, in the same memory page

ARM_D3D11 = [
    (0x691BE, 'bne #0x691e8', 'nop', 'Compile shaders for GPU 0x6050000 (650). It was left unset, so draws had no shader (D033)'),
    (0x692A4, None, '.word 0x6050000', 'Compile shaders for GPU 0x6050000 (650), value (D033)'),
    (0x5F0FE, 'mov.w lr, #2; str.w lr, [r0, r3]', 'movs r4, #3; str r4, [r0, r3]; mov.w lr, #2', 'Default render-unit count 2 -> 3 (D029-D032)'),
    (0x58028, 'ldr r3, [pc, #0xfc]; cmp r5, r3; beq #0x580c6; cmp r5, sl; bne #0x5811e',
     'mov.w r3, #0x3c0; str r3, [r4, #0x48]; b.w s+0x580c6', 'Every chip that reaches this point gets the Adreno 680 feature block, largest tile width 960 (D021)'),
    (0x580C6, 'movs r2, #4', 'movs r2, #3', '3 render units (D021)'),
    (0x1986E, 'add r3, r6; subs r2, r3, #1; rsbs r3, r6, #0; and.w r8, r2, r3', f'b.w s+{CAVE:#x}; nop; nop; nop', TILE + ' (D002-D006)'),
    (CAVE, None, 'add r3, r6; subs r3, #1; udiv r8, r3, r6; mul r8, r8, r6; b.w s+0x19878', TILE + ' (D002-D006)'),
    (0x19AE0, 'add r3, r0; subs r2, r3, #1; rsbs r3, r0, #0; and.w r7, r2, r3', f'b.w s+{CAVE + 16:#x}; nop; nop; nop', TILE + ' (D007-D010)'),
    (CAVE + 16, None, 'add r3, r0; subs r3, #1; udiv r7, r3, r0; mul r7, r7, r0; b.w s+0x19aea', TILE + ' (D007-D010)'),
    (0x1962C, '*', 'ldr r4, [sp, #0x28]; mul r2, r2, r3; mul r2, r2, r4; ldr r4, [sp, #0x2c]; mul r2, r2, r4; ldr r7, [sp, #0x30]; movs r0, #0; movs r5, #10; '
     'movw r6, #0x2fff; movw r8, #0x3000; 1: ldr r3, [r1, #8]; cbz r3, 2f; str r0, [r7]; ldr r4, [r1]; mul r4, r4, r2; add r4, r6; udiv r4, r4, r8; '
     'mla r0, r4, r8, r0; 2: adds r1, #0x1c; adds r7, #4; subs r5, #1; bne 1b; pop.w {r3, r4, r5, r6, r7, r8, r9, r10, r11, pc}', BASE),
    (0xB5E66, '*', 'cmp.w r8, #0xa; .inst.n 0xd01b; ldr.w r3, [r7, #0x338]; add.w lr, r7, r3, lsl #2; str.w r8, [lr, #0x33c]; adds r3, #1; str.w r3, [r7, #0x338]; b s+0xb5ea4', 'Decoder list: leave out profile 10 (VP8), the video firmware of this phone cannot decode it (D040)'),
    (0x455C4, 'b #0x455cc; ldr r3, [r7, #0x40]; str.w r3, [r4, #0x154]; ldr.w r3, [r4, #0x154]; cmp r3, #0x20; it lo; movlo r3, #0x20; str.w r3, [r4, #0x15c]',
     'nop; ldr.w r3, [r4, #0x154]; add.w r3, r3, r3, lsl #1; str.w r3, [r4, #0x154]; str.w r3, [r4, #0x15c]; nop; nop',
     'Tile width in steps of 96 pixels (3 render units x 32) instead of 32 (D015)'),
    (0x45EAC, 'bne #0x45ec0', 'bne s+0x45eb4', 'Same size in the RB_CCU_CNTL value (D016)'),
    (0x45EB4, 'mov.w r3, #0x40000', 'mov.w r3, #0x30000', 'Same size in the RB_CCU_CNTL value (D017)'),
    (0x57AC6, 'bne #0x57b0c', 'bne s+0x57af0', CCU + ' (D019)'),
    (0x57AF0, 'mov.w r2, #0x40000', 'mov.w r2, #0x30000', CCU + ' (D020)'),
    (0x4FD32, 'cbnz r3, #0x4fd54', 'nop', 'Never compress 24-bit depth (D018)'),
    (0x4FD38, 'beq #0x4fd54', 'nop', 'Never compress 24-bit depth (D018)'),
    (0x5A998, 'tst.w r3, #0x20; bne #0x5a9b2', 'b.w s+0x5a9fe; nop', 'Cache size choice: always use the check that includes the depth cache (D027, D028)'),
    (0x4319A, 'str r4, [r0, r2]', 'nop', 'VPC_DBG_ECO_CNTL = 0x02000000 (D013)'),
    (0x431A4, 'tst.w r3, #4; beq #0x431ae; str.w lr, [r0, r2]', 'mov.w r3, #0x2000000; str r3, [r0, r2]; nop; nop', 'VPC_DBG_ECO_CNTL = 0x02000000 (D013)'),
    (0x43366, 'beq #0x43374; ldr r3, [r0, r7]; orrs r3, r5; str r3, [r0, r7]; movs r0, #0; pop.w {r3, r4, r5, r6, r7, r8, sb, sl, fp, pc}; movs r0, #0; pop.w {r3, r4, r5, r6, r7, r8, sb, sl, fp, pc}',
     'beq s+0x43372; movw r3, #0x8000; movt r3, #0x100; str r3, [r0, r7]; movs r0, #0; pop.w {r3, r4, r5, r6, r7, r8, r9, r10, r11, pc}; nop',
     'TPL1_DBG_ECO_CNTL = 0x01008000 (D014)'),
    (0x58920, None, '.word 0x50028a', 'The unused 690 entry of the workaround list becomes the 650 entry: chip (D022)'),
    (0x5891C, None, '.word 0x28a0014', 'The unused 690 entry of the workaround list becomes the 650 entry: revision (D023)'),
    (0x58772, 'orr r3, r3, #0x20000000', 'orr r3, r3, #0xe0000000', 'Workaround flags 29, 30, 31 in one step (D024)'),
    (0x5877C, 'orr r3, r3, #0x40000000', 'orr r3, r3, #0x400000', 'Workaround flag 22: RB_DBG_ECO_CNTL = 0x04100000 (D025)'),
] + [
    (a, f'movs {r}, #0x91', f'movs {r}, #0x30', FORMAT + ' (D011, D012, D036-D039)')
    for a, r in ((0x369C0, 'r4'), (0x3A632, 'r4'), (0x8AFFE, 'r0'), (0x9A784, 'r1'), (0xA93A6, 'r0'), (0xAC9AA, 'r0'), (0xAD248, 'r4'))
]
ARM_COMPILER = [
    (0x5C6F1C, 'cmp r3, #0; bne.w #0x5c7094', 'nop; b.w s+0x5c7094',
     'Shader compiler: read the values of a structured/raw buffer one by one (the 650 returns only the first value of a joined read) (P001)'),
]
X86_D3D11 = [
    (0xBBF04, 'b.ne #0xbbf5c; mov w8, #0x6090000', 'nop; mov w8, #0x6050000', 'Compile shaders for GPU 0x6050000 (650). It was left unset, so draws had no shader (D033)'),
    (0xA8950, 'mov w9, #0x111c; add w9, w0, w9; mov w7, #2; str w7, [x9]', 'mov w9, #3; str w9, [x0, #0x111c]; mov w7, #2; nop', 'Default render-unit count 2 -> 3 (D029-D032)'),
    (0x9CBFC, 'cmp w14, w3; b.eq #0x9cd3c; cmp w14, w5; b.ne #0x9cdc8', 'mov w4, #3; mov w8, #0x3c0; str w8, [x13, #0x48]; b s+0x9cd3c',
     'Every chip that reaches this point gets the Adreno 680 feature block, largest tile width 960, 3 render units (D021)'),
    (0x2C670, '*', 'mul w8, w2, w3; mul w8, w8, w4; mul w8, w8, w5; mov w9, w1; mov w10, w6; mov w11, #10; mov w0, #0; mov w13, #0x3000; '
     '1: ldr w12, [x9, #8]; cbz w12, 2f; str w0, [x10]; ldr w12, [x9]; madd w12, w12, w8, w13; sub w12, w12, #1; udiv w12, w12, w13; madd w0, w12, w13, w0; '
     '2: add w9, w9, #0x1c; add w10, w10, #4; subs w11, w11, #1; b.ne 1b; ret', BASE + '. Only registers that the original changes too: the caller relies on the others'),
    (0x1483A0, '*', 'cmp w20, #0xa; b.eq s+0x1483f8; ldr w8, [x19, #0x338]; add w9, w8, #0xcf; add w9, w19, w9, lsl #2; str w20, [x9]; add w8, w8, #1; str w8, [x19, #0x338]; b s+0x1483f8; nop', 'Decoder list: leave out profile 10 (VP8), the video firmware of this phone cannot decode it (D040)'),
    (0x2C950, 'neg w10, w15', 'ldr w11, [x24, #0x18]', TILE + ' (D002)'),
    (0x2C960, 'ldr w8, [x24, #0x18]', 'add w11, w11, w15', TILE + ' (D003)'),
    (0x2C970, 'add w9, w8, w15', 'sub w11, w11, #1', TILE + ' (D004)'),
    (0x2C978, 'sub w11, w9, #1', 'udiv w14, w11, w15', TILE + ' (D005)'),
    (0x2C980, 'and w14, w11, w10', 'mul w14, w14, w15', TILE + ' (D006)'),
    (0x2CC04, 'neg w10, w22', 'ldr w11, [x24, #0x18]', TILE + ' (D007)'),
    (0x2CC14, 'ldr w8, [x24, #0x18]', 'add w11, w11, w22', TILE + ' (D008)'),
    (0x2CC20, 'add w9, w8, w22', 'sub w11, w11, #1', TILE + ' (D009)'),
    (0x2CC28, 'sub w11, w9, #1; and w12, w11, w10', 'udiv w12, w11, w22; mul w12, w12, w22', TILE + ' (D010)'),
    (0x7A394, 'cmp w8, #0x20; mov w9, #0x20; csel w8, w9, w8, lo', 'add w8, w8, w8, lsl #1; str w8, [x15, #0x154]; nop',
     'Tile width in steps of 96 pixels (3 render units x 32) instead of 32 (D015)'),
    (0x7C814, 'b.ne #0x7c82c', 'b.ne s+0x7c820', 'Same size in the RB_CCU_CNTL value (D016)'),
    (0x7C820, 'mov w8, #0x40000', 'mov w8, #0x30000', 'Same size in the RB_CCU_CNTL value (D017)'),
    (0x9C378, 'b.ne #0x9c3e0', 'b.ne s+0x9c3bc', CCU + ' (D019)'),
    (0x9C3BC, 'mov w12, #0x40000', 'mov w12, #0x30000', CCU + ' (D020)'),
    (0x8DEA8, 'cbnz w9, #0x8decc; cbz w13, #0x8decc', 'nop; nop', 'Never compress 24-bit depth (D018)'),
    (0xA1C30, 'tbnz w10, #5, #0xa1c78', 'b s+0xa1c78', 'Cache size choice: always use the check that includes the depth cache (D027)'),
    (0xA1C88, 'b.ne #0xa1cd8', 'b s+0xa1cd8', 'Cache size choice: always use the check that includes the depth cache (D028)'),
    (0x75E00, 'mov w9, wzr', 'mov w9, #0x2000000', 'VPC_DBG_ECO_CNTL = 0x02000000 (D013)'),
    (0x76040, 'ldr w8, [x10]; orr w9, w8, #0x4000000', 'mov w9, #0x8000; movk w9, #0x100, lsl #16', 'TPL1_DBG_ECO_CNTL = 0x01008000 (D014)'),
    (0x9D830, 'mov w9, #0x2b2', 'mov w9, #0x28a', 'The unused 690 entry of the workaround list becomes the 650 entry: chip (D022)'),
    (0x9D840, 'mov w9, #0xa; movk w9, #0x2b2, lsl #16', 'mov w9, #0x14; movk w9, #0x28a, lsl #16', 'The unused 690 entry of the workaround list becomes the 650 entry: revision (D023)'),
    (0x9D888, 'orr w9, w8, #0x20000000', 'orr w9, w8, #0xe0000000', 'Workaround flags 29, 30, 31 in one step (D024)'),
    (0x9D898, 'orr w9, w8, #0x40000000', 'orr w9, w8, #0x400000', 'Workaround flag 22: RB_DBG_ECO_CNTL = 0x04100000 (D025)'),
] + [
    (a, f'mov {r}, #0x91', f'mov {r}, #0x30', FORMAT + ' (D011, D012, D036-D039)')
    for a, r in ((0x5C83C, 'w10'), (0x64BA4, 'w12'), (0xF9458, 'w0'), (0x128550, 'w0'), (0x1300B8, 'w0'), (0x130C3C, 'w10'))
]
X86_COMPILER = [
    (0x8AB7E4, 'cbnz w8, #0x8ab81c', 'b s+0x8ab81c', ARM_COMPILER[0][3]),
]
# D3D12: the same changes as in d3d12_650.py; the reasons are written there in full
VIDEO12 = 'Start the D3D12 video engine on every chip, not only on SoC family 0x57 (SC8280XP)'
UNITS12 = '3 render units instead of 2; the replaced store wrote 0 to memory that is already 0'
WAVE12 = 'Wave sizes 64 to 128, 128 x 3 = 384 lanes in total, without the settings meant for the Adreno 680/690 only'
FIX12 = 'Hardware workarounds: use the list of the Adreno 635, the closest relative'
TILE12 = 'Largest tile = 1024 x 1024; it stayed 0 and tiled drawing hung the GPU'
RULE12 = 'Tiling choice: use the "few or small draws -> draw directly" rules for every pass'
DEPTH12 = 'Compressed depth also for depth buffers made as R32_FLOAT'
SLOT12 = 'Large lookup tables in shaders: point the GPU at the table the compiler made (+0x38, 64 KB, constant buffer slot 18)'
ARRAY12 = 'Compressed texture arrays: keep the flags of all layers together (not for video formats)'
CAVE12 = 0x1101A0  # free space behind the last function
_bn = lambda at, to: f'.inst.n {0xE000 | (to - at - 4) >> 1 & 0x7FF:#x}'  # short jump: the assembler would take the long form
ARM_D3D12 = [
    (0xBC38, 'beq #0xbc60', _bn(0xBC38, 0xbc60), VIDEO12),
    (0x80DAE, 'str.w r7, [r0, #0xcd4]', 'mov.w r5, #3', UNITS12),
    (0x97900, 'bne #0x97956', 'nop', 'Compile shaders for GPU 0x6050000 (650). It was left unset'),
    (0x97A94, None, '.word 0x6050000', 'Compile shaders for GPU 0x6050000 (650), value'),
    (0x73EC6, 'bne #0x73ede', 'nop', 'Reserve the colour/depth cache in tile memory on the 650 too'),
    (0x36F6C, 'ldr r3, [pc, #0x70]; cmp r4, r3; beq #0x36f7e', 'mov.w r5, #0x30000; ' + _bn(0x36F70, 0x36F82), 'RB_CCU_CNTL: cache size 0x30000 (3 x 64 KB)'),
    (0x3515E, 'cmp r2, r1', _bn(0x3515E, 0x3516c), WAVE12),
    (0x35172, 'ldr r3, [r5, #0xc]; ldr.w r3, [r3, #0x98]; lsls r3, r3, #3', 'mov.w r3, #0x180; nop; nop', WAVE12),
    (0x3519E, 'cmp r2, r0', _bn(0x3519E, 0x351c0), WAVE12),
    (0x771A4, 'bhi #0x77278', _bn(0x771A4, 0x771c4), FIX12),
    (0x36E90, 'ldr.w r3, [r4, #0x3cc]; orrs r3, r2', 'orr.w r3, r6, r0; lsls r3, r3, #4', 'TPL1_DBG_ECO_CNTL = 0x01008000 (r6 = 0x100000, r0 = 0x800)'),
    (0x36F1C, None, '.word 0x2000000', 'VPC_DBG_ECO_CNTL = 0x02000000'),
    (0x36D9C, 'orr r3, r3, #0x1000', 'orr r3, r3, #0x1400', 'SP_CHICKEN_BITS = 0x1400'),
    (0x3660A, 'b #0x3661c', 'nop', TILE12),
    (0x6D998, 'beq #0x6d9b2', 'nop', 'Never compress 24-bit depth'),
    (0x74FF6, 'movs r0, #0x91', 'movs r0, #0x30', FORMAT),
    (0x7B32C, 'bne #0x7b3a2', 'nop', RULE12),
    (0x6DA00, 'ldr.w r2, [r8, #0xbc4]', 'bic.w r2, r1, r6, lsl #3', DEPTH12),
    (0x6DA22, 'beq #0x6dab6', _bn(0x6DA22, 0x6dab6), DEPTH12),
    (0x63BF8, 'orr r3, r3, #6', 'orr r3, r3, #0x1000000', 'SP_DBG_ECO_CNTL = 0x01200000'),
    (0x6D48A, 'ldr r3, [r4, #0x10]; cmp r3, #4', f'b.w s+{CAVE12:#x}', ARRAY12),
    (CAVE12, None, 'ldr r3, [r4, #0x2c]; cmp r3, #1; bhi 1f; ldr r3, [r4, #0x30]; cmp r3, #1; bls 3f; tst.w r2, #0x400; beq 1f; b 2f; '
     '3: ldr r3, [r4, #0x10]; cmp r3, #4; bne 2f; ldr r3, [sp]; cmp r3, #1; bhi 1f; 2: b.w s+0x6d510; 1: b.w s+0x6d49c', ARRAY12 + ', the check'),
    (0x812E4, 'ldrd r6, r4, [r0, #0x28]', 'ldrd r6, r4, [r0, #0x38]', SLOT12),
    (0x812F0, 'ldr r3, [r0, #0x30]', 'movs r3, #1', SLOT12),
    (0x812F8, 'lsrs r3, r3, #4', 'lsls r3, r3, #0xc', SLOT12),
    (0x81356, 'movs r1, #0x1e', 'movs r1, #0x24', SLOT12),
    (0x795E8, None, '.word 0x6c8012', SLOT12),
    (0x7DBD8, None, '.word 0x708012', SLOT12),
    (0x7F638, None, '.word 0x748012', SLOT12),
] + [  # room for it, six shader stages
    (a, f'bne #{t:#x}', 'nop', SLOT12)
    for a, t in ((0x789E6, 0x789FA), (0x78A3E, 0x78A50), (0x79478, 0x7948E), (0x79542, 0x79588), (0x7D9D8, 0x7D9EE), (0x7DB34, 0x7DB7A), (0x7E6F8, 0x7E70E),
                 (0x7E7B2, 0x7E7C4), (0x7F4CE, 0x7F4E4), (0x7F592, 0x7F5D8), (0x7FD98, 0x7FDAE), (0x7FE4C, 0x7FE5E))
] + [
    (a, 'ldrd r2, r3, [r5, #0x28]', 'ldrd r2, r3, [r5, #0x38]', SLOT12) for a in (0x789E8, 0x7947A, 0x7D9DA, 0x7E6FA, 0x7F4D0, 0x7FD9A)
] + [
    e
    for a in (0x79544, 0x7DB36, 0x7F594)
    for e in (
        (a, 'ldrd r1, r2, [r5, #0x28]', 'ldrd r1, r2, [r5, #0x38]', SLOT12),
        (a + 0xA, 'ldr r3, [r5, #0x30]', 'movs r3, #1', SLOT12),
        (a + 0x12, 'lsrs r3, r3, #4', 'lsls r3, r3, #0xc', SLOT12),
    )
]
X86_D3D12 = [
    (0xCF45C, 'b.eq #0xcf494', 'b s+0xcf494', VIDEO12),
    (0x9EC10, 'str wzr, [x0, #0xcd4]', 'mov w11, #3', UNITS12),
    (0xBA8D4, 'b.ne #0xba988; mov w8, #0x500; movk w8, #0x603, lsl #16', 'nop; mov w8, #0x6050000; nop', 'Compile shaders for GPU 0x6050000 (650). It was left unset'),
    (0x8EBA8, 'b.ne #0x8ebc0', 'nop', 'Reserve the colour/depth cache in tile memory on the 650 too'),
    (0x45270, 'b.eq #0x4528c; mov w8, #0x2b2', 'mov w13, #0x30000; b s+0x45290', 'RB_CCU_CNTL: cache size 0x30000 (3 x 64 KB)'),
    (0x42F88, 'cmp w10, w14', 'b s+0x42fb4', WAVE12),
    (0x42FC4, 'lsl w10, w9, #3', 'add w10, w9, w9, lsl #1', WAVE12),
    (0x42FF4, 'ldr w8, [x19, #0x10c]', 'b s+0x43018', WAVE12),
    (0x9240C, 'b.hi #0x92574', 'b s+0x9244c', FIX12),
    (0x45144, 'ldr w8, [x15, #0x3cc]; orr w10, w8, #0x4000000', 'mov w10, #0x8000; movk w10, #0x100, lsl #16', 'TPL1_DBG_ECO_CNTL = 0x01008000'),
    (0x44FC8, 'mov w8, #0x400', 'mov w8, #0', 'VPC_DBG_ECO_CNTL = 0x02000000'),
    (0x45048, 'mov w9, #0x1000', 'mov w9, #0x1400', 'SP_CHICKEN_BITS = 0x1400'),
    (0x45050, 'mov w13, #0x1000', 'mov w13, #0x1400', 'SP_CHICKEN_BITS = 0x1400 (second copy)'),
    (0x44738, 'tbz w8, #0, #0x44744', 'nop', TILE12),
    (0x8654C, 'b.eq #0x8655c', 'nop', 'Never compress 24-bit depth'),
    (0x8F7B8, 'mov w0, #0x91', 'mov w0, #0x30', FORMAT),
    (0x9781C, 'tbnz w8, #0, #0x978d0', 'nop', RULE12),
    (0x865B8, 'ldr w2, [x19, #0xbc4]', 'bic w2, w10, w11, lsl #3', DEPTH12),
    (0x865D0, 'tbz w11, #1, #0x8660c', 'b s+0x8660c', DEPTH12),
    (0x79E50, 'orr w9, w8, #6', 'orr w9, w8, #0x1000000', 'SP_DBG_ECO_CNTL = 0x01200000'),
    (0x85E94, '*', 'ldp w8, w10, [x19, #0x2c]; cmp w8, #1; ccmp w10, #1, #2, ls; b.hi s+0x45278; ldr w8, [x19, #0x10]; cmp w8, #4; ccmp w27, #1, #0, eq; b.ls s+0x85ebc', ARRAY12),
    (0x45278, 'movk w8, #0x50, lsl #16; cmp w10, w8; b.ne #0x45290; mov w13, #0x80000; b #0x45290',
     'tst w12, #0x400; b.eq s+0x85eb4; cmp w8, #1; b.hi s+0x85eb4; b s+0x85ebc', ARRAY12 + ', the check, in unused code'),
] + [
    e
    for a, t, b, u in ((0x94428, 0x94444, 0x944A4, 0x944F4), (0x952E4, 0, 0x953E8, 0x95438), (0x9A880, 0, 0x9AA80, 0x9AAD0),
                       (0x9BA94, 0, 0x9BB8C, 0x9BBDC), (0x9CE20, 0, 0x9CF4C, 0x9CF98), (0x9D98C, 0, 0x9DA70, 0))
    for e in (
        (a, f'b.ne #{t or a + 0x1C:#x}; ldr x8, [x19, #0x28]', 'nop; ldr x8, [x19, #0x38]', SLOT12),
        (b, f'b.ne #{u or b + 0x50:#x}; ldr x9, [x19, #0x28]', 'nop; ldr x9, [x19, #0x38]', SLOT12),
        (b + 0xC, 'ldr w8, [x19, #0x30]; mov w6, #2; mov w4, #0x1e', 'mov w8, #0x10000; mov w6, #2; mov w4, #0x24', SLOT12),
        (b + 0x24, 'ldr w9, [x19, #0x30]', 'mov w9, #0x10000', SLOT12),
    )
]
OLD_WORDS = {
    0x692A4: 0x6090000, 0x58920: 0x5002B2, 0x5891C: 0x2B2000A,
    0x97A94: 0x6030500, 0x36F1C: 0x2000400, 0x795E8: 0x6C800F, 0x7DBD8: 0x70800F, 0x7F638: 0x74800F,
}


def assemble(entries, x86):
    src = '.text\ns:\n' if x86 else '.syntax unified\n.thumb\n.text\ns:\n'
    for a, _, new, _ in sorted(entries):
        lines = [x.strip() for x in new.split(';')]
        m = re.match(r'(beq|bne) s\+(0x[0-9a-f]+)$', lines[0])  # short branch: encoded here, the assembler refuses it across .org
        if m:
            step = (int(m[2], 16) - (a + 4)) // 2
            assert -128 <= step <= 127
            lines[0] = f".inst.n {0xD000 | (m[1] == 'bne') << 8 | step & 0xFF:#x}"
        src += f'.org {a:#x}\n' + '\n'.join(lines) + f'\ne{a:x}:\n'
    Path('/tmp/p.s').write_text(src)
    target = ['--target=aarch64-none-elf'] if x86 else ['--target=thumbv7a-none-eabi', '-mcpu=cortex-a15']
    subprocess.run(['clang', *target, '-c', '/tmp/p.s', '-o', '/tmp/p.o'], check=True)
    subprocess.run(['llvm-objcopy', '-O', 'binary', '-j', '.text', '/tmp/p.o', '/tmp/p.bin'], check=True)
    names = subprocess.run(['llvm-nm', '/tmp/p.o'], check=True, capture_output=True, text=True).stdout
    ends = {int(m[2], 16): int(m[1], 16) for m in re.finditer(r'(?m)^([0-9a-f]+) \w e([0-9a-f]+)$', names)}
    return Path('/tmp/p.bin').read_bytes(), ends


def table(name, dll, entries):
    import capstone
    import pefile

    pe = pefile.PE(str(Path('/ws/gpu-port/a690/extracted') / dll), fast_load=True)
    text = {}
    for line in open(HERE / 'dis' / dll.replace('.dll', '.txt')):
        m = re.match(r'([0-9a-f]+): (.*?)(?:  ; .*)?$', line)
        if m:
            text[int(m[1], 16)] = m[2]
    x86 = name.startswith('X86')
    code, ends = assemble(entries, x86)
    md = capstone.Cs(capstone.CS_ARCH_ARM64, 0) if x86 else capstone.Cs(capstone.CS_ARCH_ARM, capstone.CS_MODE_THUMB)
    out = f'{name} = [\n'
    for a, old, new, why in entries:
        b = code[a : ends[a]]
        if old == '*':  # a longer piece: the original bytes are checked by apply32.py
            assert a in text and a + len(b) in text, hex(a)
        elif old:
            seq = []
            keys = [k for k in range(a, a + 80) if k in text]
            for want, k in zip(old.split('; '), keys):
                assert text[k] == want, (hex(k), text[k], want)
                seq.append(k)
            size = keys[len(seq)] - a
            assert size == len(b), (hex(a), size, len(b))
        o = pe.sections[0].PointerToRawData + a - pe.sections[0].VirtualAddress
        orig = bytes(pe.__data__[o : o + len(b)])
        if a in OLD_WORDS:
            assert orig == OLD_WORDS[a].to_bytes(4, 'little'), hex(a)
        elif not old:
            assert orig == bytes(len(b)), ('cave not empty', hex(a))
        out += f"    ({a:#x}, '{orig.hex()}', '{b.hex()}', {why!r}),\n"
        shown = new if a in OLD_WORDS else '; '.join(f'{m} {o}'.strip() for _, _, m, o in md.disasm_lite(b, a))
        print(f'{a:x}: {shown}')
    return out + ']\n'


if __name__ == '__main__':
    out = '# Adreno 650 changes for 32-bit programs: (address, original bytes, new bytes, reason). Made by port32/make32.py\n'
    out += table('ARM_D3D11', 'qcdx11arm32um8280.dll', ARM_D3D11)
    out += table('ARM_COMPILER', 'qcdxarm32compiler8280.dll', ARM_COMPILER)
    out += table('X86_D3D11', 'qcdx11chpeum8280.dll', X86_D3D11)
    out += table('X86_COMPILER', 'qcdxchpecompiler8280.dll', X86_COMPILER)
    out += table('ARM_D3D12', 'qcdx12arm32um8280.dll', ARM_D3D12)
    out += table('X86_D3D12', 'qcdx12chpeum8280.dll', X86_D3D12)
    out += "FILES = {\n    'qcdx11arm32um8280.dll': ARM_D3D11,\n    'qcdxarm32compiler8280.dll': ARM_COMPILER,\n    'qcdx11chpeum8280.dll': X86_D3D11,\n    'qcdxchpecompiler8280.dll': X86_COMPILER,\n    'qcdx12arm32um8280.dll': ARM_D3D12,\n    'qcdx12chpeum8280.dll': X86_D3D12,\n}\n"
    (HERE / 'wow32_650.py').write_text(out)
