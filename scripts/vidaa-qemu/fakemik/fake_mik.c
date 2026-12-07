// Experimental stub for the MStar MI kernel interface.
// Provides /dev/mik/sys without the real MStar hardware so the VIDAA DirectFB
// stack can get past MI_SYS_Init(). Logs all ioctl commands for analysis.
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/fs.h>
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
    pr_info("fake_mik: ioctl cmd=0x%08x arg=0x%08lx\n", cmd, arg);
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
