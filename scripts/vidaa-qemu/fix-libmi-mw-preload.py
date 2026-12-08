#!/usr/bin/env python3
"""Preload libmi_mw.so where libmi.so is used without it.

libmi.so resolves MI_APM_Init/MI_APM_DeInit as weak symbols. If a process
loads libmi.so without libmi_mw.so, the symbols stay NULL and libmi.so prints
"Can't link libmi_mw.so" before falling back to its internal wrapper. This is
not a dlopen() failure, so only fixing LD_LIBRARY_PATH does not help.

This tool appends a newc cpio overlay to the stock initrd (the kernel accepts
concatenated gzip members / cpio archives) that replaces:

  etc/rc.d/rc.local             - preload for processes started by rc.local
  usr/local/scripts/start-hisense.sh
                               - scoped preload around secure_exec of
                                 systemserver/tvmain (secure_exec drops
                                 LD_PRELOAD, so the export must be re-added)

Usage: fix-libmi-mw-preload.py [INPUT.gz] [OUTPUT.gz]

Defaults: INPUT  /root/m7332-stock-analysis/vidaa-ui3-initrd.gz
          OUTPUT <input dir>/libmi-mw-fixed-initrd.gz
"""
import gzip
import io
import shutil
import sys
import time
from pathlib import Path

RC = "etc/rc.d/rc.local"
HS = "usr/local/scripts/start-hisense.sh"

RC_MARK = "# libmi.so uses weak MI_APM_Init"
RC_FIX = """# libmi.so uses weak MI_APM_Init/MI_APM_DeInit references, not dlopen.
# DirectFB-only clients do not DT_NEEDED libmi_mw.so. Load it before relocation.
export LD_LIBRARY_PATH=${LD_LIBRARY_PATH}:/vendor/lib/utopia:/vendor/lib:/vendor/lib/appipc
export LD_PRELOAD=${LD_PRELOAD:+${LD_PRELOAD}:}/vendor/lib/utopia/libmi_mw.so
"""

HS_MARK = "# scoped middleware preload"
HS_FIX = """# scoped middleware preload for APM/systemserver; restored after tvmain
MW_OLD_PRELOAD=${LD_PRELOAD:-}
export LD_PRELOAD=${LD_PRELOAD:+${LD_PRELOAD}:}/vendor/lib/utopia/libmi_mw.so
"""


def read_archive(f):
    """Yield (name, mode, data) for regular files in a newc cpio stream."""
    while True:
        hdr = f.read(110)
        if len(hdr) < 110 or hdr[:6] != b"070701":
            return
        v = [int(hdr[6 + i * 8:6 + (i + 1) * 8], 16) for i in range(13)]
        mode, size, namesize = v[1], v[6], v[11]
        name = f.read(namesize).rstrip(b"\0").decode("utf-8", "replace")
        f.read((-(110 + namesize)) % 4)
        data = f.read(size)
        f.read((-size) % 4)
        if name == "TRAILER!!!":
            return
        yield name, mode, data


def entry(name, data, mode=0o100755):
    raw = name.encode() + b"\0"
    fields = [0, mode, 0, 0, 1, int(time.time()), len(data), 0, 0, 0, 0, len(raw), 0]
    out = b"070701" + b"".join(b"%08x" % v for v in fields) + raw
    out += b"\0" * (-len(out) % 4)
    out += data + b"\0" * (-len(data) % 4)
    return out


def main():
    src = Path(sys.argv[1] if len(sys.argv) > 1 else
               "/root/m7332-stock-analysis/vidaa-ui3-initrd.gz")
    dst = Path(sys.argv[2] if len(sys.argv) > 2 else
               src.with_name("libmi-mw-fixed-initrd.gz"))

    found = {}
    with gzip.open(src, "rb") as f:
        for name, mode, data in read_archive(f):
            key = name[2:] if name.startswith("./") else name
            if key in (RC, HS):
                found[key] = data.decode("utf-8", "surrogateescape")
    missing = {RC, HS} - found.keys()
    if missing:
        raise SystemExit(f"missing from initrd: {sorted(missing)}")

    rc = found[RC]
    if RC_MARK not in rc:
        rc = rc.replace("#! /bin/sh\n", "#! /bin/sh\n\n" + RC_FIX, 1)

    hs = found[HS]
    if HS_MARK not in hs:
        anchor = "if [ -f /usr/local/bin/secure_exec ]\n"
        end = '\techo "secure_exec start tvmain" > /proc/boottime\n'
        if anchor not in hs or end not in hs:
            raise SystemExit("unexpected start-hisense.sh layout")
        hs = hs.replace(anchor, HS_FIX + anchor, 1)
        hs = hs.replace(end, end + "\texport LD_PRELOAD=$MW_OLD_PRELOAD\n", 1)

    overlay = entry(RC, rc.encode()) + entry(HS, hs.encode())
    overlay += entry("TRAILER!!!", b"")

    shutil.copyfile(src, dst)
    with dst.open("ab") as f:
        f.write(gzip.compress(overlay, compresslevel=1))
    print(dst)


if __name__ == "__main__":
    main()
