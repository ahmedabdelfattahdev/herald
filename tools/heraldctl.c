// SPDX-License-Identifier: GPL-2.0
/* heraldctl: create / destroy / pub / sub / stat / watch / top */
#include <stdio.h>
#include <uapi/herald.h>

static int usage(void)
{
	fprintf(stderr,
		"usage: heraldctl <cmd> [args]\n"
		"  create <topic>    destroy <topic>\n"
		"  pub <topic> <msg> sub <topic>\n"
		"  stat              watch <pid>\n"
		"  top\n");
	return 2;
}

int main(int argc, char **argv)
{
	if (argc < 2)
		return usage();

	/* TODO: dispatch on argv[1] */
	fprintf(stderr, "heraldctl: '%s' not implemented\n", argv[1]);
	return 1;
}
