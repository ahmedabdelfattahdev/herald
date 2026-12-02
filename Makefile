# SPDX-License-Identifier: GPL-2.0

ifneq ($(KERNELRELEASE),)
# Kbuild part
obj-m := herald.o
herald-y := src/core.o src/topic.o src/queue.o src/sysmon.o src/iface.o
ccflags-y := -I$(src)/include

else
# User-space part
KDIR ?= /lib/modules/$(shell uname -r)/build
CFLAGS ?= -O2 -g -Wall -Wextra
CFLAGS += -Iinclude

all: module tools/heraldctl tests/stress

module:
	$(MAKE) -C $(KDIR) M=$(CURDIR) modules

tools/heraldctl: tools/heraldctl.c include/uapi/herald.h
	$(CC) $(CFLAGS) -o $@ $<

tests/stress: tests/stress.c include/uapi/herald.h
	$(CC) $(CFLAGS) -pthread -o $@ $<

checkpatch:
	$(KDIR)/scripts/checkpatch.pl --strict --no-tree -f src/*.c include/uapi/herald.h

clean:
	$(MAKE) -C $(KDIR) M=$(CURDIR) clean
	rm -f tools/heraldctl tests/stress

.PHONY: all module checkpatch clean
endif
