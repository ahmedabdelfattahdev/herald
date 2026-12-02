// SPDX-License-Identifier: GPL-2.0
/*
 * herald stress test (>= 10 min). See SPEC.md "Tests you must ship":
 * N publishers x M subscribers, random prio/TTL/size (incl. > PAGE_SIZE),
 * random O_NONBLOCK, SIGUSR1 storms, topic destroy/recreate, close mid-read,
 * cat loops on procfs/sysfs/debugfs. Drain, then check conservation.
 */
#include <stdio.h>
#include <uapi/herald.h>

int main(void)
{
	/* TODO */
	fprintf(stderr, "stress: not implemented\n");
	return 1;
}
