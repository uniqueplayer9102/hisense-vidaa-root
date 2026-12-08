// Framebuffer devices for the emulated M7332 board.
// Reserves a RAM window that the QEMU machine captures as an image and
// exposes it as several /dev/fbN devices, because the TV's DirectFB expects
// one framebuffer per MStar display layer.
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/fb.h>
#include <linux/io.h>
#include <linux/string.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/ioctl.h>

/* MStar fb extensions used by VIDAA's DirectFB (from its mstarFb.h). */
struct ms_fb_meminfo {
    __u64 phyAddr;
    __u32 length;
};

struct ms_fb_rect {
    __u16 x;
    __u16 y;
    __u16 width;
    __u16 height;
};

struct ms_fb_osdinfo {
    __u32 width;
    __u32 height;
    __u32 pitch;
    __u32 format; /* enum MI_FB_ColorFmt_e, ARGB8888 == 8 */
};

#define MS_FBIOGET_DFB_RESERVED   _IOR('F', 0x76, __u8)
#define MS_FBIOGET_BOOTLOGO_USED  _IOR('F', 0x77, __u8)
#define MS_FBIO_DISABLE_BOOTLOGO  _IO('F', 0x78)
#define MS_FBIO_BEGIN_TRANSACTION _IO('F', 0x79)
#define MS_FBIO_COMMIT_TRANSACTION _IO('F', 0x80)
#define MS_FBIO_MIOSD_INIT        _IO('F', 0x81)
#define MS_FBIOGET_MEM_INFO       _IOR('F', 0x72, struct ms_fb_meminfo)
#define MS_FBIOSET_MEM_INFO       _IOW('F', 0x73, struct ms_fb_meminfo)
#define MS_FBIOGET_IOMMU_USED     _IOR('F', 0x95, __u8)
#define MS_FBIOGET_SCREEN_LOCATION _IOR('F', 0x60, struct ms_fb_rect)

/* Outside the kernel's RAM bank, so MStar's /dev/malloc can map it.
 * Must match M7332_FB_PHYS in scripts/vidaa-qemu/m7332.c (separate
 * compilation units, so the compiler cannot check this). */
#define FB_PHYS 0xf0000000UL
#define FB_XRES 1920
#define FB_YRES 1080
#define FB_BPP 32
#define FB_STRIDE (FB_XRES * (FB_BPP / 8))
/* Each device gets a front and a back buffer: DirectFB's DLBM_BACKVIDEO
 * mode needs both. */
#define FB_FRAMES_PER_DEV 2
#define FB_DEV_SIZE (FB_STRIDE * FB_YRES * FB_FRAMES_PER_DEV)
/* fb0 = OSD/graphics plane, fb1 = the layer the VIDAA UI asks for. */
#define FB_COUNT 2
#define FB_SIZE (FB_DEV_SIZE * FB_COUNT)

struct m7332_fbdev {
    struct fb_info *info;
    void __iomem *mem;
    u32 palette[16];
};

static struct m7332_fbdev m7332_devs[FB_COUNT];

/* Zero-fill the caller's buffer for any read ioctl we don't model, so the
 * vendor DirectFB never consumes uninitialized stack data. */
static int m7332_fb_zero_read(unsigned int cmd, unsigned long arg)
{
    size_t size = _IOC_SIZE(cmd);
    void *zeros;
    int ret = 0;

    if (!(_IOC_DIR(cmd) & _IOC_READ) || !size || size > 1024 || !arg)
        return 0;
    zeros = kzalloc(size, GFP_KERNEL);
    if (!zeros)
        return -ENOMEM;
    if (copy_to_user((void __user *)arg, zeros, size))
        ret = -EFAULT;
    kfree(zeros);
    return ret;
}

static int m7332_fb_setcolreg(unsigned regno, unsigned red, unsigned green,
                              unsigned blue, unsigned transp,
                              struct fb_info *info)
{
    u32 *palette = m7332_devs[info->node].palette;

    if (regno >= 16)
        return -EINVAL;
    red >>= 8; green >>= 8; blue >>= 8; transp >>= 8;
    palette[regno] = (red << 16) | (green << 8) | blue;
    return 0;
}

static int m7332_fb_check_var(struct fb_var_screeninfo *var,
                              struct fb_info *info)
{
    pr_info("m7332fb%d: check_var %ux%u virt %ux%u bpp %u activate %u\n",
            info->node, var->xres, var->yres, var->xres_virtual,
            var->yres_virtual, var->bits_per_pixel, var->activate);
    /* The backing memory is a fixed 1920x1080x32 double buffer. */
    if (var->xres != FB_XRES || var->yres != FB_YRES ||
        var->bits_per_pixel != FB_BPP || var->xres_virtual < FB_XRES ||
        var->yres_virtual < FB_YRES ||
        var->yres_virtual > FB_YRES * FB_FRAMES_PER_DEV)
        return -EINVAL;
    return 0;
}

