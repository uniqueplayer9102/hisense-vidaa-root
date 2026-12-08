# MI OSD extension: verified shim, UI still blocked before drawing

## Outcome

The extended shim passes a direct ARM MI OSD regression and changes captured
framebuffer pixels. It does **not** make the real VIDAA UI draw yet. The final
300-second UI boot reaches MI OSD initialization but no surface/drawing/flip
calls. Its post-initialization captures are byte-identical to the baseline.

## Missing calls and edits

Vendor source consulted:
`/home/uni/u7src/oss/part2/directfb/directfb_1.4.2/1.4.2/gfxdrivers/mstar_mi/`.
The driver imports `MI_OSD_DrawLine`, `MI_OSD_DrawOval`, `MI_OSD_SurfaceFlush`,
and surface palette/color-key/constant-alpha setters that were not implemented
by the original shim. `SurfaceFlush` is imported by the ELF but absent from
the provided SDK header, so the header-based stub generator did not export it.
Published source also weakly references `MI_OSD_DrawLine_EX`.

- `fakemi/soft_osd.c`: implements ARGB line and filled ellipse drawing,
  `DrawLine_EX`, and `SurfaceFlush`; logs initialization, existing API entries,
  and the palette/color-key/constant-alpha setters. Those setters remain
  diagnostic no-ops, **not implemented blending/palette semantics**.
  Logging uses `/dev/kmsg` when permitted, falling back to stderr, and identifies
  PID/process name so launcher redirection does not hide root-process calls.
  Existing fb0 physical aliases remain direct mappings. Heap surfaces are
  presented only when attached to an OSD window; arbitrary offscreen drawing
  cannot overwrite fb0. Window flip uses the window's attached surface rather
  than the most recently allocated surface; layer apply presents its windows.
  Added rectangle/pitch bounds checks, format rejection for unsupported
  non-ARGB8888 surfaces, and deterministic synchronous render job IDs.
- `fakemi/gen_osd_stubs.py`: remaining stubs log their function names while
  preserving ARM argument registers and stack alignment, then retain the
  original success return. Added newly implemented names to the exclusion set.
- `fakemi/osd_test.c`: direct regression with framebuffer pixel assertions.
- `patch-initrd.py`: replaces entries in a newc archive while retaining their
  metadata; appends test files without extracting or modifying the input tree.
- `repro-ui-osd.sh`: isolated build/repack, bounded QEMU boot, serial file,
  captures, and optional direct-test init. Retargets the test executable's
  modern `__libc_start_main` version requirement to the TV's glibc ABI.
- This report.

No vendor ELF, kernel, QEMU, shared `/root/m7332-stock-analysis/fakemi`, or
original rootfs was changed. Existing QEMU processes from other sessions were
listed and never killed. An exploratory `gfxdriver=mstar_mi` setting was
rejected by this DirectFB build and exists only in a private experiment tree.

## Evidence

Baseline UI: `/root/osd-baseline-long.Sc9n4e/serial`.
Final UI: `/root/osd-repro.g146G5/serial` (300-second timeout).
Final build log: `/root/osd-repro.g146G5/build.log`.

Final UI has 14 logged `Init` calls, zero `SurfaceCreate`, `FillRect`, `Bitblit`,
line/oval/window/layer/present calls, and no remaining-stub calls. The shim
loads in systemserver, boot_animation, and app_man. DirectFB reports
`Generic Software Rasterizer 0.1 (Mstar corp.)`, fails to open `/dev/fb1`, and
boot animation reports `Get layer(1) failed!`. Later core reports identify
boot_animation SIGSEGV, hisenseUI SIGABRT, and systemserver SIGBUS. These are
startup/layer/memory blockers, not evidence of a missing MI drawing entry.
The exact hisenseUI abort cause is not established by this shim experiment.

Baseline and final UI `frame.ppm-0001.ppm` SHA-256:
`5b8a155cbac300f5b4fd3ebf05962e88f33594731a58c3b83662affa49a2d9b6`.
Baseline and final UI `frame.ppm-0002.ppm` SHA-256:
`dcf721ae41b9d635a74c066c126647e50fa2025e2228b5d69dc78f0f3961a775`.
Initial captures differ because framebuffer RAM initially contains boot/initrd
data; that is not UI drawing. **No UI PPM improvement was observed.**

Direct regression: `/root/osd-test-final.QaC1FY/serial` reports
`OSDTEST: PASS alias/fill/offscreen/blit/flip/line/oval/flush/apply`, exit 0.
It asserts the mapped primary fill, offscreen isolation, externally attached
window, line/ellipse pixels, flush/apply, and flip after unrelated allocation.
Successful final capture `/root/osd-test-final.QaC1FY/frame.ppm-0005.ppm`:
`4a47b0937c84db37c76cefd1e5c37e676b47eb4f8aa9dbcf86a805168b79f7fe`.
That PPM contains the synthetic red rectangle and green/blue/magenta window,
not the real VIDAA UI. This confirms the extended drawing/presentation path.

## Reproduce (WSL Ubuntu, root)

```sh
cd '/mnt/c/Users/Uni/Documents/Výchozí projekt/hisense-vidaa-root/scripts/vidaa-qemu'
sh repro-ui-osd.sh /root/m7332-stock-analysis/vidaa-ui3-initrd.gz ui 300
sh repro-ui-osd.sh /root/m7332-stock-analysis/vidaa-ui3-initrd.gz test 300
```

Allow 300 seconds: unpacking the large UI initrd can exceed a shorter timeout
when other sessions' QEMUs are running. All work/captures remain in a unique
`/root/osd-repro.*` directory. The direct test uses an isolated init and does
not start stock UI services. Every boot uses `timeout` and a serial file.

Next work should address the actual DirectFB layer-1 failure and UI startup
crashes before attempting further OSD raster features. Full compositing,
palette formats, blending, scaling, rotation, and cross-process heap handles
remain unsupported; the report does not claim complete MI emulation.
