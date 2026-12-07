/* MI/ioctl shims for VIDAA emulation via LD_PRELOAD. */
#define _GNU_SOURCE
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <sys/syscall.h>
#include <unistd.h>

#define OK0(name) int name(void) { return 0; }
OK0(MI_HWCAPS_Init)
OK0(MI_OSD_DisableBootLogo)
OK0(MI_DISP_DisableBootLogo)

void *MI_DISP_OpenController(void) { return (void *)1; }
void *MI_DISP_GetController(void) { return (void *)1; }
int MI_DISP_CloseController(void *h) { (void)h; return 0; }

int ioctl(int fd, unsigned long request, ...)
{
    va_list ap;
    void *arg;
    long ret;

    va_start(ap, request);
    arg = va_arg(ap, void *);
    va_end(ap);

    ret = syscall(SYS_ioctl, fd, request, arg);
    fprintf(stderr, "FAKEIOCTL fd=%d req=0x%08lx arg=%p ret=%ld errno=%d\n",
            fd, request, arg, ret, ret < 0 ? errno : 0);
    return (int)ret;
}
