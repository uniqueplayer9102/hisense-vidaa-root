# sdkCore SIGABRT: what the latest boot proves and the cheapest next fixes

## What this boot shows

`run-ui.sh` (`TIMEOUT=300`, `M7332_FB_CAPTURE_ALL=1`) reached the stock front
end: `systemserver`, `boot_animation`, `tvmain` all started, the preload logged
`SOFTOSD[pid]: loaded in ...` for all three, MI OSD `FillRect` was called once,
and four `M7332FB` devices registered at `0xf0000000 + n*0xfd2000`. Two crashes
followed:

| Core | Signal | Reading |
|---|---|---|
| `core_sig6_pid313_sdkCore@hisenseUI` | SIGABRT (6) | the VIDAA/Starboard engine called `abort()` — a deliberate fatal error, not memory corruption |
| `core_sig4_pid1229_netflix` | SIGILL (4) | `udf`/`__builtin_trap` — the Netflix engine hit a `CHECK()`/fatal assert |

`get Model FAILED` is 0 and no `project_id.ini` error appears, so the
model-configuration fix is still good. `Could not mmap the framebuffer`,
`No layers available` and `_MI_OS_Pa2Kseg` are all 0 as well.

Compared with the earlier model-config run in `MODEL-CONFIG-RESULT.md`
(`SurfaceCreate 2`, `FillRect 2`, 0 flips), this run has `SurfaceCreate 0`,
`FillRect 1`, `present 0`, `flip 0`. So the engine died **earlier** this time,
before creating any MI OSD surface. The captures agree: the only frames with
more than one RGB value are stale RAM contents, and the last four are uniform —
nothing in the UI ever composited.

**Nothing is drawn because the compositor never got as far as a flip; the black
frames and the crash are the same problem, not two.**

## The three candidate causes, cheapest test first

### 1. The preload is missing from the one process that crashes (5 minutes)

The log shows the shim in `systemserver`, `boot_animation` and `tvmain` — but
**not in `hisenseUI`**, which is exactly the process that dumped core. The
`hisenseUI` launcher is `/opt/hisenseUI/startgui.sh`, invoked by
`start-hisense.sh` via `secure_exec`; `secure_exec` drops `LD_PRELOAD`, and
`fix-libmi-mw-preload.py` only re-adds `libmi_mw.so`, restoring
`LD_PRELOAD=$MW_OLD_PRELOAD` again around `tvmain`.

If `hisenseUI` really runs without `libfakemi.so`, every `MI_OSD_*` call it
makes lands in the real `libmi.so`, whose `/dev/mik` backend is `fake_mik.ko`
returning zero-filled structs — a perfect way to hand DirectFB a null handle and
get a tidy `abort()`.

Check and, if confirmed, fix:

```sh
grep -a 'loaded in' serial | grep -c hisenseUI      # want >= 1
# in the private tree only:
sed -i '1a export LD_PRELOAD=${LD_PRELOAD:+$LD_PRELOAD:}/basic/lib/libfakemi.so:/basic/lib/libsoftosd.so' \
    rootfs-ui/opt/hisenseUI/startgui.sh
```

### 2. MMA / IOMMU allocation (already the documented blocker)

`MODEL-CONFIG-RESULT.md` pinned the driver-side failure to

```text
[DFB] _mi_MMA_Alloc, 219, call MI_OS_AllocateIommuMemory failed!
[DFB][MMA] Failed to mma_alloc
```

`_mi_MMA_Alloc` needs a MIU bus address for every non-primary surface. Three
ways out, in increasing effort:

1. **Avoid the driver.** The vendor DirectFB ships without an `fbdev` system
   module, but `build-fbdev-system.sh` already builds one from the Hisense
   source. Run DirectFB as `system=fbdev` + software rasterizer and leave
   `mstar_mi` out of the config entirely; drawing then uses the known-good
   `/dev/fb0` path from `SOFTOSD-RESULT.md`. Cobalt's GL/EGL needs are a
   separate question (below), so this buys you a working UI pipeline rather
   than a working Cobalt.
2. **Fake the allocator in userspace.** Interpose `MI_OS_AllocateIommuMemory`
   (and its free/query partners) in the preload with a bump allocator over the
   MIU window that is now carved out of Linux RAM (`0x58000000`,
   see `IR-SIGBUS-RESULT.md`), returning `0x20000000 + offset` bus addresses.
   This only works if `libmi.so` reaches the symbol through the PLT; verify with
   `arm-linux-gnueabihf-nm -D .../libmi.so | grep -i iommu` and a backtrace
   from step 0.
3. **Fake it in the kernel.** `fake_mik.ko` already logs every ioctl with its
   command and size. Find the command that precedes the failure line, and
   return a valid `{phyAddr, busAddr, size}` instead of zeros.

### 3. The `DFB_INITED` handshake (explains a black screen even after a fix)

`boot_animation` blocks in `sem_wait` until `systemserver` posts `DFB_INITED`
(`UI-STARTUP-RESULT.md`). If `systemserver`'s own DirectFB init fails — same
MMA path — the animation waits forever and the screen stays black even though
the UI process is alive. Do not read an all-black capture as "drawing
regressed": check for the `received dfb inited notification` line.

