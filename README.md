# Windows Driver pack for Xiaomi Mi 10 (`umi`)

This repository contains driver binary files and sources for **Xiaomi Mi 10 (`umi`, Qualcomm Snapdragon 865 / SM8250)**.
All driver binary files form a board support package to be used on a Xiaomi Mi 10 (`umi`) device to provide hardware support for the Windows 11 ARM64 operating system.

These driver files are not perfect, typos may exist, feel free to file an issue on GitHub in case you found any.

## Hardware Support

| Component | Driver | Status | Notes |
|---|---|---|---|
| **GPU & Display** | `Drivers/GPU/Adreno650.sys` + UMD (`Source/GPU/`) | ✅ Working | Full WDDM Adreno 650 GPU (Vulkan Freedreno/Turnip + D3D11 DXVK + D3D12 VKD3D) + SM8250 DSI0 AMOLED Brightness + Auto-Frequency + TSENS Thermal Throttling (`ACPI\VEN_QCOM&DEV_253A`) |
| **Touchscreen** | `Drivers/Touch/umi-touch.sys` (v0.1.0.11) | ✅ Working | Bit-banged I2C + VHF HID 10-finger multitouch + I2C bus recovery + ghost-finger watchdog; panel edge/corner suppression switched off (`ACPI\UMI0003`) |
| **Haptics, Temp & Hall** | `Drivers/Haptics/umi-haptics.sys` (v1.0.0.14) | ✅ Working | AW8697 X-axis LRA, registered with Windows as vibration device (HwNClx, `Windows.Devices.Haptics`); Windows itself does not vibrate on touch or typing + SM8250 TSENS0/TSENS1 HID Temperature Sensor (`0x33`) + TLMM_NORTH GPIO 14 Hall Sensor (`0x11`) (`ROOT\UMI_HAPTICS`) |
| **Side Buttons** | `Drivers/Buttons/umi-buttons.sys` (v1.0.0.6) | ✅ Working | SPMI PMIC Arbiter observer + VHF HID Power/Volume buttons (`ACPI\UMI0004`) |
| **WLAN + Internet** | `Platform/WLAN/` (`UmiWlan.efi` + non-coherent ACPI) | ✅ Working | QCA6390 SMMU Stage-1-disabled CB bypass (`SID 0x1c01`) + `PCI0._CCA=0` / IORT |
| **Stereo Speakers & Mic** | `Drivers/Audio/umi-audio.sys` (v0.1.0.3) | ✅ Working | PortCls WaveRT + ADSP PIL/GLINK/APR + Dual CS35L41 HALO (`ACPI\UMI0005`); WCD9380 SoundWire internal mic records, crackling fix not confirmed yet |
| **Battery & Charging** | `Drivers/Battery/umi-battery.sys` (v1.0.0.9) | ✅ Working | KMDF Battery Miniclass + PM8150B Gen4 FG + Auto 5V OTG + VCONN + USB-PD Sink (`ACPI\UMI0006`) |
| **Bluetooth** | `Drivers/Bluetooth/umi-bt.sys` (v1.0.0.7) | ✅ Working | KMDF QCA6390 GENI UART6 + Qualcomm IBS + `MS_BTHX_BTHMINI` (`ACPI\UMI0007`) |
| **Sensors & Auto-Rotation** | `Drivers/Sensors/umi-sensors.sys` (v1.0.0.4) | ✅ Working | SLPI PIL + FastRPC (`SID 0x0541`) + QMI `SNS_CLIENT_SVC` + HUTRR39 VHF HID (`ACPI\UMI0009`): Accelerometer / Native Auto-Rotation, Gyrometer, Magnetometer (`0x00C2`), Compass (`0x83`), Gravity Vector (`0x7C`), Linear Accelerometer (`0x7B`), Ambient Light (`0x41`), Barometer (`0x31`) |

## Resources

- **Haptics Firmware**: Copy `Firmware/haptics/aw8697_haptic.bin` to `C:\Windows\System32\drivers\umi-haptics\aw8697_haptic.bin`.
- **Audio Firmware**: Copy your phone's stock ADSP firmware (`adsp.mdt`, `adsp.b00`..`adsp.b18` from `/dev/block/by-name/modem/image/`) and CS35L41 firmware/calibration (`cs35l41-dsp1-spk-prot-revb2.wmfw`, `cs35l41-dsp1-spk-prot-revb2.bin`, `cs35l41-dsp1-spk-prot-RCV-revb2.bin`, `cs35l41_cal.bin`, `cs35l41_cal_right.bin`) to `C:\Windows\System32\drivers\umi-audio\`.
- **Sensor Firmware & Registry**: Copy your phone's stock SLPI firmware (`slpi.mdt`, `slpi.b00`..`slpi.b19` from `/dev/block/by-name/modem/image/`) to `C:\Windows\System32\drivers\umi-sensors\` and your phone's `/mnt/vendor/persist/sensors/` + `/vendor/etc/sensors/sns_reg_config` + `/vendor/etc/sensors/config/*.json` to `C:\Windows\System32\drivers\umi-sensors\persist_sensors\`.
- **USB Charging / Replug**: Switch Windows USB role to Device/Function mode (`UsbFn`):
  ```cmd
  reg add "HKLM\SYSTEM\CurrentControlSet\Control\USB" /v OsDefaultRoleSwitchMode /t REG_DWORD /d 2 /f
  ```
- **ACPI Tables**: Drop `Platform/ACPI/*` into `Silicium-ACPI/Platforms/Xiaomi/umi/` when building UEFI from `JopangJovan/Mu-Silicium`.

## Copyright, License, Disclaimers and end user license agreement

**Below notice must be present in all redistributed portions of this software**

Please see [LICENSE](LICENSE.md)

## Installing manually

For preserving charset encoding, please checkout with using:

```
git clone -c core.autocrlf=false https://github.com/JopangJovan/windows_oem_xiaomi_umi
```

Then run `install-all.bat` as Administrator on Windows 11 ARM64 (with `bcdedit /set testsigning on`).
