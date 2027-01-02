# qcdx8280 (Adreno 690) to Adreno 650: every patch

Qualcomm's Windows driver `qcdx8280` 30.0.4375.5500 is made for the Adreno 690 in the SC8280XP. These are all the changes that make it run on the Adreno 650 of the Xiaomi Mi 10 (umi, SM8250). This list matches revision @@REV@@.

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
