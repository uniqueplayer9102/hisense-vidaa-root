# VIDAA emulation boot notes

## Run the firmware in QEMU

From the repository directory in PowerShell, run:

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\scripts\vidaa-emulate.ps1
```

The launcher uses the `mmcblk0.img` and `parts.csv` in `G:\tvdump`. Use
`-DumpDirectory 'D:\other-dump'` to select a different directory, or `-Slot a`
to boot the other SquashFS root (partition 19 instead of slot B's partition 20).

The host needs Windows QEMU (`qemu-system-arm.exe` and `qemu-img.exe`) and
WSL Ubuntu with Python 3.9+, `dpkg` and `qemu-utils`. The launcher locates QEMU
on PATH or in `C:\Program Files\qemu`; use `-QemuDirectory` or `-Distro` to
override the defaults. The first run fetches a checksum-pinned Debian armhf
kernel and static BusyBox into `%LOCALAPPDATA%\vidaa-emulator\cache`.

**Shell mode** opens the TV's own Bash with application, middleware,
configuration and data partitions mounted. For example:

```sh
busybox uname -rm
busybox mount
ls /APPS /opt/hisenseUI
exit
```

**Boot mode** starts VIDAA's SysV init and vendor startup scripts. Allow about a
minute for the serial shell. To capture the serial output, choose a new log path:

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\scripts\vidaa-emulate.ps1 -Mode Boot -SerialLog .\vidaa-boot.log
```

Press Ctrl+A, then X to quit QEMU, or run `busybox poweroff -f` from the guest.
The VM has no network adapter. It preserves
the eMMC offsets from `parts.csv` in a generated GPT on a temporary QCOW2
overlay. The original dump is opened read-only, and guest changes are discarded
on exit.

### Virtual display

