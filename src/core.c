// SPDX-License-Identifier: GPL-2.0
/* herald: init/exit, module params, misc device, file ops. */
#define pr_fmt(fmt) KBUILD_MODNAME ": " fmt

#include <linux/module.h>
#include <uapi/herald.h>

static int __init herald_init(void)
{
	pr_info("loaded\n");
	return 0;
}

static void __exit herald_exit(void)
{
	pr_info("unloaded\n");
}

module_init(herald_init);
module_exit(herald_exit);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("In-kernel publish/subscribe message broker");
