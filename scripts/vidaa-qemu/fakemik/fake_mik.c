// Experimental stub for the MStar MI kernel interface.
// Provides /dev/mik/* without the real MStar hardware so the VIDAA DirectFB
// stack can get past MI_SYS_Init(). Logs all ioctl commands for analysis.
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/fs.h>
#include <linux/sched.h>
#include <linux/uaccess.h>

static int major;

static int fake_mik_open(struct inode *inode, struct file *file)
{
    pr_info("fake_mik: open minor=%u\n", iminor(inode));
    return 0;
}

static int fake_mik_release(struct inode *inode, struct file *file)
{
    return 0;
}

static long fake_mik_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
    unsigned int n = _IOC_SIZE(cmd);
    unsigned char buf[64];

    pr_info("fake_mik: ioctl cmd=0x%08x arg=0x%08lx comm=%s pid=%d size=%u\n",
            cmd, arg, current->comm, task_pid_nr(current), n);

    if (cmd == 0xc0081204 || cmd == 0xc0081206) {
        /* MI_DISP OpenController/GetController: hand out a handle. */
        unsigned int h[2] = { 1, 0 };
        if (arg && !copy_to_user((void __user *)arg, h, sizeof(h)))
            return 0;
        return -EFAULT;
    }
    if (arg && n && n <= sizeof(buf) && (_IOC_DIR(cmd) & _IOC_READ) &&
        !copy_from_user(buf, (void __user *)arg, n)) {
        if (cmd == 0xc0285005)
            pr_info("fake_mik: 0xc0285005 in: %*ph\n", n, buf);
        memset(buf, 0, n);
        if (!copy_to_user((void __user *)arg, buf, n))
            pr_info("fake_mik: zero-filled 0x%08x out\n", cmd);
    }
    return 0;
}

static ssize_t fake_mik_read(struct file *file, char __user *buf,
                             size_t count, loff_t *pos)
{
    pr_info("fake_mik: read count=%zu\n", count);
    return 0;
}

static ssize_t fake_mik_write(struct file *file, const char __user *buf,
                              size_t count, loff_t *pos)
{
    pr_info("fake_mik: write count=%zu\n", count);
    return count;
}

static const struct file_operations fake_mik_fops = {
    .owner          = THIS_MODULE,
    .open           = fake_mik_open,
    .release        = fake_mik_release,
    .unlocked_ioctl = fake_mik_ioctl,
    .compat_ioctl   = fake_mik_ioctl,
    .read           = fake_mik_read,
    .write          = fake_mik_write,
};

static int __init fake_mik_init(void)
{
    major = register_chrdev(0, "mik", &fake_mik_fops);
    if (major < 0)
        return major;
    pr_info("fake_mik: registered major %d\n", major);
    return 0;
}

static void __exit fake_mik_exit(void)
{
    unregister_chrdev(major, "mik");
}

module_init(fake_mik_init);
module_exit(fake_mik_exit);
MODULE_LICENSE("GPL");
MODULE_AUTHOR("vidaa-emulator");
MODULE_DESCRIPTION("Stub MI kernel char device for VIDAA emulation");
