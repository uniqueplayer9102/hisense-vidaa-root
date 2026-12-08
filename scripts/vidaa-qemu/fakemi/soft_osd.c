/* Software MI OSD for the VIDAA emulator.
 *
 * The vendor DirectFB MStar graphics driver draws through the MI OSD API.
 * AP-owned physical surfaces must alias their framebuffer allocation: the
 * primary plane presents with FBIOPAN_DISPLAY, not an MI OSD window flip.
 * Other MI_OSD_* entry points are satisfied by stubs.S.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <sys/mman.h>
#include <linux/fb.h>

#include "mi_common.h"
#include "mi_osd.h"

#define MAX_SURFACES 64
#define MAX_WINDOWS  16
#define MAX_LAYERS   8

struct surface {
    int used;
    int owns_mem;
    MI_U32 width, height, pitch;
    MI_OSD_ColorFormat_e format;
    MI_U8 *mem;
};

struct window {
    int used;
    MI_HANDLE layer;
    MI_OSD_Rect_t rect;
    MI_U32 surf_w, surf_h;
    MI_HANDLE surf;
};

struct layer {
    int used;
    MI_OSD_Layer_e id;
    MI_U32 width, height;
    MI_HANDLE window;
};

static struct surface surfaces[MAX_SURFACES];
static struct window windows[MAX_WINDOWS];
static struct layer layers[MAX_LAYERS];
static MI_HANDLE last_surface;

static MI_U8 *fb_mem;
static MI_U32 fb_width, fb_height, fb_pitch, fb_size;
static MI_PHY fb_phys;

/* Keep the serial console usable when the UI redraws thousands of times. */
#define LOG_LIMIT 400
static int log_counts[64];

static void slog(const char *fmt, ...)
{
    char buf[512];
    va_list ap;
    int n;
    static int kmsg_fd = -2;

    va_start(ap, fmt);
    n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n < 0)
        return;
    if (kmsg_fd == -2)
        kmsg_fd = open("/dev/kmsg", O_WRONLY | O_CLOEXEC);
    if (kmsg_fd >= 0) {
        char line[600];
        int len = snprintf(line, sizeof(line), "SOFTOSD[%d]: %s",
                           (int)getpid(), buf);
        if (len > 0) {
            ssize_t written = write(kmsg_fd, line, (size_t)len);
            (void)written;
        }
    } else {
        fprintf(stderr, "SOFTOSD[%d]: %s", (int)getpid(), buf);
    }
}

/* slot identifies the call site; only the first LOG_LIMIT are printed. */
static int should_log(int slot)
{
    if (slot < 0 || slot >= (int)(sizeof(log_counts) / sizeof(log_counts[0])))
        return 1;
    if (log_counts[slot]++ < LOG_LIMIT)
        return 1;
    if (log_counts[slot] == LOG_LIMIT + 1)
        slog("(further slot %d messages suppressed)\n", slot);
    return 0;
}

static void present_attached(MI_HANDLE h);

/* Called by generated EABI stubs; arguments are preserved by the caller. */
void soft_osd_stub_log(const char *name)
{
    slog("stub %s (no implementation)\n", name);
}

__attribute__((constructor))
static void shim_loaded(void)
{
    char comm[64] = "?";
    FILE *f = fopen("/proc/self/comm", "r");

    if (f) {
        if (fgets(comm, sizeof(comm), f))
            comm[strcspn(comm, "\n")] = 0;
        fclose(f);
    }
    slog("loaded in %s, ppid %d\n", comm, (int)getppid());
}

