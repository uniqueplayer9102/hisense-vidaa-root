// Minimal framebuffer for the emulated M7332 board.
// Reserves a RAM window that the QEMU machine captures as an image.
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

#define FB_PHYS 0x38000000UL
#define FB_XRES 1920
#define FB_YRES 1080
#define FB_BPP 32
#define FB_STRIDE (FB_XRES * (FB_BPP / 8))
/* Two frames: DirectFB's DLBM_BACKVIDEO mode needs a front and back buffer. */
#define FB_FRAMES 4
#define FB_SIZE (FB_STRIDE * FB_YRES * FB_FRAMES)

static struct fb_info *m7332_fb_info;
static void __iomem *m7332_fb_mem;
static u32 m7332_palette[16];

static int m7332_fb_setcolreg(unsigned regno, unsigned red, unsigned green,
                              unsigned blue, unsigned transp,
                              struct fb_info *info)
{
    if (regno >= 16)
        return -EINVAL;
    red >>= 8; green >>= 8; blue >>= 8; transp >>= 8;
    m7332_palette[regno] = (red << 16) | (green << 8) | blue;
    return 0;
}

static int m7332_fb_check_var(struct fb_var_screeninfo *var,
                              struct fb_info *info)
{
    pr_info("m7332fb: check_var %ux%u virt %ux%u bpp %u activate %u\n",
            var->xres, var->yres, var->xres_virtual, var->yres_virtual,
            var->bits_per_pixel, var->activate);
    return 0;
}

static int m7332_fb_set_par(struct fb_info *info)
{
    pr_info("m7332fb: set_par %ux%u bpp %u\n",
            info->var.xres, info->var.yres, info->var.bits_per_pixel);
    return 0;
}

static int m7332_fb_pan_display(struct fb_var_screeninfo *var,
                                struct fb_info *info)
{
    unsigned long visible = (unsigned long)info->var.yres * info->fix.line_length;
    unsigned long offset = (unsigned long)var->yoffset * info->fix.line_length;

    pr_info("m7332fb: pan yoffset %u offset %lu\n", var->yoffset, offset);
    /* The host capture reads the first frame. When DirectFB flips to its
     * back buffer, copy that buffer to the front so the capture follows. */
    if (offset && offset + visible <= info->fix.smem_len)
        memmove(info->screen_base, info->screen_base + offset, visible);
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
        struct ms_fb_meminfo mem = { FB_PHYS, FB_SIZE };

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
        pr_info("m7332fb: unhandled ioctl 0x%08x\n", cmd);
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

static int __init m7332_fb_init(void)
{
    struct fb_info *info;

    info = framebuffer_alloc(0, NULL);
    if (!info)
        return -ENOMEM;

    info->fbops = &m7332_fb_ops;
    info->pseudo_palette = m7332_palette;

    info->var.xres = FB_XRES;
    info->var.yres = FB_YRES;
    info->var.xres_virtual = FB_XRES;
    info->var.yres_virtual = FB_YRES;
    info->var.bits_per_pixel = FB_BPP;
    info->var.pixclock = 10000;
    info->var.left_margin = 0;
    info->var.right_margin = 0;
    info->var.upper_margin = 0;
    info->var.lower_margin = 0;
    info->var.hsync_len = 1;
    info->var.vsync_len = 1;
    info->var.red.offset = 16; info->var.red.length = 8;
    info->var.green.offset = 8; info->var.green.length = 8;
    info->var.blue.offset = 0; info->var.blue.length = 8;
    info->var.transp.offset = 24; info->var.transp.length = 8;

    strlcpy(info->fix.id, "M7332FB", sizeof(info->fix.id));
    info->fix.type = FB_TYPE_PACKED_PIXELS;
    info->fix.visual = FB_VISUAL_TRUECOLOR;
    info->fix.xpanstep = 0;
    /* DirectFB refuses DLBM_BACKVIDEO modes unless panning is supported. */
    info->fix.ypanstep = 1;
    info->fix.ywrapstep = 0;
    info->fix.line_length = FB_STRIDE;
    info->fix.smem_start = FB_PHYS;
    info->fix.smem_len = FB_SIZE;
    info->fix.mmio_start = 0;
    info->fix.mmio_len = 0;
    info->fix.accel = FB_ACCEL_NONE;

    /* The framebuffer lives in ordinary RAM, which is already in the linear
     * map. ioremap() refuses RAM addresses on this kernel. */
    m7332_fb_mem = (void __iomem *)__va(FB_PHYS);
    info->screen_base = (char __iomem *)m7332_fb_mem;
    info->screen_size = FB_SIZE;

    if (fb_alloc_cmap(&info->cmap, 16, 0) < 0) {
        framebuffer_release(info);
        return -ENOMEM;
    }

    if (register_framebuffer(info) < 0) {
        fb_dealloc_cmap(&info->cmap);
        framebuffer_release(info);
        return -EINVAL;
    }

    {
        /* A visible pattern proves the host capture path works. */
        uint32_t __iomem *p = (uint32_t __iomem *)m7332_fb_mem;
        unsigned x, y;

        for (y = 0; y < FB_YRES; y++) {
            for (x = 0; x < FB_XRES; x++) {
                p[y * FB_XRES + x] = 0xff000000u |
                    ((x & 0xff) << 16) | ((y & 0xff) << 8) | ((x ^ y) & 0xff);
            }
        }
    }
    m7332_fb_info = info;
    pr_info("m7332fb: registered %ux%ux%d at 0x%08lx\n",
            FB_XRES, FB_YRES, FB_BPP, FB_PHYS);
    return 0;
}

static void __exit m7332_fb_exit(void)
{
    unregister_framebuffer(m7332_fb_info);
    fb_dealloc_cmap(&m7332_fb_info->cmap);
    framebuffer_release(m7332_fb_info);
}

module_init(m7332_fb_init);
module_exit(m7332_fb_exit);
MODULE_LICENSE("GPL");
MODULE_AUTHOR("vidaa-emulator");
MODULE_DESCRIPTION("Emulated M7332 RAM framebuffer");
