obj-m += m7332_fb.o

# put_user() expands to isb on ARMv7; force that ISA explicitly.
ccflags-y += -march=armv7-a

# Build against a prepared MStar 4.19 source tree whose UTS_RELEASE is set to
# the stock kernel's 4.19.79+. CONFIG_MODVERSIONS is disabled, so no
# Module.symvers entries are required.
KDIR ?= /root/mitv-kernel/kernel
CROSS ?= arm-linux-gnueabihf-

all:
	$(MAKE) ARCH=arm CROSS_COMPILE=$(CROSS) -C $(KDIR) M="$(CURDIR)" modules

clean:
	$(MAKE) ARCH=arm CROSS_COMPILE=$(CROSS) -C $(KDIR) M="$(CURDIR)" clean
