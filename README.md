# herald

An in-kernel publish/subscribe message broker, built as a loadable kernel module.
The assignment spec lives in [SPEC.md](SPEC.md); design notes and answers in [DESIGN.md](DESIGN.md).

**Target kernel:** TODO (6.6 or 6.12 LTS)

## Build

```sh
make            # module + tools/heraldctl + tests/stress
make module     # just herald.ko
make checkpatch # scripts/checkpatch.pl --strict
```

Build against another kernel tree with `make KDIR=/path/to/linux`.

## Run

```sh
sudo insmod herald.ko
./tools/heraldctl sub orders &
./tools/heraldctl pub orders hi
sudo rmmod herald
```

## Test

```sh
./tests/stress
sudo ./tests/unload_loop.sh
```

## Known limitations

TODO
