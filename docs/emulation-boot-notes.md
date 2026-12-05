# Emulation boot notes (2026-12-05)

Tested with QEMU 11.1 (Windows) for system emulation and qemu-arm user
emulation inside WSL Ubuntu for the rootfs.

## 1. Kernel in QEMU - does not boot

The vendor kernel is built for the MStar platform only:

```
CONFIG_ARCH_MSTAR=y
CONFIG_ARCH_MSTAR_CA12=y
CONFIG_MSTAR_M7332=y
```

There is no `ARM_VIRT`, `VEXPRESS` or `MULTI_V7` support, so no QEMU machine
matches its machine descriptor.

Attempts (10 s each, `-nographic`, `console=ttyAMA0`):

- `-M virt -cpu cortex-a15` - no output at all
- `-M vexpress-a9 -cpu cortex-a9 -dtb dtb.bin` - no output at all

The kernel dies before any console output; without `DEBUG_LL` there is no
early printk either. Booting it would need kernel source rebuilt for a QEMU
machine, or a custom M7332 machine model in QEMU.

## 2. Userland in qemu-arm chroot - works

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
- The TV's ARM binaries (bash, init, awk, ...) run fine under qemu-arm;
  `/bin/sh` must be recreated as a symlink to `/openbox/bin/bash` in the
  extracted rootfs.

## 3. Next steps if continued

- Provide a fake `/proc/boottime`, `/dev/shm` flags and stub modules so rcS
  progresses further.
- Use `unshare -m` so bind mounts do not depend on the host mount setup.
- Mixed-arch chroot (x86 host tools + ARM vendor binaries) works in
  principle with binfmt, but the WSL bind mounts failed in this session.
- Long term: QEMU machine model for M7332, or kernel rebuilt with
  `ARCH_MSTAR` plus a QEMU-supported machine.
