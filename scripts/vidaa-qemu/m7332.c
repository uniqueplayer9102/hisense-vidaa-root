/*
 * Early boot board model for the MediaTek MT9602 / MStar M7332.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include <libfdt.h>
#include "qapi/error.h"
#include "qemu/bswap.h"
#include "qemu/error-report.h"
#include "qemu/timer.h"
#include "qemu/units.h"
#include "hw/arm/boot.h"
#include "hw/arm/machines-qom.h"
#include "hw/char/serial-mm.h"
#include "hw/intc/arm_gic.h"
#include "hw/loader.h"
#include "hw/misc/unimp.h"
#include "hw/qdev-properties.h"
#include "hw/timer/a9gtimer.h"
#include "migration/vmstate.h"
#include "system/address-spaces.h"
#include "system/device_tree.h"
#include "system/system.h"
#include "target/arm/cpu.h"

#define TYPE_M7332_MACHINE MACHINE_TYPE_NAME("m7332")
OBJECT_DECLARE_SIMPLE_TYPE(M7332Machine, M7332_MACHINE)

#define M7332_RAM_BASE      0x20200000
#define M7332_RAM_SIZE      (3072 * MiB)
#define M7332_ATAGS_OFFSET  0x100
#define M7332_DTB           0x23000000
#define M7332_CMDLINE_SIZE  1024
#define M7332_GIC_DIST      0x16001000
#define M7332_GIC_CPU       0x16002000
#define M7332_GIC_IRQS      384
#define M7332_GLOBAL_TIMER  0x16000200
#define M7332_TIMER_CLOCK   12000000
#define M7332_LOCAL_TIMER_IRQ 30
#define M7332_RIU_BASE      0x1f000000
#define M7332_RIU_SIZE      (16 * MiB)
#define M7332_UART0         0x1f201300
#define M7332_UART_CLOCK    123000000

/* RAM window used by the optional guest fbdev module. The host snapshots it
 * to a PPM file so the VIDAA UI can be inspected without a display backend. */
/* Kept outside the kernel's RAM bank on purpose: the MStar /dev/malloc
 * driver only inserts PTEs for pages that are NOT valid Linux memory
 * (mpool_io_remap_range), so a framebuffer inside RAM faults with SIGBUS.
 * Must match FB_PHYS in scripts/vidaa-qemu/fbmodule/m7332_fb.c (separate
 * compilation units, so the compiler cannot check this). */
#define M7332_FB_PHYS       0xf0000000
#define M7332_FB_RAM_SIZE   (128 * MiB)
#define M7332_FB_WIDTH      1920
#define M7332_FB_HEIGHT     1080
/* DirectFB uses a front and a back buffer; capture both so the active one
 * can be inspected whichever way it flips. */
#define M7332_FB_FRAMES     4
#define M7332_FB_SIZE       (M7332_FB_WIDTH * M7332_FB_HEIGHT * 4 * M7332_FB_FRAMES)

/* The MStar GOP window registers live in the RIU at word index 0x20200
 * (mhal_graphic_reg.h: GOP_REG_DIRECT_BASE) plus 0x200000 for the RIU mapping.
 * Only this 64 KiB slice is modelled; the rest of the RIU stays unimplemented. */
/* RIU_MAP is pm_base + 0x200000 and RIU is a u16 pointer, so
 * GOP_REG(0, 0) = 0x200000 + 2 * 0x20200 = 0x240400. */
#define M7332_GOP_RIU_BASE  (M7332_RIU_BASE + 0x240400)
#define M7332_GOP_RIU_SIZE  0x10000
#define M7332_GOP_BANK_STRIDE 0x600   /* GOP_2G/1G/... bank offsets, in bytes */
#define M7332_GOP_WIN_STRIDE  0x80
#define M7332_GOP_WIN0_CTRL   0x600
#define M7332_GOP_WIN0_ADDR   0x604
#define M7332_GOP_WIN0_PITCH  0x624
#define M7332_GOP_BANKS       5
#define M7332_GOP_WINS        2

