#!/usr/bin/env python3
"""Build a gzip-compressed 'newc' cpio archive from a directory.

Used to turn the extracted VIDAA SquashFS into a Linux initramfs without
requiring the host `cpio` tool.
"""
import argparse
import gzip
import os
import stat

FIELDS = (
    "ino", "mode", "uid", "gid", "nlink", "mtime", "filesize",
    "devmajor", "devminor", "rdevmajor", "rdevminor", "namesize", "check",
)


def pad4(n):
    return (-n) % 4


def dev_numbers(st):
    kind = stat.S_IFMT(st.st_mode)
    isdev = kind in (stat.S_IFBLK, stat.S_IFCHR)
    return (
        os.major(st.st_dev) if isdev else 0,
        os.minor(st.st_dev) if isdev else 0,
        os.major(st.st_rdev) if isdev else 0,
        os.minor(st.st_rdev) if isdev else 0,
    )


def write_entry(out, st, name, data, offset):
    dmajor, dminor, rmajor, rminor = dev_numbers(st)
    values = {
        "ino": st.st_ino,
        "mode": st.st_mode,
        "uid": st.st_uid,
        "gid": st.st_gid,
        "nlink": st.st_nlink or 1,
        "mtime": int(st.st_mtime),
        "filesize": len(data),
        "devmajor": dmajor,
        "devminor": dminor,
        "rdevmajor": rmajor,
        "rdevminor": rminor,
        "namesize": len(name) + 1,
        "check": 0,
    }
    out.write(b"070701" + b"".join(b"%08x" % values[f] for f in FIELDS))
    out.write(name + b"\0")
    # 'newc' aligns the *absolute* offset, including the 110-byte header.
    name_end = offset + 110 + len(name) + 1
    name_pad = pad4(name_end)
    out.write(b"\0" * name_pad)
    data_end = name_end + name_pad + len(data)
    out.write(data)
    data_pad = pad4(data_end)
    out.write(b"\0" * data_pad)
    return data_end + data_pad


def build(root, output):
    root = os.path.abspath(root)
    offset = 0
    with gzip.GzipFile(output, "wb", compresslevel=9, mtime=0) as out:
        for dirpath, dirnames, filenames in os.walk(root, topdown=True):
            dirnames.sort()
            filenames.sort()
            for name in dirnames + filenames:
                path = os.path.join(dirpath, name)
                arcname = b"./" + os.fsencode(os.path.relpath(path, root)).replace(b"\\", b"/")
                st = os.lstat(path)
                data = b""
                if stat.S_ISLNK(st.st_mode):
                    data = os.fsencode(os.readlink(path))
                elif stat.S_ISREG(st.st_mode):
                    with open(path, "rb") as f:
                        data = f.read()
                offset = write_entry(out, st, arcname, data, offset)

        trailer = type("Trailer", (), {
            "st_ino": 0, "st_mode": 0, "st_uid": 0, "st_gid": 0,
            "st_nlink": 1, "st_mtime": 0, "st_dev": 0, "st_rdev": 0,
        })()
        write_entry(out, trailer, b"TRAILER!!!", b"", offset)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("directory", help="directory to archive")
    p.add_argument("output", help="output .gz file")
    args = p.parse_args()
    build(args.directory, args.output)


if __name__ == "__main__":
    main()
