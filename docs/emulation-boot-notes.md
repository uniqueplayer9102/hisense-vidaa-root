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

### Build and probe

In WSL, extract the [QEMU 10.2.0 source release](https://download.qemu.org/qemu-10.2.0.tar.xz)
on the Linux filesystem. The build uses a C compiler, Python, Meson, Ninja,
pkg-config, and the GLib, Pixman and libfdt development headers.

From the VIDAA repository directory in WSL:

```sh
sh scripts/vidaa-qemu/build-m7332.sh ~/qemu-10.2.0
~/qemu-10.2.0/build-m7332/qemu-system-arm -M m7332 \
  -kernel /mnt/g/tvdump/extract/kernel_b.bin \
  -dtb /mnt/g/tvdump/extract/dtb.bin \
  -append 'console=ttyS0,115200 earlycon=uart8250,mmio32,0x1f201300,115200n8' \
  -nographic -nic none -no-reboot
```

The early-boot model uses the primary memory bank, Cortex-A15 CPU emulation,
the GIC at `0x16001000`/`0x16002000`, and a 16550 UART with an eight-byte
register stride at `0x1f201300`. The latter is required even before Linux
initializes its own serial driver: the stock decompressor polls the UART line
status register at `0x1f201328`. The probe boots the dumped uImage without
attaching the TV's flash. Full VIDAA boot on this board requires more devices.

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