/* One contiguous QEMU RAM allocation at M7332_RAM_BASE (default 3 GiB so the
 * full UI initrd fits, or smaller such as -m 500M for run-stock.sh). When
 * machine->ram_size extends past the 32 MiB MIU0 framebuffer window at
 * 0x58000000-0x59ffffff, advertise two split banks in ATAG_MEM / LX_MEM / DT
 * so MStar's /dev/malloc (mpool_io_remap_range) sees !pfn_valid(pfn) on the
 * carveout and installs PTEs instead of faulting with SIGBUS
 * (see IR-SIGBUS-RESULT.md). */
#define M7332_MIN_RAM_SIZE     (256 * MiB)
#define M7332_MIU_FB_HOLE_BASE 0x58000000
#define M7332_MIU_FB_HOLE_SIZE (32 * MiB)
#define M7332_MAX_DRAM_BANKS   2
#define M7332_FB_CAPTURE_DEFAULT_MAX 256

struct M7332DramBank {
    uint32_t base;
    uint32_t size;
};

struct M7332Machine {
    MachineState parent_obj;
    struct arm_boot_info boot_info;
    struct M7332DramBank dram[M7332_MAX_DRAM_BANKS];
    unsigned dram_banks;
    MemoryRegion fb_ram;
    QEMUTimer fb_timer;
    uint8_t *fb_shadow;
    unsigned fb_capture_count;
    bool fb_capture_warned;
    /* Minimal MStar GOP window model, indexed [bank][window]. */
    MemoryRegion gop_riu;
    uint8_t gop_regs[M7332_GOP_RIU_SIZE];
    uint32_t gop_addr[M7332_GOP_BANKS][M7332_GOP_WINS];
    uint16_t gop_pitch[M7332_GOP_BANKS][M7332_GOP_WINS];
    bool gop_enable[M7332_GOP_BANKS][M7332_GOP_WINS];
};

static void m7332_load_atags(const M7332Machine *s)
{
    const struct arm_boot_info *info = &s->boot_info;
    const char *options = info->kernel_cmdline;
    /* This kernel ignores the DT's initrd properties and reads initrd= instead. */
    g_autofree char *initrd = info->initrd_size
        ? g_strdup_printf(" initrd=0x%" HWADDR_PRIx ",%" HWADDR_PRIu,
                          info->initrd_start, info->initrd_size)
        : g_strdup("");
    GString *mem = g_string_new(NULL);
    g_autofree char *cmdline;
    unsigned b;

    g_string_append_printf(mem, "LX_MEM=0x%x", s->dram[0].size);
    for (b = 1; b < s->dram_banks; b++)
        g_string_append_printf(mem, " LX_MEM%u=0x%x,0x%x", b + 1,
                               s->dram[b].base, s->dram[b].size);
    cmdline = g_strdup_printf("%s%s %s", mem->str, initrd,
                              options && *options ? options : "console=ttyS0,115200");
    g_string_free(mem, TRUE);
    uint32_t tags[5 + 4 * M7332_MAX_DRAM_BANKS + 2 +
                  M7332_CMDLINE_SIZE / 4 + 2] = {
        cpu_to_le32(5), cpu_to_le32(0x54410001), /* ATAG_CORE */
        cpu_to_le32(1), cpu_to_le32(4096), cpu_to_le32(0xff),
    };
    size_t length = strlen(cmdline) + 1;
    size_t words = DIV_ROUND_UP(length, 4);
    size_t pos = 5;
    unsigned i;

    if (length > M7332_CMDLINE_SIZE) {
        error_report("m7332 boot arguments exceed %d bytes", M7332_CMDLINE_SIZE);
        exit(EXIT_FAILURE);
    }

    /* This vendor kernel reads legacy tags even when r2 points to a DTB. */
    for (i = 0; i < s->dram_banks; i++) {
        tags[pos++] = cpu_to_le32(4);
        tags[pos++] = cpu_to_le32(0x54410002); /* ATAG_MEM */
        tags[pos++] = cpu_to_le32(s->dram[i].size);
        tags[pos++] = cpu_to_le32(s->dram[i].base);
    }
    tags[pos++] = cpu_to_le32(words + 2);
    tags[pos++] = cpu_to_le32(0x54410009); /* ATAG_CMDLINE */
    memcpy(&tags[pos], cmdline, length);
    pos += words + 2; /* Includes the zero ATAG_NONE terminator. */
    rom_add_blob_fixed("m7332.atags", tags, pos * sizeof(tags[0]),
                       M7332_RAM_BASE + M7332_ATAGS_OFFSET);
}

