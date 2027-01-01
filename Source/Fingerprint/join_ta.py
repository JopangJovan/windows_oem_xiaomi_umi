#!/usr/bin/env python3
"""Joins a split Qualcomm trusted app into the one file gfmatch.sys loads: NAME.mdt followed by NAME.b00, b01, ...
Usage: python3 -I join_ta.py gfumi.mdt gfumi.img   (the app is the vendor's: take it from your own phone)"""
import os
import sys

mdt_path, out_path = sys.argv[1], sys.argv[2]
base = os.path.splitext(mdt_path)[0]
parts = [mdt_path]
while os.path.exists("%s.b%02d" % (base, len(parts) - 1)):
    parts.append("%s.b%02d" % (base, len(parts) - 1))
image = b"".join(open(p, "rb").read() for p in parts)
open(out_path, "wb").write(image)
print("%s: %d bytes from %d files" % (out_path, len(image), len(parts)))
