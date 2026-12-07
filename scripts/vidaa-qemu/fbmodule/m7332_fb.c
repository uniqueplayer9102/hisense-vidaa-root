// Minimal framebuffer for the emulated M7332 board.
// Reserves a RAM window that the QEMU machine captures as an image.
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/fb.h>
#include <linux/io.h>
#include <linux/string.h>
#include <linux/slab.h>

#define FB_PHYS 0x38000000UL
#define FB_XRES 1920
#define FB_YRES 1080
#define FB_BPP 32
#define FB_STRIDE (FB_XRES * (FB_BPP / 8))
#define FB_SIZE (FB_STRIDE * FB_YRES)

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

static struct fb_ops m7332_fb_ops = {
    .owner          = THIS_MODULE,
    .fb_fillrect    = cfb_fillrect,
    .fb_copyarea    = cfb_copyarea,
    .fb_imageblit   = cfb_imageblit,
    .fb_setcolreg   = m7332_fb_setcolreg,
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
    info->fix.ypanstep = 0;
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
