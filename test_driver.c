/*
 * test_driver.c — Userspace test for char_driver and interrupt_waitqueue
 *
 * Tests:
 *   1. Write a string to /dev/vansh_dev and read it back
 *   2. Check /proc/vansh_driver for live diagnostics
 *   3. Block on /dev/vansh_irq and wait for a simulated IRQ
 *
 * Build: gcc -o test_driver test_driver.c
 * Run:   sudo ./test_driver
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>

#define CHAR_DEV    "/dev/vansh_dev"
#define IRQ_DEV     "/dev/vansh_irq"
#define PROC_ENTRY  "/proc/vansh_driver"
#define BUF_SIZE    256

static void test_char_device(void)
{
    int fd;
    char write_buf[] = "Hello from userspace!";
    char read_buf[BUF_SIZE] = {0};
    ssize_t n;

    printf("\n=== Test 1: Character Device read/write ===\n");

    fd = open(CHAR_DEV, O_RDWR);
    if (fd < 0) {
        perror("open " CHAR_DEV);
        return;
    }

    /* Write to kernel buffer via copy_from_user */
    n = write(fd, write_buf, strlen(write_buf));
    if (n < 0) {
        perror("write");
        close(fd);
        return;
    }
    printf("[WRITE] Sent %zd bytes: \"%s\"\n", n, write_buf);

    /* Seek back to start */
    lseek(fd, 0, SEEK_SET);

    /* Read back via copy_to_user */
    n = read(fd, read_buf, BUF_SIZE - 1);
    if (n < 0) {
        perror("read");
        close(fd);
        return;
    }
    printf("[READ]  Got  %zd bytes: \"%s\"\n", n, read_buf);

    if (strcmp(write_buf, read_buf) == 0)
        printf("[PASS]  Data matches — kernel<->userspace transfer verified\n");
    else
        printf("[FAIL]  Data mismatch!\n");

    close(fd);
}

static void test_proc_interface(void)
{
    FILE *f;
    char line[BUF_SIZE];

    printf("\n=== Test 2: /proc diagnostics ===\n");

    f = fopen(PROC_ENTRY, "r");
    if (!f) {
        perror("fopen " PROC_ENTRY);
        return;
    }

    printf("[PROC]  Contents of /proc/vansh_driver:\n");
    while (fgets(line, sizeof(line), f))
        printf("        %s", line);

    fclose(f);
}

static void test_irq_waitqueue(void)
{
    int fd;
    char buf[BUF_SIZE] = {0};
    ssize_t n;

    printf("\n=== Test 3: Blocking read — wait for simulated IRQ ===\n");
    printf("[IRQ]   Opening /dev/vansh_irq — blocking until IRQ fires (up to 2s)...\n");

    fd = open(IRQ_DEV, O_RDONLY);
    if (fd < 0) {
        perror("open " IRQ_DEV);
        return;
    }

    /* This blocks until the kernel timer fires wake_up_interruptible */
    n = read(fd, buf, BUF_SIZE - 1);
    if (n < 0) {
        perror("read on IRQ device");
        close(fd);
        return;
    }

    buf[n] = '\0';
    printf("[IRQ]   Unblocked! Kernel sent: \"%s\"\n", buf);
    printf("[PASS]  wait_event_interruptible + wake_up verified\n");

    close(fd);
}

int main(void)
{
    printf("Linux Character Device Driver — Userspace Test\n");
    printf("===============================================\n");

    test_char_device();
    test_proc_interface();
    test_irq_waitqueue();

    printf("\n[DONE] All tests complete. Check dmesg for kernel-side logs.\n");
    printf("       Run: dmesg | tail -30\n");
    return 0;
}
