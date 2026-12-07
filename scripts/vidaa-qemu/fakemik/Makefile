obj-m += fake_mik.o

# copy_to_user() expands to isb on ARMv7; force that ISA explicitly.
ccflags-y += -march=armv7-a

KDIR ?= /root/mitv-kernel/kernel
CROSS ?= arm-linux-gnueabihf-

all:
	$(MAKE) ARCH=arm CROSS_COMPILE=$(CROSS) -C $(KDIR) M="$(CURDIR)" modules

clean:
	$(MAKE) ARCH=arm CROSS_COMPILE=$(CROSS) -C $(KDIR) M="$(CURDIR)" clean
