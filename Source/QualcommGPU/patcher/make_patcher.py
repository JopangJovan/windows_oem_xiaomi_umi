#!/usr/bin/env python3
"""Regenerates patch_qcdx8280_umi.py and PATCHES.md from the real difference between Qualcomm's files (extracted/) and the built package (pkg-disp/).
Every changed byte must have an explanation here, otherwise this script stops. Run inside umi-woa-dev after build_render_only.py: python3 /ws/gpu-port/a690/patcher/make_patcher.py
"""

import hashlib, json, struct, sys, contextlib, io
from pathlib import Path
import pefile
from capstone import Cs, CS_ARCH_ARM64, CS_MODE_ARM, CS_ARCH_ARM, CS_MODE_THUMB

R = Path('/ws')
A = R / 'gpu-port/a690'
X = A / 'extracted'
D = A / 'pkg-disp'
OUT = A / 'patcher'
sys.path.insert(0, str(A / 'port'))
import patch_qcdx8280 as q

md = Cs(CS_ARCH_ARM64, CS_MODE_ARM)
md.skipdata = True
thumb = Cs(CS_ARCH_ARM, CS_MODE_THUMB)
thumb.skipdata = True


def asm(b, pc, isa=md):
    return [f'{i.mnemonic} {i.op_str}'.strip() for i in isa.disasm(b, pc)]


# ---- explanations: kernel driver -------------------------------------------------------------------------------------------------
K = {}  # rva -> (group, text)


def lab(g, text, *rvas):
    for r in rvas:
        K[r] = (g, text)


rec = []
orig_apply = q.apply_insn_table


def spy(data, pe, table, label):
    rec.extend((e[0], label, e[4]) for e in table)
    orig_apply(data, pe, table, label)


q.apply_insn_table = spy
with contextlib.redirect_stdout(io.StringIO()):
    q.patch(
        str(X / 'qcdxkm8280.sys'),
        str(R / 'gpu-port/firmware/a650_gmu.bin'),
        str(R / 'gpu-port/firmware/a650_sqe.fw'),
        '/tmp/gen.sys',
        5500,
        render_only=True,
        diag_line=True,
    )
import re

GR = {
    'SM8250 Tier 1': 'start',
    'SM8250 Tier 2': 'gmu',
    'SM8250 Tier 3': 'secure',
    'SM8250 Tier 4': 'regs',
    'Render-Only': 'nodisp',
    'Render-Only cave host NULL': 'nodisp',
    'Render-Only no framebuffer map': 'nodisp',
    'PoFx mutex leak': 'power',
    'PoFx perf states without PEP': 'power',
    'DC CIVAC hooks': 'cache',
    'Engine filter, GX/F0 keep-alive & CollectDbgInfo stub': 'power',
    'DIRQL ISR + DISPATCH DDI counters + SMMU aperture SMC + RB tail snap': 'diag',
}
for rva, label, text in rec:
    text = re.sub(r'^(Tier \d|Part [ABC]) #\w+:\s*', '', text)
    K[rva] = (GR[label], text)


def fix(rva, text, g=None):
    assert rva in K, hex(rva)
    K[rva] = (g or K[rva][0], text)


fix(0x3336C4, 'Do not wait for an SC8280XP-only ACPI/driver interface (1st wait)')
fix(0x333704, 'Do not wait for an SC8280XP-only interface (2nd wait)')
fix(0x333874, 'Skip the SC8280XP display controller start-up')
fix(0x333AD4, 'Skip a call into the display part, report success')
fix(0x3506A8, 'Skip loading the "zap" security firmware here; UEFI/TrustZone already has it')
fix(0x34FD5C, 'Always take the branch that loads the Adreno 650 family chip ID')
for r in (0x35722C, 0x357A1C, 0x357A84):
    fix(r, 'Take the same path as Qualcomm\'s SM8250 driver when starting the GPU power controller (GMU/RSCC)')
