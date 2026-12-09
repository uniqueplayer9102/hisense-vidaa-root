#!/usr/bin/env python3
"""Classify an ARM fatal signal from a VIDAA guest core file.

The question this answers: was the SIGILL a real instruction the emulated CPU
cannot execute, or a deliberate trap (udf/bkpt) from an assert/CHECK? It reads
the core's own evidence instead of guessing:

  * si_code   ILL_ILLTRP  -> a trap instruction was executed on purpose
              ILL_COPROC  -> VFP/NEON/coprocessor this CPU does not implement
              ILL_ILLOPC  -> plain undefined opcode (needs the word to decide)
  * the instruction word at PC, read from the module file recorded in the
    core's NT_FILE note, decoded for the ARM and Thumb udf/bkpt patterns
  * whether PC is in a file mapping at all (a wild jump is neither hypothesis)

Usage:
  triage-sigill.py CORE [--rootfs DIR]

  --rootfs  directory holding the guest filesystem, so module paths recorded
            in the core (/usr/lib/...) can be found on the host

Exit status: 0 report, 1 unreadable/truncated core, 2 inconclusive.
"""
import argparse
import gzip
import os
import struct
import sys

PT_LOAD, PT_NOTE = 1, 4
NT_PRSTATUS, NT_SIGINFO, NT_FILE = 1, 0x53494749, 0x46494C45

SIGNAMES = {4: "SIGILL", 5: "SIGTRAP", 6: "SIGABRT", 7: "SIGBUS",
            8: "SIGFPE", 11: "SIGSEGV", 31: "SIGSYS"}

ILL_CODES = {
    1: "ILL_ILLOPC  undefined opcode (an instruction this CPU lacks fits here)",
    2: "ILL_ILLOPN  operand mismatch",
    3: "ILL_ILLADR  illegal addressing mode",
    4: "ILL_ILLTRP  trap instruction executed: udf/bkpt (deliberate)",
    5: "ILL_PRVOPC  privileged opcode",
    6: "ILL_PRVREG  privileged register",
    7: "ILL_COPROC  VFP/NEON/coprocessor not implemented by this CPU",
    8: "ILL_BADSTK  internal stack error",
}


def load(path):
    with open(path, "rb") as f:
        head = f.read(2)
    if head == b"\x1f\x8b":
        with gzip.open(path, "rb") as f:
            return f.read()
    with open(path, "rb") as f:
        return f.read()


def u32(data, off):
    return struct.unpack_from("<I", data, off)[0]


def parse(data):
    if data[:4] != b"\x7fELF":
        raise ValueError("not an ELF file")
    if data[4] != 1 or data[5] != 1:
        raise ValueError("expected a 32-bit little-endian ARM core")
    phoff = u32(data, 0x1C)
    phentsize = struct.unpack_from("<H", data, 0x2A)[0]
    phnum = struct.unpack_from("<H", data, 0x2C)[0]

    threads, siginfo, files = [], None, []
    for i in range(phnum):
        off = phoff + i * phentsize
        p_type, p_offset, _vaddr, _paddr, p_filesz, _memsz = \
            struct.unpack_from("<6I", data, off)
        if p_type != PT_NOTE:
            continue
        pos, end = p_offset, p_offset + p_filesz
        while pos + 12 <= end:
            namesz, descsz, ntype = struct.unpack_from("<3I", data, pos)
            name_pad = (namesz + 3) & ~3
            desc_pad = (descsz + 3) & ~3
            desc = pos + 12 + name_pad
            if desc + descsz > len(data):
                break
            if ntype == NT_PRSTATUS and descsz >= 144:
                regs = struct.unpack_from("<18I", data, desc + 72)
                threads.append({
                    "pid": u32(data, desc + 24),
                    "r0": regs[0], "r1": regs[1], "r2": regs[2],
                    "r3": regs[3], "sp": regs[13], "lr": regs[14],
                    "pc": regs[15], "cpsr": regs[16],
                })
            elif ntype == NT_SIGINFO and descsz >= 16:
                signo, errno_, code = struct.unpack_from("<3i", data, desc)
                siginfo = {"signo": signo, "errno": errno_, "code": code,
                           "addr": u32(data, desc + 12)}
            elif ntype == NT_FILE and descsz >= 8:
                count, page_size = struct.unpack_from("<2I", data, desc)
                if 8 + count * 12 <= descsz:
                    entries = []
                    for k in range(count):
                        start, stop, fofs = struct.unpack_from(
                            "<3I", data, desc + 8 + k * 12)
                        entries.append([start, stop, fofs * page_size, ""])
                    parts = data[desc + 8 + count * 12:desc + descsz].split(b"\0")
                    for k, entry in enumerate(entries):
                        if k < len(parts):
                            entry[3] = parts[k].decode("utf-8", "replace")
                    files = entries
            pos += 12 + name_pad + desc_pad
    return threads, siginfo, files


