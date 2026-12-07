/* Minimal DirectFB test: fills the screen with colour bars and flips.
 * Cross-compiled against the vendor DirectFB headers and run inside the
 * emulated VIDAA userspace to prove the graphics path reaches /dev/fb0.
 *
 * Built with -nostartfiles -Wl,-e,main so it does not reference the newer
 * __libc_start_main that the TV's glibc does not provide; main therefore
 * never returns and exits with _exit().
 */
#include <directfb.h>
#include <unistd.h>

#define EXIT(code) _exit(code)

static IDirectFB *dfb;
static IDirectFBSurface *screen;

int main(void)
{
    DFBSurfaceDescription desc;
    DFBResult ret;
    int i;

    ret = DirectFBInit(NULL, NULL);
    if (ret) {
        EXIT(1);
    }

    ret = DirectFBCreate(&dfb);
    if (ret) {
        EXIT(2);
    }

    /* Exclusive/fullscreen mode makes the primary surface the real layer
     * framebuffer instead of a window that needs an MMA/IOMMU allocation. */
    ret = dfb->SetCooperativeLevel(dfb, DFSCL_EXCLUSIVE);
    if (ret) {
        EXIT(4);
    }

    desc.flags = DSDESC_CAPS;
    desc.caps = DSCAPS_PRIMARY;
    ret = dfb->CreateSurface(dfb, &desc, &screen);
    if (ret) {
        EXIT(3);
    }

    for (i = 0; i < 8; i++) {
        ret = screen->SetColor(screen, i & 1 ? 0xff : 0,
                              i & 2 ? 0xff : 0, i & 4 ? 0xff : 0, 0xff);
        fprintf(stderr, "dfbtest: SetColor(%d) = %s\n", i, DirectResultString(ret));
        ret = screen->FillRectangle(screen, i * 240, 0, 240, 1080);
        fprintf(stderr, "dfbtest: FillRectangle(%d) = %s\n", i, DirectResultString(ret));
        ret = screen->Flip(screen, NULL, DSFLIP_WAITFORSYNC);
        fprintf(stderr, "dfbtest: Flip(%d) = %s\n", i, DirectResultString(ret));
    }

    sleep(3);
    EXIT(0);
}
