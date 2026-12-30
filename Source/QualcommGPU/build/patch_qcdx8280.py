#!/usr/bin/env python3
"""
Reproducible Stage 2 patcher for qcdxkm8280.sys (v30.0.4375.5500, SC8280XP / Adreno 690)
targeting Xiaomi Mi 10 (umi, SM8250 / Adreno 650v3).

Patches applied:
  1. GMU firmware:
     - Embed a650_gmu.bin (41,548 B = 10,387 dwords) into chip-113 GMU slot @ file 0x1a60c0 (55,192 B)
     - Patch PAGE 0x140356c48: mov w23, #13798 -> mov w23, #10387
  2. SQE microcode:
     - Embed a650_sqe.fw[4:] (31,628 B = 7,907 dwords, skipping leading 0x00000000) into chip-113 SQE slot @ file 0x200360 (43,224 B)
     - Patch PAGE 0x1403500b8: mov w12, #10806 -> mov w12, #7907
  3. ChipInfo routing:
     - Patch PAGE 0x140347a00..0x140347a1c (replacing redundant stack-bounce copy into [x20 + 4360])
       to force family=113 (SC8280XP), soc_id=449, minor=0, major=1
  4. PE CheckSum recalculation
"""

import argparse
import hashlib
import struct
import pefile

# 1. GMU firmware (chip 113)
GMU_FILE_OFF = 0x1A60C0
GMU_MAX_SIZE = 55192  # 13798 * 4
GMU_COUNT_RVA = 0x356C48
ORIG_MOV_W23_13798 = 0x5286BCD7  # mov w23, #13798

# 2. SQE microcode (chip 113)
SQE_FILE_OFF = 0x200360
SQE_MAX_SIZE = 43224  # 10806 * 4
SQE_COUNT_RVA = 0x3500B8
ORIG_MOV_W12_10806 = 0x528546CC  # mov w12, #10806

# 3. ChipInfo copy into [x20 + 4360] (8 instructions @ 0x347a00..0x347a1c)
CHIPINFO_RVA = 0x347A00
ORIG_CHIPINFO_INSNS = [
    0xA9002568,  # stp x8, x9, [x11]
    0xF900096A,  # str x10, [x11, #16]
    0x8B0C028B,  # add x11, x20, x12
    0x9100C3EC,  # add x12, sp, #48
    0xA9402588,  # ldp x8, x9, [x12]
    0xF940098A,  # ldr x10, [x12, #16]
    0xA9002568,  # stp x8, x9, [x11]
    0xF900096A,  # str x10, [x11, #16]
]

# 4. SMEM ChipInfo helpers (.text):
#    0x8a458: GetSmemChipVersion: ldr w8, [x20, #12] -> mov w8, #0x10000 (rev 1.0)
#    0x8a498: GetSmemChipId:      ldr w8, [x20, #8]  -> mov w8, #449     (SC8280XP)
#    0x8a4d8: GetSmemChipFamily:  ldr w8, [x20, #20] -> mov w8, #113     (SC8280XP)
SMEM_VER_RVA = 0x08A458
ORIG_LDR_W8_X20_12 = 0xB9400E88  # ldr w8, [x20, #12]
SMEM_ID_RVA = 0x08A498
ORIG_LDR_W8_X20_8 = 0xB9400A88  # ldr w8, [x20, #8]
SMEM_FAMILY_RVA = 0x08A4D8
ORIG_LDR_W8_X20_20 = 0xB9401688  # ldr w8, [x20, #20]

# 5. Skip AcpiPepComponentInfoSend @ 0x32a4d8 (SC8280XP-only PEP GUID 09195dae-6bd7-4a9c-8f3b-c835873d4dae)
PEP_COMP_SEND_RVA = 0x32A4D8
ORIG_BL_PEP_COMP_SEND = 0x97FF2952  # bl 0x1402f4a20

# 5b. SM8250 Adreno 650 Hardware Bringup Patch Tables (Tiers 1-4, 42 instructions)
#     Each entry: (rva, expected_file_off, orig_word, new_word, description)
SM8250_TIER1_BRINGUP = [
    # Tier 1 (6 insns): Code 43 GUID waits + Display-Bypass + PIL + RBBM_CHIP_ID
    (0x3336C4, 0x271AC4, 0x97FFFB5F, 0x52800000, "Tier 1 #1: mov w0, #0 (skip SC8280XP GUID wait #1)"),
    (0x333704, 0x271B04, 0x97FFFBEF, 0x52800000, "Tier 1 #2: mov w0, #0 (skip SC8280XP GUID wait #2)"),
    (0x333874, 0x271C74, 0xF0000528, 0x1400005E, "Tier 1 #3: b 0x1403339ec (display bypass)"),
    (0x333AD4, 0x271ED4, 0xD63F0260, 0x52800000, "Tier 1 #4: mov w0, #0"),
    (0x3506A8, 0x28EAA8, 0x97FFE536, 0x52800000, "Tier 1 #5: mov w0, #0 (PIL bypass)"),
    (
        0x34FD5C,
        0x28E15C,
        0x7101095F,
        0x14000018,
        "Tier 1 #6: b 0x14034fdbc (load true Adreno 650 ChipID 0x00650001: 3MB GMEM, 3 SPs)",
    ),
]

SM8250_TIER2_RSCC_PDC_GMU = [
    # Tier 2 (9 insns): SM8250 RSCC / PDC / GMU Boot Parity
    (0x35722C, 0x29562C, 0x540000C0, 0xD503201F, "Tier 2 #1: nop (RSCC/PDC/GMU parity)"),
    (
        0x357238,
        0x295638,
        0xF9401E68,
        0x52800008,
        "Tier 2 #2a: mov w8, #0 (SM8250 qcdxkm8250 0x2bc214 parity: RSCC awake in GmuInitRscc)",
    ),
    (0x35723C, 0x29563C, 0xB9400108, 0x14000004, "Tier 2 #2b: b 0x14035724c"),
    # 0x35731C and 0x35739C stay as Qualcomm wrote them: chip 0x71 (A650) gets its own power sequencer program (EAAAE5A0...) and the power
    # controller's program is left to the AOP firmware, as in qcdxkm8250 (0x2bc298, 0x2bc308) and Linux (a6xx_load_rsc_ucode, pdc_in_aop).
    # With the program of the older chips the sequencer slept, but never woke up again: no GPU reset could succeed.
    (0x35755C, 0x29595C, 0xF9401669, 0x32010289, "Tier 2 #5: orr w9, w20, #0x80000000"),
    (0x357560, 0x295960, 0xB82A6934, 0xB82A6909, "Tier 2 #6: str w9, [x8, x10]"),
    (0x357A1C, 0x295E1C, 0x54000060, 0xD503201F, "Tier 2 #7: nop (RSCC/PDC/GMU parity)"),
    (0x357A84, 0x295E84, 0x540000E0, 0xD503201F, "Tier 2 #8: nop (RSCC/PDC/GMU parity)"),
    (0x357D1C, 0x29611C, 0x53185D2C, 0x52A0C0AC, "Tier 2 #9: mov w12, #0x06050000 (A650 GMU_CX_GMU_CHIP_ID)"),
    (
        0x358448,
        0x296848,
        0x54000261,
        0x14000013,
        "Tier 2 #10: b 0x140358494 (skip SC8280XP 0x1e3c0/0x1e3c4 in GMU shutdown)",
    ),
    (
        0x3D9498,
        0x317898,
        0x9105E100,
        0x91060100,
        "Tier 2 #11: add x0, x8, #0x180 ('mx.lvl' instead of 'mxc.lvl' in cmd-db)",
    ),
    (
        0x027580,
        0x025B80,
        0x54000821,
        0x14000041,
        "Tier 2 #12: b 0x140027684 (skip SC8280XP-only GMU_BASE+0x31534 in OOB_BOOT_SLUMBER)",
    ),
    (
        0x358230,
        0x296630,
        0xB957CE88,
        0xB958C289,
        "Tier 2 #13a: ldr w9, [x20, #6336] (SM8250 qcdxkm8250 0x2bcf6c parity: vote init_pwrlevel on cold boot)",
    ),
    (0x358238, 0x296638, 0x51000509, 0xD503201F, "Tier 2 #13b: nop (do not subtract 1 from init_pwrlevel)"),
    (
        0x3581B0,
        0x2965B0,
        0x365801E8,
        0x1400000F,
        "Tier 2 #14: b 0x1403581ec (skip SC8280XP ACD_TABLE 0x07 + FEATURE_CTRL 0x0b; prevents a650_gmu 0x3c08 hang)",
    ),
]

SM8250_TIER3_ZAP_SMC = [
    # Tier 3 (23 insns): ZAP Shader SMC #0 + GFX_REGS Reset @ RVA 0x34F578..0x34F5D0
    (0x34F578, 0x28D978, 0xAA1603E0, 0xD28040A0, "Tier 3 #1:  mov x0, #0x205"),
    (0x34F57C, 0x28D97C, 0x97FFE715, 0xF2A84000, "Tier 3 #2:  movk x0, #0x4200, lsl #16 (orig bl 0x1403491d0)"),
    (0x34F580, 0x28D980, 0x350002E0, 0xD2800021, "Tier 3 #3:  mov x1, #0x1"),
    (0x34F584, 0x28D984, 0xB91A2ADF, 0xD28001A2, "Tier 3 #4:  mov x2, #0xd"),
    (0x34F588, 0x28D988, 0x52802D25, 0xD2800003, "Tier 3 #5:  mov x3, #0x0"),
    (0x34F58C, 0x28D98C, 0x52802D04, 0xD2800004, "Tier 3 #6:  mov x4, #0x0"),
    (0x34F590, 0x28D990, 0x52802CE3, 0xD2800005, "Tier 3 #7:  mov x5, #0x0"),
    (0x34F594, 0x28D994, 0x52802CC2, 0xD2800006, "Tier 3 #8:  mov x6, #0x0"),
    (0x34F598, 0x28D998, 0x52802CA1, 0xD4000003, "Tier 3 #9:  smc #0"),
    (0x34F59C, 0x28D99C, 0x52824A20, 0xF100041F, "Tier 3 #10: cmp x0, #0x1"),
    (0x34F5A0, 0x28D9A0, 0x97F306DE, 0x54FFFFC0, "Tier 3 #11: b.eq 0x14034f598"),
    (0x34F5A4, 0x28D9A4, 0xF9483AC8, 0xF94002C8, "Tier 3 #12: ldr x8, [x22]"),
    (0x34F5A8, 0x28D9A8, 0x366000A8, 0xB900591F, "Tier 3 #13: str wzr, [x8, #0x58]"),
    (0x34F5AC, 0x28D9AC, 0xF94002C9, 0x91403D09, "Tier 3 #14: add x9, x8, #0xf, lsl #12"),
    (0x34F5B0, 0x28D9B0, 0x9140F52A, 0xB901153F, "Tier 3 #15: str wzr, [x9, #0x114]"),
    (0x34F5B4, 0x28D9B4, 0xB900015F, 0x9140F909, "Tier 3 #16: add x9, x8, #0x3e, lsl #12"),
    (0x34F5B8, 0x28D9B8, 0x1400000A, 0xB9000D3F, "Tier 3 #17: str wzr, [x9, #0xc]"),
    (0x34F5BC, 0x28D9BC, 0x52802DC5, 0xF900013F, "Tier 3 #18: str xzr, [x9]"),
    (0x34F5C0, 0x28D9C0, 0x52802DA4, 0xB900093F, "Tier 3 #19: str wzr, [x9, #0x8]"),
    (0x34F5C4, 0x28D9C4, 0x52802D83, 0x5280002A, "Tier 3 #20: mov w10, #0x1"),
    (0x34F5C8, 0x28D9C8, 0x52802D62, 0xB900412A, "Tier 3 #21: str w10, [x9, #0x40]"),
    (0x34F5CC, 0x28D9CC, 0x52802D41, 0xD5033F9F, "Tier 3 #22: dsb sy"),
    (0x34F5D0, 0x28D9D0, 0x52824C20, 0x17F2EF80, "Tier 3 #23: b 0x14000b3d0 (SMMU aperture SMC cave)"),
]