fix(0x357238, 'Report the RSCC power block as awake (1/2)')
fix(0x35723C, 'Report the RSCC power block as awake (2/2)')
fix(0x35755C, 'SM8250 value for the GMU wake-up register (1/2)')
fix(0x357560, 'SM8250 value for the GMU wake-up register (2/2)')
fix(0x357D1C, 'Tell the GMU firmware it runs on chip 6.5.0 (Adreno 650)')
fix(0x3D9498, 'Look up the "mx.lvl" power rail; SM8250 has no "mxc.lvl"')
fix(0x358230, 'Ask for the initial power level at first start (1/2)')
fix(0x358238, 'Ask for the initial power level at first start (2/2)')
fix(0x3581B0, 'Do not send the ACD table and feature messages: the A650 GMU firmware hangs on them')
fix(0x358448, 'Skip two GMU registers that only exist on SC8280XP (shutdown)')
fix(0x027580, 'Skip a GMU register that only exists on SC8280XP (sleep handshake)')
fix(0x34E7C4, 'CP_CHICKEN_DBG = 0x28800 (SM8250 value; A690 uses 0x28801)')
fix(0x34EBCC, 'Use the 42-register pre-emption save list of the A650 (A690 has 50)')
fix(0x34FA24, 'Always apply the A650 cache workaround (register 0x3848 = 1)')
fix(0x34F8D4, 'Skip a bus-halt register that only exists on SC8280XP')
fix(0x34EB1C, 'Use the 32-entry register protection list; the longer one names A660/A690 registers')
fix(0x34EAF4, 'Leave register protection disabled while the list is written')
fix(0x34EB84, 'Leave register protection disabled afterwards: it raised protection errors on the 650')
fix(0x34F538, 'Skip an SC8280XP step just before the security call')
fix(0x2F5070, 'Use 3-level (39-bit) GPU page tables')
fix(0x34FC08, 'Skip a GMU register read that hangs the SM8250 bus')
fix(
    0x34F574,
    'A GPU reset takes the same way as the first start here. Our code at 0xB3D0 then does not ask the security firmware a second time, which would stop the phone',
    'reset',
)
fix(0x35141C, 'Skip waiting for an SC8280XP bus-halt register during reset (it never answers)', 'reset')
fix(0x016200, 'No register snapshot after a hang: reading it froze the bus (1/2)', 'reset')
fix(0x016204, 'No register snapshot after a hang (2/2)', 'reset')
fix(0x3501D0, 'Memory layout parameter 4 instead of 8 (the A690 is twice as wide)')
fix(0x347EA0, 'Do not advertise an A690-only feature to the D3D driver')
fix(0x347AB8, 'On-chip tile memory size: 0x120000 = 1152 KB (Adreno 650) instead of 4 MB')
fix(0x34F7C0, 'DDR highest bank bit = 16 (this phone\'s LPDDR5)')
fix(0x34F914, 'Skip three A690-only shader/cache registers')
fix(0x347A6C, 'Do not use the SC8280XP system cache slices')
fix(0x007F44, 'Keep the GPU in power state F0')
fix(0x34FCC0, 'Keep the graphics rail on after start')
fix(0x357C08, 'No automatic power collapse between frames (1/2)')
fix(0x357C14, 'No automatic power collapse between frames (2/2)')
fix(0x354900, 'Do not keep a list of performance counters to restore after a power collapse, which is off here; report success (1/2). It was once taken for the speed change function')
fix(0x354904, 'Same (2/2)')
fix(0x32BA74, 'Jump to the engine filter at 0xB2F8')
fix(0x01EA04, 'Skip an SC8280XP-only power register write in each submission', 'regs')
fix(0x01EA7C, 'Skip waiting for an SC8280XP-only power register in each submission', 'regs')
fix(
    0x2F2E18,
    'Keep the UBWCEnable setting at 0. No effect in practice: Qualcomm\'s own files never set it. Compression of colour and depth inside the GPU is on',
    'cache',
)
fix(0x0078D8, 'Qualcomm bug: release the mutex when registering the power states fails (was bugcheck 0x20)')
fix(0x319FD4, 'Register the clock steps without needing a power plug-in (PEP) for the GPU')
fix(0x34F908, 'Jump to 0xB2E4: UCHE_CMDQ_CONFIG = 0x66906', 'regs')
fix(0x3535F8, 'Do not add the A690 bits to PC_DBG_ECO_CNTL', 'regs')
fix(0x353804, 'Use the shorter hardware clock-gating table', 'regs')
fix(0x34E718, 'Jump to the cache flush at 0xB160')
fix(0x01CC80, 'Jump to the cache flush at 0xB190')
for r, name in (
    (0x150C8, 'interrupt entry'),
    (0x15A1C, 'interrupt exit'),
    (0x1F500, 'GMU interrupt'),
    (0x1D8DC, 'command processor interrupt'),
    (0x15E48, 'SubmitCommand'),
    (0x16EB8, 'SubmitCommandVirtual'),
    (0x15A78, 'DPC'),
    (0x7E10, 'power state change'),
):
    fix(r, f'Count: {name} (jump into 0xB320)')
fix(0x3457EC, 'Before stopping for a reset: save the GPU state (jump to 0xB480)')
fix(0x3459CC, 'Put the saved GPU state in the bugcheck arguments (jump to 0xB298)')
for r in [e[0] for e in q.RENDER_ONLY_PART_A] + [0x14BEC]:
    fix(
        r,
        'Remove one of Qualcomm\'s display functions from the table given to Windows; umi-display.sys supplies the display functions',
    )
fix(0x331FCC, 'Skip creating Qualcomm\'s display (MDP) object')
fix(0x33375C, 'Skip starting Qualcomm\'s display object')
fix(0x333B84, 'Skip the display part of start-up (1/2)')
fix(0x333B88, 'Skip the display part of start-up (2/2)')
fix(0x32B4B4, 'Report 0 screens from this driver (1/2)')
fix(0x32B4B8, 'Report 0 screens (2/2)')
fix(0x32B5C8, 'Report 0 child devices')
for r in (0x32D67C, 0x32D988, 0x32D98C, 0x32DA08, 0x32DC6C, 0xC230):
    fix(r, 'Do not touch the display object, which does not exist here')
for r in [e[0] for e in q.SM8250_TIER3_ZAP_SMC]:
    fix(
        r,
        'Ask TrustZone to resume the zap shader (SMC 0x42000205, 13), clear the shader power-collapse registers, then jump to 0xB3D0',
    )
for r in (0x34F578, 0x34F57C, 0x34F580):
    lab(
        'secure',
        'Start the GPU security program (SMC 0x42000205, 13) in our own function S_Secure, only at the first start, and repeat the call if TrustZone was interrupted; then go on with the register clean-up at 0x34F5A4',
        r,
    )
for r, name in ((0x34FB60, 'register protection'), (0x34F9C0, 'memory registers'), (0x34FB8C, 'command processor'), (0x3515A4, 'interrupts'), (0x3459F4, 'queues')):
    lab('diag', f'Step of a start or reset ({name}): goes through our function, which notes the step in the log', r)
lab(
    'id',
    'Chip info block: family 113, SoC 449, revision 1.0 (SC8280XP), so the driver accepts the phone',
    *range(0x347A00, 0x347A20, 4),
)
lab('id', 'SMEM chip version = 1.0', 0x8A458)
lab('id', 'SMEM chip ID = 449 (SC8280XP)', 0x8A498)
lab('id', 'SMEM chip family = 113 (SC8280XP)', 0x8A4D8)
for b in (0x344F04, 0x34A064):
    lab('id', 'Tell Windows and the D3D driver the truth: chip 0x50028A', b)
    lab('id', 'Tell Windows and the D3D driver: Adreno number 650', b + 8)
    lab('id', 'Tell Windows and the D3D driver: chip revision 0x28A0014', b + 16)
