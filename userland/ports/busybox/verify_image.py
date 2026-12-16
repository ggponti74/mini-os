#!/usr/bin/env python3
"""Validate and install a BusyBox flat image for the mini-os loader."""
import pathlib
import shutil
import struct
import sys

source = pathlib.Path(sys.argv[1])
destination = pathlib.Path(sys.argv[2])
data = source.read_bytes()
if len(data) < 20 or len(data) > 0x100000:
    raise SystemExit(f"BusyBox image size {len(data)} is outside mini-os limits")

magic, entry, text_end, rodata_end, image_end = struct.unpack_from("<5I", data)
if magic != 0x4D4F5341:
    raise SystemExit("BusyBox image has an invalid mini-os magic value")
if not (20 <= entry < text_end and text_end >= 0x1000 and
        text_end % 0x1000 == 0 and rodata_end >= text_end and
        rodata_end % 0x1000 == 0 and image_end >= rodata_end and
        image_end % 0x1000 == 0 and image_end <= 0x100000 and
        len(data) <= image_end):
    raise SystemExit("BusyBox image header is inconsistent with the mini-os loader")

destination.parent.mkdir(parents=True, exist_ok=True)
shutil.copyfile(source, destination)
print(f"BusyBox flat image verified: {destination} ({len(data)} bytes)")
