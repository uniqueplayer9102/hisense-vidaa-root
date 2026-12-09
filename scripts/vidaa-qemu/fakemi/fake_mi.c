/* MI/ioctl shims for VIDAA emulation via LD_PRELOAD.
 *
 * Also provides an optional fatal-signal logger: VIDAA's launchers redirect
 * the UI's stderr to /dev/null, so a crash prints nothing useful. With
 * VIDAA_CRASH_LOG=1 every process that preloads this library logs the
 * faulting signal, code, address, PC/LR/SP and its own memory map to
 * /dev/kmsg (i.e. the serial console), which is enough to resolve the crash
 * site with arm-linux-gnueabihf-addr2line against a module base from the map.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <ucontext.h>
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
    /* The per-ioctl trace is very noisy; VIDAA_LOG_IOCTL=0 silences it. */
    {
        const char *v = getenv("VIDAA_LOG_IOCTL");

        if (!v || *v != '0') {
            fprintf(stderr,
                    "FAKEIOCTL fd=%d req=0x%08lx arg=%p ret=%ld errno=%d\n",
                    fd, request, arg, ret, ret < 0 ? errno : 0);
        }
    }
    return (int)ret;
}

/* ---------------------------------------------------------------- crash log
 *
 * Only async-signal-safe calls (open/read/write/raise/signal) are used in the
 * handler, so the log survives a corrupted heap.
 */

static int crash_fd = -1;

static void cputs(const char *s)
{
    if (crash_fd >= 0)
        (void)write(crash_fd, s, strlen(s));
}

static void chex(unsigned long v)
{
    static const char digits[] = "0123456789abcdef";
    char out[11];
    int i;

    out[0] = '0';
    out[1] = 'x';
    for (i = 0; i < 8; i++)
        out[2 + i] = digits[(v >> ((7 - i) * 4)) & 0xf];
    if (crash_fd >= 0)
        (void)write(crash_fd, out, 10); /* "0x" + eight digits */
}

static void cdec(long v)
{
    char out[24];
    unsigned long u;
    int i = sizeof(out);

    if (v < 0) {
        cputs("-");
        u = (unsigned long)(-(v + 1)) + 1;
    } else {
        u = (unsigned long)v;
    }
    do {
        out[--i] = (char)('0' + (u % 10));
        u /= 10;
    } while (u && i > 0);
    if (crash_fd >= 0)
        (void)write(crash_fd, out + i, sizeof(out) - i);
}

static void dump_maps(void)
{
    int fd = open("/proc/self/maps", O_RDONLY | O_CLOEXEC);
    char buf[2048];
    ssize_t n;

    if (fd < 0)
        return;
    while ((n = read(fd, buf, sizeof(buf))) > 0) {
        if (crash_fd >= 0)
            (void)write(crash_fd, buf, (size_t)n);
    }
    close(fd);
}

static void crash_handler(int sig, siginfo_t *si, void *ctx)
{
    ucontext_t *uc = (ucontext_t *)ctx;
    unsigned long pc = 0, lr = 0, sp = 0;

    (void)uc;

#if defined(__arm__)
    if (uc) {
        pc = (unsigned long)uc->uc_mcontext.arm_pc;
        lr = (unsigned long)uc->uc_mcontext.arm_lr;
        sp = (unsigned long)uc->uc_mcontext.arm_sp;
    }
#elif defined(__i386__)
    if (uc) {
        pc = (unsigned long)uc->uc_mcontext.gregs[REG_EIP];
        sp = (unsigned long)uc->uc_mcontext.gregs[REG_ESP];
    }
#endif

    cputs("VIDAA_CRASH pid=");
    cdec((long)getpid());
    cputs(" sig=");
    cdec(sig);
    cputs(" code=");
    cdec(si ? (long)si->si_code : 0);
    cputs(" addr=");
    chex((unsigned long)(si ? (unsigned long)(uintptr_t)si->si_addr : 0));
    cputs(" pc=");
    chex(pc);
    cputs(" lr=");
    chex(lr);
    cputs(" sp=");
    chex(sp);
    cputs("\nVIDAA_MAPS_BEGIN\n");
    dump_maps();
    cputs("VIDAA_MAPS_END\n");

    /* Re-deliver with the default action so the process still dies. */
    (void)signal(sig, SIG_DFL);
    (void)raise(sig);
    _exit(127);
}

__attribute__((constructor))
static void crash_log_init(void)
{
    const char *enable = getenv("VIDAA_CRASH_LOG");
    struct sigaction sa;
    static const int fatal[] = { SIGSEGV, SIGBUS, SIGABRT, SIGILL,
                                 SIGFPE, SIGSYS };

    if (!enable || (*enable != '1' && *enable != 'y'))
        return;
    crash_fd = open("/dev/kmsg", O_WRONLY | O_CLOEXEC);
    if (crash_fd < 0)
        crash_fd = STDERR_FILENO;

    memset(&sa, 0, sizeof(sa));
    sa.sa_sigaction = crash_handler;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigemptyset(&sa.sa_mask);
    {
        size_t i;

        for (i = 0; i < sizeof(fatal) / sizeof(fatal[0]); i++)
            (void)sigaction(fatal[i], &sa, NULL);
    }
    cputs("VIDAA_CRASH_LOG armed\n");
}