static void m7332_fixup_dtb(const struct arm_boot_info *info, void *fdt)
{
    const M7332Machine *s = container_of(info, M7332Machine, boot_info);
    static const char uart_compatible[] = "mstar8250-uart\0ns16550a";
    unsigned i;

    /* Shrink /memory to the first bank if the MIU hole splits RAM, then add
     * subsequent banks as /memory@<base>. */
    if (s->dram_banks > 1) {
        qemu_fdt_setprop_sized_cells(fdt, "/memory", "reg",
                                    2, (uint64_t)s->dram[0].base,
                                    2, (uint64_t)s->dram[0].size);
    }
    for (i = 1; i < s->dram_banks; i++) {
        g_autofree char *node = g_strdup_printf("/memory@%x", s->dram[i].base);

        qemu_fdt_add_subnode(fdt, node);
        qemu_fdt_setprop_string(fdt, node, "device_type", "memory");
        qemu_fdt_setprop_sized_cells(fdt, node, "reg",
                                    2, (uint64_t)s->dram[i].base,
                                    2, (uint64_t)s->dram[i].size);
    }

    /* Describe the RIU UART's spacing and access width. */
    qemu_fdt_setprop(fdt, "/uart0", "compatible", uart_compatible,
                     sizeof(uart_compatible));
    qemu_fdt_setprop_sized_cells(fdt, "/uart0", "reg",
                                2, (uint64_t)M7332_UART0, 2, (uint64_t)64);
    qemu_fdt_setprop_cell(fdt, "/uart0", "reg-shift", 3);
    qemu_fdt_setprop_cell(fdt, "/uart0", "reg-io-width", 4);
    qemu_fdt_setprop_cell(fdt, "/uart0", "clock-frequency", M7332_UART_CLOCK);
    qemu_fdt_setprop_string(fdt, "/chosen", "stdout-path", "/uart0:115200n8");
    /* The eMMC DTB partition is padded.  QEMU grows that allocation again;
     * Linux CRCs fdt_totalsize before expanding its early section mappings.
     * Publish the actual tree size, not megabytes of partition padding.
     */
    if (fdt_pack(fdt) < 0) {
        error_report("m7332 could not pack the boot device tree");
        exit(EXIT_FAILURE);
    }
}

static SysBusDevice *m7332_create_timer(const char *type, unsigned cpus,
                                        hwaddr address)
{
    DeviceState *dev = qdev_new(type);
    SysBusDevice *bus = SYS_BUS_DEVICE(dev);

    qdev_prop_set_uint32(dev, "num-cpu", cpus);
    sysbus_realize_and_unref(bus, &error_fatal);
    sysbus_mmio_map(bus, 0, address);
    return bus;
}

/* Track the GOP window registers the display driver programs.  The register
 * file is byte-addressed (the RIU is accessed as 16-bit words, but Linux and
 * DirectFB issue both 16- and 32-bit accesses), so keep raw bytes and decode
 * the fields of interest after every write. */
