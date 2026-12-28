# SPDX-License-Identifier: GPL-2.0-only
# wakeguard - out-of-tree kernel module build
#
# Generic build (any Linux 5.4+ kernel, PM-only layers, e.g. on a host with
# matching kernel headers):
#   make KDIR=/lib/modules/$(shell uname -r)/build
#
# Qualcomm / DroidVM host build (adds the kgsl GPU-hold layer), cross-compiled
# against the device's kernel tree:
#   make WAKEGUARD_KGSL=1 \
#        KDIR=/path/to/android-kernel \
#        ARCH=arm64 \
#        CROSS_COMPILE=aarch64-linux-android- \
#        LLVM=1

ifdef WAKEGUARD_KGSL
ccflags-y += -DWAKEGUARD_KGSL
endif

obj-m += wakeguard.o

KVER ?= $(shell uname -r)
KDIR ?= /lib/modules/$(KVER)/build

all:
	$(MAKE) -C "$(KDIR)" M="$(CURDIR)" modules

modules_install:
	$(MAKE) -C "$(KDIR)" M="$(CURDIR)" modules_install

clean:
	$(MAKE) -C "$(KDIR)" M="$(CURDIR)" clean

.PHONY: all clean modules_install