SM8250_TIER4_MMIO_NOPS = [
    # Tier 4: SM8250 MMIO Safety & A650 Parity
    # Restore 0x34E7E4 (CP_CHICKEN_DBG = 0x2104) and skip 0x71/0x76 override so it writes exact SM8250 value 0x28800 (matching qcdxkm8250.sys.orig @ 0x1402b42a4)
    (
        0x34E7C4,
        0x28CBC4,
        0x7101C55F,
        0x14000005,
        "Tier 4 #1: b 0x14034e7d8 (write SM8250 CP_CHICKEN_DBG=0x28800 instead of A690 0x28801)",
    ),
    # Use A650 42-reg CP preemption save/restore tables (non-0x71 path) instead of A690 50-reg tables
    (
        0x34EBCC,
        0x28CFCC,
        0xB9510A84,
        0x52800C84,
        "Tier 4 #1b: mov w4, #0x64 (select A650 42-reg CP preemption save/restore table instead of A690 50-reg)",
    ),
    # Always write A650 UCHE errata 0x3848 = 1 even on 0x0065A001 (A650-gen) path
    (
        0x34FA24,
        0x28DE24,
        0x54000161,
        0xD503201F,
        "Tier 4 #1c: nop (always execute A650 UCHE errata 0x3848=1 even when ChipID=0x0065A001)",
    ),
    # NOTE: 0x34F90C (0x38f0) and 0x34FA4C (0x3848, A650 UCHE errata 0x0e12=1) MUST stay intact — qcdxkm8250.sys.orig writes both!
    (
        0x34F8D4,
        0x28DCD4,
        0xB82A6928,
        0xD503201F,
        "Tier 4 #2: nop (skip SC8280XP-only write to 0xF114 GBIF_HALT in A6xxInit; absent in qcdxkm8250)",
    ),
    # 0x351320 + 0x27C5C (GMU power sequencer sleeps before a reset and wakes after it, as a6xx_rpmh_power_off/on_gpu in Linux) and 0x3592C0 (no answer to
    # "start" = failed) stay as Qualcomm wrote them too: going on without the answer touches a GPU without power, and the phone stops at once.
    # 0x351310 stays as Qualcomm wrote it (A6xxStop: GPU_CC_GX_GDSCR = 0x778001, power the GPU core off); qcdxkm8250.sys does the same at 0x2b69b0. Without
    # it the GMU finds the core still on after a reset and never answers the "start" message.
    (
        0x34EB1C,
        0x28CF1C,
        0x54000081,
        0x14000004,
        "Tier 4 #5: b 0x14034eb2c (use 32-entry CP_PROTECT table 0x20d440; 0x215590 writes A660/A690 0x9e0..0x9e3 regs)",
    ),
    (
        0x34EAF4,
        0x28CEF4,
        0x528001EB,
        0x5280000B,
        "Tier 4 #5b: mov w11, #0 (disable CP_PROTECT_CNTL=0x213c during table setup)",
    ),
    (
        0x34EB84,
        0x28CF84,
        0x5280016A,
        0x5280000A,
        "Tier 4 #5c: mov w10, #0 (disable CP_PROTECT_CNTL=0x213c to prevent CP_REGISTER_PROTECTION_ERROR 0x10)",
    ),
    (0x34F538, 0x28D938, 0x34000188, 0x1400000C, "Tier 4 #6: b 0x14034f568 (skip 0x140353e70 before ZAP SMC)"),
    (
        0x2F5070,
        0x233470,
        0x1A888128,
        0xD503201F,
        "Tier 4 #7: nop (force 3-level 39-bit GPU VA TTBR1=0x80_0000_0000 to match umi-smmu CB[0] TCR=0x80190019)",
    ),
    # 0x34FBDC (clock-gating setup 0x140353770 after CpStart) stays as Qualcomm wrote it since 5555: for chip 0x650001 it loads the driver's own A650 table (0x183300).
    (
        0x34FC08,
        0x28E008,
        0x540001A1,
        0x1400000D,
        "Tier 4 #9: b 0x14034fc3c (skip SC8280XP GMU_BASE+0x3e114 MMIO read that hangs SM8250)",
    ),
    # 0x351314 stays as Qualcomm wrote it (flag 8 = warm reset): HfiInit then empties the message queues and keeps its worker thread. An earlier version
    # changed the flag to 1 (cold start); that made a second message block and a second worker at every reset, so the GMU's answers were lost.
    (
        0x34F574,
        0x28D974,
        0x35000369,
        0xD503201F,
        "Tier 4 #11: nop (warm reset takes the same way as a cold start here: S_Secure of umi-display.c asks the security firmware only at the first start, a second request stops the phone)",
    ),
    (
        0x3501D0,
        0x28E5D0,
        0x5280010B,
        0x5280008B,
        "Tier 4 #13: mov w11, #0x4 (set [dev+0x1a04]=4 half-A690 instead of 8 so GMEM/CCU fits Adreno 650's 3MB GMEM)",
    ),
    (
        0x183334,
        0x180F34,
        0x22222222,
        0x02222222,
        "Clock gating table: TP0 CNTL (register 0xc0) = 0x02222222, the value of Xiaomi's kernel for the 650",
    ),
    (
        0x183394,
        0x180F94,
        0x00000000,
        0x77777777,
        "Clock gating table: TP0 HYST (register 0xe0) = 0x77777777, the value of Xiaomi's kernel for the 650",
    ),
    (
        0x1833A0,
        0x180FA0,
        0x00000000,
        0x77777777,
        "Clock gating table: TP0 HYST2 (register 0xe4) = 0x77777777, the value of Xiaomi's kernel for the 650",
    ),
    (
        0x1833AC,
        0x180FAC,
        0x00000000,
        0x77777777,
        "Clock gating table: TP0 HYST3 (register 0xe8) = 0x77777777, the value of Xiaomi's kernel for the 650",
    ),
    (
        0x1833B8,
        0x180FB8,
        0x00000000,
        0x00077777,
        "Clock gating table: TP0 HYST4 (register 0xec) = 0x00077777, the value of Xiaomi's kernel for the 650",
    ),
    (
        0x18343C,
        0x18103C,
        0x05222022,
        0x25222022,
        "Clock gating table: RAC CNTL (register 0x104) = 0x25222022, the value of Xiaomi's kernel for the 650",
    ),
    (
        0x183508,
        0x181108,
        0x8AA8A282,
        0x8AA8AA82,
        "Clock gating table: RBBM_CLOCK_CNTL (register 0xae) = 0x8aa8aa82, the value of Xiaomi's kernel for the 650",
    ),
    # 5568: system cache as Xiaomi's kernel for SMMU v500 (umi). NEVER write CX_MISC SYSTEM_CACHE_CNTL_0/1 (0x3D9E004/8) on this phone: full freeze (5567)
    (0x34F5E8, 0x28D9E8, 0x36380ACD, 0xD503201F, "System cache (LLCC) at GPU start: always run this block"),
    (0x34F5EC, 0x28D9EC, 0xB9509EC8, 0xF94002C9, "System cache (LLCC) at GPU start: address of the GPU registers"),
    (
        0x34F5F0,
        0x28D9F0,
        0x6B09011F,
        0xD29E010A,
        "System cache (LLCC) at GPU start: register GBIF_SCACHE_CNTL1 (0x3C02)",
    ),
    (
        0x34F5F4,
        0x28D9F4,
        0x54000760,
        0x52863188,
        "System cache (LLCC) at GPU start: value 0x00C6318C, low half: all GPU blocks use slice 12",
    ),
    (0x34F5F8, 0x28D9F8, 0x18003889, 0x72A018C8, "System cache (LLCC) at GPU start: value, high half"),
    (
        0x34F5FC,
        0x28D9FC,
        0x6B09011F,
        0xB82A6928,
        "System cache (LLCC) at GPU start: write it, as Xiaomi's kernel does with this SMMU type",
    ),
    (0x34F600, 0x28DA00, 0x54000700, 0x14000050, "System cache (LLCC) at GPU start: continue after the block"),
    # 5564: 0x3501BC stays original (UBWC mode 5): RB_NC_MODE_CNTL = 0x816, the same value Xiaomi's kernel writes on SM8250 (ubwc-mode 4).
    (
        0x347EA0,
        0x2862A0,
        0x32100169,
        0xD503201F,
        "Tier 4 #14: nop (clear A690-only UMD capability bit 0x10000 in [umd_info+0x28])",
    ),
    (
        0x347AB8,
        0x285EB8,
        0xB9402128,
        0x52A00248,
        "Tier 4 #14b: mov w8, #0x120000 (override A690 4MB GmemSize -> Adreno 650 1152 KB GMEM, Linux a6xx_catalog SZ_1M+SZ_128K; 3 MB hung the GPU on full-screen draws) in [dev+0x10c0], UCHE_GMEM_RANGE_MAX, and QAI UMD)",
    ),
    (
        0x34F7C0,
        0x28DBC0,
        0x1200192C,
        0x5280020C,
        "Tier 4 #15: mov w12, #0x10 (force DDRHighestBankBit=16 for SM8250/umi LPDDR5 in RB/TPL1/SP/UCHE_MODE_CNTL)",
    ),
    (
        0x34F914,
        0x28DD14,
        0x36600128,
        0x14000011,
        "Tier 4 #16: b 0x14034f958 (skip A690-only SP 0x2b81c=0, SP 0x2b83c=0x3f, UCHE 0x38e8&=0xfff8ffff; absent in qcdxkm8250.sys.orig)",
    ),
    (
        0x347A6C,
        0x285E6C,
        0x1A9F112A,
        0x5280000A,
        "Tier 4 #18: mov w10, #0 (force EnableSystemCache/LLCC=0 in [dev+0x84] bit 7 so GPU bypasses LLCC SCIDs)",
    ),
]

SM8250_BRINGUP_PATCHES = (
    SM8250_TIER1_BRINGUP + SM8250_TIER2_RSCC_PDC_GMU + SM8250_TIER3_ZAP_SMC + SM8250_TIER4_MMIO_NOPS
)

# 6. VS_FIXEDFILEINFO FileVersion revision (30.0.4375.<rev>)
VS_FIXEDFILEINFO_SIG = b"\xbd\x04\xef\xfe"  # 0xFEEF04BD
ORIG_FILE_VER_MS = 0x001E0000  # 30.0
ORIG_FILE_VER_LS = 0x1117157C  # 4375.5500
FILE_VER_BUILD = 4375

# 7. Optional WDDM 3.0 Render-Only / UMI Direct Display patch tables:
#    Part A: NULL 17 Display DDIs in DriverEntry (Render-Only mode only)
#    Part B: Skip SC8280XP MDP Create/Init & return 0 sources / 0 children in StartDevice (shared)
#    Part C: NULL-safety for [dev+0x3c40]/[dev+0x3c60] in QueryAdapterInfo & 0x14000c230 (shared)
#    Each entry: (rva, expected_file_off, orig_word, new_word, description)
RENDER_ONLY_PART_A = [
    # Part A: NULL the 17 Display DDIs in DriverEntry (13 instructions)
    (0x014950, 0x012F50, 0xF9009FE8, 0xD503201F, "Part A #1:  nop (NULL Display DDI)"),
    (0x014964, 0x012F64, 0xA91423E9, 0xD503201F, "Part A #2:  nop (NULL Display DDI pair)"),
    (0x0149A0, 0x012FA0, 0xA91723E9, 0xA9177FE9, "Part A #3:  stp x9, xzr, [sp, #0x170]"),
    (0x0149B4, 0x012FB4, 0xA91823E9, 0xD503201F, "Part A #4:  nop (NULL Display DDI pair)"),
    (0x0149C8, 0x012FC8, 0xA91923E9, 0xD503201F, "Part A #5:  nop (NULL Display DDI pair)"),
    (0x0149DC, 0x012FDC, 0xA91A23E9, 0xD503201F, "Part A #6:  nop (NULL Display DDI pair)"),
    (0x0149F0, 0x012FF0, 0xA91B23E9, 0xA91B23FF, "Part A #7:  stp xzr, x8, [sp, #0x1b0]"),
    (0x014A04, 0x013004, 0xA91C23E9, 0xA91C23FF, "Part A #8:  stp xzr, x8, [sp, #0x1c0]"),
    (0x014A94, 0x013094, 0xF9011FE9, 0xD503201F, "Part A #9:  nop (NULL Display DDI)"),
    (0x014C20, 0x013220, 0xF90207E8, 0xD503201F, "Part A #10: nop (NULL Display DDI)"),
    (0x014C7C, 0x01327C, 0xF9020BE9, 0xD503201F, "Part A #11: nop (NULL Display DDI)"),
    (0x014C80, 0x013280, 0xF9020FE8, 0xD503201F, "Part A #12: nop (NULL Display DDI)"),
    (0x014C94, 0x013294, 0xF90213E9, 0xD503201F, "Part A #13: nop (NULL Display DDI)"),
]

