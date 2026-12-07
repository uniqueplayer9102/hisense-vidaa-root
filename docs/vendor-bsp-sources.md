# M7332 / MT9602 vendor source map (2026-12-06)

The TV's kernel is 32-bit ARM, Linux 4.19.79+, `CONFIG_ARCH_MSTAR_CA12=y`,
`CONFIG_MSTAR_M7332=y`. Hisense's GPL repositories do not contain this source
(the `kernel` file is a 4-line Makefile header), but the same MStar BSP was
shipped by other vendors on the same silicon and is publicly available:

| Source | Kernel | What it provides |
| --- | --- | --- |
| `MiCode/MiTV_OpenSource` branch `venom-r-oss` | 4.19.116 | `plat-mstar` (SMP/memory/hotplug), `arch/arm/mach-mediatek`, `m7332.dtsi` + ~176 board DTs, MSTAR_M7332 Kconfig. **No `drivers/mstar2`** |
| `TCLOpenSource/mt9221` @ `098aa17` | 4.19.116 | **Complete `drivers/mstar2`**: `hal/m7332` (178 files, 28 blocks), `drv/`, `include/`, `mpatch/`, ~20 other chip HALs |
| `Thedemon007/kernel_mstar` @ `00e7a24` | 4.9.118 | `drivers/mstar2` (generic `drv/` layer), but `hal/m7332` is 43 **empty** dirs; only `hal/m7632` has source |
| `100askTeam/mstar_u-boot` | 2011.06 | `arch/arm/mach-mstar` U-Boot/SPL HAL (`MstarCore`), UFBL → U-Boot chain |
| `EOS-team/EOS` @ `40c8096` | – | `arch/arm/mach-mstar/mstarv7.c` generic ARMv7 MStar DT machine descriptor |
| `spyy26224574/linux_msc313e` | – | older MStar mach code (MSC313E/A7, not M7332) |

Conclusion: a 4.19.116 M7332 kernel can be assembled from Xiaomi + TCL, with
the TV's own DTB as ground truth. Whether it boots in QEMU is still open:
`mach-mstar/m7332.c` (board-specific machine file) is not in any public tree;
`mstarv7.c` can serve as a generic machine descriptor instead.

## Physical map (from the TCL HAL, 4.19 m7332)

```
ARM_MIU0_BASE   0x00000000   (alias 0x80000000)
ARM_MIU1_BASE   0x80000000   (alias 0xE0000000)
MIU_INTERVAL    0x08000000
CHIP_TOP_BASE   0x1E000000
RIU             0x1F000000   (register bus, 16 MiB)
GPU (Mali)      0x1F340000
GIC             0x16001000
UART0/1/2       ~0x1F201300 / 0x1F220C00 / 0x1F220D00
EMAC            0xA0000000
GPIO            182 pins via mstar_pm_base indirection
```

DRAM is **not** a flat window: MIU0 and MIU1 are two memory interfaces with a
stride (`MIU_INTERVAL 0x8000000`). The vendor mmap headers
(`hal/m7332/cpu/arm/board/mmap/mmap_*.h`) describe the layout; QEMU's machine
model must model separate banks (see `scripts/vidaa-qemu/m7332.c`).

## m7332 HAL blocks (28, from the TCL tree)

`alsa_audio_driver cpu dvfs emac gflip gpio graphic iic ir lp_standby mbx
miu mmc mpool mspi mzc nand optee pm pwm r2 rtc sc sdio sem system usb zdec`

## Reading order for the BSP

1. `drivers/mstar2/hal/m7332/cpu/arm/board/mmap/mmap_128mb_128mb.h` — DRAM layout
2. `gpio/mhal_gpio_reg.h`, `iic/mhal_iic_reg.h`, `graphic/mhal_graphic_reg.h` — RIU register pattern (`0x1F000000` + bank offset)
3. `system/mhal_system.c` — chip-top clock/reset sequencing
4. `mbx/mhal_mbx_interrupt_reg.h` — interrupt mux that the DTB enumerates ~250 times
5. `arch/arm/boot/dts/mediatek-dtv/m7332.dtsi` — base device tree

## Note on Windows checkouts

The full TCL tree contains `AUX` (a reserved Windows device name) in a Nouveau
driver path, which makes `git checkout` fail on Windows. Fetch only
`drivers/mstar2` with sparse checkout, or clone inside WSL.
