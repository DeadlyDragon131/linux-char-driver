obj-m += char_driver.o
obj-m += interrupt_waitqueue.o

KDIR := /lib/modules/$(shell uname -r)/build
PWD  := $(shell pwd)

all:
	make -C $(KDIR) M=$(PWD) modules

clean:
	make -C $(KDIR) M=$(PWD) clean

# Build userspace test program
test:
	gcc -Wall -o test_driver test_driver.c
	@echo "Built test_driver — run with: sudo ./test_driver"

# Full load + test sequence
run: all test
	sudo insmod char_driver.ko
	sudo insmod interrupt_waitqueue.ko
	@echo "Modules loaded. Check: dmesg | tail -20"
	@echo "Run: sudo ./test_driver"

# Unload both modules
unload:
	sudo rmmod interrupt_waitqueue || true
	sudo rmmod char_driver || true
	@echo "Modules unloaded. Check: dmesg | tail -10"

.PHONY: all clean test run unload