### 4. The wall behind all of these: no GPU

`sdkCore` is Cobalt/Starboard; a Starboard engine that cannot create its
graphics system also calls `abort()`, and the V8 fatal checks in the Netflix
engine are exactly the `udf`-shaped SIGILL this boot shows. The emulator models
no Mali GPU, so `eglGetDisplay`/`libmali` will fail unless something stubs it.
The current greps do not cover this at all — see the info list below.

## What to run before changing anything

`scripts/vidaa-qemu/diagnose-uicore.sh` (new) assembles the normal UI tree and,
in that private copy only, does four things: enables the preload's new
fatal-signal logger, un-redirects `start-hisense.sh`/`startgui.sh` from
`/dev/null` to a log the console mirrors, boots under a timeout, and prints a
report (shim coverage per process, `VIDAA_CRASH` context, core names, DFB/MMA
marker counts, unresolved config paths, console tail, frame statistics).

```sh
sh scripts/vidaa-qemu/diagnose-uicore.sh /root/uicore-run1     # ~6 min
```

`fakemi/fake_mi.c` now installs a `SIGSEGV/SIGBUS/SIGABRT/SIGILL/SIGFPE/SIGSYS`
handler when `VIDAA_CRASH_LOG=1`. It writes, to `/dev/kmsg` (serial) and with
only async-signal-safe calls:

```text
VIDAA_CRASH pid=313 sig=6 code=-6 addr=0x... pc=0x... lr=0x... sp=0x...
VIDAA_MAPS_BEGIN
<the crashing process's /proc/self/maps>
VIDAA_MAPS_END
```

Resolve the crash site on the host, using the map line that contains `pc`:

```sh
arm-linux-gnueabihf-addr2line -f -C -e <module> $((pc - map_start))
```

If `pc` is in `libc.so.6` at `abort`/`raise`, repeat with the caller offset from
the stack scan (`lr` is usually inside the aborting function), or run the
launcher by hand in a guest shell with stderr visible — that is where the
`FATAL: ...` sentence before `abort()` appears.

`run-ui.sh` also accepts `TIMEOUT`, `SERIAL_FILE` and `EXTRA_SETUP` now, so a
plain boot no longer has to be wrapped in a PowerShell string.

## Information that would move this fastest

1. **The unfiltered serial log of one run**, especially the 30 s before the
   core message. The filtered greps hide the sentence that explains the abort.
2. Output of `grep -aiE 'egl|gles|mali|fbdev|directfbrc|gfxdriver|Sky|Starboard|cobalt|v8' serial`
   — and the content of `/etc/directfbrc` plus any `DFB_*`/`DIRECTFB_*`
   environment in the TV's own launchers.
3. `arm-linux-gnueabihf-nm -D libmi.so | grep -iE 'iommu|mma|alloc'` and the
   same for `libdirectfb_mstar_mi.so`, so the interposable symbol names are
   known instead of guessed.
4. Whether `gdb`, `strace` or `addr2line` exist inside the TV rootfs
   (`ls /openbox/bin /usr/bin`), and the size/`ls -l` of the two `/var/crash`
   cores — a full-size core plus a guest `gdb` would make step 0 unnecessary.
5. Which run is the reference failure: this 300 s one, or
   `/root/luna-ui-20261209` (which reached `SurfaceCreate` but had `MMA`
   failures). The two differ in how far the engine gets, so a diff of the two
   logs up to the first crash is the most informative artefact you have.

## Repository changes

- `fakemi/fake_mi.c`: opt-in fatal-signal logger (`VIDAA_CRASH_LOG=1`), plus
  `VIDAA_LOG_IOCTL=0` to silence the per-ioctl trace. Existing shim behaviour is
  unchanged when the variables are unset.
- `run-ui.sh`: `TIMEOUT`, `SERIAL_FILE`, `EXTRA_SETUP` (documented inline).
  Default behaviour without them is identical to before.
- `diagnose-uicore.sh`: the bounded, self-contained diagnostic described above.

No vendor ELF, kernel module, QEMU board source, shared rootfs or eMMC dump was
modified.

---

# Appendix: is the netflix SIGILL an unsupported instruction or a trap?

## Ranking