lab('power', 'Do not send a component list to the SC8280XP power plug-in', 0x32A4D8)
lab('fw', 'GMU firmware length: 10387 words (was 13798)', 0x356C48)
lab('fw', 'SQE firmware length: 7907 words (was 10806)', 0x3500B8)
lab('regs', 'PC_DBG_ECO_CNTL (prim FIFO threshold) = 0x300200, the A650 value', 0x182A74)
lab('regs', 'RBBM_GBIF_CLIENT_QOS_CNTL = 3, the A650 value', 0x1835EC)
lab('hook', 'Call DxgkInitialize through the hook at 0xAF20', 0x14D44)
lab(
    'nodisp',
    'Screen surfaces: no address reservation in Qualcomm\'s display page table, return success',
    *range(0x2F7538, 0x2F7548, 4),
)
lab(
    'power',
    'Default of the "Preemption" setting: 1 (switch only between whole command buffers) instead of 0x1A (interrupt a frame in the middle). This cured the WebGL Aquarium freeze',
    0x351B58,
)
lab('diag', 'Send "reset from timeout" through the log stub at 0xB25C', 0x14968, 0x1496C)
lab(
    'video',
    'Video SMMU table for video hardware 6.1.0: the four contexts of the SM8250 (banks 10, 12, 11, 13) instead of the five of the SC8280XP (10, 14, 12, 15, 59). Copied from the driver\'s own table at 0x220400, count 4',
    *range(0x21FFE0, 0x220138, 4),
)
lab(
    'video',
    'Ordinary picture buffers use the common non-secure SMMU context; the SM8250 has no separate one for them',
    0x384ED4,
)
lab(
    'video',
    'Do not send SET_FEATURES (0x110007) to the video firmware, report success: the SM8250 firmware does not know it and stops',
    0x399968,
    0x39996C,
)
lab(
    'video',
    'H.264 motion vector buffer: room for 33 pictures instead of 17 or 8 (1/2); this firmware wants 32',
    0x3A6ED8,
)
lab(
    'video',
    'H.264 motion vector buffer x 9/8 (2/2), and a bigger persist buffer: this firmware keeps its bin area (6 bytes per pixel) inside it. The size is now the larger of "driver size x 4" (enough up to 1080p) and "driver size + bin area" (needed for 1440p and 4K). Too small = the firmware stops and all video stays green until a restart. Written over a logging-only block',
    *range(0x3A70C4, 0x3A70DC, 4),
)
lab(
    'video',
    'D3D12 decoding uses one more buffer (type 0xD). This firmware wants its size to be larger than what it needs, the driver reports exactly that size: report one byte more. The memory itself is a whole number of pages and does not change',
    0x6AFBC,
    0x6AFC0,
    0x6AFC4,
)
lab(
    'video',
    'H.265 motion vector buffer: room for 33 pictures (1/2). H.265 is not offered to programs yet, see the decoder list in the D3D11 driver',
    0x3A6BFC,
)
lab(
    'video',
    'H.265 motion vector buffer x 9/8 (2/2) and persist buffer x 8: at 720p this firmware wants 21,625,088 bytes. Written over a logging-only block',
    *range(0x3A6E58, 0x3A6E68, 4),
)
lab(
    'video',
    'Requests to a lower driver: if its object is missing, return an error instead of using address 0 (blue screen 0x7E in boot #212, after the video firmware had stopped). Written over the arguments of a log call',
    0x9A90,
    *range(0x9AAC, 0x9AC8, 4),
)
lab(
    'video',
    'Always allocate the decode statistics buffer, not only in debug mode: this firmware writes to address 0 and crashes without it',
    0x38A4C0,
)
lab('video', 'Decode statistics buffer for 64 pictures of 160 bytes (the firmware wants at least 32)', 0x38A4C8)
REG = [  # code written over a function that is no longer reachable (display function 0x310)
    (
        0xAF20,
        0xAF3C,
        'hook',
        'If umi-display.sys is loaded, call its HookInit(driver, registry path, data, DxgkInitialize); otherwise go straight to DxgkInitialize',
    ),
    (0xB160, 0xB18C, 'cache', 'Flush the 32 KB SQE firmware from the CPU cache before the GPU reads it'),
    (0xB190, 0xB1D0, 'cache', 'Flush the 64 KB command ring and the 4 KB scratch page from the CPU cache'),
    (0xB1D0, 0xB244, 'diag', 'Log one line through a function pointer at 0x2E7F08 (empty = no log)'),
    (0xB244, 0xB25C, 'diag', 'Text for that line: "S%u I=%x/%x R=%x H=%x"'),
    (0xB25C, 0xB270, 'diag', 'Log "reset from timeout", then run the real function'),
    (
        0xB280,
        0xB298,
        'regs',
        'Two more start-up registers that Qualcomm\'s SM8250 driver writes: 0x26C8 = 0x3FFFF, 0x2634 = 1',
    ),
    (0xB298, 0xB2E4, 'diag', 'Load the bugcheck arguments with the saved GPU state and the last error lines'),
    (0xB2E4, 0xB2F4, 'regs', 'UCHE_CMDQ_CONFIG = 0x66906 (SM8250 value, A690 uses 0x90)'),
    (
        0xB2F8,
        0xB314,
        'power',
        'Engine filter: keep 3D, copy and the video engines; turn off the display blitter, the rotator and engine 3',
    ),
    (0xB320, 0xB3D0, 'diag', 'Counters for interrupts, submissions, DPCs and power changes, stored from 0x2E7F10'),
    (
        0xB3D0,
        0xB408,
        'secure',
        'Ask TrustZone to let the GPU switch its own page tables (SMC 0x42000C1B); without it nothing can be drawn',
    ),
    (0xB408, 0xB474, 'diag', 'Save command processor and busy registers before a reset'),
    (0xB480, 0xB4D8, 'diag', 'Save the SMMU fault registers before a reset'),
    (
        0x11118,
        0x1114C,
        'diag',
        'Qualcomm\'s empty error-log function now stores the source line and caller of the first 16 errors at 0x2E7F20',
    ),
]
GROUPS = {
    'merge': 'Our helper code in the same file',
    'fw': 'Firmware',
    'id': 'Chip identity',
    'start': 'Start-up',
    'gmu': 'GPU power controller (GMU)',
    'secure': 'TrustZone calls',
    'regs': 'GPU registers and memory layout',
    'power': 'Power and engines',
    'cache': 'CPU cache and compression',
    'reset': 'GPU reset path',
    'nodisp': 'Qualcomm\'s SC8280XP display code off',
    'hook': 'Hook for umi-display.sys',
    'diag': 'Logging only',
    'ver': 'Version',
    'ru': 'Three render units',
    'cfg': '650 feature block',
    'mem': 'Tile memory',
    'sc': 'Shader compiler',
    'wa': '650 hardware workarounds',
    'lrz': 'Early depth test (LRZ)',
    'smmu': 'SMMU',
    'clk': 'Speed table',
    'prr': 'SMMU driver',
    'd12': 'Direct3D 12 on the 650',
    'comp': 'Shader compiler',
    'video': 'Hardware video decoder',
    'level': 'Feature level',
    'wow': '32-bit programs (the D and P numbers name the same change in the 64-bit files)',
}
lab('video', 'Starting a video encoder no longer asks the secure world to move buffers into protected memory: this phone refuses, and Windows stopped (0x10E)', 0x312840)
# ---- explanations: D3D11 -----------------------------------------------------------------------------------------------------------
U = {}
ul_89c = 'Descriptor prefetch off: on every draw the driver counted textures, samplers and constants in 25 slots per shader stage, even when only one constant changed. The driver switches the setting on again later, so these writes alone have no effect: see the four reads'
U.update({r: ('wa', ul_89c) for r in (0xD13B8, 0xD1DE8, 0x2BD134, 0x2BDB30)})
U.update({r: ('wa', 'Descriptor prefetch off: read the setting as 0. Per draw the driver recounted all textures, samplers and constants; about 10% less CPU time per draw') for r in (0x9ADF0, 0x9B334, 0x26B93C, 0x26BE84)})
for c, base in (('arm64', 0x144F14), ('arm64ec', 0x34FD1C)):
    U.update(
        {
            base
            + 4
            * i: (
                'video',
                f'Decoder list: leave out profiles 6, 7 (H.265), 8, 9 (VP9) and 10 (VP8). The signed SM8250 video firmware of this phone has no VP9/VP8 code for Windows, and H.265 pictures are still damaged after the first one. Programs use the CPU if they can ({c})',
            )
            for i in range(9)
        }
    )