MDP_DISABLE_PART_B = [
    # Part B: Skip MDP Create/Init & return 0 sources / 0 children in StartDevice (7 instructions)
    (0x331FCC, 0x2703CC, 0x9400A659, 0x52800000, "Part B #14: mov w0, #0"),
    (0x33375C, 0x271B5C, 0x9400A157, 0x52800000, "Part B #15: mov w0, #0"),
    (0x333B84, 0x271F84, 0x910AE2AA, 0xD2885C1B, "Part B #16: mov x27, #0x42e0"),
    (0x333B88, 0x271F88, 0xB400252A, 0x1400007B, "Part B #17: b 0x140333d74"),
    (0x32B4B4, 0x2698B4, 0x910AF289, 0x52800008, "Part B #18: mov w8, #0"),
    (0x32B4B8, 0x2698B8, 0xB4002189, 0x14000025, "Part B #19: b 0x14032b54c"),
    (0x32B5C8, 0x2699C8, 0xB9000329, 0xB900033F, "Part B #20: str wzr, [x25]"),
]

MDP_NULL_SAFE_PART_C = [
    # Part C: NULL-safety for [dev+0x3c40]/[dev+0x3c60] in QueryAdapterInfo & 0x14000c230 (6 instructions)
    (0x32D67C, 0x26BA7C, 0xF95E22A8, 0x14000008, "Part C #21: b 0x14032d69c"),
    (0x32D988, 0x26BD88, 0xF95E22A8, 0x52800038, "Part C #22: mov w24, #1"),
    (0x32D98C, 0x26BD8C, 0xB4001EC8, 0x14000015, "Part C #23: b 0x14032d9e0"),
    (0x32DA08, 0x26BE08, 0xF95E32AC, 0x14000010, "Part C #24: b 0x14032da48"),
    (0x32DC6C, 0x26C06C, 0xF9400289, 0x14000006, "Part C #25: b 0x14032dc84"),
    (0x00C230, 0x00A830, 0xD503237F, 0xD65F03C0, "Part C #26: ret"),
]

RENDER_ONLY_PATCHES = RENDER_ONLY_PART_A + MDP_DISABLE_PART_B + MDP_NULL_SAFE_PART_C

# 8. Option 2 (--umi-display): Full Native WDDM 3.0 Display + Render via umi-smmu.sys UMI_DISP_DDI_TABLE
IMAGE_BASE = 0x140000000
UMI_DDI_TABLE_PAGE_RVA = 0x2E7000
UMI_DDI_TABLE_BASE_OFF = 0xE00  # UMI_DISP_DDI_TABLE @ 0x1402e7e00 (33 slots)
UMI_CAVE_RVA = 0x00AF20  # Overwrites dead NULLed DID+0x310 function
UMI_CAVE_EXPECTED_FOFF = 0x009520
UMI_CAVE_ORIG_PROLOGUE = (0xD503237F, 0xA9BA7BFD)  # pacibsp; stp x29, x30, [sp, #-96]!
UMI_STUB_SUCCESS_RVA = 0x00AF20
UMI_STUB_NOT_SUPP_RVA = 0x00AF28
UMI_FALLBACK_30_RVA = 0x00AF34  # b 0x14032d150 (orig DID+0x088)
UMI_FALLBACK_31_RVA = 0x00AF38  # b 0x140312d90 (orig DID+0x058)
UMI_FALLBACK_32_RVA = 0x00AF3C  # b 0x14032ca30 (orig DID+0x078)
UMI_SLOTS_BASE_RVA = 0x00AF40  # 33 slots * 0x10 B -> ends at 0x00B150

# 39 ADRP+ADD redirects in DriverEntry (32 Slots 1..32 + 2 STUB_SUCCESS + 5 STUB_NOT_SUPPORTED)
# Derived 1:1 from qcdxkm8250.sys vs qcdxkm8250.sys.orig mapped to qcdxkm8280.sys DriverEntry
# Entry: (did_off, adrp_rva, add_rva, rd, orig_adrp, orig_add, target_kind)
UMI_DRIVER_ENTRY_REDIRECTS = [
    (0x040, 0x014870, 0x014874, 9, 0x900018C9, 0x910C8129, "SLOT_1"),
    (0x048, 0x01487C, 0x014880, 8, 0x900018C8, 0x91160108, "SLOT_2"),
    (0x050, 0x014884, 0x014888, 9, 0x900018C9, 0x911E4129, "SLOT_3"),
    (0x058, 0x014890, 0x014894, 8, 0xD00017E8, 0x91364108, "SLOT_31"),
    (0x078, 0x0148B8, 0x0148BC, 8, 0x900018C8, 0x9128C108, "SLOT_32"),
    (0x088, 0x0148CC, 0x0148D0, 8, 0xB00018C8, 0x91054108, "SLOT_30"),
    (0x0E8, 0x014948, 0x01494C, 8, 0x900018C8, 0x9105C108, "STUB_NOT_SUPPORTED"),
    (0x0F0, 0x014954, 0x014958, 9, 0xF00018C9, 0x910A0129, "STUB_NOT_SUPPORTED"),
    (0x0F8, 0x01495C, 0x014960, 8, 0xF00018C8, 0x910B8108, "STUB_NOT_SUPPORTED"),
    (0x128, 0x014998, 0x01499C, 8, 0xB0001868, 0x91220108, "SLOT_4"),
    (0x130, 0x0149A4, 0x0149A8, 9, 0xB0001869, 0x91364129, "SLOT_5"),
    (0x138, 0x0149AC, 0x0149B0, 8, 0xD0001868, 0x9122C108, "SLOT_6"),
    (0x140, 0x0149B8, 0x0149BC, 9, 0xD0FFFFA9, 0x9112C129, "SLOT_7"),
    (0x148, 0x0149C0, 0x0149C4, 8, 0xF0001868, 0x913B8108, "SLOT_8"),
    (0x150, 0x0149CC, 0x0149D0, 9, 0x90001889, 0x91020129, "SLOT_9"),
    (0x158, 0x0149D4, 0x0149D8, 8, 0xF0001888, 0x91218108, "SLOT_10"),
    (0x160, 0x0149E0, 0x0149E4, 9, 0xF0001889, 0x91260129, "SLOT_11"),
    (0x168, 0x0149E8, 0x0149EC, 8, 0xF0001888, 0x91344108, "SLOT_12"),
    (0x170, 0x0149F4, 0x0149F8, 9, 0xF00018C9, 0x912F8129, "SLOT_13"),
    (0x178, 0x0149FC, 0x014A00, 8, 0xF00018C8, 0x912D4108, "STUB_SUCCESS"),
    (0x180, 0x014A08, 0x014A0C, 9, 0x900018C9, 0x91060129, "SLOT_14"),
    (0x1E8, 0x014A88, 0x014A8C, 9, 0x900018C9, 0x9105C129, "STUB_NOT_SUPPORTED"),
    (0x230, 0x014AA0, 0x014AA4, 9, 0xF0001889, 0x91348129, "SLOT_17"),
    (0x258, 0x014AE8, 0x014AEC, 9, 0xB00018E9, 0x912FC129, "SLOT_18"),
    (0x260, 0x014AF8, 0x014AFC, 8, 0xD0000008, 0x91254108, "SLOT_19"),
    (0x268, 0x014B00, 0x014B04, 9, 0xD0000009, 0x912D8129, "SLOT_20"),
    (0x278, 0x014B10, 0x014B14, 8, 0x900018C8, 0x9119C108, "STUB_NOT_SUPPORTED"),
    (0x2A8, 0x014B30, 0x014B34, 9, 0xD0001909, 0x91170129, "SLOT_15"),
    (0x368, 0x014C3C, 0x014C40, 9, 0xB0001889, 0x91104129, "SLOT_24"),
    (0x3B8, 0x014C14, 0x014C18, 8, 0xB0001888, 0x913C4108, "SLOT_21"),
    (0x3C0, 0x014C6C, 0x014C70, 9, 0xB0001889, 0x911A0129, "SLOT_25"),
    (0x3C8, 0x014C74, 0x014C78, 8, 0xB0001888, 0x91318108, "SLOT_26"),
    (0x3D0, 0x014C84, 0x014C88, 9, 0xB0001889, 0x91334129, "SLOT_27"),
    (0x3D8, 0x014C8C, 0x014C90, 8, 0xB0001888, 0x91350108, "SLOT_28"),
    (0x3E0, 0x014C24, 0x014C28, 9, 0x90001889, 0x913F0129, "SLOT_22"),
    (0x3E8, 0x014C2C, 0x014C30, 8, 0xB0001888, 0x91068108, "SLOT_23"),
    (0x3F0, 0x014C5C, 0x014C60, 8, 0xB0001888, 0x91194108, "STUB_SUCCESS"),
    (0x498, 0x014CA4, 0x014CA8, 8, 0xB0001888, 0x91388108, "SLOT_29"),
    (0x4C8, 0x014CF8, 0x014CFC, 9, 0x90001929, 0x91260129, "SLOT_16"),
]

# 13 NULLed DID stores in DriverEntry (12 STR -> nop + 1 STP half-NULL @ 0x14a18)
UMI_DRIVER_ENTRY_NULLS = [
    (0x014A18, 0x013018, 0xA91D23E9, 0xA91D7FE9, "DID+0x188: stp x9, xzr, [sp, #0x1d0]"),
    (0x014A58, 0x013058, 0xF90107E8, 0xD503201F, "DID+0x1b8: nop (NULL)"),
    (0x014A64, 0x013064, 0xF9010BE9, 0xD503201F, "DID+0x1c0: nop (NULL)"),
    (0x014A78, 0x013078, 0xF9010FE8, 0xD503201F, "DID+0x1c8: nop (NULL)"),
    (0x014B6C, 0x01316C, 0xF90183E9, 0xD503201F, "DID+0x2b0: nop (NULL)"),
    (0x014BD8, 0x0131D8, 0xF901A7E8, 0xD503201F, "DID+0x2f8: nop (NULL)"),
    (0x014BEC, 0x0131EC, 0xF901B3E9, 0xD503201F, "DID+0x310: nop (NULL, cave host)"),
    (0x014C1C, 0x01321C, 0xF901CBE9, 0xD503201F, "DID+0x340: nop (NULL)"),
    (0x014C08, 0x013208, 0xF901CFE8, 0xD503201F, "DID+0x348: nop (NULL)"),
    (0x014CC4, 0x0132C4, 0xF901FFE9, 0xD503201F, "DID+0x3a8: nop (NULL)"),
    (0x014CC8, 0x0132C8, 0xF90203E8, 0xD503201F, "DID+0x3b0: nop (NULL)"),
    (0x014C50, 0x013250, 0xF90227E8, 0xD503201F, "DID+0x3f8: nop (NULL)"),
    (0x014C64, 0x013264, 0xF9022BE9, 0xD503201F, "DID+0x400: nop (NULL)"),
]