static void fb_setup(void)
{
    struct fb_fix_screeninfo fix;
    struct fb_var_screeninfo var;
    int fd;

    if (fb_mem)
        return;
    fd = open("/dev/fb0", O_RDWR);
    if (fd < 0)
        return;
    /* Use the raw syscall: glibc's time64 redirect pulls in
     * __ioctl_time64@GLIBC_2.34, which the TV's glibc 2.31 lacks. */
    if (syscall(SYS_ioctl, fd, FBIOGET_FSCREENINFO, &fix) < 0 ||
        syscall(SYS_ioctl, fd, FBIOGET_VSCREENINFO, &var) < 0) {
        close(fd);
        return;
    }
    fb_width = var.xres;
    fb_height = var.yres;
    fb_pitch = fix.line_length;
    fb_size = fix.smem_len;
    fb_phys = fix.smem_start;
    fb_mem = mmap(NULL, fb_size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (fb_mem == MAP_FAILED)
        fb_mem = NULL;
    close(fd);
    slog("fb %ux%u pitch %u size %u at %p\n",
         fb_width, fb_height, fb_pitch, fb_size, fb_mem);
}

static MI_U32 color_to_pixel(const MI_OSD_RgbColor_t *c)
{
    if (!c)
        return 0xff000000;
    return ((MI_U32)c->u8Alpha << 24) | ((MI_U32)c->u8Red << 16) |
           ((MI_U32)c->u8Green << 8) | c->u8Blue;
}

static void fill_rect(MI_U8 *base, MI_U32 pitch, MI_U32 buf_w, MI_U32 buf_h,
                      MI_OSD_Rect_t rect, MI_U32 pixel)
{
    MI_U32 x, y;
    MI_U32 x0 = rect.u32X, y0 = rect.u32Y;
    MI_U32 x1, y1;

    if (x0 >= buf_w || y0 >= buf_h)
        return;
    x1 = x0 + (rect.u32Width < buf_w - x0 ? rect.u32Width : buf_w - x0);
    y1 = y0 + (rect.u32Height < buf_h - y0 ? rect.u32Height : buf_h - y0);
    for (y = y0; y < y1; y++) {
        MI_U32 *row = (MI_U32 *)(base + y * pitch);
        for (x = x0; x < x1; x++)
            row[x] = pixel;
    }
}

static struct surface *surface_get(MI_HANDLE h)
{
    if (h <= 0 || h > MAX_SURFACES)
        return NULL;
    return surfaces[h - 1].used ? &surfaces[h - 1] : NULL;
}

static void put_pixel(struct surface *s, MI_U32 x, MI_U32 y, MI_U32 pixel)
{
    if (!s || x >= s->width || y >= s->height)
        return;
    *(MI_U32 *)(s->mem + y * s->pitch + x * 4) = pixel;
}

static void draw_hline(struct surface *s, MI_U32 x0, MI_U32 x1, MI_U32 y,
                       MI_U32 pixel, MI_U32 width)
{
    MI_U32 w, x;

    if (x0 >= s->width || y >= s->height)
        return;
    if (x1 >= s->width) x1 = s->width - 1;
    if (width > s->height - y) width = s->height - y;
    for (w = 0; w < width; w++)
        for (x = x0; x <= x1; x++)
            put_pixel(s, x, y + w, pixel);
}

MI_RESULT MI_OSD_Init(const MI_OSD_InitParams_t *params)
{
    (void)params;
    fb_setup();
    if (should_log(0))
        slog("Init\n");
    return MI_OK;
}

MI_RESULT MI_OSD_SurfaceCreate(const MI_OSD_SurfaceInfo_t *info,
                               MI_HANDLE *handle)
{
    int i;

    slog("SurfaceCreate entry info %p handle %p\n", info, handle);
    if (!info || !handle || !info->u32Width || !info->u32Height)
        return MI_ERR_INVALID_PARAMETER;
    /* The software pixel helpers below operate on ARGB words only. */
    if (info->eColorFormat != E_MI_OSD_COLOR_FORMAT_ARGB8888)
        return MI_ERR_NOT_SUPPORT;
    if (info->u32Width > 0xffffffffU / 4 ||
        (info->u32Pitch && info->u32Pitch < info->u32Width * 4))
        return MI_ERR_INVALID_PARAMETER;
    fb_setup();
    for (i = 0; i < MAX_SURFACES; i++) {
        if (!surfaces[i].used)
            break;
    }
    if (i == MAX_SURFACES || !info || !handle)
        return MI_ERR_RESOURCES;

    surfaces[i].used = 1;
    surfaces[i].width = info->u32Width;
    surfaces[i].height = info->u32Height;
    surfaces[i].pitch = info->u32Pitch ? info->u32Pitch : info->u32Width * 4;
    surfaces[i].format = info->eColorFormat;
    {
        unsigned long long size = (unsigned long long)surfaces[i].pitch *
                                  surfaces[i].height;
        unsigned long long offset = info->phyAddr - fb_phys;

        if (!size || size > 0xffffffffULL) {
            memset(&surfaces[i], 0, sizeof(surfaces[i]));
            return MI_ERR_INVALID_PARAMETER;
        }
        if (info->eMemoryType == E_MI_OSD_MEMORY_PHY_OS && fb_mem &&
            info->phyAddr >= fb_phys && offset <= fb_size &&
            size <= fb_size - offset) {
            surfaces[i].mem = fb_mem + offset;
        } else {
            surfaces[i].mem = calloc(1, (size_t)size);
            surfaces[i].owns_mem = 1;
        }
        if (!surfaces[i].mem) {
            memset(&surfaces[i], 0, sizeof(surfaces[i]));
            return MI_ERR_RESOURCES;
        }
    }
    *handle = i + 1;
    last_surface = *handle;
    slog("SurfaceCreate %ux%u pitch %u fmt %d -> %d\n",
         surfaces[i].width, surfaces[i].height,
         surfaces[i].pitch, surfaces[i].format, *handle);
    slog("surface %d type %d phys %llx backing %s\n",
         *handle, info->eMemoryType, (unsigned long long)info->phyAddr,
         surfaces[i].owns_mem ? "heap" : "fb0");
    return MI_OK;
}

MI_RESULT MI_OSD_SurfaceDestroy(MI_HANDLE h)
{
    struct surface *s = surface_get(h);

    slog("SurfaceDestroy %d\n", h);
    if (!s)
        return MI_ERR_INVALID_HANDLE;
    if (s->owns_mem)
        free(s->mem);
    memset(s, 0, sizeof(*s));
    return MI_OK;
}

MI_RESULT MI_OSD_SurfaceClear(MI_HANDLE h, const MI_OSD_RgbColor_t *color,
                             MI_OSD_RenderJob_t *job)
{
    struct surface *s = surface_get(h);

    slog("SurfaceClear %d\n", h);
    (void)job;
    if (!s)
        return MI_ERR_INVALID_HANDLE;
    fill_rect(s->mem, s->pitch, s->width, s->height,
              (MI_OSD_Rect_t){ 0, 0, s->width, s->height },
              color_to_pixel(color));
    if (job) job->u32JobId = 0;
    present_attached(h);
    return MI_OK;
}

MI_RESULT MI_OSD_SurfaceEnableColorKey(MI_HANDLE h)
{
    if (should_log(1))
        slog("SurfaceEnableColorKey %d\n", h);
    return MI_OK;
}

MI_RESULT MI_OSD_SurfaceDisableColorKey(MI_HANDLE h)
{
    if (should_log(2))
        slog("SurfaceDisableColorKey %d\n", h);
    return MI_OK;
}

MI_RESULT MI_OSD_SurfaceSetColorKey(MI_HANDLE h,
                                   const MI_OSD_ColorKeyInfo_t *key)
{
    (void)key;
    if (should_log(3))
        slog("SurfaceSetColorKey %d\n", h);
    return MI_OK;
}

MI_RESULT MI_OSD_SurfaceSetPalette(MI_HANDLE h, MI_U32 offset, MI_U32 size,
                                  MI_OSD_ColorFormat_e format,
                                  const void *color)
{
    (void)color;
    if (should_log(4))
        slog("SurfaceSetPalette %d off %u size %u fmt %d\n",
             h, offset, size, format);
    return MI_OK;
}

MI_RESULT MI_OSD_SurfaceSetConstAlpha(MI_HANDLE h, const MI_U8 alpha)
{
    if (should_log(5))
        slog("SurfaceSetConstAlpha %d alpha %u\n", h, alpha);
    return MI_OK;
}

MI_RESULT MI_OSD_SurfaceFlush(MI_HANDLE h)
{
    struct surface *s = surface_get(h);

    if (should_log(6))
        slog("SurfaceFlush %d\n", h);
    if (!s)
        return MI_ERR_INVALID_HANDLE;
    present_attached(h);
    return MI_OK;
}

MI_RESULT MI_OSD_FillRect(MI_HANDLE h, const MI_OSD_RectAttr_t *attr,
                          const MI_OSD_BlitOpt_t *opt,
                          MI_OSD_RenderJob_t *job)
{
    struct surface *s = surface_get(h);

    (void)opt;
    (void)job;
    if (!s || !attr)
        return MI_ERR_INVALID_HANDLE;
    if (should_log(7))
        slog("FillRect surface %d rect %u,%u %ux%u color %02x%02x%02x%02x grad %d\n",
             h, attr->stDstRect.u32X, attr->stDstRect.u32Y,
             attr->stDstRect.u32Width, attr->stDstRect.u32Height,
             attr->stStartColor.u8Alpha, attr->stStartColor.u8Red,
             attr->stStartColor.u8Green, attr->stStartColor.u8Blue,
             attr->eColorGradient);
    fill_rect(s->mem, s->pitch, s->width, s->height, attr->stDstRect,
              color_to_pixel(&attr->stStartColor));
    if (job) job->u32JobId = 0;
    present_attached(h);
    return MI_OK;
}

MI_RESULT MI_OSD_Bitblit(MI_HANDLE src_h, const MI_OSD_Rect_t *src_rect,
                         MI_HANDLE dst_h, const MI_OSD_Rect_t *dst_rect,
                         const MI_OSD_BlitOpt_t *opt,
                         MI_OSD_RenderJob_t *job)
{
    struct surface *src = surface_get(src_h), *dst = surface_get(dst_h);
    MI_U32 y;

    (void)opt;
    (void)job;
    if (!src || !dst || !src_rect || !dst_rect)
        return MI_ERR_INVALID_HANDLE;
    if (should_log(10))
        slog("Bitblit %d(%u,%u %ux%u) -> %d(%u,%u %ux%u)\n",
             src_h, src_rect->u32X, src_rect->u32Y,
             src_rect->u32Width, src_rect->u32Height,
             dst_h, dst_rect->u32X, dst_rect->u32Y,
             dst_rect->u32Width, dst_rect->u32Height);
    if (src_rect->u32X >= src->width || dst_rect->u32X >= dst->width)
        return MI_OK;

    for (y = 0; y < dst_rect->u32Height && y < src_rect->u32Height; y++) {
        MI_U32 dy = dst_rect->u32Y + y, sy = src_rect->u32Y + y;
        MI_U32 w = dst_rect->u32Width < src_rect->u32Width ?
                   dst_rect->u32Width : src_rect->u32Width;

        if (dy >= dst->height || sy >= src->height)
            break;
        if (w > dst->width - dst_rect->u32X)
            w = dst->width - dst_rect->u32X;
        if (w > src->width - src_rect->u32X)
            w = src->width - src_rect->u32X;
        memmove(dst->mem + dy * dst->pitch + dst_rect->u32X * 4,
               src->mem + sy * src->pitch + src_rect->u32X * 4, w * 4);
    }
    if (job) job->u32JobId = 0;
    present_attached(dst_h);
    return MI_OK;
}

MI_RESULT MI_OSD_DrawLine(MI_HANDLE h, const MI_OSD_LineAttr_t *attr,
                         MI_OSD_RenderJob_t *job)
{
    struct surface *s = surface_get(h);
    MI_U32 pixel, x0, y0, x1, y1, w;

    (void)job;
    if (!s || !attr)
        return MI_ERR_INVALID_HANDLE;
    if (should_log(8))
        slog("DrawLine surface %d (%u,%u)-(%u,%u) width %u\n",
             h, attr->u32X1, attr->u32Y1, attr->u32X2, attr->u32Y2,
             attr->u32LineWidth);
    pixel = color_to_pixel(&attr->stColor);
    w = attr->u32LineWidth ? attr->u32LineWidth : 1;
    x0 = attr->u32X1; y0 = attr->u32Y1; x1 = attr->u32X2; y1 = attr->u32Y2;
    /* Avoid unbounded loops on unsigned representations of negative coords. */
    if (x0 >= s->width || x1 >= s->width || y0 >= s->height || y1 >= s->height)
        return MI_ERR_INVALID_PARAMETER;
    if (w > s->width) w = s->width;

    if (y0 == y1) {
        if (x0 > x1) { MI_U32 t = x0; x0 = x1; x1 = t; }
        draw_hline(s, x0, x1, y0, pixel, w);
        if (job) job->u32JobId = 0;
        present_attached(h);
        return MI_OK;
    }
    {
        /* Bresenham for arbitrary slopes. */
        long dx = (long)x1 - (long)x0;
        long dy = (long)y1 - (long)y0;
        long sx = dx < 0 ? -1 : 1;
        long sy = dy < 0 ? -1 : 1;
        long err;
        long x = x0, y = y0;

        if (dx < 0) dx = -dx;
        if (dy < 0) dy = -dy;
        err = dx - dy;
        for (;;) {
            MI_U32 i;
            for (i = 0; i < w; i++)
                put_pixel(s, (MI_U32)x + i, (MI_U32)y, pixel);
            if (x == (long)x1 && y == (long)y1)
                break;
            {
                long e2 = 2 * err;
                if (e2 > -dy) { err -= dy; x += sx; }
                if (e2 < dx) { err += dx; y += sy; }
            }
        }
    }
    if (job) job->u32JobId = 0;
    present_attached(h);
    return MI_OK;
}

/* Not declared in mi_osd.h; referenced weakly by the vendor driver. */
MI_RESULT MI_OSD_DrawLine_EX(MI_HANDLE h, const MI_OSD_LineAttr_t *attr,
                            MI_OSD_RenderJob_t *job,
                            const MI_OSD_BlitOpt_t *opt)
{
    (void)opt;
    return MI_OSD_DrawLine(h, attr, job);
}

MI_RESULT MI_OSD_DrawOval(MI_HANDLE h, const MI_OSD_OvalAttr_t *attr,
                         const MI_OSD_BlitOpt_t *opt,
                         MI_OSD_RenderJob_t *job)
{
    struct surface *s = surface_get(h);
    MI_U32 pixel, x, y, width, height;
    double rx, ry, cx, cy;

    (void)opt;
    (void)job;
    if (!s || !attr)
        return MI_ERR_INVALID_HANDLE;
    if (should_log(9))
        slog("DrawOval surface %d rect %u,%u %ux%u\n",
             h, attr->stDstRect.u32X, attr->stDstRect.u32Y,
             attr->stDstRect.u32Width, attr->stDstRect.u32Height);
    pixel = color_to_pixel(&attr->stColor);
    width = attr->stDstRect.u32Width;
    height = attr->stDstRect.u32Height;
    if (!width || !height)
        return MI_OK;
    rx = width / 2.0;
    ry = height / 2.0;
    cx = attr->stDstRect.u32X + rx;
    cy = attr->stDstRect.u32Y + ry;
    /* Filled ellipse, clipped to the surface; no libm dependency. */
    for (y = attr->stDstRect.u32Y; y < s->height && y - attr->stDstRect.u32Y < height; y++) {
        for (x = attr->stDstRect.u32X; x < s->width && x - attr->stDstRect.u32X < width; x++) {
            double dx = (x + 0.5 - cx) / rx;
            double dy = (y + 0.5 - cy) / ry;
            if (dx * dx + dy * dy <= 1.0)
                put_pixel(s, x, y, pixel);
        }
    }
    if (job) job->u32JobId = 0;
    present_attached(h);
    return MI_OK;
}

MI_RESULT MI_OSD_WindowCreate(const MI_OSD_WindowInfo_t *info,
                              MI_HANDLE *handle)
{
    int i;

    slog("WindowCreate entry info %p handle %p\n", info, handle);
    for (i = 0; i < MAX_WINDOWS; i++) {
        if (!windows[i].used)
            break;
    }
    if (i == MAX_WINDOWS || !info || !handle)
        return MI_ERR_RESOURCES;
    windows[i].used = 1;
    windows[i].layer = info->hLayer;
    windows[i].rect = info->stRect;
    windows[i].surf_w = info->u32SurfaceWidth;
    windows[i].surf_h = info->u32SurfaceHeight;
    {
        MI_OSD_SurfaceInfo_t si;

        memset(&si, 0, sizeof(si));
        si.u32Width = windows[i].surf_w;
        si.u32Height = windows[i].surf_h;
        si.eColorFormat = info->eColorFormat;
        MI_RESULT result = MI_OSD_SurfaceCreate(&si, &windows[i].surf);
        if (result != MI_OK) {
            memset(&windows[i], 0, sizeof(windows[i]));
            return result;
        }
    }
    *handle = i + 1;
    slog("WindowCreate layer %d rect %u,%u %ux%u surf %ux%u -> %d\n",
         windows[i].layer, windows[i].rect.u32X, windows[i].rect.u32Y,
         windows[i].rect.u32Width, windows[i].rect.u32Height,
         windows[i].surf_w, windows[i].surf_h, *handle);
    return MI_OK;
}

MI_RESULT MI_OSD_WindowSetRect(MI_HANDLE h, const MI_OSD_Rect_t *rect)
{
    slog("WindowSetRect entry %d\n", h);
    if (h <= 0 || h > MAX_WINDOWS || !windows[h - 1].used || !rect)
        return MI_ERR_INVALID_HANDLE;
    slog("WindowSetRect %d -> %u,%u %ux%u\n", h, rect->u32X, rect->u32Y,
         rect->u32Width, rect->u32Height);
    windows[h - 1].rect = *rect;
    return MI_OK;
}

MI_RESULT MI_OSD_WindowGetSurface(MI_HANDLE win_h, MI_HANDLE *surf_h)
{
    slog("WindowGetSurface %d\n", win_h);
    if (!surf_h || win_h <= 0 || win_h > MAX_WINDOWS || !windows[win_h - 1].used)
        return MI_ERR_INVALID_PARAMETER;
    *surf_h = windows[win_h - 1].surf;
    return MI_OK;
}

MI_RESULT MI_OSD_WindowFlipSurface(MI_HANDLE win_h, const MI_OSD_Rect_t *rect)
{
    (void)rect;
    slog("WindowFlipSurface %d\n", win_h);
    if (win_h <= 0 || win_h > MAX_WINDOWS || !windows[win_h - 1].used)
        return MI_ERR_INVALID_HANDLE;
    return MI_OSD_WindowFlipByExternSurface(win_h, windows[win_h - 1].surf);
}

MI_RESULT MI_OSD_WindowFlipByExternQueue(MI_HANDLE win_h,
                                        const MI_OSD_FlipQueueInfo_t *queue)
{
    slog("WindowFlipByExternQueue %d\n", win_h);
    if (!queue)
        return MI_ERR_INVALID_PARAMETER;
    return MI_OSD_WindowFlipByExternSurface(win_h, queue->hSurface);
}

/* Copy a surface into the framebuffer at the given rectangle. */
static MI_RESULT present(MI_HANDLE surf_h, MI_OSD_Rect_t rect, const char *why)
{
    struct surface *s = surface_get(surf_h);
    MI_U32 y, copy_h, copy_w;

    fb_setup();
    if (!s || !fb_mem)
        return MI_ERR_INVALID_HANDLE;
    if (rect.u32X >= fb_width || rect.u32Y >= fb_height)
        return MI_OK;

    copy_h = s->height < rect.u32Height ? s->height : rect.u32Height;
    copy_w = s->width < rect.u32Width ? s->width : rect.u32Width;
    for (y = 0; y < copy_h; y++) {
        MI_U32 dy = rect.u32Y + y;
        MI_U32 width = copy_w;

        if (dy >= fb_height)
            break;
        if (width > fb_width - rect.u32X)
            width = fb_width - rect.u32X;
        memmove(fb_mem + dy * fb_pitch + rect.u32X * 4,
               s->mem + y * s->pitch, width * 4);
    }
    if (should_log(11))
        slog("present %s surface %d rect %u,%u %ux%u src %ux%u\n",
             why, surf_h, rect.u32X, rect.u32Y, rect.u32Width,
             rect.u32Height, s->width, s->height);
    return MI_OK;
}

/* fb0-backed surfaces are already visible. Only copy other surfaces if an
 * OSD window has actually attached them; arbitrary offscreen/source surfaces
 * must not overwrite the captured primary plane. */
static void present_attached(MI_HANDLE h)
{
    int i;
    struct surface *s = surface_get(h);
    if (s && s->owns_mem) {
        for (i = 0; i < MAX_WINDOWS; i++) {
            if (windows[i].used && windows[i].surf == h)
                present(h, windows[i].rect, "draw attached");
        }
    }
}

MI_RESULT MI_OSD_WindowFlipByExternSurface(MI_HANDLE win_h, MI_HANDLE surf_h)
{
    struct window *w;

    slog("WindowFlipByExternSurface entry win %d surf %d\n", win_h, surf_h);
    if (win_h <= 0 || win_h > MAX_WINDOWS || !windows[win_h - 1].used)
        return MI_ERR_INVALID_HANDLE;
    w = &windows[win_h - 1];
    if (!surface_get(surf_h))
        return MI_ERR_INVALID_HANDLE;
    w->surf = surf_h;
    slog("WindowFlipByExternSurface win %d surf %d\n", win_h, surf_h);
    return present(surf_h, w->rect, "flip");
}

MI_RESULT MI_OSD_LayerApplyConfig(MI_HANDLE layer_h)
{
    MI_OSD_Rect_t rect = { 0, 0, 1920, 1080 };
    int i;

    slog("LayerApplyConfig entry %d\n", layer_h);
    if (layer_h <= 0 || layer_h > MAX_LAYERS || !layers[layer_h - 1].used)
        return MI_ERR_INVALID_HANDLE;
    for (i = 0; i < MAX_WINDOWS; i++) {
        if (windows[i].used && windows[i].layer == layer_h) {
            rect = windows[i].rect;
            present(windows[i].surf, rect, "apply");
        }
    }
    slog("LayerApplyConfig layer %d rect %u,%u %ux%u last %d\n", layer_h,
         rect.u32X, rect.u32Y, rect.u32Width, rect.u32Height, last_surface);
    return MI_OK;
}

MI_RESULT MI_OSD_LayerCreate(const MI_OSD_LayerInfo_t *info, MI_HANDLE *handle)
{
    int i;

    slog("LayerCreate entry info %p handle %p\n", info, handle);
    for (i = 0; i < MAX_LAYERS; i++) {
        if (!layers[i].used)
            break;
    }
    if (i == MAX_LAYERS || !info || !handle)
        return MI_ERR_RESOURCES;
    layers[i].used = 1;
    layers[i].id = info->eLayerId;
    layers[i].width = info->stLayerCustomSize.u32LayerWidth;
    layers[i].height = info->stLayerCustomSize.u32LayerHeight;
    *handle = i + 1;
    slog("LayerCreate id %d %ux%u -> %d\n",
         layers[i].id, layers[i].width, layers[i].height, *handle);
    return MI_OK;
}

MI_RESULT MI_OSD_GetLayerHandle(const MI_OSD_GetLayerHandleParams_t *params,
                                MI_HANDLE *handle)
{
    int i;

    slog("GetLayerHandle entry params %p\n", params);
    if (!params || !handle)
        return MI_ERR_INVALID_PARAMETER;
    for (i = 0; i < MAX_LAYERS; i++) {
        if (layers[i].used && layers[i].id == params->eLayerId) {
            *handle = i + 1;
            return MI_OK;
        }
    }
    return MI_ERR_INVALID_HANDLE;
}

MI_RESULT MI_OSD_LayerQueryWindowHandle(MI_HANDLE layer_h, MI_HANDLE *win_h)
{
    int i;

    slog("LayerQueryWindowHandle %d\n", layer_h);
    if (!win_h || layer_h <= 0 || layer_h > MAX_LAYERS)
        return MI_ERR_INVALID_HANDLE;
    for (i = 0; i < MAX_WINDOWS; i++) {
        if (windows[i].used && windows[i].layer == layer_h) {
            *win_h = i + 1;
            return MI_OK;
        }
    }
    return MI_ERR_INVALID_HANDLE;
}

MI_RESULT MI_OSD_LayerGetSize(MI_HANDLE h, MI_U32 *w, MI_U32 *hgt)
{
    slog("LayerGetSize %d\n", h);
    if (h <= 0 || h > MAX_LAYERS || !layers[h - 1].used)
        return MI_ERR_INVALID_HANDLE;
    if (w)
        *w = layers[h - 1].width;
    if (hgt)
        *hgt = layers[h - 1].height;
    return MI_OK;
}

MI_RESULT MI_OSD_LayerSetCustomSize(MI_HANDLE h,
                                    const MI_OSD_LayerCustomSize_t *size)
{
    slog("LayerSetCustomSize %d\n", h);
    if (h <= 0 || h > MAX_LAYERS || !layers[h - 1].used || !size)
        return MI_ERR_INVALID_HANDLE;
    layers[h - 1].width = size->u32LayerWidth;
    layers[h - 1].height = size->u32LayerHeight;
    return MI_OK;
}

MI_RESULT MI_OSD_GetDefaultBlitOpt(MI_OSD_BlitOpt_t *opt)
{
    slog("GetDefaultBlitOpt\n");
    if (opt)
        memset(opt, 0, sizeof(*opt));
    return MI_OK;
}

MI_RESULT MI_OSD_BeginDraw(void)
{
    if (should_log(12))
        slog("BeginDraw\n");
    return MI_OK;
}
MI_RESULT MI_OSD_EndDraw(void)
{
    if (should_log(13))
        slog("EndDraw\n");
    return MI_OK;
}
MI_RESULT MI_OSD_WaitRenderDone(const MI_OSD_RenderJob_t *job)
{
    (void)job;
    if (should_log(14))
        slog("WaitRenderDone\n");
    return MI_OK;
}
MI_RESULT MI_OSD_DisableBootLogo(void)
{
    slog("DisableBootLogo\n");
    return MI_OK;
}
MI_RESULT MI_OSD_SetDebugLevel(MI_DBG_LEVEL level)
{
    (void)level;
    slog("SetDebugLevel %d\n", level);
    return MI_OK;
}
