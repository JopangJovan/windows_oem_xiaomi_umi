# Windows Driver pack for Xiaomi Mi 10 (`umi`)

This repository contains driver binary files and sources for **Xiaomi Mi 10 (`umi`, Qualcomm Snapdragon 865 / SM8250)**.
All driver binary files form a board support package to be used on a Xiaomi Mi 10 (`umi`) device to provide hardware support for the Windows 11 ARM64 operating system.

These driver files are not perfect, typos may exist, feel free to file an issue on GitHub in case you found any.

## Hardware Support

The drivers in `Drivers/` are the versions that run on the test phone (2027-01-02), with two differences: the phone has an overclocked build of the GPU driver, while the one here keeps the normal 587 MHz maximum (that exact build has not been run on the phone), and its NPU driver is an earlier build of the same version.

| Feature                | Notes | Status |
|:-----------------------|:------|:------:|
| ⌨️ Side buttons        |       | ✅ |
| ♋ Cellular Calls       |       | ✅ |
| ♋ Cellular Data        |       | ✅ |
| ♋ Cellular Texts       | Receiving works. Sending: the network accepted a text to a service number and refused one to a normal number | ⚠️ |
| ♋ Wi-Fi                |       | ✅ |
| 📦 UFS                  |       | ✅ |
| 🔵 Bluetooth            |       | ✅ |
| 🎆 GPU                  |       | ✅ |
| 🔋 Battery              |       | ✅ |
| 📌 GPS                  |       | ✅ |
| 🪵 USB                  |       | ✅ |
| 🔊 Audio                |       | ✅ |
| 🧭 Sensors              |       | ✅ |
| 🛡️ TPM                 | Not possible: Xiaomi's firmware has none | ❌ |
| 👆 Touch                |       | ✅ |
| 🔌 Charge               | Charges from a USB-PD charger at 9 V (13 to 14 W in, about 2 A into the battery, measured on one phone) | ✅ |
| 📳 Vibration motor      |       | ✅ |
| 📸 Camera Flash         |       | ✅ |
| 🏷️ NFC                 |       | ✅ |
| 📸 Camera               | Main, ultrawide and front cameras at 1080p 30 fps, the ultrawide also at 60 fps (1080p scaled up from its binned mode, as is 1080p from the front camera). Photo flash on the main and ultrawide cameras. The macro and depth cameras (2 MP) work, noisier in dim light than in Android; they need the camera table of boot image v24 | ⚠️ |
| 🧬 Fingerprint scanner  | Windows Hello unlocks with a finger registered in Android. Needs files from your own phone and a manual setup: [details](Source/Fingerprint/README.md) | ⚠️ |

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
| 🎆 x64 emulation       |       | ✅ |
| 🎆 32-bit programs     |                                                | ✅ |
| 🎞️ Video decoding     |                                                | ✅ |
| 🎥 Video encoding     |                                                | ✅ |

#### ✨ Mi 10 specials

