# herald design

## Execution contexts

| Code path | Context | May sleep? | Notes |
|---|---|---|---|
| `read`/`write`/`ioctl`/`poll`/`open` | | | |
| `release` | | | |
| expiry timer callback | | | |
| reaper work item | | | |
| `herald-mon` | | | |
| process-exit wakeup callback | | | |
| shrinker `scan` (B2) | | | |
| `init`/`exit` | | | |

## Lock map

| Lock | Protects | Taken from | Variant and why | Order |
|---|---|---|---|---|
| | | | | |

Global lock order: TODO

## Primitives not used (and why)

TODO

## Expiry design

Per-message vs per-topic vs global timer: memory, wakeups/s, worst-case latency.
`timer_list` vs `hrtimer`: TODO

## Teardown order

TODO

## Design questions

### 1. Misc device vs `alloc_chrdev_region()` + `cdev` + `class_create()`
### 2. `fork()`, fd passing, and `current` in `->release()`
### 3. `copy_to_user()` faulting halfway through a read
### 4. Atomic fan-out and per-priority total order (measured lock hold time)
### 5. `current` in the reaper and timer callbacks
### 6. `kfree_rcu()` vs `synchronize_rcu(); kfree();`
### 7. Per-CPU counters vs one `atomic64_t` (measured)
### 8. `kvmalloc()` for payloads
### 9. Every allocation site and its GFP flags; `__GFP_ACCOUNT`
### 10. `rmmod` under load: cases (a) to (d)
### 11. `$sys/top` walk with 50,000 threads
### 12. When the scheduler updates sampled runtime
### 13. Process-exit notification without kprobes
### 14. Final lock order and lockdep splats
### 15. `HZ` dependencies
### 16. Explicit ordering and barriers
### 17. Blocked publishers: exclusive vs non-exclusive wait

## Persistence (out of scope)

How herald would change if messages had to survive a reboot via the page cache: TODO
