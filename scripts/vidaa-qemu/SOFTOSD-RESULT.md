# DirectFB primary framebuffer result

## Root cause

The tested `system=fbdev` path does **not** need GOP RIU emulation. In the
Hisense source at
`/home/uni/u7src/oss/part2/directfb/directfb_1.4.2/1.4.2`:

- `gfxdrivers/mstar_mi/mstar.c:1048-1078`,
  `mstarSetEngineShareState`, creates an AP-owned `E_MI_OSD_MEMORY_PHY_OS`
  surface using `sdrv->dst_phys`.
- `mstar.c:1913-2004`, `mstarFillRectangle`, calls `MI_OSD_FillRect`.
- `gfxdrivers/mstar_mi/mstar_fbdev.c:1969-2017`, `primaryFlipRegion`,
  calls `dfb_fbdev_pan`, which issues `FBIOPAN_DISPLAY`. It does not present
  an MI OSD window.

The original software shim ignored `MI_OSD_SurfaceInfo_t.phyAddr` and used
`calloc` for every surface. Drawing succeeded into private heap memory while
the primary plane displayed framebuffer RAM. Absence of MI window flips
therefore was not evidence of direct GOP register writes.

## Edits

- `fakemi/soft_osd.c:1-7,25-31,53-55,75-80,124-168,178-179,208-210`:
  map physical surfaces inside the framebuffer allocation
  to `fb_mem + (phyAddr - fix.smem_start)`; check allocation bounds; distinguish
  borrowed framebuffer memory from owned heap buffers before freeing; log
  backing and fills. Physical addresses observed: `0x38000000` (first buffer)
  and `0x387e9000` (second buffer, offset `0x7e9000`).
- `repro-softosd.sh`: isolated build, rootfs copy, initrd creation, bounded boot
  and serial/per-change capture. No existing tree is modified.
- This report.

No vendor ELF byte offsets, QEMU files, GOP registers, kernel modules, or
DirectFB source files were changed. Existing `patch-dfb.py` offsets remain
unchanged. Only `libsoftosd.so` was rebuilt for the test.

## Reproduce (WSL Ubuntu, root)

The input must be the already prepared rootfs with `/dfbtest`, fbdev system
module, identity MIU offsets, framebuffer/fake-MI modules, and preload setup.

```sh
sh '/mnt/c/Users/Uni/Documents/Výchozí projekt/hisense-vidaa-root/scripts/vidaa-qemu/repro-softosd.sh' /root/m7332-stock-analysis/rootfs-full
```

The script checks existing QEMU processes, never kills them, creates a unique
`/root/gop-softosd.*` directory, and runs QEMU under `timeout 85s`.

## Captured evidence

First successful run: `/root/gop-alias.RGVJ3R` (build log, serial log, initrd,
rootfs, and captures retained). All eight SetColor/FillRectangle/Flip calls
reported `OK`; the serial log shows each primary `MI_OSD_FillRect` and
`surface 1 type 2 phys 38000000 backing fb0`.

The checked-in repro script was also executed successfully, producing
`/root/gop-softosd.7FpPRF/frame.ppm-0004.ppm` with exactly the same colour-bar
SHA-256. In that run the colour bars remained the final captured frame.

- Initial capture `frame.ppm-0000.ppm` is identical to the previous initial
  framebuffer test pattern, SHA-256
  `331c0a4974a4b710403a006f3a49a6f0c859d1a7c021302d160058130a673711`.
- Successful colour-bar capture `frame.ppm-0004.ppm`, 1920x2160 (two buffers),
  SHA-256 `4218efa5ce1a24bee149651fec4587bc31953210d0c8a4ae8fb367fbaf4df5bc`.
  Its upper buffer has eight 240x1080 bars: black, red, green, yellow, blue,
  magenta, cyan, white. Each nonblack colour occurs exactly 259,200 times;
  black occurs 2,332,800 times including the unused lower buffer.
- Previous post-DirectFB capture was entirely black, SHA-256
  `7db59212db02f38c43842b4d19fbd2559d517891f2d4c2de6259a1a2d04d336b`.
  Later cleanup/reinitialization also clears the successful run to black;
  inspect per-change captures rather than only the last frame.

This proves the exclusive primary ARGB fill path, not complete VIDAA UI
rendering. The shim still has stubbed APIs and limited software blit/format
support; other physical allocations outside fb0 are not emulated by this fix.