# 9-instruction DxgkDdiStartDevice StartDevicePost hook (calls Slot 0 @ 0x14000af40)
UMI_START_DEVICE_POST_PATCHES = [
    (0x32B8AC, 0x269CAC, 0x35000440, 0x350001E0, "StartDevicePost #1: cbnz w0, 0x14032b8e8"),
    (0x32B8C0, 0x269CC0, 0x1400001D, 0x1400000A, "StartDevicePost #2: b 0x14032b8e8"),
    (0x32B8E8, 0x269CE8, 0x18000A13, 0x35000273, "StartDevicePost #3: cbnz w19, 0x14032b934"),
    (
        0x32B8EC,
        0x269CEC,
        0x52802486,
        0xAA1403E0,
        "StartDevicePost #4: mov x0, x20 (MiniportDeviceContext, starts with DXGKRNL_INTERFACE)",
    ),
    (0x32B8F0, 0x269CF0, 0x52802465, 0xAA1503E1, "StartDevicePost #5: mov x1, x21 (DxgkStartInfo)"),
    (0x32B8F4, 0x269CF4, 0x52802444, 0xAA1803E2, "StartDevicePost #6: mov x2, x24 (NumberOfVideoPresentSources)"),
    (0x32B8F8, 0x269CF8, 0x52802423, 0xAA1903E3, "StartDevicePost #7: mov x3, x25 (NumberOfChildren)"),
    (0x32B8FC, 0x269CFC, 0x52802402, 0x97F37D91, "StartDevicePost #8: bl 0x14000af40 (Slot 0)"),
    (0x32B900, 0x269D00, 0x18000981, 0x1400000D, "StartDevicePost #9: b 0x14032b934"),
]


def encode_movz_w(rd: int, imm16: int, shift: int = 0) -> int:
    assert 0 <= rd <= 30 and 0 <= imm16 <= 0xFFFF and shift in (0, 16)
    hw = 0 if shift == 0 else 1
    return 0x52800000 | (hw << 21) | (imm16 << 5) | rd


def encode_adrp(pc_rva: int, target_page_rva: int, rd: int) -> int:
    assert 0 <= rd <= 30 and (target_page_rva & 0xFFF) == 0
    delta_pages = (target_page_rva - (pc_rva & ~0xFFF)) >> 12
    assert -(1 << 20) <= delta_pages < (1 << 20)
    imm21 = delta_pages & 0x1FFFFF
    immlo = imm21 & 0x3
    immhi = (imm21 >> 2) & 0x7FFFF
    return 0x90000000 | (immlo << 29) | (immhi << 5) | rd


def encode_add_imm(rd: int, rn: int, imm12: int) -> int:
    assert 0 <= rd <= 30 and 0 <= rn <= 30 and 0 <= imm12 <= 0xFFF
    return 0x91000000 | (imm12 << 10) | (rn << 5) | rd