def ul(g, t, *r):
    for x in r:
        U[x] = (g, t)


for f, c in ((0xAD324, 'arm64'), (0x2A6124, 'arm64ec')):
    ul('ru', f'Default render-unit count 2 -> 3 ({c})', f)
    ul(
        'ru',
        f'Same defaults written with fewer instructions, to make room for setting +0x11F4 to 2 ({c})',
        *[f + 0x12C + o for o in (0, 4, 0x1C, 0x20, 0x28, 0x2C, 0x30, 0x34)],
    )
for c, cfg, fin, fmov, ccu, cmov, cc, wl, tpl, vpc, br in (
    ('arm64', 0xA1BD0, 0xA15B0, 0xA15E0, 0x81B44, 0x81B50, 0xBFF18, 0xA26F0, (0x7B8B0, 0xA400C), 0x7B690, 0xA1710),
    (
        'arm64ec',
        0x265D44,
        0x265710,
        0x265740,
        0x29F254,
        0x29F260,
        0x2CFFD8,
        0x2A8C90,
        (0x298B28, 0x2AA5AC),
        0x298908,
        0x265870,
    ),
):
    ul(
        'cfg',
        f'Every chip that reaches this point gets the Adreno 680 feature block, with 3 render units and a largest tile width of 960 (must be a multiple of 96 on the 650) ({c})',
        *[cfg + i for i in (0, 4, 8, 12)],
    )
    ul('mem', f'650: take 3 x 64 KB of tile memory for the colour/depth cache ({c})', fin, fmov)
    ul('mem', f'650: same size in the RB_CCU_CNTL value ({c})', ccu, cmov)
    ul(
        'sc',
        f'Compile shaders for GPU 0x6050000 (650). It was left unset, so no shader could be built ({c})',
        cc,
        cc + 4,
    )
    ul(
        'mem',
        f'Cache size choice: always use the check that includes the depth cache. The other check let the depth cache lie on top of the depth buffer (GPU stopped in Minecraft) ({c})',
        *((0xA6810, 0xA6854) if c == 'arm64' else (0x2AD540, 0x2AD584)),
    )
    ul(
        'mem',
        f'New code for the function that places the colour/depth buffers in tile memory: round each one up to 0x3000 bytes (needed with 3 render units) instead of 0x1000 ({c})',
        *[(0x32FF0 if c == 'arm64' else 0x254568) + 4 * i for i in range(22)],
    )
    ul(
        'mem',
        f'Tile width in steps of 96 pixels (3 render units x 32) instead of 32 ({c})',
        *[(0x7F800 if c == 'arm64' else 0x29CE80) + 4 * i for i in range(4)],
    )
    ul(
        'mem',
        f'First tile width tried: window width rounded up to a multiple of the step by division; the original mask only works for powers of two ({c})',
        *(
            (0x332D4, 0x332E4, 0x332F4, 0x332FC, 0x33304, 0x33594, 0x3359C, 0x335A8, 0x335B0, 0x335B4)
            if c == 'arm64'
            else (0x254848, 0x254858, 0x254868, 0x254870, 0x254878, 0x254AFC, 0x254B0C, 0x254B18, 0x254B20, 0x254B24)
        ),
    )
    ul(
        'wa',
        f'The unused 690 entry of the workaround list becomes the 650 entry: chip 0x28A, revision 0x14 ({c})',
        wl,
        wl + 0x10,
        wl + 0x14,
    )
    ul('wa', f'Workaround flags 29, 30, 31 in one step ({c})', wl + 0x58)
    ul('wa', f'Workaround flag 22: RB_DBG_ECO_CNTL = 0x04100000 ({c})', wl + 0x68)
    ul('wa', f'TPL1_DBG_ECO_CNTL = 0x01008000 ({c})', *[x + i for x in tpl for i in (0, 4)])
    ul('wa', f'VPC_DBG_ECO_CNTL = 0x02000000 ({c})', vpc)
    on = (
        (0x7C4FC, 0x7CF2C, 0x96FF8, 0x9F35C, 0x7D038)
        if c == 'arm64'
        else (0x299874, 0x29A2CC, 0x26812C, 0x27D4B0, 0x29A3DC)
    )
    ul(
        'lrz',
        f'Early depth test (LRZ) off (test only, it did not cure the Aquarium freeze): always act as if the driver\'s own "LRZ off" switch (+0x1164) is set ({c})',
        *on[:4],
    )
    ul('lrz', f'LRZ off: RB_LRZ_CNTL = 0 ({c})', on[4])

