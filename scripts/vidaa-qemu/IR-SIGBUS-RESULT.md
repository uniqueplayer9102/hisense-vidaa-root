# systemserver IR SIGBUS: framebuffer PFNMAP hole

## Fault evidence

Captured stock UI3 core notes in `/root/ir-dry.1796753566/serial.log`:

* `NT_SIGINFO`: signal 7, errno 0, code 2 (`BUS_ADRERR`), address
  **`0xadb07000`**.
* Faulting thread TID 749: PC **`0x414ab2a0`**, LR **`0xb477046f`**,
  R0/R3 `0xadb07000`, R1/IP 0, R2 `0x007e8ff8`.
* PC is libc `memset+0x30`: `stmiacs r3!, {r1, ip}`.
* LR resolves to `fbdevAllocateBuffer+0xde` in
  `/vendor/lib/directfb/directfb-1.4-0/gfxdrivers/libdirectfb_mstar_mi.so`.
  The call at offset `0xb46a` is `blx memset@plt`.
* `NT_FILE`: destination belongs to VMA `0xad31e000–0xaf2c2000`,
  `/dev/malloc`, file/MIU offset `0x38000000`.

The destination is `0x7e9000` into this VMA (one 1920x1080x4 buffer).
The corresponding MIU0 bus address is
`0x20000000 + 0x38000000 + 0x7e9000 = 0x587e9000`.
Virtual addresses vary with ASLR; the bus address and code path are stable.

## Cause

This is **not an external MMIO abort or an IR-register access**. The `ir`
thread initializes DirectFB and clears its framebuffer allocation.

The MStar BSP's `drivers/mstar2/drv/mpool/mdrv_mpool.c:253–270`,
`mpool_io_remap_range()`, installs PFNs only when
`!pfn_valid(pfn) || is_remap_cma_page(pfn)`. Other Linux RAM pages are
silently skipped, leaving a successful PFNMAP mmap without PTEs.

The emulated Linux RAM bank covers `0x20200000–0xe01fffff`, including
`0x587e9000`, so the framebuffer is treated as ordinary Linux RAM rather
than a hardware carveout. Its first store then produces `BUS_ADRERR`.
Adding an unimplemented QEMU MMIO region cannot repair missing guest PTEs.

## Smallest tested fix

Keep the full QEMU RAM backing, but advertise these two **ATAG_MEM** banks:

```
base=0x20200000 size=0x37e00000
base=0x5a000000 size=0x86200000
```

This excludes the 32 MiB MIU framebuffer window `0x58000000–0x59ffffff`
from Linux memory. For consistency, use matching `LX_MEM`/`LX_MEM2` values
and DT memory nodes. Changing only the command line or DT memory node was
tested and was insufficient: the stock kernel retained the full ATAG bank.
`memmap=33M$0x38000000` does not create this required MIU bus-address hole.

The fix was applied **transiently through QEMU's gdbstub**, not to the shared
board source, which was being edited by another session. No persistent
QEMU/guest code change was made by this investigation.

## Verification and reproduction

Successful test: `/root/ir-dtb.1796756696/serial.log`, bounded 300-second boot.
Lines 27–28 show separate memblock banks and the intended hole. Lines
8562–9002 show `fbdevAllocateBuffer` clearing front/back buffers, including
offset `0x7e9000`, successfully. No IR core-data output appeared. DirectFB
initialization reached the boot-animation notification at line 3573.

Retained diagnostic scripts are in
`/mnt/c/Users/Uni/AppData/Local/Temp/opencode/ir/`:

```sh
# Checks ps, uses a unique /root/ir-dtb.* directory, runs timeout-wrapped
# QEMU, patches ATAG_MEM through gdb before boot, and logs serial to a file.
sudo bash /mnt/c/Users/Uni/AppData/Local/Temp/opencode/ir/run2.sh
```

`driver-dtb.py` uses `/root/m7332-stock-analysis/vidaa-ui3-initrd.gz` and
`patch-atags.py`; its guest setup loads framebuffer/fake-MI modules and
preloads the existing fake-MI/soft-OSD libraries. The core capture handler
is modified only in the running guest. The baseline capture is reproducible
by using the same driver without `-S`/`-gdb` and the gdb patch, and omitting
the added `LX_MEM`/`LX_MEM2` overrides. Parse retained core notes with:

```sh
sudo python3 /mnt/c/Users/Uni/AppData/Local/Temp/opencode/ir/parse-core.py \
  /root/ir-dry.1796753566/serial.log
```

The captured head has nine missing 16-byte lines later in the dump; all
fault registers, SIGINFO, and NT_FILE notes cited above precede the first
missing line. It is not a complete core for general stack unwinding.
