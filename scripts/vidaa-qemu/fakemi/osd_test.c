/* Direct MI OSD regression: independent of DirectFB/UI startup failures. */
#include <stdio.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/syscall.h>
#include <sys/mman.h>
#include <linux/fb.h>
#include "mi_common.h"
#include "mi_osd.h"

#define CHECK(call) do { if ((call) != MI_OK) { \
    fprintf(stderr, "OSDTEST: FAIL %s\n", #call); return 1; } } while (0)
#define PIXEL(x,y) (*(MI_U32 *)(fb + (y) * fix.line_length + (x) * 4))
#define EXPECT(x,y,p) do { if (PIXEL(x,y) != (p)) { \
    fprintf(stderr, "OSDTEST: pixel FAIL %u,%u = %08x expected %08x\n", \
        (unsigned)(x), (unsigned)(y), PIXEL(x,y), (unsigned)(p)); return 1; } } while (0)

extern MI_RESULT MI_OSD_SurfaceFlush(MI_HANDLE h);

int main(void)
{
    struct fb_fix_screeninfo fix;
    struct fb_var_screeninfo var;
    MI_OSD_SurfaceInfo_t info = {0};
    MI_OSD_RectAttr_t fill = {0};
    MI_OSD_LineAttr_t line = {0};
    MI_OSD_OvalAttr_t oval = {0};
    MI_OSD_LayerInfo_t layer_info = {0};
    MI_OSD_WindowInfo_t window_info = {0};
    MI_OSD_RenderJob_t job = {0};
    MI_OSD_RgbColor_t black = {0};
    MI_HANDLE primary, src, dst, layer, window;
    MI_OSD_Rect_t rect = {0, 0, 32, 32};
    MI_U8 *fb;
    int fd = open("/dev/fb0", O_RDWR);

    if (fd < 0 || syscall(SYS_ioctl, fd, FBIOGET_FSCREENINFO, &fix) < 0 ||
        syscall(SYS_ioctl, fd, FBIOGET_VSCREENINFO, &var) < 0)
        return 1;
    fb = mmap(NULL, fix.smem_len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (fb == MAP_FAILED) return 1;
    CHECK(MI_OSD_Init(NULL));
    info.u32Width = var.xres;
    info.u32Height = var.yres;
    info.u32Pitch = fix.line_length;
    info.eColorFormat = E_MI_OSD_COLOR_FORMAT_ARGB8888;
    info.eMemoryType = E_MI_OSD_MEMORY_PHY_OS;
    info.phyAddr = fix.smem_start;
    CHECK(MI_OSD_SurfaceCreate(&info, &primary));
    CHECK(MI_OSD_SurfaceClear(primary, &black, &job));
    fill.stDstRect = (MI_OSD_Rect_t){24, 32, 48, 48};
    fill.stStartColor.u8Alpha = 255;
    fill.stStartColor.u8Red = 255;
    CHECK(MI_OSD_FillRect(primary, &fill, NULL, &job));
    EXPECT(24,32,0xffff0000);
    EXPECT(23,32,0);

    /* Offscreen creation/drawing must not corrupt the primary plane. */
    info.u32Width = info.u32Height = 32;
    info.u32Pitch = 128;
    info.eMemoryType = E_MI_OSD_MEMORY_OS;
    info.phyAddr = 0;
    CHECK(MI_OSD_SurfaceCreate(&info, &src));
    CHECK(MI_OSD_SurfaceCreate(&info, &dst));
    fill.stDstRect = rect;
    fill.stStartColor.u8Red = 0;
    fill.stStartColor.u8Green = 255;
    CHECK(MI_OSD_FillRect(src, &fill, NULL, &job));
    EXPECT(0,0,0);
    CHECK(MI_OSD_Bitblit(src, &rect, dst, &rect, NULL, &job));
    EXPECT(0,0,0);

    layer_info.eLayerId = E_MI_OSD_LAYER_0;
    CHECK(MI_OSD_LayerCreate(&layer_info, &layer));
    window_info.hLayer = layer;
    window_info.stRect = (MI_OSD_Rect_t){128, 64, 32, 32};
    window_info.u32SurfaceWidth = window_info.u32SurfaceHeight = 32;
    window_info.eColorFormat = E_MI_OSD_COLOR_FORMAT_ARGB8888;
    CHECK(MI_OSD_WindowCreate(&window_info, &window));
    CHECK(MI_OSD_WindowFlipByExternSurface(window, dst));
    EXPECT(128,64,0xff00ff00);
    line.stColor.u8Alpha = line.stColor.u8Blue = 255;
    line.u32LineWidth = 1;
    line.u32X1 = line.u32Y1 = 2;
    line.u32X2 = line.u32Y2 = 20;
    CHECK(MI_OSD_DrawLine(dst, &line, &job));
    EXPECT(130,66,0xff0000ff);
    oval.stColor.u8Alpha = oval.stColor.u8Red = oval.stColor.u8Blue = 255;
    oval.stDstRect = (MI_OSD_Rect_t){4, 4, 12, 12};
    CHECK(MI_OSD_DrawOval(dst, &oval, NULL, &job));
    EXPECT(138,74,0xffff00ff);
    EXPECT(132,68,0xff0000ff);
    CHECK(MI_OSD_SurfaceFlush(dst));
    CHECK(MI_OSD_LayerApplyConfig(layer));
    /* FlipSurface must use this window's surface, not the last allocation. */
    CHECK(MI_OSD_SurfaceCreate(&info, &src));
    CHECK(MI_OSD_WindowFlipSurface(window, NULL));
    EXPECT(138,74,0xffff00ff);
    CHECK(MI_OSD_WaitRenderDone(&job));
    fprintf(stderr, "OSDTEST: PASS alias/fill/offscreen/blit/flip/line/oval/flush/apply\n");
    sleep(3);
    return 0;
}
