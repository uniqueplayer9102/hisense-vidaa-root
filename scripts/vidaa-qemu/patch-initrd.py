#!/usr/bin/env python3
"""Replace files inside a newc cpio initrd without extracting the whole tree.

Usage: patch-initrd.py INPUT.gz REPLACEMENT_DIR OUTPUT.gz

Every regular file under REPLACEMENT_DIR is matched by its path relative to
that directory against archive names ("./<path>").  Matching entries keep
their original cpio metadata (mode, uid, gid, owner) but get the new contents.
Entries that do not exist in the archive are appended before the trailer.
"""
import gzip
import os
import stat
import sys


FIELDS = ("ino", "mode", "uid", "gid", "nlink", "mtime", "filesize",
          "devmajor", "devminor", "rdevmajor", "rdevminor", "namesize",
          "check")


def parse_header(hdr):
    if hdr[:6] != b"070701":
        raise SystemExit("not a newc cpio archive")
    values = [int(hdr[6 + i * 8:6 + (i + 1) * 8], 16) for i in range(13)]
    return dict(zip(FIELDS, values))


def make_header(values):
    return b"070701" + b"".join(b"%08x" % values[f] for f in FIELDS)


def read_entry(f):
    hdr = f.read(110)
    if len(hdr) < 110:
        return None
    values = parse_header(hdr)
    name = f.read(values["namesize"]).rstrip(b"\0")
    f.read((-(110 + values["namesize"])) % 4)
    data = f.read(values["filesize"])
    f.read((-(values["filesize"])) % 4)
    return values, name, data


def write_entry(out, values, name, data):
    values = dict(values)
    values["filesize"] = len(data)
    values["namesize"] = len(name) + 1
    hdr = make_header(values)
    out.write(hdr)
    out.write(name + b"\0")
    out.write(b"\0" * ((-(len(hdr) + len(name) + 1)) % 4))
    out.write(data)
    out.write(b"\0" * ((-len(data)) % 4))


def replacements(directory):
    found = {}
    for dirpath, _dirnames, filenames in os.walk(directory):
        for filename in filenames:
            path = os.path.join(dirpath, filename)
            rel = os.path.relpath(path, directory).replace(os.sep, "/")
            found["./" + rel] = path
    return found


def main():
    if len(sys.argv) != 4:
        raise SystemExit(__doc__)
    src, repdir, dst = sys.argv[1:]
    reps = replacements(repdir)
    seen = set()
    with gzip.open(src, "rb") as f, \
            gzip.GzipFile(dst, "wb", compresslevel=6, mtime=0) as out:
        while True:
            entry = read_entry(f)
            if entry is None:
                break
            values, name, data = entry
            key = name.decode("utf-8", "replace")
            if key == "TRAILER!!!":
                for extra, path in sorted(reps.items()):
                    if extra in seen:
                        continue
                    st = os.stat(path)
                    meta = {
                        "ino": st.st_ino, "mode": st.st_mode, "uid": st.st_uid,
                        "gid": st.st_gid, "nlink": 1, "mtime": int(st.st_mtime),
                        "filesize": 0, "devmajor": 0, "devminor": 0,
                        "rdevmajor": 0, "rdevminor": 0, "namesize": 0,
                        "check": 0,
                    }
                    with open(path, "rb") as g:
                        write_entry(out, meta, extra.encode(), g.read())
                    seen.add(extra)
                write_entry(out, values, name, data)
                break
            if key in reps:
                with open(reps[key], "rb") as g:
                    data = g.read()
                seen.add(key)
                sys.stderr.write("replaced %s (%d bytes)\n" % (key, len(data)))
            write_entry(out, values, name, data)
    missing = sorted(set(reps) - seen)
    if missing:
        sys.stderr.write("WARNING: not written: %s\n" % ", ".join(missing))


if __name__ == "__main__":
    main()