for c, dec, tab in (
    ('arm64', (0x93248, 0x9324C), (0x62CA4, 0x6AF68, 0xFCAC0, 0x12B870, 0x133490, 0x13401C)),
    ('arm64ec', (0x279628, 0x27962C), (0x2759C8, 0x280AB4, 0x2FFA48, 0x32F208, 0x338AB0, 0x33963C)),
):
    ul(
        'mem',
        f'Never compress 24-bit depth (D24S8). The driver already did this for some depth buffers that shaders can read; now always, needed for the change of the fill format ({c})',
        *dec,
    )
    ul(
        'mem',
        f'Fill and copy D24S8 as ordinary RGBA8 (0x30) instead of the special format 0x91. With 0x91 the GPU could still apply the colour conversion of a playing video, and about 1 in 6 depth clears got a wrong value ({c})',
        *tab,
    )
files = []


def diff_pe(name, orig, new, labels, regions, blobs=()):
    a, b = orig, bytearray(new)
    pe = pefile.PE(data=a, fast_load=True)
    skip = set()
    cs = pe.OPTIONAL_HEADER.get_file_offset() + 64
    sd = pe.OPTIONAL_HEADER.DATA_DIRECTORY[4].get_file_offset()
    cert = pe.OPTIONAL_HEADER.DATA_DIRECTORY[4].VirtualAddress
    skip |= {cs, sd, sd + 4}
    out = []
    done = set()
    for off, size, src, cut, text in blobs:
        out.append(dict(off=off, size=size, file=src, cut=cut, group='fw', text=text, rva=pe.get_rva_from_offset(off)))
        done |= set(range(off, off + size, 4))
    for s, e, g, t in regions:
        o = pe.get_offset_from_rva(s)
        out.append(
            dict(
                off=o,
                rva=s,
                old=a[o : o + e - s].hex(),
                new=b[o : o + e - s].hex(),
                group=g,
                text=t,
                code=t[:4] != 'Text',
            )
        )
        done |= set(range(o, o + e - s, 4))
    for o in range(0, cert, 4):
        if a[o : o + 4] == b[o : o + 4] or o in skip or o in done:
            continue
        r = pe.get_rva_from_offset(o)
        if name == 'qcdxkm8280.sys' and r == 0x3F0094:
            out.append(
                dict(off=o, rva=r, old=a[o : o + 4].hex(), new='REV', group='ver', text='File version 30.0.4375.<rev>')
            )
            continue
        assert r in labels, f'{name}: no explanation for {r:#x} {a[o:o+4].hex()} -> {b[o:o+4].hex()}'
        g, t = labels[r]
        sec = pe.get_section_by_rva(r)
        last = out[-1] if out else None
        if last and last.get('text') == t and last['off'] + len(last['old']) // 2 == o:
            last['old'] += a[o : o + 4].hex()
            last['new'] += b[o : o + 4].hex()
        else:
            out.append(
                dict(
                    off=o,
                    rva=r,
                    old=a[o : o + 4].hex(),
                    new=b[o : o + 4].hex(),
                    group=g,
                    text=t,
                    code=r
                    not in (0x182A74, 0x1835EC, 0x183334, 0x183394, 0x1833A0, 0x1833AC, 0x1833B8, 0x18343C, 0x183508),
                )
            )
    files.append(dict(name=name, sha=hashlib.sha256(a).hexdigest(), size=len(a), pe=True, patches=out))


ko, kn = (X / 'qcdxkm8280.sys').read_bytes(), (D / 'qcdxkm8280.sys').read_bytes()
# ---- merged helper code: two new sections in place of Qualcomm's signature, and the header fields that announce them ---------------------
pk = pefile.PE(data=kn, fast_load=True)
S0 = pefile.PE(data=ko, fast_load=True)
APP = S0.OPTIONAL_HEADER.DATA_DIRECTORY[4].VirtualAddress
AEND = max(s.PointerToRawData + s.SizeOfRawData for s in pk.sections)
assert pk.sections[-2].Name.startswith(b'.umi') and pk.sections[-2].PointerToRawData == APP
for o_ in range(0, S0.OPTIONAL_HEADER.SizeOfHeaders, 4):
    lab(
        'merge',
        'File header: two more sections (.umi code, .umid data), new entry point (it starts our code, which calls Qualcomm\'s own entry point), larger image, and the import, exception and relocation tables copied to .umid and extended',
        o_,
    )
for r_, t_ in (
    (0x451C0, 'end of the video interrupt'),
    (0x59530, 'read a reply of the video firmware'),
    (0x59970, 'write a command to the video firmware'),
):
    lab('hook', f'Hook for our video translation: {t_}', r_)
