#!/usr/bin/env python3
"""Lower a GLIBC version requirement in a cross-built ARM binary.

The TV ships glibc 2.31, but a modern host cross toolchain emits references
such as `__libc_start_main@GLIBC_2.34`. When the target libc provides the
symbol under an older version, rewrite the symbol's version index and the
matching version-need name in place.

Usage: elf-retarget-ver.py BINARY SYMBOL OLD_VERSION NEW_VERSION
Example: elf-retarget-ver.py dfbtest __libc_start_main GLIBC_2.34 GLIBC_2.4
"""
import argparse
import struct


def sections(data):
    shoff = struct.unpack_from("<I", data, 32)[0]
    shentsize = struct.unpack_from("<H", data, 46)[0]
    shnum = struct.unpack_from("<H", data, 48)[0]
    shstrndx = struct.unpack_from("<H", data, 50)[0]
    result = []
    for i in range(shnum):
        off = shoff + i * shentsize
        name, typ, flags, addr, offset, size, link, info, align, entsize = \
            struct.unpack_from("<IIIIIIIIII", data, off)
        result.append(dict(name=name, typ=typ, offset=offset, size=size,
                           entsize=entsize))
    start = result[shstrndx]["offset"]
    for s in result:
        end = data.index(b"\0", start + s["name"])
        s["sname"] = data[start + s["name"]:end].decode()
    return result


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("binary")
    p.add_argument("symbol")
    p.add_argument("old_version")
    p.add_argument("new_version")
    args = p.parse_args()

    data = bytearray(open(args.binary, "rb").read())
    secs = sections(data)
    by = {s["sname"]: s for s in secs}
    dynsym, dynstr = by[".dynsym"], by[".dynstr"]
    gnuver = by[".gnu.version"]

    sym = args.symbol.encode()
    index = None
    for i in range(dynsym["size"] // dynsym["entsize"]):
        name = struct.unpack_from("<I", data, dynsym["offset"] + i * 16)[0]
        end = data.index(b"\0", dynstr["offset"] + name)
        if data[dynstr["offset"] + name:end] == sym:
            index = i
            break
    if index is None:
        raise SystemExit(f"symbol {args.symbol} not found")

    # Resolve the version index of NEW_VERSION from .gnu.version_r by name.
    verneed = by[".gnu.version_r"]
    entries = []
    pos = verneed["offset"]
    for _ in range(struct.unpack_from("<H", data, pos + 2)[0]):
        _, count, vn_file, vn_aux, vn_next = struct.unpack_from("<HHIII", data, pos)
        aux = pos + vn_aux
        for _ in range(count):
            vna_hash, _, vna_other, vna_name, vna_next = \
                struct.unpack_from("<IHHII", data, aux)
            end = data.index(b"\0", dynstr["offset"] + vna_name)
            entries.append((aux, vna_hash, vna_other,
                            data[dynstr["offset"] + vna_name:end], vna_name))
            aux += vna_next
        pos += vn_next

    new_idx = new_hash = None
    for _, vna_hash, vna_other, name, _ in entries:
        if name == args.new_version.encode():
            new_idx, new_hash = vna_other, vna_hash
    if new_idx is None:
        raise SystemExit(f"{args.new_version} not among version needs")

    for aux, vna_hash, vna_other, name, vna_name in entries:
        if name != args.old_version.encode():
            continue
        # Rename in place and copy the target's hash, or the loader will not
        # match the entry against the dependency's verdef.
        data[dynstr["offset"] + vna_name:
             dynstr["offset"] + vna_name + len(name)] = \
            args.new_version.encode().ljust(len(name), b"\0")[:len(name)]
        struct.pack_into("<I", data, aux, new_hash)

    struct.pack_into("<H", data, gnuver["offset"] + index * 2, new_idx)
    open(args.binary, "wb").write(data)
    print(f"{args.symbol}: version -> {new_idx} ({args.new_version})")


if __name__ == "__main__":
    main()
