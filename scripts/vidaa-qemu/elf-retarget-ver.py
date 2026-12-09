#!/usr/bin/env python3
"""Lower a GLIBC version requirement in a cross-built ARM binary.

The TV ships glibc 2.31, but a modern host cross toolchain emits references
such as `__libc_start_main@GLIBC_2.34`. When the target libc provides the
symbol under an older version, rewrite the symbol's version index and any
matching version-need entries in place.

Usage: elf-retarget-ver.py BINARY SYMBOL OLD_VERSION NEW_VERSION
Example: elf-retarget-ver.py dfbtest __libc_start_main GLIBC_2.34 GLIBC_2.4
"""
import argparse
import struct


def elf_hash(name_bytes):
    """Standard SysV ELF hash used in Elf32_Vernaux.vna_hash."""
    value = 0
    for byte in name_bytes:
        value = (value << 4) + byte
        high = value & 0xF0000000
        if high:
            value ^= high >> 24
        value &= ~high
    return value & 0xFFFFFFFF


def sections(data):
    if data[:4] != b"\x7fELF" or data[4] != 1 or data[5] != 1:
        raise SystemExit("not a 32-bit little-endian ELF binary")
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


def iter_verneeds(data, verneed, dynstr):
    """Yield (vn_file_name, aux_off, vna_hash, vna_other, ver_name, vna_name)
    for every vernaux entry across all Elf32_Verneed chains in .gnu.version_r."""
    pos = verneed["offset"]
    limit = verneed["offset"] + verneed["size"]
    while pos < limit:
        _, count, vn_file, vn_aux, vn_next = struct.unpack_from("<HHIII", data, pos)
        file_end = data.index(b"\0", dynstr["offset"] + vn_file)
        file_name = data[dynstr["offset"] + vn_file:file_end]
        aux = pos + vn_aux
        for _ in range(count):
            vna_hash, _, vna_other, vna_name, vna_next = \
                struct.unpack_from("<IHHII", data, aux)
            end = data.index(b"\0", dynstr["offset"] + vna_name)
            ver_name = data[dynstr["offset"] + vna_name:end]
            yield (file_name, aux, vna_hash, vna_other, ver_name, vna_name)
            if vna_next == 0:
                break
            aux += vna_next
        if vn_next == 0:
            break
        pos += vn_next


def retarget_bytes(data, symbol, old_version, new_version):
    secs = sections(data)
    by = {s["sname"]: s for s in secs}
    dynsym, dynstr = by[".dynsym"], by[".dynstr"]
    gnuver = by[".gnu.version"]
    verneed = by[".gnu.version_r"]

    old_b = old_version.encode()
    new_b = new_version.encode()
    if len(new_b) > len(old_b):
        raise SystemExit(
            f"new version {new_version!r} is longer than {old_version!r}; "
            "cannot rewrite .dynstr entry in place"
        )

    sym = symbol.encode()
    index = None
    entsize = dynsym["entsize"] or 16
    for i in range(dynsym["size"] // entsize):
        name = struct.unpack_from("<I", data, dynsym["offset"] + i * entsize)[0]
        end = data.index(b"\0", dynstr["offset"] + name)
        if data[dynstr["offset"] + name:end] == sym:
            index = i
            break
    if index is None:
        raise SystemExit(f"symbol {symbol} not found")

    entries = list(iter_verneeds(data, verneed, dynstr))
    old_ver_idx = struct.unpack_from("<H", data, gnuver["offset"] + index * 2)[0] & 0x7FFF

    # Prefer a matching NEW_VERSION in the same library (e.g. libc.so.6) as the
    # symbol's current version index; fall back to any matching entry.
    target_file = None
    for file_name, _, _, vna_other, ver_name, _ in entries:
        if (vna_other & 0x7FFF) == old_ver_idx:
            target_file = file_name
            break

    new_idx = None
    new_hash = elf_hash(new_b)
    for file_name, _, vna_hash, vna_other, ver_name, _ in entries:
        if ver_name == new_b and (target_file is None or file_name == target_file):
            new_idx, new_hash = vna_other, vna_hash
            break
    if new_idx is None:
        for _, _, vna_hash, vna_other, ver_name, _ in entries:
            if ver_name == new_b:
                new_idx, new_hash = vna_other, vna_hash
                break

    patched_old = False
    for _, aux, _, vna_other, ver_name, vna_name in entries:
        if ver_name != old_b:
            continue
        # Rename in place and update vna_hash so the dynamic linker never sees
        # an unsatisfied OLD_VERSION requirement on any dependency.
        str_off = dynstr["offset"] + vna_name
        data[str_off:str_off + len(ver_name)] = new_b.ljust(len(ver_name), b"\0")
        struct.pack_into("<I", data, aux, new_hash)
        if new_idx is None:
            new_idx = vna_other
        patched_old = True

    if new_idx is None and not patched_old:
        raise SystemExit(f"{new_version} not among version needs")

    struct.pack_into("<H", data, gnuver["offset"] + index * 2, new_idx)
    return new_idx


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("binary")
    p.add_argument("symbol")
    p.add_argument("old_version")
    p.add_argument("new_version")
    args = p.parse_args()

    with open(args.binary, "rb") as f:
        data = bytearray(f.read())
    new_idx = retarget_bytes(data, args.symbol, args.old_version, args.new_version)
    with open(args.binary, "wb") as f:
        f.write(data)
    print(f"{args.symbol}: version -> {new_idx} ({args.new_version})")


if __name__ == "__main__":
    main()
