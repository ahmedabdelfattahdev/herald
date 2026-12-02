/* SPDX-License-Identifier: GPL-2.0 WITH Linux-syscall-note */
/*
 * herald: in-kernel publish/subscribe broker, user-space ABI.
 *
 * Rules: only __u8..__u64 and __s32, user pointers as __u64, explicit
 * padding, reserved fields must be zero, same layout on 32- and 64-bit.
 */
#ifndef _UAPI_HERALD_H
#define _UAPI_HERALD_H

#include <linux/ioctl.h>
#include <linux/types.h>

#define HERALD_NAME_MAX		64
/* TODO: pick a free magic from Documentation/userspace-api/ioctl/ioctl-number.rst */
/* #define HERALD_IOC_MAGIC	0x?? */

/* topic flags */
#define HERALD_TOPIC_DROP	(1U << 0)	/* full queue: evict instead of block */

/* subscribe flags */
#define HERALD_SUB_NOECHO	(1U << 0)	/* don't deliver my own publishes to me */

struct herald_topic_create {
	char  name[HERALD_NAME_MAX];
	__u32 flags;		/* HERALD_TOPIC_* */
	__u32 mode;		/* e.g. 0640; only rw bits for u/o honored */
	__u32 quota_kb;		/* 0 = module default */
	__u32 id;		/* OUT */
	__u64 default_ttl_ms;	/* 0 = module default, U64_MAX = never */
};

struct herald_sub {
	__u32 topic_id;
	__u32 flags;		/* HERALD_SUB_* */
};

struct herald_pub {
	__u64 payload;		/* user pointer */
	__u32 topic_id;
	__u32 len;
	__u64 ttl_ms;		/* 0 = topic default */
	__u8  prio;		/* 0..7 */
	__u8  __reserved[7];
	__u64 seq;		/* OUT */
};

/* read() returns this, immediately followed by the payload */
struct herald_msg_hdr {
	__u64 seq;
	__u64 ts_ns;		/* CLOCK_REALTIME at publish */
	__u32 topic_id;
	__u32 len;
	__s32 pub_tgid;		/* as seen from the READER's pid namespace (0 if invisible) */
	__u32 pub_uid;		/* as seen from the READER's user namespace */
	__u8  prio;
	__u8  __reserved[7];
};

/* TODO: struct herald_lookup      { name, id }                       */
/* TODO: struct herald_fd_stat     per-fd counters                    */
/* TODO: struct herald_top_entry   $sys/top payload element           */
/* TODO: struct herald_exit_event  $sys/exit payload                  */

/*
 * TODO: ioctls, once HERALD_IOC_MAGIC is chosen:
 *   HERALD_IOC_CREATE     _IOWR  struct herald_topic_create
 *   HERALD_IOC_DESTROY    _IOW   __u32
 *   HERALD_IOC_LOOKUP     _IOWR  struct herald_lookup
 *   HERALD_IOC_SUB        _IOW   struct herald_sub
 *   HERALD_IOC_UNSUB      _IO
 *   HERALD_IOC_PUB        _IOWR  struct herald_pub
 *   HERALD_IOC_PEEK       _IOR   struct herald_msg_hdr
 *   HERALD_IOC_STAT       _IOR   struct herald_fd_stat
 *   HERALD_IOC_WATCH_PID  _IOW   __s32
 */

#endif /* _UAPI_HERALD_H */
