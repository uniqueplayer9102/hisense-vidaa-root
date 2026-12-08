# VIDAA UI startup investigation

## Outcome

The current `rootfs-full` is **not a full TV userspace**. It contains the base
rootfs plus p22 (`/vendor/lib`), p23 (`/application`), and p26 (`/config`), but
omits the partitions containing the Hisense startup script, front-end binaries,
web assets, and MI middleware. The first proven blocker is missing files, before
the UI executes—not an OSD drawing failure.

## Fresh boot evidence

`diagnose-ui.sh` copied the existing tree into `/root/ui-diagnose.YSGZLf/rootfs`,
removed only the dfbtest launcher from that copy, built an initrd, and booted
QEMU under `timeout 110s`. Existing QEMU processes were checked first; none were
killed. Original rootfs, vendor binaries, graphics shim, and QEMU were unchanged.

Evidence: `/root/ui-diagnose.YSGZLf/serial`:

```text
691: /etc/init.d/rcS.utopia.linux: line 131: /usr/local/scripts/start-hisense.sh: No such file or directory
712: /application/mi_daemon_sys.bin: error while loading shared libraries: libmi_mw.so: cannot open shared object file: No such file or directory
719: /application/cpu_audio: error while loading shared libraries: libmi.so: cannot open shared object file: No such file or directory
823: start boot_animation
2776: UI_DIAG_BEGIN
2778: UI_PROC /proc/295 SystemService
2835: UI_PROC /proc/325 app_man
2953: ls: /usr/local/scripts/start-hisense.sh: No such file or directory
```

The guest snapshot at ~65 seconds also reports ENOENT for
`/usr/local/bin/boot_animation`, `/usr/local/bin/tvmain`, `/APPS/channelA`,
`/APPS/channelB`, `/vendor/lib/utopia/libmi_mw.so`, and
`/vendor/tvconfig/config/apollo/Customization3RDFunc.ini`.

The `/proc` enumeration found no `boot_animation`, `hisenseUI`, `tvmain`,
`systemserver`, `m7332_linux1`, or `mi_daemon_sys` process. `app_man` was alive:
PID 325, root, sleeping, 23 threads, `/dev/fb0` open as fd 58 and `/dev/binder`
as fd 62; main-thread wchan was `binder_thread_read`. This is a process manager
waiting for work, not evidence that the Hisense front-end has started.
`SystemService` PID 295 (UID 1022) is the MediaTek service, **not** the missing
Hisense `/usr/local/bin/systemserver`; its wchan was `hrtimer_nanosleep`.

Stock `ps` points to missing `/openbox/bin/ps`, and there is no `/bin/busybox` or
`tr` in this tree. The initial diagnostic therefore printed utility errors, but
the independent `/proc/*/comm`, status, and fd enumeration succeeded. The
checked-in script was subsequently adjusted to avoid assuming those utilities.

## Which process draws?

1. `/usr/local/bin/boot_animation` is the early animation renderer. `rc.local`
   prints `start boot_animation` unconditionally, then guards execution with
   `[ -x /usr/local/bin/boot_animation ]`; the guard is false here.
2. `/opt/hisenseUI/bin/hisenseUI` is the actual Cobalt UI engine. Its launcher is
   `/opt/hisenseUI/startgui.sh`, invoked by `start-hisense.sh` via `secure_exec`.
   The script uses `--url=file:///hisenseUI/index.html`, `DB_HOME=/var/tvservice`,
   and an LD_LIBRARY_PATH including `/usr/local/lib`, `/opt/hisenseUI/lib`,
   `/opt/libs`, and `/opt/cobalt/lib`. Both launchers redirect its output to
   `/dev/null`; remove **both** redirections in the next private experiment.
3. `start-hisense.sh` also launches Hisense `systemserver -D` and `tvmain -D`.
   They are absent here. `app_man` starts from `/basic/autorun.sh` independently;
   it can initialize DirectFB without the Hisense front-end existing.

## Verified against the actual eMMC payload