| | Cause | Prior | Why |
|---|---|---:|---|
| b | deliberate `udf`/`bkpt` from a CHECK/assert (no GPU/EGL, no DRM/TEE, missing config) | ~60% | everything else in the userland already runs on this CPU model, so the ISA baseline is fine; Chromium-derived engines (which Netflix's TV client is) compile `CHECK()` to `udf`; `hisenseUI` aborting in the same phase suggests one shared unmet precondition rather than two independent ISA faults |
| a | ARMv8-A AArch32 instruction (`lda/stl`, `sdot/udot`, `vrint*`, crypto) the cortex-a15 cannot execute | ~30% | the dumped DTB reports four **Cortex-A53** cores (`docs/emulation-boot-notes.md:81`), so vendor modules *may* be built with `-march=armv8-a`; system libs demonstrably are not |
| d | privileged call with no secure world (`smc` to OP-TEE, `hvc`) | ~10% | a DRM-heavy app probing the TEE on an emulator with `has_el2=false` and no OP-TEE image gets the exception delivered as SIGILL; this is neither (a) nor (b) but is fixed like (b) |

The discriminators are cheap and do not need another boot if the core was kept.

## Evidence that separates them

| Observation | (a) unsupported instruction | (b) deliberate trap | (d) no secure world |
|---|---|---|---|
| `si_code` | `ILL_ILLOPC` (1) or `ILL_COPROC` (7) for VFP/NEON | `ILL_ILLTRP` (4) | usually `ILL_ILLOPC` (1) |
| word at PC | `lda/stl/ldar/stlr/ldaex/stlex/sdot/udot/vrint*/vmaxnm/aese/sha*/crc32*`, or objdump prints `undefined` | `e7f000f0`-family (`udf`), `e1200070`-family (`bkpt`) | `e1600070`-family (`smc`), `e1400070` (`hvc`), `eret` |
| `readelf -A` of that module | `Tag_CPU_arch: v8`, `Tag_DIV_use`, crypto/SIMD tags | v7 or v8, irrelevant | v7 or v8, irrelevant |
| stack/`lr` | free of asserts | `lr` near `abort`/`__assert`/`CHECK` handlers | near a TEE client wrapper |
| control run on a v8 CPU | fault disappears | fault persists at the same offset | changes shape (QEMU may abort instead) |

Note on `si_code`: ARM kernels are not always that precise — `ILL_ILLOPC` is also
what a plain undefined encoding reports — so the instruction word is the ground
truth, and `si_code` only shortlists.

## Commands

```sh
# one core (plain or .gz), no guest tools, no boot:
python3 scripts/vidaa-qemu/tools/triage-sigill.py \
    /path/core_sig4_pid1408_netflix.gz --rootfs /path/extracted_guest_rootfs

# attributes of the module the report names (only needed if the word is unclear):
arm-linux-gnueabihf-readelf -A <module>

# exact mnemonic for a word the tool could not classify (the byte string is
# unique enough to grep for):
arm-linux-gnueabihf-objdump -d <module> | grep -i -m3 'f0 00 f0 e7'
```

`triage-sigill.py` prints signal, `si_code` with its meaning, per-thread
PC/LR/SP with module+offset, the instruction word read from the module file, and
a verdict. Exit code 2 means "the word is not a trap pattern, decode the
mnemonic".

Two supplementary sources, both cheaper than a full instrumented boot:

* `echo 1 > /proc/sys/kernel/print-fatal-signals` in the guest before starting
  the app — the kernel then logs the fatal signal with pid/comm/PC.
* `-d int` on the QEMU command line (`-D /tmp/int.log`): the last
  "Undefined Instruction" exception entry carries the faulting PC and PSR, which
  confirms the core's PC when the core is truncated.

## Minimal fix per branch

**(a) unsupported instruction.** The instruction cannot be emulated away, so
either the module or the CPU must change, cheapest first:

1. Prefer not running that module: if the vendor shipped an ARMv7 build on the
   same partition, use it; otherwise drop the app from autostart, since the goal
   is a working UI, not Netflix.
2. Otherwise raise the CPU. `m7332.c` restricts `valid_cpu_types` to
   `cortex-a15`, so `-cpu cortex-a53` is rejected today: add
   `ARM_CPU_TYPE_NAME("cortex-a53")` (keep a15 first) and rebuild. Expect the
   core to come up in AArch64, which a 32-bit kernel cannot start from; the fix
   is to clear the AArch64 state for each vCPU in `m7332_init` before realize.
   Test by booting *anything* first — if the kernel prompt does not appear, that
   is the EL state, not the ISA patch.
3. Treat this as a diagnostic, not a fix: a53 also changes cache/timing and
   errata workarounds, so keep before/after logs.

**(b) deliberate trap.** Do not touch the CPU. Get the message first: the
launchers send the app's stderr to `/dev/null`, which is why the reason is
missing (`diagnose-uicore.sh` un-redirects it). Then satisfy exactly what the
message names:

* EGL/GLES → preload a stub `libEGL.so.1`/`libGLESv2.so` (config + context +
  `glGetString` are usually enough), the same trick already used for `MI_OSD`.
* DRM/TEE → see (d).
* missing config/persistent partition → mount it (`/var/tvservice`, `/var/local`,
  `/serialdata`, `/hidata/model` are not in the current tree).

**(d) no secure world.** Stub the TEE client (`libteec`/`optee_client`, or the
vendor's DRM TA glue) so the probe returns a plausible "not supported by this
device" instead of trapping, or stop the app from starting. A CPU model with EL3
would only move the failure: the `smc` would enter a monitor that does not exist.

## Constraint check

* "Switching the CPU to cortex-a53/a72 is the fix" — only for (a), and only
  after `valid_cpu_types` is widened and the AArch32 boot state is handled.
  It is a 5-line machine change, not a flag.
* "A `udf` trap is a library/hardware precondition, not a CPU" — correct, with
  the caveat that the precondition is as often DRM/TEE as it is EGL/GPU.