def mapping_for(addr, files):
    for start, stop, fofs, name in files:
        if start <= addr < stop:
            return start, stop, fofs, name
    return None


def host_path(rootfs, guest_path):
    if not guest_path:
        return None
    if os.path.exists(guest_path):
        return guest_path
    if rootfs:
        candidate = os.path.join(rootfs, guest_path.lstrip("/"))
        if os.path.exists(candidate):
            return candidate
    return None


def decode(word, thumb):
    """Decode the trap encodings; return (verdict, text)."""
    if thumb:
        h = word & 0xFFFF
        if h & 0xFF00 == 0xDE00:
            return "b", "Thumb udf #%d (16-bit)" % (h & 0xFF)
        if h & 0xFF00 == 0xBE00:
            return "b", "Thumb bkpt #%d" % (h & 0xFF)
        if word & 0xFFF0F000 == 0xF7F0A000:
            return "b", "Thumb-2 udf.w (32-bit trap)"
        return None, None
    if word & 0xFFF000F0 == 0xE7F000F0:
        return "b", "ARM udf #%d (__builtin_trap / CHECK / abort)" % (
            ((word >> 8) & 0xFFF) << 4 | (word & 0xF))
    if word & 0xFF0000FF == 0xE1000070:
        kind = (word >> 20) & 0xF
        if kind == 0x2:
            return "b", "ARM bkpt (debug breakpoint used as a trap)"
        if kind == 0x4:
            return "tee", "ARM hvc (hypervisor call): needs a hypervisor, none here"
        if kind == 0x6:
            return "tee", ("ARM smc (secure monitor call): a TEE/OP-TEE request "
                           "with no secure world present")
    if word & 0xFFF00000 == 0xE1600000:
        return "tee", "ARM smc #imm (TEE request)"
    if word & 0xFFF0F000 == 0xF7F08000:
        return "tee", "Thumb-2 smc #imm (TEE request)"
    if word & 0x0FFFFFFF == 0x0160006E:
        return "tee", "ARM eret (return into an exception level that does not exist)"
    return None, None