def encode_ldr_uoff64(rt: int, rn: int, byte_off: int) -> int:
    assert 0 <= rt <= 30 and 0 <= rn <= 30 and (byte_off % 8) == 0 and 0 <= (byte_off // 8) <= 0xFFF
    return 0xF9400000 | ((byte_off // 8) << 10) | (rn << 5) | rt


def encode_cbz_x(rt: int, pc_rva: int, target_rva: int) -> int:
    delta = target_rva - pc_rva
    assert 0 <= rt <= 30 and (delta % 4) == 0
    imm19 = delta >> 2
    assert -(1 << 18) <= imm19 < (1 << 18)
    return 0xB4000000 | ((imm19 & 0x7FFFF) << 5) | rt


def encode_b(pc_rva: int, target_rva: int) -> int:
    delta = target_rva - pc_rva
    assert (delta % 4) == 0
    imm26 = delta >> 2
    assert -(1 << 25) <= imm26 < (1 << 25)
    return 0x14000000 | (imm26 & 0x3FFFFFF)


def apply_insn_table(data: bytearray, pe: pefile.PE, table, label: str) -> None:
    for rva, expected_off, orig_expected, new_insn, desc in table:
        off = pe.get_offset_from_rva(rva)
        if off != expected_off:
            raise RuntimeError(
                f"{label} file offset mismatch @ RVA 0x{rva:x}: " f"got 0x{off:x}, expected 0x{expected_off:x} ({desc})"
            )
        got = struct.unpack_from("<I", data, off)[0]
        if got != orig_expected:
            raise RuntimeError(
                f"{label} insn mismatch @ RVA 0x{rva:x} (file 0x{off:x}): "
                f"got 0x{got:08x}, expected 0x{orig_expected:08x} ({desc})"
            )
        struct.pack_into("<I", data, off, new_insn)


def build_umi_trampoline_cave() -> list[int]:
    words = [
        # 0x14000af20: STUB_SUCCESS
        0x52800000,  # mov w0, #0
        0xD65F03C0,  # ret
        # 0x14000af28: STUB_NOT_SUPPORTED (STATUS_NOT_SUPPORTED = 0xC00000BB)
        0x52801760,  # mov w0, #0xbb
        0x72B80000,  # movk w0, #0xc000, lsl #16
        0xD65F03C0,  # ret
        # 0x14000af34..0x14000af3c: Slot 30/31/32 fallbacks to original qcdxkm8280 handlers
        encode_b(UMI_FALLBACK_30_RVA, 0x32D150),  # 0x140c8887: b 0x14032d150
        encode_b(UMI_FALLBACK_31_RVA, 0x312D90),  # 0x140c1f96: b 0x140312d90
        encode_b(UMI_FALLBACK_32_RVA, 0x32CA30),  # 0x140c86bd: b 0x14032ca30
    ]
    assert len(words) * 4 == (UMI_SLOTS_BASE_RVA - UMI_CAVE_RVA)
    fallbacks = {
        30: UMI_FALLBACK_30_RVA,
        31: UMI_FALLBACK_31_RVA,
        32: UMI_FALLBACK_32_RVA,
    }
    for slot in range(33):
        slot_rva = UMI_SLOTS_BASE_RVA + 0x10 * slot
        fb_rva = fallbacks.get(slot, UMI_STUB_SUCCESS_RVA)
        words.extend(
            [
                encode_adrp(slot_rva, UMI_DDI_TABLE_PAGE_RVA, 9),
                encode_ldr_uoff64(9, 9, UMI_DDI_TABLE_BASE_OFF + 8 * slot),
                encode_cbz_x(9, slot_rva + 8, fb_rva),
                0xD61F0120,  # br x9
            ]
        )
    assert len(words) * 4 == (0x00B150 - UMI_CAVE_RVA)
    return words


def patch(
    in_sys: str,
    gmu_bin: str,
    sqe_fw: str,
    out_sys: str,
    rev: int = 5500,
    render_only: bool = False,
    umi_display: bool = False,
    diag_line: bool = False,
):
    if render_only and umi_display:
        raise ValueError("--render-only and --umi-display are mutually exclusive")
    if not (0 <= rev <= 0xFFFF):
        raise ValueError(f"Invalid revision {rev}: must be in 0..65535")
    data = bytearray(open(in_sys, "rb").read())
    gmu = open(gmu_bin, "rb").read()
    sqe_raw = open(sqe_fw, "rb").read()

    # Strip leading 4-byte 0x00000000 header from a650_sqe.fw (qcdxkm8280 embeds starting at version dword 0x016dxxxx)
    if struct.unpack_from("<I", sqe_raw, 0)[0] == 0:
        sqe = sqe_raw[4:]
    else:
        sqe = sqe_raw

    pe = pefile.PE(data=bytes(data), fast_load=True)

    # --- 1. GMU Firmware ---
    gmu_cnt_off = pe.get_offset_from_rva(GMU_COUNT_RVA)
    orig_gmu_insn = struct.unpack_from("<I", data, gmu_cnt_off)[0]
    if orig_gmu_insn != ORIG_MOV_W23_13798:
        raise RuntimeError(f"GMU count insn mismatch @ 0x{gmu_cnt_off:x}: 0x{orig_gmu_insn:08x}")
    if len(gmu) > GMU_MAX_SIZE or (len(gmu) % 4) != 0:
        raise RuntimeError(f"Invalid GMU size: {len(gmu)} (max {GMU_MAX_SIZE})")

    data[GMU_FILE_OFF : GMU_FILE_OFF + GMU_MAX_SIZE] = b"\x00" * GMU_MAX_SIZE
    data[GMU_FILE_OFF : GMU_FILE_OFF + len(gmu)] = gmu
    gmu_dwords = len(gmu) // 4
    new_gmu_insn = encode_movz_w(23, gmu_dwords)
    struct.pack_into("<I", data, gmu_cnt_off, new_gmu_insn)
    print(
        f"[+] GMU: embedded {len(gmu)} B ({gmu_dwords} dwords) @ file 0x{GMU_FILE_OFF:x}; mov w23 @ 0x{GMU_COUNT_RVA:x} -> 0x{new_gmu_insn:08x}"
    )

    # --- 2. SQE Microcode ---
    sqe_cnt_off = pe.get_offset_from_rva(SQE_COUNT_RVA)
    orig_sqe_insn = struct.unpack_from("<I", data, sqe_cnt_off)[0]
    if orig_sqe_insn != ORIG_MOV_W12_10806:
        raise RuntimeError(f"SQE count insn mismatch @ 0x{sqe_cnt_off:x}: 0x{orig_sqe_insn:08x}")
    if len(sqe) > SQE_MAX_SIZE or (len(sqe) % 4) != 0:
        raise RuntimeError(f"Invalid SQE size: {len(sqe)} (max {SQE_MAX_SIZE})")

    data[SQE_FILE_OFF : SQE_FILE_OFF + SQE_MAX_SIZE] = b"\x00" * SQE_MAX_SIZE
    data[SQE_FILE_OFF : SQE_FILE_OFF + len(sqe)] = sqe
    sqe_dwords = len(sqe) // 4
    new_sqe_insn = encode_movz_w(12, sqe_dwords)
    struct.pack_into("<I", data, sqe_cnt_off, new_sqe_insn)
    sqe_ver = struct.unpack_from("<I", sqe, 0)[0]
    print(
        f"[+] SQE: embedded {len(sqe)} B ({sqe_dwords} dwords, ver=0x{sqe_ver:08x}) @ file 0x{SQE_FILE_OFF:x}; mov w12 @ 0x{SQE_COUNT_RVA:x} -> 0x{new_sqe_insn:08x}"
    )

    # --- 3. ChipInfo force SC8280XP (family=113, soc_id=449, minor=0, major=1) ---
    ci_off = pe.get_offset_from_rva(CHIPINFO_RVA)
    actual_ci = list(struct.unpack_from("<8I", data, ci_off))
    if actual_ci != ORIG_CHIPINFO_INSNS:
        raise RuntimeError(f"ChipInfo insns mismatch @ 0x{ci_off:x}: {[hex(x) for x in actual_ci]}")

    patched_ci = [
        0x8B0C028B,  # add  x11, x20, x12   (x11 = x20 + 4360)
        encode_movz_w(8, 113, 0),  # mov  w8, #113        (family = SC8280XP)
        encode_movz_w(9, 449, 0),  # mov  w9, #449        (soc_id = SC8280XP)
        encode_movz_w(10, 1, 16),  # mov  w10, #0x10000   (minor=0, major=1)
        0x29002568,  # stp  w8, w9, [x11]
        0xB900096A,  # str  w10, [x11, #8]
        0x2901FD7F,  # stp  wzr, wzr, [x11, #12]
        0xB900157F,  # str  wzr, [x11, #20]
    ]
    struct.pack_into("<8I", data, ci_off, *patched_ci)
    print(f"[+] ChipInfo: patched 8 insns @ RVA 0x{CHIPINFO_RVA:x} -> family=113, soc_id=449, rev=1.0")

    # --- 4. SMEM ChipInfo helpers force SC8280XP (ver=1.0, soc_id=449, family=113) ---
    for label, rva, orig_expected, new_insn in [
        ("SMEM GetChipVersion", SMEM_VER_RVA, ORIG_LDR_W8_X20_12, encode_movz_w(8, 1, 16)),
        ("SMEM GetChipId", SMEM_ID_RVA, ORIG_LDR_W8_X20_8, encode_movz_w(8, 449, 0)),
        ("SMEM GetChipFamily", SMEM_FAMILY_RVA, ORIG_LDR_W8_X20_20, encode_movz_w(8, 113, 0)),
    ]:
        off = pe.get_offset_from_rva(rva)
        got = struct.unpack_from("<I", data, off)[0]
        if got != orig_expected:
            raise RuntimeError(f"{label} insn mismatch @ 0x{off:x}: 0x{got:08x}")
        struct.pack_into("<I", data, off, new_insn)
        print(f"[+] {label}: patched @ RVA 0x{rva:x} -> 0x{new_insn:08x}")

    # --- 5. Skip AcpiPepComponentInfoSend (return STATUS_SUCCESS) ---
    pep_off = pe.get_offset_from_rva(PEP_COMP_SEND_RVA)
    orig_pep_insn = struct.unpack_from("<I", data, pep_off)[0]
    if orig_pep_insn != ORIG_BL_PEP_COMP_SEND:
        raise RuntimeError(f"AcpiPepComponentInfoSend insn mismatch @ 0x{pep_off:x}: 0x{orig_pep_insn:08x}")
    new_pep_insn = encode_movz_w(0, 0, 0)  # mov w0, #0 (STATUS_SUCCESS)
    struct.pack_into("<I", data, pep_off, new_pep_insn)
    print(f"[+] AcpiPepComponentInfoSend: patched @ RVA 0x{PEP_COMP_SEND_RVA:x} -> mov w0, #0 (0x{new_pep_insn:08x})")

    # --- 5b. SM8250 Adreno 650 Hardware Bringup Patches (Tiers 1-4: 42 insns) ---
    apply_insn_table(data, pe, SM8250_TIER1_BRINGUP, "SM8250 Tier 1")
    apply_insn_table(data, pe, SM8250_TIER2_RSCC_PDC_GMU, "SM8250 Tier 2")
    apply_insn_table(data, pe, SM8250_TIER3_ZAP_SMC, "SM8250 Tier 3")
    apply_insn_table(data, pe, SM8250_TIER4_MMIO_NOPS, "SM8250 Tier 4")
    print(
        f"[+] SM8250 Bringup: applied {len(SM8250_BRINGUP_PATCHES)} ARM64 instruction patches "
        f"(Tier 1: {len(SM8250_TIER1_BRINGUP)}, Tier 2: {len(SM8250_TIER2_RSCC_PDC_GMU)}, "
        f"Tier 3: {len(SM8250_TIER3_ZAP_SMC)}, Tier 4: {len(SM8250_TIER4_MMIO_NOPS)})"
    )

    # --- 6. Patch VS_FIXEDFILEINFO dwFileVersionLS ---
    ffi_offs = []
    pos = 0
    while True:
        idx = data.find(VS_FIXEDFILEINFO_SIG, pos)
        if idx == -1:
            break
        ffi_offs.append(idx)
        pos = idx + 1
    if len(ffi_offs) != 1:
        raise RuntimeError(
            f"Expected unique VS_FIXEDFILEINFO signature, found {len(ffi_offs)}: {[hex(o) for o in ffi_offs]}"
        )
    ffi_off = ffi_offs[0]
    ver_ms, ver_ls = struct.unpack_from("<2I", data, ffi_off + 8)
    if ver_ms != ORIG_FILE_VER_MS or ver_ls != ORIG_FILE_VER_LS:
        raise RuntimeError(
            f"VS_FIXEDFILEINFO version mismatch @ 0x{ffi_off:x}: "
            f"MS=0x{ver_ms:08x} (expected 0x{ORIG_FILE_VER_MS:08x}), "
            f"LS=0x{ver_ls:08x} (expected 0x{ORIG_FILE_VER_LS:08x})"
        )
    new_ver_ls = (FILE_VER_BUILD << 16) | rev
    struct.pack_into("<I", data, ffi_off + 12, new_ver_ls)
    print(
        f"[+] VS_FIXEDFILEINFO @ 0x{ffi_off:x}: FileVersion 30.0.{FILE_VER_BUILD}.5500 -> 30.0.{FILE_VER_BUILD}.{rev} (dwFileVersionLS=0x{new_ver_ls:08x})"
    )

    # --- 7. Optional display mode patches (--render-only OR --umi-display) ---
    if render_only:
        apply_insn_table(data, pe, RENDER_ONLY_PATCHES, "Render-Only")
        print(
            f"[+] Render-Only: applied {len(RENDER_ONLY_PATCHES)} ARM64 instruction patches (Part A: 13, Part B: 7, Part C: 6)"
        )
    elif umi_display:
        # 7a. Part B (7 insns) + Part C (6 insns) — disable SC8280XP MDP/DSI without Part A
        apply_insn_table(data, pe, MDP_DISABLE_PART_B, "UMI-Display Part B")
        apply_insn_table(data, pe, MDP_NULL_SAFE_PART_C, "UMI-Display Part C")

        # 7b. Write trampoline cave @ 0x14000af20..0x14000b150 (file 0x009520..0x009750)
        cave_off = pe.get_offset_from_rva(UMI_CAVE_RVA)
        if cave_off != UMI_CAVE_EXPECTED_FOFF:
            raise RuntimeError(
                f"UMI cave file offset mismatch @ RVA 0x{UMI_CAVE_RVA:x}: "
                f"got 0x{cave_off:x}, expected 0x{UMI_CAVE_EXPECTED_FOFF:x}"
            )
        orig_prologue = struct.unpack_from("<2I", data, cave_off)
        if orig_prologue != UMI_CAVE_ORIG_PROLOGUE:
            raise RuntimeError(
                f"UMI cave prologue mismatch @ 0x{cave_off:x}: "
                f"got {[hex(x) for x in orig_prologue]}, expected {[hex(x) for x in UMI_CAVE_ORIG_PROLOGUE]}"
            )
        cave_words = build_umi_trampoline_cave()
        struct.pack_into(f"<{len(cave_words)}I", data, cave_off, *cave_words)

        # 7c. Patch 52 DRIVER_INITIALIZATION_DATA fields in DriverEntry (39 redirects + 13 NULLs)
        for did_off, adrp_rva, add_rva, rd, orig_adrp, orig_add, target_kind in UMI_DRIVER_ENTRY_REDIRECTS:
            if target_kind == "STUB_SUCCESS":
                target_rva = UMI_STUB_SUCCESS_RVA
            elif target_kind == "STUB_NOT_SUPPORTED":
                target_rva = UMI_STUB_NOT_SUPP_RVA
            elif target_kind.startswith("SLOT_"):
                slot = int(target_kind.split("_", 1)[1])
                assert 1 <= slot <= 32
                target_rva = UMI_SLOTS_BASE_RVA + 0x10 * slot
            else:
                raise RuntimeError(f"Unknown target kind: {target_kind}")

            adrp_off = pe.get_offset_from_rva(adrp_rva)
            add_off = pe.get_offset_from_rva(add_rva)
            got_adrp = struct.unpack_from("<I", data, adrp_off)[0]
            got_add = struct.unpack_from("<I", data, add_off)[0]
            if got_adrp != orig_adrp:
                raise RuntimeError(
                    f"UMI DriverEntry DID+0x{did_off:03x} ADRP mismatch @ RVA 0x{adrp_rva:x}: "
                    f"got 0x{got_adrp:08x}, expected 0x{orig_adrp:08x}"
                )
            if got_add != orig_add:
                raise RuntimeError(
                    f"UMI DriverEntry DID+0x{did_off:03x} ADD mismatch @ RVA 0x{add_rva:x}: "
                    f"got 0x{got_add:08x}, expected 0x{orig_add:08x}"
                )
            new_adrp = encode_adrp(adrp_rva, target_rva & ~0xFFF, rd)
            new_add = encode_add_imm(rd, rd, target_rva & 0xFFF)
            struct.pack_into("<I", data, adrp_off, new_adrp)
            struct.pack_into("<I", data, add_off, new_add)

        apply_insn_table(data, pe, UMI_DRIVER_ENTRY_NULLS, "UMI-Display DriverEntry NULL")

        # 7d. Apply 9-insn DxgkDdiStartDevice StartDevicePost hook (Slot 0)
        apply_insn_table(data, pe, UMI_START_DEVICE_POST_PATCHES, "UMI-Display StartDevicePost")

    if render_only:
        # The caves below live inside the DID+0x310 function, so that DDI must be NULL here as well.
        apply_insn_table(
            data, pe, [e for e in UMI_DRIVER_ENTRY_NULLS if e[0] == 0x014BEC], "Render-Only cave host NULL"
        )
        # No display: skip mapping the UEFI framebuffer into MdpNonSecurePT, which is never attached here (line 988).
        apply_insn_table(
            data,
            pe,
            [
                (0x3334DC, 0x2718DC, 0x34000841, 0x14000042, "b past framebuffer map"),
                (0x32AC98, 0x269098, 0x94002D1C, 0x52800000, "mov w0, #0 (do not acquire the POST framebuffer)"),
                (0x32CCD4, 0x26B0D4, 0xF9400AB3, 0x14000009, "b not-supported (I2C interface, display only)"),
                (0x32CD6C, 0x26B16C, 0xAA1503E1, 0x17FFFFE3, "b not-supported (BRIGHTNESS interface, display only)"),
                (0x32CDD0, 0x26B1D0, 0xAA1503E1, 0x17FFFFCA, "b not-supported (BRIGHTNESS_2 interface, display only)"),
                (0x32CE34, 0x26B234, 0xF95E22C0, 0x17FFFFB1, "b not-supported (BRIGHTNESS_3 interface, display only)"),
                (0x32CEDC, 0x26B2DC, 0xAA1503E1, 0x17FFFF87, "b not-supported (OPM interface, display only)"),
                (0x32CF40, 0x26B340, 0xAA1503E1, 0x17FFFF6E, "b not-supported (OPM_2 interface, display only)"),
            ],
            "Render-Only no framebuffer map",
        )
        # Qualcomm bug: when PoFxRegisterComponentPerfStates fails (line 806) the handler returns without KeReleaseMutex, and
        # dxgkrnl's start thread then dies with bugcheck 0x20. Leave through the normal release instead.
        apply_insn_table(
            data,
            pe,
            [(0x0078D8, 0x005ED8, 0x140000B4, 0x14000063, "b 0x7A64 (release the PoFx mutex on perf-state failure)")],
            "PoFx mutex leak",
        )
        # QualcommPEP does not manage the GPU device: register the perf states with PO_FX_FLAG_PERF_PEP_OPTIONAL (1) instead of
        # QUERY_ON_F0 | QUERY_ON_ALL_IDLE_STATES (6), which require a PEP and get refused (then the clock index stays -1).
        apply_insn_table(
            data,
            pe,
            [(0x319FD4, 0x2583D4, 0xD28000C2, 0xD2800022, "mov x2, #1 (PO_FX_FLAG_PERF_PEP_OPTIONAL)")],
            "PoFx perf states without PEP",
        )

    if render_only or umi_display:
        # 7e. Non-coherent SMMU DC CIVAC caves at 0x00B160 (SQE 32KB) and 0x00B190 (RB 64KB + Scratch 4KB)
        sqe_cave_rva = 0x00B160
        sqe_cave = [
            0x914006A8,  # add x8, x21, #1, lsl #12 (x21 + 4096)
            0xF9400108,  # ldr x8, [x8] (SQE VA)
            0xB40000C8,  # cbz x8, +24 (dsb sy)
            0xD2900009,  # mov x9, #32768
            0xD50B7E28,  # dc civac, x8
            0x91010108,  # add x8, x8, #64
            0xF1010129,  # subs x9, x9, #64
            0x54FFFFA1,  # b.ne -12
            0xD5033F9F,  # dsb sy
            0xB94FFAA9,  # ldr w9, [x21, #4088] (orig @ 0x34e718)
            encode_b(sqe_cave_rva + 40, 0x34E71C),
        ]
        rb_cave_rva = 0x00B190
        rb_cave = [
            0xF949140A,  # ldr x10, [x0, #4648] (ringbuffer VA)
            0xB40000CA,  # cbz x10, +24
            0xD2A0002B,  # mov x11, #65536
            0xD50B7E2A,  # dc civac, x10
            0x9101014A,  # add x10, x10, #64
            0xF101016B,  # subs x11, x11, #64
            0x54FFFFA1,  # b.ne -12
            0xF9490C0A,  # ldr x10, [x0, #4632] (scratch/RPTR VA)
            0xB40000CA,  # cbz x10, +24
            0xD282000B,  # mov x11, #4096
            0xD50B7E2A,  # dc civac, x10
            0x9101014A,  # add x10, x10, #64
            0xF101016B,  # subs x11, x11, #64
            0x54FFFFA1,  # b.ne -12
            0xD5033F9F,  # dsb sy
            encode_b(rb_cave_rva + 60, 0x01CC84),
        ]
        sqe_cave_off = pe.get_offset_from_rva(sqe_cave_rva)
        struct.pack_into(f"<{len(sqe_cave)}I", data, sqe_cave_off, *sqe_cave)
        rb_cave_off = pe.get_offset_from_rva(rb_cave_rva)
        struct.pack_into(f"<{len(rb_cave)}I", data, rb_cave_off, *rb_cave)
        apply_insn_table(
            data,
            pe,
            [
                (0x34E718, 0x28CB18, 0xB94FFAA9, encode_b(0x34E718, sqe_cave_rva), "b sqe_dc_civac_cave"),
                (0x01CC80, 0x01B280, 0xD5033FBF, encode_b(0x01CC80, rb_cave_rva), "b rb_dc_civac_cave"),
            ],
            "DC CIVAC hooks",
        )
        print("[+] DC CIVAC: installed SQE (32KB @ 0xb160) and RB+Scratch (64KB+4KB @ 0xb190) flush caves")

        # Disable SC8280XP Venus/Video engines (1,2,3,5,6,7) in engine discovery @ 0x32ba74:
        # Keep only Engine 0 (w22==8, 3D Adreno 650) and Engine 4 (w22==4, GPU Copy/Compute).
        eng_cave_rva = 0x00B2F8
        eng_cave = [
            0x710022DF,  # cmp w22, #8 (Engine 0 = 3D GPU)
            0x54000080,  # b.eq +16 (eng_cave_rva + 0x10)
            0x710012DF,  # cmp w22, #4 (Engine 4 = GPU Copy/Compute)
            0x54000040,  # b.eq +8  (eng_cave_rva + 0x10)
            0xB900029F,  # str wzr, [x20] (disable Venus/Video engine)
            0xB9400288,  # ldr w8, [x20] (displaced insn @ 0x32ba74)
            encode_b(eng_cave_rva + 24, 0x32BA78),
        ]
        eng_cave_off = pe.get_offset_from_rva(eng_cave_rva)
        struct.pack_into(f"<{len(eng_cave)}I", data, eng_cave_off, *eng_cave)
        apply_insn_table(
            data,
            pe,
            [
                (
                    0x32BA74,
                    0x269E74,
                    0xB9400288,
                    encode_b(0x32BA74, eng_cave_rva),
                    "b engine_filter_cave (disable SC8280XP Venus engines)",
                ),
                (
                    0x007F44,
                    0x006544,
                    0x54000141,
                    0xD503201F,
                    "SetPowerComponentFState: nop (keep GPU in F0, complete F-state immediately)",
                ),
                (
                    0x34FCC0,
                    0x28E0C0,
                    0x97F35DC6,
                    0xD503201F,
                    "A6xxInit: nop GmuOobClear(OOB_BOOT_SLUMBER) (keep GX powered on, prevent Slumber AXI hang)",
                ),
                (
                    0x357C08,
                    0x296008,
                    0x1A890149,
                    0xD503201F,
                    "GmuInit: nop (keep GMU_PWR_COL_INTER_FRAME_CTRL = 0x09c40400, disable IFPC/SPTP_RAC)",
                ),
                (
                    0x357C14,
                    0x296014,
                    0x1A88012B,
                    0x2A0803EB,
                    "GmuInit: mov w11, w8 (force IFPC bits 0..1 clear in GMU_PWR_COL_INTER_FRAME_CTRL)",
                ),
                (0x01EA04, 0x01D004, 0xB9401FE3, 0x52800003, "SubmitRb: mov w3, #0 (skip 0x40050e01 reg 0x50E write)"),
                (
                    0x01EA7C,
                    0x01D07C,
                    0x34000503,
                    0x14000028,
                    "SubmitRb: b 0x14001eb1c (skip CP_WAIT_REG_MEM reg 0x50F==1)",
                ),
                # 5563: SupportsCacheCoherency stays at Qualcomm's default (on). qcsmmu8250 now really programs the memory types (MAIR index 4 = 0x4F, outer shareable), so the GPU sees the CPU caches.
                (
                    0x2F2E18,
                    0x231218,
                    0x34000040,
                    0xD503201F,
                    "ParseAcpiProps: nop (force UBWCEnable=0 to avoid A690 UBWC 4.0 vs A650 UBWC 3.0 UCHE/TP deadlock)",
                ),
                (
                    0x35141C,
                    0x28F81C,
                    0x54000781,
                    0x1400003C,
                    "A6xxReset: b 0x14035150c (skip SC8280XP-only 0xF124/0xF128 GBIF_HALT poll that caused TDR BSOD)",
                ),
                (
                    0x354900,
                    0x292D00,
                    0xD503237F,
                    0x52800020,
                    "performance counter restore list (a6xx_perfcounter_update in Linux): mov w0, #1",
                ),
                (0x354904, 0x292D04, 0xA9BD53F3, 0xD65F03C0, "performance counter restore list: ret"),
                (
                    0x016200,
                    0x014800,
                    0xD503237F,
                    0x52800000,
                    "DxgkDdiCollectDbgInfo: mov w0, #0 (skip A6xxSnapshot 0x140025d24 AXI hang)",
                ),
                (0x016204, 0x014804, 0xA9BB53F3, 0xD65F03C0, "DxgkDdiCollectDbgInfo: ret"),
            ],
            "Engine filter, GX/F0 keep-alive & CollectDbgInfo stub",
        )
        print("[+] EngineFilter: disabled SC8280XP Venus/Video engines (1,2,3,5,6,7); keeping 3D (0) + Copy (4)")

        if umi_display:
            print(
                f"[+] UMI-Display: applied Part B (7), Part C (6), trampoline cave ({len(cave_words)} words @ 0x{UMI_CAVE_RVA:x}), "
                f"DriverEntry ({len(UMI_DRIVER_ENTRY_REDIRECTS)} redirects + {len(UMI_DRIVER_ENTRY_NULLS)} NULLs = 52 fields), "
                f"StartDevicePost ({len(UMI_START_DEVICE_POST_PATCHES)} insns)"
            )

    if diag_line:
        # Zero-BSOD 16-entry WPP error trace: appends (line, caller_rva) for the first 16 calls
        # to 0x140011118 into RW .data 0x1402e7f20 (count) + 0x1402e7f28..0x1402e7fa8 (16 x 8B).
        log_rva = 0x011118
        off = pe.get_offset_from_rva(log_rva)
        struct.pack_into(
            "<13I",
            data,
            off,
            encode_adrp(log_rva, 0x2E7000, 8),  # +0x00: adrp x8, 0x1402e7000
            0xB94F2109,  # +0x04: ldr w9, [x8, #0xf20] (count)
            0x7100413F,  # +0x08: cmp w9, #16
            0x54000122,  # +0x0c: b.hs +36 (+0x30 = ret)
            0x913CA10A,  # +0x10: add x10, x8, #0xf28
            0x8B294D4A,  # +0x14: add x10, x10, w9, uxtw #3
            0xB9000140,  # +0x18: str w0, [x10] (line)
            encode_adrp(log_rva + 0x1C, 0x000000, 11),  # +0x1c: adrp x11, 0x140000000 (ImageBase)
            0xCB0B03CB,  # +0x20: sub x11, x30, x11 (caller_rva)
            0xB900054B,  # +0x24: str w11, [x10, #4] (rva)
            0x11000529,  # +0x28: add w9, w9, #1
            0xB90F2109,  # +0x2c: str w9, [x8, #0xf20] (count++)
            0xD65F03C0,
        )  # +0x30: ret
        print("[+] DiagLine: hooked 0x11118 -> 16-entry (line, caller_rva) trace @ 0x2e7f20")

        # Live FILE_WRITE_THROUGH step tracer @ 0x00b1d0 (calls umi-smmu!LogPrintf via [qcdx+0x2e7f08])
        # Preserves x0..x15, x29, x30; takes step_id in w16; also prints live ISR counters [0x2e7f10..0x2e7f1f].
        ts_rva = 0x00B1D0
        fmt_rva = 0x00B244
        delta_adr = fmt_rva - (ts_rva + 0x30)
        adr_x0_fmt = 0x10000000 | ((delta_adr & 3) << 29) | (((delta_adr >> 2) & 0x7FFFF) << 5) | 0
        ts_words = [
            0xA9B77BFD,  # +0x00: stp x29, x30, [sp, #-144]!
            0xA90107E0,  # +0x04: stp x0,  x1,  [sp, #16]
            0xA9020FE2,  # +0x08: stp x2,  x3,  [sp, #32]
            0xA90317E4,  # +0x0c: stp x4,  x5,  [sp, #48]
            0xA9041FE6,  # +0x10: stp x6,  x7,  [sp, #64]
            0xA90527E8,  # +0x14: stp x8,  x9,  [sp, #80]
            0xA9062FEA,  # +0x18: stp x10, x11, [sp, #96]
            0xA90737EC,  # +0x1c: stp x12, x13, [sp, #112]
            0xA9083FEE,  # +0x20: stp x14, x15, [sp, #128]
            encode_adrp(ts_rva + 0x24, 0x2E7000, 17),  # +0x24: adrp x17, 0x1402e7000
            encode_ldr_uoff64(15, 17, 0xF08),  # +0x28: ldr x15, [x17, #0xf08] (umi-smmu!LogPrintf)
            0xB400010F,  # +0x2c: cbz x15, +32 (+0x4c)
            adr_x0_fmt,  # +0x30: adr x0, fmt_rva
            0x2A1003E1,  # +0x34: mov w1, w16
            0xB94F1222,  # +0x38: ldr w2, [x17, #0xf10] (ISR_enter)
            0xB94F1623,  # +0x3c: ldr w3, [x17, #0xf14] (ISR_exit)
            0xB94F1A24,  # +0x40: ldr w4, [x17, #0xf18] (RBBM_INT)
            0xB94F1E25,  # +0x44: ldr w5, [x17, #0xf1c] (HOST_INT)
            0xD63F01E0,  # +0x48: blr x15
            0xA9483FEE,  # +0x4c: ldp x14, x15, [sp, #128]
            0xA94737EC,  # +0x50: ldp x12, x13, [sp, #112]
            0xA9462FEA,  # +0x54: ldp x10, x11, [sp, #96]
            0xA94527E8,  # +0x58: ldp x8,  x9,  [sp, #80]
            0xA9441FE6,  # +0x5c: ldp x6,  x7,  [sp, #64]
            0xA94317E4,  # +0x60: ldp x4,  x5,  [sp, #48]
            0xA9420FE2,  # +0x64: ldp x2,  x3,  [sp, #32]
            0xA94107E0,  # +0x68: ldp x0,  x1,  [sp, #16]
            0xA8C97BFD,  # +0x6c: ldp x29, x30, [sp], #144
            0xD65F03C0,  # +0x70: ret
        ]
        ts_off = pe.get_offset_from_rva(ts_rva)
        struct.pack_into(f"<{len(ts_words)}I", data, ts_off, *ts_words)
        fmt_bytes = b"S%u I=%x/%x R=%x H=%x\r\n\x00"  # 24 bytes @ 0x00b244..0x00b25c
        fmt_off = pe.get_offset_from_rva(fmt_rva)
        data[fmt_off : fmt_off + len(fmt_bytes)] = fmt_bytes

        # 7 trampolines @ 0x00b25c (5 words = 20 bytes each -> ends at 0x00b2e8 < 0x00b2f8)
        step_sites = [
            (23, 0x304F10, 0x002000, "SetRootPageTable entry"),
            (24, 0x3050D4, 0x002020, "SetRootPageTable exit"),
            (25, 0x3378C0, 0x002000, "SubmitCommandVirtual entry"),
            (26, 0x337EE8, 0x002020, "SubmitCommandVirtual exit"),
        ]
        did_step_sites = [
            (21, 0x01493C, 0x014940, 9, 0x3100E0, "DxgkDdiBuildPagingBuffer"),
            (22, 0x014B70, 0x014B74, 8, 0x30A590, "DxgkDdi_0x2c8"),
            (27, 0x014968, 0x01496C, 9, 0x32F380, "DxgkDdiResetFromTimeout"),
        ]

        def encode_bl(pc_rva: int, target_rva: int) -> int:
            return 0x80000000 | encode_b(pc_rva, target_rva)

        # StepTrace: ONLY TDR-path breadcrumbs (ZERO runtime overhead during normal boot/desktop)
        step_sites = []
        did_step_sites = [
            (27, 0x014968, 0x01496C, 9, 0x32F380, "DxgkDdiResetFromTimeout"),
        ]
        tramp_base = 0x00B25C
        for idx, (step_id, call_rva, orig_target, desc) in enumerate(step_sites):
            t_rva = tramp_base + idx * 20
            t_words = [
                0xA9BF7BFD,  # stp x29, x30, [sp, #-16]!
                encode_movz_w(16, step_id),  # mov w16, #step_id
                encode_bl(t_rva + 8, ts_rva),  # bl trace_step
                0xA8C17BFD,  # ldp x29, x30, [sp], #16
                encode_b(t_rva + 16, orig_target),  # b orig_target
            ]
            t_off = pe.get_offset_from_rva(t_rva)
            struct.pack_into("<5I", data, t_off, *t_words)
            c_off = pe.get_offset_from_rva(call_rva)
            struct.pack_into("<I", data, c_off, encode_bl(call_rva, t_rva))
        for j, (step_id, adrp_rva, add_rva, rd, orig_target, desc) in enumerate(did_step_sites):
            t_rva = tramp_base + (len(step_sites) + j) * 20
            t_words = [
                0xA9BF7BFD,  # stp x29, x30, [sp, #-16]!
                encode_movz_w(16, step_id),  # mov w16, #step_id
                encode_bl(t_rva + 8, ts_rva),  # bl trace_step
                0xA8C17BFD,  # ldp x29, x30, [sp], #16
                encode_b(t_rva + 16, orig_target),  # b orig_target
            ]
            t_off = pe.get_offset_from_rva(t_rva)
            struct.pack_into("<5I", data, t_off, *t_words)
            struct.pack_into("<I", data, pe.get_offset_from_rva(adrp_rva), encode_adrp(adrp_rva, t_rva & ~0xFFF, rd))
            struct.pack_into("<I", data, pe.get_offset_from_rva(add_rva), encode_add_imm(rd, rd, t_rva & 0xFFF))
        print(f"[+] StepTrace: installed {len(step_sites) + len(did_step_sites)} live breadcrumbs @ 0x{ts_rva:x}")

        # DIRQL-safe ISR counters @ 0x00b320 -> [qcdx+0x2e7f10..0x2e7f1f]
        # +0xf10: ISR_enter, +0xf14: ISR_exit, +0xf18: GMU_AO_RBBM_INT, +0xf1c: GMU_AO_HOST_INT
        isr_cave_rva = 0x00B320
        isr_words = [
            # +0x00 (0x00b320): ISR enter hook from 0x0150c8 (displaced: mov x20, x0)
            encode_adrp(isr_cave_rva + 0x00, 0x2E7000, 16),
            0xB94F1211,  # ldr w17, [x16, #0xf10]
            0x11000631,  # add w17, w17, #1
            0xB90F1211,  # str w17, [x16, #0xf10]
            0xAA0003F4,  # mov x20, x0
            encode_b(isr_cave_rva + 0x14, 0x0150CC),
            # +0x18 (0x00b338): ISR exit hook from 0x015a1c (displaced: mov w0, w26)
            encode_adrp(isr_cave_rva + 0x18, 0x2E7000, 16),
            0xB94F1611,  # ldr w17, [x16, #0xf14]
            0x11000631,  # add w17, w17, #1
            0xB90F1611,  # str w17, [x16, #0xf14]
            0x2A1A03E0,  # mov w0, w26
            encode_b(isr_cave_rva + 0x2C, 0x015A20),
            # +0x30 (0x00b350): A6xxIsr GMU_AO_RBBM_INT hook from 0x01f500 (displaced: str w9, [sp, #16])
            encode_adrp(isr_cave_rva + 0x30, 0x2E7000, 16),
            0xB90F1A09,  # str w9, [x16, #0xf18]
            0xB90013E9,  # str w9, [sp, #16]
            encode_b(isr_cave_rva + 0x3C, 0x01F504),
            # +0x40 (0x00b360): A6xxIsr CP_INTERRUPT_STATUS hook from 0x01d8dc (displaced: str w8, [sp, #52])
            encode_adrp(isr_cave_rva + 0x40, 0x2E7000, 16),
            0xB90F1E08,  # str w8, [x16, #0xf1c] (CP_INTERRUPT_STATUS)
            0xB90037E8,  # str w8, [sp, #52]
            encode_b(isr_cave_rva + 0x4C, 0x01D8E0),
            # +0x50 (0x00b370): SubmitCommand enter hook from 0x015e48 (displaced: mov x23, x0) -> u16 [0x2e7fb0]
            encode_adrp(isr_cave_rva + 0x50, 0x2E7000, 16),
            0x795F6211,  # ldrh w17, [x16, #0xfb0]
            0x11000631,  # add w17, w17, #1
            0x791F6211,  # strh w17, [x16, #0xfb0]
            0xAA0003F7,  # mov x23, x0
            encode_b(isr_cave_rva + 0x64, 0x015E4C),
            # +0x68 (0x00b388): SubmitCommandVirtual enter hook from 0x016eb8 (displaced: mov x20, x1) -> u16 [0x2e7fb2]
            encode_adrp(isr_cave_rva + 0x68, 0x2E7000, 16),
            0x795F6611,  # ldrh w17, [x16, #0xfb2]
            0x11000631,  # add w17, w17, #1
            0x791F6611,  # strh w17, [x16, #0xfb2]
            0xAA0103F4,  # mov x20, x1
            encode_b(isr_cave_rva + 0x7C, 0x016EBC),
            # +0x80 (0x00b3a0): DpcRoutine enter hook from 0x015a78 (displaced: mov x21, x0) -> u16 [0x2e7fb4]
            encode_adrp(isr_cave_rva + 0x80, 0x2E7000, 16),
            0x795F6A11,  # ldrh w17, [x16, #0xfb4]
            0x11000631,  # add w17, w17, #1
            0x791F6A11,  # strh w17, [x16, #0xfb4]
            0xAA0003F5,  # mov x21, x0
            encode_b(isr_cave_rva + 0x94, 0x015A7C),
            # +0x98 (0x00b3b8): SetPowerComponentFState enter hook from 0x007e10 (displaced: mov x20, x0) -> u16 [0x2e7fb6]
            encode_adrp(isr_cave_rva + 0x98, 0x2E7000, 16),
            0x795F6E11,  # ldrh w17, [x16, #0xfb6]
            0x11000631,  # add w17, w17, #1
            0x791F6E11,  # strh w17, [x16, #0xfb6]
            0xAA0003F4,  # mov x20, x0
            encode_b(isr_cave_rva + 0xAC, 0x007E14),
            # +0xB0 (0x00b3d0): qcom_scm_set_gpu_smmu_aperture(CB=0) called from Tier 3 #23 @ 0x34f5d0
            # Enables TZ GPU SMMU aperture so a650_sqe.fw CP_SMMU_TABLE_UPDATE (0x53) can write CB0 TTBR0!
            0xD2818360,  # movz x0, #0x0c1b
            0xF2A84000,  # movk x0, #0x4200, lsl #16 (SMC64 | SIP | SVC_MP(0x0c) | APERTURE(0x1b))
            0xD2800081,  # movz x1, #0x4 (QCOM_SCM_ARGS(4))
            0xD2BFFFE2,  # movz x2, #0xffff, lsl #16 (0xffff0000 | CB=0)
            0x12800003,  # movn w3, #0 (0xffffffff)
            0x12800004,  # movn w4, #0 (0xffffffff)
            0x12800005,  # movn w5, #0 (0xffffffff)
            0xD2800006,  # movz x6, #0
            0xD4000003,  # smc  #0
            0xF100041F,  # cmp  x0, #1 (QCOM_SCM_INTERRUPTED)
            0x54FFFFC0,  # b.eq -8 (retry smc #0)
            encode_adrp(isr_cave_rva + 0xDC, 0x2E7000, 8),
            0xF9078D00,  # str  x0, [x8, #0xf18] (record SMC rc in P1)
            encode_b(isr_cave_rva + 0xE4, 0x00B280),  # -> SM8250 extra A6xxInit regs (0x26c8, 0x2634) -> 0x34F5DC
            # +0xE8 (0x00b408): Engine 0 Stop desktop-TDR snapshot @ 0x3457ec:
            # First log S98: I=CP_STATUS_1/CP_IB1_REM_SIZE R=CP_IB2_REM_SIZE H=RBBM_INT_0_STATUS
            # Then log S99 + save P1: (CP_RB_WPTR<<48 | CP_RB_RPTR<<32) | RBBM_STATUS (lo32)
            encode_adrp(isr_cave_rva + 0xE8, 0x2E7000, 16),
            0xF9400291,  # ldr x17, [x20] (RBBM_BASE)
            0xB920C23F,  # str wzr, [x17, #0x20c0] (CP_SQE_STAT_ADDR = 0 -> SQE PC)
            0xB960C628,  # ldr w8,  [x17, #0x20c4] (CP_SQE_STAT_DATA = SQE PC)
            0xB90F1208,  # str w8,  [x16, #0xf10]  (P2 lo32 = SQE_PC)
            0xB964AA28,  # ldr w8,  [x17, #0x24a8] (CP_IB1_REM_SIZE)
            0xB90F1608,  # str w8,  [x16, #0xf14]  (P2 hi32 = IB1_REM)
            0xB964A228,  # ldr w8,  [x17, #0x24a0] (CP_IB1_BASE_LO)
            0xB90FBA08,  # str w8,  [x16, #0xfb8]  (P3 lo32 = IB1_BASE_LO)
            0xB964A628,  # ldr w8,  [x17, #0x24a4] (CP_IB1_BASE_HI)
            0xB90FBE08,  # str w8,  [x16, #0xfbc]  (P3 hi32 = IB1_BASE_HI)
            0xB9484628,  # ldr w8,  [x17, #0x844]  (RBBM_STATUS2)
            0xB90FC208,  # str w8,  [x16, #0xfc0]  (P4 lo32 = RBBM_STATUS2)
            0xB9609628,  # ldr w8,  [x17, #0x2094] (CP_STATUS_1)
            0xB90FC608,  # str w8,  [x16, #0xfc4]  (P4 hi32 = CP_STATUS_1)
            0xB9484228,  # ldr w8,  [x17, #0x840]  (RBBM_STATUS)
            0xB90F1A08,  # str w8,  [x16, #0xf18]  (P1 lo32 = RBBM_STATUS)
            0xB9601A28,  # ldr w8,  [x17, #0x2018] (CP_RB_RPTR)
            0x791E3A08,  # strh w8, [x16, #0xf1c]  (P1 hi lo16 = RPTR)
            0xB9601E28,  # ldr w8,  [x17, #0x201c] (CP_RB_WPTR)
            0x791E3E08,  # strh w8, [x16, #0xf1e]  (P1 hi hi16 = WPTR)
            0xA9BF7BFD,  # stp x29, x30, [sp, #-16]!
            encode_movz_w(16, 99),  # mov w16, #99 (S99)
            encode_bl(isr_cave_rva + 0x144, ts_rva),
            0xA8C17BFD,  # ldp x29, x30, [sp], #16
            0xF948A693,  # ldr x19, [x20, #0x1148] (displaced @ 0x3457ec)
            encode_b(isr_cave_rva + 0x150, 0x3457F0),
        ]
        struct.pack_into(f"<{len(isr_words)}I", data, pe.get_offset_from_rva(isr_cave_rva), *isr_words)
        # S98: Map GPU SMMU CB[0] (0x03DA8000) and log FSR/FSYNR0/FAR_LO/FAR_HI before S99 @ 0x00b480
        smmu_snap_rva = 0x00B480
        smmu_snap_words = [
            0xA9BF7BFD,  # +00: stp x29, x30, [sp, #-16]!
            0xD2900000,  # +04: movz x0, #0x8000
            0xF2A07B40,  # +08: movk x0, #0x03da, lsl #16 (0x03DA8000)
            0xD2820001,  # +0c: movz x1, #0x1000
            0x52804082,  # +10: movz w2, #0x0204 (PAGE_READWRITE|PAGE_NOCACHE)
            encode_adrp(smmu_snap_rva + 0x14, 0x17F000, 8),
            0xF9414908,  # +18: ldr x8, [x8, #0x290] (MmMapIoSpaceEx)
            0xD63F0100,  # +1c: blr x8
            0xB4000180,  # +20: cbz x0, +48 (to +50 ldp)
            encode_adrp(smmu_snap_rva + 0x24, 0x2E7000, 16),
            0xB9405808,  # +28: ldr w8, [x0, #0x58] (CB0_FSR)
            0xB90F1208,  # +2c: str w8, [x16, #0xf10]
            0xB9406808,  # +30: ldr w8, [x0, #0x68] (CB0_FSYNR0)
            0xB90F1608,  # +34: str w8, [x16, #0xf14]
            0xB9406008,  # +38: ldr w8, [x0, #0x60] (CB0_FAR_LO)
            0xB90F1A08,  # +3c: str w8, [x16, #0xf18]
            0xB9406408,  # +40: ldr w8, [x0, #0x64] (CB0_FAR_HI)
            0xB90F1E08,  # +44: str w8, [x16, #0xf1c]
            encode_movz_w(16, 98),  # +48: mov w16, #98 (S98)
            encode_bl(smmu_snap_rva + 0x4C, ts_rva),  # +4c: bl StepTrace
            0xA8C17BFD,  # +50: ldp x29, x30, [sp], #16
            encode_b(smmu_snap_rva + 0x54, isr_cave_rva + 0xE8),  # +54: b S99 (0x00b408)
        ]
        struct.pack_into(f"<{len(smmu_snap_words)}I", data, pe.get_offset_from_rva(smmu_snap_rva), *smmu_snap_words)
        # SM8250 extra A6xxInit regs from qcdxkm8250.sys.orig (0x26c8=0x3ffff, 0x2634=1) @ 0x00b280 -> 0x34f5dc
        extra_init_rva = 0x00B280
        extra_init_words = [
            0xF94002C9,  # ldr x9, [x22] (RBBM_BASE)
            0x12BFFF8A,  # mov w10, #0x3ffff
            0xB926C92A,  # str w10, [x9, #0x26c8] (qcdxkm8250.sys.orig @ 0x1402b51d4)
            0x5280002A,  # mov w10, #1
            0xB926352A,  # str w10, [x9, #0x2634] (qcdxkm8250.sys.orig @ 0x1402b525c)
            encode_b(extra_init_rva + 0x14, 0x34F5DC),
        ]
        struct.pack_into(f"<{len(extra_init_words)}I", data, pe.get_offset_from_rva(extra_init_rva), *extra_init_words)
        # Pass P1=[0x2e7f18] (WPTR:RPTR:RBBM_STATUS) and last 3 DiagLine entries (P2,P3,P4) to KeBugCheckEx @ 0x3459dc!
        diag_cap_rva = 0x00B298
        diag_cap_words = [
            encode_adrp(diag_cap_rva + 0x00, 0x2E7000, 16),
            0xF9478E00,  # ldr x0, [x16, #0xf18] (P1: WPTR:RPTR:RBBM_STATUS)
            0xD2800001,  # mov x1, #0
            0xD2800002,  # mov x2, #0
            0xD2800003,  # mov x3, #0
            0xB94F2211,  # ldr w17, [x16, #0xf20] (DiagLine count)
            0x34000191,  # cbz w17, +48 (to b 0x3459dc)
            0x913CA208,  # add x8, x16, #0xf28 (&entries[0])
            0x51000A29,  # sub w9, w17, #2 (skip 0x3459c8 itself)
            0x12000D29,  # and w9, w9, #0xf
            0xF8697901,  # ldr x1, [x8, x9, lsl #3] (P2)
            0x51000E29,  # sub w9, w17, #3
            0x12000D29,  # and w9, w9, #0xf
            0xF8697902,  # ldr x2, [x8, x9, lsl #3] (P3)
            0x51001229,  # sub w9, w17, #4
            0x12000D29,  # and w9, w9, #0xf
            0xF8697903,  # ldr x3, [x8, x9, lsl #3] (P4)
            0xF9078A01,  # str x1, [x16, #0xf10]
            encode_b(diag_cap_rva + 0x48, 0x3459DC),
        ]
        struct.pack_into(f"<{len(diag_cap_words)}I", data, pe.get_offset_from_rva(diag_cap_rva), *diag_cap_words)
        # SM8250 A6XX_UCHE_CMDQ_CONFIG (0x38f0) = 0x00066906 (matching qcdxkm8250.sys.orig @ 0x1402b51d0 instead of A690 0x90)
        uche_cmdq_rva = 0x00B2E4
        uche_cmdq_words = [
            0x528D20C9,  # movz w9, #0x6906
            0x72A000C9,  # movk w9, #0x6, lsl #16 (0x00066906)
            0xB938F109,  # str  w9, [x8, #0x38f0]
            encode_b(uche_cmdq_rva + 0x0C, 0x34F910),
        ]
        struct.pack_into(f"<{len(uche_cmdq_words)}I", data, pe.get_offset_from_rva(uche_cmdq_rva), *uche_cmdq_words)
        # SM8250 RBBM_GBIF_CLIENT_QOS_CNTL (reg 0x00011) = 3 in 0x353670 A690 table @ 0x1835ec (matching qcdxkm8250.sys.orig)
        qos_off = pe.get_offset_from_rva(0x1835EC)
        assert struct.unpack_from("<I", data, qos_off - 4)[0] == 0x00000011
        struct.pack_into("<I", data, qos_off, 0x00000003)
        apply_insn_table(
            data,
            pe,
            [
                (0x34F908, 0x28DD08, 0x52801209, encode_b(0x34F908, uche_cmdq_rva), "b uche_cmdq_a650_0x66906"),
                (
                    0x3535F8,
                    0x2919F8,
                    0x9139810A,
                    0xAA0803EA,
                    "A650 PC_DBG_ECO_CNTL=0x00400200 (no 0x00b34): mov x10, x8",
                ),
                (
                    0x353804,
                    0x291C04,
                    0x91168116,
                    0x91220116,
                    "A650 HWCG table (0x183300, no A690 0x12c..0x12f): add x22, x8, #0x880",
                ),
                (0x0150C8, 0x0136C8, 0xAA0003F4, encode_b(0x0150C8, isr_cave_rva + 0x00), "b isr_enter_cnt"),
                (0x015A1C, 0x01401C, 0x2A1A03E0, encode_b(0x015A1C, isr_cave_rva + 0x18), "b isr_exit_cnt"),
                (0x01F500, 0x01DB00, 0xB90013E9, encode_b(0x01F500, isr_cave_rva + 0x30), "b isr_rbbm_int_cap"),
                (0x01D8DC, 0x01BEDC, 0xB90037E8, encode_b(0x01D8DC, isr_cave_rva + 0x40), "b isr_cp_int_cap"),
                (0x015E48, 0x014448, 0xAA0003F7, encode_b(0x015E48, isr_cave_rva + 0x50), "b submit_cmd_cnt"),
                (0x016EB8, 0x0154B8, 0xAA0103F4, encode_b(0x016EB8, isr_cave_rva + 0x68), "b submit_virt_cnt"),
                (0x015A78, 0x014078, 0xAA0003F5, encode_b(0x015A78, isr_cave_rva + 0x80), "b dpc_cnt"),
                (0x007E10, 0x006410, 0xAA0003F4, encode_b(0x007E10, isr_cave_rva + 0x98), "b fstate_cnt"),
                (0x3457EC, 0x283BEC, 0xF948A693, encode_b(0x3457EC, smmu_snap_rva), "b smmu_cb0_and_rb_snap"),
                (0x3459CC, 0x283DCC, 0xD2800003, encode_b(0x3459CC, diag_cap_rva), "b diag_cap_before_bugcheck"),
            ],
            "DIRQL ISR + DISPATCH DDI counters + SMMU aperture SMC + RB tail snap",
        )
        print(f"[+] IsrDiag: installed DIRQL ISR + DISPATCH DDI counters @ 0x{isr_cave_rva:x}")

    # --- 8. Recompute PE CheckSum ---
    pe_out = pefile.PE(data=bytes(data), fast_load=True)
    csum = pe_out.generate_checksum()
    csum_off = pe_out.OPTIONAL_HEADER.get_file_offset() + 64
    struct.pack_into("<I", data, csum_off, csum)
    print(f"[+] PE CheckSum -> 0x{csum:08x}")

    with open(out_sys, "wb") as f:
        f.write(data)
    print(f"[+] Wrote {out_sys} ({len(data)} bytes, sha256={hashlib.sha256(data).hexdigest()[:16]}...)")


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--in-sys", default="gpu-port/a690/extracted/qcdxkm8280.sys")
    ap.add_argument("--gmu", default="gpu-port/firmware/a650_gmu.bin")
    ap.add_argument("--sqe", default="gpu-port/firmware/a650_sqe.fw")
    ap.add_argument("--out-sys", default="gpu-port/a690/port/qcdxkm8280_a650.sys")
    ap.add_argument("--rev", type=int, default=5500)
    mode = ap.add_mutually_exclusive_group()
    mode.add_argument(
        "--render-only",
        action="store_true",
        default=False,
        help="Apply 26-instruction WDDM 3.0 Render-Only patch table (disable MDP/DSI display core)",
    )
    mode.add_argument(
        "--umi-display",
        action="store_true",
        default=False,
        help="Wire qcdxkm8280.sys into umi-smmu.sys UMI_DISP_DDI_TABLE (Full Native WDDM 3.0 Display + Render)",
    )
    ap.add_argument(
        "--diag-line",
        action="store_true",
        default=False,
        help="Encode last WPP error line into StartDevice failure NTSTATUS (0xC008<line>, zero BSOD)",
    )
    args = ap.parse_args()
    patch(
        args.in_sys,
        args.gmu,
        args.sqe,
        args.out_sys,
        rev=args.rev,
        render_only=args.render_only,
        umi_display=args.umi_display,
        diag_line=args.diag_line,
    )
