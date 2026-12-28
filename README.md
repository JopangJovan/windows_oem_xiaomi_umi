# Windows Driver pack for Xiaomi Mi 10 (`umi`)

This repository contains driver binary files and sources for **Xiaomi Mi 10 (`umi`, Qualcomm Snapdragon 865 / SM8250)**.
All driver binary files form a board support package to be used on a Xiaomi Mi 10 (`umi`) device to provide hardware support for the Windows 11 ARM64 operating system.

These driver files are not perfect, typos may exist, feel free to file an issue on GitHub in case you found any.

## Hardware Support

Everything in `Drivers/` is the exact set that runs on the phone (2026-12-28).

| Feature                | Notes | Status |
|:-----------------------|:------|:------:|
| ⌨️ Side buttons        |       | ✅ |
| ♋ Cellular Calls       |       | ❌ |
| ♋ Cellular Data        |       | ❌ |
| ♋ Cellular Texts       |       | ❌ |
| ♋ Wifi                 |       | ✅ |
| 📦 UFS                  |       | ✅ |
| 🔵 Bluetooth            |       | ✅ |
| 🎆 GPU                  |       | ✅ |
| 🔋 Battery              |       | ✅ |
| 📌 GPS                  |       | ❌ |
| 🪵 USB                  |       | ✅ |
| 🔊 Audio                |       | ✅ |
| 🧭 Sensor               |       | ✅ |
| 🛡️ TPM                 | Not possible: Xiaomi's firmware has none | ❌ |
| 👆 Touch                |       | ✅ |
| 🔌 Charge               |       | ✅ |
| 📳 Vibration motor      |       | ✅ |
| 🔦 LED                  |       | ❌ |
| 📸 Camera Flash         |       | ❌ |
| 🏷️ NFC                 |       | ❌ |
| 📸 Camera               |       | ❌ |
| 🧬 Fingerprint scanner  |       | ❌ |

### Detailed status

#### 🔊 Audio

| Feature                 | Notes                                                     | Status |
|:------------------------|:----------------------------------------------------------|:------:|
| 🔉 Audio Speaker         |                                                           | ✅ |
| 🔉 Handset Speaker       |                                                           | ✅ |
| 🎙️ Internal Top Mic     | One of the two microphones works, not known yet which one | ❔ |
| 🎙️ Internal Bottom Mic  | One of the two microphones works, not known yet which one | ❔ |

#### 🧭 Sensors

| Feature          | Notes    | Status |
|:-----------------|:---------|:------:|
| 🧭 Accelerometer  |          | ✅ |
| 🧭 Gyroscope      |          | ✅ |
| 🧭 Light sensor   |          | ✅ |
| 🧭 Magnetometer   |          | ✅ |
| 🧭 Proximity      | Untested | ⚠️ |
| 🧭 Compass        |          | ✅ |
| 🧭 Gravity        |          | ✅ |
| 🧭 Barometer      |          | ✅ |
| 🧭 Hall           |          | ✅ |
| 🧭 Temperature    |          | ✅ |

#### 🎆 GPU

| Feature               | Notes | Status |
|:----------------------|:------|:------:|
| 📲 Brightness control  |       | ✅ |
| 🎆 X64 simulation      |       | ✅ |

#### ✨ Mi 10 specials

| Feature                     | Notes                                            | Status |
|:----------------------------|:-------------------------------------------------|:------:|
| 🧠 NPU (Hexagon 698)         | Runs our test programs, no driver to install yet | ⚠️ |
| 🖥️ 90 Hz AMOLED             |                                                  | ✅ |
| 🎮 DirectX 12                |                                                  | ✅ |
| 🌈 HDR                       |                                                  | ❌ |
| 📡 5G                        |                                                  | ❌ |
| ⚡ USB-PD fast charging      | Works at 5 V, 9 V is untested                    | ⚠️ |
| 🔋 Wireless charging         | Under 2 W so far, the battery still drains       | ⚠️ |
| 🔄 Reverse wireless charging |                                                  | ❌ |
| 📺 IR blaster                |                                                  | ❌ |

The GPU driver (`Drivers/GPU`) is Qualcomm's Adreno 690 driver, patched for the Adreno 650, with our own display code in the same file.

### Qualcomm SoC drivers (`Drivers/SoC`)

| Folder | What it is | Changed? |
|---|---|---|
| `qcabd`, `qcscm`, `qctree`, `qcspmi`, `qcpmic`, `qcpmicgpio`, `qcgpi` | From the Kona (SM8250) BSP | No, only signed with our test certificate |
| `qcsyscache` | System cache | INF data only: this phone's cache sizes |
| `qci2c-ext` | Extension INF for `qci2c` | Settings only |
| `qcgpio`, `qci2c` | GPIO and I2C | **Patched** |
| `qcsmmu-gpu`, `qcsmmu-main` | GPU SMMU and main SMMU | **Patched**, with INFs for this phone |
| `qcpil` | Firmware loader | Own INF for this phone, driver code unchanged |
| `qcpep` | Power | Built from the open source QualcommPEP by NikkaGames, with changes for this phone |