Read-only, `noload` loop mounts verified these paths. Copies of the launch
scripts, strings, path inventory, and wait-function disassembly are retained in
`/root/ui-payload.fxnlDj`. All loop mounts created by that evidence run were
unmounted and detached afterward; the dump was never written.

| Partition | Start sector | Sectors | Guest target | Important payload |
|---|---:|---:|---|---|
| p21 | 353537 | 81920 | `/vendor/lib/utopia` | `libmi_mw.so`, `libmi.so` |
| p37 | 1671427 | 491520 | `/usr/local` | `scripts/start-hisense.sh`, `bin/boot_animation`, `bin/tvmain`, `bin/systemserver`, `animation/hisense/animation.cfg` and PNGs |
| p38 | 2162947 | 1331200 | `/opt` | `hisenseUI/bin/hisenseUI`, `hisenseUI/startgui.sh`, UI libraries |
| p41 | 4497667 | 1228800 | `/APPS` | `channelA/hisenseUI`, `channelB/hisenseUI`, UI assets |

These are available in `/mnt/g/tvdump/mmcblk0.img`; no network or new TV dump is
needed. `run-ui.sh:73-84` folds in only p22/p23/p26, explaining the omission.
`scripts/vidaa-qemu/init.sh:70-94` already documents the broader mount map.

The p26 config must also appear at `/vendor/tvconfig/config`, not just `/config`.
The boot animation reads `/hidata/critical/config/critical.ini` and
`/hidata/model/config/config.ini`; these are p33 and p36. Hisense services use
p35 `/var/tvservice` and p39 `/var/local`.

## Before or after MI drawing?

**Before:** the actual front-end binaries never execute. Previous full-UI logs
show DirectFB surface setup by `app_man` and other clients, but that does not
mean boot animation or the VIDAA engine reached rendering. This fresh run has
no `SOFTOSD` calls at all after removing dfbtest. Existing MI warnings, missing
`fb1`, and black clears do not explain away the missing executable payload.

There is an additional concrete *next* dependency, not a demonstrated runtime
block in this absent binary: boot animation exports `waitDfbInited()` and its
disassembly at `0x13c04` calls `sem_open`, followed at `0x13c20` by `sem_wait`.
Strings identify `DFB_INITED` and:

```text
[BootAnimation:%4dL]INFO: just waitting dfb inited notification from systemserver ...
[BootAnimation:%4dL]INFO: received dfb inited notification from systemserver.
```

Do not restore only the animation ELF and mistake this likely follow-on wait
for a graphics regression. Its `-d` flag enables debug logging.

## Smallest next fix / experiment

Fix **rootfs assembly**, not `soft_osd.c`: populate p21/p37/p38/p41 at the targets
above in a unique private tree; mirror p26 at `/vendor/tvconfig/config`. Restore
the relevant model/critical/service/local data (p36/p33/p35/p39) before trying
the stock Hisense startup path. Keep dump mounts read-only and copy persistent
data into the private tree so reset/deploy scripts cannot alter the real dump.

For a narrow next boot, first restore p21 and p37, then launch `boot_animation -d`
with serial logging alongside the restored Hisense `systemserver`; inspect
whether it now loads and waits on `DFB_INITED`. This tests startup dependencies,
not the already-proven framebuffer pipeline. Full front-end startup additionally
requires p38/p41 and persistent configuration. Re-run `diagnose-ui.sh` on the
prepared tree and capture Hisense service/UI logs without `/dev/null` redirects.

Do not blindly pack all additional partitions into the present 500M-RAM initrd:
the inspected p21/p37/p38/p41 payload totals about 1.1 GiB uncompressed. Use a
selective startup payload or guest block/9p-backed mounts for a full rootfs.
Successful rendering after restoring these files is **not yet claimed**; Mali,
MI IPC, configuration, or unsupported blits may become subsequent blockers.

## Repository edits

Added only `scripts/vidaa-qemu/diagnose-ui.sh` and this report. No existing
rootfs, vendor source, ELF patch, graphics pipeline, or launcher was rewritten.