| Feature                     | Notes                                            | Status |
|:----------------------------|:-------------------------------------------------|:------:|
| 🧠 NPU (Hexagon 698)         | Runs programs made for it, among them TensorFlow Lite image models ([test program](Source/NPU/tflite/README.md)). | ✅  |
| 🖥️ 90 Hz AMOLED             |                                                  | ✅ |
| 🎮 DirectX 12                |                                                  | ✅ |
| 🌈 HDR                       | Off by default, turn it on in Settings ([more](#hdr)). Night light works with it | ✅  |
| 📡 5G                        | Windows shows 5G where the network offers it (non-standalone) | ✅  |
| ⚡ USB-PD fast charging      | 9 V, 2 A                                         | ✅ |
| 🔋 Wireless charging         | Under 2 W so far, the battery still drains       | ⚠️ |
| 🔄 Reverse wireless charging |                                                  | ❌ |
| 📺 IR blaster                |                                                  | ✅ |

## HDR

HDR is off by default. Turn it on in Settings > System > Display > HDR > Use HDR. It was tried on one phone, on the built-in screen.

If HDR gives you a black or wrong picture, the driver can stop offering it: run this in an administrator terminal and restart (delete the value to offer it again):

    reg add HKLM\SYSTEM\CurrentControlSet\Services\QCDX /v UmiHdr /t REG_DWORD /d 0 /f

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
  - Later, never install or update these packages while the modem runs, the phone can reset. Delete `umi-modem.on` and restart first.

- **Apps come with the drivers:** installing them also installs the call window (with the sound driver; it stays hidden until there is a call), the flashlight icon next to the clock (with the camera flash driver) and Remote Control in the Start menu (with the infrared driver). Nothing has to be copied. Remote Control: 409 air conditioners have full control (power, temperature, mode, fan, swing): their codes in `ac.dat` come from [SmartIR](https://github.com/smartHomeHub/SmartIR) (MIT license, see `SmartIR-LICENSE.txt`). The list included here has the 221 remotes of [Flipper-IRDB](https://github.com/Lucaslhm/Flipper-IRDB) that are clearly under CC0. For the full list (2055 remotes) download Flipper-IRDB yourself and run `python3 -I Source/Remote/pack.py FLIPPER-IRDB-FOLDER remotes.dat`, then put `remotes.dat` next to `Remote.exe`. `Remote.exe "TVs\Samsung\AA-00721A" Power` sends one code without a window.
- **GPU off after two crashes:** if Windows crashes twice in a row shortly after the start, the GPU driver stays off for one start (no blur, slow), so that the phone can be repaired. The next restart tries it again.

## Known limits

- Camera: the picture is processed on the CPU; video is at most 1080p. The main and ultrawide cameras take 13 MP photos; in dim light eight frames are combined, which is simpler than Android's processing. In dim light the preview drops to about 17 fps.
- Charging has been tried with one USB-PD charger and one battery. The protections in `Source/Battery` follow Android's temperature and voltage limits; their limit cases have not been triggered on a phone. Do not use a swollen or damaged battery.
- The camera light is at most 150 mA per LED; the photo flash is 500 mA per LED (Android uses more), cut off by the power chip's timer. NFC reads tags and cards; payments and card emulation are off.
- Fingerprint: only fingers registered in Android, and the setup is manual (`install-all.bat` does not install it). The sign-in screen can take about 10 seconds to appear after waking (seen on a Tiny11 build). Unlocking has not been tried again since the latest driver change (1.0.0.9).
- Programs that make very many draw calls (such as the WebGL Aquarium with tens of thousands of fish) are limited by the processor time Qualcomm's Direct3D 11 driver needs for each call.
- The GPU speed and voltage follow the load (305 to 587 MHz), and the GPU powers down when idle. The power this saves has not been measured.
- Calls: the SIM must be in slot 1. Windows recordings use the top microphone; the bottom one is used for calls on the earpiece.
- At the ear the screen turns black and ignores touches, but the display itself stays on.
- Mobile data was tested with one operator on LTE (Indonesia, IPv4). 5G (non-standalone) is shown as 5G. A SIM with a PIN is not tested.
- Date and time: the UEFI gives Windows none. The battery driver sets them at start-up from the power chip's clock, once Windows has had the right date from the network one time.
- AV1 video is decoded by the CPU.
- No TPM: it would have to run inside the phone's TrustZone, which only accepts firmware signed by Xiaomi, and Xiaomi's firmware has none.
- Wireless charging gave at most 1.8 W in tests (6 V, 0.28 A), less than the phone uses with the screen on. Above that it stalled. More than about 4 W would need the protocol of the receiver chip, which is not done.

## Sources

| Folder | Contents |
|---|---|
| `Source/QualcommGPU` | GPU patches (list, patcher script), our display and power code, test programs |
| `Source/SoC` | Patch and build scripts of the Qualcomm SoC drivers |
| `Source/Audio`, `Battery`, `Bluetooth`, `Camera`, `Flash`, `Haptics`, `Infrared`, `Modem`, `NFC`, `NPU`, `Sensors`, `Touch` | Our own drivers |
| `Source/Fingerprint` | Our own fingerprint driver and Windows Hello adapters, with its own build script and [instructions](Source/Fingerprint/README.md) |
| `Source/CallWindow` | Our own app (not a driver): the call window with accept, mute, loudspeaker, keypad, hold and end call. Built on the phone with `build.cmd` |
| `Source/Flashlight` | Our own app: flashlight with brightness. Built on the phone with `build.cmd` |
| `Source/Remote` | Our own app: remote control for the infrared transmitter. Built on the phone with `build.cmd`; `pack.py` makes the list of remotes, `pack_ac.py` the air conditioners, `not-cc0.txt` names the files left out here |
| `Source/GPU`, `Source/Buttons` | Old drivers, no longer used |

`Source/add_firmware.py` puts the firmware into the driver packages.

`Source/build.sh` builds and signs our own driver packages (one, several or `all`). The GPU package comes from `Source/QualcommGPU/build`, the power driver from `Source/SoC/qcpep/build.sh`. All scripts expect our build folder layout (workspace at `/ws` with the WDK container). Code style: `Source/.clang-format`, Python with black (120 columns).

## Copyright, License, Disclaimers and end user license agreement

**The notice below must be present in all redistributed portions of this software.**

Please see [LICENSE](LICENSE.md)

## Installing

To keep the file encoding unchanged, clone with:

```
git clone -c core.autocrlf=false https://github.com/JopangJovan/windows_oem_xiaomi_umi
```

Then run `install-all.bat` as Administrator on Windows 11 ARM64 (with `bcdedit /set testsigning on`). If an older version of the GPU driver is running, it asks for a restart first. The drivers were installed one by one on the phone; this script itself has not been tested on a fresh Windows yet.