These are test-signed files. Patched files are not official Qualcomm drivers. What was changed, instruction by instruction: [GPU](Source/QualcommGPU/patcher/PATCHES.md), and the scripts in `Source/SoC`.

## Before you install

- **UEFI:** you need an image built from the current [Mu-Silicium](https://github.com/JopangJovan/Mu-Silicium) (`umiPkg`), which has the matching ACPI tables and bus setup. `Platform/ACPI` is a copy of these tables. The build also needs the UEFI firmware files of this phone: after you have cloned Mu-Silicium with its submodules, copy `Platform/UEFI/Binaries/umi` from here to `Mu-Silicium/Binaries/umi`. With an older UEFI image, touch, vibration, battery, sensors and GPU will not work.
- **Video firmware:** `Drivers/GPU/qcvss8280.mbn` is not included. It is the `venus` firmware of your own phone (modem partition, `/dev/block/by-name/modem`, folder `image`): join `venus.mdt` and `venus.b*` with `Source/QualcommGPU/build/join_mdt.py`. The driver catalog only accepts the same firmware version (SHA-256 `d401a204799ab10a3f13ac1bf01ed4116f88cb6d845e4f8acce070f2778e9102`).
- **Audio Firmware**: Copy your phone's stock ADSP firmware (`adsp.mdt`, `adsp.b00`..`adsp.b18`) and CS35L41 firmware/calibration (`cs35l41-dsp1-spk-prot-revb2.wmfw`, `cs35l41-dsp1-spk-prot-revb2.bin`, `cs35l41-dsp1-spk-prot-RCV-revb2.bin`, `cs35l41_cal.bin`, `cs35l41_cal_right.bin`) to `C:\Windows\System32\drivers\umi-audio\`.
- **Sensor Firmware & Registry**: Copy your phone's stock SLPI firmware (`slpi.mdt`, `slpi.b00`..`slpi.b19`) to `C:\Windows\System32\drivers\umi-sensors\` and your phone's `/mnt/vendor/persist/sensors/` + `/vendor/etc/sensors/sns_reg_config` + `/vendor/etc/sensors/config/*.json` to `C:\Windows\System32\drivers\umi-sensors\persist_sensors\`.
- **Haptics Firmware**: Copy `Firmware/haptics/aw8697_haptic.bin` to `C:\Windows\System32\drivers\umi-haptics\aw8697_haptic.bin`.

## Known limits

- The GPU always runs at 587 MHz, and a GPU hang ends in a blue screen.
- 32-bit programs still get the unpatched Adreno 690 Direct3D files.
- AV1 video is decoded by the CPU. There is no hardware encoding.
- No TPM: it would have to run inside the phone's TrustZone, which only accepts firmware signed by Xiaomi, and Xiaomi's firmware has none.
- Wireless charging gave at most 1.8 W in tests (6 V, 0.28 A), less than the phone uses with the screen on. Above that it stalled; a fix is being tested. More than about 4 W would need the protocol of the receiver chip, which is not done.
- The NPU has no driver to install: Qualcomm's link driver in the Kona BSP (`qcglink8250`) uses the signal registers and interrupts of the older SM8150 and has no support for the ones of the SM8250. It also always takes over the links to the sound and sensor DSPs.

## Sources

| Folder | Contents |
|---|---|
| `Source/QualcommGPU` | GPU patches (list, patcher script), our display and power code, test programs |
| `Source/SoC` | Patch and build scripts of the Qualcomm SoC drivers |
| `Source/Audio`, `Battery`, `Bluetooth`, `Haptics`, `Sensors`, `Touch` | Our own drivers |
| `Source/GPU`, `Source/Buttons` | Old drivers, no longer used |

The build scripts are published as they are and expect our build folder layout.

## Copyright, License, Disclaimers and end user license agreement

**Below notice must be present in all redistributed portions of this software**

Please see [LICENSE](LICENSE.md)

## Installing manually

For preserving charset encoding, please checkout with using:

```
git clone -c core.autocrlf=false https://github.com/JopangJovan/windows_oem_xiaomi_umi
```

Then run `install-all.bat` as Administrator on Windows 11 ARM64 (with `bcdedit /set testsigning on`). If an older version of the GPU driver is running, it asks for a restart first. The drivers were installed one by one on the phone; this script itself has not been tested on a fresh Windows yet.
