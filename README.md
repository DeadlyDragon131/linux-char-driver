# Linux Character Device Driver

A Linux kernel module implementing a character device driver with interrupt-driven I/O, tested on **Linux kernel 6.x** in a QEMU sandbox.

## What's implemented

### `char_driver.c`
- Dynamic major number allocation via `alloc_chrdev_region`
- Custom `read`/`write` file operations using `copy_to_user` / `copy_from_user`
- `/proc/vansh_driver` interface for real-time driver diagnostics (`proc_ops`, kernel 5.6+)
- Auto device node creation under `/dev/vansh_dev`

### `interrupt_waitqueue.c`
- Simulated IRQ using `timer_list` (fires every 2 seconds — no hardware needed)
- `wait_event_interruptible` blocks `read()` until the IRQ fires
- `wake_up_interruptible` called from timer context to unblock readers
- Atomic `event_flag` for safe IRQ↔process context communication

### `test_driver.c`
- Userspace program that exercises both drivers end-to-end

---

## Environment

| Item | Value |
|---|---|
| Kernel | Linux 6.x (QEMU) |
| Architecture | x86_64 |
| Compiler | GCC |
| Build system | Kbuild (in-tree module build) |

---

## Build and run

```bash
# 1. Build kernel modules
make

# 2. Load modules
sudo insmod char_driver.ko
sudo insmod interrupt_waitqueue.ko

# 3. Verify they loaded
dmesg | tail -10

# 4. Build and run userspace test
make test
sudo ./test_driver

# 5. Check /proc interface
cat /proc/vansh_driver

# 6. Unload
make unload
dmesg | tail -10
```

---

## Expected dmesg output

```
vansh_cdev: allocated major=240 minor=0
vansh_cdev: driver loaded — /dev/vansh_dev and /proc/vansh_driver ready
vansh_irq: loaded — /dev/vansh_irq ready, simulated IRQ every 2000ms
vansh_cdev: device opened (total opens: 1)
vansh_cdev: wrote 21 bytes: "Hello from userspace!"
vansh_cdev: read 21 bytes
vansh_cdev: device closed
vansh_irq: device opened — read() will block until next IRQ
vansh_irq: read() called — blocking until IRQ fires...
vansh_irq: [IRQ #1] simulated interrupt fired — waking readers
vansh_irq: read() unblocked — returned IRQ count to userspace
vansh_irq: device closed
vansh_cdev: driver unloaded
vansh_irq: unloaded
```

## Expected /proc output

```
Driver     : vansh_cdev
Major      : 240
Minor      : 0
Opens      : 1
Writes     : 1
Reads      : 1
Buf length : 21 bytes
Buf content: "Hello from userspace!"
```

---

## Key concepts

**Why `copy_to_user` and not `memcpy`?**
Userspace pointers are virtual addresses in a different page table. The page may not be mapped or may be swapped out. `copy_to_user` validates the address, handles page faults, and returns the number of bytes not copied (0 = success).

**Why `wait_event_interruptible` over `wait_event`?**
The interruptible variant can be woken by a Unix signal (e.g. Ctrl+C), returning `-ERESTARTSYS`. The non-interruptible version only wakes on `wake_up` — the process cannot be killed while waiting, which is dangerous for userspace-facing drivers.

**Why a kernel timer to simulate the IRQ?**
Real GPIO interrupts require physical hardware. A `timer_list` fires from the same softirq context as a hardware IRQ and has the same constraints (no sleeping), making it a valid stand-in for QEMU-based testing.

**What happens if `rmmod` is called while the device is open?**
`rmmod` fails with `Resource busy`. The kernel reference-counts open file descriptors; `module_exit` only runs when the count reaches zero.
