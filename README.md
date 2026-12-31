# Windows Driver pack for Xiaomi Mi 10 (`umi`)

This repository contains driver binary files and sources for **Xiaomi Mi 10 (`umi`, Qualcomm Snapdragon 865 / SM8250)**.
All driver binary files form a board support package to be used on a Xiaomi Mi 10 (`umi`) device to provide hardware support for the Windows 11 ARM64 operating system.

These driver files are not perfect, typos may exist, feel free to file an issue on GitHub in case you found any.

## Hardware Support

Everything in `Drivers/` is the exact set that runs on the phone (2026-12-31).

| Feature                | Notes | Status |
|:-----------------------|:------|:------:|
| ⌨️ Side buttons        |       | ✅ |
| ♋ Cellular Calls       |       | ✅ |
| ♋ Cellular Data        |       | ✅ |
| ♋ Cellular Texts       | Receiving works. Sending: the network accepted a text to a service number and refused one to a normal number | ⚠️ |
| ♋ Wifi                 |       | ✅ |
| 📦 UFS                  |       | ✅ |
| 🔵 Bluetooth            |       | ✅ |
| 🎆 GPU                  |       | ✅ |
| 🔋 Battery              |       | ✅ |
| 📌 GPS                  |       | ✅ |
| 🪵 USB                  |       | ✅ |
| 🔊 Audio                |       | ✅ |
| 🧭 Sensor               |       | ✅ |
| 🛡️ TPM                 | Not possible: Xiaomi's firmware has none | ❌ |
| 👆 Touch                |       | ✅ |
| 🔌 Charge               | Did not charge in the last test (USB-PD charger): the charger stays paused and the battery drains | ⚠️ |
| 📳 Vibration motor      |       | ✅ |
| 📸 Camera Flash         |       | ✅ |
| 🏷️ NFC                 |       | ✅ |
| 📸 Camera               | Main, ultrawide and front cameras at 30 fps. Telephoto, macro and depth do not work | ⚠️ |
| 🧬 Fingerprint scanner  |       | ❌ |

### Detailed status

#### 🔊 Audio

| Feature                 | Notes                                                     | Status |
|:------------------------|:----------------------------------------------------------|:------:|
| 🔉 Audio Speaker         |                                                           | ✅ |
| 🔉 Handset Speaker       |                                                           | ✅ |
| 🎙️ Internal Top Mic     |                                                           | ✅ |
| 🎙️ Internal Bottom Mic  |                                                           | ✅ |

#### 🧭 Sensors

| Feature          | Notes    | Status |
|:-----------------|:---------|:------:|
| 🧭 Accelerometer  |          | ✅ |
| 🧭 Gyroscope      |          | ✅ |
| 🧭 Light sensor   |          | ✅ |
| 🧭 Magnetometer   |          | ✅ |
| 🧭 Proximity      |          | ✅ |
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
| 🎆 32-bit programs     |                                                | ✅ |
| 🎞️ Video decoding     |                                                | ✅ |
| 🎥 Video encoding     |                                                | ✅ |

#### ✨ Mi 10 specials

