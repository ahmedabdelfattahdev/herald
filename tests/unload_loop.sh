#!/bin/sh
# 100x: insmod, start stress, SIGKILL clients mid-flight, rmmod. Then kmemleak must be empty.
set -eu
cd "$(dirname "$0")/.."

for i in $(seq 1 100); do
	insmod ./herald.ko
	./tests/stress &
	sleep 2
	pkill -KILL -f tests/stress || true
	wait || true
	rmmod herald
	echo "iteration $i ok"
done

echo scan > /sys/kernel/debug/kmemleak
cat /sys/kernel/debug/kmemleak
