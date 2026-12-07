/* Stub MI hardware init/control calls for VIDAA emulation via LD_PRELOAD.
 *
 * The vendor DirectFB build calls MI_SYS_Init()/MI_DISP_*() before it will
 * open /dev/fb0. Those calls need MStar MI hardware that QEMU does not model.
 * Interposing them with no-op successes lets DirectFB proceed to fbdev.
 */
#define OK0(name) int name(void) { return 0; }
OK0(MI_SYS_Init)
OK0(MI_HWCAPS_Init)
OK0(MI_DISP_Init)
OK0(MI_DISPOUT_Init)
OK0(MI_OSD_Init)
OK0(MI_GFX_Init)
OK0(MI_VENC_Init)
OK0(MI_SURFACE_Init)
OK0(MI_OSD_DisableBootLogo)
OK0(MI_DISP_DisableBootLogo)

void *MI_DISP_OpenController(void)
{
    return (void *)1;
}

int MI_DISP_CloseController(void *handle)
{
    (void)handle;
    return 0;
}