static void m7332_gop_update(M7332Machine *s, unsigned bank, unsigned win)
{
    unsigned base = M7332_GOP_WIN0_CTRL +
                    bank * M7332_GOP_BANK_STRIDE + win * M7332_GOP_WIN_STRIDE;
    uint32_t addr = ldl_le_p(&s->gop_regs[base -
                         M7332_GOP_WIN0_CTRL + M7332_GOP_WIN0_ADDR]);
    uint16_t pitch = lduw_le_p(&s->gop_regs[base -
                          M7332_GOP_WIN0_CTRL + M7332_GOP_WIN0_PITCH]);
    bool enable = lduw_le_p(&s->gop_regs[base]) & 1;

    if (addr == s->gop_addr[bank][win] && pitch == s->gop_pitch[bank][win] &&
        enable == s->gop_enable[bank][win]) {
        return;
    }
    s->gop_addr[bank][win] = addr;
    s->gop_pitch[bank][win] = pitch;
    s->gop_enable[bank][win] = enable;
    if (addr || enable) {
        fprintf(stderr, "M7332 GOP bank%u win%u addr=0x%08" PRIx32
                " pitch=%" PRIu16 " enable=%u\n",
                bank, win, addr, pitch, enable);
    }
}

static uint64_t m7332_gop_riu_read(void *opaque, hwaddr addr, unsigned size)
{
    M7332Machine *s = M7332_MACHINE(opaque);

    if (addr + size > sizeof(s->gop_regs)) {
        return 0;
    }
    switch (size) {
    case 1:
        return s->gop_regs[addr];
    case 2:
        return lduw_le_p(&s->gop_regs[addr]);
    case 4:
        return ldl_le_p(&s->gop_regs[addr]);
    default:
        return 0;
    }
}

static void m7332_gop_riu_write(void *opaque, hwaddr addr, uint64_t value,
                                unsigned size)
{
    M7332Machine *s = M7332_MACHINE(opaque);
    unsigned bank, win;

    if (addr + size > sizeof(s->gop_regs)) {
        return;
    }
    switch (size) {
    case 1:
        s->gop_regs[addr] = value;
        break;
    case 2:
        stw_le_p(&s->gop_regs[addr], value);
        break;
    case 4:
        stl_le_p(&s->gop_regs[addr], value);
        break;
    default:
        return;
    }
    for (bank = 0; bank < M7332_GOP_BANKS; bank++) {
        for (win = 0; win < M7332_GOP_WINS; win++) {
            m7332_gop_update(s, bank, win);
        }
    }
}

static const MemoryRegionOps m7332_gop_riu_ops = {
    .read = m7332_gop_riu_read,
    .write = m7332_gop_riu_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 4,
    .impl.min_access_size = 1,
    .impl.max_access_size = 4,
};

/* The primary GOP window's surface address, when the guest has programmed a
 * usable one.  Falls back to the RAM window the fbdev module registers. */
static uint32_t m7332_gop_primary_addr(M7332Machine *s)
{
    MachineState *ms = MACHINE(s);
    uint32_t addr = s->gop_addr[0][0];
    uint64_t end = (uint64_t)addr + M7332_FB_SIZE;

    if (s->gop_enable[0][0] && addr >= M7332_RAM_BASE &&
        end <= (uint64_t)M7332_RAM_BASE + ms->ram_size) {
        return addr;
    }
    return M7332_FB_PHYS;
}

/* Periodically compare the guest's framebuffer against a shadow copy and
 * write a PPM whenever it changes. Set M7332_FB_CAPTURE in the host
 * environment to enable it; without that variable the timer is a no-op.
 * M7332_FB_CAPTURE_MAX sets the per-change frame cap (default 256, 0 = unlimited). */
