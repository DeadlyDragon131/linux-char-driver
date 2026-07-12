/*
 * char_driver.c — Linux Character Device Driver
 *
 * Implements a character device with:
 *   - Dynamic major number allocation
 *   - Custom read/write file operations
 *   - Kernel-userspace data transfer via copy_to/from_user
 *   - /proc interface for real-time driver diagnostics
 *
 * Tested on Linux kernel 6.x (QEMU sandbox)
 * Author: Vansh Arora
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/fs.h>
#include <linux/cdev.h>
#include <linux/uaccess.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/string.h>

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Vansh Arora");
MODULE_DESCRIPTION("Linux Character Device Driver with /proc interface");
MODULE_VERSION("1.0");

#define DRIVER_NAME     "vansh_cdev"
#define DEVICE_NAME     "vansh_dev"
#define PROC_ENTRY      "vansh_driver"
#define BUFFER_SIZE     256
#define MINOR_BASE      0
#define MINOR_COUNT     1

/* ── Global state ─────────────────────────────────────────── */
static dev_t        dev_num;
static struct cdev  my_cdev;
static struct class *my_class;
static char         kernel_buffer[BUFFER_SIZE];
static size_t       buffer_len = 0;
static int          open_count = 0;
static int          write_count = 0;
static int          read_count  = 0;

/* ── file_operations callbacks ────────────────────────────── */

static int my_open(struct inode *inode, struct file *filp)
{
    open_count++;
    pr_info("%s: device opened (total opens: %d)\n", DRIVER_NAME, open_count);
    return 0;
}

static int my_release(struct inode *inode, struct file *filp)
{
    pr_info("%s: device closed\n", DRIVER_NAME);
    return 0;
}

/*
 * my_read — copy kernel_buffer to userspace
 *
 * copy_to_user is mandatory: userspace pointers cannot be
 * dereferenced directly from kernel context — the virtual
 * address belongs to a different page table and the page
 * may not even be mapped.
 */
static ssize_t my_read(struct file *filp, char __user *user_buf,
                        size_t count, loff_t *ppos)
{
    size_t to_copy;

    if (*ppos >= buffer_len)
        return 0;  /* EOF */

    to_copy = min(count, buffer_len - (size_t)*ppos);

    if (copy_to_user(user_buf, kernel_buffer + *ppos, to_copy)) {
        pr_err("%s: copy_to_user failed\n", DRIVER_NAME);
        return -EFAULT;
    }

    *ppos += to_copy;
    read_count++;
    pr_info("%s: read %zu bytes\n", DRIVER_NAME, to_copy);
    return to_copy;
}

/*
 * my_write — copy userspace data into kernel_buffer
 */
static ssize_t my_write(struct file *filp, const char __user *user_buf,
                          size_t count, loff_t *ppos)
{
    size_t to_copy = min(count, (size_t)(BUFFER_SIZE - 1));

    memset(kernel_buffer, 0, BUFFER_SIZE);

    if (copy_from_user(kernel_buffer, user_buf, to_copy)) {
        pr_err("%s: copy_from_user failed\n", DRIVER_NAME);
        return -EFAULT;
    }

    buffer_len = to_copy;
    kernel_buffer[buffer_len] = '\0';
    write_count++;
    pr_info("%s: wrote %zu bytes: \"%s\"\n", DRIVER_NAME, to_copy, kernel_buffer);
    return to_copy;
}

static const struct file_operations fops = {
    .owner   = THIS_MODULE,
    .open    = my_open,
    .release = my_release,
    .read    = my_read,
    .write   = my_write,
};

/* ── /proc interface ──────────────────────────────────────── */

/*
 * Expose live driver diagnostics via /proc/vansh_driver
 * Read with: cat /proc/vansh_driver
 *
 * proc_ops replaces file_operations for /proc entries in kernel 5.6+
 */
static int proc_show(struct seq_file *m, void *v)
{
    seq_printf(m, "Driver     : %s\n", DRIVER_NAME);
    seq_printf(m, "Major      : %d\n", MAJOR(dev_num));
    seq_printf(m, "Minor      : %d\n", MINOR(dev_num));
    seq_printf(m, "Opens      : %d\n", open_count);
    seq_printf(m, "Writes     : %d\n", write_count);
    seq_printf(m, "Reads      : %d\n", read_count);
    seq_printf(m, "Buf length : %zu bytes\n", buffer_len);
    seq_printf(m, "Buf content: \"%s\"\n",
               buffer_len ? kernel_buffer : "<empty>");
    return 0;
}

static int proc_open(struct inode *inode, struct file *filp)
{
    return single_open(filp, proc_show, NULL);
}

static const struct proc_ops proc_fops = {
    .proc_open    = proc_open,
    .proc_read    = seq_read,
    .proc_lseek   = seq_lseek,
    .proc_release = single_release,
};

/* ── Module init / exit ───────────────────────────────────── */

static int __init char_driver_init(void)
{
    int ret;

    /* 1. Dynamically allocate major + minor numbers */
    ret = alloc_chrdev_region(&dev_num, MINOR_BASE, MINOR_COUNT, DRIVER_NAME);
    if (ret < 0) {
        pr_err("%s: alloc_chrdev_region failed (%d)\n", DRIVER_NAME, ret);
        return ret;
    }
    pr_info("%s: allocated major=%d minor=%d\n",
            DRIVER_NAME, MAJOR(dev_num), MINOR(dev_num));

    /* 2. Init cdev and link to file_operations */
    cdev_init(&my_cdev, &fops);
    my_cdev.owner = THIS_MODULE;

    ret = cdev_add(&my_cdev, dev_num, MINOR_COUNT);
    if (ret < 0) {
        pr_err("%s: cdev_add failed (%d)\n", DRIVER_NAME, ret);
        goto err_cdev;
    }

    /* 3. Create device class + device node under /dev */
    my_class = class_create(DRIVER_NAME);
    if (IS_ERR(my_class)) {
        ret = PTR_ERR(my_class);
        pr_err("%s: class_create failed (%d)\n", DRIVER_NAME, ret);
        goto err_class;
    }

    if (IS_ERR(device_create(my_class, NULL, dev_num, NULL, DEVICE_NAME))) {
        pr_err("%s: device_create failed\n", DRIVER_NAME);
        ret = -ENOMEM;
        goto err_device;
    }

    /* 4. Create /proc entry */
    if (!proc_create(PROC_ENTRY, 0444, NULL, &proc_fops)) {
        pr_err("%s: proc_create failed\n", DRIVER_NAME);
        ret = -ENOMEM;
        goto err_proc;
    }

    pr_info("%s: driver loaded — /dev/%s and /proc/%s ready\n",
            DRIVER_NAME, DEVICE_NAME, PROC_ENTRY);
    return 0;

err_proc:
    device_destroy(my_class, dev_num);
err_device:
    class_destroy(my_class);
err_class:
    cdev_del(&my_cdev);
err_cdev:
    unregister_chrdev_region(dev_num, MINOR_COUNT);
    return ret;
}

static void __exit char_driver_exit(void)
{
    remove_proc_entry(PROC_ENTRY, NULL);
    device_destroy(my_class, dev_num);
    class_destroy(my_class);
    cdev_del(&my_cdev);
    unregister_chrdev_region(dev_num, MINOR_COUNT);
    pr_info("%s: driver unloaded\n", DRIVER_NAME);
}

module_init(char_driver_init);
module_exit(char_driver_exit);
