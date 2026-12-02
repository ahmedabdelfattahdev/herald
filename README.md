# herald: an in-kernel publish/subscribe message broker

## The pitch

You will write `herald`, a loadable kernel module that runs a small message broker inside the kernel.

Processes open `/dev/herald`, create named **topics**, **subscribe** to them and **publish**
messages to them. Every subscriber gets every message (fan-out). A message can carry a
**priority** and a **time-to-live**. When a topic goes over its memory quota, publishers get
**back-pressure**. The broker also publishes on two **system topics** of its own:

- `$sys/top` carries a periodic, `top`-style CPU report. The module builds it by walking the
  task list from a kernel thread.
- `$sys/exit` tells you when a process you're watching exits. Nothing gets patched or probed
  to make this work.

Suggested pace: 4 weeks part-time, in the milestone order below.

---

## Ground rules

| Rule | Why |
|---|---|
| Build it as an out-of-tree module with a Kbuild `Makefile`. `make -C /lib/modules/$(uname -r)/build M=$PWD` must work. | Module basics |
| Target one current LTS kernel (6.6 or 6.12) and say which one in your README. Several APIs differ between them: timers, shrinkers, `class_create()`, `no_llseek`. | You learn from kernel source, not from blog posts |
| Use only exported symbols. **No** `kallsyms_lookup_name()` tricks, kprobes, ftrace hooks or syscall-table patching. | If the kernel doesn't export something, design around it |
| The module must load, pass the full test suite and unload **100 times in a row**, with no leaks, warnings or splats. | Lifetime and teardown are half of this project |
| `scripts/checkpatch.pl --strict` must come back clean. If a warning has to stay, explain why in a comment. | Kernel coding style |
| Run all testing on a **debug kernel**, ideally in a VM (QEMU or virtme-ng). See [Verification](#verification). | A clean run on a production kernel proves almost nothing |

---

## What you hand in

```
herald/
├── Makefile
├── README.md                 # build/run instructions, target kernel, known limitations
├── DESIGN.md                 # lock map + answers to every "Design question" below
├── include/uapi/herald.h     # the user-space ABI, shared verbatim with user space
├── src/                      # the module, split by concern, e.g.
│   ├── core.c                #   init/exit, params, misc device, file ops
│   ├── topic.c               #   topic table, ACLs, quotas
│   ├── queue.c               #   messages, deliveries, expiry
│   ├── sysmon.c              #   herald-mon kthread, $sys/top, $sys/exit
│   └── iface.c               #   procfs, sysfs, debugfs
├── tools/heraldctl.c         # CLI: create / destroy / pub / sub / stat / watch / top
└── tests/                    # functional tests, stress test, load/unload loop script
```

---

## Architecture at a glance

```
 user space    publisher      subscriber (epoll)   subscriber (blocking read)    heraldctl stat
                   │                │                      │                         │
 ══════════════════╪═══ /dev/herald (misc char device) ════╪═════ /proc  /sys  debugfs ═══
 kernel            ▼                ▼                      ▼
             ┌──────────────────────────────────────────────────────────────┐
             │ topic table   (lookup by id and by name; RCU readers)        │
             │                                                              │
             │   topic "orders"  [kref, quota, ACL, seq, subscriber list]   │
             │      ├── sub #1: queue ordered by (prio desc, seq asc) ──┐   │
             │      └── sub #2: queue ordered by (prio desc, seq asc) ──┤   │
             │                                                          ▼   │
             │      message = slab-cache header + one shared, refcounted    │
             │                payload (allocated once, fanned out by ref)   │
             └──────────────────────────────────────────────────────────────┘
                ▲ expiry timer (softirq) ──► workqueue "reaper"
                ▲ kthread "herald-mon"   ──► $sys/top  (task-list walk under RCU)
                ▲ process-exit wakeup    ──► workqueue ──► $sys/exit
                ▲ shrinker (bonus)       ──► evict low-priority messages under memory pressure
```

---

## Concepts

**Topic:** A topic has:

- a name of 1–63 characters from `[a-z0-9._/-]`. Names starting with `$` are reserved for the
  module itself.
- a numeric id
- an owner (the fsuid of the creator)
- a `mode`, using file-permission semantics for owner and others: `r` means you may
  subscribe and `w` means you may publish
- a byte quota
- a default TTL
- a full-queue policy: `BLOCK` (the default) or `DROP`

**Subscription:** A subscription binds one *open file description* to one topic. A single fd
can subscribe to at most one topic, but it can publish to any topic it has `w` on. To listen
to several topics, open the device several times. Bonus B4 lifts this limit.

**Message:** A message carries its payload (up to `max_msg_size`) and these fields:

| Field | Meaning |
|---|---|
| `seq` | Per-topic, strictly increasing |
| `prio` | 0 (lowest) to 7 |
| timestamp | `CLOCK_REALTIME` at publish |
| expiry | Monotonic clock, unaffected by `settimeofday` |
| publisher identity | Process and user |

The payload is allocated **once** and shared by reference across every subscriber queue. It is
freed when the last subscriber is done with it.

### Delivery guarantees (these are tested)

1. **Fan-out is atomic.** A published message reaches *every* subscriber that was subscribed
   at publish time, or none of them. Nobody may ever observe a partial fan-out.
2. **Ordering.** Each subscriber reads its highest-priority message first. Within one
   priority, every subscriber sees messages in ascending `seq` order. This means two
   subscribers can never disagree about the relative order of two same-priority messages.
3. **Expiry is exact from the reader's view.** An expired message is never returned by
   `read()`, even if the reaper hasn't run yet.
4. **Conservation.** Every (message, subscriber-at-publish-time) pair ends in exactly one of
   these states: `delivered`, `expired`, `dropped` (queue-full eviction) or `discarded`
   (unsubscribe, close or topic destroy). Your counters must prove this after a drain:

   ```
   Σ fan-out == delivered + expired + dropped + discarded
   ```

### Back-pressure

There are two independent limits:

- **Per-subscriber queue length** (`max_queue_len`). When one subscriber's queue is full:
  - A `BLOCK` topic makes the publisher sleep until there's room, or return `-EAGAIN` under
    `O_NONBLOCK`.
  - A `DROP` topic evicts from *that subscriber's* queue the lowest-priority message, oldest
    first among equals. The incoming message is a candidate for eviction too.
- **Per-topic byte quota.** This counts the payload bytes of messages that are still
  referenced by at least one queue. Each payload counts **once**, however many subscribers
  hold it. It always applies back-pressure (sleep or `-EAGAIN`), whatever the policy.

---

## User-space ABI

Put it all in `include/uapi/herald.h`. The rules:

- Use only `__u8`…`__u64` and `__s32`. Never `long`, pointers, `bool` or enums.
- Pass user pointers as `__u64`.
- Make padding explicit, and require reserved fields to be zero (otherwise `-EINVAL`).
- Every struct must have the same layout on 32-bit and 64-bit.

```c
#define HERALD_NAME_MAX   64
#define HERALD_IOC_MAGIC  0x??   /* pick a free one from Documentation/userspace-api/ioctl/ioctl-number.rst */

/* topic flags */
#define HERALD_TOPIC_DROP     (1U << 0)   /* full queue: evict instead of block */

/* subscribe flags */
#define HERALD_SUB_NOECHO     (1U << 0)   /* don't deliver my own publishes to me */

struct herald_topic_create {
	char  name[HERALD_NAME_MAX];
	__u32 flags;            /* HERALD_TOPIC_*                          */
	__u32 mode;             /* e.g. 0640; only rw bits for u/o honored */
	__u32 quota_kb;         /* 0 = module default                      */
	__u32 id;               /* OUT                                     */
	__u64 default_ttl_ms;   /* 0 = module default, U64_MAX = never     */
};

struct herald_sub {
	__u32 topic_id;
	__u32 flags;            /* HERALD_SUB_* */
};

struct herald_pub {
	__u64 payload;          /* user pointer */
	__u32 topic_id;
	__u32 len;
	__u64 ttl_ms;           /* 0 = topic default */
	__u8  prio;             /* 0..7 */
	__u8  __reserved[7];
	__u64 seq;              /* OUT */
};

struct herald_msg_hdr {     /* read() returns this, immediately followed by the payload */
	__u64 seq;
	__u64 ts_ns;            /* CLOCK_REALTIME at publish */
	__u32 topic_id;
	__u32 len;
	__s32 pub_tgid;         /* as seen from the READER's pid namespace (0 if invisible) */
	__u32 pub_uid;          /* as seen from the READER's user namespace                 */
	__u8  prio;
	__u8  __reserved[7];
};
```

| ioctl | Direction | Argument | Does |
|---|---|---|---|
| `HERALD_IOC_CREATE` | `_IOWR` | `herald_topic_create` | Create a topic; returns its id |
| `HERALD_IOC_DESTROY` | `_IOW` | `__u32` id | Owner or `CAP_SYS_ADMIN` only |
| `HERALD_IOC_LOOKUP` | `_IOWR` | `{ name, id }` | Name → id |
| `HERALD_IOC_SUB` | `_IOW` | `herald_sub` | Subscribe this fd |
| `HERALD_IOC_UNSUB` | `_IO` | none | Pending messages are *discarded* |
| `HERALD_IOC_PUB` | `_IOWR` | `herald_pub` | Publish; returns the assigned `seq` |
| `HERALD_IOC_PEEK` | `_IOR` | `herald_msg_hdr` | Header of the next deliverable message, without consuming it |
| `HERALD_IOC_STAT` | `_IOR` | `herald_fd_stat` (you design it) | Per-fd counters |
| `HERALD_IOC_WATCH_PID` | `_IOW` | `__s32` pid | See [`$sys/exit`](#sysexit) |

**Extensible structs.** Assume `struct herald_pub` and `struct herald_topic_create` *will*
grow fields in a future version. Handle this the way `openat2(2)`/`clone3(2)` do:

- Dispatch on `_IOC_NR(cmd)`, not on the full `cmd` value.
- Treat `_IOC_SIZE(cmd)` as the struct size user space was compiled with, and read the struct
  with `copy_struct_from_user()`.
- An *older* binary with a shorter struct must keep working.
- A *newer* binary whose extra trailing bytes are non-zero gets `-E2BIG`.
- Your tests must include a "v0" and a "v2" layout of at least one struct.

### File operations

| Op | Semantics |
|---|---|
| `open` | Allocates per-fd state. The device is not seekable (think `stream_open()`). |
| `read` | Returns **exactly one** message: header plus payload. If the buffer is too small: `-EMSGSIZE`, and the message stays queued. Blocks unless `O_NONBLOCK` (`-EAGAIN`). Signals interrupt it. Without a subscription: `-ENOTCONN`. If the topic was destroyed, queued messages can still be drained, and after that `read` returns `0` (EOF). |
| `write` | Shortcut for `PUB` to the fd's *subscribed* topic, with prio 0 and the default TTL. Without a subscription: `-ENOTCONN`. |
| `poll` | `EPOLLIN` when a deliverable message is queued. `EPOLLOUT` when a `write` would not block. `EPOLLHUP` when the topic is destroyed and the queue is drained. |
| `release` | Tears down the subscription and watches. Read the [design questions](#design-questions) about `fork()` before you write it. |
| `mmap` | `-ENODEV`, unless you do bonus B1. |

**errno discipline.** Unknown ioctl -> `-ENOTTY` (not `-EINVAL`). Bad user pointer -> `-EFAULT`.
Permission -> `-EACCES` (mode bits) or `-EPERM` (reserved names and privileged actions).
Topic exists -> `-EEXIST`. No such topic -> `-ENOENT`.
`max_topics` reached -> `-ENOSPC`.
Never leak `-ERESTARTSYS` anywhere it could reach user space incorrectly.

---

## System topics

The module creates these topics at load time. User space can't publish to them, destroy them
or create anything with a `$` name (`-EPERM`).

### `$sys/top`

A kernel thread, `herald-mon`, wakes every `mon_interval_ms`. On each wake it walks **every thread** in the system and publishes one message listing the `mon_top_n` threads that used the most CPU since the previous sample.

The payload is an array of a `struct herald_top_entry` that you define in the uapi header.

Each entry holds:
- tgid and tid
- `comm`
- scheduling policy, plus nice or RT priority
- the CPU it last ran on
- a state letter (`R`/`S`/`D`/…)
- whether it's a kernel thread
- CPU time in ns over the interval

`heraldctl top` pretty-prints the stream.

Requirements:

- Compute the per-thread delta from the scheduler's own runtime accounting. Keep the previous
  sample per thread in a kernel data structure of your choice (hashtable, rbtree or xarray)
  keyed by something that **can't be confused by PID reuse**. Prune entries for threads that
  are gone.
- Threads appear and vanish mid-walk. Handle that without holding anything you shouldn't, and
  never sleep or allocate with `GFP_KERNEL` inside the read-side critical section.
- If `$sys/top` has no subscribers, do almost no work: skip the walk. A racy check is fine
  here, as long as you can explain why.
- `mon_interval_ms` can change at runtime through sysfs. A new value takes effect
  **immediately**, so a thread sleeping for an hour must not keep sleeping. `0` pauses the
  monitor.
- `kthread_stop()` must return promptly whatever the interval is.
- The scheduling class of `herald-mon` is a module parameter (`mon_policy=normal|fifo|idle`),
  and so is an optional CPU pin (`mon_cpu=-1|N`). Show the effect of each with `chrt -p`,
  `taskset -p` and your own `$sys/top` output.

### `$sys/exit`

An fd subscribed to `$sys/exit` can call `HERALD_IOC_WATCH_PID(pid)`. When that process exits (the whole thread group, not one thread), the fd receives a `struct herald_exit_event` containing:
- tgid and `comm`
- the exit code, best effort; document when you can't get it
- total CPU time
- how long the watch was active

Calling `WATCH_PID` from an fd that isn't subscribed to `$sys/exit` returns `-ENOTCONN`.

Requirements:
- **No polling** for full marks. The kernel already tells `pidfd` users when a process exits,
  so find out how (`pidfd_poll()` is a good place to start) and whether a module can use the
  same mechanism. If your kernel makes that impossible, a polling fallback gets partial
  credit, provided DESIGN.md quantifies its latency and cost.
- Visibility rules match `pidfd_open(2)`: you may watch any pid visible in the caller's pid
  namespace.
- A pid that's already dead → `-ESRCH`. The same pid twice on one fd → `-EEXIST`. More than
  `max_watches` per fd → `-ENOSPC`.
- Never report the exit of a *different* process that reused the pid number.
- Closing the fd while the target is exiting, at that exact moment, must be safe. So must
  unloading the module with live watches.

---

## Introspection

| Interface | Path | Contents |
|---|---|---|
| procfs (`seq_file`) | `/proc/herald/topics` | One line per topic: id, name, owner, mode, policy, subscribers, queued, bytes/quota, and the published/delivered/expired/dropped/discarded counters |
| procfs (`seq_file`) | `/proc/herald/subs` | One line per subscription: topic, opener tgid and `comm`, queued, bytes, flags, age |
| sysfs (kobject under `/sys/kernel/`) | `/sys/kernel/herald/` | `stats` (read-only, aggregated from per-CPU counters). Read-write tunables `default_ttl_ms`, `default_quota_kb`, `mon_interval_ms`, `mon_top_n`. **One value per file**, `sysfs_emit()`, strict parsing (`kstrto*`), and garbage → `-EINVAL`. |
| debugfs | `/sys/kernel/debug/herald/` | Whatever helps *you* debug, e.g. per-subscriber queue dumps, or a `fail_next_alloc` knob that makes the next N allocations fail |

Both `seq_file`s must stay correct and safe while topics and subscriptions are being created and destroyed concurrently. Think about what you can hold between `->start()` and `->stop()`, and what you can't.

### Module parameters

| Param | Default | Perm | Notes |
|---|---|---|---|
| `max_topics` | 64 | 0444 | |
| `max_msg_size` | 64 KiB | 0444 | Hard cap 4 MiB. Anything above `PAGE_SIZE` must still work. |
| `max_queue_len` | 1024 | 0444 | Per subscriber |
| `max_watches` | 16 | 0444 | Per fd |
| `default_ttl_ms`, `default_quota_kb`, `mon_interval_ms`, `mon_top_n` | your call | 0444 | Initial values; sysfs changes them at runtime |
| `mon_policy`, `mon_cpu` | `normal`, `-1` | 0444 | |

Validate everything in `init`. Nonsense values (`max_topics=0`, `mon_cpu=9999`, `max_msg_size=1G`) must fail the load with `-EINVAL` and a clear message, and leave nothing behind.

### Logging

- Use `pr_fmt`.
- Use `pr_debug()` (dynamic debug) for tracing.
- Anything user space can trigger must be **ratelimited**. Unprivileged users must not be able
  to flood `dmesg`.

---

## Execution contexts

Before writing the locking, fill this table in **DESIGN.md**:

| Code path | Context | May sleep? | Notes |
|---|---|---|---|
| `read`/`write`/`ioctl`/`poll`/`open` | process (caller) | yes | `current` is the caller |
| `release` | process | yes | `current` may **not** be the process that opened the fd |
| expiry timer callback | softirq | **no** | Any lock it shares needs the `_bh` (or `_irqsave`) variant everywhere |
| reaper work item | process (kworker) | yes | `current` is a kworker: never use its creds |
| `herald-mon` | process (kthread) | yes | Must notice `kthread_should_stop()` promptly |
| process-exit wakeup callback | atomic, inside the exit path, with locks held | **no** | No `GFP_KERNEL`, no mutexes: defer the work |
| shrinker `scan` (bonus B2) | reclaim, on behalf of some random task | careful | Must not recurse into reclaim |
| `init`/`exit` | process (`insmod`/`rmmod`) | yes | |

For every lock you create, DESIGN.md must answer:

- What does it protect?
- Which contexts take it?
- Which variant do you use (`spin_lock`/`_bh`/`_irqsave`, `mutex`, `rwsem`…), and why that one?
- Where does it sit in the **global lock order**?

You will most likely end up using most of these, each where it's actually the right tool:

- `mutex`, `spinlock_t`, RCU (lookups, `kfree_rcu()`)
- `kref`/`refcount_t`, `atomic64_t`, per-CPU counters
- wait queues, `completion`, `seqcount`/`seqlock`
- `READ_ONCE`/`WRITE_ONCE`, acquire/release ordering

If you decide one of them isn't needed, saying *why* in DESIGN.md is a full-marks answer.
Using a primitive just to tick a box is not.

---

## Milestones

Each milestone ends with its own acceptance check. Don't start the next one until the current
one passes on the debug kernel.

| # | Scope | Acceptance |
|---|---|---|
| **M0** Skeleton | Validated module params, misc device, per-fd private state, ioctl dispatch (everything returns `-ENOTTY`), `goto`-ladder error unwinding in `init`, `pr_fmt` | 100× load/unload is clean. `insmod herald.ko max_topics=0` fails and leaves nothing behind (no `/dev/herald`, `/proc/herald` or sysfs dir). |
| **M1** One topic, one reader | `CREATE`/`LOOKUP`/`DESTROY`, `SUB`, `PUB`/`write`, blocking `read`, `poll`, a dedicated `kmem_cache` for message headers | `heraldctl sub orders &` then `heraldctl pub orders hi` delivers. Ctrl-C on a blocked reader returns at once. `O_NONBLOCK` → `-EAGAIN`. Works under `epoll`. |
| **M2** Fan-out and lifetime | Many subscribers, shared refcounted payloads, priority ordering, both back-pressure limits, `DROP` policy, RCU topic lookup, topic destroy while readers and writers are blocked, per-CPU stats | 8 publishers × 8 subscribers × 1M messages with random priorities: guarantees 1, 2 and 4 hold, `kmemleak` is empty afterwards, and blocked tasks wake on destroy. |
| **M3** Time | TTLs, expiry timer → reaper work, runtime changes to `default_ttl_ms` | Publish with a 50 ms TTL, sleep 100 ms, read → nothing. `bytes` in `/proc/herald/topics` drops to 0 with **no reader running**. Guarantee 3 holds under stress. |
| **M4** Introspection | procfs `seq_file`s, sysfs kobject + attributes, debugfs | `cat` loops on every file run concurrently with the stress test: no splats, and no torn or garbage lines. |
| **M5** System topics | `herald-mon` + `$sys/top`, `WATCH_PID` + `$sys/exit` | `heraldctl top` matches `top -H` roughly. Watching a `sleep 1` reports its exit within milliseconds. Watching a pid, letting it die and recycling the pid number never produces a bogus event. |
| **M6** Hardening | Extensible structs, namespace translation, ACLs, fault injection, unload under load | Every test in [Verification](#verification) passes. |

Expiry design is yours to choose: one timer per message, one per topic armed to its earliest deadline, or one global timer. Compare memory, wakeups per second and worst-case expiry latency in DESIGN.md, and also explain whether you picked `timer_list` or `hrtimer`.

---

## Landmines

Reviewers will look for each of these specifically. All of them are mistakes people really
make.

1. **Sleeping in atomic context.** `copy_to_user()`, `copy_from_user()`, `GFP_KERNEL`,
   `mutex_lock()` or `kvmalloc()` called under a spinlock or inside `rcu_read_lock()`. You
   need to dequeue under the lock and copy outside it. Then decide what happens if the copy
   faults: is the message lost or re-queued? If you re-queue it, does ordering survive?
2. **Allocating inside the fan-out.** You need N delivery nodes for N subscribers, but you
   can't allocate them under the topic spinlock, and N can change while you're unlocked.
   This is the classic *preallocate, lock, recheck, retry* pattern.
3. **Double fetch.** Reading a user struct, or the payload length, twice: once to validate
   and once to use.
4. **Info leaks.** Copying a stack struct with uninitialized padding or reserved bytes to user
   space.
5. **Size arithmetic.** `sizeof(hdr) + len` overflowing, `len` larger than `max_msg_size`, or
   a `quota_kb * 1024` overflow. Use `check_add_overflow()` / `size_add()` and friends.
6. **Lost wakeups.** Checking a condition and then sleeping without the
   `wait_event*()`-style re-check. Watch for wakeups sent before the waiter is on the queue.
7. **Thundering herd.** Freeing 1 byte of quota wakes 1000 blocked publishers. Decide between
   exclusive and non-exclusive waits, and justify it.
8. **Lookup versus destroy.** Looking a topic up by id while someone destroys it. You need RCU
   plus `kref_get_unless_zero()`, or an equivalent, and you need to explain why a plain
   `kref_get()` is wrong there.
9. **Things outliving the module.** A timer or work item still pending, or the kthread still
   running, after `exit()` returns. Also the reverse: a work item that re-arms a timer you
   already cancelled. **Teardown order matters**, so write it down.
10. **`.owner = THIS_MODULE`.** Know exactly what it guarantees for open fds, and what it
    *doesn't* guarantee for timers, work items, the kthread and exit callbacks.
11. **ABBA deadlocks.** Between the topic lock, the subscriber lock and the topic table lock.
    Lockdep finds them only if your tests exercise both paths.
12. **Task-list walks.** Touching task fields that need more than RCU, reading `comm` racily
    (use `get_task_comm()`), or holding a task pointer past the critical section without a
    reference.
13. **Raw pid numbers.** Storing an integer pid and translating it later. You'll get it wrong
    across pid reuse and pid namespaces, so use `struct pid *`.
14. **`fork()`.** Parent and child now share one open file description. `release()` runs once,
    at the *last* close, maybe from a process that never opened the device.
15. **ABI sloppiness.** Not checking `_IOC_TYPE`, returning `-EINVAL` for unknown commands,
    accepting non-zero reserved fields (which kills future extension) or layouts that differ
    between 32-bit and 64-bit.

---

## Verification

### Debug kernel

Build your own debug kernel. You will need **two builds**, because KCSAN and KASAN can't be enabled together.

```
# build A: memory + locking
CONFIG_KASAN=y
CONFIG_PROVE_LOCKING=y              # lockdep
CONFIG_PROVE_RCU=y
CONFIG_DEBUG_ATOMIC_SLEEP=y
CONFIG_DEBUG_KMEMLEAK=y
CONFIG_DEBUG_LIST=y
CONFIG_DEBUG_OBJECTS=y
CONFIG_DEBUG_OBJECTS_TIMERS=y
CONFIG_DEBUG_OBJECTS_WORK=y
CONFIG_DEBUG_OBJECTS_RCU_HEAD=y
CONFIG_UBSAN=y
CONFIG_DETECT_HUNG_TASK=y
CONFIG_SOFTLOCKUP_DETECTOR=y
CONFIG_FAULT_INJECTION=y
CONFIG_FAILSLAB=y
CONFIG_FAIL_PAGE_ALLOC=y
CONFIG_FAULT_INJECTION_DEBUG_FS=y
# boot with: slub_debug=FZPU

# build B: data races
CONFIG_KCSAN=y
```

### Tests you must ship

- **Functional.** One plain C test per ioctl and file op, covering every documented error
  path and errno. No frameworks: assert and exit non-zero.
- **Stress** (`tests/stress`), running ≥ 10 minutes with all of these:
  - N publishers and M subscribers
  - random priorities, TTLs and payload sizes (including > `PAGE_SIZE`)
  - random `O_NONBLOCK`
  - `SIGUSR1` storms against blocked readers and writers
  - topics randomly destroyed and recreated
  - subscribers that close mid-read
  - `cat` loops on every procfs, sysfs and debugfs file

  At the end, drain everything and check the conservation invariant against
  `/proc/herald/topics`.
- **Fault injection.** Run the functional suite under `failslab` and `fail_page_alloc` with the
  task filter (`/proc/<pid>/make-it-fail`). Every failed allocation must surface as a clean
  `-ENOMEM`, with no leak, no crash and no half-created topic.
- **Unload loop** (`tests/unload_loop.sh`), 100 iterations of: `insmod`, start the stress test,
  `SIGKILL` every client mid-flight, `rmmod`. After the loop,
  `echo scan > /sys/kernel/debug/kmemleak` must report nothing.
- **Namespaces.** Run the subscriber inside `unshare -Upf --mount-proc` and check that
  `pub_tgid`/`pub_uid` are translated (or 0 / overflow uid) as specified.
- **ABI evolution.** Do the v0/v2 struct test described in the ABI section.

A single lockdep, KASAN, KCSAN, UBSAN, `DEBUG_ATOMIC_SLEEP` or hung-task report anywhere fails
the milestone. Fix the cause, not the warning.

---

## Design questions

Answer every question in DESIGN.md. Keep each answer short, point to the kernel source you read
(file and function), and include measurements where a question asks for numbers.

1. Why a misc device rather than `alloc_chrdev_region()` + `cdev` + `class_create()`? What
   would the other route require at init and on unload?
2. A subscriber calls `fork()`. Who receives messages? What happens when the child exits?
   What changes if the fd is sent to another process over a UNIX socket? Who is `current` in
   `->release()`?
3. Your read path dequeues under a lock and copies outside it. What happens when
   `copy_to_user()` faults halfway? Is the message lost, and is that acceptable?
4. How do you guarantee atomic fan-out (guarantee 1) and the per-priority total order
   (guarantee 2) when publishers race? What did it cost in lock hold time? Measure it.
5. Why must the reaper and timer callbacks never use `current`? What *is* `current` in each of
   them?
6. Topic lookup uses RCU while creation uses a mutex. What does `kfree_rcu()` buy you over
   `synchronize_rcu(); kfree();` in destroy? What happens if a user creates and destroys
   topics in a tight loop with each approach?
7. Per-CPU counters: how do you produce a total, is that total ever *exact*, and does it
   matter? Why not one `atomic64_t`? Show a `perf` or timing comparison under the stress
   test.
8. Why `kvmalloc()` for payloads? When does it fall back to `vmalloc()`, what does that fall
   back cost, and why can't you call it in atomic context?
9. List every allocation site with its GFP flags and justify each one. What does
   `__GFP_ACCOUNT` change, and *whose* memory cgroup gets charged when a kworker allocates on
   behalf of a user?
10. Walk through `rmmod herald` while (a) a reader is blocked in `read()`, (b) a publisher is
    blocked on quota, (c) `herald-mon` is mid-walk, and (d) an exit callback fires at the same
    moment. What prevents a crash in each case? Can `rmmod` even start in (a) and (b)?
11. The `$sys/top` walk on a box with 50,000 threads: how long is your RCU read-side critical
    section? Why does that matter, and how does the answer change with `CONFIG_PREEMPT_RCU`?
    How would you bound it?
12. How and when does the scheduler update the runtime you sample? Why can a thread's
    "% CPU" look stale, or exceed 100% of one interval?
13. How do you learn about process exit without kprobes? In what context does your callback
    run, and how do you make it safe against a concurrent `close()` of the watching fd?
14. Paste your final lock order. Did lockdep ever catch you? Paste the splat, explain it and
    explain the fix.
15. What would break if the kernel's `HZ` went from 250 to 1000, or to 100? Point to every
    place where your code depends on jiffies.
16. Where did you need explicit ordering (`smp_store_release()`/`smp_load_acquire()`, or
    barriers), and why weren't your locks enough there? If you never needed it, why not?
17. Blocked publishers: exclusive or non-exclusive wait? What breaks in each case if a woken
    publisher is then killed by a signal before it publishes?

---

## Bonus tracks (up to +25)

| # | Track | Points | Notes |
|---|---|---|---|
| B1 | **Zero-copy mmap ring** | +8 | `HERALD_IOC_RING_SETUP(size)` gives a subscriber a ring buffer that user space maps read-only; the kernel writes header and payload into it. Producer/consumer indexes use acquire/release ordering. Handle `fork()`, `mremap()`, `munmap()` while the kernel is writing, and teardown while the ring is still mapped. `VM_*` flags and the `vm_operations_struct` are your problem. |
| B2 | **Shrinker** | +5 | Under memory pressure, evict low-priority messages from topics flagged `HERALD_TOPIC_EVICTABLE`. Get the `count`/`scan` semantics right, and note that the API changed in 6.7. Demonstrate it with a memory hog inside a memory-limited cgroup. |
| B3 | **32-bit user space** | +3 | `heraldctl` built with `-m32` works on a 64-bit kernel. If your ABI is right, no `compat_ioctl` translation should be needed. Prove it. |
| B4 | **Multi-topic subscriptions** | +4 | One fd subscribes to several topics, with fair round-robin across topics within the same priority. |
| B5 | **In-kernel API + module stacking** | +5 | Export `herald_publish_kernel()` (GPL) so that it's callable from **any** context, hardirq included. Write a second module, `herald-pinger`, that publishes from an `hrtimer` callback. Unloading `herald` must be refused while `herald-pinger` is loaded. |
| B6 | **Tracepoints** | +3 | `TRACE_EVENT`s for publish, deliver, expire and drop. Produce a publish→deliver latency histogram with `bpftrace` or `trace-cmd`. |

---

## Grading (100 points + bonus)

| Area | Points |
|---|---|
| Correctness under stress: all four delivery guarantees hold | 20 |
| Concurrency and lifetime: lockdep/KASAN/KCSAN clean, unload-under-load loop passes | 20 |
| Memory: right allocator and GFP flags everywhere, exact quota accounting, kmemleak and fault-injection clean | 15 |
| System topics: kthread, task-list walk, exit watch without polling | 15 |
| ABI: uapi header, extensible structs, errno discipline, no info leaks | 10 |
| DESIGN.md answers | 10 |
| Introspection: procfs, sysfs and debugfs done correctly | 5 |
| Code quality: checkpatch, structure, error unwinding, comments where the code isn't obvious | 5 |

You get **0** if any of these happens:

- an oops or panic during the grader's test run
- `rmmod` hangs
- the module uses unexported symbols through any trick

---

## Deliberately out of scope

- The block I/O layer (LKD ch. 14)
- The page cache and writeback (LKD ch. 16)
- Real hardware and hardirq handlers, apart from bonus B5's hrtimer

Mention in DESIGN.md how herald *would* change if messages had to survive a reboot, meaning
the broker had to persist them through the page cache. One paragraph is enough; don't build
it.