static void m7332_fb_capture(void *opaque)
{
    M7332Machine *s = M7332_MACHINE(opaque);
    const char *path = getenv("M7332_FB_CAPTURE");
    const char *path_all = getenv("M7332_FB_CAPTURE_ALL");
    const char *max_env = getenv("M7332_FB_CAPTURE_MAX");
    unsigned long max_frames = M7332_FB_CAPTURE_DEFAULT_MAX;

    if (max_env && *max_env) {
        char *endp = NULL;
        unsigned long parsed = strtoul(max_env, &endp, 10);
        if (endp && *endp == '\0') {
            max_frames = parsed;
        }
    }

    if (path && *path) {
        g_autofree uint8_t *buf = g_malloc(M7332_FB_SIZE);
        uint32_t fb_phys = m7332_gop_primary_addr(s);

        cpu_physical_memory_read(fb_phys, buf, M7332_FB_SIZE);
        if (memcmp(buf, s->fb_shadow, M7332_FB_SIZE) != 0) {
            bool allow = !path_all || max_frames == 0 ||
                         s->fb_capture_count < max_frames;

            memcpy(s->fb_shadow, buf, M7332_FB_SIZE);
            if (!allow) {
                if (!s->fb_capture_warned) {
                    warn_report("m7332 framebuffer capture reached limit (%lu frames); "
                                "set M7332_FB_CAPTURE_MAX=0 for unlimited",
                                max_frames);
                    s->fb_capture_warned = true;
                }
            } else {
                size_t pixels = (size_t)M7332_FB_WIDTH * M7332_FB_HEIGHT *
                                M7332_FB_FRAMES;
                g_autofree uint8_t *rgb = g_malloc(pixels * 3);
                g_autofree char *name = path_all
                    ? g_strdup_printf("%s-%04u.ppm", path, s->fb_capture_count++)
                    : g_strdup(path);
                size_t i;
                FILE *f;

                for (i = 0; i < pixels; i++) {
                    const uint8_t *p = buf + i * 4;
                    rgb[i * 3 + 0] = p[2];
                    rgb[i * 3 + 1] = p[1];
                    rgb[i * 3 + 2] = p[0];
                }

                f = fopen(name, "wb");
                if (f) {
                    fprintf(f, "P6\n%d %d\n255\n", M7332_FB_WIDTH,
                            M7332_FB_HEIGHT * M7332_FB_FRAMES);
                    fwrite(rgb, 1, pixels * 3, f);
                    fclose(f);
                }
            }
        }
    }

    timer_mod(&s->fb_timer, qemu_clock_get_ms(QEMU_CLOCK_VIRTUAL) +
              (path_all ? 100 : 500));
}

