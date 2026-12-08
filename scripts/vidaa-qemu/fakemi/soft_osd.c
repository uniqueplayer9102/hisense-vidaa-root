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
    fprintf(stderr, "SOFTOSD: fb %ux%u pitch %u size %u at %p\n",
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
    MI_U32 x1 = x0 + rect.u32Width, y1 = y0 + rect.u32Height;

    if (x1 > buf_w) x1 = buf_w;
    if (y1 > buf_h) y1 = buf_h;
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

MI_RESULT MI_OSD_SurfaceCreate(const MI_OSD_SurfaceInfo_t *info,
                               MI_HANDLE *handle)
{
    int i;

    if (!info || !handle || !info->u32Width || !info->u32Height)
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
    fprintf(stderr, "SOFTOSD: SurfaceCreate %ux%u pitch %u fmt %d -> %d\n",
            surfaces[i].width, surfaces[i].height, surfaces[i].pitch,
             surfaces[i].format, *handle);
    fprintf(stderr, "SOFTOSD: surface %d type %d phys %llx backing %s\n",
            *handle, info->eMemoryType, (unsigned long long)info->phyAddr,
            surfaces[i].owns_mem ? "heap" : "fb0");
    return MI_OK;
}

MI_RESULT MI_OSD_SurfaceDestroy(MI_HANDLE h)
{
    struct surface *s = surface_get(h);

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

    (void)job;
    if (!s)
        return MI_ERR_INVALID_HANDLE;
    fill_rect(s->mem, s->pitch, s->width, s->height,
              (MI_OSD_Rect_t){ 0, 0, s->width, s->height },
              color_to_pixel(color));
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
    fprintf(stderr, "SOFTOSD: FillRect surface %d rect %u,%u %ux%u\n",
            h, attr->stDstRect.u32X, attr->stDstRect.u32Y,
            attr->stDstRect.u32Width, attr->stDstRect.u32Height);
    fill_rect(s->mem, s->pitch, s->width, s->height, attr->stDstRect,
              color_to_pixel(&attr->stStartColor));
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
    fprintf(stderr, "SOFTOSD: Bitblit %d(%u,%u %ux%u) -> %d(%u,%u %ux%u)\n",
            src_h, src_rect->u32X, src_rect->u32Y,
            src_rect->u32Width, src_rect->u32Height,
            dst_h, dst_rect->u32X, dst_rect->u32Y,
            dst_rect->u32Width, dst_rect->u32Height);

    for (y = 0; y < dst_rect->u32Height && y < src_rect->u32Height; y++) {
        MI_U32 dy = dst_rect->u32Y + y, sy = src_rect->u32Y + y;
        MI_U32 w = dst_rect->u32Width < src_rect->u32Width ?
                   dst_rect->u32Width : src_rect->u32Width;

        if (dy >= dst->height || sy >= src->height)
            break;
        if (dst_rect->u32X + w > dst->width)
            w = dst->width - dst_rect->u32X;
        if (src_rect->u32X + w > src->width)
            w = src->width - src_rect->u32X;
        memcpy(dst->mem + dy * dst->pitch + dst_rect->u32X * 4,
               src->mem + sy * src->pitch + src_rect->u32X * 4, w * 4);
    }
    return MI_OK;
}

MI_RESULT MI_OSD_WindowCreate(const MI_OSD_WindowInfo_t *info,
                              MI_HANDLE *handle)
{
    int i;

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
        MI_OSD_SurfaceCreate(&si, &windows[i].surf);
    }
    *handle = i + 1;
    fprintf(stderr, "SOFTOSD: WindowCreate layer %d rect %u,%u %ux%u surf %ux%u -> %d\n",
            windows[i].layer, windows[i].rect.u32X, windows[i].rect.u32Y,
            windows[i].rect.u32Width, windows[i].rect.u32Height,
            windows[i].surf_w, windows[i].surf_h, *handle);
    return MI_OK;
}

MI_RESULT MI_OSD_WindowSetRect(MI_HANDLE h, const MI_OSD_Rect_t *rect)
{
    if (h <= 0 || h > MAX_WINDOWS || !windows[h - 1].used || !rect)
        return MI_ERR_INVALID_HANDLE;
    windows[h - 1].rect = *rect;
    return MI_OK;
}

