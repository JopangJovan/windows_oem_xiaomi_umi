# qcdx8280 (Adreno 690) to Adreno 650: every patch

Qualcomm's Windows driver `qcdx8280` 30.0.4375.5500 is made for the Adreno 690 in the SC8280XP. These are all the changes that make it run on the Adreno 650 of the Xiaomi Mi 10 (umi, SM8250). This list matches revision 5667.

`patch_qcdx8280_umi.py` in this folder applies the same list, with the same IDs:

```
python3 patch_qcdx8280_umi.py --in ORIGINAL_DIR --fw FIRMWARE_DIR --out OUTPUT_DIR
```

- `ORIGINAL_DIR`: the untouched driver package. `qcdxkmext8280_QRD.bin` comes in Qualcomm's separate extension package, so copy it in. Add the Kona BSP `qcsmmu8250.sys` too. Since revision 5563 the patched one is **required**: the GPU driver no longer flushes the CPU cache, and without patch S001 the CPU and the GPU read stale data.
- `FIRMWARE_DIR`: `a650_gmu.bin`, `a650_sqe.fw`, `a650_zap.elf`, `a650_zap.mdt` with `.b00`, `.b01`, `.b02`, and `venus-umi/venus.mbn` (the video firmware from this phone's own Android; one signed for another device does not load).
- `--list` shows all patches, `--skip K012` leaves one out for testing, `--sign CERT KEY` signs the result.

The script checks the SHA-256 of each original and the old bytes of each patch, and writes nothing if something differs.

## This is not an official driver

The files are Qualcomm's, with changed instructions. `qcdxkm8280.sys` also contains our own code: Qualcomm's display code for the SC8280XP cannot drive this phone's screen, so the display part, the video translation and the GPU and video power are ours. Until revision 5608 they were separate drivers; now they are one block at the end of the same file.

## What the patches do not include

Patching alone is not enough for a working screen. It also needs these, each started before the GPU driver:

- `qcsyscache` with this phone's cache sizes. Since revision 5613 the GPU driver no longer switches on its own part of the system cache.
- `qcpep` with the memory vote (1.0.8250.14), `qcsmmu` for the GPU and the main SMMU, and `qcpil` (loads the video firmware).
- The UEFI image has to describe the GPU and its SMMU to Windows (built from the current Mu-Silicium).
- Test signing must be on, and `qcdx8280.cat` has to be made again.

## Reading the tables

- Hex is in file order (little endian). `1f2003d5` is `nop`, `00008052` is `mov w0, #0` ("report success").
- The RVA is the address inside the loaded driver. The file offset is where the bytes are on disk.
- IDs: K = kernel driver, D = Direct3D 11 driver, T = Direct3D 12 driver, P = shader compiler, F/G = Direct3D 11 and compiler for 32-bit ARM programs, H/J = the same for x86 programs, A/B/C/E = configuration files, S = SMMU driver.
- The D3D11, D3D12 and compiler files hold the code twice, for arm64 and arm64ec programs, so their patches come in pairs.
- Not listed one by one: the PE checksum, and Qualcomm's signature, which is removed because it no longer matches.
- Many of the early kernel patches were found by comparing with Qualcomm's own SM8250 driver. They work together, but were not each tested alone.

## Files

| File | Size | SHA-256 of the original | Changes |
|---|---|---|---|
| `qcdxkm8280.sys` | 3356048 | `4a2700314fd4b468d8b4da870ce4a5cbd00d2c12a893bfaf0d5111a642b5ab81` | 197 |
| `qcdx11arm64xum8280.dll` | 7595144 | `9b7b9fc582dc3fa70b33d6623b265586b563575951f7c933c9381e358f139815` | 84 |
| `qcdx12arm64xum8280.dll` | 11623336 | `0173922bf70322f105c5f71b50f9ea39aef2f9ea1d21f7fdcfb4119249242993` | 135 |
| `qcdxarm64xcompiler8280.dll` | 28501528 | `167b34bac5bec83268f14eb8a57fac18d14387fbe508e943e2132fa1f12570ab` | 2 |
| `qcdx11arm32um8280.dll` | 2184728 | `b2f76f6300ce88cc57a0a53d2622699f356347bb6f43accdfd44571c146a3f93` | 36 |
| `qcdxarm32compiler8280.dll` | 10272096 | `31f74a9eb14a744c94824f8c072b6d8bddb9f5b5022ee15984044ffad7982d90` | 1 |
| `qcdx11chpeum8280.dll` | 4164176 | `cda4e56132d5ab0f32a8e6b6401e8538bdf9ee6144da3f5b56875ae14055bfb6` | 36 |
| `qcdxchpecompiler8280.dll` | 16440408 | `3859a041dc99c1417baedb73a29c656b41d4eed36b8349d6e2017583bd41e2b0` | 1 |
| `qcdx12arm32um8280.dll` | 5958744 | `e841e4dd6d6e42ba089dad58fd02fd353a75f20e4273eea5ada5f3aaa63badd4` | 57 |
| `qcdx12chpeum8280.dll` | 5119216 | `fb18fd9186b7b6e57e72bf788a4feb6e6cf30a4a285264b565cf5507994b852c` | 46 |
| `qcdxkmbase8280.bin` | 127109 | `edded0992e7c7eeb58ef07e64e6d9e7ddc2dabeefe4e407bd352450c0fd5ec4a` | 29 |
| `qcdxkmbase8280_54.bin` | 126409 | `a1ffd4c9c47c3a59d9c1296b2b9debf6d5f0bbd1525f845c87f9632798a7d0d0` | 16 |
| `qcdxkmbase8280_75.bin` | 127284 | `cdbce6ea0832e2d8c52e8d2d78c9b9cd3c628a9da22e04b31d423202278c936b` | 32 |
| `qcdxkmext8280_QRD.bin` | 188579 | `51e67248376c3e241c6414df81546a8c9c6fa65f8822c34c7fc2664d3cfd0e07` | 1 |
| `qcsmmu8250.sys` | 307304 | `2fa1883f3252d2e50d63911fc9ff435f88e75210f429e86686e395e0827e1299` | 4 |
| `qcdx8280.inf` | 67976 | `330d5e5d8e42775a3bfbdc28cd5583cababe3e4de77aedc510a59311ea9fc342` | text, see the end |
| `qcdxkmsuc8280.mbn` | | not used | whole file replaced by `a650_zap.elf` |
| `qcvss8280.mbn` | | not used | whole file replaced by `venus-umi/venus.mbn` |
| `a650_gmu.bin` (firmware, unchanged input) | | `df79fa8482fcc7587bb239b9c9e2b24bce4729893b990fe3f82b30da8175b01c` | |
| `a650_sqe.fw` (firmware, unchanged input) | | `b4c27420fd6a5c6b511b254cc0fad8cdd40eea38ceb3418f895a1084f4460487` | |
| `a650_zap.elf` (firmware, unchanged input) | | `5a4757756a5e9201845d62e66338599f9f24cd8737f8027bce8df54373309143` | |
| `venus-umi/venus.mbn` (firmware, unchanged input) | | `d401a204799ab10a3f13ac1bf01ed4116f88cb6d845e4f8acce070f2778e9102` | |
| `a650_zap.mdt` (firmware, unchanged input) | | `cd2a3717dae3cb6a5a86c35006667a0c404b39e03f59eb129491028b5e26aa4f` | |
| `a650_zap.b00` (firmware, unchanged input) | | `ec9b9d5a67456384809624b14a00d15d36297e5f2e75728504cd872bc95e0947` | |
| `a650_zap.b01` (firmware, unchanged input) | | `3aba0607c19d4958993ff654c437591df7245299418fc3b76694417801993254` | |
| `a650_zap.b02` (firmware, unchanged input) | | `a415e5452fa8f597670a6e51010e97bfabca7d20fbce8044caed64d9d5873113` | |

## qcdxkm8280.sys

**Appended block:** 365056 bytes at file offset `0x32e400` (where Qualcomm's signature was), RVA `0x3f3000`, SHA-256 `4ac56a64c73c8efad3738e32903cb92ebc622f1157e9341bd63e4743ccb1db26`. This is our own code (display, video translation, video power, GPU power), built from `gpu-port/umi-display/umi-display.c`, `gpu-port/umi-cpufreq/vidpwr.c` and `gpu-port/gpu-power/pipagpu.c` by `build_merged.py` and joined by `merge_pe.py`. The script carries it inside.

### Our helper code in the same file

| ID | File offset | RVA | Old hex | New hex | Old code | New code | What it does |
|---|---|---|---|---|---|---|---|
| K001 | `0xfc` | `0xfc` | `64aa0a00` | `64aa0c00` | `.byte 0x64, 0xaa, 0x0a, 0x00` | `.byte 0x64, 0xaa, 0x0c, 0x00` | File header: two more sections (.umi code, .umid data), new entry point (it starts our code, which calls Qualcomm's own entry point), larger image, and the import, exception and relocation tables copied to .umid and extended |
| K002 | `0x120` | `0x120` | `80721600` | `c0303f00` | `.byte 0x80, 0x72, 0x16, 0x00` | `.byte 0xc0, 0x30, 0x3f, 0x00` | File header: two more sections (.umi code, .umid data), new entry point (it starts our code, which calls Qualcomm's own entry point), larger image, and the import, exception and relocation tables copied to .umid and extended |
| K003 | `0x148` | `0x148` | `00303f00` | `00d04400` | `.byte 0x00, 0x30, 0x3f, 0x00` | `.byte 0x00, 0xd0, 0x44, 0x00` | File header: two more sections (.umi code, .umid data), new entry point (it starts our code, which calls Qualcomm's own entry point), larger image, and the import, exception and relocation tables copied to .umid and extended |
| K004 | `0x188` | `0x188` | `38e03e00 64000000` | `00404400 8c000000` | `.byte 0x38, 0xe0, 0x3e, 0x00 ; udf #0x64` | `.byte 0x00, 0x40, 0x44, 0x00 ; udf #0x8c` | File header: two more sections (.umi code, .umid data), new entry point (it starts our code, which calls Qualcomm's own entry point), larger image, and the import, exception and relocation tables copied to .umid and extended |
| K005 | `0x198` | `0x198` | `00802e00 c86b0000` | `90404400 406c0000` | `.byte 0x00, 0x80, 0x2e, 0x00 ; udf #0x6bc8` | `.byte 0x90, 0x40, 0x44, 0x00 ; udf #0x6c40` | File header: two more sections (.umi code, .umid data), new entry point (it starts our code, which calls Qualcomm's own entry point), larger image, and the import, exception and relocation tables copied to .umid and extended |
| K006 | `0x1a8` | `0x1a8` | `00103f00 cc130000` | `d0ac4400 28140000` | `.byte 0x00, 0x10, 0x3f, 0x00 ; udf #0x13cc` | `.byte 0xd0, 0xac, 0x44, 0x00 ; udf #0x1428` | File header: two more sections (.umi code, .umid data), new entry point (it starts our code, which calls Qualcomm's own entry point), larger image, and the import, exception and relocation tables copied to .umid and extended |
| K007 | `0x390` | `0x390` | `00000000` | `2e756d69` | `udf #0` | `ldpsw x14, x29, [x9, #-0x98]` | File header: two more sections (.umi code, .umid data), new entry point (it starts our code, which calls Qualcomm's own entry point), larger image, and the import, exception and relocation tables copied to .umid and extended |
| K008 | `0x398` | `0x398` | `00000000 00000000 00000000 00000000` | `00b00100 00303f00 00b00100 00e43200` | `udf #0 ; udf #0 ; udf #0 ; udf #0` | `.byte 0x00, 0xb0, 0x01, 0x00 ; .byte 0x00, 0x30, 0x3f, 0x00 ; .byte 0x00, 0xb0, 0x01, 0x00 ; .byte 0x00, 0xe4, 0x32, 0x00` | File header: two more sections (.umi code, .umid data), new entry point (it starts our code, which calls Qualcomm's own entry point), larger image, and the import, exception and relocation tables copied to .umid and extended |
| K010 | `0x3dc` | `0x3dc` | `00000000` | `400000c8` | `udf #0` | `stxr w0, x0, [x2]` | File header: two more sections (.umi code, .umid data), new entry point (it starts our code, which calls Qualcomm's own entry point), larger image, and the import, exception and relocation tables copied to .umid and extended |

**K009** at file offset `0x3b4`, RVA `0x3b4`: File header: two more sections (.umi code, .umid data), new entry point (it starts our code, which calls Qualcomm's own entry point), larger image, and the import, exception and relocation tables copied to .umid and extended

```
RVA       old       new       new code
0x0003b4  00000000  20000068  .byte 0x20, 0x00, 0x00, 0x68
0x0003b8  00000000  2e756d69  ldpsw x14, x29, [x9, #-0x98]
0x0003bc  00000000  64000000  udf #0x64
0x0003c0  00000000  f8e00300  .byte 0xf8, 0xe0, 0x03, 0x00
0x0003c4  00000000  00e04000  .byte 0x00, 0xe0, 0x40, 0x00
0x0003c8  00000000  00e20300  .byte 0x00, 0xe2, 0x03, 0x00
0x0003cc  00000000  00943400  .byte 0x00, 0x94, 0x34, 0x00
```

### Firmware

| ID | File offset | RVA | Old hex | New hex | Old code | New code | What it does |
|---|---|---|---|---|---|---|---|
| K161 | `0x28e4b8` | `0x3500b8` | `cc468552` | `6cdc8352` | `mov w12, #0x2a36` | `mov w12, #0x1ee3` | SQE firmware length: 7907 words (was 10806) |
| K171 | `0x295048` | `0x356c48` | `d7bc8652` | `77128552` | `mov w23, #0x35e6` | `mov w23, #0x2893` | GMU firmware length: 10387 words (was 13798) |

**K079** at file offset `0x1a60c0`, RVA `0x1a84c0`: Adreno 650 GMU firmware over the A690 one, rest filled with zeros

Whole contents of `a650_gmu.bin`, 55192 bytes of space.

**K080** at file offset `0x200360`, RVA `0x202760`: Adreno 650 SQE (command processor) firmware without its first 4 bytes, rest filled with zeros

Whole contents of `a650_sqe.fw` from byte 4, 43224 bytes of space.

### Chip identity

| ID | File offset | RVA | Old hex | New hex | Old code | New code | What it does |
|---|---|---|---|---|---|---|---|
| K064 | `0x88a58` | `0x8a458` | `880e40b9` | `2800a052` | `ldr w8, [x20, #0xc]` | `mov w8, #0x10000` | SMEM chip version = 1.0 |
| K065 | `0x88a98` | `0x8a498` | `880a40b9` | `28388052` | `ldr w8, [x20, #8]` | `mov w8, #0x1c1` | SMEM chip ID = 449 (SC8280XP) |
| K066 | `0x88ad8` | `0x8a4d8` | `881640b9` | `280e8052` | `ldr w8, [x20, #0x14]` | `mov w8, #0x71` | SMEM chip family = 113 (SC8280XP) |
| K120 | `0x283304` | `0x344f04` | `a9a650b9` | `89673618` | `ldr w9, [x21, #0x10a4]` | `ldr w9, #0x3b1bf4` | Tell Windows and the D3D driver the truth: chip 0x50028A |
| K121 | `0x28330c` | `0x344f0c` | `a8ae50b9` | `48518052` | `ldr w8, [x21, #0x10ac]` | `mov w8, #0x28a` | Tell Windows and the D3D driver: Adreno number 650 |
| K122 | `0x283314` | `0x344f14` | `a9aa50b9` | `29643618` | `ldr w9, [x21, #0x10a8]` | `ldr w9, #0x3b1b98` | Tell Windows and the D3D driver: chip revision 0x28A0014 |
| K130 | `0x288464` | `0x34a064` | `a9a650b9` | `89dc3318` | `ldr w9, [x21, #0x10a4]` | `ldr w9, #0x3b1bf4` | Tell Windows and the D3D driver the truth: chip 0x50028A |
| K131 | `0x28846c` | `0x34a06c` | `a8ae50b9` | `48518052` | `ldr w8, [x21, #0x10ac]` | `mov w8, #0x28a` | Tell Windows and the D3D driver: Adreno number 650 |
| K132 | `0x288474` | `0x34a074` | `a9aa50b9` | `29d93318` | `ldr w9, [x21, #0x10a8]` | `ldr w9, #0x3b1b98` | Tell Windows and the D3D driver: chip revision 0x28A0014 |

**K126** at file offset `0x285e00`, RVA `0x347a00`: Chip info block: family 113, SoC 449, revision 1.0 (SC8280XP), so the driver accepts the phone

```
RVA       old       new       new code
0x347a00  682500a9  8b020c8b  add x11, x20, x12
0x347a04  6a0900f9  280e8052  mov w8, #0x71
0x347a08  8b020c8b  29388052  mov w9, #0x1c1
0x347a0c  ecc30091  2a00a052  mov w10, #0x10000
0x347a10  882540a9  68250029  stp w8, w9, [x11]
0x347a14  8a0940f9  6a0900b9  str w10, [x11, #8]
0x347a18  682500a9  7ffd0129  stp wzr, wzr, [x11, #0xc]
0x347a1c  6a0900f9  7f1500b9  str wzr, [x11, #0x14]
```

### Start-up

| ID | File offset | RVA | Old hex | New hex | Old code | New code | What it does |
|---|---|---|---|---|---|---|---|
| K113 | `0x271ac4` | `0x3336c4` | `5ffbff97` | `00008052` | `bl #0x332440` | `mov w0, #0` | Do not wait for an SC8280XP-only ACPI/driver interface (1st wait) |
| K114 | `0x271b04` | `0x333704` | `effbff97` | `00008052` | `bl #0x3326c0` | `mov w0, #0` | Do not wait for an SC8280XP-only interface (2nd wait) |
| K116 | `0x271c74` | `0x333874` | `280500f0` | `5e000014` | `adrp x8, #0x3da000` | `b #0x3339ec` | Skip the SC8280XP display controller start-up |
| K117 | `0x271ed4` | `0x333ad4` | `60023fd6` | `00008052` | `blr x19` | `mov w0, #0` | Skip a call into the display part, report success |
| K160 | `0x28e15c` | `0x34fd5c` | `5f090171` | `18000014` | `cmp w10, #0x42` | `b #0x34fdbc` | Always take the branch that loads the Adreno 650 family chip ID |
| K163 | `0x28eaa8` | `0x3506a8` | `36e5ff97` | `00008052` | `bl #0x349b80` | `mov w0, #0` | Skip loading the "zap" security firmware here; UEFI/TrustZone already has it |

### GPU power controller (GMU)

| ID | File offset | RVA | Old hex | New hex | Old code | New code | What it does |
|---|---|---|---|---|---|---|---|
| K059 | `0x25b80` | `0x27580` | `21080054` | `41000014` | `b.ne #0x27684` | `b #0x27684` | Skip a GMU register that only exists on SC8280XP (sleep handshake) |
| K172 | `0x29562c` | `0x35722c` | `c0000054` | `1f2003d5` | `b.eq #0x357244` | `nop` | Take the same path as Qualcomm's SM8250 driver when starting the GPU power controller (GMU/RSCC) |
| K173 | `0x295638` | `0x357238` | `681e40f9` | `08008052` | `ldr x8, [x19, #0x38]` | `mov w8, #0` | Report the RSCC power block as awake (1/2) |
| K174 | `0x29563c` | `0x35723c` | `080140b9` | `04000014` | `ldr w8, [x8]` | `b #0x35724c` | Report the RSCC power block as awake (2/2) |
| K175 | `0x29595c` | `0x35755c` | `691640f9` | `89020132` | `ldr x9, [x19, #0x28]` | `orr w9, w20, #0x80000000` | SM8250 value for the GMU wake-up register (1/2) |
| K176 | `0x295960` | `0x357560` | `34692ab8` | `09692ab8` | `str w20, [x9, x10]` | `str w9, [x8, x10]` | SM8250 value for the GMU wake-up register (2/2) |
| K177 | `0x295e1c` | `0x357a1c` | `60000054` | `1f2003d5` | `b.eq #0x357a28` | `nop` | Take the same path as Qualcomm's SM8250 driver when starting the GPU power controller (GMU/RSCC) |
| K178 | `0x295e84` | `0x357a84` | `e0000054` | `1f2003d5` | `b.eq #0x357aa0` | `nop` | Take the same path as Qualcomm's SM8250 driver when starting the GPU power controller (GMU/RSCC) |
| K181 | `0x29611c` | `0x357d1c` | `2c5d1853` | `acc0a052` | `lsl w12, w9, #8` | `mov w12, #0x6050000` | Tell the GMU firmware it runs on chip 6.5.0 (Adreno 650) |
| K182 | `0x2965b0` | `0x3581b0` | `e8015836` | `0f000014` | `tbz w8, #0xb, #0x3581ec` | `b #0x3581ec` | Do not send the ACD table and feature messages: the A650 GMU firmware hangs on them |
| K183 | `0x296630` | `0x358230` | `88ce57b9` | `89c258b9` | `ldr w8, [x20, #0x17cc]` | `ldr w9, [x20, #0x18c0]` | Ask for the initial power level at first start (1/2) |
| K184 | `0x296638` | `0x358238` | `09050051` | `1f2003d5` | `sub w9, w8, #1` | `nop` | Ask for the initial power level at first start (2/2) |
| K185 | `0x296848` | `0x358448` | `61020054` | `13000014` | `b.ne #0x358494` | `b #0x358494` | Skip two GMU registers that only exist on SC8280XP (shutdown) |
| K196 | `0x317898` | `0x3d9498` | `00e10591` | `00010691` | `add x0, x8, #0x178` | `add x0, x8, #0x180` | Look up the "mx.lvl" power rail; SM8250 has no "mxc.lvl" |

### TrustZone calls

| ID | File offset | RVA | Old hex | New hex | Old code | New code | What it does |
|---|---|---|---|---|---|---|---|
| K141 | `0x28d97c` | `0x34f57c` | `15e7ff97 e0020035` | `46920294 09000014` | `bl #0x3491d0 ; cbnz w0, #0x34f5dc` | `bl #0x3f3e94 ; b #0x34f5a4` | Start the GPU security program (SMC 0x42000205, 13) in our own function S_Secure, only at the first start, and repeat the call if TrustZone was interrupted; then go on with the register clean-up at 0x34F5A4 |

**K027** at file offset `0x99d0`, RVA `0xb3d0`: Ask TrustZone to let the GPU switch its own page tables (SMC 0x42000C1B); without it nothing can be drawn

```
RVA       old       new       new code
0x00b3d0  ef030291  608381d2  mov x0, #0xc1b
0x00b3d4  1f010071  0040a8f2  movk x0, #0x4200, lsl #16
0x00b3d8  29019f1a  810080d2  mov x1, #4
0x00b3dc  68791c12  e2ffbfd2  mov x2, #0xffff0000
0x00b3e0  2901082a  03008012  mov w3, #-1
0x00b3e4  e8430191  04008012  mov w4, #-1
0x00b3e8  69b200b9  05008012  mov w5, #-1
0x00b3ec  ae6928b8  060080d2  mov x6, #0
0x00b3f0  685640f9  030000d4  smc #0
0x00b3f4  e9630191  1f0400f1  cmp x0, #1
0x00b3f8  a86929f8  c0ffff54  b.eq #0xb3f0
0x00b3fc  695240f9  e8160090  adrp x8, #0x2e7000
0x00b400  a9692af8  008d07f9  str x0, [x8, #0xf18]
0x00b404  a84a4079  9fffff17  b #0xb280
```

**K142** at file offset `0x28d984`, RVA `0x34f584`: Ask TrustZone to resume the zap shader (SMC 0x42000205, 13), clear the shader power-collapse registers, then jump to 0xB3D0

```
RVA       old       new       new code
0x34f584  df2a1ab9  a20180d2  mov x2, #0xd
0x34f588  252d8052  030080d2  mov x3, #0
0x34f58c  042d8052  040080d2  mov x4, #0
0x34f590  e32c8052  050080d2  mov x5, #0
0x34f594  c22c8052  060080d2  mov x6, #0
0x34f598  a12c8052  030000d4  smc #0
0x34f59c  204a8252  1f0400f1  cmp x0, #1
0x34f5a0  de06f397  c0ffff54  b.eq #0x34f598
0x34f5a4  c83a48f9  c80240f9  ldr x8, [x22]
0x34f5a8  a8006036  1f5900b9  str wzr, [x8, #0x58]
0x34f5ac  c90240f9  093d4091  add x9, x8, #0xf, lsl #12
0x34f5b0  2af54091  3f1501b9  str wzr, [x9, #0x114]
0x34f5b4  5f0100b9  09f94091  add x9, x8, #0x3e, lsl #12
0x34f5b8  0a000014  3f0d00b9  str wzr, [x9, #0xc]
0x34f5bc  c52d8052  3f0100f9  str xzr, [x9]
0x34f5c0  a42d8052  3f0900b9  str wzr, [x9, #8]
0x34f5c4  832d8052  2a008052  mov w10, #1
0x34f5c8  622d8052  2a4100b9  str w10, [x9, #0x40]
0x34f5cc  412d8052  9f3f03d5  dsb sy
0x34f5d0  204c8252  80eff217  b #0xb3d0
```

### GPU registers and memory layout

| ID | File offset | RVA | Old hex | New hex | Old code | New code | What it does |
|---|---|---|---|---|---|---|---|
| K024 | `0x98e4` | `0xb2e4` | `6b320291 892900a9 082540a9 682500a9` | `c9208d52 c900a072 09f138b9 88110d14` | `add x11, x19, #0x8c ; stp x9, x10, [x12] ; ldp x8, x9, [x8] ; stp x8, x9, [x11]` | `mov w9, #0x6906 ; movk w9, #6, lsl #16 ; str w9, [x8, #0x38f0] ; b #0x34f910` | UCHE_CMDQ_CONFIG = 0x66906 (SM8250 value, A690 uses 0x90) |
| K056 | `0x1d004` | `0x1ea04` | `e31f40b9` | `03008052` | `ldr w3, [sp, #0x1c]` | `mov w3, #0` | Skip an SC8280XP-only power register write in each submission |
| K057 | `0x1d07c` | `0x1ea7c` | `03050034` | `28000014` | `cbz w3, #0x1eb1c` | `b #0x1eb1c` | Skip waiting for an SC8280XP-only power register in each submission |
| K070 | `0x180674` | `0x182a74` | `00024000` | `00023000` | `data` | `data` | PC_DBG_ECO_CNTL (prim FIFO threshold) = 0x300200, the A650 value |
| K071 | `0x180f34` | `0x183334` | `22222222` | `22222202` | `data` | `data` | Clock gating table: TP0 CNTL (register 0xc0) = 0x02222222, the value of Xiaomi's kernel for the 650 |
| K072 | `0x180f94` | `0x183394` | `00000000` | `77777777` | `data` | `data` | Clock gating table: TP0 HYST (register 0xe0) = 0x77777777, the value of Xiaomi's kernel for the 650 |
| K073 | `0x180fa0` | `0x1833a0` | `00000000` | `77777777` | `data` | `data` | Clock gating table: TP0 HYST2 (register 0xe4) = 0x77777777, the value of Xiaomi's kernel for the 650 |
| K074 | `0x180fac` | `0x1833ac` | `00000000` | `77777777` | `data` | `data` | Clock gating table: TP0 HYST3 (register 0xe8) = 0x77777777, the value of Xiaomi's kernel for the 650 |
| K075 | `0x180fb8` | `0x1833b8` | `00000000` | `77770700` | `data` | `data` | Clock gating table: TP0 HYST4 (register 0xec) = 0x00077777, the value of Xiaomi's kernel for the 650 |
| K076 | `0x18103c` | `0x18343c` | `22202205` | `22202225` | `data` | `data` | Clock gating table: RAC CNTL (register 0x104) = 0x25222022, the value of Xiaomi's kernel for the 650 |
| K077 | `0x181108` | `0x183508` | `82a2a88a` | `82aaa88a` | `data` | `data` | Clock gating table: RBBM_CLOCK_CNTL (register 0xae) = 0x8aa8aa82, the value of Xiaomi's kernel for the 650 |
| K078 | `0x1811ec` | `0x1835ec` | `00000000` | `03000000` | `data` | `data` | RBBM_GBIF_CLIENT_QOS_CNTL = 3, the A650 value |
| K091 | `0x233470` | `0x2f5070` | `2881881a` | `1f2003d5` | `csel w8, w9, w8, hi` | `nop` | Use 3-level (39-bit) GPU page tables |
| K127 | `0x285e6c` | `0x347a6c` | `2a119f1a` | `0a008052` | `csel w10, w9, wzr, ne` | `mov w10, #0` | Do not use the SC8280XP system cache slices |
| K128 | `0x285eb8` | `0x347ab8` | `282140b9` | `4802a052` | `ldr w8, [x9, #0x20]` | `mov w8, #0x120000` | On-chip tile memory size: 0x120000 = 1152 KB (Adreno 650) instead of 4 MB |
| K129 | `0x2862a0` | `0x347ea0` | `69011032` | `1f2003d5` | `orr w9, w11, #0x10000` | `nop` | Do not advertise an A690-only feature to the D3D driver |
| K134 | `0x28cbc4` | `0x34e7c4` | `5fc50171` | `05000014` | `cmp w10, #0x71` | `b #0x34e7d8` | CP_CHICKEN_DBG = 0x28800 (SM8250 value; A690 uses 0x28801) |
| K135 | `0x28cef4` | `0x34eaf4` | `eb018052` | `0b008052` | `mov w11, #0xf` | `mov w11, #0` | Leave register protection disabled while the list is written |
| K136 | `0x28cf1c` | `0x34eb1c` | `81000054` | `04000014` | `b.ne #0x34eb2c` | `b #0x34eb2c` | Use the 32-entry register protection list; the longer one names A660/A690 registers |
| K137 | `0x28cf84` | `0x34eb84` | `6a018052` | `0a008052` | `mov w10, #0xb` | `mov w10, #0` | Leave register protection disabled afterwards: it raised protection errors on the 650 |
| K138 | `0x28cfcc` | `0x34ebcc` | `840a51b9` | `840c8052` | `ldr w4, [x20, #0x1108]` | `mov w4, #0x64` | Use the 42-register pre-emption save list of the A650 (A690 has 50) |
| K139 | `0x28d938` | `0x34f538` | `88010034` | `0c000014` | `cbz w8, #0x34f568` | `b #0x34f568` | Skip an SC8280XP step just before the security call |
| K143 | `0x28d9e8` | `0x34f5e8` | `cd0a3836` | `1f2003d5` | `tbz w13, #7, #0x34f740` | `nop` | System cache (LLCC) at GPU start: always run this block |
| K144 | `0x28d9ec` | `0x34f5ec` | `c89e50b9` | `c90240f9` | `ldr w8, [x22, #0x109c]` | `ldr x9, [x22]` | System cache (LLCC) at GPU start: address of the GPU registers |
| K145 | `0x28d9f0` | `0x34f5f0` | `1f01096b` | `0a019ed2` | `cmp w8, w9` | `mov x10, #0xf008` | System cache (LLCC) at GPU start: register GBIF_SCACHE_CNTL1 (0x3C02) |
| K146 | `0x28d9f4` | `0x34f5f4` | `60070054` | `88318652` | `b.eq #0x34f6e0` | `mov w8, #0x318c` | System cache (LLCC) at GPU start: value 0x00C6318C, low half: all GPU blocks use slice 12 |
| K147 | `0x28d9f8` | `0x34f5f8` | `89380018` | `c818a072` | `ldr w9, #0x34fd08` | `movk w8, #0xc6, lsl #16` | System cache (LLCC) at GPU start: value, high half |
| K148 | `0x28d9fc` | `0x34f5fc` | `1f01096b` | `28692ab8` | `cmp w8, w9` | `str w8, [x9, x10]` | System cache (LLCC) at GPU start: write it, as Xiaomi's kernel does with this SMMU type |
| K149 | `0x28da00` | `0x34f600` | `00070054` | `50000014` | `b.eq #0x34f6e0` | `b #0x34f740` | System cache (LLCC) at GPU start: continue after the block |
| K150 | `0x28dbc0` | `0x34f7c0` | `2c190012` | `0c028052` | `and w12, w9, #0x7f` | `mov w12, #0x10` | DDR highest bank bit = 16 (this phone's LPDDR5) |
| K151 | `0x28dcd4` | `0x34f8d4` | `28692ab8` | `1f2003d5` | `str w8, [x9, x10]` | `nop` | Skip a bus-halt register that only exists on SC8280XP |
| K152 | `0x28dd08` | `0x34f908` | `09128052` | `77eef217` | `mov w9, #0x90` | `b #0xb2e4` | Jump to 0xB2E4: UCHE_CMDQ_CONFIG = 0x66906 |
| K153 | `0x28dd14` | `0x34f914` | `28016036` | `11000014` | `tbz w8, #0xc, #0x34f938` | `b #0x34f958` | Skip three A690-only shader/cache registers |
| K155 | `0x28de24` | `0x34fa24` | `61010054` | `1f2003d5` | `b.ne #0x34fa50` | `nop` | Always apply the A650 cache workaround (register 0x3848 = 1) |
| K158 | `0x28e008` | `0x34fc08` | `a1010054` | `0d000014` | `b.ne #0x34fc3c` | `b #0x34fc3c` | Skip a GMU register read that hangs the SM8250 bus |
| K162 | `0x28e5d0` | `0x3501d0` | `0b018052` | `8b008052` | `mov w11, #8` | `mov w11, #4` | Memory layout parameter 4 instead of 8 (the A690 is twice as wide) |
| K167 | `0x2919f8` | `0x3535f8` | `0a813991` | `ea0308aa` | `add x10, x8, #0xe60` | `mov x10, x8` | Do not add the A690 bits to PC_DBG_ECO_CNTL |
| K168 | `0x291c04` | `0x353804` | `16811691` | `16012291` | `add x22, x8, #0x5a0` | `add x22, x8, #0x880` | Use the shorter hardware clock-gating table |

**K022** at file offset `0x9880`, RVA `0xb280`: Two more start-up registers that Qualcomm's SM8250 driver writes: 0x26C8 = 0x3FFFF, 0x2634 = 1

```
RVA       old       new       new code
0x00b280  63488052  c90240f9  ldr x9, [x22]
0x00b284  42488052  8affbf12  mov w10, #0x3ffff
0x00b288  40858352  2ac926b9  str w10, [x9, #0x26c8]
0x00b28c  a3170094  2a008052  mov w10, #1
0x00b290  65498052  2a3526b9  str w10, [x9, #0x2634]
0x00b294  44498052  d2100d14  b #0x34f5dc
```

### Power and engines

| ID | File offset | RVA | Old hex | New hex | Old code | New code | What it does |
|---|---|---|---|---|---|---|---|
| K011 | `0x5ed8` | `0x78d8` | `b4000014` | `63000014` | `b #0x7ba8` | `b #0x7a64` | Qualcomm bug: release the mutex when registering the power states fails (was bugcheck 0x20) |
| K013 | `0x6544` | `0x7f44` | `41010054` | `1f2003d5` | `b.ne #0x7f6c` | `nop` | Keep the GPU in power state F0 |
| K094 | `0x2583d4` | `0x319fd4` | `c20080d2` | `220080d2` | `mov x2, #6` | `mov x2, #1` | Register the clock steps without needing a power plug-in (PEP) for the GPU |
| K095 | `0x2688d8` | `0x32a4d8` | `5229ff97` | `00008052` | `bl #0x2f4a20` | `mov w0, #0` | Do not send a component list to the SC8280XP power plug-in |
| K100 | `0x269e74` | `0x32ba74` | `880240b9` | `217ef317` | `ldr w8, [x20]` | `b #0xb2f8` | Jump to the engine filter at 0xB2F8 |
| K159 | `0x28e0c0` | `0x34fcc0` | `c65df397` | `1f2003d5` | `bl #0x273d8` | `nop` | Keep the graphics rail on after start |
| K166 | `0x28ff58` | `0x351b58` | `49038052` | `29008052` | `mov w9, #0x1a` | `mov w9, #1` | Default of the "Preemption" setting: 1 (switch only between whole command buffers) instead of 0x1A (interrupt a frame in the middle). This cured the WebGL Aquarium freeze |
| K169 | `0x292d00` | `0x354900` | `7f2303d5` | `20008052` | `pacibsp` | `mov w0, #1` | Do not keep a list of performance counters to restore after a power collapse, which is off here; report success (1/2). It was once taken for the speed change function |
| K170 | `0x292d04` | `0x354904` | `f353bda9` | `c0035fd6` | `stp x19, x20, [sp, #-0x30]!` | `ret` | Same (2/2) |
| K179 | `0x296008` | `0x357c08` | `4901891a` | `1f2003d5` | `csel w9, w10, w9, eq` | `nop` | No automatic power collapse between frames (1/2) |
| K180 | `0x296014` | `0x357c14` | `2b01881a` | `eb03082a` | `csel w11, w9, w8, eq` | `mov w11, w8` | No automatic power collapse between frames (2/2) |

**K025** at file offset `0x98f8`, RVA `0xb2f8`: Engine filter: keep 3D, copy and the video engines; turn off the display blitter, the rotator and engine 3

```
RVA       old       new       new code
0x00b2f8  6bb240b9  08198052  mov w8, #0xc8
0x00b2fc  6a5200f9  0825d61a  lsr w8, w8, w22
0x00b300  885240f9  48000036  tbz w8, #0, #0xb308
0x00b304  685600f9  9f0200b9  str wzr, [x20]
0x00b308  a92240b9  880240b9  ldr w8, [x20]
0x00b30c  2b010033  db810c14  b #0x32ba78
0x00b310  6bb200b9  1f2003d5  nop
```

### CPU cache and compression

| ID | File offset | RVA | Old hex | New hex | Old code | New code | What it does |
|---|---|---|---|---|---|---|---|
| K054 | `0x1b280` | `0x1cc80` | `bf3f03d5` | `44b9ff17` | `dmb sy` | `b #0xb190` | Jump to the cache flush at 0xB190 |
| K090 | `0x231218` | `0x2f2e18` | `40000034` | `1f2003d5` | `cbz w0, #0x2f2e20` | `nop` | Keep the UBWCEnable setting at 0. No effect in practice: Qualcomm's own files never set it. Compression of colour and depth inside the GPU is on |
| K133 | `0x28cb18` | `0x34e718` | `a9fa4fb9` | `92f2f217` | `ldr w9, [x21, #0xff8]` | `b #0xb160` | Jump to the cache flush at 0xB160 |

**K017** at file offset `0x9760`, RVA `0xb160`: Flush the 32 KB SQE firmware from the CPU cache before the GPU reads it

```
RVA       old       new       new code
0x00b160  894e41b9  a8064091  add x8, x21, #1, lsl #12
0x00b164  69ba00b9  080140f9  ldr x8, [x8]
0x00b168  885241b9  c80000b4  cbz x8, #0xb180
0x00b16c  7b6600b9  090090d2  mov x9, #0x8000
0x00b170  68be00b9  287e0bd5  dc civac, x8
0x00b174  a8920091  08010191  add x8, x8, #0x40
0x00b178  092940a9  290101f1  subs x9, x9, #0x40
0x00b17c  692900a9  a1ffff54  b.ne #0xb170
0x00b180  ebe30091  9f3f03d5  dsb sy
0x00b184  682540a9  a9fa4fb9  ldr w9, [x21, #0xff8]
0x00b188  68a606a9  650d0d14  b #0x34e71c
```

**K018** at file offset `0x9790`, RVA `0xb190`: Flush the 64 KB command ring and the 4 KB scratch page from the CPU cache

```
RVA       old       new       new code
0x00b190  aa5640b9  0a1449f9  ldr x10, [x0, #0x1228]
0x00b194  5f050071  ca0000b4  cbz x10, #0xb1ac
0x00b198  60060054  2b00a0d2  mov x11, #0x10000
0x00b19c  5f090071  2a7e0bd5  dc civac, x10
0x00b1a0  60040054  4a010191  add x10, x10, #0x40
0x00b1a4  5f0d0071  6b0101f1  subs x11, x11, #0x40
0x00b1a8  60020054  a1ffff54  b.ne #0xb19c
0x00b1ac  5f110071  0a0c49f9  ldr x10, [x0, #0x1218]
0x00b1b0  a1050054  ca0000b4  cbz x10, #0xb1c8
0x00b1b4  88008052  0b0082d2  mov x11, #0x1000
0x00b1b8  687a00b9  2a7e0bd5  dc civac, x10
0x00b1bc  880a40b9  4a010191  add x10, x10, #0x40
0x00b1c0  88074036  6b0101f1  subs x11, x11, #0x40
0x00b1c4  812640b9  a1ffff54  b.ne #0xb1b8
0x00b1c8  28040051  9f3f03d5  dsb sy
0x00b1cc  1f791e72  ae460014  b #0x1cc84
```

### GPU reset path

| ID | File offset | RVA | Old hex | New hex | Old code | New code | What it does |
|---|---|---|---|---|---|---|---|
| K051 | `0x14800` | `0x16200` | `7f2303d5` | `00008052` | `pacibsp` | `mov w0, #0` | No register snapshot after a hang: reading it froze the bus (1/2) |
| K052 | `0x14804` | `0x16204` | `f353bba9` | `c0035fd6` | `stp x19, x20, [sp, #-0x50]!` | `ret` | No register snapshot after a hang (2/2) |
| K140 | `0x28d974` | `0x34f574` | `69030035` | `1f2003d5` | `cbnz w9, #0x34f5e0` | `nop` | A GPU reset takes the same way as the first start here. Our code at 0xB3D0 then does not ask the security firmware a second time, which would stop the phone |
| K164 | `0x28f81c` | `0x35141c` | `81070054` | `3c000014` | `b.ne #0x35150c` | `b #0x35150c` | Skip waiting for an SC8280XP bus-halt register during reset (it never answers) |

### Qualcomm's SC8280XP display code off

| ID | File offset | RVA | Old hex | New hex | Old code | New code | What it does |
|---|---|---|---|---|---|---|---|
| K030 | `0xa830` | `0xc230` | `7f2303d5` | `c0035fd6` | `pacibsp` | `ret` | Do not touch the display object, which does not exist here |
| K032 | `0x12f50` | `0x14950` | `e89f00f9` | `1f2003d5` | `str x8, [sp, #0x138]` | `nop` | Remove one of Qualcomm's display functions from the table given to Windows; umi-display.sys supplies the display functions |
| K033 | `0x12f64` | `0x14964` | `e92314a9` | `1f2003d5` | `stp x9, x8, [sp, #0x140]` | `nop` | Remove one of Qualcomm's display functions from the table given to Windows; umi-display.sys supplies the display functions |
| K035 | `0x12fa0` | `0x149a0` | `e92317a9` | `e97f17a9` | `stp x9, x8, [sp, #0x170]` | `stp x9, xzr, [sp, #0x170]` | Remove one of Qualcomm's display functions from the table given to Windows; umi-display.sys supplies the display functions |
| K036 | `0x12fb4` | `0x149b4` | `e92318a9` | `1f2003d5` | `stp x9, x8, [sp, #0x180]` | `nop` | Remove one of Qualcomm's display functions from the table given to Windows; umi-display.sys supplies the display functions |
| K037 | `0x12fc8` | `0x149c8` | `e92319a9` | `1f2003d5` | `stp x9, x8, [sp, #0x190]` | `nop` | Remove one of Qualcomm's display functions from the table given to Windows; umi-display.sys supplies the display functions |
| K038 | `0x12fdc` | `0x149dc` | `e9231aa9` | `1f2003d5` | `stp x9, x8, [sp, #0x1a0]` | `nop` | Remove one of Qualcomm's display functions from the table given to Windows; umi-display.sys supplies the display functions |
| K039 | `0x12ff0` | `0x149f0` | `e9231ba9` | `ff231ba9` | `stp x9, x8, [sp, #0x1b0]` | `stp xzr, x8, [sp, #0x1b0]` | Remove one of Qualcomm's display functions from the table given to Windows; umi-display.sys supplies the display functions |
| K040 | `0x13004` | `0x14a04` | `e9231ca9` | `ff231ca9` | `stp x9, x8, [sp, #0x1c0]` | `stp xzr, x8, [sp, #0x1c0]` | Remove one of Qualcomm's display functions from the table given to Windows; umi-display.sys supplies the display functions |
| K041 | `0x13094` | `0x14a94` | `e91f01f9` | `1f2003d5` | `str x9, [sp, #0x238]` | `nop` | Remove one of Qualcomm's display functions from the table given to Windows; umi-display.sys supplies the display functions |
| K042 | `0x131ec` | `0x14bec` | `e9b301f9` | `1f2003d5` | `str x9, [sp, #0x360]` | `nop` | Remove one of Qualcomm's display functions from the table given to Windows; umi-display.sys supplies the display functions |
| K043 | `0x13220` | `0x14c20` | `e80702f9` | `1f2003d5` | `str x8, [sp, #0x408]` | `nop` | Remove one of Qualcomm's display functions from the table given to Windows; umi-display.sys supplies the display functions |
| K044 | `0x1327c` | `0x14c7c` | `e90b02f9 e80f02f9` | `1f2003d5 1f2003d5` | `str x9, [sp, #0x410] ; str x8, [sp, #0x418]` | `nop ; nop` | Remove one of Qualcomm's display functions from the table given to Windows; umi-display.sys supplies the display functions |
| K045 | `0x13294` | `0x14c94` | `e91302f9` | `1f2003d5` | `str x9, [sp, #0x420]` | `nop` | Remove one of Qualcomm's display functions from the table given to Windows; umi-display.sys supplies the display functions |
| K092 | `0x235938` | `0x2f7538` | `7f2303d5 f353bfa9 fd7bbea9 fd030091` | `9f5000f9 9f5400f9 00008052 c0035fd6` | `pacibsp ; stp x19, x20, [sp, #-0x10]! ; stp x29, x30, [sp, #-0x20]! ; mov x29, sp` | `str xzr, [x4, #0xa0] ; str xzr, [x4, #0xa8] ; mov w0, #0 ; ret` | Screen surfaces: no address reservation in Qualcomm's display page table, return success |
| K096 | `0x269098` | `0x32ac98` | `1c2d0094` | `00008052` | `bl #0x336108` | `mov w0, #0` | mov w0, #0 (do not acquire the POST framebuffer) |
| K097 | `0x2698b4` | `0x32b4b4` | `89f20a91` | `08008052` | `add x9, x20, #0x2bc` | `mov w8, #0` | Report 0 screens from this driver (1/2) |
| K098 | `0x2698b8` | `0x32b4b8` | `892100b4` | `25000014` | `cbz x9, #0x32b8e8` | `b #0x32b54c` | Report 0 screens (2/2) |
| K099 | `0x2699c8` | `0x32b5c8` | `290300b9` | `3f0300b9` | `str w9, [x25]` | `str wzr, [x25]` | Report 0 child devices |
| K101 | `0x26b0d4` | `0x32ccd4` | `b30a40f9` | `09000014` | `ldr x19, [x21, #0x10]` | `b #0x32ccf8` | b not-supported (I2C interface, display only) |
| K102 | `0x26b16c` | `0x32cd6c` | `e10315aa` | `e3ffff17` | `mov x1, x21` | `b #0x32ccf8` | b not-supported (BRIGHTNESS interface, display only) |
| K103 | `0x26b1d0` | `0x32cdd0` | `e10315aa` | `caffff17` | `mov x1, x21` | `b #0x32ccf8` | b not-supported (BRIGHTNESS_2 interface, display only) |
| K104 | `0x26b234` | `0x32ce34` | `c0225ef9` | `b1ffff17` | `ldr x0, [x22, #0x3c40]` | `b #0x32ccf8` | b not-supported (BRIGHTNESS_3 interface, display only) |
| K105 | `0x26b2dc` | `0x32cedc` | `e10315aa` | `87ffff17` | `mov x1, x21` | `b #0x32ccf8` | b not-supported (OPM interface, display only) |
| K106 | `0x26b340` | `0x32cf40` | `e10315aa` | `6effff17` | `mov x1, x21` | `b #0x32ccf8` | b not-supported (OPM_2 interface, display only) |
| K107 | `0x26ba7c` | `0x32d67c` | `a8225ef9` | `08000014` | `ldr x8, [x21, #0x3c40]` | `b #0x32d69c` | Do not touch the display object, which does not exist here |
| K108 | `0x26bd88` | `0x32d988` | `a8225ef9 c81e00b4` | `38008052 15000014` | `ldr x8, [x21, #0x3c40] ; cbz x8, #0x32dd64` | `mov w24, #1 ; b #0x32d9e0` | Do not touch the display object, which does not exist here |
| K109 | `0x26be08` | `0x32da08` | `ac325ef9` | `10000014` | `ldr x12, [x21, #0x3c60]` | `b #0x32da48` | Do not touch the display object, which does not exist here |
| K110 | `0x26c06c` | `0x32dc6c` | `890240f9` | `06000014` | `ldr x9, [x20]` | `b #0x32dc84` | Do not touch the display object, which does not exist here |
| K111 | `0x2703cc` | `0x331fcc` | `59a60094` | `00008052` | `bl #0x35b930` | `mov w0, #0` | Skip creating Qualcomm's display (MDP) object |
| K112 | `0x2718dc` | `0x3334dc` | `41080034` | `42000014` | `cbz w1, #0x3335e4` | `b #0x3335e4` | b past framebuffer map |
| K115 | `0x271b5c` | `0x33375c` | `57a10094` | `00008052` | `bl #0x35bcb8` | `mov w0, #0` | Skip starting Qualcomm's display object |
| K118 | `0x271f84` | `0x333b84` | `aae20a91` | `1b5c88d2` | `add x10, x21, #0x2b8` | `mov x27, #0x42e0` | Skip the display part of start-up (1/2) |
| K119 | `0x271f88` | `0x333b88` | `2a2500b4` | `7b000014` | `cbz x10, #0x33402c` | `b #0x333d74` | Skip the display part of start-up (2/2) |

### Hook for umi-display.sys

| ID | File offset | RVA | Old hex | New hex | Old code | New code | What it does |
|---|---|---|---|---|---|---|---|
| K046 | `0x13344` | `0x14d44` | `c74b0594` | `77d8ff97` | `bl #0x167c60` | `bl #0xaf20` | Call DxgkInitialize through the hook at 0xAF20 |
| K060 | `0x437c0` | `0x451c0` | `e82740b9` | `04e50414` | `ldr w8, [sp, #0x24]` | `b #0x17e5d0` | Hook for our video translation: end of the video interrupt |
| K061 | `0x57b30` | `0x59530` | `7f2303d5` | `20940414` | `pacibsp` | `b #0x17e5b0` | Hook for our video translation: read a reply of the video firmware |
| K062 | `0x57f70` | `0x59970` | `7f2303d5` | `08930414` | `pacibsp` | `b #0x17e590` | Hook for our video translation: write a command to the video firmware |

**K016** at file offset `0x9520`, RVA `0xaf20`: If umi-display.sys is loaded, call its HookInit(driver, registry path, data, DxgkInitialize); otherwise go straight to DxgkInitialize

```
RVA       old       new       new code
0x00af20  7f2303d5  e91600b0  adrp x9, #0x2e7000
0x00af24  fd7bbaa9  290147f9  ldr x9, [x9, #0xe00]
0x00af28  f35301a9  e30a00b0  adrp x3, #0x167000
0x00af2c  f55b02a9  63803191  add x3, x3, #0xc60
0x00af30  f76303a9  490000b4  cbz x9, #0xaf38
0x00af34  f96b04a9  20011fd6  br x9
0x00af38  fb2b00f9  4a730514  b #0x167c60
```

**K067** at file offset `0x17cb90`, RVA `0x17e590`: Small stub in unused space: call our "write command" function if it is there, else the original

```
RVA       old       new       new code
0x17e590  00000000  500b00b0  adrp x16, #0x2e7000
0x17e594  00000000  100647f9  ldr x16, [x16, #0xe08]
0x17e598  00000000  500000b4  cbz x16, #0x17e5a0
0x17e59c  00000000  00021fd6  br x16
0x17e5a0  00000000  7f2303d5  pacibsp
0x17e5a4  00000000  f46cfb17  b #0x59974
```

**K068** at file offset `0x17cbb0`, RVA `0x17e5b0`: Small stub: the same for "read reply"

```
RVA       old       new       new code
0x17e5b0  00000000  500b00b0  adrp x16, #0x2e7000
0x17e5b4  00000000  100a47f9  ldr x16, [x16, #0xe10]
0x17e5b8  00000000  500000b4  cbz x16, #0x17e5c0
0x17e5bc  00000000  00021fd6  br x16
0x17e5c0  00000000  7f2303d5  pacibsp
0x17e5c4  00000000  dc6bfb17  b #0x59534
```

**K069** at file offset `0x17cbd0`, RVA `0x17e5d0`: Small stub: the same for the video interrupt

```
RVA       old       new       new code
0x17e5d0  00000000  500b00b0  adrp x16, #0x2e7000
0x17e5d4  00000000  100e47f9  ldr x16, [x16, #0xe18]
0x17e5d8  00000000  500000b4  cbz x16, #0x17e5e0
0x17e5dc  00000000  00023fd6  blr x16
0x17e5e0  00000000  e82740b9  ldr w8, [sp, #0x24]
0x17e5e4  00000000  f81afb17  b #0x451c4
```

### Logging only

| ID | File offset | RVA | Old hex | New hex | Old code | New code | What it does |
|---|---|---|---|---|---|---|---|
| K012 | `0x6410` | `0x7e10` | `f40300aa` | `6a0d0014` | `mov x20, x0` | `b #0xb3b8` | Count: power state change (jump into 0xB320) |
| K021 | `0x985c` | `0xb25c` | `20888352 e3ffff17 880a40b9 48024036 812640b9` | `fd7bbfa9 70038052 dbffff97 fd7bc1a8 45900c14` | `mov w0, #0x1c41 ; b #0xb1ec ; ldr w8, [x20, #8] ; tbz w8, #8, #0xb2b0 ; ldr w1, [x20, #0x24]` | `stp x29, x30, [sp, #-0x10]! ; mov w16, #0x1b ; bl #0xb1d0 ; ldp x29, x30, [sp], #0x10 ; b #0x32f380` | Log "reset from timeout", then run the real function |
| K034 | `0x12f68` | `0x14968` | `c91800f0 29010e91` | `a9fffff0 29710991` | `adrp x9, #0x32f000 ; add x9, x9, #0x380` | `adrp x9, #0xb000 ; add x9, x9, #0x25c` | Send "reset from timeout" through the log stub at 0xB25C |
| K047 | `0x136c8` | `0x150c8` | `f40300aa` | `96d8ff17` | `mov x20, x0` | `b #0xb320` | Count: interrupt entry (jump into 0xB320) |
| K048 | `0x1401c` | `0x15a1c` | `e0031a2a` | `47d6ff17` | `mov w0, w26` | `b #0xb338` | Count: interrupt exit (jump into 0xB320) |
| K049 | `0x14078` | `0x15a78` | `f50300aa` | `4ad6ff17` | `mov x21, x0` | `b #0xb3a0` | Count: DPC (jump into 0xB320) |
| K050 | `0x14448` | `0x15e48` | `f70300aa` | `4ad5ff17` | `mov x23, x0` | `b #0xb370` | Count: SubmitCommand (jump into 0xB320) |
| K053 | `0x154b8` | `0x16eb8` | `f40301aa` | `34d1ff17` | `mov x20, x1` | `b #0xb388` | Count: SubmitCommandVirtual (jump into 0xB320) |
| K055 | `0x1bedc` | `0x1d8dc` | `e83700b9` | `a1b6ff17` | `str w8, [sp, #0x34]` | `b #0xb360` | Count: command processor interrupt (jump into 0xB320) |
| K058 | `0x1db00` | `0x1f500` | `e91300b9` | `94afff17` | `str w9, [sp, #0x10]` | `b #0xb350` | Count: GMU interrupt (jump into 0xB320) |
| K123 | `0x283bec` | `0x3457ec` | `93a648f9` | `2517f317` | `ldr x19, [x20, #0x1148]` | `b #0xb480` | Before stopping for a reset: save the GPU state (jump to 0xB480) |
| K124 | `0x283dcc` | `0x3459cc` | `030080d2` | `3316f317` | `mov x3, #0` | `b #0xb298` | Put the saved GPU state in the bugcheck arguments (jump to 0xB298) |
| K125 | `0x283df4` | `0x3459f4` | `1b1a0094` | `c8b80294` | `bl #0x34c260` | `bl #0x3f3d14` | Step of a start or reset (queues): goes through our function, which notes the step in the log |
| K154 | `0x28ddc0` | `0x34f9c0` | `2c0f0094` | `05910294` | `bl #0x353670` | `bl #0x3f3dd4` | Step of a start or reset (memory registers): goes through our function, which notes the step in the log |
| K156 | `0x28df60` | `0x34fb60` | `e4fbff97` | `288d0294` | `bl #0x34eaf0` | `bl #0x3f3000` | Step of a start or reset (register protection): goes through our function, which notes the step in the log |
| K157 | `0x28df8c` | `0x34fb8c` | `71faff97` | `02900294` | `bl #0x34e550` | `bl #0x3f3b94` | Step of a start or reset (command processor): goes through our function, which notes the step in the log |
| K165 | `0x28f9a4` | `0x3515a4` | `83feff97` | `ac890294` | `bl #0x350fb0` | `bl #0x3f3c54` | Step of a start or reset (interrupts): goes through our function, which notes the step in the log |

**K019** at file offset `0x97d0`, RVA `0xb1d0`: Log one line through a function pointer at 0x2E7F08 (empty = no log)

```
RVA       old       new       new code
0x00b1d0  00070054  fd7bb7a9  stp x29, x30, [sp, #-0x90]!
0x00b1d4  464b8052  e00701a9  stp x0, x1, [sp, #0x10]
0x00b1d8  254b8052  e20f02a9  stp x2, x3, [sp, #0x20]
0x00b1dc  044b8052  e41703a9  stp x4, x5, [sp, #0x30]
0x00b1e0  e34a8052  e61f04a9  stp x6, x7, [sp, #0x40]
0x00b1e4  c24a8052  e82705a9  stp x8, x9, [sp, #0x50]
0x00b1e8  808c8352  ea2f06a9  stp x10, x11, [sp, #0x60]
0x00b1ec  cb170094  ec3707a9  stp x12, x13, [sp, #0x70]
0x00b1f0  2f000014  ee3f08a9  stp x14, x15, [sp, #0x80]
0x00b1f4  68008052  f1160090  adrp x17, #0x2e7000
0x00b1f8  687a00b9  2f8647f9  ldr x15, [x17, #0xf08]
0x00b1fc  880a40b9  0f0100b4  cbz x15, #0xb21c
0x00b200  88054036  20020010  adr x0, #0xb244
0x00b204  812640b9  e103102a  mov w1, w16
0x00b208  3f080071  22124fb9  ldr w2, [x17, #0xf10]
0x00b20c  20050054  23164fb9  ldr w3, [x17, #0xf14]
0x00b210  a64a8052  241a4fb9  ldr w4, [x17, #0xf18]
0x00b214  854a8052  251e4fb9  ldr w5, [x17, #0xf1c]
0x00b218  644a8052  e0013fd6  blr x15
0x00b21c  434a8052  ee3f48a9  ldp x14, x15, [sp, #0x80]
0x00b220  224a8052  ec3747a9  ldp x12, x13, [sp, #0x70]
0x00b224  208a8352  ea2f46a9  ldp x10, x11, [sp, #0x60]
0x00b228  f1ffff17  e82745a9  ldp x8, x9, [sp, #0x50]
0x00b22c  7a7a00b9  e61f44a9  ldp x6, x7, [sp, #0x40]
0x00b230  880a40b9  e41743a9  ldp x4, x5, [sp, #0x30]
0x00b234  e8034036  e20f42a9  ldp x2, x3, [sp, #0x20]
0x00b238  812640b9  e00741a9  ldp x0, x1, [sp, #0x10]
0x00b23c  28040051  fd7bc9a8  ldp x29, x30, [sp], #0x90
0x00b240  1f791e72  c0035fd6  ret
```

**K020** at file offset `0x9844`, RVA `0xb244`: Text for that line: "S%u I=%x/%x R=%x H=%x"

```
old 60030054064a8052e5498052c4498052a349805282498052
new 53257520493d25782f257820523d257820483d25780d0a00
```

**K023** at file offset `0x9898`, RVA `0xb298`: Load the bugcheck arguments with the saved GPU state and the last error lines

```
RVA       old       new       new code
0x00b298  23498052  f0160090  adrp x16, #0x2e7000
0x00b29c  02498052  008e47f9  ldr x0, [x16, #0xf18]
0x00b2a0  e1488052  010080d2  mov x1, #0
0x00b2a4  e0858352  020080d2  mov x2, #0
0x00b2a8  ae170094  030080d2  mov x3, #0
0x00b2ac  ee0340b9  11224fb9  ldr w17, [x16, #0xf20]
0x00b2b0  a8d20091  91010034  cbz w17, #0xb2e0
0x00b2b4  092940a9  08a23c91  add x8, x16, #0xf28
0x00b2b8  eb630091  290a0051  sub w9, w17, #2
0x00b2bc  e8630091  290d0012  and w9, w9, #0xf
0x00b2c0  eca30091  017969f8  ldr x1, [x8, x9, lsl #3]
0x00b2c4  61c20291  290e0051  sub w9, w17, #3
0x00b2c8  692900a9  290d0012  and w9, w9, #0xf
0x00b2cc  082540a9  027969f8  ldr x2, [x8, x9, lsl #3]
0x00b2d0  6bf20191  29120051  sub w9, w17, #4
0x00b2d4  682500a9  290d0012  and w9, w9, #0xf
0x00b2d8  a8120191  037969f8  ldr x3, [x8, x9, lsl #3]
0x00b2dc  092940a9  018a07f9  str x1, [x16, #0xf10]
0x00b2e0  e8a30091  bfe90c14  b #0x3459dc
```

**K026** at file offset `0x9920`, RVA `0xb320`: Counters for interrupts, submissions, DPCs and power changes, stored from 0x2E7F10

```
RVA       old       new       new code
0x00b320  4b010b4a  f0160090  adrp x16, #0x2e7000
0x00b324  6bb200b9  11124fb9  ldr w17, [x16, #0xf10]
0x00b328  a85a40b9  31060011  add w17, w17, #1
0x00b32c  6909084a  11120fb9  str w17, [x16, #0xf10]
0x00b330  2a011e12  f40300aa  mov x20, x0
0x00b334  4b010b4a  66270014  b #0x150cc
0x00b338  6bb200b9  f0160090  adrp x16, #0x2e7000
0x00b33c  a06240b9  11164fb9  ldr w17, [x16, #0xf14]
0x00b340  cefeff97  31060011  add w17, w17, #1
0x00b344  6bb240b9  11160fb9  str w17, [x16, #0xf14]
0x00b348  8c0a40b9  e0031a2a  mov w0, w26
0x00b34c  68b240b9  b5290014  b #0x15a20
0x00b350  6a7e40b9  f0160090  adrp x16, #0x2e7000
0x00b354  6c114c4a  091a0fb9  str w9, [x16, #0xf18]
0x00b358  89011c12  e91300b9  str w9, [sp, #0x10]
0x00b35c  2b01084a  6a500014  b #0x1f504
0x00b360  5f010071  f0160090  adrp x16, #0x2e7000
0x00b364  8d000054  081e0fb9  str w8, [x16, #0xf1c]
0x00b368  6a007836  e83700b9  str w8, [sp, #0x34]
0x00b36c  483d1032  5d490014  b #0x1d8e0
0x00b370  687e00b9  f0160090  adrp x16, #0x2e7000
0x00b374  688240b9  11625f79  ldrh w17, [x16, #0xfb0]
0x00b378  1f010071  31060011  add w17, w17, #1
0x00b37c  8d000054  11621f79  strh w17, [x16, #0xfb0]
0x00b380  68007836  f70300aa  mov x23, x0
0x00b384  083d1032  b22a0014  b #0x15e4c
0x00b388  688200b9  f0160090  adrp x16, #0x2e7000
0x00b38c  688640b9  11665f79  ldrh w17, [x16, #0xfb2]
0x00b390  1f010071  31060011  add w17, w17, #1
0x00b394  8d000054  11661f79  strh w17, [x16, #0xfb2]
0x00b398  68007836  f40301aa  mov x20, x1
0x00b39c  083d1032  c82e0014  b #0x16ebc
0x00b3a0  688600b9  f0160090  adrp x16, #0x2e7000
0x00b3a4  688a40b9  116a5f79  ldrh w17, [x16, #0xfb4]
0x00b3a8  1f010071  31060011  add w17, w17, #1
0x00b3ac  8d000054  116a1f79  strh w17, [x16, #0xfb4]
0x00b3b0  68007836  f50300aa  mov x21, x0
0x00b3b4  083d1032  b2290014  b #0x15a7c
0x00b3b8  688a00b9  f0160090  adrp x16, #0x2e7000
0x00b3bc  680240b9  116e5f79  ldrh w17, [x16, #0xfb6]
0x00b3c0  09018052  31060011  add w17, w17, #1
0x00b3c4  0a0780d2  116e1f79  strh w17, [x16, #0xfb6]
0x00b3c8  2d7f0a9b  f40300aa  mov x20, x0
0x00b3cc  ea830191  92f2ff17  b #0x7e14
```

**K028** at file offset `0x9a08`, RVA `0xb408`: Save command processor and busy registers before a reset

```
RVA       old       new       new code
0x00b408  e9a30191  f0160090  adrp x16, #0x2e7000
0x00b40c  aa696f78  910240f9  ldr x17, [x20]
0x00b410  a8692978  3fc220b9  str wzr, [x17, #0x20c0]
0x00b414  a95a4079  28c660b9  ldr w8, [x17, #0x20c4]
0x00b418  e8ab0191  08120fb9  str w8, [x16, #0xf10]
0x00b41c  a9692878  28aa64b9  ldr w8, [x17, #0x24a8]
0x00b420  a8524079  08160fb9  str w8, [x16, #0xf14]
0x00b424  e9b30191  28a264b9  ldr w8, [x17, #0x24a0]
0x00b428  a8692978  08ba0fb9  str w8, [x16, #0xfb8]
0x00b42c  a9624079  28a664b9  ldr w8, [x17, #0x24a4]
0x00b430  e8bb0191  08be0fb9  str w8, [x16, #0xfbc]
0x00b434  a9692878  284648b9  ldr w8, [x17, #0x844]
0x00b438  a86a4079  08c20fb9  str w8, [x16, #0xfc0]
0x00b43c  e9c30191  289660b9  ldr w8, [x17, #0x2094]
0x00b440  a8692978  08c60fb9  str w8, [x16, #0xfc4]
0x00b444  a97a4079  284248b9  ldr w8, [x17, #0x840]
0x00b448  e8cb0191  081a0fb9  str w8, [x16, #0xf18]
0x00b44c  a9692878  281a60b9  ldr w8, [x17, #0x2018]
0x00b450  a8724079  083a1e79  strh w8, [x16, #0xf1c]
0x00b454  e9d30191  281e60b9  ldr w8, [x17, #0x201c]
0x00b458  a8692978  083e1e79  strh w8, [x16, #0xf1e]
0x00b45c  a9824079  fd7bbfa9  stp x29, x30, [sp, #-0x10]!
0x00b460  e8db0191  700c8052  mov w16, #0x63
0x00b464  a9692878  5bffff97  bl #0xb1d0
0x00b468  a88a4079  fd7bc1a8  ldp x29, x30, [sp], #0x10
0x00b46c  e9e30191  93a648f9  ldr x19, [x20, #0x1148]
0x00b470  a8692978  e0e80c14  b #0x3457f0
```

**K029** at file offset `0x9a80`, RVA `0xb480`: Save the SMMU fault registers before a reset

```
RVA       old       new       new code
0x00b480  a8924079  fd7bbfa9  stp x29, x30, [sp, #-0x10]!
0x00b484  e9f30191  000090d2  mov x0, #0x8000
0x00b488  a8692978  407ba0f2  movk x0, #0x3da, lsl #16
0x00b48c  a9a24079  010082d2  mov x1, #0x1000
0x00b490  e8fb0191  82408052  mov w2, #0x204
0x00b494  a9692878  a80b0090  adrp x8, #0x17f000
0x00b498  a80240b9  084941f9  ldr x8, [x8, #0x290]
0x00b49c  4901084a  00013fd6  blr x8
0x00b4a0  aa696f78  800100b4  cbz x0, #0xb4d0
0x00b4a4  2b0d0012  f0160090  adrp x16, #0x2e7000
0x00b4a8  6c010a4a  085840b9  ldr w8, [x0, #0x58]
0x00b4ac  ac692f78  08120fb9  str w8, [x16, #0xf10]
0x00b4b0  a80640b9  086840b9  ldr w8, [x0, #0x68]
0x00b4b4  8811084a  08160fb9  str w8, [x16, #0xf14]
0x00b4b8  09011c12  086040b9  ldr w8, [x0, #0x60]
0x00b4bc  2a010c4a  081a0fb9  str w8, [x16, #0xf18]
0x00b4c0  aa692f78  086440b9  ldr w8, [x0, #0x64]
0x00b4c4  a85a40b9  081e0fb9  str w8, [x16, #0xf1c]
0x00b4c8  4815084a  500c8052  mov w16, #0x62
0x00b4cc  09011b12  41ffff97  bl #0xb1d0
0x00b4d0  2b010a4a  fd7bc1a8  ldp x29, x30, [sp], #0x10
0x00b4d4  ab692f78  cdffff17  b #0xb408
```

**K031** at file offset `0xf718`, RVA `0x11118`: Qualcomm's empty error-log function now stores the source line and caller of the first 16 errors at 0x2E7F20

```
RVA       old       new       new code
0x011118  7f2303d5  a81600d0  adrp x8, #0x2e7000
0x01111c  fd7bbfa9  09214fb9  ldr w9, [x8, #0xf20]
0x011120  fd030091  3f410071  cmp w9, #0x10
0x011124  e603042a  22010054  b.hs #0x11148
0x011128  fe0740f9  0aa13c91  add x10, x8, #0xf28
0x01112c  e703052a  4a4d298b  add x10, x10, w9, uxtw #3
0x011130  e403022a  400100b9  str w0, [x10]
0x011134  e503032a  6bfffff0  adrp x11, #0
0x011138  e203002a  cb030bcb  sub x11, x30, x11
0x01113c  00008052  4b0500b9  str w11, [x10, #4]
0x011140  e903012a  29050011  add w9, w9, #1
0x011144  e303092a  09210fb9  str w9, [x8, #0xf20]
0x011148  ff2003d5  c0035fd6  ret
```

### Version

| ID | File offset | RVA | Old hex | New hex | Old code | New code | What it does |
|---|---|---|---|---|---|---|---|
| K197 | `0x32ca94` | `0x3f0094` | `7c151711` | revision, then 4375 | `data` | `data` | File version 30.0.4375.<rev> |

### Hardware video decoder

| ID | File offset | RVA | Old hex | New hex | Old code | New code | What it does |
|---|---|---|---|---|---|---|---|
| K014 | `0x8090` | `0x9a90` | `881640f9` | `08000014` | `ldr x8, [x20, #0x28]` | `b #0x9ab0` | Requests to a lower driver: if its object is missing, return an error instead of using address 0 (blue screen 0x7E in boot #212, after the video firmware had stopped). Written over the arguments of a log call |
| K063 | `0x695bc` | `0x6afbc` | `698e6af9 c80a40b9 281100b9` | `c90a40b9 29050011 091100b9` | `ldr x9, [x19, #0x5518] ; ldr w8, [x22, #8] ; str w8, [x9, #0x10]` | `ldr w9, [x22, #8] ; add w9, w9, #1 ; str w9, [x8, #0x10]` | D3D12 decoding uses one more buffer (type 0xD). This firmware wants its size to be larger than what it needs, the driver reports exactly that size: report one byte more. The memory itself is a whole number of pages and does not change |
| K081 | `0x21dbe0` | `0x21ffe0` | `05000000` | `04000000` | `udf #5` | `udf #4` | Video SMMU table for video hardware 6.1.0: the four contexts of the SM8250 (banks 10, 12, 11, 13) instead of the five of the SC8280XP (10, 14, 12, 15, 59). Copied from the driver's own table at 0x220400, count 4 |
| K082 | `0x21dc44` | `0x220044` | `0e000000` | `0c000000` | `udf #0xe` | `udf #0xc` | Video SMMU table for video hardware 6.1.0: the four contexts of the SM8250 (banks 10, 12, 11, 13) instead of the five of the SC8280XP (10, 14, 12, 15, 59). Copied from the driver's own table at 0x220400, count 4 |
| K083 | `0x21dc4c` | `0x22004c` | `00006000 0000a0df` | `00005000 0000b0df` | `.byte 0x00, 0x00, 0x60, 0x00 ; .byte 0x00, 0x00, 0xa0, 0xdf` | `.byte 0x00, 0x00, 0x50, 0x00 ; .byte 0x00, 0x00, 0xb0, 0xdf` | Video SMMU table for video hardware 6.1.0: the four contexts of the SM8250 (banks 10, 12, 11, 13) instead of the five of the SC8280XP (10, 14, 12, 15, 59). Copied from the driver's own table at 0x220400, count 4 |
| K084 | `0x21dc8c` | `0x22008c` | `0c000000` | `0b000000` | `udf #0xc` | `udf #0xb` | Video SMMU table for video hardware 6.1.0: the four contexts of the SM8250 (banks 10, 12, 11, 13) instead of the five of the SC8280XP (10, 14, 12, 15, 59). Copied from the driver's own table at 0x220400, count 4 |
| K085 | `0x21dc94` | `0x220094` | `00006000 0000a0df` | `00005000 0000b0df` | `.byte 0x00, 0x00, 0x60, 0x00 ; .byte 0x00, 0x00, 0xa0, 0xdf` | `.byte 0x00, 0x00, 0x50, 0x00 ; .byte 0x00, 0x00, 0xb0, 0xdf` | Video SMMU table for video hardware 6.1.0: the four contexts of the SM8250 (banks 10, 12, 11, 13) instead of the five of the SC8280XP (10, 14, 12, 15, 59). Copied from the driver's own table at 0x220400, count 4 |
| K086 | `0x21dcd4` | `0x2200d4` | `0f000000` | `0d000000` | `udf #0xf` | `udf #0xd` | Video SMMU table for video hardware 6.1.0: the four contexts of the SM8250 (banks 10, 12, 11, 13) instead of the five of the SC8280XP (10, 14, 12, 15, 59). Copied from the driver's own table at 0x220400, count 4 |
| K087 | `0x21dd14` | `0x220114` | `05000000` | `00000000` | `udf #5` | `udf #0` | Video SMMU table for video hardware 6.1.0: the four contexts of the SM8250 (banks 10, 12, 11, 13) instead of the five of the SC8280XP (10, 14, 12, 15, 59). Copied from the driver's own table at 0x220400, count 4 |
| K088 | `0x21dd1c` | `0x22011c` | `3b000000` | `00000000` | `udf #0x3b` | `udf #0` | Video SMMU table for video hardware 6.1.0: the four contexts of the SM8250 (banks 10, 12, 11, 13) instead of the five of the SC8280XP (10, 14, 12, 15, 59). Copied from the driver's own table at 0x220400, count 4 |
| K089 | `0x21dd24` | `0x220124` | `00008025 000080ba` | `00000000 00000000` | `cmpge p0.s, p0/z, z0.s, #0 ; .byte 0x00, 0x00, 0x80, 0xba` | `udf #0 ; udf #0` | Video SMMU table for video hardware 6.1.0: the four contexts of the SM8250 (banks 10, 12, 11, 13) instead of the five of the SC8280XP (10, 14, 12, 15, 59). Copied from the driver's own table at 0x220400, count 4 |
| K093 | `0x250c40` | `0x312840` | `ed120034` | `97000014` | `cbz w13, #0x312a9c` | `b #0x312a9c` | Starting a video encoder no longer asks the secure world to move buffers into protected memory: this phone refuses, and Windows stopped (0x10E) |
| K186 | `0x2c32d4` | `0x384ed4` | `09050832` | `09010832` | `orr w9, w8, #0x3000000` | `orr w9, w8, #0x1000000` | Ordinary picture buffers use the common non-secure SMMU context; the SM8250 has no separate one for them |
| K187 | `0x2c88c0` | `0x38a4c0` | `287c7836` | `1f2003d5` | `tbz w8, #0xf, #0x38b444` | `nop` | Always allocate the decode statistics buffer, not only in debug mode: this firmware writes to address 0 and crashes without it |
| K188 | `0x2c88c8` | `0x38a4c8` | `c96a69b8` | `09088052` | `ldr w9, [x22, x9]` | `mov w9, #0x40` | Decode statistics buffer for 64 pictures of 160 bytes (the firmware wants at least 32) |
| K189 | `0x2d7d68` | `0x399968` | `7f2303d5 fd7bbaa9` | `00008052 c0035fd6` | `pacibsp ; stp x29, x30, [sp, #-0x60]!` | `mov w0, #0 ; ret` | Do not send SET_FEATURES (0x110007) to the video firmware, report success: the SM8250 firmware does not know it and stops |
| K190 | `0x2e4ad0` | `0x3a66d0` | `1611a052` | `5611a052` | `mov w22, #0x880000` | `mov w22, #0x8a0000` | VP9 motion buffer 0x880000 -> 0x8A0000: the video firmware of the phone needs 0x898200 |
| K191 | `0x2e4cf4` | `0x3a68f4` | `1611a052` | `5611a052` | `mov w22, #0x880000` | `mov w22, #0x8a0000` | VP9 motion buffer 0x880000 -> 0x8A0000: the video firmware of the phone needs 0x898200 |
| K192 | `0x2e4ffc` | `0x3a6bfc` | `487d031b` | `48150a0b` | `mul w8, w10, w3` | `add w8, w10, w10, lsl #5` | H.265 motion vector buffer: room for 33 pictures (1/2). H.265 is not offered to programs yet, see the decoder list in the D3D11 driver |
| K193 | `0x2e5258` | `0x3a6e58` | `08f4fff0 08e142b9 1f051372 c1140054` | `d60e560b b5721d53 a7000014 1f2003d5` | `adrp x8, #0x229000 ; ldr w8, [x8, #0x2e0] ; tst w8, #0x6000 ; b.ne #0x3a70fc` | `add w22, w22, w22, lsr #3 ; lsl w21, w21, #3 ; b #0x3a70fc ; nop` | H.265 motion vector buffer x 9/8 (2/2) and persist buffer x 8: at 720p this firmware wants 21,625,088 bytes. Written over a logging-only block |
| K194 | `0x2e52d8` | `0x3a6ed8` | `497d031b` | `49150a0b` | `mul w9, w10, w3` | `add w9, w10, w10, lsl #5` | H.264 motion vector buffer: room for 33 pictures instead of 17 or 8 (1/2); this firmware wants 32 |

**K015** at file offset `0x80ac`, RVA `0x9aac`: Requests to a lower driver: if its object is missing, return an error instead of using address 0 (blue screen 0x7E in boot #212, after the video firmware had stopped). Written over the arguments of a log call

```
RVA       old       new       new code
0x009aac  05098052  07000014  b #0x9ac8
0x009ab0  e4088052  d40000b4  cbz x20, #0x9ac8
0x009ab4  c3088052  881640f9  ldr x8, [x20, #0x28]
0x009ab8  a2088052  f7ffff17  b #0x9a94
0x009abc  81088052  1f2003d5  nop
0x009ac0  604b8052  1f2003d5  nop
0x009ac4  951d0094  1f2003d5  nop
```

**K195** at file offset `0x2e54c4`, RVA `0x3a70c4`: H.264 motion vector buffer x 9/8 (2/2), and a bigger persist buffer: this firmware keeps its bin area (6 bytes per pixel) inside it. The size is now the larger of "driver size x 4" (enough up to 1080p) and "driver size + bin area" (needed for 1440p and 4K). Too small = the firmware stops and all video stays green until a restart. Written over a logging-only block

```
RVA       old       new       new code
0x3a70c4  08f4ffd0  d60e560b  add w22, w22, w22, lsr #3
0x3a70c8  08e142b9  a902140b  add w9, w21, w20
0x3a70cc  88017037  b5761e53  lsl w21, w21, #2
0x3a70d0  68016837  bf02096b  cmp w21, w9
0x3a70d4  280b40f9  b522891a  csel w21, w21, w9, hs
0x3a70d8  28011036  09000014  b #0x3a70fc
```

## qcdx11arm64xum8280.dll

### Three render units

| ID | File offset | RVA | Old hex | New hex | Old code | New code | What it does |
|---|---|---|---|---|---|---|---|
| D031 | `0xac724` | `0xad324` | `4f008052` | `6f008052` | `mov w15, #2` | `mov w15, #3` | Default render-unit count 2 -> 3 (arm64) |
| D032 | `0xac854` | `0xad454` | `1f6831f8` | `1100118b` | `str xzr, [x0, x17]` | `add x17, x0, x17` | Same defaults written with fewer instructions, to make room for setting +0x11F4 to 2 (arm64) |
| D033 | `0xac86c` | `0xad46c` | `914e82d2 1f6831f8` | `3f7e00a9 3f7e01a9` | `mov x17, #0x1274 ; str xzr, [x0, x17]` | `stp xzr, xzr, [x17] ; stp xzr, xzr, [x17, #0x10]` | Same defaults written with fewer instructions, to make room for setting +0x11F4 to 2 (arm64) |
| D034 | `0xac878` | `0xad478` | `914f82d2 1f6831f8 915082d2 1f6831f8` | `51008052 11f411b9 1f2003d5 1f2003d5` | `mov x17, #0x127c ; str xzr, [x0, x17] ; mov x17, #0x1284 ; str xzr, [x0, x17]` | `mov w17, #2 ; str w17, [x0, #0x11f4] ; nop ; nop` | Same defaults written with fewer instructions, to make room for setting +0x11F4 to 2 (arm64) |
| D066 | `0x2a5524` | `0x2a6124` | `46008052` | `66008052` | `mov w6, #2` | `mov w6, #3` | Default render-unit count 2 -> 3 (arm64ec) |
| D067 | `0x2a5654` | `0x2a6254` | `1f6831f8` | `1100118b` | `str xzr, [x0, x17]` | `add x17, x0, x17` | Same defaults written with fewer instructions, to make room for setting +0x11F4 to 2 (arm64ec) |
| D068 | `0x2a566c` | `0x2a626c` | `914e82d2 1f6831f8` | `3f7e00a9 3f7e01a9` | `mov x17, #0x1274 ; str xzr, [x0, x17]` | `stp xzr, xzr, [x17] ; stp xzr, xzr, [x17, #0x10]` | Same defaults written with fewer instructions, to make room for setting +0x11F4 to 2 (arm64ec) |
| D069 | `0x2a5678` | `0x2a6278` | `914f82d2 1f6831f8 915082d2 1f6831f8` | `51008052 11f411b9 1f2003d5 1f2003d5` | `mov x17, #0x127c ; str xzr, [x0, x17] ; mov x17, #0x1284 ; str xzr, [x0, x17]` | `mov w17, #2 ; str w17, [x0, #0x11f4] ; nop ; nop` | Same defaults written with fewer instructions, to make room for setting +0x11F4 to 2 (arm64ec) |

### 650 feature block

| ID | File offset | RVA | Old hex | New hex | Old code | New code | What it does |
|---|---|---|---|---|---|---|---|
| D023 | `0xa0fd0` | `0xa1bd0` | `df01036b e0040054 df01046b 81060054` | `66008052 08788052 a85900b9 25000014` | `cmp w14, w3 ; b.eq #0xa1c70 ; cmp w14, w4 ; b.ne #0xa1cac` | `mov w6, #3 ; mov w8, #0x3c0 ; str w8, [x13, #0x58] ; b #0xa1c70` | Every chip that reaches this point gets the Adreno 680 feature block, with 3 render units and a largest tile width of 960 (must be a multiple of 96 on the 650) (arm64) |
| D055 | `0x265144` | `0x265d44` | `ff00016b 00050054 ff00026b a1060054` | `64008052 08788052 e85900b9 26000014` | `cmp w7, w1 ; b.eq #0x265de8 ; cmp w7, w2 ; b.ne #0x265e24` | `mov w4, #3 ; mov w8, #0x3c0 ; str w8, [x15, #0x58] ; b #0x265de8` | Every chip that reaches this point gets the Adreno 680 feature block, with 3 render units and a largest tile width of 960 (must be a multiple of 96 on the 650) (arm64ec) |

### Tile memory

| ID | File offset | RVA | Old hex | New hex | Old code | New code | What it does |
|---|---|---|---|---|---|---|---|
| D002 | `0x326d4` | `0x332d4` | `ea031b4b` | `0b2340b9` | `neg w10, w27` | `ldr w11, [x24, #0x20]` | First tile width tried: window width rounded up to a multiple of the step by division; the original mask only works for powers of two (arm64) |
| D003 | `0x326e4` | `0x332e4` | `082340b9` | `6b011b0b` | `ldr w8, [x24, #0x20]` | `add w11, w11, w27` | First tile width tried: window width rounded up to a multiple of the step by division; the original mask only works for powers of two (arm64) |
| D004 | `0x326f4` | `0x332f4` | `09011b0b` | `6b050051` | `add w9, w8, w27` | `sub w11, w11, #1` | First tile width tried: window width rounded up to a multiple of the step by division; the original mask only works for powers of two (arm64) |
| D005 | `0x326fc` | `0x332fc` | `2b050051` | `6e09db1a` | `sub w11, w9, #1` | `udiv w14, w11, w27` | First tile width tried: window width rounded up to a multiple of the step by division; the original mask only works for powers of two (arm64) |
| D006 | `0x32704` | `0x33304` | `6e010a0a` | `ce7d1b1b` | `and w14, w11, w10` | `mul w14, w14, w27` | First tile width tried: window width rounded up to a multiple of the step by division; the original mask only works for powers of two (arm64) |
| D007 | `0x32994` | `0x33594` | `ea03164b` | `0b2340b9` | `neg w10, w22` | `ldr w11, [x24, #0x20]` | First tile width tried: window width rounded up to a multiple of the step by division; the original mask only works for powers of two (arm64) |
| D008 | `0x3299c` | `0x3359c` | `082340b9` | `6b01160b` | `ldr w8, [x24, #0x20]` | `add w11, w11, w22` | First tile width tried: window width rounded up to a multiple of the step by division; the original mask only works for powers of two (arm64) |
| D009 | `0x329a8` | `0x335a8` | `0901160b` | `6b050051` | `add w9, w8, w22` | `sub w11, w11, #1` | First tile width tried: window width rounded up to a multiple of the step by division; the original mask only works for powers of two (arm64) |
| D010 | `0x329b0` | `0x335b0` | `2b050051 6c010a0a` | `6c09d61a 8c7d161b` | `sub w11, w9, #1 ; and w12, w11, w10` | `udiv w12, w11, w22 ; mul w12, w12, w22` | First tile width tried: window width rounded up to a multiple of the step by division; the original mask only works for powers of two (arm64) |
| D011 | `0x620a4` | `0x62ca4` | `2a128052` | `0a068052` | `mov w10, #0x91` | `mov w10, #0x30` | Fill and copy D24S8 as ordinary RGBA8 (0x30) instead of the special format 0x91. With 0x91 the GPU could still apply the colour conversion of a playing video, and about 1 in 6 depth clears got a wrong value (arm64) |
| D012 | `0x6a368` | `0x6af68` | `2c128052` | `0c068052` | `mov w12, #0x91` | `mov w12, #0x30` | Fill and copy D24S8 as ordinary RGBA8 (0x30) instead of the special format 0x91. With 0x91 the GPU could still apply the colour conversion of a playing video, and about 1 in 6 depth clears got a wrong value (arm64) |
| D015 | `0x7ec00` | `0x7f800` | `1f810071 09048052 2831881a e89101b9` | `0805080b e88901b9 e89101b9 1f2003d5` | `cmp w8, #0x20 ; mov w9, #0x20 ; csel w8, w9, w8, lo ; str w8, [x15, #0x190]` | `add w8, w8, w8, lsl #1 ; str w8, [x15, #0x188] ; str w8, [x15, #0x190] ; nop` | Tile width in steps of 96 pixels (3 render units x 32) instead of 32 (arm64) |
| D016 | `0x80f44` | `0x81b44` | `c1000054` | `61000054` | `b.ne #0x81b5c` | `b.ne #0x81b50` | 650: same size in the RB_CCU_CNTL value (arm64) |
| D017 | `0x80f50` | `0x81b50` | `8800a052` | `6800a052` | `mov w8, #0x40000` | `mov w8, #0x30000` | 650: same size in the RB_CCU_CNTL value (arm64) |
| D018 | `0x92648` | `0x93248` | `28010035 0d010034` | `1f2003d5 1f2003d5` | `cbnz w8, #0x9326c ; cbz w13, #0x9326c` | `nop ; nop` | Never compress 24-bit depth (D24S8). The driver already did this for some depth buffers that shaders can read; now always, needed for the change of the fill format (arm64) |
| D021 | `0xa09b0` | `0xa15b0` | `21020054` | `81010054` | `b.ne #0xa15f4` | `b.ne #0xa15e0` | 650: take 3 x 64 KB of tile memory for the colour/depth cache (arm64) |
| D022 | `0xa09e0` | `0xa15e0` | `8c00a052` | `6c00a052` | `mov w12, #0x40000` | `mov w12, #0x30000` | 650: take 3 x 64 KB of tile memory for the colour/depth cache (arm64) |
| D029 | `0xa5c10` | `0xa6810` | `ca012837` | `0f000014` | `tbnz w10, #5, #0xa6848` | `b #0xa684c` | Cache size choice: always use the check that includes the depth cache. The other check let the depth cache lie on top of the depth buffer (GPU stopped in Minecraft) (arm64) |
| D030 | `0xa5c54` | `0xa6854` | `81020054` | `14000014` | `b.ne #0xa68a4` | `b #0xa68a4` | Cache size choice: always use the check that includes the depth cache. The other check let the depth cache lie on top of the depth buffer (GPU stopped in Minecraft) (arm64) |
| D038 | `0xfbec0` | `0xfcac0` | `20128052` | `00068052` | `mov w0, #0x91` | `mov w0, #0x30` | Fill and copy D24S8 as ordinary RGBA8 (0x30) instead of the special format 0x91. With 0x91 the GPU could still apply the colour conversion of a playing video, and about 1 in 6 depth clears got a wrong value (arm64) |
| D039 | `0x12ac70` | `0x12b870` | `20128052` | `00068052` | `mov w0, #0x91` | `mov w0, #0x30` | Fill and copy D24S8 as ordinary RGBA8 (0x30) instead of the special format 0x91. With 0x91 the GPU could still apply the colour conversion of a playing video, and about 1 in 6 depth clears got a wrong value (arm64) |
| D040 | `0x132890` | `0x133490` | `20128052` | `00068052` | `mov w0, #0x91` | `mov w0, #0x30` | Fill and copy D24S8 as ordinary RGBA8 (0x30) instead of the special format 0x91. With 0x91 the GPU could still apply the colour conversion of a playing video, and about 1 in 6 depth clears got a wrong value (arm64) |
| D041 | `0x13341c` | `0x13401c` | `2a128052` | `0a068052` | `mov w10, #0x91` | `mov w10, #0x30` | Fill and copy D24S8 as ordinary RGBA8 (0x30) instead of the special format 0x91. With 0x91 the GPU could still apply the colour conversion of a playing video, and about 1 in 6 depth clears got a wrong value (arm64) |
| D044 | `0x253c48` | `0x254848` | `ea03064b` | `6b2340b9` | `neg w10, w6` | `ldr w11, [x27, #0x20]` | First tile width tried: window width rounded up to a multiple of the step by division; the original mask only works for powers of two (arm64ec) |
| D045 | `0x253c58` | `0x254858` | `682340b9` | `6b01060b` | `ldr w8, [x27, #0x20]` | `add w11, w11, w6` | First tile width tried: window width rounded up to a multiple of the step by division; the original mask only works for powers of two (arm64ec) |
| D046 | `0x253c68` | `0x254868` | `0901060b` | `6b050051` | `add w9, w8, w6` | `sub w11, w11, #1` | First tile width tried: window width rounded up to a multiple of the step by division; the original mask only works for powers of two (arm64ec) |
| D047 | `0x253c70` | `0x254870` | `2b050051` | `6709c61a` | `sub w11, w9, #1` | `udiv w7, w11, w6` | First tile width tried: window width rounded up to a multiple of the step by division; the original mask only works for powers of two (arm64ec) |
| D048 | `0x253c78` | `0x254878` | `67010a0a` | `e77c061b` | `and w7, w11, w10` | `mul w7, w7, w6` | First tile width tried: window width rounded up to a multiple of the step by division; the original mask only works for powers of two (arm64ec) |
| D049 | `0x253efc` | `0x254afc` | `ea03194b` | `6b2340b9` | `neg w10, w25` | `ldr w11, [x27, #0x20]` | First tile width tried: window width rounded up to a multiple of the step by division; the original mask only works for powers of two (arm64ec) |
| D050 | `0x253f0c` | `0x254b0c` | `682340b9` | `6b01190b` | `ldr w8, [x27, #0x20]` | `add w11, w11, w25` | First tile width tried: window width rounded up to a multiple of the step by division; the original mask only works for powers of two (arm64ec) |
| D051 | `0x253f18` | `0x254b18` | `0901190b` | `6b050051` | `add w9, w8, w25` | `sub w11, w11, #1` | First tile width tried: window width rounded up to a multiple of the step by division; the original mask only works for powers of two (arm64ec) |
| D052 | `0x253f20` | `0x254b20` | `2b050051 6c010a0a` | `6c09d91a 8c7d191b` | `sub w11, w9, #1 ; and w12, w11, w10` | `udiv w12, w11, w25 ; mul w12, w12, w25` | First tile width tried: window width rounded up to a multiple of the step by division; the original mask only works for powers of two (arm64ec) |
| D053 | `0x264b10` | `0x265710` | `21020054` | `81010054` | `b.ne #0x265754` | `b.ne #0x265740` | 650: take 3 x 64 KB of tile memory for the colour/depth cache (arm64ec) |
| D054 | `0x264b40` | `0x265740` | `8c00a052` | `6c00a052` | `mov w12, #0x40000` | `mov w12, #0x30000` | 650: take 3 x 64 KB of tile memory for the colour/depth cache (arm64ec) |
| D058 | `0x274dc8` | `0x2759c8` | `2c128052` | `0c068052` | `mov w12, #0x91` | `mov w12, #0x30` | Fill and copy D24S8 as ordinary RGBA8 (0x30) instead of the special format 0x91. With 0x91 the GPU could still apply the colour conversion of a playing video, and about 1 in 6 depth clears got a wrong value (arm64ec) |
| D059 | `0x278a28` | `0x279628` | `28010035 0f010034` | `1f2003d5 1f2003d5` | `cbnz w8, #0x27964c ; cbz w15, #0x27964c` | `nop ; nop` | Never compress 24-bit depth (D24S8). The driver already did this for some depth buffers that shaders can read; now always, needed for the change of the fill format (arm64ec) |
| D060 | `0x27feb4` | `0x280ab4` | `2a128052` | `0a068052` | `mov w10, #0x91` | `mov w10, #0x30` | Fill and copy D24S8 as ordinary RGBA8 (0x30) instead of the special format 0x91. With 0x91 the GPU could still apply the colour conversion of a playing video, and about 1 in 6 depth clears got a wrong value (arm64ec) |
| D063 | `0x29c280` | `0x29ce80` | `1f810071 09048052 2831881a c89001b9` | `0805080b c88801b9 c89001b9 1f2003d5` | `cmp w8, #0x20 ; mov w9, #0x20 ; csel w8, w9, w8, lo ; str w8, [x6, #0x190]` | `add w8, w8, w8, lsl #1 ; str w8, [x6, #0x188] ; str w8, [x6, #0x190] ; nop` | Tile width in steps of 96 pixels (3 render units x 32) instead of 32 (arm64ec) |
| D064 | `0x29e654` | `0x29f254` | `c1000054` | `61000054` | `b.ne #0x29f26c` | `b.ne #0x29f260` | 650: same size in the RB_CCU_CNTL value (arm64ec) |
| D065 | `0x29e660` | `0x29f260` | `8800a052` | `6800a052` | `mov w8, #0x40000` | `mov w8, #0x30000` | 650: same size in the RB_CCU_CNTL value (arm64ec) |
| D075 | `0x2ac940` | `0x2ad540` | `ca012837` | `0f000014` | `tbnz w10, #5, #0x2ad578` | `b #0x2ad57c` | Cache size choice: always use the check that includes the depth cache. The other check let the depth cache lie on top of the depth buffer (GPU stopped in Minecraft) (arm64ec) |
| D076 | `0x2ac984` | `0x2ad584` | `81020054` | `14000014` | `b.ne #0x2ad5d4` | `b #0x2ad5d4` | Cache size choice: always use the check that includes the depth cache. The other check let the depth cache lie on top of the depth buffer (GPU stopped in Minecraft) (arm64ec) |
| D080 | `0x2fee48` | `0x2ffa48` | `20128052` | `00068052` | `mov w0, #0x91` | `mov w0, #0x30` | Fill and copy D24S8 as ordinary RGBA8 (0x30) instead of the special format 0x91. With 0x91 the GPU could still apply the colour conversion of a playing video, and about 1 in 6 depth clears got a wrong value (arm64ec) |
| D081 | `0x32e608` | `0x32f208` | `20128052` | `00068052` | `mov w0, #0x91` | `mov w0, #0x30` | Fill and copy D24S8 as ordinary RGBA8 (0x30) instead of the special format 0x91. With 0x91 the GPU could still apply the colour conversion of a playing video, and about 1 in 6 depth clears got a wrong value (arm64ec) |
| D082 | `0x337eb0` | `0x338ab0` | `20128052` | `00068052` | `mov w0, #0x91` | `mov w0, #0x30` | Fill and copy D24S8 as ordinary RGBA8 (0x30) instead of the special format 0x91. With 0x91 the GPU could still apply the colour conversion of a playing video, and about 1 in 6 depth clears got a wrong value (arm64ec) |
| D083 | `0x338a3c` | `0x33963c` | `2a128052` | `0a068052` | `mov w10, #0x91` | `mov w10, #0x30` | Fill and copy D24S8 as ordinary RGBA8 (0x30) instead of the special format 0x91. With 0x91 the GPU could still apply the colour conversion of a playing video, and about 1 in 6 depth clears got a wrong value (arm64ec) |

**D001** at file offset `0x323f0`, RVA `0x32ff0`: New code for the function that places the colour/depth buffers in tile memory: round each one up to 0x3000 bytes (needed with 3 render units) instead of 0x1000 (arm64)

```
RVA       old       new       new code
0x032ff0  ee0300aa  487c031b  mul w8, w2, w3
0x032ff4  280440f9  087d041b  mul w8, w8, w4
0x032ff8  00008052  087d051b  mul w8, w8, w5
0x032ffc  c80100b4  090080d2  mov x9, #0
0x033000  c87543f9  00008052  mov w0, #0
0x033004  df0000b9  2a14098b  add x10, x1, x9, lsl #5
0x033008  092940f9  4b0540f9  ldr x11, [x10, #8]
0x03300c  280040b9  6b0100b4  cbz x11, #0x33038
0x033010  2a0940f9  c07829b8  str w0, [x6, x9, lsl #2]
0x033014  097d021b  4a0140b9  ldr w10, [x10]
0x033018  4d4940b9  ebff8552  mov w11, #0x2fff
0x03301c  2a7d031b  0b2d0a1b  madd w11, w8, w10, w11
0x033020  4b7d041b  6b7d0c53  lsr w11, w11, #0xc
0x033024  e9030d4b  6c559552  mov w12, #0xaaab
0x033028  6835051b  6b7d0c1b  mul w11, w11, w12
0x03302c  0c050051  6b7d1153  lsr w11, w11, #0x11
0x033030  8001090a  6b050b0b  add w11, w11, w11, lsl #1
0x033034  281440f9  00300b0b  add w0, w0, w11, lsl #12
0x033038  e80100b4  29050091  add x9, x9, #1
0x03303c  c87543f9  3f2900f1  cmp x9, #0xa
0x033040  c00400b9  23feff54  b.lo #0x33004
0x033044  092940f9  c0035fd6  ret
```

**D043** at file offset `0x253968`, RVA `0x254568`: New code for the function that places the colour/depth buffers in tile memory: round each one up to 0x3000 bytes (needed with 3 render units) instead of 0x1000 (arm64ec)

```
RVA       old       new       new code
0x254568  e70300aa  487c031b  mul w8, w2, w3
0x25456c  280440f9  087d041b  mul w8, w8, w4
0x254570  00008052  087d051b  mul w8, w8, w5
0x254574  c80100b4  090080d2  mov x9, #0
0x254578  e87443f9  00008052  mov w0, #0
0x25457c  df0000b9  2a14098b  add x10, x1, x9, lsl #5
0x254580  092940f9  4b0540f9  ldr x11, [x10, #8]
0x254584  280040b9  6b0100b4  cbz x11, #0x2545b0
0x254588  2a0940f9  c07829b8  str w0, [x6, x9, lsl #2]
0x25458c  097d021b  4a0140b9  ldr w10, [x10]
0x254590  4f4940b9  ebff8552  mov w11, #0x2fff
0x254594  2a7d031b  0b2d0a1b  madd w11, w8, w10, w11
0x254598  4b7d041b  6b7d0c53  lsr w11, w11, #0xc
0x25459c  e9030f4b  6c559552  mov w12, #0xaaab
0x2545a0  683d051b  6b7d0c1b  mul w11, w11, w12
0x2545a4  0c050051  6b7d1153  lsr w11, w11, #0x11
0x2545a8  8001090a  6b050b0b  add w11, w11, w11, lsl #1
0x2545ac  281440f9  00300b0b  add w0, w0, w11, lsl #12
0x2545b0  e80100b4  29050091  add x9, x9, #1
0x2545b4  e87443f9  3f2900f1  cmp x9, #0xa
0x2545b8  c00400b9  23feff54  b.lo #0x25457c
0x2545bc  092940f9  c0035fd6  ret
```

### Shader compiler

| ID | File offset | RVA | Old hex | New hex | Old code | New code | What it does |
|---|---|---|---|---|---|---|---|
| D035 | `0xbf318` | `0xbff18` | `c1020054 28c1a052` | `1f2003d5 a8c0a052` | `b.ne #0xbff70 ; mov w8, #0x6090000` | `nop ; mov w8, #0x6050000` | Compile shaders for GPU 0x6050000 (650). It was left unset, so no shader could be built (arm64) |
| D079 | `0x2cf3d8` | `0x2cffd8` | `c1020054 28c1a052` | `1f2003d5 a8c0a052` | `b.ne #0x2d0030 ; mov w8, #0x6090000` | `nop ; mov w8, #0x6050000` | Compile shaders for GPU 0x6050000 (650). It was left unset, so no shader could be built (arm64ec) |

### 650 hardware workarounds

| ID | File offset | RVA | Old hex | New hex | Old code | New code | What it does |
|---|---|---|---|---|---|---|---|
| D013 | `0x7aa90` | `0x7b690` | `e9031f2a` | `0940a052` | `mov w9, wzr` | `mov w9, #0x2000000` | VPC_DBG_ECO_CNTL = 0x02000000 (arm64) |
| D014 | `0x7acb0` | `0x7b8b0` | `086866b8 0a010632` | `0a009052 0a20a072` | `ldr w8, [x0, x6] ; orr w10, w8, #0x4000000` | `mov w10, #0x8000 ; movk w10, #0x100, lsl #16` | TPL1_DBG_ECO_CNTL = 0x01008000 (arm64) |
| D019 | `0x9a1f0` | `0x9adf0` | `689d48b9` | `e8031f2a` | `ldr w8, [x11, #0x89c]` | `mov w8, wzr` | Descriptor prefetch off: read the setting as 0. Per draw the driver recounted all textures, samplers and constants; about 10% less CPU time per draw |
| D020 | `0x9a734` | `0x9b334` | `689d48b9` | `e8031f2a` | `ldr w8, [x11, #0x89c]` | `mov w8, wzr` | Descriptor prefetch off: read the setting as 0. Per draw the driver recounted all textures, samplers and constants; about 10% less CPU time per draw |
| D024 | `0xa1af0` | `0xa26f0` | `49568052` | `49518052` | `mov w9, #0x2b2` | `mov w9, #0x28a` | The unused 690 entry of the workaround list becomes the 650 entry: chip 0x28A, revision 0x14 (arm64) |
| D025 | `0xa1b00` | `0xa2700` | `49018052 4956a072` | `89028052 4951a072` | `mov w9, #0xa ; movk w9, #0x2b2, lsl #16` | `mov w9, #0x14 ; movk w9, #0x28a, lsl #16` | The unused 690 entry of the workaround list becomes the 650 entry: chip 0x28A, revision 0x14 (arm64) |
| D026 | `0xa1b48` | `0xa2748` | `09010332` | `09090332` | `orr w9, w8, #0x20000000` | `orr w9, w8, #0xe0000000` | Workaround flags 29, 30, 31 in one step (arm64) |
| D027 | `0xa1b58` | `0xa2758` | `09010232` | `09010a32` | `orr w9, w8, #0x40000000` | `orr w9, w8, #0x400000` | Workaround flag 22: RB_DBG_ECO_CNTL = 0x04100000 (arm64) |
| D028 | `0xa340c` | `0xa400c` | `281440b9 0a010632` | `0a009052 0a20a072` | `ldr w8, [x1, #0x14] ; orr w10, w8, #0x4000000` | `mov w10, #0x8000 ; movk w10, #0x100, lsl #16` | TPL1_DBG_ECO_CNTL = 0x01008000 (arm64) |
| D036 | `0xd07b8` | `0xd13b8` | `809e08b9` | `9f9e08b9` | `str w0, [x20, #0x89c]` | `str wzr, [x20, #0x89c]` | Descriptor prefetch off: on every draw the driver counted textures, samplers and constants in 25 slots per shader stage, even when only one constant changed. The driver switches the setting on again later, so these writes alone have no effect: see the four reads |
| D037 | `0xd11e8` | `0xd1de8` | `a09e08b9` | `bf9e08b9` | `str w0, [x21, #0x89c]` | `str wzr, [x21, #0x89c]` | Descriptor prefetch off: on every draw the driver counted textures, samplers and constants in 25 slots per shader stage, even when only one constant changed. The driver switches the setting on again later, so these writes alone have no effect: see the four reads |
| D056 | `0x26ad3c` | `0x26b93c` | `689d48b9` | `e8031f2a` | `ldr w8, [x11, #0x89c]` | `mov w8, wzr` | Descriptor prefetch off: read the setting as 0. Per draw the driver recounted all textures, samplers and constants; about 10% less CPU time per draw |
| D057 | `0x26b284` | `0x26be84` | `689d48b9` | `e8031f2a` | `ldr w8, [x11, #0x89c]` | `mov w8, wzr` | Descriptor prefetch off: read the setting as 0. Per draw the driver recounted all textures, samplers and constants; about 10% less CPU time per draw |
| D061 | `0x297d08` | `0x298908` | `e9031f2a` | `0940a052` | `mov w9, wzr` | `mov w9, #0x2000000` | VPC_DBG_ECO_CNTL = 0x02000000 (arm64ec) |
| D062 | `0x297f28` | `0x298b28` | `086864b8 0a010632` | `0a009052 0a20a072` | `ldr w8, [x0, x4] ; orr w10, w8, #0x4000000` | `mov w10, #0x8000 ; movk w10, #0x100, lsl #16` | TPL1_DBG_ECO_CNTL = 0x01008000 (arm64ec) |
| D070 | `0x2a8090` | `0x2a8c90` | `49568052` | `49518052` | `mov w9, #0x2b2` | `mov w9, #0x28a` | The unused 690 entry of the workaround list becomes the 650 entry: chip 0x28A, revision 0x14 (arm64ec) |
| D071 | `0x2a80a0` | `0x2a8ca0` | `49018052 4956a072` | `89028052 4951a072` | `mov w9, #0xa ; movk w9, #0x2b2, lsl #16` | `mov w9, #0x14 ; movk w9, #0x28a, lsl #16` | The unused 690 entry of the workaround list becomes the 650 entry: chip 0x28A, revision 0x14 (arm64ec) |
| D072 | `0x2a80e8` | `0x2a8ce8` | `09010332` | `09090332` | `orr w9, w8, #0x20000000` | `orr w9, w8, #0xe0000000` | Workaround flags 29, 30, 31 in one step (arm64ec) |
| D073 | `0x2a80f8` | `0x2a8cf8` | `09010232` | `09010a32` | `orr w9, w8, #0x40000000` | `orr w9, w8, #0x400000` | Workaround flag 22: RB_DBG_ECO_CNTL = 0x04100000 (arm64ec) |
| D074 | `0x2a99ac` | `0x2aa5ac` | `281440b9 0a010632` | `0a009052 0a20a072` | `ldr w8, [x1, #0x14] ; orr w10, w8, #0x4000000` | `mov w10, #0x8000 ; movk w10, #0x100, lsl #16` | TPL1_DBG_ECO_CNTL = 0x01008000 (arm64ec) |
| D077 | `0x2bc534` | `0x2bd134` | `609e08b9` | `7f9e08b9` | `str w0, [x19, #0x89c]` | `str wzr, [x19, #0x89c]` | Descriptor prefetch off: on every draw the driver counted textures, samplers and constants in 25 slots per shader stage, even when only one constant changed. The driver switches the setting on again later, so these writes alone have no effect: see the four reads |
| D078 | `0x2bcf30` | `0x2bdb30` | `609e08b9` | `7f9e08b9` | `str w0, [x19, #0x89c]` | `str wzr, [x19, #0x89c]` | Descriptor prefetch off: on every draw the driver counted textures, samplers and constants in 25 slots per shader stage, even when only one constant changed. The driver switches the setting on again later, so these writes alone have no effect: see the four reads |

### Hardware video decoder


**D042** at file offset `0x144314`, RVA `0x144f14`: Decoder list: leave out profiles 6, 7 (H.265), 8, 9 (VP9) and 10 (VP8). The signed SM8250 video firmware of this phone has no VP9/VP8 code for Windows, and H.265 pictures are still damaged after the first one. Programs use the CPU if they can (arm64)

```
RVA       old       new       new code
0x144f14  684243b9  892a0051  sub w9, w20, #0xa
0x144f18  1f450071  3f010071  cmp w9, #0
0x144f1c  e2000054  69020054  b.ls #0x144f68
0x144f20  09450391  684243b9  ldr w8, [x19, #0x340]
0x144f24  747a29b8  09450391  add x9, x8, #0xd1
0x144f28  6a4243b9  747a29b8  str w20, [x19, x9, lsl #2]
0x144f2c  48050011  08050011  add w8, w8, #1
```

**D084** at file offset `0x34f11c`, RVA `0x34fd1c`: Decoder list: leave out profiles 6, 7 (H.265), 8, 9 (VP9) and 10 (VP8). The signed SM8250 video firmware of this phone has no VP9/VP8 code for Windows, and H.265 pictures are still damaged after the first one. Programs use the CPU if they can (arm64ec)

```
RVA       old       new       new code
0x34fd1c  684243b9  892a0051  sub w9, w20, #0xa
0x34fd20  1f450071  3f010071  cmp w9, #0
0x34fd24  e2000054  69020054  b.ls #0x34fd70
0x34fd28  09450391  684243b9  ldr w8, [x19, #0x340]
0x34fd2c  747a29b8  09450391  add x9, x8, #0xd1
0x34fd30  6a4243b9  747a29b8  str w20, [x19, x9, lsl #2]
0x34fd34  48050011  08050011  add w8, w8, #1
```

## qcdx12arm64xum8280.dll

### Direct3D 12 on the 650

| ID | File offset | RVA | Old hex | New hex | Old code | New code | What it does |
|---|---|---|---|---|---|---|---|
| T001 | `0x40210` | `0x40e10` | `5f010e6b` | `0b000014` | `cmp w10, w14` | `b #0x40e3c` | Wave sizes 64 to 128 as on the other Adreno 6xx GPUs (it reported 4) (arm64) |
| T002 | `0x4024c` | `0x40e4c` | `2a711d53` | `2a05090b` | `lsl w10, w9, #3` | `add w10, w9, w9, lsl #1` | Total wave lanes: 128 x 3 units = 384 (arm64) |
| T003 | `0x4027c` | `0x40e7c` | `681641b9` | `09000014` | `ldr w8, [x19, #0x114]` | `b #0x40ea0` | Skip settings meant for the Adreno 680/690 only (arm64) |
| T004 | `0x41290` | `0x41e90` | `68000036` | `1f2003d5` | `tbz w8, #0, #0x41e9c` | `nop` | Largest tile = 1024 x 1024. The 650 was missing in the list of chips, so the limit stayed 0, every tile layout came out as 0 x 0 and tiled passes hung the GPU (Minecraft, boot #191) (arm64) |
| T005 | `0x41b2c` | `0x4272c` | `08808052` | `08008052` | `mov w8, #0x400` | `mov w8, #0` | VPC_DBG_ECO_CNTL = 0x02000000 (arm64) |
| T006 | `0x41bac` | `0x427ac` | `09008252` | `09808252` | `mov w9, #0x1000` | `mov w9, #0x1400` | SP_CHICKEN_BITS = 0x1400 (arm64) |
| T007 | `0x41bb4` | `0x427b4` | `0d008252` | `0d808252` | `mov w13, #0x1000` | `mov w13, #0x1400` | SP_CHICKEN_BITS = 0x1400 (second copy) (arm64) |
| T008 | `0x41ca8` | `0x428a8` | `e84546b9` | `0a009052` | `ldr w8, [x15, #0x644]` | `mov w10, #0x8000` | TPL1_DBG_ECO_CNTL = 0x01008000 (low half) (arm64) |
| T009 | `0x41cac` | `0x428ac` | `0a010632` | `0a20a072` | `orr w10, w8, #0x4000000` | `movk w10, #0x100, lsl #16` | TPL1_DBG_ECO_CNTL = 0x01008000 (high half) (arm64) |
| T010 | `0x41dd8` | `0x429d8` | `e0000054` | `6d00a052` | `b.eq #0x429f4` | `mov w13, #0x30000` | RB_CCU_CNTL: cache size 0x30000 (3 x 64 KB) for the 650; it was 0 (arm64) |
| T011 | `0x41ddc` | `0x429dc` | `48568052` | `07000014` | `mov w8, #0x2b2` | `b #0x429f8` | RB_CCU_CNTL: skip the checks for other GPUs (arm64) |
| T012 | `0x41de0` | `0x429e0` | `080aa072 5f01086b 81000054 0d01a052 02000014` | `9f011672 e0711e54 1f050071 a8711e54 8ef30014` | `movk w8, #0x50, lsl #16 ; cmp w10, w8 ; b.ne #0x429f8 ; mov w13, #0x80000 ; b #0x429f8` | `tst w12, #0x400 ; b.eq #0x7f820 ; cmp w8, #1 ; b.hi #0x7f820 ; b #0x7f828` | Compressed texture arrays: keep the flags of all layers together (arm64), extra check in unused code |
| T013 | `0x73978` | `0x74578` | `09051f32` | `09010832` | `orr w9, w8, #6` | `orr w9, w8, #0x1000000` | SP_DBG_ECO_CNTL = 0x01200000, the value the D3D11 driver runs with (arm64) |
| T015 | `0x7f2e4` | `0x7fee4` | `80000054` | `1f2003d5` | `b.eq #0x7fef4` | `nop` | Never compress 24-bit depth (D24S8). The driver already did this for depth that shaders can read; now always, needed for the next line (arm64) |
| T016 | `0x7f350` | `0x7ff50` | `62c64bb9` | `420d2b0a` | `ldr w2, [x19, #0xbc4]` | `bic w2, w10, w11, lsl #3` | Compressed depth also when the depth buffer was made as R32_FLOAT, which is what Mesa Dozen (Vulkan) does; D32/R32_TYPELESS already was. Only for depth buffers (arm64) |
| T017 | `0x7f368` | `0x7ff68` | `eb010836` | `0f000014` | `tbz w11, #1, #0x7ffa4` | `b #0x7ffa4` | Second half: the list of colour formats does not apply to depth buffers (GPU 57 % -> 50 %). Checked with d3dtest/z12.c (arm64) |
| T018 | `0x86f38` | `0x87b38` | `c1000054` | `1f2003d5` | `b.ne #0x87b50` | `nop` | Reserve the colour/depth cache in tile memory on the 650 too (arm64) |
| T019 | `0x89a5c` | `0x8a65c` | `480b0054` | `10000014` | `b.hi #0x8a7c4` | `b #0x8a69c` | Hardware workarounds: use the list of the Adreno 635, the closest relative; the 650 got every workaround of every GPU (arm64) |
| T020 | `0x8a6f4` | `0x8b2f4` | `e1000054` | `1f2003d5` | `b.ne #0x8b310` | `nop` | Large lookup tables in shaders: run the routine that tells the GPU where a constant buffer is (it was only used in the old "legacy" mode) (arm64) |
| T021 | `0x8a6f8` | `0x8b2f8` | `881640f9` | `881e40f9` | `ldr x8, [x20, #0x28]` | `ldr x8, [x20, #0x38]` | ... for the table the compiler made (+0x38) instead of the shader's own immediate buffer (+0x28) (arm64) |
| T022 | `0x8a770` | `0x8b370` | `61020054` | `1f2003d5` | `b.ne #0x8b3bc` | `nop` | Large lookup tables in shaders: run the routine that tells the GPU where a constant buffer is (it was only used in the old "legacy" mode) (arm64) |
| T023 | `0x8a774` | `0x8b374` | `891640f9` | `891e40f9` | `ldr x9, [x20, #0x28]` | `ldr x9, [x20, #0x38]` | ... for the table the compiler made (+0x38) instead of the shader's own immediate buffer (+0x28) (arm64) |
| T024 | `0x8a77c` | `0x8b37c` | `883240b9` | `2800a052` | `ldr w8, [x20, #0x30]` | `mov w8, #0x10000` | ... size 64 KB (the driver does not keep the real size) (arm64) |
| T025 | `0x8a788` | `0x8b388` | `c4038052` | `84048052` | `mov w4, #0x1e` | `mov w4, #0x24` | ... in constant buffer slot 18, where shaders built for the 650 read it, instead of 15 (the code takes twice the number: 36 instead of 30). Without this the GPU followed an old pointer: page fault and BSOD while a Minecraft world loaded (boots #226, #228) (arm64) |
| T026 | `0x8a794` | `0x8b394` | `893240b9` | `2900a052` | `ldr w9, [x20, #0x30]` | `mov w9, #0x10000` | ... size 64 KB (the driver does not keep the real size) (arm64) |
| T027 | `0x8b61c` | `0x8c21c` | `e1000054` | `1f2003d5` | `b.ne #0x8c238` | `nop` | Large lookup tables in shaders: run the routine that tells the GPU where a constant buffer is (it was only used in the old "legacy" mode) (arm64) |
| T028 | `0x8b620` | `0x8c220` | `881640f9` | `881e40f9` | `ldr x8, [x20, #0x28]` | `ldr x8, [x20, #0x38]` | ... for the table the compiler made (+0x38) instead of the shader's own immediate buffer (+0x28) (arm64) |
| T029 | `0x8b720` | `0x8c320` | `61020054` | `1f2003d5` | `b.ne #0x8c36c` | `nop` | Large lookup tables in shaders: run the routine that tells the GPU where a constant buffer is (it was only used in the old "legacy" mode) (arm64) |
| T030 | `0x8b724` | `0x8c324` | `891640f9` | `891e40f9` | `ldr x9, [x20, #0x28]` | `ldr x9, [x20, #0x38]` | ... for the table the compiler made (+0x38) instead of the shader's own immediate buffer (+0x28) (arm64) |
| T031 | `0x8b72c` | `0x8c32c` | `883240b9` | `2800a052` | `ldr w8, [x20, #0x30]` | `mov w8, #0x10000` | ... size 64 KB (the driver does not keep the real size) (arm64) |
| T032 | `0x8b738` | `0x8c338` | `c4038052` | `84048052` | `mov w4, #0x1e` | `mov w4, #0x24` | ... in constant buffer slot 18, where shaders built for the 650 read it, instead of 15 (the code takes twice the number: 36 instead of 30). Without this the GPU followed an old pointer: page fault and BSOD while a Minecraft world loaded (boots #226, #228) (arm64) |
| T033 | `0x8b744` | `0x8c344` | `893240b9` | `2900a052` | `ldr w9, [x20, #0x30]` | `mov w9, #0x10000` | ... size 64 KB (the driver does not keep the real size) (arm64) |
| T034 | `0x8dbb8` | `0x8e7b8` | `a8050037` | `1f2003d5` | `tbnz w8, #0, #0x8e86c` | `nop` | Tiling choice: Qualcomm skips its own "few or small draws -> draw directly" rules as soon as one draw blends, so a 42-vertex menu was drawn in 20 tiles with the whole picture loaded and stored. Use the rules for every pass (Minecraft Java: GPU 65 % -> 57 % at the same 60 fps) (arm64) |
| T035 | `0x90cf8` | `0x918f8` | `e1000054` | `1f2003d5` | `b.ne #0x91914` | `nop` | Large lookup tables in shaders: run the routine that tells the GPU where a constant buffer is (it was only used in the old "legacy" mode) (arm64) |
| T036 | `0x90cfc` | `0x918fc` | `881640f9` | `881e40f9` | `ldr x8, [x20, #0x28]` | `ldr x8, [x20, #0x38]` | ... for the table the compiler made (+0x38) instead of the shader's own immediate buffer (+0x28) (arm64) |
| T037 | `0x90e4c` | `0x91a4c` | `61020054` | `1f2003d5` | `b.ne #0x91a98` | `nop` | Large lookup tables in shaders: run the routine that tells the GPU where a constant buffer is (it was only used in the old "legacy" mode) (arm64) |
| T038 | `0x90e50` | `0x91a50` | `891640f9` | `891e40f9` | `ldr x9, [x20, #0x28]` | `ldr x9, [x20, #0x38]` | ... for the table the compiler made (+0x38) instead of the shader's own immediate buffer (+0x28) (arm64) |
| T039 | `0x90e58` | `0x91a58` | `883240b9` | `2800a052` | `ldr w8, [x20, #0x30]` | `mov w8, #0x10000` | ... size 64 KB (the driver does not keep the real size) (arm64) |
| T040 | `0x90e64` | `0x91a64` | `c4038052` | `84048052` | `mov w4, #0x1e` | `mov w4, #0x24` | ... in constant buffer slot 18, where shaders built for the 650 read it, instead of 15 (the code takes twice the number: 36 instead of 30). Without this the GPU followed an old pointer: page fault and BSOD while a Minecraft world loaded (boots #226, #228) (arm64) |
| T041 | `0x90e70` | `0x91a70` | `893240b9` | `2900a052` | `ldr w9, [x20, #0x30]` | `mov w9, #0x10000` | ... size 64 KB (the driver does not keep the real size) (arm64) |
| T042 | `0x91e1c` | `0x92a1c` | `e1000054` | `1f2003d5` | `b.ne #0x92a38` | `nop` | Large lookup tables in shaders: run the routine that tells the GPU where a constant buffer is (it was only used in the old "legacy" mode) (arm64) |
| T043 | `0x91e20` | `0x92a20` | `881640f9` | `881e40f9` | `ldr x8, [x20, #0x28]` | `ldr x8, [x20, #0x38]` | ... for the table the compiler made (+0x38) instead of the shader's own immediate buffer (+0x28) (arm64) |
| T044 | `0x91f10` | `0x92b10` | `61020054` | `1f2003d5` | `b.ne #0x92b5c` | `nop` | Large lookup tables in shaders: run the routine that tells the GPU where a constant buffer is (it was only used in the old "legacy" mode) (arm64) |
| T045 | `0x91f14` | `0x92b14` | `891640f9` | `891e40f9` | `ldr x9, [x20, #0x28]` | `ldr x9, [x20, #0x38]` | ... for the table the compiler made (+0x38) instead of the shader's own immediate buffer (+0x28) (arm64) |
| T046 | `0x91f1c` | `0x92b1c` | `883240b9` | `2800a052` | `ldr w8, [x20, #0x30]` | `mov w8, #0x10000` | ... size 64 KB (the driver does not keep the real size) (arm64) |
| T047 | `0x91f28` | `0x92b28` | `c4038052` | `84048052` | `mov w4, #0x1e` | `mov w4, #0x24` | ... in constant buffer slot 18, where shaders built for the 650 read it, instead of 15 (the code takes twice the number: 36 instead of 30). Without this the GPU followed an old pointer: page fault and BSOD while a Minecraft world loaded (boots #226, #228) (arm64) |
| T048 | `0x91f34` | `0x92b34` | `893240b9` | `2900a052` | `ldr w9, [x20, #0x30]` | `mov w9, #0x10000` | ... size 64 KB (the driver does not keep the real size) (arm64) |
| T049 | `0x93248` | `0x93e48` | `e1000054` | `1f2003d5` | `b.ne #0x93e64` | `nop` | Large lookup tables in shaders: run the routine that tells the GPU where a constant buffer is (it was only used in the old "legacy" mode) (arm64) |
| T050 | `0x9324c` | `0x93e4c` | `881640f9` | `881e40f9` | `ldr x8, [x20, #0x28]` | `ldr x8, [x20, #0x38]` | ... for the table the compiler made (+0x38) instead of the shader's own immediate buffer (+0x28) (arm64) |
| T051 | `0x93374` | `0x93f74` | `61020054` | `1f2003d5` | `b.ne #0x93fc0` | `nop` | Large lookup tables in shaders: run the routine that tells the GPU where a constant buffer is (it was only used in the old "legacy" mode) (arm64) |
| T052 | `0x93378` | `0x93f78` | `891640f9` | `891e40f9` | `ldr x9, [x20, #0x28]` | `ldr x9, [x20, #0x38]` | ... for the table the compiler made (+0x38) instead of the shader's own immediate buffer (+0x28) (arm64) |
| T053 | `0x93380` | `0x93f80` | `883240b9` | `2800a052` | `ldr w8, [x20, #0x30]` | `mov w8, #0x10000` | ... size 64 KB (the driver does not keep the real size) (arm64) |
| T054 | `0x9338c` | `0x93f8c` | `c4038052` | `84048052` | `mov w4, #0x1e` | `mov w4, #0x24` | ... in constant buffer slot 18, where shaders built for the 650 read it, instead of 15 (the code takes twice the number: 36 instead of 30). Without this the GPU followed an old pointer: page fault and BSOD while a Minecraft world loaded (boots #226, #228) (arm64) |
| T055 | `0x93398` | `0x93f98` | `893240b9` | `2900a052` | `ldr w9, [x20, #0x30]` | `mov w9, #0x10000` | ... size 64 KB (the driver does not keep the real size) (arm64) |
| T056 | `0x93e80` | `0x94a80` | `e1000054` | `1f2003d5` | `b.ne #0x94a9c` | `nop` | Large lookup tables in shaders: run the routine that tells the GPU where a constant buffer is (it was only used in the old "legacy" mode) (arm64) |
| T057 | `0x93e84` | `0x94a84` | `881640f9` | `881e40f9` | `ldr x8, [x20, #0x28]` | `ldr x8, [x20, #0x38]` | ... for the table the compiler made (+0x38) instead of the shader's own immediate buffer (+0x28) (arm64) |
| T058 | `0x93f64` | `0x94b64` | `61020054` | `1f2003d5` | `b.ne #0x94bb0` | `nop` | Large lookup tables in shaders: run the routine that tells the GPU where a constant buffer is (it was only used in the old "legacy" mode) (arm64) |
| T059 | `0x93f68` | `0x94b68` | `891640f9` | `891e40f9` | `ldr x9, [x20, #0x28]` | `ldr x9, [x20, #0x38]` | ... for the table the compiler made (+0x38) instead of the shader's own immediate buffer (+0x28) (arm64) |
| T060 | `0x93f70` | `0x94b70` | `883240b9` | `2800a052` | `ldr w8, [x20, #0x30]` | `mov w8, #0x10000` | ... size 64 KB (the driver does not keep the real size) (arm64) |
| T061 | `0x93f7c` | `0x94b7c` | `c4038052` | `84048052` | `mov w4, #0x1e` | `mov w4, #0x24` | ... in constant buffer slot 18, where shaders built for the 650 read it, instead of 15 (the code takes twice the number: 36 instead of 30). Without this the GPU followed an old pointer: page fault and BSOD while a Minecraft world loaded (boots #226, #228) (arm64) |
| T062 | `0x93f88` | `0x94b88` | `893240b9` | `2900a052` | `ldr w9, [x20, #0x30]` | `mov w9, #0x10000` | ... size 64 KB (the driver does not keep the real size) (arm64) |
| T063 | `0x95120` | `0x95d20` | `1fe40cb9` | `6b008052` | `str wzr, [x0, #0xce4]` | `mov w11, #3` | 3 render units instead of 2 (also makes the colour/depth cache 3 x 64 KB). The replaced store wrote 0 to memory that is already 0 (arm64) |
| T064 | `0xb02dc` | `0xb0edc` | `a1050054` | `1f2003d5` | `b.ne #0xb0f90` | `nop` | Shader compiler: let the 650 reach the next line instead of leaving the target unset (every pipeline failed with E_FAIL) (arm64) |
| T065 | `0xb02e0` | `0xb0ee0` | `08a08052` | `a8c0a052` | `mov w8, #0x500` | `mov w8, #0x6050000` | Shader compiler: build for GPU 0x6050000 (Adreno 650) (arm64) |
| T066 | `0xb02e4` | `0xb0ee4` | `68c0a072` | `1f2003d5` | `movk w8, #0x603, lsl #16` | `nop` | Shader compiler: second half of the old target number, not needed (arm64) |
| T067 | `0xc22f8` | `0xc2ef8` | `c0010054` | `0e000014` | `b.eq #0xc2f30` | `b #0xc2f30` | D3D12 video engine: start it on every chip, not only on SoC family 0x57 (SC8280XP) (arm64) |
| T068 | `0x18c470` | `0x18d070` | `5f01076b` | `0b000014` | `cmp w10, w7` | `b #0x18d09c` | Wave sizes 64 to 128 as on the other Adreno 6xx GPUs (it reported 4) (arm64ec) |
| T069 | `0x18c4ac` | `0x18d0ac` | `2a711d53` | `2a05090b` | `lsl w10, w9, #3` | `add w10, w9, w9, lsl #1` | Total wave lanes: 128 x 3 units = 384 (arm64ec) |
| T070 | `0x18c4dc` | `0x18d0dc` | `681641b9` | `09000014` | `ldr w8, [x19, #0x114]` | `b #0x18d100` | Skip settings meant for the Adreno 680/690 only (arm64ec) |
| T071 | `0x18d098` | `0x18dc98` | `c1000054` | `1f2003d5` | `b.ne #0x18dcb0` | `nop` | Reserve the colour/depth cache in tile memory on the 650 too (arm64ec) |
| T073 | `0x194c3c` | `0x19583c` | `80000054` | `1f2003d5` | `b.eq #0x19584c` | `nop` | Never compress 24-bit depth (D24S8). The driver already did this for depth that shaders can read; now always, needed for the next line (arm64ec) |
| T074 | `0x194ca8` | `0x1958a8` | `a2c64bb9` | `420d2b0a` | `ldr w2, [x21, #0xbc4]` | `bic w2, w10, w11, lsl #3` | Compressed depth also when the depth buffer was made as R32_FLOAT, which is what Mesa Dozen (Vulkan) does; D32/R32_TYPELESS already was. Only for depth buffers (arm64ec) |
| T075 | `0x194cc0` | `0x1958c0` | `eb010836` | `0f000014` | `tbz w11, #1, #0x1958fc` | `b #0x1958fc` | Second half: the list of colour formats does not apply to depth buffers (GPU 57 % -> 50 %). Checked with d3dtest/z12.c (arm64ec) |
| T076 | `0x198828` | `0x199428` | `09051f32` | `09010832` | `orr w9, w8, #6` | `orr w9, w8, #0x1000000` | SP_DBG_ECO_CNTL = 0x01200000, the value the D3D11 driver runs with (arm64ec) |
| T077 | `0x1d6b4c` | `0x1d774c` | `68000036` | `1f2003d5` | `tbz w8, #0, #0x1d7758` | `nop` | Largest tile = 1024 x 1024. The 650 was missing in the list of chips, so the limit stayed 0, every tile layout came out as 0 x 0 and tiled passes hung the GPU (Minecraft, boot #191) (arm64ec) |
| T078 | `0x1d747c` | `0x1d807c` | `08808052` | `08008052` | `mov w8, #0x400` | `mov w8, #0` | VPC_DBG_ECO_CNTL = 0x02000000 (arm64ec) |
| T079 | `0x1d74fc` | `0x1d80fc` | `09008252` | `09808252` | `mov w9, #0x1000` | `mov w9, #0x1400` | SP_CHICKEN_BITS = 0x1400 (arm64ec) |
| T080 | `0x1d7504` | `0x1d8104` | `0f008252` | `0f808252` | `mov w15, #0x1000` | `mov w15, #0x1400` | SP_CHICKEN_BITS = 0x1400 (second copy) (arm64ec) |
| T081 | `0x1d75f8` | `0x1d81f8` | `c84446b9` | `0a009052` | `ldr w8, [x6, #0x644]` | `mov w10, #0x8000` | TPL1_DBG_ECO_CNTL = 0x01008000 (low half) (arm64ec) |
| T082 | `0x1d75fc` | `0x1d81fc` | `0a010632` | `0a20a072` | `orr w10, w8, #0x4000000` | `movk w10, #0x100, lsl #16` | TPL1_DBG_ECO_CNTL = 0x01008000 (high half) (arm64ec) |
| T083 | `0x1d7728` | `0x1d8328` | `e0000054` | `6f00a052` | `b.eq #0x1d8344` | `mov w15, #0x30000` | RB_CCU_CNTL: cache size 0x30000 (3 x 64 KB) for the 650; it was 0 (arm64ec) |
| T084 | `0x1d772c` | `0x1d832c` | `48568052` | `07000014` | `mov w8, #0x2b2` | `b #0x1d8348` | RB_CCU_CNTL: skip the checks for other GPUs (arm64ec) |
| T085 | `0x1d7730` | `0x1d8330` | `080aa072 5f01086b 81000054 0f01a052 02000014` | `9f011672 2072de54 1f050071 e871de54 90f3fe17` | `movk w8, #0x50, lsl #16 ; cmp w10, w8 ; b.ne #0x1d8348 ; mov w15, #0x80000 ; b #0x1d8348` | `tst w12, #0x400 ; b.eq #0x195178 ; cmp w8, #1 ; b.hi #0x195178 ; b #0x195180` | Compressed texture arrays: keep the flags of all layers together (arm64ec), extra check in unused code |
| T086 | `0x1d9cf0` | `0x1da8f0` | `1fe40cb9` | `6b008052` | `str wzr, [x0, #0xce4]` | `mov w11, #3` | 3 render units instead of 2 (also makes the colour/depth cache 3 x 64 KB). The replaced store wrote 0 to memory that is already 0 (arm64ec) |
| T087 | `0x1dacc8` | `0x1db8c8` | `e1000054` | `1f2003d5` | `b.ne #0x1db8e4` | `nop` | Large lookup tables in shaders: run the routine that tells the GPU where a constant buffer is (it was only used in the old "legacy" mode) (arm64ec) |
| T088 | `0x1daccc` | `0x1db8cc` | `681640f9` | `681e40f9` | `ldr x8, [x19, #0x28]` | `ldr x8, [x19, #0x38]` | ... for the table the compiler made (+0x38) instead of the shader's own immediate buffer (+0x28) (arm64ec) |
| T089 | `0x1dadcc` | `0x1db9cc` | `61020054` | `1f2003d5` | `b.ne #0x1dba18` | `nop` | Large lookup tables in shaders: run the routine that tells the GPU where a constant buffer is (it was only used in the old "legacy" mode) (arm64ec) |
| T090 | `0x1dadd0` | `0x1db9d0` | `691640f9` | `691e40f9` | `ldr x9, [x19, #0x28]` | `ldr x9, [x19, #0x38]` | ... for the table the compiler made (+0x38) instead of the shader's own immediate buffer (+0x28) (arm64ec) |
| T091 | `0x1dadd8` | `0x1db9d8` | `683240b9` | `2800a052` | `ldr w8, [x19, #0x30]` | `mov w8, #0x10000` | ... size 64 KB (the driver does not keep the real size) (arm64ec) |
| T092 | `0x1dade4` | `0x1db9e4` | `c4038052` | `84048052` | `mov w4, #0x1e` | `mov w4, #0x24` | ... in constant buffer slot 18, where shaders built for the 650 read it, instead of 15 (the code takes twice the number: 36 instead of 30). Without this the GPU followed an old pointer: page fault and BSOD while a Minecraft world loaded (boots #226, #228) (arm64ec) |
| T093 | `0x1dadf0` | `0x1db9f0` | `693240b9` | `2900a052` | `ldr w9, [x19, #0x30]` | `mov w9, #0x10000` | ... size 64 KB (the driver does not keep the real size) (arm64ec) |
| T094 | `0x1db880` | `0x1dc480` | `e1000054` | `1f2003d5` | `b.ne #0x1dc49c` | `nop` | Large lookup tables in shaders: run the routine that tells the GPU where a constant buffer is (it was only used in the old "legacy" mode) (arm64ec) |
| T095 | `0x1db884` | `0x1dc484` | `681640f9` | `681e40f9` | `ldr x8, [x19, #0x28]` | `ldr x8, [x19, #0x38]` | ... for the table the compiler made (+0x38) instead of the shader's own immediate buffer (+0x28) (arm64ec) |
| T096 | `0x1db964` | `0x1dc564` | `61020054` | `1f2003d5` | `b.ne #0x1dc5b0` | `nop` | Large lookup tables in shaders: run the routine that tells the GPU where a constant buffer is (it was only used in the old "legacy" mode) (arm64ec) |
| T097 | `0x1db968` | `0x1dc568` | `691640f9` | `691e40f9` | `ldr x9, [x19, #0x28]` | `ldr x9, [x19, #0x38]` | ... for the table the compiler made (+0x38) instead of the shader's own immediate buffer (+0x28) (arm64ec) |
| T098 | `0x1db970` | `0x1dc570` | `683240b9` | `2800a052` | `ldr w8, [x19, #0x30]` | `mov w8, #0x10000` | ... size 64 KB (the driver does not keep the real size) (arm64ec) |
| T099 | `0x1db97c` | `0x1dc57c` | `c4038052` | `84048052` | `mov w4, #0x1e` | `mov w4, #0x24` | ... in constant buffer slot 18, where shaders built for the 650 read it, instead of 15 (the code takes twice the number: 36 instead of 30). Without this the GPU followed an old pointer: page fault and BSOD while a Minecraft world loaded (boots #226, #228) (arm64ec) |
| T100 | `0x1db988` | `0x1dc588` | `693240b9` | `2900a052` | `ldr w9, [x19, #0x30]` | `mov w9, #0x10000` | ... size 64 KB (the driver does not keep the real size) (arm64ec) |
| T101 | `0x1dc8cc` | `0x1dd4cc` | `e1000054` | `1f2003d5` | `b.ne #0x1dd4e8` | `nop` | Large lookup tables in shaders: run the routine that tells the GPU where a constant buffer is (it was only used in the old "legacy" mode) (arm64ec) |
| T102 | `0x1dc8d0` | `0x1dd4d0` | `681640f9` | `681e40f9` | `ldr x8, [x19, #0x28]` | `ldr x8, [x19, #0x38]` | ... for the table the compiler made (+0x38) instead of the shader's own immediate buffer (+0x28) (arm64ec) |
| T103 | `0x1dc9f8` | `0x1dd5f8` | `61020054` | `1f2003d5` | `b.ne #0x1dd644` | `nop` | Large lookup tables in shaders: run the routine that tells the GPU where a constant buffer is (it was only used in the old "legacy" mode) (arm64ec) |
| T104 | `0x1dc9fc` | `0x1dd5fc` | `691640f9` | `691e40f9` | `ldr x9, [x19, #0x28]` | `ldr x9, [x19, #0x38]` | ... for the table the compiler made (+0x38) instead of the shader's own immediate buffer (+0x28) (arm64ec) |
| T105 | `0x1dca04` | `0x1dd604` | `683240b9` | `2800a052` | `ldr w8, [x19, #0x30]` | `mov w8, #0x10000` | ... size 64 KB (the driver does not keep the real size) (arm64ec) |
| T106 | `0x1dca10` | `0x1dd610` | `c4038052` | `84048052` | `mov w4, #0x1e` | `mov w4, #0x24` | ... in constant buffer slot 18, where shaders built for the 650 read it, instead of 15 (the code takes twice the number: 36 instead of 30). Without this the GPU followed an old pointer: page fault and BSOD while a Minecraft world loaded (boots #226, #228) (arm64ec) |
| T107 | `0x1dca1c` | `0x1dd61c` | `693240b9` | `2900a052` | `ldr w9, [x19, #0x30]` | `mov w9, #0x10000` | ... size 64 KB (the driver does not keep the real size) (arm64ec) |
| T108 | `0x1dd3e0` | `0x1ddfe0` | `e1000054` | `1f2003d5` | `b.ne #0x1ddffc` | `nop` | Large lookup tables in shaders: run the routine that tells the GPU where a constant buffer is (it was only used in the old "legacy" mode) (arm64ec) |
| T109 | `0x1dd3e4` | `0x1ddfe4` | `681640f9` | `681e40f9` | `ldr x8, [x19, #0x28]` | `ldr x8, [x19, #0x38]` | ... for the table the compiler made (+0x38) instead of the shader's own immediate buffer (+0x28) (arm64ec) |
| T110 | `0x1dd45c` | `0x1de05c` | `61020054` | `1f2003d5` | `b.ne #0x1de0a8` | `nop` | Large lookup tables in shaders: run the routine that tells the GPU where a constant buffer is (it was only used in the old "legacy" mode) (arm64ec) |
| T111 | `0x1dd460` | `0x1de060` | `691640f9` | `691e40f9` | `ldr x9, [x19, #0x28]` | `ldr x9, [x19, #0x38]` | ... for the table the compiler made (+0x38) instead of the shader's own immediate buffer (+0x28) (arm64ec) |
| T112 | `0x1dd468` | `0x1de068` | `683240b9` | `2800a052` | `ldr w8, [x19, #0x30]` | `mov w8, #0x10000` | ... size 64 KB (the driver does not keep the real size) (arm64ec) |
| T113 | `0x1dd474` | `0x1de074` | `c4038052` | `84048052` | `mov w4, #0x1e` | `mov w4, #0x24` | ... in constant buffer slot 18, where shaders built for the 650 read it, instead of 15 (the code takes twice the number: 36 instead of 30). Without this the GPU followed an old pointer: page fault and BSOD while a Minecraft world loaded (boots #226, #228) (arm64ec) |
| T114 | `0x1dd480` | `0x1de080` | `693240b9` | `2900a052` | `ldr w9, [x19, #0x30]` | `mov w9, #0x10000` | ... size 64 KB (the driver does not keep the real size) (arm64ec) |
| T115 | `0x1de9f8` | `0x1df5f8` | `e1000054` | `1f2003d5` | `b.ne #0x1df614` | `nop` | Large lookup tables in shaders: run the routine that tells the GPU where a constant buffer is (it was only used in the old "legacy" mode) (arm64ec) |
| T116 | `0x1de9fc` | `0x1df5fc` | `681640f9` | `681e40f9` | `ldr x8, [x19, #0x28]` | `ldr x8, [x19, #0x38]` | ... for the table the compiler made (+0x38) instead of the shader's own immediate buffer (+0x28) (arm64ec) |
| T117 | `0x1deaec` | `0x1df6ec` | `61020054` | `1f2003d5` | `b.ne #0x1df738` | `nop` | Large lookup tables in shaders: run the routine that tells the GPU where a constant buffer is (it was only used in the old "legacy" mode) (arm64ec) |
| T118 | `0x1deaf0` | `0x1df6f0` | `691640f9` | `691e40f9` | `ldr x9, [x19, #0x28]` | `ldr x9, [x19, #0x38]` | ... for the table the compiler made (+0x38) instead of the shader's own immediate buffer (+0x28) (arm64ec) |
| T119 | `0x1deaf8` | `0x1df6f8` | `683240b9` | `2800a052` | `ldr w8, [x19, #0x30]` | `mov w8, #0x10000` | ... size 64 KB (the driver does not keep the real size) (arm64ec) |
| T120 | `0x1deb04` | `0x1df704` | `c4038052` | `84048052` | `mov w4, #0x1e` | `mov w4, #0x24` | ... in constant buffer slot 18, where shaders built for the 650 read it, instead of 15 (the code takes twice the number: 36 instead of 30). Without this the GPU followed an old pointer: page fault and BSOD while a Minecraft world loaded (boots #226, #228) (arm64ec) |
| T121 | `0x1deb10` | `0x1df710` | `693240b9` | `2900a052` | `ldr w9, [x19, #0x30]` | `mov w9, #0x10000` | ... size 64 KB (the driver does not keep the real size) (arm64ec) |
| T122 | `0x1dff0c` | `0x1e0b0c` | `e1000054` | `1f2003d5` | `b.ne #0x1e0b28` | `nop` | Large lookup tables in shaders: run the routine that tells the GPU where a constant buffer is (it was only used in the old "legacy" mode) (arm64ec) |
| T123 | `0x1dff10` | `0x1e0b10` | `681640f9` | `681e40f9` | `ldr x8, [x19, #0x28]` | `ldr x8, [x19, #0x38]` | ... for the table the compiler made (+0x38) instead of the shader's own immediate buffer (+0x28) (arm64ec) |
| T124 | `0x1e0060` | `0x1e0c60` | `61020054` | `1f2003d5` | `b.ne #0x1e0cac` | `nop` | Large lookup tables in shaders: run the routine that tells the GPU where a constant buffer is (it was only used in the old "legacy" mode) (arm64ec) |
| T125 | `0x1e0064` | `0x1e0c64` | `691640f9` | `691e40f9` | `ldr x9, [x19, #0x28]` | `ldr x9, [x19, #0x38]` | ... for the table the compiler made (+0x38) instead of the shader's own immediate buffer (+0x28) (arm64ec) |
| T126 | `0x1e006c` | `0x1e0c6c` | `683240b9` | `2800a052` | `ldr w8, [x19, #0x30]` | `mov w8, #0x10000` | ... size 64 KB (the driver does not keep the real size) (arm64ec) |
| T127 | `0x1e0078` | `0x1e0c78` | `c4038052` | `84048052` | `mov w4, #0x1e` | `mov w4, #0x24` | ... in constant buffer slot 18, where shaders built for the 650 read it, instead of 15 (the code takes twice the number: 36 instead of 30). Without this the GPU followed an old pointer: page fault and BSOD while a Minecraft world loaded (boots #226, #228) (arm64ec) |
| T128 | `0x1e0084` | `0x1e0c84` | `693240b9` | `2900a052` | `ldr w9, [x19, #0x30]` | `mov w9, #0x10000` | ... size 64 KB (the driver does not keep the real size) (arm64ec) |
| T129 | `0x1e01ec` | `0x1e0dec` | `480b0054` | `10000014` | `b.hi #0x1e0f54` | `b #0x1e0e2c` | Hardware workarounds: use the list of the Adreno 635, the closest relative; the 650 got every workaround of every GPU (arm64ec) |
| T130 | `0x1e3c18` | `0x1e4818` | `48060037` | `1f2003d5` | `tbnz w8, #0, #0x1e48e0` | `nop` | Tiling choice: Qualcomm skips its own "few or small draws -> draw directly" rules as soon as one draw blends, so a 42-vertex menu was drawn in 20 tiles with the whole picture loaded and stored. Use the rules for every pass (Minecraft Java: GPU 65 % -> 57 % at the same 60 fps) (arm64ec) |
| T131 | `0x1e6138` | `0x1e6d38` | `20128052` | `00068052` | `mov w0, #0x91` | `mov w0, #0x30` | Fill and copy D24S8 as ordinary RGBA8 (0x30) instead of the special format 0x91. With 0x91 the GPU could still apply the colour conversion of a playing video to the depth clear: 1 in 5 clears became 0x101010 and the frame stayed empty. One copy, shared by arm64 and x64 (arm64) |
| T132 | `0x1f8f2c` | `0x1f9b2c` | `a1050054` | `1f2003d5` | `b.ne #0x1f9be0` | `nop` | Shader compiler: let the 650 reach the next line instead of leaving the target unset (every pipeline failed with E_FAIL) (arm64ec) |
| T133 | `0x1f8f30` | `0x1f9b30` | `08a08052` | `a8c0a052` | `mov w8, #0x500` | `mov w8, #0x6050000` | Shader compiler: build for GPU 0x6050000 (Adreno 650) (arm64ec) |
| T134 | `0x1f8f34` | `0x1f9b34` | `68c0a072` | `1f2003d5` | `movk w8, #0x603, lsl #16` | `nop` | Shader compiler: second half of the old target number, not needed (arm64ec) |
| T135 | `0x214728` | `0x215328` | `c0010054` | `0e000014` | `b.eq #0x215360` | `b #0x215360` | D3D12 video engine: start it on every chip, not only on SoC family 0x57 (SC8280XP) (arm64ec) |

**T014** at file offset `0x7ec00`, RVA `0x7f800`: Compressed texture arrays: keep the flags of all layers together (arm64)

```
RVA       old       new       new code
0x07f800  681240b9  68aa4529  ldp w8, w10, [x19, #0x2c]
0x07f804  1f110071  1f050071  cmp w8, #1
0x07f808  440b417a  4299417a  ccmp w10, #1, #2, ls
0x07f80c  a8000054  a88ee154  b.hi #0x429e0
0x07f810  682e40b9  681240b9  ldr w8, [x19, #0x10]
0x07f814  89790f12  1f110071  cmp w8, #4
0x07f818  1f050071  400b417a  ccmp w26, #1, #0, eq
0x07f81c  89000054  69000054  b.ls #0x7f828
```

**T072** at file offset `0x194558`, RVA `0x195158`: Compressed texture arrays: keep the flags of all layers together (arm64ec)

```
RVA       old       new       new code
0x195158  681240b9  68aa4529  ldp w8, w10, [x19, #0x2c]
0x19515c  1f110071  1f050071  cmp w8, #1
0x195160  a40a417a  4299417a  ccmp w10, #1, #2, ls
0x195164  a8000054  688e2154  b.hi #0x1d8330
0x195168  682e40b9  681240b9  ldr w8, [x19, #0x10]
0x19516c  89790f12  1f110071  cmp w8, #4
0x195170  1f050071  a00a417a  ccmp w21, #1, #0, eq
0x195174  89000054  69000054  b.ls #0x195180
```

## qcdxarm64xcompiler8280.dll

### Shader compiler

| ID | File offset | RVA | Old hex | New hex | Old code | New code | What it does |
|---|---|---|---|---|---|---|---|
| P001 | `0x86eb18` | `0x86f718` | `a8060035` | `35000014` | `cbnz w8, #0x86f7ec` | `b #0x86f7ec` | Shader compiler: read the values of a structured/raw buffer one by one (the 650 returns only the first value of a joined read), arm64 copy |
| P002 | `0x1468564` | `0x1469164` | `a8060035` | `35000014` | `cbnz w8, #0x1469238` | `b #0x1469238` | Shader compiler: read the values of a structured/raw buffer one by one (the 650 returns only the first value of a joined read), arm64ec copy (x64 programs) |

## qcdx11arm32um8280.dll

### 32-bit programs (the D and P numbers name the same change in the 64-bit files)

| ID | File offset | RVA | Old hex | New hex | Old code | New code | What it does |
|---|---|---|---|---|---|---|---|
| F001 | `0x200` | `0x200` | `ac910e00` | `cc910e00` | `data` | `data` | File header: the code section now also covers the added code |
| F003 | `0x18c6e` | `0x1986e` | `33445a1e 734202ea 0308` | `d0f09dbc 00bf00bf 00bf` | `add r3, r6 ; subs r2, r3, #1 ; rsbs r3, r6, #0 ; and.w r8, r2, r3` | `b.w #0xea1ac ; nop ; nop ; nop` | First tile width tried: window width rounded up to a multiple of the step by division (the original mask only works for powers of two) (D002-D006) |
| F004 | `0x18ee0` | `0x19ae0` | `03445a1e 434202ea 0307` | `d0f06cbb 00bf00bf 00bf` | `add r3, r0 ; subs r2, r3, #1 ; rsbs r3, r0, #0 ; and.w r7, r2, r3` | `b.w #0xea1bc ; nop ; nop ; nop` | First tile width tried: window width rounded up to a multiple of the step by division (the original mask only works for powers of two) (D007-D010) |
| F005 | `0x35dc0` | `0x369c0` | `9124` | `3024` | `movs r4, #0x91` | `movs r4, #0x30` | Fill and copy D24S8 as ordinary RGBA8 (0x30) instead of the special format 0x91 (D011, D012, D036-D039) |
| F006 | `0x39a32` | `0x3a632` | `9124` | `3024` | `movs r4, #0x91` | `movs r4, #0x30` | Fill and copy D24S8 as ordinary RGBA8 (0x30) instead of the special format 0x91 (D011, D012, D036-D039) |
| F007 | `0x4259a` | `0x4319a` | `8450` | `00bf` | `str r4, [r0, r2]` | `nop` | VPC_DBG_ECO_CNTL = 0x02000000 (D013) |
| F008 | `0x425a4` | `0x431a4` | `13f0040f 01d040f8 02e0` | `4ff00073 835000bf 00bf` | `tst.w r3, #4 ; beq #0x431ae ; str.w lr, [r0, r2]` | `mov.w r3, #0x2000000 ; str r3, [r0, r2] ; nop ; nop` | VPC_DBG_ECO_CNTL = 0x02000000 (D013) |
| F009 | `0x42766` | `0x43366` | `05d0c359 2b43c351 0020bde8 f88f0020 bde8f88f` | `04d048f2 0003c0f2 0013c351 0020bde8 f88f00bf` | `beq #0x43374 ; ldr r3, [r0, r7] ; orrs r3, r5 ; str r3, [r0, r7] ; movs r0, #0 ; pop.w {r3, r4, r5, r6, r7, r8, sb, sl, fp, pc} ; movs r0, #0 ; pop.w {r3, r4, r5, r6, r7, r8, sb, sl, fp, pc}` | `beq #0x43372 ; movw r3, #0x8000 ; movt r3, #0x100 ; str r3, [r0, r7] ; movs r0, #0 ; pop.w {r3, r4, r5, r6, r7, r8, sb, sl, fp, pc} ; nop` | TPL1_DBG_ECO_CNTL = 0x01008000 (D014) |
| F011 | `0x452ac` | `0x45eac` | `08d1` | `02d1` | `bne #0x45ec0` | `bne #0x45eb4` | Same size in the RB_CCU_CNTL value (D016) |
| F012 | `0x452b4` | `0x45eb4` | `4ff48023` | `4ff44033` | `mov.w r3, #0x40000` | `mov.w r3, #0x30000` | Same size in the RB_CCU_CNTL value (D017) |
| F013 | `0x4f132` | `0x4fd32` | `7bb9` | `00bf` | `cbnz r3, #0x4fd54` | `nop` | Never compress 24-bit depth (D018) |
| F014 | `0x4f138` | `0x4fd38` | `0cd0` | `00bf` | `beq #0x4fd54` | `nop` | Never compress 24-bit depth (D018) |
| F015 | `0x53006` | `0x53c06` | `d3f89c38` | `4ff00003` | `ldr.w r3, [r3, #0x89c]` | `mov.w r3, #0` | Descriptor prefetch off: read the setting as 0 (the driver switches it on again after the start); per draw it recounted all textures, samplers and constants |
| F016 | `0x53310` | `0x53f10` | `d3f89c38` | `4ff00003` | `ldr.w r3, [r3, #0x89c]` | `mov.w r3, #0` | Descriptor prefetch off: read the setting as 0 (the driver switches it on again after the start); per draw it recounted all textures, samplers and constants |
| F017 | `0x56ec6` | `0x57ac6` | `21d1` | `13d1` | `bne #0x57b0c` | `bne #0x57af0` | Take 3 x 64 KB of tile memory for the colour/depth cache (D019) |
| F018 | `0x56ef0` | `0x57af0` | `4ff48022` | `4ff44032` | `mov.w r2, #0x40000` | `mov.w r2, #0x30000` | Take 3 x 64 KB of tile memory for the colour/depth cache (D020) |
| F019 | `0x57428` | `0x58028` | `3f4b9d42 4bd05545 75d1` | `4ff47073 a36400f0 4ab8` | `ldr r3, [pc, #0xfc] ; cmp r5, r3 ; beq #0x580c6 ; cmp r5, sl ; bne #0x5811e` | `mov.w r3, #0x3c0 ; str r3, [r4, #0x48] ; b.w #0x580c6` | Every chip that reaches this point gets the Adreno 680 feature block, largest tile width 960 (D021) |
| F020 | `0x574c6` | `0x580c6` | `0422` | `0322` | `movs r2, #4` | `movs r2, #3` | 3 render units (D021) |
| F021 | `0x57b72` | `0x58772` | `43f00053` | `43f06043` | `orr r3, r3, #0x20000000` | `orr r3, r3, #0xe0000000` | Workaround flags 29, 30, 31 in one step (D024) |
| F022 | `0x57b7c` | `0x5877c` | `43f08043` | `43f48003` | `orr r3, r3, #0x40000000` | `orr r3, r3, #0x400000` | Workaround flag 22: RB_DBG_ECO_CNTL = 0x04100000 (D025) |
| F023 | `0x57d1c` | `0x5891c` | `0a00b202` | `14008a02` | `movs r2, r1 ; lsls r2, r6, #0xa` | `movs r4, r2 ; lsls r2, r1, #0xa` | The unused 690 entry of the workaround list becomes the 650 entry: revision (D023) |
| F024 | `0x57d20` | `0x58920` | `b2025000` | `8a025000` | `lsls r2, r6, #0xa ; lsls r0, r2, #1` | `lsls r2, r1, #0xa ; lsls r0, r2, #1` | The unused 690 entry of the workaround list becomes the 650 entry: chip (D022) |
| F025 | `0x59d98` | `0x5a998` | `13f0200f 09d1` | `00f031b8 00bf` | `tst.w r3, #0x20 ; bne #0x5a9b2` | `b.w #0x5a9fe ; nop` | Cache size choice: always use the check that includes the depth cache (D027, D028) |
| F026 | `0x5e4fe` | `0x5f0fe` | `4ff0020e 40f803e0` | `0324c450 4ff0020e` | `mov.w lr, #2 ; str.w lr, [r0, r3]` | `movs r4, #3 ; str r4, [r0, r3] ; mov.w lr, #2` | Default render-unit count 2 -> 3 (D029-D032) |
| F027 | `0x685be` | `0x691be` | `13d1` | `00bf` | `bne #0x691e8` | `nop` | Compile shaders for GPU 0x6050000 (650). It was left unset, so draws had no shader (D033) |
| F028 | `0x686a4` | `0x692a4` | `00000906` | `00000506` | `movs r0, r0 ; lsls r1, r1, #0x18` | `movs r0, r0 ; lsls r5, r0, #0x18` | Compile shaders for GPU 0x6050000 (650), value (D033) |
| F029 | `0x8a3fe` | `0x8affe` | `9120` | `3020` | `movs r0, #0x91` | `movs r0, #0x30` | Fill and copy D24S8 as ordinary RGBA8 (0x30) instead of the special format 0x91 (D011, D012, D036-D039) |
| F030 | `0x99b84` | `0x9a784` | `9121` | `3021` | `movs r1, #0x91` | `movs r1, #0x30` | Fill and copy D24S8 as ordinary RGBA8 (0x30) instead of the special format 0x91 (D011, D012, D036-D039) |
| F031 | `0xa87a6` | `0xa93a6` | `9120` | `3020` | `movs r0, #0x91` | `movs r0, #0x30` | Fill and copy D24S8 as ordinary RGBA8 (0x30) instead of the special format 0x91 (D011, D012, D036-D039) |
| F032 | `0xabdaa` | `0xac9aa` | `9120` | `3020` | `movs r0, #0x91` | `movs r0, #0x30` | Fill and copy D24S8 as ordinary RGBA8 (0x30) instead of the special format 0x91 (D011, D012, D036-D039) |
| F033 | `0xac648` | `0xad248` | `9124` | `3024` | `movs r4, #0x91` | `movs r4, #0x30` | Fill and copy D24S8 as ordinary RGBA8 (0x30) instead of the special format 0x91 (D011, D012, D036-D039) |
| F035 | `0xe95ac` | `0xea1ac` | `00000000 00000000 00000000 00000000` | `3344013b b3fbf6f8 08fb06f8 2ff75ebb` | `movs r0, r0 ; movs r0, r0 ; movs r0, r0 ; movs r0, r0 ; movs r0, r0 ; movs r0, r0 ; movs r0, r0 ; movs r0, r0` | `add r3, r6 ; subs r3, #1 ; udiv r8, r3, r6 ; mul r8, r8, r6 ; b.w #0x19878` | First tile width tried: window width rounded up to a multiple of the step by division (the original mask only works for powers of two) (D002-D006) |
| F036 | `0xe95bc` | `0xea1bc` | `00000000 00000000 00000000 00000000` | `0344013b b3fbf0f7 07fb00f7 2ff78fbc` | `movs r0, r0 ; movs r0, r0 ; movs r0, r0 ; movs r0, r0 ; movs r0, r0 ; movs r0, r0 ; movs r0, r0 ; movs r0, r0` | `add r3, r0 ; subs r3, #1 ; udiv r7, r3, r0 ; mul r7, r7, r0 ; b.w #0x19aea` | First tile width tried: window width rounded up to a multiple of the step by division (the original mask only works for powers of two) (D007-D010) |

**F002** at file offset `0x18a2c`, RVA `0x1962c`: Buffers in tile memory start at multiples of 0x3000 (3 render units), by division; the mask only works for powers of two and tiled drawing hung the GPU (helper written as a loop over the 10 buffers, as in the 64-bit driver)

```
old 0e46b4688046ddf83090ddf82ca00a9d00201f469646b4b1d8f89c440023c9f80030e46a0a9ba468a56c346804fb02f404fb07f404fb03f404fb0a535a1e6b42
new 0a9c02fb03f202fb04f20b9c02fb04f20c9f00200a2542f6ff7643f200088b6843b138600c6804fb02f43444b4fbf8f404fb08001c310437013df0d1bde8f88f

ldr r4, [sp, #0x28]
mul r2, r2, r3
mul r2, r2, r4
ldr r4, [sp, #0x2c]
mul r2, r2, r4
ldr r7, [sp, #0x30]
movs r0, #0
movs r5, #0xa
movw r6, #0x2fff
movw r8, #0x3000
ldr r3, [r1, #8]
cbz r3, #0x19660
str r0, [r7]
ldr r4, [r1]
mul r4, r4, r2
add r4, r6
udiv r4, r4, r8
mla r0, r4, r8, r0
adds r1, #0x1c
adds r7, #4
subs r5, #1
bne #0x1964a
pop.w {r3, r4, r5, r6, r7, r8, sb, sl, fp, pc}
```

**F010** at file offset `0x449c4`, RVA `0x455c4`: Tile width in steps of 96 pixels (3 render units x 32) instead of 32 (D015)

```
old 02e03b6cc4f85431d4f85431202b38bf2023c4f85c31
new 00bfd4f8543103eb4303c4f85431c4f85c3100bf00bf

nop
ldr.w r3, [r4, #0x154]
add.w r3, r3, r3, lsl #1
str.w r3, [r4, #0x154]
str.w r3, [r4, #0x15c]
nop
nop
```

**F034** at file offset `0xb5266`, RVA `0xb5e66`: Decoder list: leave out profile 10 (VP8), the video firmware of this phone cannot decode it (D040)

```
old d7f83833112b09d207eb8303c3f83c83d7f838335b1cc7f8383310e0
new b8f10a0f1bd0d7f8383307eb830ecef83c830133c7f8383300f011b8

cmp.w r8, #0xa
beq #0xb5ea4
ldr.w r3, [r7, #0x338]
add.w lr, r7, r3, lsl #2
str.w r8, [lr, #0x33c]
adds r3, #1
str.w r3, [r7, #0x338]
b.w #0xb5ea4
```

## qcdxarm32compiler8280.dll

### 32-bit programs (the D and P numbers name the same change in the 64-bit files)

| ID | File offset | RVA | Old hex | New hex | Old code | New code | What it does |
|---|---|---|---|---|---|---|---|
| G001 | `0x5c631c` | `0x5c6f1c` | `002b40f0 b980` | `00bf00f0 b9b8` | `cmp r3, #0 ; bne.w #0x5c7094` | `nop ; b.w #0x5c7094` | Shader compiler: read the values of a structured/raw buffer one by one (the 650 returns only the first value of a joined read) (P001) |

## qcdx11chpeum8280.dll

### 32-bit programs (the D and P numbers name the same change in the 64-bit files)

| ID | File offset | RVA | Old hex | New hex | Old code | New code | What it does |
|---|---|---|---|---|---|---|---|
| H002 | `0x2bf50` | `0x2c950` | `ea030f4b` | `0b1b40b9` | `neg w10, w15` | `ldr w11, [x24, #0x18]` | First tile width tried: window width rounded up to a multiple of the step by division (the original mask only works for powers of two) (D002) |
| H003 | `0x2bf60` | `0x2c960` | `081b40b9` | `6b010f0b` | `ldr w8, [x24, #0x18]` | `add w11, w11, w15` | First tile width tried: window width rounded up to a multiple of the step by division (the original mask only works for powers of two) (D003) |
| H004 | `0x2bf70` | `0x2c970` | `09010f0b` | `6b050051` | `add w9, w8, w15` | `sub w11, w11, #1` | First tile width tried: window width rounded up to a multiple of the step by division (the original mask only works for powers of two) (D004) |
| H005 | `0x2bf78` | `0x2c978` | `2b050051` | `6e09cf1a` | `sub w11, w9, #1` | `udiv w14, w11, w15` | First tile width tried: window width rounded up to a multiple of the step by division (the original mask only works for powers of two) (D005) |
| H006 | `0x2bf80` | `0x2c980` | `6e010a0a` | `ce7d0f1b` | `and w14, w11, w10` | `mul w14, w14, w15` | First tile width tried: window width rounded up to a multiple of the step by division (the original mask only works for powers of two) (D006) |
| H007 | `0x2c204` | `0x2cc04` | `ea03164b` | `0b1b40b9` | `neg w10, w22` | `ldr w11, [x24, #0x18]` | First tile width tried: window width rounded up to a multiple of the step by division (the original mask only works for powers of two) (D007) |
| H008 | `0x2c214` | `0x2cc14` | `081b40b9` | `6b01160b` | `ldr w8, [x24, #0x18]` | `add w11, w11, w22` | First tile width tried: window width rounded up to a multiple of the step by division (the original mask only works for powers of two) (D008) |
| H009 | `0x2c220` | `0x2cc20` | `0901160b` | `6b050051` | `add w9, w8, w22` | `sub w11, w11, #1` | First tile width tried: window width rounded up to a multiple of the step by division (the original mask only works for powers of two) (D009) |
| H010 | `0x2c228` | `0x2cc28` | `2b050051 6c010a0a` | `6c09d61a 8c7d161b` | `sub w11, w9, #1 ; and w12, w11, w10` | `udiv w12, w11, w22 ; mul w12, w12, w22` | First tile width tried: window width rounded up to a multiple of the step by division (the original mask only works for powers of two) (D010) |
| H011 | `0x5be3c` | `0x5c83c` | `2a128052` | `0a068052` | `mov w10, #0x91` | `mov w10, #0x30` | Fill and copy D24S8 as ordinary RGBA8 (0x30) instead of the special format 0x91 (D011, D012, D036-D039) |
| H012 | `0x641a4` | `0x64ba4` | `2c128052` | `0c068052` | `mov w12, #0x91` | `mov w12, #0x30` | Fill and copy D24S8 as ordinary RGBA8 (0x30) instead of the special format 0x91 (D011, D012, D036-D039) |
| H013 | `0x75400` | `0x75e00` | `e9031f2a` | `0940a052` | `mov w9, wzr` | `mov w9, #0x2000000` | VPC_DBG_ECO_CNTL = 0x02000000 (D013) |
| H014 | `0x75640` | `0x76040` | `480140b9 09010632` | `09009052 0920a072` | `ldr w8, [x10] ; orr w9, w8, #0x4000000` | `mov w9, #0x8000 ; movk w9, #0x100, lsl #16` | TPL1_DBG_ECO_CNTL = 0x01008000 (D014) |
| H015 | `0x79994` | `0x7a394` | `1f810071 09048052 2831881a` | `0805080b e85501b9 1f2003d5` | `cmp w8, #0x20 ; mov w9, #0x20 ; csel w8, w9, w8, lo` | `add w8, w8, w8, lsl #1 ; str w8, [x15, #0x154] ; nop` | Tile width in steps of 96 pixels (3 render units x 32) instead of 32 (D015) |
| H016 | `0x7be14` | `0x7c814` | `c1000054` | `61000054` | `b.ne #0x7c82c` | `b.ne #0x7c820` | Same size in the RB_CCU_CNTL value (D016) |
| H017 | `0x7be20` | `0x7c820` | `8800a052` | `6800a052` | `mov w8, #0x40000` | `mov w8, #0x30000` | Same size in the RB_CCU_CNTL value (D017) |
| H018 | `0x8d4a8` | `0x8dea8` | `29010035 0d010034` | `1f2003d5 1f2003d5` | `cbnz w9, #0x8decc ; cbz w13, #0x8decc` | `nop ; nop` | Never compress 24-bit depth (D018) |
| H019 | `0x94f4c` | `0x9594c` | `689d48b9` | `e8031f2a` | `ldr w8, [x11, #0x89c]` | `mov w8, wzr` | Descriptor prefetch off: read the setting as 0 (the driver switches it on again after the start); per draw it recounted all textures, samplers and constants |
| H020 | `0x95508` | `0x95f08` | `689d48b9` | `e8031f2a` | `ldr w8, [x11, #0x89c]` | `mov w8, wzr` | Descriptor prefetch off: read the setting as 0 (the driver switches it on again after the start); per draw it recounted all textures, samplers and constants |
| H021 | `0x9b978` | `0x9c378` | `41030054` | `21020054` | `b.ne #0x9c3e0` | `b.ne #0x9c3bc` | Take 3 x 64 KB of tile memory for the colour/depth cache (D019) |
| H022 | `0x9b9bc` | `0x9c3bc` | `8c00a052` | `6c00a052` | `mov w12, #0x40000` | `mov w12, #0x30000` | Take 3 x 64 KB of tile memory for the colour/depth cache (D020) |
| H023 | `0x9c1fc` | `0x9cbfc` | `df01036b e0090054 df01056b 010e0054` | `64008052 08788052 a84900b9 4d000014` | `cmp w14, w3 ; b.eq #0x9cd3c ; cmp w14, w5 ; b.ne #0x9cdc8` | `mov w4, #3 ; mov w8, #0x3c0 ; str w8, [x13, #0x48] ; b #0x9cd3c` | Every chip that reaches this point gets the Adreno 680 feature block, largest tile width 960, 3 render units (D021) |
| H024 | `0x9ce30` | `0x9d830` | `49568052` | `49518052` | `mov w9, #0x2b2` | `mov w9, #0x28a` | The unused 690 entry of the workaround list becomes the 650 entry: chip (D022) |
| H025 | `0x9ce40` | `0x9d840` | `49018052 4956a072` | `89028052 4951a072` | `mov w9, #0xa ; movk w9, #0x2b2, lsl #16` | `mov w9, #0x14 ; movk w9, #0x28a, lsl #16` | The unused 690 entry of the workaround list becomes the 650 entry: revision (D023) |
| H026 | `0x9ce88` | `0x9d888` | `09010332` | `09090332` | `orr w9, w8, #0x20000000` | `orr w9, w8, #0xe0000000` | Workaround flags 29, 30, 31 in one step (D024) |
| H027 | `0x9ce98` | `0x9d898` | `09010232` | `09010a32` | `orr w9, w8, #0x40000000` | `orr w9, w8, #0x400000` | Workaround flag 22: RB_DBG_ECO_CNTL = 0x04100000 (D025) |
| H028 | `0xa1230` | `0xa1c30` | `4a022837` | `12000014` | `tbnz w10, #5, #0xa1c78` | `b #0xa1c78` | Cache size choice: always use the check that includes the depth cache (D027) |
| H029 | `0xa1288` | `0xa1c88` | `81020054` | `14000014` | `b.ne #0xa1cd8` | `b #0xa1cd8` | Cache size choice: always use the check that includes the depth cache (D028) |
| H030 | `0xa7f50` | `0xa8950` | `89238252 0900090b 47008052 270100b9` | `69008052 091c11b9 47008052 1f2003d5` | `mov w9, #0x111c ; add w9, w0, w9 ; mov w7, #2 ; str w7, [x9]` | `mov w9, #3 ; str w9, [x0, #0x111c] ; mov w7, #2 ; nop` | Default render-unit count 2 -> 3 (D029-D032) |
| H031 | `0xbb504` | `0xbbf04` | `c1020054 28c1a052` | `1f2003d5 a8c0a052` | `b.ne #0xbbf5c ; mov w8, #0x6090000` | `nop ; mov w8, #0x6050000` | Compile shaders for GPU 0x6050000 (650). It was left unset, so draws had no shader (D033) |
| H032 | `0xf8a58` | `0xf9458` | `20128052` | `00068052` | `mov w0, #0x91` | `mov w0, #0x30` | Fill and copy D24S8 as ordinary RGBA8 (0x30) instead of the special format 0x91 (D011, D012, D036-D039) |
| H033 | `0x127b50` | `0x128550` | `20128052` | `00068052` | `mov w0, #0x91` | `mov w0, #0x30` | Fill and copy D24S8 as ordinary RGBA8 (0x30) instead of the special format 0x91 (D011, D012, D036-D039) |
| H034 | `0x12f6b8` | `0x1300b8` | `20128052` | `00068052` | `mov w0, #0x91` | `mov w0, #0x30` | Fill and copy D24S8 as ordinary RGBA8 (0x30) instead of the special format 0x91 (D011, D012, D036-D039) |
| H035 | `0x13023c` | `0x130c3c` | `2a128052` | `0a068052` | `mov w10, #0x91` | `mov w10, #0x30` | Fill and copy D24S8 as ordinary RGBA8 (0x30) instead of the special format 0x91 (D011, D012, D036-D039) |

**H001** at file offset `0x2bc70`, RVA `0x2c670`: Buffers in tile memory start at multiples of 0x3000 (3 render units), by division; the mask only works for powers of two and tiled drawing hung the GPU (helper written as a loop over the 10 buffers, as in the 64-bit driver). Only registers that the original changes too: the caller relies on the others

```
RVA       old       new       new code
0x02c670  ee03002a  487c031b  mul w8, w2, w3
0x02c674  280840b9  087d041b  mul w8, w8, w4
0x02c678  00008052  087d051b  mul w8, w8, w5
0x02c67c  c8010034  e903012a  mov w9, w1
0x02c680  c89d44b9  ea03062a  mov w10, w6
0x02c684  df0000b9  4b018052  mov w11, #0xa
0x02c688  092d40b9  00008052  mov w0, #0
0x02c68c  280040b9  0d008652  mov w13, #0x3000
0x02c690  2a0940b9  2c0940b9  ldr w12, [x9, #8]
0x02c694  097d021b  ec000034  cbz w12, #0x2c6b0
0x02c698  4d4940b9  400100b9  str w0, [x10]
0x02c69c  2a7d031b  2c0140b9  ldr w12, [x9]
0x02c6a0  4b7d041b  8c35081b  madd w12, w12, w8, w13
0x02c6a4  e9030d4b  8c050051  sub w12, w12, #1
0x02c6a8  6835051b  8c09cd1a  udiv w12, w12, w13
0x02c6ac  0c050051  80010d1b  madd w0, w12, w13, w0
0x02c6b0  8001090a  29710011  add w9, w9, #0x1c
0x02c6b4  282440b9  4a110011  add w10, w10, #4
0x02c6b8  e8010034  6b050071  subs w11, w11, #1
0x02c6bc  c89d44b9  a1feff54  b.ne #0x2c690
0x02c6c0  c00400b9  c0035fd6  ret
```

**H036** at file offset `0x1479a0`, RVA `0x1483a0`: Decoder list: leave out profile 10 (VP8), the video firmware of this phone cannot decode it (D040)

```
RVA       old       new       new code
0x1483a0  683a43b9  9f2a0071  cmp w20, #0xa
0x1483a4  1f450071  a0020054  b.eq #0x1483f8
0x1483a8  02010054  683a43b9  ldr w8, [x19, #0x338]
0x1483ac  083d0311  093d0311  add w9, w8, #0xcf
0x1483b0  690a080b  690a090b  add w9, w19, w9, lsl #2
0x1483b4  340100b9  340100b9  str w20, [x9]
0x1483b8  6a3a43b9  08050011  add w8, w8, #1
0x1483bc  48050011  683a03b9  str w8, [x19, #0x338]
0x1483c0  683a03b9  0e000014  b #0x1483f8
0x1483c4  0d000014  1f2003d5  nop
```

## qcdxchpecompiler8280.dll

### 32-bit programs (the D and P numbers name the same change in the 64-bit files)

| ID | File offset | RVA | Old hex | New hex | Old code | New code | What it does |
|---|---|---|---|---|---|---|---|
| J001 | `0x8aade4` | `0x8ab7e4` | `c8010035` | `0e000014` | `cbnz w8, #0x8ab81c` | `b #0x8ab81c` | Shader compiler: read the values of a structured/raw buffer one by one (the 650 returns only the first value of a joined read) (P001) |

## qcdx12arm32um8280.dll

### 32-bit programs (the D and P numbers name the same change in the 64-bit files)

| ID | File offset | RVA | Old hex | New hex | Old code | New code | What it does |
|---|---|---|---|---|---|---|---|
| M001 | `0x208` | `0x208` | `9cf11000` | `c8f11000` | `data` | `data` | File header: the code section now also covers the added code |
| M002 | `0xb038` | `0xbc38` | `12d0` | `12e0` | `beq #0xbc60` | `b #0xbc60` | Start the D3D12 video engine on every chip, not only on SoC family 0x57 (SC8280XP) |
| M003 | `0x3455e` | `0x3515e` | `8a42` | `05e0` | `cmp r2, r1` | `b #0x3516c` | Wave sizes 64 to 128, 128 x 3 = 384 lanes in total, without the settings meant for the Adreno 680/690 only |
| M004 | `0x34572` | `0x35172` | `eb68d3f8 9830db00` | `4ff4c073 00bf00bf` | `ldr r3, [r5, #0xc] ; ldr.w r3, [r3, #0x98] ; lsls r3, r3, #3` | `mov.w r3, #0x180 ; nop ; nop` | Wave sizes 64 to 128, 128 x 3 = 384 lanes in total, without the settings meant for the Adreno 680/690 only |
| M005 | `0x3459e` | `0x3519e` | `8242` | `0fe0` | `cmp r2, r0` | `b #0x351c0` | Wave sizes 64 to 128, 128 x 3 = 384 lanes in total, without the settings meant for the Adreno 680/690 only |
| M006 | `0x35a0a` | `0x3660a` | `07e0` | `00bf` | `b #0x3661c` | `nop` | Largest tile = 1024 x 1024; it stayed 0 and tiled drawing hung the GPU |
| M007 | `0x3619c` | `0x36d9c` | `43f48053` | `43f4a053` | `orr r3, r3, #0x1000` | `orr r3, r3, #0x1400` | SP_CHICKEN_BITS = 0x1400 |
| M008 | `0x36290` | `0x36e90` | `d4f8cc33 1343` | `46ea0003 1b01` | `ldr.w r3, [r4, #0x3cc] ; orrs r3, r2` | `orr.w r3, r6, r0 ; lsls r3, r3, #4` | TPL1_DBG_ECO_CNTL = 0x01008000 (r6 = 0x100000, r0 = 0x800) |
| M009 | `0x3631c` | `0x36f1c` | `00040002` | `00000002` | `lsls r0, r0, #0x10 ; lsls r0, r0, #8` | `movs r0, r0 ; lsls r0, r0, #8` | VPC_DBG_ECO_CNTL = 0x02000000 |
| M010 | `0x3636c` | `0x36f6c` | `1c4b9c42 05d0` | `4ff44035 07e0` | `ldr r3, [pc, #0x70] ; cmp r4, r3 ; beq #0x36f7e` | `mov.w r5, #0x30000 ; b #0x36f82` | RB_CCU_CNTL: cache size 0x30000 (3 x 64 KB) |
| M011 | `0x62ff8` | `0x63bf8` | `43f00603` | `43f08073` | `orr r3, r3, #6` | `orr r3, r3, #0x1000000` | SP_DBG_ECO_CNTL = 0x01200000 |
| M012 | `0x6c88a` | `0x6d48a` | `2369042b` | `a2f089be` | `ldr r3, [r4, #0x10] ; cmp r3, #4` | `b.w #0x1101a0` | Compressed texture arrays: keep the flags of all layers together (not for video formats) |
| M013 | `0x6cd98` | `0x6d998` | `0bd0` | `00bf` | `beq #0x6d9b2` | `nop` | Never compress 24-bit depth |
| M014 | `0x6ce00` | `0x6da00` | `d8f8c42b` | `21eac602` | `ldr.w r2, [r8, #0xbc4]` | `bic.w r2, r1, r6, lsl #3` | Compressed depth also for depth buffers made as R32_FLOAT |
| M015 | `0x6ce22` | `0x6da22` | `48d0` | `48e0` | `beq #0x6dab6` | `b #0x6dab6` | Compressed depth also for depth buffers made as R32_FLOAT |
| M016 | `0x732c6` | `0x73ec6` | `0ad1` | `00bf` | `bne #0x73ede` | `nop` | Reserve the colour/depth cache in tile memory on the 650 too |
| M017 | `0x743f6` | `0x74ff6` | `9120` | `3020` | `movs r0, #0x91` | `movs r0, #0x30` | Fill and copy D24S8 as ordinary RGBA8 (0x30) instead of the special format 0x91 |
| M018 | `0x765a4` | `0x771a4` | `68d8` | `0ee0` | `bhi #0x77278` | `b #0x771c4` | Hardware workarounds: use the list of the Adreno 635, the closest relative |
| M019 | `0x77de6` | `0x789e6` | `08d1` | `00bf` | `bne #0x789fa` | `nop` | Large lookup tables in shaders: point the GPU at the table the compiler made (+0x38, 64 KB, constant buffer slot 18) |
| M020 | `0x77de8` | `0x789e8` | `d5e90a23` | `d5e90e23` | `ldrd r2, r3, [r5, #0x28]` | `ldrd r2, r3, [r5, #0x38]` | Large lookup tables in shaders: point the GPU at the table the compiler made (+0x38, 64 KB, constant buffer slot 18) |
| M021 | `0x77e3e` | `0x78a3e` | `07d1` | `00bf` | `bne #0x78a50` | `nop` | Large lookup tables in shaders: point the GPU at the table the compiler made (+0x38, 64 KB, constant buffer slot 18) |
| M022 | `0x78878` | `0x79478` | `09d1` | `00bf` | `bne #0x7948e` | `nop` | Large lookup tables in shaders: point the GPU at the table the compiler made (+0x38, 64 KB, constant buffer slot 18) |
| M023 | `0x7887a` | `0x7947a` | `d5e90a23` | `d5e90e23` | `ldrd r2, r3, [r5, #0x28]` | `ldrd r2, r3, [r5, #0x38]` | Large lookup tables in shaders: point the GPU at the table the compiler made (+0x38, 64 KB, constant buffer slot 18) |
| M024 | `0x78942` | `0x79542` | `21d1` | `00bf` | `bne #0x79588` | `nop` | Large lookup tables in shaders: point the GPU at the table the compiler made (+0x38, 64 KB, constant buffer slot 18) |
| M025 | `0x78944` | `0x79544` | `d5e90a12` | `d5e90e12` | `ldrd r1, r2, [r5, #0x28]` | `ldrd r1, r2, [r5, #0x38]` | Large lookup tables in shaders: point the GPU at the table the compiler made (+0x38, 64 KB, constant buffer slot 18) |
| M026 | `0x7894e` | `0x7954e` | `2b6b` | `0123` | `ldr r3, [r5, #0x30]` | `movs r3, #1` | Large lookup tables in shaders: point the GPU at the table the compiler made (+0x38, 64 KB, constant buffer slot 18) |
| M027 | `0x78956` | `0x79556` | `1b09` | `1b03` | `lsrs r3, r3, #4` | `lsls r3, r3, #0xc` | Large lookup tables in shaders: point the GPU at the table the compiler made (+0x38, 64 KB, constant buffer slot 18) |
| M028 | `0x789e8` | `0x795e8` | `0f806c00` | `12806c00` | `strh r7, [r1] ; lsls r4, r5, #1` | `strh r2, [r2] ; lsls r4, r5, #1` | Large lookup tables in shaders: point the GPU at the table the compiler made (+0x38, 64 KB, constant buffer slot 18) |
| M029 | `0x7a72c` | `0x7b32c` | `39d1` | `00bf` | `bne #0x7b3a2` | `nop` | Tiling choice: use the "few or small draws -> draw directly" rules for every pass |
| M030 | `0x7cdd8` | `0x7d9d8` | `09d1` | `00bf` | `bne #0x7d9ee` | `nop` | Large lookup tables in shaders: point the GPU at the table the compiler made (+0x38, 64 KB, constant buffer slot 18) |
| M031 | `0x7cdda` | `0x7d9da` | `d5e90a23` | `d5e90e23` | `ldrd r2, r3, [r5, #0x28]` | `ldrd r2, r3, [r5, #0x38]` | Large lookup tables in shaders: point the GPU at the table the compiler made (+0x38, 64 KB, constant buffer slot 18) |
| M032 | `0x7cf34` | `0x7db34` | `21d1` | `00bf` | `bne #0x7db7a` | `nop` | Large lookup tables in shaders: point the GPU at the table the compiler made (+0x38, 64 KB, constant buffer slot 18) |
| M033 | `0x7cf36` | `0x7db36` | `d5e90a12` | `d5e90e12` | `ldrd r1, r2, [r5, #0x28]` | `ldrd r1, r2, [r5, #0x38]` | Large lookup tables in shaders: point the GPU at the table the compiler made (+0x38, 64 KB, constant buffer slot 18) |
| M034 | `0x7cf40` | `0x7db40` | `2b6b` | `0123` | `ldr r3, [r5, #0x30]` | `movs r3, #1` | Large lookup tables in shaders: point the GPU at the table the compiler made (+0x38, 64 KB, constant buffer slot 18) |
| M035 | `0x7cf48` | `0x7db48` | `1b09` | `1b03` | `lsrs r3, r3, #4` | `lsls r3, r3, #0xc` | Large lookup tables in shaders: point the GPU at the table the compiler made (+0x38, 64 KB, constant buffer slot 18) |
| M036 | `0x7cfd8` | `0x7dbd8` | `0f807000` | `12807000` | `strh r7, [r1] ; lsls r0, r6, #1` | `strh r2, [r2] ; lsls r0, r6, #1` | Large lookup tables in shaders: point the GPU at the table the compiler made (+0x38, 64 KB, constant buffer slot 18) |
| M037 | `0x7daf8` | `0x7e6f8` | `09d1` | `00bf` | `bne #0x7e70e` | `nop` | Large lookup tables in shaders: point the GPU at the table the compiler made (+0x38, 64 KB, constant buffer slot 18) |
| M038 | `0x7dafa` | `0x7e6fa` | `d5e90a23` | `d5e90e23` | `ldrd r2, r3, [r5, #0x28]` | `ldrd r2, r3, [r5, #0x38]` | Large lookup tables in shaders: point the GPU at the table the compiler made (+0x38, 64 KB, constant buffer slot 18) |
| M039 | `0x7dbb2` | `0x7e7b2` | `07d1` | `00bf` | `bne #0x7e7c4` | `nop` | Large lookup tables in shaders: point the GPU at the table the compiler made (+0x38, 64 KB, constant buffer slot 18) |
| M040 | `0x7e8ce` | `0x7f4ce` | `09d1` | `00bf` | `bne #0x7f4e4` | `nop` | Large lookup tables in shaders: point the GPU at the table the compiler made (+0x38, 64 KB, constant buffer slot 18) |
| M041 | `0x7e8d0` | `0x7f4d0` | `d5e90a23` | `d5e90e23` | `ldrd r2, r3, [r5, #0x28]` | `ldrd r2, r3, [r5, #0x38]` | Large lookup tables in shaders: point the GPU at the table the compiler made (+0x38, 64 KB, constant buffer slot 18) |
| M042 | `0x7e992` | `0x7f592` | `21d1` | `00bf` | `bne #0x7f5d8` | `nop` | Large lookup tables in shaders: point the GPU at the table the compiler made (+0x38, 64 KB, constant buffer slot 18) |
| M043 | `0x7e994` | `0x7f594` | `d5e90a12` | `d5e90e12` | `ldrd r1, r2, [r5, #0x28]` | `ldrd r1, r2, [r5, #0x38]` | Large lookup tables in shaders: point the GPU at the table the compiler made (+0x38, 64 KB, constant buffer slot 18) |
| M044 | `0x7e99e` | `0x7f59e` | `2b6b` | `0123` | `ldr r3, [r5, #0x30]` | `movs r3, #1` | Large lookup tables in shaders: point the GPU at the table the compiler made (+0x38, 64 KB, constant buffer slot 18) |
| M045 | `0x7e9a6` | `0x7f5a6` | `1b09` | `1b03` | `lsrs r3, r3, #4` | `lsls r3, r3, #0xc` | Large lookup tables in shaders: point the GPU at the table the compiler made (+0x38, 64 KB, constant buffer slot 18) |
| M046 | `0x7ea38` | `0x7f638` | `0f807400` | `12807400` | `strh r7, [r1] ; lsls r4, r6, #1` | `strh r2, [r2] ; lsls r4, r6, #1` | Large lookup tables in shaders: point the GPU at the table the compiler made (+0x38, 64 KB, constant buffer slot 18) |
| M047 | `0x7f198` | `0x7fd98` | `09d1` | `00bf` | `bne #0x7fdae` | `nop` | Large lookup tables in shaders: point the GPU at the table the compiler made (+0x38, 64 KB, constant buffer slot 18) |
| M048 | `0x7f19a` | `0x7fd9a` | `d5e90a23` | `d5e90e23` | `ldrd r2, r3, [r5, #0x28]` | `ldrd r2, r3, [r5, #0x38]` | Large lookup tables in shaders: point the GPU at the table the compiler made (+0x38, 64 KB, constant buffer slot 18) |
| M049 | `0x7f24c` | `0x7fe4c` | `07d1` | `00bf` | `bne #0x7fe5e` | `nop` | Large lookup tables in shaders: point the GPU at the table the compiler made (+0x38, 64 KB, constant buffer slot 18) |
| M050 | `0x801ae` | `0x80dae` | `c0f8d47c` | `4ff00305` | `str.w r7, [r0, #0xcd4]` | `mov.w r5, #3` | 3 render units instead of 2; the replaced store wrote 0 to memory that is already 0 |
| M051 | `0x806e4` | `0x812e4` | `d0e90a64` | `d0e90e64` | `ldrd r6, r4, [r0, #0x28]` | `ldrd r6, r4, [r0, #0x38]` | Large lookup tables in shaders: point the GPU at the table the compiler made (+0x38, 64 KB, constant buffer slot 18) |
| M052 | `0x806f0` | `0x812f0` | `036b` | `0123` | `ldr r3, [r0, #0x30]` | `movs r3, #1` | Large lookup tables in shaders: point the GPU at the table the compiler made (+0x38, 64 KB, constant buffer slot 18) |
| M053 | `0x806f8` | `0x812f8` | `1b09` | `1b03` | `lsrs r3, r3, #4` | `lsls r3, r3, #0xc` | Large lookup tables in shaders: point the GPU at the table the compiler made (+0x38, 64 KB, constant buffer slot 18) |
| M054 | `0x80756` | `0x81356` | `1e21` | `2421` | `movs r1, #0x1e` | `movs r1, #0x24` | Large lookup tables in shaders: point the GPU at the table the compiler made (+0x38, 64 KB, constant buffer slot 18) |
| M055 | `0x96d00` | `0x97900` | `29d1` | `00bf` | `bne #0x97956` | `nop` | Compile shaders for GPU 0x6050000 (650). It was left unset |
| M056 | `0x96e94` | `0x97a94` | `00050306` | `00000506` | `lsls r0, r0, #0x14 ; lsls r3, r0, #0x18` | `movs r0, r0 ; lsls r5, r0, #0x18` | Compile shaders for GPU 0x6050000 (650), value |

**M057** at file offset `0x10f5a0`, RVA `0x1101a0`: Compressed texture arrays: keep the flags of all layers together (not for video formats), the check

```
old 00000000000000000000000000000000000000000000000000000000000000000000000000000000
new e36a012b0ed8236b012b03d912f4806f08d005e02369042b02d1009b012b01d85df7a6b95df76ab9

ldr r3, [r4, #0x2c]
cmp r3, #1
bhi #0x1101c4
ldr r3, [r4, #0x30]
cmp r3, #1
bls #0x1101b4
tst.w r2, #0x400
beq #0x1101c4
b #0x1101c0
ldr r3, [r4, #0x10]
cmp r3, #4
bne #0x1101c0
ldr r3, [sp]
cmp r3, #1
bhi #0x1101c4
b.w #0x6d510
b.w #0x6d49c
```

## qcdx12chpeum8280.dll

### 32-bit programs (the D and P numbers name the same change in the 64-bit files)

| ID | File offset | RVA | Old hex | New hex | Old code | New code | What it does |
|---|---|---|---|---|---|---|---|
| N001 | `0x42588` | `0x42f88` | `5f010e6b` | `0b000014` | `cmp w10, w14` | `b #0x42fb4` | Wave sizes 64 to 128, 128 x 3 = 384 lanes in total, without the settings meant for the Adreno 680/690 only |
| N002 | `0x425c4` | `0x42fc4` | `2a711d53` | `2a05090b` | `lsl w10, w9, #3` | `add w10, w9, w9, lsl #1` | Wave sizes 64 to 128, 128 x 3 = 384 lanes in total, without the settings meant for the Adreno 680/690 only |
| N003 | `0x425f4` | `0x42ff4` | `680e41b9` | `09000014` | `ldr w8, [x19, #0x10c]` | `b #0x43018` | Wave sizes 64 to 128, 128 x 3 = 384 lanes in total, without the settings meant for the Adreno 680/690 only |
| N004 | `0x43d38` | `0x44738` | `68000036` | `1f2003d5` | `tbz w8, #0, #0x44744` | `nop` | Largest tile = 1024 x 1024; it stayed 0 and tiled drawing hung the GPU |
| N005 | `0x445c8` | `0x44fc8` | `08808052` | `08008052` | `mov w8, #0x400` | `mov w8, #0` | VPC_DBG_ECO_CNTL = 0x02000000 |
| N006 | `0x44648` | `0x45048` | `09008252` | `09808252` | `mov w9, #0x1000` | `mov w9, #0x1400` | SP_CHICKEN_BITS = 0x1400 |
| N007 | `0x44650` | `0x45050` | `0d008252` | `0d808252` | `mov w13, #0x1000` | `mov w13, #0x1400` | SP_CHICKEN_BITS = 0x1400 (second copy) |
| N008 | `0x44744` | `0x45144` | `e8cd43b9 0a010632` | `0a009052 0a20a072` | `ldr w8, [x15, #0x3cc] ; orr w10, w8, #0x4000000` | `mov w10, #0x8000 ; movk w10, #0x100, lsl #16` | TPL1_DBG_ECO_CNTL = 0x01008000 |
| N009 | `0x44870` | `0x45270` | `e0000054 48568052` | `6d00a052 07000014` | `b.eq #0x4528c ; mov w8, #0x2b2` | `mov w13, #0x30000 ; b #0x45290` | RB_CCU_CNTL: cache size 0x30000 (3 x 64 KB) |
| N010 | `0x44878` | `0x45278` | `080aa072 5f01086b 81000054 0d01a052 02000014` | `9f011672 c0612054 1f050071 88612054 0d030114` | `movk w8, #0x50, lsl #16 ; cmp w10, w8 ; b.ne #0x45290 ; mov w13, #0x80000 ; b #0x45290` | `tst w12, #0x400 ; b.eq #0x85eb4 ; cmp w8, #1 ; b.hi #0x85eb4 ; b #0x85ebc` | Compressed texture arrays: keep the flags of all layers together (not for video formats), the check, in unused code |
| N011 | `0x79450` | `0x79e50` | `09051f32` | `09010832` | `orr w9, w8, #6` | `orr w9, w8, #0x1000000` | SP_DBG_ECO_CNTL = 0x01200000 |
| N013 | `0x85b4c` | `0x8654c` | `80000054` | `1f2003d5` | `b.eq #0x8655c` | `nop` | Never compress 24-bit depth |
| N014 | `0x85bb8` | `0x865b8` | `62c64bb9` | `420d2b0a` | `ldr w2, [x19, #0xbc4]` | `bic w2, w10, w11, lsl #3` | Compressed depth also for depth buffers made as R32_FLOAT |
| N015 | `0x85bd0` | `0x865d0` | `eb010836` | `0f000014` | `tbz w11, #1, #0x8660c` | `b #0x8660c` | Compressed depth also for depth buffers made as R32_FLOAT |
| N016 | `0x8e1a8` | `0x8eba8` | `c1000054` | `1f2003d5` | `b.ne #0x8ebc0` | `nop` | Reserve the colour/depth cache in tile memory on the 650 too |
| N017 | `0x8edb8` | `0x8f7b8` | `20128052` | `00068052` | `mov w0, #0x91` | `mov w0, #0x30` | Fill and copy D24S8 as ordinary RGBA8 (0x30) instead of the special format 0x91 |
| N018 | `0x91a0c` | `0x9240c` | `480b0054` | `10000014` | `b.hi #0x92574` | `b #0x9244c` | Hardware workarounds: use the list of the Adreno 635, the closest relative |
| N019 | `0x93a28` | `0x94428` | `e1000054 681640f9` | `1f2003d5 681e40f9` | `b.ne #0x94444 ; ldr x8, [x19, #0x28]` | `nop ; ldr x8, [x19, #0x38]` | Large lookup tables in shaders: point the GPU at the table the compiler made (+0x38, 64 KB, constant buffer slot 18) |
| N020 | `0x93aa4` | `0x944a4` | `81020054 691640f9` | `1f2003d5 691e40f9` | `b.ne #0x944f4 ; ldr x9, [x19, #0x28]` | `nop ; ldr x9, [x19, #0x38]` | Large lookup tables in shaders: point the GPU at the table the compiler made (+0x38, 64 KB, constant buffer slot 18) |
| N021 | `0x93ab0` | `0x944b0` | `683240b9 46008052 c4038052` | `2800a052 46008052 84048052` | `ldr w8, [x19, #0x30] ; mov w6, #2 ; mov w4, #0x1e` | `mov w8, #0x10000 ; mov w6, #2 ; mov w4, #0x24` | Large lookup tables in shaders: point the GPU at the table the compiler made (+0x38, 64 KB, constant buffer slot 18) |
| N022 | `0x93ac8` | `0x944c8` | `693240b9` | `2900a052` | `ldr w9, [x19, #0x30]` | `mov w9, #0x10000` | Large lookup tables in shaders: point the GPU at the table the compiler made (+0x38, 64 KB, constant buffer slot 18) |
| N023 | `0x948e4` | `0x952e4` | `e1000054 681640f9` | `1f2003d5 681e40f9` | `b.ne #0x95300 ; ldr x8, [x19, #0x28]` | `nop ; ldr x8, [x19, #0x38]` | Large lookup tables in shaders: point the GPU at the table the compiler made (+0x38, 64 KB, constant buffer slot 18) |
| N024 | `0x949e8` | `0x953e8` | `81020054 691640f9` | `1f2003d5 691e40f9` | `b.ne #0x95438 ; ldr x9, [x19, #0x28]` | `nop ; ldr x9, [x19, #0x38]` | Large lookup tables in shaders: point the GPU at the table the compiler made (+0x38, 64 KB, constant buffer slot 18) |
| N025 | `0x949f4` | `0x953f4` | `683240b9 46008052 c4038052` | `2800a052 46008052 84048052` | `ldr w8, [x19, #0x30] ; mov w6, #2 ; mov w4, #0x1e` | `mov w8, #0x10000 ; mov w6, #2 ; mov w4, #0x24` | Large lookup tables in shaders: point the GPU at the table the compiler made (+0x38, 64 KB, constant buffer slot 18) |
| N026 | `0x94a0c` | `0x9540c` | `693240b9` | `2900a052` | `ldr w9, [x19, #0x30]` | `mov w9, #0x10000` | Large lookup tables in shaders: point the GPU at the table the compiler made (+0x38, 64 KB, constant buffer slot 18) |
| N027 | `0x96e1c` | `0x9781c` | `a8050037` | `1f2003d5` | `tbnz w8, #0, #0x978d0` | `nop` | Tiling choice: use the "few or small draws -> draw directly" rules for every pass |
| N028 | `0x99e80` | `0x9a880` | `e1000054 681640f9` | `1f2003d5 681e40f9` | `b.ne #0x9a89c ; ldr x8, [x19, #0x28]` | `nop ; ldr x8, [x19, #0x38]` | Large lookup tables in shaders: point the GPU at the table the compiler made (+0x38, 64 KB, constant buffer slot 18) |
| N029 | `0x9a080` | `0x9aa80` | `81020054 691640f9` | `1f2003d5 691e40f9` | `b.ne #0x9aad0 ; ldr x9, [x19, #0x28]` | `nop ; ldr x9, [x19, #0x38]` | Large lookup tables in shaders: point the GPU at the table the compiler made (+0x38, 64 KB, constant buffer slot 18) |
| N030 | `0x9a08c` | `0x9aa8c` | `683240b9 46008052 c4038052` | `2800a052 46008052 84048052` | `ldr w8, [x19, #0x30] ; mov w6, #2 ; mov w4, #0x1e` | `mov w8, #0x10000 ; mov w6, #2 ; mov w4, #0x24` | Large lookup tables in shaders: point the GPU at the table the compiler made (+0x38, 64 KB, constant buffer slot 18) |
| N031 | `0x9a0a4` | `0x9aaa4` | `693240b9` | `2900a052` | `ldr w9, [x19, #0x30]` | `mov w9, #0x10000` | Large lookup tables in shaders: point the GPU at the table the compiler made (+0x38, 64 KB, constant buffer slot 18) |
| N032 | `0x9b094` | `0x9ba94` | `e1000054 681640f9` | `1f2003d5 681e40f9` | `b.ne #0x9bab0 ; ldr x8, [x19, #0x28]` | `nop ; ldr x8, [x19, #0x38]` | Large lookup tables in shaders: point the GPU at the table the compiler made (+0x38, 64 KB, constant buffer slot 18) |
| N033 | `0x9b18c` | `0x9bb8c` | `81020054 691640f9` | `1f2003d5 691e40f9` | `b.ne #0x9bbdc ; ldr x9, [x19, #0x28]` | `nop ; ldr x9, [x19, #0x38]` | Large lookup tables in shaders: point the GPU at the table the compiler made (+0x38, 64 KB, constant buffer slot 18) |
| N034 | `0x9b198` | `0x9bb98` | `683240b9 46008052 c4038052` | `2800a052 46008052 84048052` | `ldr w8, [x19, #0x30] ; mov w6, #2 ; mov w4, #0x1e` | `mov w8, #0x10000 ; mov w6, #2 ; mov w4, #0x24` | Large lookup tables in shaders: point the GPU at the table the compiler made (+0x38, 64 KB, constant buffer slot 18) |
| N035 | `0x9b1b0` | `0x9bbb0` | `693240b9` | `2900a052` | `ldr w9, [x19, #0x30]` | `mov w9, #0x10000` | Large lookup tables in shaders: point the GPU at the table the compiler made (+0x38, 64 KB, constant buffer slot 18) |
| N036 | `0x9c420` | `0x9ce20` | `e1000054 681640f9` | `1f2003d5 681e40f9` | `b.ne #0x9ce3c ; ldr x8, [x19, #0x28]` | `nop ; ldr x8, [x19, #0x38]` | Large lookup tables in shaders: point the GPU at the table the compiler made (+0x38, 64 KB, constant buffer slot 18) |
| N037 | `0x9c54c` | `0x9cf4c` | `61020054 691640f9` | `1f2003d5 691e40f9` | `b.ne #0x9cf98 ; ldr x9, [x19, #0x28]` | `nop ; ldr x9, [x19, #0x38]` | Large lookup tables in shaders: point the GPU at the table the compiler made (+0x38, 64 KB, constant buffer slot 18) |
| N038 | `0x9c558` | `0x9cf58` | `683240b9 46008052 c4038052` | `2800a052 46008052 84048052` | `ldr w8, [x19, #0x30] ; mov w6, #2 ; mov w4, #0x1e` | `mov w8, #0x10000 ; mov w6, #2 ; mov w4, #0x24` | Large lookup tables in shaders: point the GPU at the table the compiler made (+0x38, 64 KB, constant buffer slot 18) |
| N039 | `0x9c570` | `0x9cf70` | `693240b9` | `2900a052` | `ldr w9, [x19, #0x30]` | `mov w9, #0x10000` | Large lookup tables in shaders: point the GPU at the table the compiler made (+0x38, 64 KB, constant buffer slot 18) |
| N040 | `0x9cf8c` | `0x9d98c` | `e1000054 681640f9` | `1f2003d5 681e40f9` | `b.ne #0x9d9a8 ; ldr x8, [x19, #0x28]` | `nop ; ldr x8, [x19, #0x38]` | Large lookup tables in shaders: point the GPU at the table the compiler made (+0x38, 64 KB, constant buffer slot 18) |
| N041 | `0x9d070` | `0x9da70` | `81020054 691640f9` | `1f2003d5 691e40f9` | `b.ne #0x9dac0 ; ldr x9, [x19, #0x28]` | `nop ; ldr x9, [x19, #0x38]` | Large lookup tables in shaders: point the GPU at the table the compiler made (+0x38, 64 KB, constant buffer slot 18) |
| N042 | `0x9d07c` | `0x9da7c` | `683240b9 46008052 c4038052` | `2800a052 46008052 84048052` | `ldr w8, [x19, #0x30] ; mov w6, #2 ; mov w4, #0x1e` | `mov w8, #0x10000 ; mov w6, #2 ; mov w4, #0x24` | Large lookup tables in shaders: point the GPU at the table the compiler made (+0x38, 64 KB, constant buffer slot 18) |
| N043 | `0x9d094` | `0x9da94` | `693240b9` | `2900a052` | `ldr w9, [x19, #0x30]` | `mov w9, #0x10000` | Large lookup tables in shaders: point the GPU at the table the compiler made (+0x38, 64 KB, constant buffer slot 18) |
| N044 | `0x9e210` | `0x9ec10` | `1fd40cb9` | `6b008052` | `str wzr, [x0, #0xcd4]` | `mov w11, #3` | 3 render units instead of 2; the replaced store wrote 0 to memory that is already 0 |
| N045 | `0xb9ed4` | `0xba8d4` | `a1050054 08a08052 68c0a072` | `1f2003d5 a8c0a052 1f2003d5` | `b.ne #0xba988 ; mov w8, #0x500 ; movk w8, #0x603, lsl #16` | `nop ; mov w8, #0x6050000 ; nop` | Compile shaders for GPU 0x6050000 (650). It was left unset |
| N046 | `0xcea5c` | `0xcf45c` | `c0010054` | `0e000014` | `b.eq #0xcf494` | `b #0xcf494` | Start the D3D12 video engine on every chip, not only on SoC family 0x57 (SC8280XP) |

**N012** at file offset `0x85494`, RVA `0x85e94`: Compressed texture arrays: keep the flags of all layers together (not for video formats)

```
RVA       old       new       new code
0x085e94  681240b9  68aa4529  ldp w8, w10, [x19, #0x2c]
0x085e98  1f110071  1f050071  cmp w8, #1
0x085e9c  640b417a  4299417a  ccmp w10, #1, #2, ls
0x085ea0  a8000054  c89edf54  b.hi #0x45278
0x085ea4  682e40b9  681240b9  ldr w8, [x19, #0x10]
0x085ea8  89790f12  1f110071  cmp w8, #4
0x085eac  1f050071  600b417a  ccmp w27, #1, #0, eq
0x085eb0  89000054  69000054  b.ls #0x85ebc
```

## qcdxkmbase8280.bin

### SMMU

| ID | File offset | Old hex | New hex | What it does |
|---|---|---|---|---|
| A001 | `0x2d7` | `04` | `03` | GMU page table: SMMU context type 4 -> 3 (Adreno 650) |
| A002 | `0x5da` | `e49a0736e8782d45af500cff78b2f1ca` | `00000000000000000000000000000000` | Rotator/crypto engine: no SMMU (does not exist here; the driver waited 30 s for it) |
| A003 | `0xaa9` | `e49a0736e8782d45af500cff78b2f1ca` | `00000000000000000000000000000000` | Rotator/crypto engine: no SMMU (does not exist here; the driver waited 30 s for it) |

### Speed table

| ID | File offset | Old hex | New hex | What it does |
|---|---|---|---|---|
| A004 | `0x1754b` | `0600000000000000` | `0000000000000000` | Default speed step: 6 -> 0 |
| A005 | `0x17557` | `0600000000000000` | `0000000000000000` | Default speed step: 6 -> 0 |
| A006 | `0x1757e` | `8090202900000000` | `c0e8fc2200000000` | Step 0 speed: 690 -> 587 MHz |
| A007 | `0x175b2` | `a001000000000000` | `0001000000000000` | Step 0 voltage level: 416 -> 256 |
| A008 | `0x175be` | `fd5f2c8800000000` | `fd5f2b8000000000` | Step 0 ACD (voltage droop) setting: 0x882c5ffd -> 0x802b5ffd |
| A009 | `0x1762d` | `c0810a2700000000` | `d8e4fc2200000000` | Step 1 speed: 655 -> 586.999 MHz |
| A010 | `0x17661` | `8001000000000000` | `0001000000000000` | Step 1 voltage level: 384 -> 256 |
| A011 | `0x1766d` | `fd5f2c8800000000` | `fd5f2b8000000000` | Step 1 ACD (voltage droop) setting: 0x882c5ffd -> 0x802b5ffd |
| A012 | `0x176dc` | `00a0252600000000` | `f0e0fc2200000000` | Step 2 speed: 640 -> 586.998 MHz |
| A013 | `0x17710` | `4001000000000000` | `0001000000000000` | Step 2 voltage level: 320 -> 256 |
| A014 | `0x1771c` | `fd5f2c8800000000` | `fd5f2b8000000000` | Step 2 ACD (voltage droop) setting: 0x882c5ffd -> 0x802b5ffd |
| A015 | `0x1778b` | `80d31e2400000000` | `40dd4a1f00000000` | Step 3 speed: 606 -> 525 MHz |
| A016 | `0x177bf` | `0001000000000000` | `e000000000000000` | Step 3 voltage level: 256 -> 224 |
| A017 | `0x177cb` | `fd5f2e8800000000` | `fd5f2b8000000000` | Step 3 ACD (voltage droop) setting: 0x882e5ffd -> 0x802b5ffd |
| A018 | `0x1783a` | `c08e9a2000000000` | `80ce341d00000000` | Step 4 speed: 547 -> 490 MHz |
| A019 | `0x1786e` | `e000000000000000` | `c000000000000000` | Step 4 voltage level: 224 -> 192 |
| A020 | `0x1787a` | `fd5f2e8800000000` | `fd5f2ba000000000` | Step 4 ACD (voltage droop) setting: 0x882e5ffd -> 0xa02b5ffd |
| A021 | `0x178e9` | `0065cd1d00000000` | `0048521a00000000` | Step 5 speed: 500 -> 441.6 MHz |
| A022 | `0x1791d` | `c000000000000000` | `9000000000000000` | Step 5 voltage level: 192 -> 144 |
| A023 | `0x17929` | `fd5f2e8800000000` | `fd5f2ba000000000` | Step 5 ACD (voltage droop) setting: 0x882e5ffd -> 0xa02b5ffd |
| A024 | `0x17998` | `801a701800000000` | `0084d71700000000` | Step 6 speed: 410 -> 400 MHz |
| A025 | `0x179d8` | `fd5f2f8800000000` | `fd5f2ba000000000` | Step 6 ACD (voltage droop) setting: 0x882f5ffd -> 0xa02b5ffd |
| A026 | `0x17a47` | `80df171000000000` | `40ee2d1200000000` | Step 7 speed: 270 -> 305 MHz |
| A027 | `0x17a87` | `fd5f2f8800000000` | `fd5f2ba000000000` | Step 7 ACD (voltage droop) setting: 0x882f5ffd -> 0xa02b5ffd |
| A028 | `0x17bf7` | `0700000000000000` | `0300000000000000` | Default memory bandwidth step: 7 -> 3 |
| A029 | `0x17c03` | `0700000000000000` | `0300000000000000` | Default memory bandwidth step: 7 -> 3 |

## qcdxkmbase8280_54.bin

### SMMU

| ID | File offset | Old hex | New hex | What it does |
|---|---|---|---|---|
| B001 | `0x2d7` | `04` | `03` | GMU page table: SMMU context type 4 -> 3 (Adreno 650) |
| B002 | `0x5da` | `e49a0736e8782d45af500cff78b2f1ca` | `00000000000000000000000000000000` | Rotator/crypto engine: no SMMU (does not exist here; the driver waited 30 s for it) |
| B003 | `0xaa9` | `e49a0736e8782d45af500cff78b2f1ca` | `00000000000000000000000000000000` | Rotator/crypto engine: no SMMU (does not exist here; the driver waited 30 s for it) |

### Speed table

| ID | File offset | Old hex | New hex | What it does |
|---|---|---|---|---|
| B004 | `0x1754b` | `0200000000000000` | `0000000000000000` | Default speed step: 2 -> 0 |
| B005 | `0x17557` | `0200000000000000` | `0000000000000000` | Default speed step: 2 -> 0 |
| B006 | `0x1757e` | `c08e9a2000000000` | `c0e8fc2200000000` | Step 0 speed: 547 -> 587 MHz |
| B007 | `0x175b2` | `e000000000000000` | `0001000000000000` | Step 0 voltage level: 224 -> 256 |
| B008 | `0x175be` | `fd5f2e8800000000` | `fd5f2b8000000000` | Step 0 ACD (voltage droop) setting: 0x882e5ffd -> 0x802b5ffd |
| B009 | `0x1762d` | `0065cd1d00000000` | `80ce341d00000000` | Step 1 speed: 500 -> 490 MHz |
| B010 | `0x1766d` | `fd5f2e8800000000` | `fd5f2ba000000000` | Step 1 ACD (voltage droop) setting: 0x882e5ffd -> 0xa02b5ffd |
| B011 | `0x176dc` | `801a701800000000` | `0084d71700000000` | Step 2 speed: 410 -> 400 MHz |
| B012 | `0x1771c` | `fd5f2f8800000000` | `fd5f2ba000000000` | Step 2 ACD (voltage droop) setting: 0x882f5ffd -> 0xa02b5ffd |
| B013 | `0x1778b` | `80df171000000000` | `40ee2d1200000000` | Step 3 speed: 270 -> 305 MHz |
| B014 | `0x177cb` | `fd5f2f8800000000` | `fd5f2ba000000000` | Step 3 ACD (voltage droop) setting: 0x882f5ffd -> 0xa02b5ffd |
| B015 | `0x1793b` | `0700000000000000` | `0300000000000000` | Default memory bandwidth step: 7 -> 3 |
| B016 | `0x17947` | `0700000000000000` | `0300000000000000` | Default memory bandwidth step: 7 -> 3 |

## qcdxkmbase8280_75.bin

### SMMU

| ID | File offset | Old hex | New hex | What it does |
|---|---|---|---|---|
| C001 | `0x2d7` | `04` | `03` | GMU page table: SMMU context type 4 -> 3 (Adreno 650) |
| C002 | `0x5da` | `e49a0736e8782d45af500cff78b2f1ca` | `00000000000000000000000000000000` | Rotator/crypto engine: no SMMU (does not exist here; the driver waited 30 s for it) |
| C003 | `0xaa9` | `e49a0736e8782d45af500cff78b2f1ca` | `00000000000000000000000000000000` | Rotator/crypto engine: no SMMU (does not exist here; the driver waited 30 s for it) |

### Speed table

| ID | File offset | Old hex | New hex | What it does |
|---|---|---|---|---|
| C004 | `0x1754b` | `0700000000000000` | `0000000000000000` | Default speed step: 7 -> 0 |
| C005 | `0x17557` | `0700000000000000` | `0000000000000000` | Default speed step: 7 -> 0 |
| C006 | `0x1757e` | `40e71e2d00000000` | `c0e8fc2200000000` | Step 0 speed: 757 -> 587 MHz |
| C007 | `0x175b2` | `b001000000000000` | `0001000000000000` | Step 0 voltage level: 432 -> 256 |
| C008 | `0x175be` | `fd5f2c8800000000` | `fd5f2b8000000000` | Step 0 ACD (voltage droop) setting: 0x882c5ffd -> 0x802b5ffd |
| C009 | `0x1762d` | `8090202900000000` | `d8e4fc2200000000` | Step 1 speed: 690 -> 586.999 MHz |
| C010 | `0x17661` | `a001000000000000` | `0001000000000000` | Step 1 voltage level: 416 -> 256 |
| C011 | `0x1766d` | `fd5f2c8800000000` | `fd5f2b8000000000` | Step 1 ACD (voltage droop) setting: 0x882c5ffd -> 0x802b5ffd |
| C012 | `0x176dc` | `c0810a2700000000` | `f0e0fc2200000000` | Step 2 speed: 655 -> 586.998 MHz |
| C013 | `0x17710` | `8001000000000000` | `0001000000000000` | Step 2 voltage level: 384 -> 256 |
| C014 | `0x1771c` | `fd5f2c8800000000` | `fd5f2b8000000000` | Step 2 ACD (voltage droop) setting: 0x882c5ffd -> 0x802b5ffd |
| C015 | `0x1778b` | `00a0252600000000` | `08ddfc2200000000` | Step 3 speed: 640 -> 586.997 MHz |
| C016 | `0x177bf` | `4001000000000000` | `0001000000000000` | Step 3 voltage level: 320 -> 256 |
| C017 | `0x177cb` | `fd5f2c8800000000` | `fd5f2b8000000000` | Step 3 ACD (voltage droop) setting: 0x882c5ffd -> 0x802b5ffd |
| C018 | `0x1783a` | `80d31e2400000000` | `40dd4a1f00000000` | Step 4 speed: 606 -> 525 MHz |
| C019 | `0x1786e` | `0001000000000000` | `e000000000000000` | Step 4 voltage level: 256 -> 224 |
| C020 | `0x1787a` | `fd5f2e8800000000` | `fd5f2b8000000000` | Step 4 ACD (voltage droop) setting: 0x882e5ffd -> 0x802b5ffd |
| C021 | `0x178e9` | `c08e9a2000000000` | `80ce341d00000000` | Step 5 speed: 547 -> 490 MHz |
| C022 | `0x1791d` | `e000000000000000` | `c000000000000000` | Step 5 voltage level: 224 -> 192 |
| C023 | `0x17929` | `fd5f2e8800000000` | `fd5f2ba000000000` | Step 5 ACD (voltage droop) setting: 0x882e5ffd -> 0xa02b5ffd |
| C024 | `0x17998` | `0065cd1d00000000` | `0048521a00000000` | Step 6 speed: 500 -> 441.6 MHz |
| C025 | `0x179cc` | `c000000000000000` | `9000000000000000` | Step 6 voltage level: 192 -> 144 |
| C026 | `0x179d8` | `fd5f2e8800000000` | `fd5f2ba000000000` | Step 6 ACD (voltage droop) setting: 0x882e5ffd -> 0xa02b5ffd |
| C027 | `0x17a47` | `801a701800000000` | `0084d71700000000` | Step 7 speed: 410 -> 400 MHz |
| C028 | `0x17a87` | `fd5f2f8800000000` | `fd5f2ba000000000` | Step 7 ACD (voltage droop) setting: 0x882f5ffd -> 0xa02b5ffd |
| C029 | `0x17af6` | `80df171000000000` | `40ee2d1200000000` | Step 8 speed: 270 -> 305 MHz |
| C030 | `0x17b36` | `fd5f2f8800000000` | `fd5f2ba000000000` | Step 8 ACD (voltage droop) setting: 0x882f5ffd -> 0xa02b5ffd |
| C031 | `0x17ca6` | `0700000000000000` | `0300000000000000` | Default memory bandwidth step: 7 -> 3 |
| C032 | `0x17cb2` | `0700000000000000` | `0300000000000000` | Default memory bandwidth step: 7 -> 3 |

## qcdxkmext8280_QRD.bin

### SMMU

| ID | File offset | Old hex | New hex | What it does |
|---|---|---|---|---|
| E001 | `0x6a0` | `e49a0736e8782d45af500cff78b2f1ca` | `12c733989232fb4fb0f42bd20e1f7f66` | SMMU of the adapter: SC8280XP display SMMU -> GPU SMMU (the only one qcsmmu8250 offers) |

## qcsmmu8250.sys

### SMMU driver

| ID | File offset | RVA | Old hex | New hex | Old code | New code | What it does |
|---|---|---|---|---|---|---|---|
| S002 | `0x1adec` | `0x1b9ec` | `35ddff97` | `1d000014` | `bl #0x12ec0` | `b #0x1ba60` | Skip the sparse-texture (PRR) register, whose write hangs the CPU here; report success |
| S003 | `0x2cae8` | `0x2d6e8` | `60030054` | `1b000014` | `b.eq #0x2d754` | `b #0x2d754` | Allow reserving GPU addresses before the page table is attached, as qcdx8280 does |
| S004 | `0x3dde8` | `0x3e9e8` | `150140b9` | `15008052` | `ldr w21, [x8]` | `mov w21, #0` | Do not read the chip ID at the SC8180X address (bugcheck 0x124 on SM8250); report "unknown chip" |

**S001** at file offset `0x11cc0`, RVA `0x128c0`: Attaching a page table (write of TCR2) now also writes the memory types MAIR0 = 0x774447E4 and MAIR1 = 0xEFFFF4FF. The driver writes them only once, before the last GPU power-up, so they were random. Type 4 is 0xFF instead of Qualcomm's 0x4F: SM8250 only checks the CPU caches for that type, so no manual cache flushing is needed

```
RVA       old       new       new code
0x0128c0  fd7bbea9  084040b9  ldr w8, [x0, #0x40]
0x0128c4  fd030091  0801210b  add w8, w8, w1, uxtb
0x0128c8  e00f00f9  092848f9  ldr x9, [x0, #0x1050]
0x0128cc  281c0053  2931088b  add x9, x9, x8, lsl #12
0x0128d0  e8430039  8afc8852  mov w10, #0x47e4
0x0128d4  e21700b9  8ae8ae72  movk w10, #0x7744, lsl #16
0x0128d8  e80f40f9  eb9f9e52  mov w11, #0xf4ff
0x0128dc  08a10091  ebffbd72  movk w11, #0xefff, lsl #16
0x0128e0  08610091  9f3f03d5  dsb sy
0x0128e4  e9434039  2a3900b9  str w10, [x9, #0x38]
0x0128e8  e903092a  2b3d00b9  str w11, [x9, #0x3c]
0x0128ec  080140b9  221100b9  str w2, [x9, #0x10]
0x0128f0  0101090b  9f3f03d5  dsb sy
0x0128f4  e90f40f9  c0035fd6  ret
```

## qcdx8280.inf

```diff
- DriverVer = 07/16/2025,30.0.4375.5500
+ DriverVer = 12/25/2026,30.0.4375.5667

+ QCDX.Files.Zap = 12

+ a650_zap.mdt = 0,,
+ a650_zap.b00 = 0,,
+ a650_zap.b01 = 0,,
+ a650_zap.b02 = 0,,

+ qcdxkmext8280_QRD.bin            = 0,,

- qcdxwsaum.img                          = 0,,

+ %QC_Device_Umi% = QCDX_Inst_Base, ACPI\VEN_QCOM&DEV_253A&SUBSYS_MTP08250
+ %QC_Device_Umi% = QCDX_Inst_Base, ACPI\VEN_QCOM&DEV_253A

- CopyFiles    = QCDX.Files.NTarm_13,QCDX.Files.NTarm_11,QCDX.Files.NTarm_10,QCDX.Files.NTarm_10_2,QCDX.Files.NTarm_10_3, QCDX.Files.NTarm_13_base
- AddReg       = QCDX_SoftwareDeviceSettings, QCDX_MftRegistration, QCDX_AcpiConfig
+ CopyFiles    = QCDX.Files.NTarm_13,QCDX.Files.NTarm_11,QCDX.Files.NTarm_10,QCDX.Files.NTarm_10_2,QCDX.Files.NTarm_10_3, QCDX.Files.NTarm_13_base, QCDX.Files.Zap
+ AddReg       = QCDX_SoftwareDeviceSettings, QCDX_MftRegistration, QCDX_AcpiConfig, QCDX_UmiA650Settings

+ AddReg        = QCDX_UmiService

- HKR,, UserModeDriverNameWow,       %REG_MULTI_SZ%, <>,                      qcdx11x86um8280.dll,         qcdx11x86um8280.dll,         qcdx12x86um8280.dll
- HKR,, UserModeDriverNameWow2,      %REG_MULTI_SZ%, <>,                      %13%\qcdx11arm32um8280.dll,  %13%\qcdx11arm32um8280.dll,  %13%\qcdx12arm32um8280.dll
+ HKR,, UserModeDriverNameWow, %REG_MULTI_SZ%, <>, %13%\qcdx11chpeum8280.dll, %13%\qcdx11chpeum8280.dll, %13%\qcdx12chpeum8280.dll
+ HKR,, UserModeDriverNameWow2, %REG_MULTI_SZ%, <>, %13%\qcdx11arm32um8280.dll, %13%\qcdx11arm32um8280.dll, %13%\qcdx12arm32um8280.dll

+ qcdxkmext8280_QRD.bin

- qcdxwsaum.img

+ QC_Device_Umi = "Qualcomm(R) Adreno(TM) 650 Mobile GPU"

- QC_Device      = "Qualcomm(R) Adreno(TM) 8cx Gen 3 GPU"
- QC_Device_Gen3 = "Qualcomm(R) Adreno(TM) 8cx Gen 3"
- ServiceName    = "Qualcomm(R) Adreno(TM) 8cx Gen 3 GPU"
+ QC_Device      = "Qualcomm(R) Adreno(TM) 650 Mobile GPU"
+ QC_Device_Gen3 = "Qualcomm(R) Adreno(TM) 650 Mobile GPU"
+ ServiceName    = "Qualcomm(R) Adreno(TM) 650 Mobile GPU"

+ [QCDX_UmiA650Settings]
+ HKR,, AcpiExtFile,              %REG_SZ%,    %13%\qcdxkmext8280_QRD.bin
+ HKR,, DDRHighestBankBit,        %REG_DWORD%, 16
+ HKR,, GmemSize,                 %REG_DWORD%, 0x00120000
+ HKR,, DisableMacroTiledPrimary, %REG_DWORD%, 1
+ HKR,, DisableGmuACD,            %REG_DWORD%, 1
+ HKR,, UBWCEnable,               %REG_DWORD%, 0
+ [QCDX_UmiService]
+ HKR,, UmiFailedStarts, %REG_DWORD%, 0
+ [QCDX.Files.Zap]
+ a650_zap.mdt
+ a650_zap.b00
+ a650_zap.b01
+ a650_zap.b02
```

Meaning of the new settings: use the extension file, memory layout for this phone's RAM, 1152 KB tile memory, no tiled desktop surface, no ACD, no compressed surfaces. The two hardware lines make Windows match this driver to the GPU that our UEFI describes.

## Known limits of revision 5667

- Direct3D 11 is patched for ARM64, x64, 32-bit ARM and x86 programs (32-bit since revision 5621). Tested: 27 drawing features per type and an Aquarium-like scene, pictures identical to the ARM64 driver. 32-bit programs (x86 and ARM32) have Direct3D 12 since revision 5625/5626.
- Direct3D 12 is on again since revision 5588 (ARM64 and x64 programs, feature level 12_1). Tested: own test programs in all drawing modes Minecraft Bedrock (menu 90 fps on 5614; a world with Vibrant Visuals was last tested on an older revision) and Minecraft Java 26.4.1 through Mesa Dozen (Vulkan). Not tested: other games, tiled resources.
- New in 5614 (Direct3D 12 only): passes with few or small draws are drawn directly even if they blend, and depth buffers created as R32_FLOAT are compressed. Minecraft Java at the same place: 70 -> 78 fps without a limit, GPU load 65-72 % -> 49 % at 60 fps.
- 24-bit depth buffers (D24S8) are not compressed, which costs some memory bandwidth. Reason: see the D24S8 patches.
- Hardware video decoding: H.264 is tested from 360p to 4096x2160 through Direct3D 11 (Edge), and 1080p and 4K through Direct3D 12, where all 17 pictures of the test were byte-identical to a software decoder. Not tested: 8K, interlaced video, other programs that decode through Direct3D 12. Edge's own Direct3D 12 decoder is off by default; when forced on, it refused at 1080p and used the CPU. H.265 is not offered: the first picture is right, later ones are partly green. VP9 and VP8 run on the CPU, because the signed video firmware of this phone cannot decode them for Windows. The Adreno 650 has no AV1 decoder.
- Hardware video encoding: offered since revision 5645 (the Camera app records with it). The patches to the encoder plugin files (`qcvidenc*mfth*8280.dll`) are not in this list; they are made by `vidbridge/patch-mftenc.py`. `qcdxx86compiler8280.dll` in the built package is a copy of `qcdxchpecompiler8280.dll`.
- System cache (LLCC): the driver uses slices 11 and 12. `qcsyscache` must switch them on before the GPU starts.
- GPU speed (since 5624): our code measures how busy the GPU is and asks Qualcomm's function at 0x358D08 for a step between 305 and 587 MHz; the power controller sets the voltage to match. While the picture is changing it asks for the top step (since 5661). The GPU powers down when idle.
- A GPU hang no longer ends in a blue screen (since 5620): the GPU restarts and the desktop stays. Tested with 12 provoked and real hangs, all recovered. The program that caused it loses its picture.
