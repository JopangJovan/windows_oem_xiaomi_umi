# Fingerprint reader (Goodix, under the display)

Experimental. Windows Hello sign-in with the in-screen sensor of the Mi 10. Our own code, not made or supported by
Goodix, Qualcomm or Xiaomi.

| File | What it does |
|---|---|
| `gfmatch.c`, `fsrv.h` | Kernel driver: loads the phone's Goodix trusted app into TrustZone, drives the sensor, asks for a match |
| `gfbio.c` | Windows Biometric Framework adapters (sensor, engine, storage) |
| `gflight.c` | The light: a white circle over the sensor, at full brightness, while the sensor is pressed |
| `gfmatch.inf` | Driver package |
| `collect.py` | Reads the trusted app, your templates and the sensor calibration from your phone |
| `join_ta.py` | Makes `gfumi.img` from the split trusted app |
| `create-device.ps1` | Creates the device and installs the package |
| `build.sh` | Builds and signs the package (same container as `Source/build.sh`) |

## What you need from your own phone

Nothing of this is in the repository: it belongs to the vendor or it is your biometric data. Keep it private.

Register your fingers in Android. Then, with the phone in Android and root (a root `adb shell`, or `su`), run on your computer:

    python3 -I collect.py SERIAL fp

It only reads from the phone. Copy the contents of the `fp` folder (`gfumi.img` and `store`) to `C:\umi-haptics\fp`
in Windows. The size of the app (8817341 bytes; 7464 for its header) and the two GPIO addresses in `gfmatch.c` are
those of the tested phone and firmware. With another firmware, check them first.

Then run `create-device.ps1` as administrator, restart, and add fingerprint sign-in in Windows settings.

## Limits

- Only fingers registered in Android can be added in Windows. A new finger cannot be recorded from Windows.
- The light and the match work on the Windows sign-in screen. Keep a PIN: it is the way in if the reader fails.
- After waking, the sign-in screen takes up to about 10 seconds to appear on the tested Windows (a Tiny11 build), and
  the lock screen app has crashed there. The cause is not known.
- The trusted app's files are written to `C:\umi-haptics\fp\store` only; Android's `persist` is never touched.

## Logs

Off by default. The adapters and the light write to `C:\umi-haptics\fp` while a file named `debug` exists there. The
kernel driver's logs need a build with `-DGF_DEBUG`; one of them holds lines from the vendor's trusted app, so do not
share it.