MI_RESULT MI_OSD_WindowGetSurface(MI_HANDLE win_h, MI_HANDLE *surf_h)
{
    if (!surf_h || win_h <= 0 || win_h > MAX_WINDOWS || !windows[win_h - 1].used)
        return MI_ERR_INVALID_PARAMETER;
    *surf_h = windows[win_h - 1].surf;
    return MI_OK;
}

MI_RESULT MI_OSD_WindowFlipSurface(MI_HANDLE win_h, const MI_OSD_Rect_t *rect)
{
    (void)rect;
    return MI_OSD_WindowFlipByExternSurface(win_h, last_surface);
}

MI_RESULT MI_OSD_WindowFlipByExternQueue(MI_HANDLE win_h,
                                        const MI_OSD_FlipQueueInfo_t *queue)
{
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

    copy_h = s->height < rect.u32Height ? s->height : rect.u32Height;
    copy_w = s->width < rect.u32Width ? s->width : rect.u32Width;
    for (y = 0; y < copy_h; y++) {
        MI_U32 dy = rect.u32Y + y;
        MI_U32 width = copy_w;

        if (dy >= fb_height)
            break;
        if (rect.u32X + width > fb_width)
            width = fb_width - rect.u32X;
        memcpy(fb_mem + dy * fb_pitch + rect.u32X * 4,
               s->mem + y * s->pitch, width * 4);
    }
    fprintf(stderr, "SOFTOSD: present %s surface %d rect %u,%u %ux%u\n",
            why, surf_h, rect.u32X, rect.u32Y, rect.u32Width, rect.u32Height);
    return MI_OK;
}

MI_RESULT MI_OSD_WindowFlipByExternSurface(MI_HANDLE win_h, MI_HANDLE surf_h)
{
    struct window *w;

    if (win_h <= 0 || win_h > MAX_WINDOWS || !windows[win_h - 1].used)
        return MI_ERR_INVALID_HANDLE;
    w = &windows[win_h - 1];
    if (!surface_get(surf_h))
        surf_h = w->surf;
    return present(surf_h, w->rect, "flip");
}

MI_RESULT MI_OSD_LayerApplyConfig(MI_HANDLE layer_h)
{
    MI_OSD_Rect_t rect = { 0, 0, 1920, 1080 };
    int i;

    for (i = 0; i < MAX_WINDOWS; i++) {
        if (windows[i].used && windows[i].layer == layer_h) {
            rect = windows[i].rect;
            break;
        }
    }
    return present(last_surface, rect, "apply");
}

MI_RESULT MI_OSD_LayerCreate(const MI_OSD_LayerInfo_t *info, MI_HANDLE *handle)
{
    int i;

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
    fprintf(stderr, "SOFTOSD: LayerCreate id %d %ux%u -> %d\n",
            layers[i].id, layers[i].width, layers[i].height, *handle);
    return MI_OK;
}

MI_RESULT MI_OSD_GetLayerHandle(const MI_OSD_GetLayerHandleParams_t *params,
                                MI_HANDLE *handle)
{
    int i;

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
    if (h <= 0 || h > MAX_LAYERS || !layers[h - 1].used || !size)
        return MI_ERR_INVALID_HANDLE;
    layers[h - 1].width = size->u32LayerWidth;
    layers[h - 1].height = size->u32LayerHeight;
    return MI_OK;
}

MI_RESULT MI_OSD_GetDefaultBlitOpt(MI_OSD_BlitOpt_t *opt)
{
    if (opt)
        memset(opt, 0, sizeof(*opt));
    return MI_OK;
}

MI_RESULT MI_OSD_BeginDraw(void) { return MI_OK; }
MI_RESULT MI_OSD_EndDraw(void) { return MI_OK; }
MI_RESULT MI_OSD_WaitRenderDone(const MI_OSD_RenderJob_t *job)
{
    (void)job;
    return MI_OK;
}
MI_RESULT MI_OSD_DisableBootLogo(void) { return MI_OK; }
MI_RESULT MI_OSD_SetDebugLevel(MI_DBG_LEVEL level)
{
    (void)level;
    return MI_OK;
}
