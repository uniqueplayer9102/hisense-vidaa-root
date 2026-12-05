# Hisense 43A60GEVS (MT9602 / MStar M7332) - root & firmware research

Notes, tooling and reproducible steps from rooting a Hisense VIDAA TV at home,
on the owner's own device, and from dumping/analyzing its firmware for
emulation research.

## Device

| Field | Value |
| --- | --- |
| Model | `43A60GEVS_0010` (serial type `43A6GE`) |
| SoC | MediaTek **MT9602** (internal platform **MStar M7332**, `arm,m7332`) |
| CPU | ARMv7 (Cortex-A12 config string in kernel config), 4 cores, SMP |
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

## Emulation notes

- The kernel is a uImage (p5/p6), DTB on p9 (`arm,m7332`), rootfs is a Squashfs
  (lzo) on p19/p20, root mounted through dm-verity (`/dev/dm-0`,
  `verifiedbootstate=green`).
- Full system emulation is hard: QEMU has no M7332 machine and the vendor
  drivers (`kdrv_*`, `mstar_fbdev`) do not exist there.
- Practical route: run the extracted userland under `qemu-arm` (this repo's
  chroot helper) - the TV's own bash and vendor binaries execute fine.

## Damage control / teardown

- Delete the listener script `/var/local/start_root.sh`, kill the netcat
  listeners and delete `/dev/shm/rs`, then reboot.
- A factory reset clears `/var/local` and `/data` as well.

## Disclaimer

Everything here was done on the owner's own TV, for research and curiosity.
Rooting voids warranties and can brick devices. Do not use this against
devices you do not own.
