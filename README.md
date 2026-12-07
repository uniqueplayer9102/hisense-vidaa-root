# Hisense 43A60GEVS (MT9602 / MStar M7332) - root & firmware research

Notes, tooling and reproducible steps from rooting a Hisense VIDAA TV at home,
on the owner's own device, and from dumping/analyzing its firmware for
emulation research.

## Device

| Field | Value |
| --- | --- |
| Model | `43A60GEVS_0010` (serial type `43A6GE`) |
| SoC | MediaTek **MT9602** (internal platform **MStar M7332**, `arm,m7332`) |
| CPU | 4 Cortex-A53 cores per the device tree; firmware runs in 32-bit ARM mode |
| OS | VIDAA **U09.09**, Chromium 111 browser, API 3.0.1 |
| Firmware | `V0000.09.09A.P0930` |
| Region | `EU_A` / `CZE` |
| Kernel | Linux 4.19.79+ (built 2025-09-30) |
| RAM | ~3.5 GB reported, 1.5 GB DRAM window in cmdline |
| eMMC | 3,959,422,976 bytes (`mmcblk0`, 7,733,248 sectors) |

## Root chain (summary)

1. **Write primitive** - the browser exposes `HiUtils_createRequest` and the
   `basic/fetcher` service (`vowOS.service.syncExecute("basic/fetcher", ...)`)
   reachable over `wss://localhost:9888`. `fetchFile` stages files into the JS
   service package tree as uid 314.
2. **Code execution as uid 314** - place a JS function in
   `/APPS/pkgs/tv.vidaa.jsservice.basic/CHA/functions/fetch/` and invoke it at
   `/function/basic/fetch/<name>`.
3. **Superwatch socket** - `/var/run/superwatch_socket` is `root:superwatch 0660`
   and uid 314 is in supplementary group 616, so the service passes the peer
   credential check.
4. **Command 55 (RunIpkRestoreCommand) injection** - the daemon composes a shell
   command from the message and evaluates the package name unquoted as root:
   `<pkg>;<channel>` with `$( ... )` inside the package name executes as root
   with full capabilities (`CapEff 0000003fffffffff`).
5. **Listener** - a script run from the injection context starts a root shell
   on TCP 2325+ that inherits full capabilities.

An alternative documented path on this SoC family is the opkg IPK install
(superwatch command 53), whose postinst also runs as uid 0 with full caps.

> This is the vendor's own bug. No memory corruption exploit is involved.

## What's in this repo

- `docs/` - device facts, partition map, kernel cmdline, kernel config, notes
- `scripts/` - MQTT remote-control client, fetcher probes, superwatch payloads,
  full eMMC dump pipeline, partition carving, userland chroot helper

## Reproducing the firmware analysis

1. Pair with the TV over MQTT (LAN, 4-digit PIN on screen).
2. Serve the probe pages and have the TV browser open them
   (`scripts/recon-server.py` + the `explorer2.html` shell).
3. Use the fetcher write to drop the payload JS into the service tree,
   invoke it, and use the superwatch socket from there.
4. Dump the eMMC to a PC with `scripts/dump-receiver.ps1` (TV side streams
   `dd | gzip | netcat`).
5. Carve partitions with `scripts/carve-parts.sh` and enter the userland with
   `scripts/chroottest.sh` (qemu-arm + binfmt in WSL).

## Emulation

### Full-system stock kernel (works, with a custom board model)

The stock kernel is 32-bit ARM and built only for the MStar platform
(`CONFIG_ARCH_MSTAR=y`, `CONFIG_MSTAR_M7332=y`, no `ARCH_VIRT`/`MULTI_V7`), so
it will not boot on QEMU's `virt`, `vexpress` or `realview` boards. We added an
experimental `-M m7332` machine to QEMU 10.2.0 instead. It boots the dumped
`kernel_b.bin` and `dtb.bin` and reaches VIDAA's own SysV init and startup
scripts when the dumped rootfs is supplied as an initramfs:

```sh
sh scripts/vidaa-qemu/build-m7332.sh ~/qemu-10.2.0 ~/qemu-m7332-build
sh scripts/vidaa-qemu/run-stock.sh
```

`run-stock.sh` repacks `rootfs_b.bin` with `make-initrd.py` and blacklists five
initcalls that need real MStar hardware. In particular, the EMAC probe hits an
explicit `BUG()` at `drivers/mstar2/drv/emac/mdrv_emac_v3.c:4147` because its
DMA pool is zero-sized, which kills PID 1. See `docs/emulation-boot-notes.md`
for the observed boot log, the memory map and the remaining gaps (no
framebuffer, missing partitions, no `devpts` in this kernel build). Earlier
attempts on generic boards are kept in `scripts/kernel-boot-attempt.sh` and
`scripts/kernel-a64-attempt.sh`.

### Userland emulator (works)

`scripts/tvemu-setup.sh` assembles a full VIDAA chroot in WSL from the eMMC
image: every partition is attached with loop devices at its native mountpoint
(`/usr/local`, `/opt`, `/config`, `/var/local`, ...), the TV's own busybox
applets and ~410 vendor shared libraries are linked in, and the real
`/etc/init.d/rcS` + `/etc/rc.d/rc.local` boot chain runs. It reaches
`signal systemserver ready`, starts `boot_animation`, and launches the vendor
services (which stop at missing `libmdroid.so` — a library that isn't on the
TV image either).

Prerequisites: WSL Ubuntu with `qemu-user-static`/binfmt, the eMMC dump on
`G:\tvdump`, and root in WSL:

```sh
sudo sh /mnt/g/tvdump/tvemu-setup.sh
```

The TV's own Node.js 20.9.0 runtime (`phoenix`) also runs under qemu-arm in
this chroot — see `scripts/phoenix-test.sh`. This gives a real environment for
running VIDAA's JS services without the TV.

## Damage control / teardown

- Delete the listener script `/var/local/start_root.sh`, kill the netcat
  listeners and delete `/dev/shm/rs`, then reboot.
- A factory reset clears `/var/local` and `/data` as well.

## Disclaimer

Everything here was done on the owner's own TV, for research and curiosity.
Rooting voids warranties and can brick devices. Do not use this against
devices you do not own.
