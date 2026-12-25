# pid2-shim

an `LD_PRELOAD` library that lets systemd run in system mode without being pid 1 -- useful in containers where something else has to be the entrypoint. this rock uses pebble, but the shim works under other supervisors too, like [tini](https://github.com/krallin/tini) (used by `docker run --init`):

```
LD_PRELOAD=/usr/lib/systemd/pid2-shim.so tini -- /usr/lib/systemd/systemd
```

the container still needs writable cgroups (see [runtime flags](../../../../README.md#runtime-flags)). pid 1 must forward SIGTERM to systemd and reap its own children.

## what it changes

the shim checks the program name and leaves everything except these three binaries alone. units aren't affected, since systemd starts them with a clean environment.

- **`systemd`**
  - sees itself as pid 1
  - adopts orphaned processes instead of letting them reparent to the real pid 1
  - shuts down cleanly on SIGTERM instead of re-execing
  - remounts `/sys/fs/cgroup` read-write if permitted
  - falls back to the existing `/run` (emptying it on boot) when mounting tmpfs isn't allowed
- **`systemd-shutdown`** exits immediately with systemd's exit code, so `systemctl exit 7` ends with status 7. killing remaining processes and unmounting is left to the container runtime
- **`journalctl`** creates `/var/log/journal` before starting, since `--follow` misses it if it appears later (only needed by this rock's `journal` service)

separately, `10-pid1.conf` lifts the task limit on `init.scope`, where systemd places pid 1.

## what it relies on

the shim overrides libc functions (`getpid`, `getppid`, `mount` and `signalfd`), so it depends on how systemd calls them. it's tested against systemd 259 on glibc. with another version, run the rock's spread tests too -- the unit tests here don't start systemd.

## developing

needs linux, gcc and make. tests don't need root and don't touch the host.

```
make                      # build and test (also runs during rockcraft pack)
./test-shim -l            # list test cases
./test-shim empties_run   # run a single test
make install DESTDIR=..   # install the library and 10-pid1.conf
```