static int m7332_fb_set_par(struct fb_info *info)
{
    pr_info("m7332fb%d: set_par %ux%u bpp %u\n", info->node,
            info->var.xres, info->var.yres, info->var.bits_per_pixel);
    return 0;
}

static int m7332_fb_pan_display(struct fb_var_screeninfo *var,
                                struct fb_info *info)
{
    unsigned long visible = (unsigned long)info->var.yres * info->fix.line_length;
    unsigned long offset = (unsigned long)var->yoffset * info->fix.line_length;

    pr_info("m7332fb%d: pan yoffset %u offset %lu\n", info->node,
            var->yoffset, offset);
    /* The host capture reads the first frame. When DirectFB flips to its
     * back buffer, copy that buffer to the front so the capture follows.
     * screen_base is __iomem, so go through a small bounce buffer. */
    if (offset && offset + visible <= info->fix.smem_len) {
        const size_t chunk = 8192;
        void *tmp = kmalloc(chunk, GFP_KERNEL);
        unsigned long done = 0;

        if (!tmp)
            return -ENOMEM;
        while (done < visible) {
            size_t n = min(chunk, visible - done);

            memcpy_fromio(tmp, info->screen_base + offset + done, n);
            memcpy_toio(info->screen_base + done, tmp, n);
            done += n;
        }
        kfree(tmp);
    }
    return 0;
}

static int m7332_fb_ioctl(struct fb_info *info, unsigned int cmd,
                          unsigned long arg)
{
    u8 value;

    switch (cmd) {
    case MS_FBIOGET_DFB_RESERVED:
        /* DirectFB only accepts a framebuffer whose driver reports that its
         * memory is reserved for DFB. */
        value = 1;
        return put_user(value, (u8 __user *)arg);
    case MS_FBIOGET_BOOTLOGO_USED:
        value = 0;
        return put_user(value, (u8 __user *)arg);
    case MS_FBIOGET_MEM_INFO: {
        struct ms_fb_meminfo mem = {
            FB_PHYS + (u64)info->node * FB_DEV_SIZE, FB_DEV_SIZE
        };

        /* A valid memory range makes DirectFB skip its IOMMU/OSD setup. */
        return copy_to_user((void __user *)arg, &mem, sizeof(mem))
                   ? -EFAULT : 0;
    }
    case MS_FBIOSET_MEM_INFO:
        /* The emulated framebuffer address is fixed; ignore changes. */
        return 0;
    case MS_FBIOGET_IOMMU_USED:
        value = 0;
        return put_user(value, (u8 __user *)arg);
    case MS_FBIOGET_SCREEN_LOCATION:
    case _IOR('F', 0x85, struct ms_fb_rect): { /* FBIOGET_DISP_TIMING */
        struct ms_fb_rect rect = { 0, 0, FB_XRES, FB_YRES };

        return copy_to_user((void __user *)arg, &rect, sizeof(rect))
                   ? -EFAULT : 0;
    }
    case _IOR('F', 0x74, struct ms_fb_osdinfo): {
        struct ms_fb_osdinfo osd = { FB_XRES, FB_YRES, FB_STRIDE, 8 };

        return copy_to_user((void __user *)arg, &osd, sizeof(osd))
                   ? -EFAULT : 0;
    }
    case MS_FBIO_MIOSD_INIT:
    case MS_FBIO_DISABLE_BOOTLOGO:
    case MS_FBIO_BEGIN_TRANSACTION:
    case MS_FBIO_COMMIT_TRANSACTION:
        return 0;
    default:
        pr_info("m7332fb%d: unhandled ioctl 0x%08x\n", info->node, cmd);
        return m7332_fb_zero_read(cmd, arg);
    }
}

static struct fb_ops m7332_fb_ops = {
    .owner          = THIS_MODULE,
    .fb_fillrect    = cfb_fillrect,
    .fb_copyarea    = cfb_copyarea,
    .fb_imageblit   = cfb_imageblit,
    .fb_setcolreg   = m7332_fb_setcolreg,
    .fb_check_var   = m7332_fb_check_var,
    .fb_set_par     = m7332_fb_set_par,
    .fb_pan_display = m7332_fb_pan_display,
    .fb_ioctl       = m7332_fb_ioctl,
};

