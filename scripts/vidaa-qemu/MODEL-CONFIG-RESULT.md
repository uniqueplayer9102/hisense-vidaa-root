# VIDAA emulator model configuration result

## Runtime sources and paths

The failure had two independent missing file inputs, and neither should be
confused with p26's `/config/appipc/ModelInfo.ini`:

* `AppApi_GetModelInfo` in p21's `libAppIpcCommon.so` embeds
  `/APPS/ModelInfo.ini` (`MODEL_INFO_PATH` in rodata at offset `0x6dc4`).
  That path is p41's root-level file, not p26's `/config/appipc/ModelInfo.ini`.
  p41's stock file is 378 bytes, mode 664, uid/gid 303:303. The p26 file is
  471 bytes and contains a different model identity.
* `AppApi_GetPlatformProjectID` in that same library calls iniparser on
  `/cusdata/config/project_id.ini` and looks up `model:gProjectID`. This is a
  separate file from both ModelInfo.ini paths.

Partition offsets and stock init scripts establish the correct source mapping:

| Partition | Start sector / length | Stock destination | Relevant content |
|---|---:|---|---|
| p18 | 189697 / 16384 | `/specific` | Not the critical data source; raw loop image is not ext4 |
| p19 | 206081 / 73728 | `/hidata/model` | Model-specific persistent data |
| p33 | 1544451 / 16384 | `/hidata/critical` | `config/critical.ini` (`ProjectId = 9`, `Model = 43A60GEVS_0010`, country `CZE`) |
| p40 | 4190467 / 307200 | `/serialdata` | Serial-data storage |
| p41 | 4497667 / 1228800 | `/APPS` | Root `ModelInfo.ini` and UI payload |

`start-hisense.sh`, `mount_cri.sh`, `mount_imd.sh`, `update_serialsdata.sh`, and
the stock partition table agree on the p18/p19/p33/p40 mapping. p33's ext4
label is `criticaldata`; its `critical.ini` also has a backup. Project ID 9 is
copied from p33 for this dump rather than being guessed.

## Reproducible assembly fix

`run-ui.sh` calls `prepare-model-config.sh` after assembling the test tree.
That helper:

1. Mounts p41 read-only and copies just its `/ModelInfo.ini` to
   `$tree/APPS/ModelInfo.ini` with `cp -a` if the full p41 partition was not
   already included (`APPS=1`).
2. Mounts p33 read-only, copies the stock critical.ini into the private tree,
   extracts its `ProjectId`, and writes the required
   `$tree/cusdata/config/project_id.ini` in iniparser format:

   ```ini
   [model]
   gProjectID = 9
   ```

This avoids packing all ~600 MiB of p41. The helper is safe to rerun and never
writes to the eMMC dump. The generated ini is mode 644; the p41 metadata stays
303:303 mode 664.

## Verification evidence

Baseline log: `/root/m7332-verify/serial` (latest known boot, UI model failure).
Fix run: `/root/luna-ui-20261209/serial`, initrd
`/root/luna-ui-20261209/vidaa-ui-initrd.gz` (552,126,322 bytes), captured frame
`/root/luna-ui-20261209/frame.ppm` (24,883,217 bytes). The command used the
updated `run-ui.sh` with `TIMEOUT=240`; QEMU ran to the 240-second timeout.

| Measurement | Before | After model config |
|---|---:|---:|
| `ERROR: get Model FAILED` | 1 | 0 |
| missing `/cusdata/config/project_id.ini` error | 3 | 0 |
| successful SOFTOSD `SurfaceCreate ... -> 1` | 4 | 2 |
| SOFTOSD `FillRect surface` | 11 | 2 |
| `IDirectFBSurface_Window_Flip -> FLIP` | 96 (including dfbtest) | 0 |
| `Could not mmap the framebuffer` | 0 | 0 |
| `No layers available` | 0 | 0 |
| `_MI_OS_Pa2Kseg` error | 0 | 0 |
| sdkCore SIGABRT core | `core_sig6_pid345_sdkCore@hisenseUI` | `core_sig6_pid310_sdkCore@hisenseUI` |

The fixed boot reaches `/opt/hisenseUI/bin/hisenseUI`; there is no model lookup
failure and no missing project-id error. It then fails later in DirectFB's MMA
surface allocation path with repeated:

```text
[DFB] _mi_MMA_Alloc, 219, call MI_OS_AllocateIommuMemory failed!
[DFB][MMA] Failed to mma_alloc
[DFB] _dfb_mma_alloc  fail !!!!!
```

The run reports two successful surface-create calls and two black full-screen
clears, but no window flips. The captured frame is solid black (one unique RGB
value in a full pixel sample). Therefore the model fix is verified, but UI
survival/rendering is not claimed; MMA allocation is the precise next blocker.

The direct runner `scripts/vidaa-qemu/repro-softosd.sh` was also executed after
the model-fix boot, with its own 85-second timeout in
`/root/gop-softosd.LFe4R7`. It produced no SOFTOSD draw calls and a gradient
test framebuffer (65,537 sampled RGB values); this script is a different
dfbtest setup and is not the original bar-pattern regression. The retained
known-good eight-colour dfbtest evidence is in `/root/m7332-verify/serial`: it
shows eight 240-pixel fills (black, red, green, yellow, blue, magenta, cyan,
white), all `FillRectangle(n) = OK`, and eight `Flip(n) = OK` results.

## Commands and checks

```sh
WORK=/root/luna-ui-20261209 TIMEOUT=240 \
  CAPTURE=/root/luna-ui-20261209/frame.ppm \
  SERIAL_FILE=/root/luna-ui-20261209/serial \
  sh scripts/vidaa-qemu/run-ui.sh
sh scripts/vidaa-qemu/repro-softosd.sh /root/m7332-stock-analysis/rootfs-full
sh -n scripts/vidaa-qemu/run-ui.sh
sh -n scripts/vidaa-qemu/prepare-model-config.sh
git diff --check
```

No QEMU board source or fake MI code was changed for this model-configuration
fix; the existing framebuffer and preload changes were preserved as supplied.
