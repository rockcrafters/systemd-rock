# systemd-rock

[![Ubuntu](https://img.shields.io/badge/Ubuntu-E95420?logo=ubuntu&logoColor=white)](https://ubuntu.com/)
[![rocks](https://img.shields.io/badge/%F0%9F%AA%A8-rocks-E95420)](https://documentation.ubuntu.com/rockcraft/)

bare-base [rock](https://documentation.ubuntu.com/rockcraft/) with pebble as pid 1 and a real systemd (259, ubuntu 26.04 chisel slices) under it. journald, dbus and whatever units you add. it is for running or testing packaged units in a container, and a starting point for rocks of software which needs systemd. if your app is happy under pebble alone, use pebble.

to add a unit, copy it in and enable it:

```
FROM systemd:259-26.04
COPY app.service /etc/systemd/system/
RUN ["systemctl", "enable", "app.service"]
```

```
docker run -d --name app --security-opt writable-cgroups=true <your-image>
docker exec app systemctl status app
docker exec app journalctl -u app
docker stop -t 30 app
```

there is no shell in it, hence the exec form of `RUN`, and no `sleep`, `cat` and the like either. a unit which calls any of those has to bring them.

there is no `apt` either, so for anything with dependencies copy `services`, `checks` and the `systemd` and `pebble-shim` parts, with `files/`, into a rockcraft.yaml of your own and add to the `stage-slices` of `systemd`. `dash_bins` and `coreutils_bins` are enough for most units.

## container flags

the minimal flags keep the default capabilities, and the apparmor and seccomp profiles. what they don't allow is mounting, which systemd needs to sandbox units:

- `PrivateTmp=`, `ProtectSystem=` and the like are **silently ignored**
- units with `DynamicUser=` or `BindPaths=` and the like fail to start

adding `SYS_ADMIN` makes all of those work, with the same image.

runtime | minimal | with unit sandboxing
---|---|---
docker 28+ | `--security-opt writable-cgroups=true` | `--cap-add SYS_ADMIN --security-opt apparmor=unconfined`
rootless docker | n/a, it has no writable cgroups | `--cap-add SYS_ADMIN`
nerdctl 2.2+, rootless too | `--security-opt writable-cgroups=true` | `--cap-add SYS_ADMIN --security-opt apparmor=unconfined`
podman | `--systemd=always --stop-signal=SIGTERM` | `--cap-add SYS_ADMIN --security-opt apparmor=unconfined`
rootless podman | `--systemd=always --stop-signal=SIGTERM` | `--cap-add SYS_ADMIN`
kubernetes | see below | `SYS_ADMIN` in `capabilities.add` and an `Unconfined` `appArmorProfile`

with a rootful runtime or kubernetes, treat a container with `SYS_ADMIN` and no apparmor as root on the host. inside a user namespace the capability only counts for what belongs to the container, and root in there is an ordinary user on the host. the rootless runtimes always make one, which is why sandboxing is safe there. with the others it takes more:

- **podman** add `--userns=auto:size=65536` to the flags for sandboxing. the host needs a `containers` range in `/etc/subuid` and `/etc/subgid`, and the default size of 1024 has no room for `User=` and `DynamicUser=`
- **nerdctl** `nerdctl --userns-remap <user> run`, with `writable-cgroups=true` alongside the flags for sandboxing
- **docker** only for all containers at once, with `userns-remap` in `daemon.json`. the cgroups are writable then, so the minimal setup takes no flags, and `writable-cgroups=true` is refused
- **kubernetes** `hostUsers: false`, together with the runtime class from below
- **[sysbox](https://github.com/nestybox/sysbox)** `--runtime=sysbox-runc` and no other flag, sandboxing included, once journald has `ReadKMsg=no`

plain rootful docker has no user namespace per container, so there it is sandboxing or a container isolated from the host, not both.

nerdctl has a `--systemd=always` like podman's, but it stops the container with SIGRTMIN+3 whatever `--stop-signal` says, which pebble ignores.

on kubernetes the minimal setup needs both of:

- a runtime class whose containerd (2.1+) runtime has `cgroup_writable = true`, which is up to whoever runs the nodes
- `seccompProfile: {type: RuntimeDefault}`. pods have no seccomp profile by default, and with apparmor on the node systemd then hangs at boot

## how it works

pebble has to be pid 1 of the container, and systemd refuses to run in system mode unless it is pid 1. so pebble preloads [`pebble-shim.c`](systemd/259-26.04/files/pebble-shim/pebble-shim.c) into systemd so it sees itself as pid 1. apart from that systemd is a normal child of pebble, and units systemd starts don't get the shim:

```
pebble (pid 1)
  service systemd  -> systemd 259 -> journald, dbus, your units
  service journal  -> journalctl --follow
  check systemd    -> systemctl is-active default.target
```

- systemd moves pebble out of the root cgroup, which is what lets `MemoryMax=`, `CPUQuota=` and `TasksMax=` work in units.
- systemd wants a tmpfs on `/run`, and mounts one when it has `SYS_ADMIN`. when it can't, the shim lets it use the directory in the image, and empties that on every boot. this puts `/run` on disk, so pass `--tmpfs /run` to keep it in memory.
- the shim turns pebble's SIGTERM into SIGRTMIN+3 for systemd, so stopping the container stops the units cleanly. they get up to 30s, but only if docker waits as long, hence the `-t 30`.
- the container exits when systemd does, e.g. on `systemctl poweroff` or a crash. any failure becomes exit code 10, pebble's exit code for a failed service. a systemd which hangs only fails the check.
- `docker exec <c> pebble logs journal` has the journal, up to the size of pebble's log buffer. `docker logs` only has pebble's own lines, unless the container is started with `--verbose` after the image name. the journal itself is in `/var/log/journal`, so it survives a container restart and is replayed into pebble logs on boot.

## troubleshooting

- **a tool says this isn't a systemd machine** `/proc/1/comm` is `pebble` here, and some tools look there, e.g. the `service_mgr` fact in ansible. tell them it's systemd, in ansible with `ansible.builtin.systemd_service` instead of `service`. tools which check for `/run/systemd/system` get it right.
- **the container exits right away with 10** systemd has nowhere to print early errors without a tty, so run it with `-t -e SYSTEMD_LOG_TARGET=console`. a missing flag from the table is the usual reason.
- **_"Too many open files"_ at boot** each container takes about 8 inotify instances, and ubuntu allows 128 per user. raise `fs.inotify.max_user_instances` on the host.
- **_"Supervising process ... which is not our child"_ in the journal** harmless. systemd compares the parent pid with the 1 it was told it has.

## developing

```
make build              # rockcraft pack (needs linux and rockcraft)
make load run           # skopeo into docker, run it
make test               # needs docker, spread and ssh-keyscan, using the rock from make build
```

## license

systemd is LGPL-2.1-or-later (with GPL-2.0-or-later parts). per-package copyright files are under `/usr/share/doc/<pkg>/copyright` in the image. rockcraft's `license` key takes a single spdx id, so it is left unset.
