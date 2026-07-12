/*
 * interrupt_waitqueue.c — Interrupt-driven I/O with Wait Queues
 *
 * Demonstrates event-driven I/O without real hardware:
 *   - A kernel timer fires every 2 seconds, simulating an IRQ
 *   - read() on /dev/vansh_irq blocks until the timer fires
 *   - wait_event_interruptible lets the process be killed (Ctrl+C)
 *
 * Tested on Linux kernel 6.x (QEMU sandbox)
 * Author: Vansh Arora
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/fs.h>
#include <linux/cdev.h>
#include <linux/uaccess.h>
#include <linux/wait.h>
#include <linux/timer.h>
#include <linux/jiffies.h>
#include <linux/atomic.h>

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Vansh Arora");
MODULE_DESCRIPTION("Interrupt-driven I/O using wait queues (timer-simulated IRQ)");
MODULE_VERSION("1.0");

#define DRIVER_NAME     "vansh_irq"
#define DEVICE_NAME     "vansh_irq"
#define IRQ_INTERVAL_MS 2000   /* simulated IRQ fires every 2 seconds */

/* ── Global state ─────────────────────────────────────────── */
static dev_t            dev_num;
static struct cdev      irq_cdev;
static struct class    *irq_class;
static struct timer_list sim_timer;

/*
 * Wait queue: the mechanism that lets read() sleep until an event.
 * The IRQ handler (timer callback) calls wake_up_interruptible()
 * to unblock any sleeping readers.
 */
static DECLARE_WAIT_QUEUE_HEAD(irq_waitqueue);

/*
 * event_flag: shared state between the "IRQ handler" and read().
 * Must be atomic to avoid races between timer context and process context.
 */
static atomic_t event_flag = ATOMIC_INIT(0);
static int      irq_count  = 0;

/* ── Timer callback — simulates an IRQ handler ────────────── */

/*
 * In real hardware, this would be triggered by a hardware interrupt.
 * Here we use a kernel timer to simulate the IRQ firing periodically.
 *
 * Rules for interrupt/timer context:
 *   - Cannot sleep (no mutex_lock, no kmalloc with GFP_KERNEL)
 *   - Can call wake_up_interruptible — it is IRQ-safe
 */
static void timer_irq_handler(struct timer_list *t)
{
    irq_count++;
    atomic_set(&event_flag, 1);

    pr_info("%s: [IRQ #%d] simulated interrupt fired — waking readers\n",
            DRIVER_NAME, irq_count);

    /* Wake all processes sleeping on irq_waitqueue */
    wake_up_interruptible(&irq_waitqueue);

    /* Re-arm the timer for the next simulated IRQ */
    mod_timer(&sim_timer, jiffies + msecs_to_jiffies(IRQ_INTERVAL_MS));
}

/* ── file_operations ──────────────────────────────────────── */

static int irq_open(struct inode *inode, struct file *filp)
{
    pr_info("%s: device opened — read() will block until next IRQ\n", DRIVER_NAME);
    return 0;
}

static int irq_release(struct inode *inode, struct file *filp)
{
    pr_info("%s: device closed\n", DRIVER_NAME);
    return 0;
}

/*
 * irq_read — blocks until a simulated interrupt fires
 *
 * wait_event_interruptible suspends the calling process until:
 *   (a) event_flag becomes non-zero (our IRQ fired), OR
 *   (b) a signal is delivered (e.g. Ctrl+C → returns -ERESTARTSYS)
 *
 * Contrast with wait_event (non-interruptible): that version
 * cannot be interrupted by signals — the process is unkillable
 * while waiting, which is dangerous for userspace-facing drivers.
 */
static ssize_t irq_read(struct file *filp, char __user *user_buf,
                          size_t count, loff_t *ppos)
{
    char msg[64];
    size_t msg_len;
    int ret;

    pr_info("%s: read() called — blocking until IRQ fires...\n", DRIVER_NAME);

    /* Sleep until event_flag != 0 or signal received */
    ret = wait_event_interruptible(irq_waitqueue, atomic_read(&event_flag) != 0);
    if (ret) {
        /* Interrupted by signal (e.g. Ctrl+C) */
        pr_info("%s: read() interrupted by signal\n", DRIVER_NAME);
        return -ERESTARTSYS;
    }

    /* Clear the flag — consume the event */
    atomic_set(&event_flag, 0);

    /* Send IRQ count back to userspace */
    msg_len = scnprintf(msg, sizeof(msg), "IRQ #%d received\n", irq_count);
    msg_len = min((size_t)msg_len, count);

    if (copy_to_user(user_buf, msg, msg_len)) {
        pr_err("%s: copy_to_user failed\n", DRIVER_NAME);
        return -EFAULT;
    }

    pr_info("%s: read() unblocked — returned IRQ count to userspace\n", DRIVER_NAME);
    return msg_len;
}

static const struct file_operations irq_fops = {
    .owner   = THIS_MODULE,
    .open    = irq_open,
    .release = irq_release,
    .read    = irq_read,
};

/* ── Module init / exit ───────────────────────────────────── */

static int __init irq_driver_init(void)
{
    int ret;

    ret = alloc_chrdev_region(&dev_num, 0, 1, DRIVER_NAME);
    if (ret < 0) {
        pr_err("%s: alloc_chrdev_region failed\n", DRIVER_NAME);
        return ret;
    }

    cdev_init(&irq_cdev, &irq_fops);
    irq_cdev.owner = THIS_MODULE;

    ret = cdev_add(&irq_cdev, dev_num, 1);
    if (ret < 0) {
        pr_err("%s: cdev_add failed\n", DRIVER_NAME);
        goto err_cdev;
    }

    irq_class = class_create(DRIVER_NAME);
    if (IS_ERR(irq_class)) {
        ret = PTR_ERR(irq_class);
        goto err_class;
    }

    if (IS_ERR(device_create(irq_class, NULL, dev_num, NULL, DEVICE_NAME))) {
        ret = -ENOMEM;
        goto err_device;
    }

    /* Set up and start the simulated IRQ timer */
    timer_setup(&sim_timer, timer_irq_handler, 0);
    mod_timer(&sim_timer, jiffies + msecs_to_jiffies(IRQ_INTERVAL_MS));

    pr_info("%s: loaded — /dev/%s ready, simulated IRQ every %dms\n",
            DRIVER_NAME, DEVICE_NAME, IRQ_INTERVAL_MS);
    return 0;

err_device:
    class_destroy(irq_class);
err_class:
    cdev_del(&irq_cdev);
err_cdev:
    unregister_chrdev_region(dev_num, 1);
    return ret;
}

static void __exit irq_driver_exit(void)
{
    del_timer_sync(&sim_timer);
    device_destroy(irq_class, dev_num);
    class_destroy(irq_class);
    cdev_del(&irq_cdev);
    unregister_chrdev_region(dev_num, 1);
    pr_info("%s: unloaded\n", DRIVER_NAME);
}

module_init(irq_driver_init);
module_exit(irq_driver_exit);