def main():
    ap = argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("core")
    ap.add_argument("--rootfs", help="guest filesystem root for module bytes")
    args = ap.parse_args()

    try:
        data = load(args.core)
        threads, siginfo, files = parse(data)
    except (OSError, ValueError, struct.error) as exc:
        print(f"triage: {exc}", file=sys.stderr)
        return 1
    if not threads and not siginfo:
        print("triage: no NT_PRSTATUS/NT_SIGINFO notes; core looks truncated",
              file=sys.stderr)
        return 1

    print(f"core: {args.core}")
    if siginfo:
        name = SIGNAMES.get(siginfo["signo"], str(siginfo["signo"]))
        print(f"signal: {siginfo['signo']} ({name})  si_code={siginfo['code']}"
              f"  addr=0x{siginfo['addr']:08x}")
        if siginfo["signo"] == 4:
            print(f"  {ILL_CODES.get(siginfo['code'], 'unknown ILL_* code')}")
        elif siginfo["signo"] == 6:
            print("  a raised SIGABRT: abort()/assert(), not a CPU fault at all")
    print()

    for t in threads:
        thumb = bool(t["pc"] & 1)
        print(f"thread pid {t['pid']}: pc=0x{t['pc']:08x} lr=0x{t['lr']:08x}"
              f" sp=0x{t['sp']:08x} cpsr=0x{t['cpsr']:08x}"
              f" ({'Thumb' if thumb else 'ARM'})")
        print(f"  r0=0x{t['r0']:08x} r1=0x{t['r1']:08x}"
              f" r2=0x{t['r2']:08x} r3=0x{t['r3']:08x}")
        for label in ("pc", "lr"):
            addr = t[label] & ~1
            hit = mapping_for(addr, files)
            if hit:
                start, _stop, _fofs, mod = hit
                print(f"  {label} -> {mod or '[anonymous]'} +0x{addr - start:x}")
            else:
                print(f"  {label} -> no file mapping (wild jump?)")

    victims = [t for t in threads if t["pc"]] or threads
    if not victims:
        return 2
    t = victims[0]
    pc = t["pc"] & ~1
    hit = mapping_for(pc, files)
    print()
    if not hit:
        print("pc is not inside any recorded file mapping: this is a jump into")
        print("data, not an ISA mismatch — neither (a) nor (b).")
        return 0

    start, _stop, fofs, module = hit
    file_offset = fofs + (pc - start)
    path = host_path(args.rootfs, module)
    print(f"module: {module}")
    print(f"offset in file: 0x{file_offset:x}")

    if not path:
        print("module bytes unavailable; rerun with --rootfs pointing at the")
        print("extracted guest filesystem.")
        return 2

    with open(path, "rb") as f:
        f.seek(file_offset)
        raw = f.read(4)
    if len(raw) < 4:
        print("could not read the instruction word")
        return 2

    word = struct.unpack("<I", raw)[0]
    bytes_hex = " ".join(f"{b:02x}" for b in raw)
    print(f"instruction word: 0x{word:08x}   bytes: {bytes_hex}")
    verdict, text = decode(word, bool(t["pc"] & 1))
    if verdict == "tee":
        print(f"decode: {text}")
        print()
        print("VERDICT: neither (a) nor (b) as stated — this is a privileged/TEE")
        print("         call the emulator cannot service. QEMU has no EL3/secure")
        print("         world (has_el2=false, no OP-TEE image), so the exception")
        print("         is delivered to the app as SIGILL.")
        print("Cheapest fix: stub the TEE client library (libteec/optee_client or")
        print("the vendor's DRM TA glue) so the app's DRM probe succeeds, or")
        print("remove the app from autostart. Changing the CPU model does not")
        print("help: a53 with EL3 would trap to a monitor that does not exist.")
        return 0
    if verdict:
        print(f"decode: {text}")
        print()
        print("VERDICT: (b) deliberate trap. The binary asserted, it did not")
        print("         execute an instruction the CPU lacks. Find the")
        print("         assert message (un-redirect the launcher's stderr)")
        print("         and the missing precondition it names.")
        return 0

    print()
    print("No udf/bkpt pattern. Decode the mnemonic on the host with the")
    print("byte string, which is unique enough for a grep:")
    print(f"  arm-linux-gnueabihf-objdump -d {path} \\")
    print(f"    | grep -i -m3 '{bytes_hex}'")
    print()
    print("Then read the result this way:")
    print("  lda/stl/ldar/stlr/ldaex/stlex/sdot/udot/vrint*/vmaxnm/aese/sha*/")
    print("  crc32*  -> (a) ARMv8-A-only instruction, cortex-a15 cannot run it")
    print("  (objdump says 'undefined' or '.word' for a plain opcode)")
    print("          -> also (a): confirm with")
    print("             arm-linux-gnueabihf-readelf -A " + path)
    return 2


if __name__ == "__main__":
    sys.exit(main())