| Feature                     | Notes                                            | Status |
|:----------------------------|:-------------------------------------------------|:------:|
| 🧠 NPU (Hexagon 698)         | Runs programs made for it, among them TensorFlow Lite image models ([test program](Source/NPU/tflite/README.md), needs a file from the phone's Android). Windows' own AI functions cannot use it | ⚠️ |
| 🖥️ 90 Hz AMOLED             |                                                  | ✅ |
| 🎮 DirectX 12                |                                                  | ✅ |
| 🌈 HDR                       |                                                  | ❌ |
| 📡 5G                        |                                                  | ❌ |
| ⚡ USB-PD fast charging      | 9 V is agreed with the charger, but the battery does not charge | ⚠️ |
| 🔋 Wireless charging         | Under 2 W so far, the battery still drains       | ⚠️ |
| 🔄 Reverse wireless charging |                                                  | ❌ |
| 📺 IR blaster                |                                                  | ✅ |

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

### Modem, mobile data and GPS (`Drivers/Modem`)

| Folder | What it is | Changed? |
|---|---|---|
| `qmuxmdm`, `qmuxmdmextension`, `qcgnss` | Qualcomm's QMUX and location drivers | No |
| `qcmbbnetadapter` | Qualcomm's mobile network driver | Device name in the INF |
| `mhihost` | Qualcomm's PCIe modem driver | **Patched**: one number, it waits 1 s and not 120 s for a service this modem does not have (`Source/Modem/make_mhihost.py`). Device name in the INF |
| `qcipcmux` | `qcipcmux.sys` (messages between Qualcomm's drivers and this modem, files for its radio) and `qcmdmefs.sys` (answers the modem's file system) | **Our own drivers**, not made or supported by Qualcomm |
| `qcipcmux` | `qcipcpipe.sys`, `qcefspipe.sys` | **Patched** copies of Qualcomm's `qcqmuxpcie.sys` with other channel numbers (`Source/Modem/make_pipe.py`) |
| `qcmbbqmi` | `qcmbbqmi.sys`: starts the SIM and translates Windows' mobile network messages (MBIM) for this modem, which only knows QMI. Sits under `qcmbbnetadapter` | **Our own driver**, not made or supported by Qualcomm |
| `qcwmril8250`, `qcwmril_mbb_ext8250`, `RilAdaptation` | Qualcomm's radio interface for calls and SMS (`WMRil.dll`) and Microsoft's service that runs it | No |
| `emb` | Microsoft's `CellUserModeInterconnect.sys`, `cellmux` and `rilproxy` | Drivers no, **our own INF**: the interconnect may only run once, or Windows stops with 0x139 |
| `WindowsPhone/*` | Phone lines, messages, call window and SIM services of the [WOA Project](https://github.com/WOA-Project), MIT license, with files of older Windows builds | Signed again. **Patched**: `CellularLineAdapter.dll` for the phone service of build 22621 (`Source/Modem/ril/patch_line_adapter.py`); one Windows class is left alone in `PhoneLines.inf`; four parts are not installed |

### Audio, battery, Bluetooth, touch, vibration and sensors

| Folder | What it is | Changed? |
|---|---|---|
| `Audio` | `cs35l41`: speakers, microphones and call sound (the two CS35L41 amplifiers and the audio DSP) | **Our own driver**, not made or supported by Cirrus Logic or Qualcomm |
| `Battery` | `qcbattmngr8250`: battery and charger | **Our own driver**, not made or supported by Qualcomm |
| `Bluetooth` | `qcbtfmuart8250`: Bluetooth over the serial port | **Our own driver**, not made or supported by Qualcomm |
| `Touch` | `fts521`: the touch screen | **Our own driver**, not made or supported by STMicroelectronics |
| `Haptics` | `qchwnhaptics8250`: the AW8697 vibration motor | **Our own driver**, not made or supported by Qualcomm or Awinic |
| `Sensors` | `qcSensors8250`: the sensor DSP and its sensors | **Our own driver**, not made or supported by Qualcomm |

Our drivers carry the names that the drivers of the vendors use for the same part, so Windows shows them like on other devices. The publisher shown is this project, and the tables here say which are ours.

### NFC, camera light and infrared

| Folder | What it is | Changed? |
|---|---|---|
| `NFC` | `NxpNfcClientDriver`: runs the NXP SN100T under Microsoft's NFC support | **Our own driver**, not made or supported by NXP |
| `Infrared` | `irspi`: infrared transmitter on the SPI bus, with the interface of Microsoft's `irclass_ioctl.h` | **Our own driver**, the counterpart of Android's `ir-spi` |
| `Flash` | `qccamflash8250`: the rear light as a Windows lamp, for every program that uses `Windows.Devices.Lights.Lamp` | **Our own driver**, not made or supported by Qualcomm |

### Camera (`Drivers/Camera`)

| Folder | What it is | Changed? |
|---|---|---|
| `Camera` | `qccamavs8250`: main, ultrawide and front camera, with picture processing on the CPU | **Our own driver**, not made or supported by Qualcomm |

### NPU (`Drivers/NPU`)

| Folder | What it is | Changed? |
|---|---|---|
| `NPU` | `qcadsprpc8250`: starts the compute DSP (Hexagon 698) and passes calls to it, the job of Android's `adsprpc` | **Our own driver**, not made or supported by Qualcomm. The DSP firmware inside is Qualcomm's, from Xiaomi's Android |

These are test-signed files. Patched files are not official Qualcomm drivers. What was changed, instruction by instruction: [GPU](Source/QualcommGPU/patcher/PATCHES.md), and the scripts in `Source/SoC`.

## Before you install

- **UEFI:** you need an image built from the current [Mu-Silicium](https://github.com/JopangJovan/Mu-Silicium) (`umiPkg`), which has the matching ACPI tables and bus setup. `Platform/ACPI` is a copy of these tables. The build also needs the UEFI firmware files of this phone: after you have cloned Mu-Silicium with its submodules, copy `Platform/UEFI/Binaries/umi` from here to `Mu-Silicium/Binaries/umi`. With an older UEFI image, touch, vibration, battery, sensors and GPU will not work.
- **Firmware is included:** every driver package brings the firmware it needs (video, sound DSP, amplifiers, sensor DSP, vibration, modem radio files, Wi-Fi, Bluetooth), and Windows copies it when it installs the driver. It comes from Xiaomi's firmware for the Mi 10 (`umi`) and belongs to its owners. Do not use it on another model.
- **Calibration is not included, because it is different on every phone. Nothing has to be copied:** the sound and sensor drivers read it from the phone's own Android partition `persist` (ext4, so Windows shows no drive letter for it). They only read, nothing is written there. Do not erase that partition. Files copied by hand are only used if the partition cannot be read:
  - Speakers: `cs35l41_cal.bin` and `cs35l41_cal_right.bin` go to `C:\Windows\System32\drivers\cs35l41\`. Without any calibration the driver uses a default value.
  - Sensors: copy your phone's `/mnt/vendor/persist/sensors/` + `/vendor/etc/sensors/sns_reg_config` + `/vendor/etc/sensors/config/*.json` to `C:\Windows\System32\drivers\qcSensors8250\persist_sensors\`. The sensors have not been tested without these files.
- **Modem and GPS (optional, not done by `install-all.bat`)**: the modem stays off until you allow it. If it runs in a Windows without these drivers, the phone resets after about a minute, so keep this order. These steps come from our own phone and have not been repeated on a fresh Windows:
  1. Create an empty file `umi-modem.install` on the EFI partition (the one with `UMI_ESP_TARGET.TAG`) and restart: Windows sees the modem, but it does not run yet.
  2. Install all packages in `Drivers\Modem` with `pnputil /add-driver <inf> /install`.
  3. Delete `umi-modem.install`, create an empty file `umi-modem.on` in the same place and restart. To switch the modem off again, delete `umi-modem.on`.
  4. For the call window, copy `Apps\CallWindow\CallWindow.exe` to `C:\Program Files\CallWindow` and put a shortcut to it into the startup folder (`shell:startup`). It stays hidden until there is a call. Without it, a Windows like tiny11 shows nothing to end a call with.
  - Later, never install or update these packages while the modem runs, the phone can reset. Delete `umi-modem.on` and restart first.

- **Flashlight (optional):** Windows 11 has no flashlight button of its own. Copy `Apps\Flashlight\Flashlight.exe` to `C:\Program Files\Flashlight`; for an icon next to the clock (one tap: on or off), put a shortcut to it with `/tray` into the startup folder (`shell:startup`).
- **Remote control (optional):** copy the folder `Apps\Remote` to `C:\Program Files\Remote Control` and make a Start menu shortcut to `Remote.exe`. TVs, TV boxes, air conditioners, fans, lights and more, with a search that tries the codes one by one. 409 air conditioners have full control (power, temperature, mode, fan, swing): their codes in `ac.dat` come from [SmartIR](https://github.com/smartHomeHub/SmartIR) (MIT license, see `SmartIR-LICENSE.txt`). The list here has the 221 remotes of [Flipper-IRDB](https://github.com/Lucaslhm/Flipper-IRDB) that are clearly under CC0. For the full list (2055 remotes) download Flipper-IRDB yourself and run `python3 -I Source/Remote/pack.py FLIPPER-IRDB-FOLDER remotes.dat`, then put `remotes.dat` next to `Remote.exe`. `Remote.exe "TVs\Samsung\AA-00721A" Power` sends one code without a window.
- **GPU off after two crashes:** if Windows crashes twice in a row shortly after the start, the GPU driver stays off for one start (no blur, slow), so that the phone can be repaired. The next restart tries it again

## Known limits

- Camera: the picture is processed on the CPU, at 30 fps. No 60 fps, no full-resolution photos.
- Charging in Windows is not reliable yet. The charging protections in `Source/Battery` (they follow Android's temperature and voltage limits) have not run on a phone and are not in the package in `Drivers/Battery`. Do not use a swollen or damaged battery.
- The camera light is a steady light only (at most 150 mA per LED), there is no flash for photos. NFC reads tags and cards; payments and card emulation are off.
- The GPU speed and voltage follow the load (305 to 587 MHz), but the GPU never switches off completely when idle.
- Calls: the SIM must be in slot 1. Windows recordings use the top microphone; the bottom one is used for calls on the earpiece.
- At the ear the screen turns black and ignores touches, but the display itself stays on, because long standby is still being tested.
- Mobile data was tested with one operator on LTE (Indonesia, IPv4). 5G is shown as LTE. A SIM with a PIN is not tested.
- AV1 video is decoded by the CPU. There is no hardware encoding.
- No TPM: it would have to run inside the phone's TrustZone, which only accepts firmware signed by Xiaomi, and Xiaomi's firmware has none.
- Wireless charging gave at most 1.8 W in tests (6 V, 0.28 A), less than the phone uses with the screen on. Above that it stalled; a fix is being tested. More than about 4 W would need the protocol of the receiver chip, which is not done.
- The NPU has no driver to install: Qualcomm's link driver in the Kona BSP (`qcglink8250`) uses the signal registers and interrupts of the older SM8150 and has no support for the ones of the SM8250. It also always takes over the links to the sound and sensor DSPs.

## Sources

| Folder | Contents |
|---|---|
| `Source/QualcommGPU` | GPU patches (list, patcher script), our display and power code, test programs |
| `Source/SoC` | Patch and build scripts of the Qualcomm SoC drivers |
| `Source/Audio`, `Battery`, `Bluetooth`, `Camera`, `Flash`, `Haptics`, `Infrared`, `Modem`, `NFC`, `Sensors`, `Touch` | Our own drivers |
| `Source/CallWindow` | Our own app (not a driver): the call window with accept, mute, loudspeaker, keypad, hold and end call. Built on the phone with `build.cmd` |
| `Source/Flashlight` | Our own app: flashlight with brightness. Built on the phone with `build.cmd` |
| `Source/Remote` | Our own app: remote control for the infrared transmitter. Built on the phone with `build.cmd`; `pack.py` makes the list of remotes, `pack_ac.py` the air conditioners, `not-cc0.txt` names the files left out here |
| `Source/GPU`, `Source/Buttons` | Old drivers, no longer used |

`Source/add_firmware.py` puts the firmware into the driver packages.

`Source/build.sh` builds and signs our own driver packages (one, several or `all`). The GPU package comes from `Source/QualcommGPU/build`, the power driver from `Source/SoC/qcpep/build.sh`. All scripts expect our build folder layout (workspace at `/ws` with the WDK container). Code style: `Source/.clang-format`, Python with black (120 columns).

## Copyright, License, Disclaimers and end user license agreement

**Below notice must be present in all redistributed portions of this software**

Please see [LICENSE](LICENSE.md)

## Installing manually

For preserving charset encoding, please checkout with using:

```
git clone -c core.autocrlf=false https://github.com/JopangJovan/windows_oem_xiaomi_umi
```

Then run `install-all.bat` as Administrator on Windows 11 ARM64 (with `bcdedit /set testsigning on`). If an older version of the GPU driver is running, it asks for a restart first. The drivers were installed one by one on the phone; this script itself has not been tested on a fresh Windows yet.