static void m7332_init(MachineState *machine)
{
    M7332Machine *s = M7332_MACHINE(machine);
    MemoryRegion *memory = get_system_memory();
    unsigned cpus = machine->smp.cpus;
    uint64_t ram_end = M7332_RAM_BASE + machine->ram_size;
    uint64_t hole_end = M7332_MIU_FB_HOLE_BASE + M7332_MIU_FB_HOLE_SIZE;
    DeviceState *gic;
    SysBusDevice *gic_bus, *global_timer;
    unsigned i;

    if (!machine->kernel_filename || !machine->dtb) {
        error_report("m7332 requires -kernel with the TV uImage and -dtb with its device tree");
        exit(EXIT_FAILURE);
    }
    if (machine->ram_size < M7332_MIN_RAM_SIZE ||
        machine->ram_size > M7332_RAM_SIZE) {
        error_report("m7332 RAM size must be between %" PRIu64 "M and %" PRIu64 "M",
                     (uint64_t)M7332_MIN_RAM_SIZE / MiB,
                     (uint64_t)M7332_RAM_SIZE / MiB);
        exit(EXIT_FAILURE);
    }

    if (ram_end <= M7332_MIU_FB_HOLE_BASE) {
        s->dram[0].base = M7332_RAM_BASE;
        s->dram[0].size = machine->ram_size;
        s->dram_banks = 1;
    } else if (ram_end <= hole_end) {
        s->dram[0].base = M7332_RAM_BASE;
        s->dram[0].size = M7332_MIU_FB_HOLE_BASE - M7332_RAM_BASE;
        s->dram_banks = 1;
    } else {
        s->dram[0].base = M7332_RAM_BASE;
        s->dram[0].size = M7332_MIU_FB_HOLE_BASE - M7332_RAM_BASE;
        s->dram[1].base = hole_end;
        s->dram[1].size = ram_end - hole_end;
        s->dram_banks = 2;
    }

    memory_region_add_subregion(memory, M7332_RAM_BASE, machine->ram);
    /* Model the GOP window block; leave the rest of the RIU unimplemented. */
    create_unimplemented_device("m7332.riu.low", M7332_RIU_BASE,
                                M7332_GOP_RIU_BASE - M7332_RIU_BASE);
    create_unimplemented_device("m7332.riu.high",
                                M7332_GOP_RIU_BASE + M7332_GOP_RIU_SIZE,
                                M7332_RIU_BASE + M7332_RIU_SIZE -
                                (M7332_GOP_RIU_BASE + M7332_GOP_RIU_SIZE));
    memory_region_init_io(&s->gop_riu, OBJECT(machine), &m7332_gop_riu_ops, s,
                          "m7332.gop_riu", M7332_GOP_RIU_SIZE);
    memory_region_add_subregion(memory, M7332_GOP_RIU_BASE, &s->gop_riu);

    /* Addresses outside the modelled RAM banks and the RIU must still
     * respond: a real MStar chip decodes most of its 4 GiB space, and a
     * guest access to an unmapped address raises an external abort that
     * shows up as SIGBUS in userspace. Map the gaps as unimplemented
     * devices so reads return zero and drivers fail gracefully instead. */
    create_unimplemented_device("m7332.low", 0x00000000, 0x1e000000);
    create_unimplemented_device("m7332.chip_top", 0x1e000000, 0x01000000);
    create_unimplemented_device("m7332.boot", 0x20000000,
                                M7332_RAM_BASE - 0x20000000);
    create_unimplemented_device("m7332.high1", ram_end,
                                M7332_FB_PHYS - ram_end);

    /* Framebuffer RAM outside the kernel's memory bank: see M7332_FB_PHYS. */
    memory_region_init_ram_nomigrate(&s->fb_ram, OBJECT(machine), "m7332.fbram",
                                     M7332_FB_RAM_SIZE, &error_fatal);
    vmstate_register_ram_global(&s->fb_ram);
    memory_region_add_subregion(memory, M7332_FB_PHYS, &s->fb_ram);
    create_unimplemented_device("m7332.high2", M7332_FB_PHYS + M7332_FB_RAM_SIZE,
                                0x100000000ULL - (M7332_FB_PHYS + M7332_FB_RAM_SIZE));

    s->fb_shadow = g_malloc0(M7332_FB_SIZE);
    timer_init_ms(&s->fb_timer, QEMU_CLOCK_VIRTUAL, m7332_fb_capture, s);
    timer_mod(&s->fb_timer, qemu_clock_get_ms(QEMU_CLOCK_VIRTUAL) + 1000);

    for (i = 0; i < cpus; i++) {
        Object *cpu = object_new(machine->cpu_type);

        object_property_set_bool(cpu, "has_el2", false, &error_fatal);
        object_property_set_int(cpu, "mp-affinity", i, &error_fatal);
        object_property_set_int(cpu, "cntfrq", M7332_TIMER_CLOCK, &error_fatal);
        qdev_realize(DEVICE(cpu), NULL, &error_fatal);
        object_unref(cpu);
    }

    gic = qdev_new(TYPE_ARM_GIC);
    qdev_prop_set_uint32(gic, "revision", 2);
    qdev_prop_set_uint32(gic, "num-cpu", cpus);
    qdev_prop_set_uint32(gic, "num-irq", M7332_GIC_IRQS);
    gic_bus = SYS_BUS_DEVICE(gic);
    sysbus_realize_and_unref(gic_bus, &error_fatal);
    sysbus_mmio_map(gic_bus, 0, M7332_GIC_DIST);
    sysbus_mmio_map(gic_bus, 1, M7332_GIC_CPU);

    global_timer = m7332_create_timer(TYPE_A9_GTIMER, cpus,
                                      M7332_GLOBAL_TIMER);
    for (i = 0; i < cpus; i++) {
        DeviceState *cpu = DEVICE(qemu_get_cpu(i));
        unsigned ppi = M7332_GIC_IRQS - GIC_INTERNAL + i * GIC_INTERNAL;

        sysbus_connect_irq(gic_bus, i, qdev_get_gpio_in(cpu, ARM_CPU_IRQ));
        sysbus_connect_irq(gic_bus, i + cpus,
                           qdev_get_gpio_in(cpu, ARM_CPU_FIQ));
        sysbus_connect_irq(global_timer, i, qdev_get_gpio_in(gic, ppi + 27));
        /* MStar's smp_twd driver programs CNTP over CP15 and uses PPI 30. */
        qdev_connect_gpio_out(cpu, GTIMER_PHYS,
                              qdev_get_gpio_in(gic, ppi + M7332_LOCAL_TIMER_IRQ));
    }

    /* UART0 is a 16550A with one register per eight bytes of RIU space. */
    serial_mm_init(memory, M7332_UART0, 3, qdev_get_gpio_in(gic, 0),
                   M7332_UART_CLOCK / 16, serial_hd(0), DEVICE_LITTLE_ENDIAN);

    s->boot_info.ram_size = machine->ram_size;
    s->boot_info.loader_start = M7332_RAM_BASE;
    s->boot_info.board_id = -1;
    s->boot_info.psci_conduit = QEMU_PSCI_CONDUIT_SMC;
    s->boot_info.modify_dtb = m7332_fixup_dtb;
    /* Vendor arch/arm/kernel/head-common.S::__vet_atags overwrites r2
     * with 0x23000000.  The stock Image has mov r2,#0x23000000 at
     * 0xc00081cc.  QEMU's usual placement after the initrd is ignored.
     */
    s->boot_info.skip_dtb_autoload = true;
    arm_load_kernel(ARM_CPU(qemu_get_cpu(0)), machine, &s->boot_info);
    m7332_load_atags(s);
    s->boot_info.dtb_start = M7332_DTB;
    if (arm_load_dtb(M7332_DTB, &s->boot_info, ram_end, &address_space_memory,
                     machine, ARM_CPU(qemu_get_cpu(0))) < 0) {
        exit(EXIT_FAILURE);
    }
}

static void m7332_class_init(ObjectClass *class, const void *data)
{
    static const char * const cpu_types[] = { ARM_CPU_TYPE_NAME("cortex-a15"), NULL };
    MachineClass *mc = MACHINE_CLASS(class);

    mc->desc = "MediaTek MT9602 / MStar M7332 (early boot)";
    mc->init = m7332_init;
    mc->valid_cpu_types = cpu_types;
    mc->default_cpu_type = cpu_types[0];
    mc->default_cpus = 4;
    mc->max_cpus = 4;
    mc->default_ram_id = "m7332.dram";
    mc->default_ram_size = M7332_RAM_SIZE;
    mc->no_parallel = true;
    mc->no_floppy = true;
    mc->no_cdrom = true;
}

static const TypeInfo m7332_type = {
    .name = TYPE_M7332_MACHINE,
    .parent = TYPE_MACHINE,
    .instance_size = sizeof(M7332Machine),
    .class_init = m7332_class_init,
    .interfaces = arm_machine_interfaces,
};

static void m7332_register_types(void)
{
    type_register_static(&m7332_type);
}

type_init(m7332_register_types);