REG = list(REG) + [
    (0x17E590 + 0x20 * i, 0x17E5A8 + 0x20 * i, 'hook', t_)
    for i, t_ in enumerate(
        (
            'Small stub in unused space: call our "write command" function if it is there, else the original',
            'Small stub: the same for "read reply"',
            'Small stub: the same for the video interrupt',
        )
    )
]
lab(
    'video',
    'VP9 motion buffer 0x880000 -> 0x8A0000: the video firmware of the phone needs 0x898200',
    0x3A66D0,
    0x3A68F4,
)
diff_pe(
    'qcdxkm8280.sys',
    ko,
    kn,
    K,
    REG,
    (
        (
            q.GMU_FILE_OFF,
            q.GMU_MAX_SIZE,
            'a650_gmu.bin',
            0,
            'Adreno 650 GMU firmware over the A690 one, rest filled with zeros',
        ),
        (
            q.SQE_FILE_OFF,
            q.SQE_MAX_SIZE,
            'a650_sqe.fw',
            4,
            'Adreno 650 SQE (command processor) firmware without its first 4 bytes, rest filled with zeros',
        ),
    ),
)
blob = kn[APP:AEND]
files[-1]['append'] = blob
files[-1]['append_sha'] = hashlib.sha256(blob).hexdigest()
n = 'qcdx11arm64xum8280.dll'
diff_pe(n, (X / n).read_bytes(), (D / n).read_bytes(), U, [])
import d3d12_650

n = 'qcdx12arm64xum8280.dll'
diff_pe(n, (X / n).read_bytes(), (D / n).read_bytes(), {r: ('d12', t) for r, _, _, t in d3d12_650.VIDEO12}, [])
import compiler_650

n = 'qcdxarm64xcompiler8280.dll'
diff_pe(n, (X / n).read_bytes(), (D / n).read_bytes(), {r: ('comp', t) for r, _, _, t in compiler_650.PATCHES}, [])
# ---- 32-bit programs: Direct3D 11 and its shader compiler, for ARM (Thumb code) and x86 (CHPE: ARM64 code inside) ----------------------------
import wow32_650