static int m7332_register_one(unsigned index)
{
    struct m7332_fbdev *dev = &m7332_devs[index];
    struct fb_info *info;

    info = framebuffer_alloc(0, NULL);
    if (!info)
        return -ENOMEM;

    info->fbops = &m7332_fb_ops;
    info->pseudo_palette = dev->palette;

    info->var.xres = FB_XRES;
    info->var.yres = FB_YRES;
    info->var.xres_virtual = FB_XRES;
    info->var.yres_virtual = FB_YRES * FB_FRAMES_PER_DEV;
    info->var.bits_per_pixel = FB_BPP;
    info->var.pixclock = 10000;
    info->var.hsync_len = 1;
    info->var.vsync_len = 1;
    info->var.red.offset = 16; info->var.red.length = 8;
    info->var.green.offset = 8; info->var.green.length = 8;
    info->var.blue.offset = 0; info->var.blue.length = 8;
    info->var.transp.offset = 24; info->var.transp.length = 8;

    snprintf(info->fix.id, sizeof(info->fix.id), "M7332FB%u", index);
    info->fix.type = FB_TYPE_PACKED_PIXELS;
    info->fix.visual = FB_VISUAL_TRUECOLOR;
    info->fix.xpanstep = 0;
    /* DirectFB refuses DLBM_BACKVIDEO modes unless panning is supported. */
    info->fix.ypanstep = 1;
    info->fix.ywrapstep = 0;
    info->fix.line_length = FB_STRIDE;
    info->fix.smem_start = FB_PHYS + index * FB_DEV_SIZE;
    info->fix.smem_len = FB_DEV_SIZE;
    info->fix.accel = FB_ACCEL_NONE;

    /* The framebuffer RAM is outside the kernel's linear map, so map it as
     * device memory. (Inside RAM, both ioremap and /dev/malloc refuse it.) */
    dev->mem = ioremap(FB_PHYS + index * FB_DEV_SIZE, FB_DEV_SIZE);
    if (!dev->mem) {
        fb_dealloc_cmap(&info->cmap);
        framebuffer_release(info);
        return -ENOMEM;
    }
    info->screen_base = (char __iomem *)dev->mem;
    info->screen_size = FB_DEV_SIZE;

    if (fb_alloc_cmap(&info->cmap, 16, 0) < 0) {
        iounmap(dev->mem);
        framebuffer_release(info);
        return -ENOMEM;
    }
    if (register_framebuffer(info) < 0) {
        fb_dealloc_cmap(&info->cmap);
        iounmap(dev->mem);
        framebuffer_release(info);
        return -EINVAL;
    }
    dev->info = info;
    pr_info("m7332fb: registered %s %ux%ux%d at 0x%08llx\n", info->fix.id,
            FB_XRES, FB_YRES, FB_BPP,
            (unsigned long long)info->fix.smem_start);
    return 0;
}

static void m7332_fill_pattern(unsigned index)
{
    uint32_t __iomem *p = (uint32_t __iomem *)m7332_devs[index].mem;
    unsigned x, y;

    for (y = 0; y < FB_YRES; y++) {
        for (x = 0; x < FB_XRES; x++) {
            if (index == 0)
                p[y * FB_XRES + x] = 0xff000000u | ((x & 0xff) << 16) |
                                    ((y & 0xff) << 8) | ((x ^ y) & 0xff);
            else
                p[y * FB_XRES + x] = 0xff20a0c0u;
        }
    }
}

static int __init m7332_fb_init(void)
{
    unsigned i;

    for (i = 0; i < FB_COUNT; i++) {
        int ret = m7332_register_one(i);

        if (ret) {
            while (i--) {
                unregister_framebuffer(m7332_devs[i].info);
                fb_dealloc_cmap(&m7332_devs[i].info->cmap);
                iounmap(m7332_devs[i].mem);
                framebuffer_release(m7332_devs[i].info);
            }
            return ret;
        }
        m7332_fill_pattern(i);
    }
    return 0;
}

static void __exit m7332_fb_exit(void)
{
    unsigned i;

    for (i = 0; i < FB_COUNT; i++) {
        if (!m7332_devs[i].info)
            continue;
        unregister_framebuffer(m7332_devs[i].info);
        fb_dealloc_cmap(&m7332_devs[i].info->cmap);
        iounmap(m7332_devs[i].mem);
        framebuffer_release(m7332_devs[i].info);
    }
}

module_init(m7332_fb_init);
module_exit(m7332_fb_exit);
MODULE_LICENSE("GPL");
MODULE_AUTHOR("vidaa-emulator");
MODULE_DESCRIPTION("Emulated M7332 RAM framebuffer devices");
