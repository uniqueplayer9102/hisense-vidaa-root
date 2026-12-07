#!/usr/bin/env python3
"""Patch the vendor DirectFB MStar graphics module for the emulator.

The module calls MI_DISP_GetController/MI_DISP_OpenController and aborts
DirectFBCreate when the MStar MI hardware is absent. Replace those call sites
with `movs r0, #1` (a non-NULL handle) so DirectFB continues to fbdev.

Usage: patch-dfb.py ROOTFS_DIR
"""
import argparse
import glob
import os

# Thumb-2 `movs r0, #1; nop`
PATCH = bytes.fromhex("012000bf")
# blx MI_DISP_GetController / OpenController call sites in driver_init_driver
OFFSETS = (0x63A2, 0x63CC, 0x65F4, 0x7D08)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("rootfs", help="extracted rootfs directory")
    args = p.parse_args()

    pattern = os.path.join(args.rootfs, "**", "libdirectfb_mstar_mi.so")
    files = glob.glob(pattern, recursive=True)
    if not files:
        raise SystemExit(f"no libdirectfb_mstar_mi.so under {args.rootfs}")
    for path in files:
        with open(path, "rb") as f:
            data = bytearray(f.read())
        for off in OFFSETS:
            if data[off:off + 4] == PATCH:
                continue
            data[off:off + 4] = PATCH
        with open(path, "wb") as f:
            f.write(data)
        print(f"patched {path}")


if __name__ == "__main__":
    main()