Add `-Display gtk` (or `-Display sdl`) to attach a virtio GPU. The 4.19 guest
kernel's `DRM_VIRTIO_GPU` driver then creates `/dev/fb0`, which QEMU shows in a
window (or captures headlessly). This is a generic virtual framebuffer: it is
not the TV's M7332 display controller and does not make the native VIDAA menu
render.

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\scripts\vidaa-emulate.ps1 -Display gtk
```

## What boots

Tested on Windows QEMU 11.1 with Cortex-A15 CPU emulation. The guest kernel is
Debian Linux 4.19.316 (`4.19.0-27-armmp`), a build for the virtual board. Shell
mode preserves the original SquashFS symlinks and modes; it opens VIDAA's Bash
3.2.57 and makes the apps and middleware available at their original paths.

Boot mode reaches VIDAA SysV init 2.89, `rcS.utopia.linuxB`, `rc.local`,
`systemserver`, `app_man` and runlevel 3 on slot B. The M7332 framebuffer module cannot
load in the VM, and `app_man` reports `DirectFBCreate() failed`. The native TV
menu depends on that graphics stack. OP-TEE and TV peripherals also require
hardware support outside the current VM.

## Stock kernel on an M7332 board model

The vendor Linux 4.19.79+ kernel is built for the MStar platform only:

```
CONFIG_ARCH_MSTAR=y
CONFIG_ARCH_MSTAR_CA12=y
CONFIG_MSTAR_M7332=y
```

The vendor configuration fixes the physical memory base at `0x20200000`.
Slot B's uImage loads and enters at `0x20208000`. The dumped DTB identifies four
Cortex-A53 cores, though Linux and the VIDAA userland run in 32-bit ARM mode.

### Source releases

- [HOTV-SeriesU5](https://github.com/opensource-smarttv/HOTV-SeriesU5) lists
  `43A60GEVS`; its public tree contains userspace packages.
  [SmartTV-SeriesVidaaU5](https://github.com/opensource-hisense/SmartTV-SeriesVidaaU5)
  adds `kernel` and `uboot` version files. Its [kernel file](https://github.com/opensource-hisense/SmartTV-SeriesVidaaU5/blob/main/kernel)
  names Linux 4.9.118.
- [realme Smart TV 4K](https://github.com/realme-kernel-opensource/realme_Smart_TV_4K-kernel-source/tree/4fad23ca0238fed45bc26440f59a993baf84fd61)
  is based on Linux 4.19.79 and includes `arch/arm/mach-m7332` and the M7332 DTS.
  It is a different vendor build; the `drivers/mstar2` tree is absent from that
  checkout.
- [TCL mt9221](https://github.com/TCLOpenSource/mt9221/tree/098aa173622fa59a5531b9b01d8f9fc3b0e539f8)
  is Linux 4.19.116 and includes additional M7332 HAL code under
  `drivers/mstar2/hal/m7332`.

### Build and boot the stock userspace

In WSL, extract the [QEMU 10.2.0 source release](https://download.qemu.org/qemu-10.2.0.tar.xz)
on the Linux filesystem. The build uses a C compiler, Python, Meson, Ninja,
pkg-config, and the GLib, Pixman and libfdt development headers. From the
repository directory:

```sh
sh scripts/vidaa-qemu/build-m7332.sh ~/qemu-10.2.0 ~/qemu-m7332-build
sh scripts/vidaa-qemu/run-stock.sh
```

`run-stock.sh` unpacks `rootfs_b.bin`, adds a tiny `/init` that mounts
`/proc`, `/sys` and `/dev/shm`, packs the result as a gzip `newc` initramfs
(`make-initrd.py`, no host `cpio` needed), and boots the stock kernel with it.
All paths can be overridden with `DUMP`, `WORK`, `QEMU`, `MEMORY` and `JOBS`.

The board model uses the primary memory bank at `0x20200000`, four Cortex-A15
CPUs, the GIC at `0x16001000`/`0x16002000`, and a 16550 UART with an eight-byte
register stride at `0x1f201300`. The latter is needed before Linux's own serial
driver: the stock decompressor polls the UART line status register at
`0x1f201328`.

Two vendor quirks matter:

- `CONFIG_MP_PLATFORM_ARM_64bit_BOOTARGS_NODTB=y` makes the kernel ignore the
  DTB's `linux,initrd-start/end` and read `initrd=` from the ATAG command line.
  `m7332.c` appends that value after `arm_load_kernel()` has placed the image.
- `CONFIG_HAVE_ARM_ARCH_TIMER` is unset; the local timer is driven over CP15
  with PPI 30, wired to `CNTP` rather than an `arm_mptimer` device.

These initcalls require real MStar hardware and are blacklisted so userspace
can start:

```
mstar_mci_init,ehci_hcd_init,msb250x_udc_init,mzc_driver_init,mstar_emac_drv_init_module
```

`mstar_emac_drv_init_module` is essential: its probe hits an explicit
`BUG()` at `drivers/mstar2/drv/emac/mdrv_emac_v3.c:4147` when the DMA pool is
zero-sized (`alloRAM_VA_BASE = 0x0`, `alloRAM_SIZE = 0x0`). Without the
blacklist the BUG kills PID 1 and the kernel panics. Networking is disabled in
the guest anyway (`-nic none`).

Observed with the dumped rootfs:

```
Trying to unpack rootfs image as initramfs...
Run /init as init process
VIDAA_STOCK_ROOTFS_INIT
INIT: added agetty on ttyS0 with id S0
/etc/init.d/rcS.utopia.linux
CC_THIRD_PARTY_APP_AS_NON_ROOT to exec [MountService]
[DowngradeNFX]Timer count down[20]
```

So the stock kernel reaches VIDAA SysV init, `rcS`, `rcS.utopia.linux` and the
vendor services. Many hardware-dependent steps still fail (missing eMMC
partitions, no framebuffer, `devpts` is not compiled into this kernel,
`kdrv_xc.ko` cannot load), so the native UI does not render. Earlier, a small
BusyBox initramfs was used to prove the kernel could reach userspace with
`VIDAA_STOCK_INIT_OK`.

### Experimental framebuffer and GPU

The stock kernel has `CONFIG_FB=y` but no concrete framebuffer or simplefb
driver, and `CONFIG_FB_SIMPLE`/`CONFIG_FB_ARMCLCD` are disabled. The vendor
userspace ships `mstar_fbdev_mi.ko`, but it depends on `mik.ko`, which in turn
needs `*_IMPL_*` symbols from `kdrv_xc.ko`. On QEMU that module fails at
`sysfs: cannot create duplicate filename` in `KDrv_XC_CreateSysFS`, so the
chain never reaches `/dev/fb0`.

`run-ui.sh` takes a different route: `fbmodule/m7332_fb.c` is a small loadable
module built against the prepared MStar 4.19 tree (`CONFIG_MODVERSIONS` is
off, so the stock vermagic is enough). It registers a 1920x1080x32 `/dev/fb0`
backed by RAM at `0x38000000`, and the QEMU machine periodically snapshots
that window to a PPM when any pixel changes. Set `CAPTURE` to choose the path.

```
sh scripts/vidaa-qemu/run-ui.sh
python3 scripts/vidaa-qemu/ppm-to-png.py /root/m7332-stock-analysis/frame.ppm frame.png
```

The script also folds `mslib` into `/basic/lib` (with SONAME links) and copies
the `vendor/lib`, `application` and `config` partitions into the initramfs.
With those present the boot reaches `start boot_animation`, `app_man` and
DirectFB fusion initialization:

```
[WARN] Detect 'app_man' MAP_FIXED mmap to the range reserved for DFB ...
commandline read: app_man
```

At that point `app_man` crashes in `try_module_get` via `chrdev_open` on an
invalid cdev owner pointer, and nothing has been drawn to the framebuffer
yet. The Mali module loads but its probe fails with `HW product - Unknown
GPU ID 0` because the GPU registers are not modelled. Fixing either would
need considerably more vendor-device emulation; the framebuffer/capture
infrastructure is in place for that work.

### UI bring-up findings

Debugging the last mile produced a consistent crash chain. Each step removes
one crash and exposes the next hardware dependency:

1. `kdrv_xc.ko` fails at `KDrv_XC_CreateSysFS` with
   `sysfs: cannot create duplicate filename /devices/virtual/scaler/...`.
2. `mik.ko` registers a char device (`__register_chrdev`) and then fails with
   `-EIO`, leaving a stale cdev. When `app_man` opens it, `chrdev_open` ->
   `cdev_get` -> `try_module_get` faults on the freed module owner pointer.
   Skipping `insmod mik.ko` in `rcS.utopia.linux` removes this crash.
3. zram's hardware compression path then faults independently:
   `crypto_compress` -> `MZC_hybrid_compress` -> `mhal_lenc_cmdq_set` NULL
   dereference. Wrapping the `rc.local` zram block in `if false; then`
   removes it.
4. With both skipped, `app_man` survives and DirectFB initializes, but
   `MI_SYS_Init()` fails with `0x9` because `/dev/mik/sys` is absent.
5. Restoring `mik.ko` with `MI_FLASH_INIT=0` and `MI_TUNER_INIT=0` in
   `mik_init.ini` gets past the eMMC-by-name lookup, but then fails at
   `_MI_SYS_InitMemPool` (`Error 0x3`) because the fixed MIU/CMA carveouts in
   `application/MMAP_MI.h` are not backed by emulated hardware.

Forcing `system=fbdev` in the four `directfbrc` files does not bypass this:
the vendor DirectFB ships only `systems/libdirectfb_devmem.so`, so `fbdev`
is reported as unsupported. VIDAA's DirectFB always goes through the MStar
`devmem` system plus the `mstar_mi` graphics driver, which talks to GOP
registers and the MI OSD/display APIs.

Stubbing the MI layer in userspace (`fakemi/`, `fake_mik.ko`) gets the stack
further: with `MI_HWCAPS_Init` stubbed and the real `MI_SYS_Init` running,
`MI_DISP_Init` succeeds and DirectFB opens `/dev/fb0`. `DirectFBCreate` then
fails with `DFB_UNSUPPORTED` because no MStar OSD/GOP screen can be
registered on the emulated hardware.

Hisense also publishes the DirectFB source (with the MStar MI graphics
driver, the devmem/fbdev system modules and the MI headers in
`DependencyLib/ARM/*.tar.gz`) in
[SmartTV-SeriesVidaaU7_NT](https://github.com/opensource-hisense/SmartTV-SeriesVidaaU7_NT).
The MI SDK headers (`mi_disp.h`, `mi_osd.h`, `mi_sys.h`, `mi_common.h`,
...) are in `oss/part2/directfb/directfb_1.4.2/1.4.2/DependencyLib/ARM/mi.tar.gz`
and `mi_mtk_c4tv.tar.gz`; the earlier question "where is mi_disp.h" is
answered by those archives.

The MStar fb ioctl contract (from the published `mstar_mi` driver) is:

- `FBIOGET_DFB_RESERVED` non-zero, `FBIOGET_BOOTLOGO_USED`,
  `FBIOGET_MEM_INFO` with a valid range;
- `DLBM_BACKVIDEO` requires `ypanstep`/`ywrapstep` and two frames.

After implementing these, DirectFB initializes its layer, double-buffers and
pans on the emulated framebuffer (`pan yoffset 1080` alternates with 0). It
still cannot paint: the software rasterizer reports
`Genefx: Could not lock destination/source`, because every surface pool in the
TV's devmem system is backed by MStar CMA/MI hardware (`mi_memory_backend.c`,
`utopia_memory_backend.c`, `sti_memory_backend.c`). The TV image ships no
plain-memory backend and no fbdev system module.

Next step for actual pixels: build the open-source `systems/fbdev` module (and
optionally a software gfxdriver) from the U7 tree for ARM and load it into the
vendor DirectFB, so surfaces come from the framebuffer instead of MI CMA.

That module was then built with `scripts/vidaa-qemu/build-fbdev-system.sh`
(exporting `directfb_fbdev`, the name DirectFB looks up for `system=fbdev`).
With it loaded, the fb pool locks succeed and the physical addresses match
the framebuffer. Two more issues were fixed:

- The MIU CPU offset in `directfbrc` must be identity (`mst_miu0_cpu_offset=0`),
  otherwise DirectFB adds `0x20000000` and writes to the wrong memory.
- A windowed primary surface still went through an MMA/IOMMU allocation that
  fails (`/dev/mma` returns `ENOTTY`). Calling
  `SetCooperativeLevel(DFSCL_EXCLUSIVE)` before `CreateSurface()` avoids it.

After those, a small DirectFB test app reports `OK` for every `SetColor`,
`FillRectangle` and `Flip`, and DirectFB pans between its two buffers.

`fakemi/soft_osd.c` implements the MI OSD drawing path in userspace
(surface create/clear/fill/bitblit, window and layer handles, flips), with the
remaining `MI_OSD_*` entry points stubbed in generated assembly. The key
missing piece was that `MI_OSD_SurfaceCreate` ignored the physical address
DirectFB passes and allocated detached heap memory. For AP-owned physical
surfaces inside the framebuffer range it now aliases the `/dev/fb0` mapping
(with bounds and ownership checks), and the primary plane presents through
`FBIOPAN_DISPLAY`.

With that fix the DirectFB test app produces real output in the captured
framebuffer: eight 240x1080 colour bars, i.e. 1920x1080 with 8 colours of
259200 pixels each (verified capture SHA-256
`4218efa5ce1a24bee149651fec4587bc31953210d0c8a4ae8fb367fbaf4df5bc`).
`scripts/vidaa-qemu/SOFTOSD-RESULT.md` and `repro-softosd.sh` record this.
The full VIDAA UI still does not paint: it creates OSD surfaces but never
issues fills, so it is blocked earlier in its own startup.
Reading it turned the bring-up into a sequence of specific driver contracts:

- `FBIOGET_DFB_RESERVED` must report non-zero, or DirectFB closes the fb.
- `FBIOGET_MEM_INFO` must return a valid physical range, or DirectFB tries
  to set up IOMMU/OSD memory instead.
- The mode test uses `DLBM_BACKVIDEO`, which returns `DFB_UNSUPPORTED`
  unless `fix.ypanstep` or `fix.ywrapstep` is non-zero, and then needs two
  frames of framebuffer memory (`yres_virtual *= 2`).

With those implemented in `m7332_fb.ko` (plus `fb_pan_display`, two frames
reserved, and a zero-fill fallback for unknown read ioctls), DirectFB
initializes the layer, allocates a 1920x1080 ARGB surface and uses its generic
software rasterizer. The vendor `directfbrc` is then kept as-is (`devmem`),
since the TV build has no fbdev system module. The host capture reads both
frames so the front and back buffers can be inspected.

### Earlier `qemu-arm` chroot

Extract the active rootfs (Squashfs, lzo, `mmcblk0p20`) and copy it to a Linux
ext4 filesystem (DrvFs loses symlinks and modes), then:

```
chroot /root/tvrootfs /openbox/bin/bash -c 'echo ok'
```

- `/sbin/init` is **sysvinit 2.89**; it runs but needs `/run/initctl`
  (fifo) and a proper PID 1 context - it stops with
  `timeout opening/writing control channel /run/initctl` under qemu-user.
- Running `/etc/init.d/rcS` directly executes the real boot script: the
  vendor boot chain starts, mounts/insmod steps fail (no hardware), and it
  reaches `rcS.utopia.linux` where SELinux setup and the M7322 application
  stage fail. It never reaches a UI.
- The TV's ARM binaries (bash, init, awk, ...) run under `qemu-arm`.
  The Windows-extracted copy needed its `/bin/sh` symlink restored; the
  SquashFS image already contains it.