for n, tab in wow32_650.FILES.items():
    a, b = (X / n).read_bytes(), (D / n).read_bytes()
    pe = pefile.PE(data=a, fast_load=True)
    s = pe.sections[0]
    c = bytearray(a)
    out = []
    for r, o, w, text in tab:
        out.append(dict(off=pe.get_offset_from_rva(s.VirtualAddress) + r - s.VirtualAddress, rva=r, old=o, new=w, group='wow', text=text, code=True, thumb='arm32' in n))
    h = s.get_file_offset() + 8
    if a[h : h + 4] != b[h : h + 4]:
        out.append(dict(off=h, rva=h, old=a[h : h + 4].hex(), new=b[h : h + 4].hex(), group='wow', text='File header: the code section now also covers the added code'))
    for f in out:
        c[f['off'] : f['off'] + len(f['new']) // 2] = bytes.fromhex(f['new'])
    o_ = pe.OPTIONAL_HEADER
    end = o_.DATA_DIRECTORY[4].VirtualAddress
    for x in (o_.get_file_offset() + 64, o_.DATA_DIRECTORY[4].get_file_offset(), o_.DATA_DIRECTORY[4].get_file_offset() + 4):
        c[x : x + 4] = b[x : x + 4]
    assert c[:end] == b[:end], n + ': unexplained difference'
    files.append(dict(name=n, sha=hashlib.sha256(a).hexdigest(), size=len(a), pe=True, patches=out))
# ---- configuration files --------------------------------------------------------------------------------------------------------------
DISP, GPU = bytes.fromhex('e49a0736e8782d45af500cff78b2f1ca'), bytes.fromhex('12c733989232fb4fb0f42bd20e1f7f66')
T = b'\0\0\x08\0'
for n in ('qcdxkmbase8280.bin', 'qcdxkmbase8280_54.bin', 'qcdxkmbase8280_75.bin', 'qcdxkmext8280_QRD.bin'):
    a = ((X if (X / n).exists() else A / 'extracted_ext') / n).read_bytes()
    b = (D / n).read_bytes()
    assert len(a) == len(b)
    F = []

    def fld(o, size, g, t):
        if a[o : o + size] != b[o : o + size]:
            F.append(dict(off=o, old=a[o : o + size].hex(), new=b[o : o + size].hex(), group=g, text=t))

    i = -1
    while (i := a.find(DISP, i + 1)) >= 0:
        fld(
            i,
            16,
            'smmu',
            (
                'SMMU of the adapter: SC8280XP display SMMU -> GPU SMMU (the only one qcsmmu8250 offers)'
                if 'ext' in n
                else 'Rotator/crypto engine: no SMMU (does not exist here; the driver waited 30 s for it)'
            ),
        )
    i = a.find(b'GraphicsGmuPT\0\0\0\x08\0')
    if i >= 0:
        fld(i + 18, 1, 'smmu', 'GMU page table: SMMU context type 4 -> 3 (Adreno 650)')
    if 'base' in n:
        f0, w0 = a.index(b'GRAPHICS_FREQ_CONTROL\0'), a.index(b'GRAPHICS_BW_CONTROL\0')
        p = f0
        k = 0
        u = lambda d, o: struct.unpack_from('<Q', d, o)[0]
        while (p := a.find(b'PSTATE\0' + T, p, w0)) >= 0:
            if u(a, p + 0x17):
                fld(p + 0x17, 8, 'clk', f'Step {k} speed: {u(a, p+0x17)/1e6:g} -> {u(b, p+0x17)/1e6:g} MHz')
                fld(p + 0x4B, 8, 'clk', f'Step {k} voltage level: {u(a, p+0x4B)} -> {u(b, p+0x4B)}')
                fld(p + 0x57, 8, 'clk', f'Step {k} ACD (voltage droop) setting: {u(a, p+0x57):#x} -> {u(b, p+0x57):#x}')
                k += 1
            p += 8
        for base, w in ((f0, 'speed'), (w0, 'memory bandwidth')):
            z = a.index(b'TRUE\0', base) + 5
            for o in (z + 4, z + 16):
                fld(o, 8, 'clk', f'Default {w} step: {u(a, o)} -> {u(b, o)}')
    c = bytearray(a)
    for f in F:
        c[f['off'] : f['off'] + len(f['new']) // 2] = bytes.fromhex(f['new'])
    assert bytes(c) == b, n + ': unexplained difference'
    files.append(
        dict(
            name=n, sha=hashlib.sha256(a).hexdigest(), size=len(a), pe=False, patches=sorted(F, key=lambda f: f['off'])
        )
    )
# ---- SMMU driver ------------------------------------------------------------------------------------------------------------------------
a = (OUT / 'smmu-original.sys').read_bytes()
pe = pefile.PE(data=a, fast_load=True)
files.append(
    dict(
        name='qcsmmu8250.sys',
        sha=hashlib.sha256(a).hexdigest(),
        size=len(a),
        pe=True,
        optional=True,
        patches=[
            dict(
                off=pe.get_offset_from_rva(r),
                rva=r,
                old=struct.pack('<I', o).hex(),
                new=struct.pack('<I', w).hex(),
                group='prr',
                text=t,
                code=True,
            )
            for r, o, w, t in (
                (
                    0x3E9E8,
                    0xB9400115,
                    0x52800015,
                    'Do not read the chip ID at the SC8180X address (bugcheck 0x124 on SM8250); report "unknown chip"',
                ),
                (
                    0x1B9EC,
                    0x97FFDD35,
                    0x1400001D,
                    'Skip the sparse-texture (PRR) register, whose write hangs the CPU here; report success',
                ),
                (
                    0x2D6E8,
                    0x54000360,
                    0x1400001B,
                    'Allow reserving GPU addresses before the page table is attached, as qcdx8280 does',
                ),
            )
        ]
        + [
            dict(
                off=pe.get_offset_from_rva(0x128C0),
                rva=0x128C0,
                old='fd7bbea9fd030091e00f00f9281c0053e8430039e21700b9e80f40f908a1009108610091e9434039e903092a080140b90101090be90f40f9',
                new='084040b90801210b092848f92931088b8afc88528ae8ae72eb9f9e52ebffbd729f3f03d52a3900b92b3d00b9221100b99f3f03d5c0035fd6',
                group='prr',
                code=True,
                text='Attaching a page table (write of TCR2) now also writes the memory types MAIR0 = 0x774447E4 and MAIR1 = 0xEFFFF4FF. The driver writes them only once, before the last GPU power-up, so they were random. Type 4 is 0xFF instead of Qualcomm\'s 0x4F: SM8250 only checks the CPU caches for that type, so no manual cache flushing is needed',
            )
        ],
    )
)
for f in files:
    f['patches'].sort(key=lambda p: p['off'])
    pre = {
        'qcdxkm8280.sys': 'K',
        'qcdx11arm64xum8280.dll': 'D',
        'qcdx12arm64xum8280.dll': 'T',
        'qcdxarm64xcompiler8280.dll': 'P',
        'qcsmmu8250.sys': 'S',
        'qcdx11arm32um8280.dll': 'F',
        'qcdxarm32compiler8280.dll': 'G',
        'qcdx11chpeum8280.dll': 'H',
        'qcdxchpecompiler8280.dll': 'J',
        'qcdx12arm32um8280.dll': 'M',
        'qcdx12chpeum8280.dll': 'N',
        'qcdxkmbase8280.bin': 'A',
        'qcdxkmbase8280_54.bin': 'B',
        'qcdxkmbase8280_75.bin': 'C',
        'qcdxkmext8280_QRD.bin': 'E',
    }[f['name']]
    for i, p in enumerate(f['patches'], 1):
        p['id'] = f'{pre}{i:03d}'
# ---- INF ----------------------------------------------------------------------------------------------------------------------------------
io_, in_ = [(d / 'qcdx8280.inf').read_bytes() for d in (X, D)]
inf_sha = hashlib.sha256(io_).hexdigest()
rev = int(pefile.PE(str(D / 'qcdxkm8280.sys')).VS_FIXEDFILEINFO[0].FileVersionLS & 0xFFFF)
import difflib

ta, tb = [x.decode('utf-16').splitlines(True) for x in (io_, in_)]
full = ''.join(ta)
INF = []
infmd = ''
for t, i, j, k, l in difflib.SequenceMatcher(None, ta, tb, False).get_opcodes():
    if t == 'equal':
        continue
    b0 = i if t == 'replace' else i - 1
    while full.count(''.join(ta[b0:j])) != 1:
        b0 -= 1
    old = ''.join(ta[b0:j])
    new = ''.join(ta[b0:i] + tb[k:l]).replace(f'4375.{rev}', '4375.{rev}')
    INF.append((old, new))
    infmd += (
        ''.join('- ' + x.rstrip() + '\n' for x in ta[i:j])
        + ''.join('+ ' + x.rstrip() + '\n' for x in tb[k:l] if x.strip())
        + '\n'
    )
infsrc = ''.join(f'  ({o!r},\n   {n!r}),\n' for o, n in INF)
fwh = {
    n: hashlib.sha256((R / 'gpu-port/firmware' / n).read_bytes()).hexdigest()
    for n in (
        'a650_gmu.bin',
        'a650_sqe.fw',
        'a650_zap.elf',
        'venus-umi/venus.mbn',
        'a650_zap.mdt',
        'a650_zap.b00',
        'a650_zap.b01',
        'a650_zap.b02',
    )
}
tpl = (OUT / 'template.py').read_text()
table = '[\n'
for f in files:
    table += f"  dict(name={f['name']!r}, sha256={f['sha']!r}, size={f['size']}, pe={f['pe']}, optional={f.get('optional', False)}, append={'HELPER' if 'append' in f else None}, patches=[\n"
    for p in f['patches']:
        if 'file' in p:
            table += (
                f"    ({p['id']!r}, {p['off']:#x}, FW({p['file']!r}, {p['cut']}, {p['size']}), None, {p['text']!r}),\n"
            )
        else:
            table += f"    ({p['id']!r}, {p['off']:#x}, {p['old']!r}, {'REV' if p['new'] == 'REV' else repr(p['new'])}, {p['text']!r}),\n"
    table += '  ]),\n'
import zlib, base64, textwrap

enc = '\n'.join(textwrap.wrap(base64.b64encode(zlib.compress(blob, 9)).decode(), 160))
py = (
    tpl.replace('@@TABLE@@', table + ']')
    .replace('@@HELPER@@', enc)
    .replace('@@HELPERSHA@@', files[0]['append_sha'])
    .replace(
        '@@ZAPS@@', ', '.join(f"'{z}': '{fwh[z]}'" for z in fwh if z.startswith('a650_zap.') and z != 'a650_zap.elf')
    )
    .replace('@@REV@@', str(rev))
    .replace('@@INFSHA@@', inf_sha)
    .replace('@@INF@@', infsrc)
    .replace('@@GMU@@', fwh['a650_gmu.bin'])
    .replace('@@SQE@@', fwh['a650_sqe.fw'])
    .replace('@@ZAP@@', fwh['a650_zap.elf'])
    .replace('@@VENUS@@', fwh['venus-umi/venus.mbn'])
)
(OUT / 'patch_qcdx8280_umi.py').write_text(py)
# ---- PATCHES.md ---------------------------------------------------------------------------------------------------------------------------
m = (OUT / 'intro.md').read_text().replace('@@REV@@', str(rev))
m += (
    '\n## Files\n\n| File | Size | SHA-256 of the original | Changes |\n|---|---|---|---|\n'
    + ''.join(f"| `{f['name']}` | {f['size']} | `{f['sha']}` | {len(f['patches'])} |\n" for f in files)
    + f'| `qcdx8280.inf` | {len(io_)} | `{inf_sha}` | text, see the end |\n| `qcdxkmsuc8280.mbn` | | not used | whole file replaced by `a650_zap.elf` |\n| `qcvss8280.mbn` | | not used | whole file replaced by `venus-umi/venus.mbn` |\n'
    + ''.join(f'| `{n}` (firmware, unchanged input) | | `{h}` | |\n' for n, h in fwh.items())
)
for f in files:
    m += f"\n## {f['name']}\n"
    gs = []
    if 'append' in f:
        m += f"\n**Appended block:** {len(f['append'])} bytes at file offset `{APP:#x}` (where Qualcomm's signature was), RVA `{pk.sections[-2].VirtualAddress:#x}`, SHA-256 `{f['append_sha']}`. This is our own code (display, video translation, video power, GPU power), built from `gpu-port/umi-display/umi-display.c`, `gpu-port/umi-cpufreq/vidpwr.c` and `gpu-port/gpu-power/pipagpu.c` by `build_merged.py` and joined by `merge_pe.py`. The script carries it inside.\n"
    for p in f['patches']:
        if p['group'] not in gs:
            gs.append(p['group'])
    for g in [x for x in GROUPS if x in gs]:
        m += f'\n### {GROUPS[g]}\n\n'
        P = [p for p in f['patches'] if p['group'] == g]
        small = [p for p in P if 'file' not in p and len(p['new']) <= 40]
        big = [p for p in P if p not in small]
        if small:
            m += (
                '| ID | File offset | RVA | Old hex | New hex | Old code | New code | What it does |\n|---|---|---|---|---|---|---|---|\n'
                if f['pe']
                else '| ID | File offset | Old hex | New hex | What it does |\n|---|---|---|---|---|\n'
            )
            for p in small:
                isa = thumb if p.get('thumb') else md
                t = p['text'].replace('|', '\\|')
                w = lambda h: ' '.join(h[i : i + 8] for i in range(0, len(h), 8))
                if f['pe']:
                    c = (
                        [
                            ' ; '.join(asm(bytes.fromhex(p[k]), p['rva'], isa)) if p.get('code') else 'data'
                            for k in ('old', 'new')
                        ]
                        if p['new'] != 'REV'
                        else ['data', 'data']
                    )
                    new = 'revision, then 4375' if p['new'] == 'REV' else f"`{w(p['new'])}`"
                    m += f"| {p['id']} | `{p['off']:#x}` | `{p['rva']:#x}` | `{w(p['old'])}` | {new} | `{c[0]}` | `{c[1]}` | {t} |\n"
                else:
                    m += f"| {p['id']} | `{p['off']:#x}` | `{p['old']}` | `{p['new']}` | {t} |\n"
        for p in big:
            m += (
                f"\n**{p['id']}** at file offset `{p['off']:#x}`"
                + (f", RVA `{p['rva']:#x}`" if 'rva' in p else '')
                + f": {p['text']}\n"
            )
            if 'file' in p:
                m += (
                    f"\nWhole contents of `{p['file']}`"
                    + (f" from byte {p['cut']}" if p['cut'] else '')
                    + f", {p['size']} bytes of space.\n"
                )
                continue
            m += '\n```\n'
            if p.get('thumb'):
                m += f"old {p['old']}\nnew {p['new']}\n\n" + ''.join(x + '\n' for x in asm(bytes.fromhex(p['new']), p['rva'], thumb))
            elif p.get('code'):
                o, w = bytes.fromhex(p['old']), bytes.fromhex(p['new'])
                ao, aw = asm(o, p['rva']), asm(w, p['rva'])
                m += f"{'RVA':8}  {'old':8}  {'new':8}  new code\n"
                for i in range(0, len(w), 4):
                    m += f"{p['rva'] + i:#08x}  {o[i:i+4].hex()}  {w[i:i+4].hex()}  {aw[i // 4]}\n"
            else:
                m += f"old {p['old']}\nnew {p['new']}\n"
            m += '```\n'
m += '\n## qcdx8280.inf\n\n```diff\n' + infmd.rstrip() + '\n```\n'
m += (OUT / 'outro.md').read_text().replace('@@REV@@', str(rev))
(OUT / 'PATCHES.md').write_text(m)
print('OK', [(f['name'], len(f['patches'])) for f in files], 'rev', rev)
