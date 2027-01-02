#!/usr/bin/env python3
"""Collects the fingerprint files from your own phone, running Android with root (a root adb shell, or su), into a folder for C:\\umi-haptics\\fp.
Only reads from the phone. The result is the vendor's app and your biometric data: keep it private.
Usage: python3 -I collect.py SERIAL OUTPUT_FOLDER   (adb devices shows the serial)"""
import io
import os
import subprocess
import sys
import tarfile

if len(sys.argv) != 3:
    sys.exit(__doc__)
serial, out = sys.argv[1], sys.argv[2]


# some builds run adb shell as root already and have no su
root = subprocess.run(["adb", "-s", serial, "shell", "id", "-u"], capture_output=True).stdout.strip() == b"0"


def read(folder, pattern):
    """The regular files matching pattern in a phone folder, as {name: bytes}."""
    cmd = "cd %s && tar -cf - %s" % (folder, pattern)
    run = subprocess.run(["adb", "-s", serial, "exec-out", cmd if root else "su -c '%s'" % cmd], capture_output=True)
    files = {}
    try:
        with tarfile.open(fileobj=io.BytesIO(run.stdout)) as tar:
            for member in tar:
                if member.isfile():
                    files[os.path.basename(member.name)] = tar.extractfile(member).read()
    except tarfile.TarError:
        pass
    if not files:
        sys.exit("nothing read from %s: is the phone in Android, with a root adb shell or su?" % folder)
    return files


app = read("/vendor/firmware_mnt/image", "gfumi.*")
templates = read("/data/vendor_de/0/fpdata", ".")
calibration = read("/mnt/vendor/persist/goodix", ".")
if "gfumi.mdt" not in app:
    sys.exit("gfumi.mdt is missing")
if not any(name.startswith("finger_") for name in templates):
    sys.exit("no registered finger: register one in Android first")

image = app["gfumi.mdt"]
part = 0
while "gfumi.b%02d" % part in app:
    image += app["gfumi.b%02d" % part]
    part += 1

os.umask(0o077)
os.makedirs(os.path.join(out, "store"), exist_ok=True)
with open(os.path.join(out, "gfumi.img"), "wb") as f:
    f.write(image)
for name, data in list(templates.items()) + list(calibration.items()):
    with open(os.path.join(out, "store", name), "wb") as f:
        f.write(data)
print("gfumi.img: %d bytes; store: %d template files, %d calibration files" % (len(image), len(templates), len(calibration)))
if len(image) != 8817341:
    print("warning: gfmatch.c expects 8817341 bytes; this firmware differs from the tested one")
