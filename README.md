# systemd-rock

[![Ubuntu](https://img.shields.io/badge/Ubuntu-E95420?logo=ubuntu&logoColor=white)](https://ubuntu.com/)
[![rocks](https://img.shields.io/badge/%F0%9F%AA%A8-rocks-E95420)](https://documentation.ubuntu.com/rockcraft/)
[![ghcr](https://img.shields.io/badge/ghcr-systemd-blue?logo=docker)](https://github.com/rockcrafters/systemd-rock/pkgs/container/systemd-rock%2Fsystemd)

bare-base [rock](https://documentation.ubuntu.com/rockcraft/) with pebble as pid 1 and a real [systemd](https://github.com/systemd/systemd) under it. it has journald and dbus. it can be used for running or testing packaged units in a container. if your app is happy under pebble alone, use pebble.

to add a unit, copy it in and enable it:

```
FROM ghcr.io/rockcrafters/systemd-rock/systemd:259-26.04
COPY app.service /etc/systemd/system/
RUN ["systemctl", "enable", "app.service"]
```

```
docker run -d --name app --security-opt writable-cgroups=true <your-image>
docker exec app systemctl status app
docker exec app journalctl -u app
docker stop -t 30 app
```

## runtime flags

systemd needs writable cgroups to manage units, so the container needs extra flags to run.

the minimal setup gives it writable cgroups while keeping the default capabilities, apparmor and seccomp profiles. without mount permissions, unit sandboxing does not work:

- `PrivateTmp=`, `ProtectSystem=` and the like are **silently ignored**
- units with `DynamicUser=` or `BindPaths=` and the like fail to start

adding `SYS_ADMIN` lets systemd mount what it needs, so unit sandboxing works with the same image.

runtime | minimal | with unit sandboxing
---|---|---
docker 28+ | `--security-opt writable-cgroups=true` | `--cap-add SYS_ADMIN --security-opt apparmor=unconfined`
rootless docker | n/a, it has no writable cgroups | `--cap-add SYS_ADMIN`
nerdctl 2.2+, rootless too | `--security-opt writable-cgroups=true` | `--cap-add SYS_ADMIN --security-opt apparmor=unconfined`
podman | `--systemd=always --stop-signal=SIGTERM` | `--cap-add SYS_ADMIN --security-opt apparmor=unconfined`
rootless podman | `--systemd=always --stop-signal=SIGTERM` | `--cap-add SYS_ADMIN`
kubernetes | see below | `SYS_ADMIN` in `capabilities.add` and an `Unconfined` `appArmorProfile`

### isolating `SYS_ADMIN` with user namespaces

on a rootful runtime or kubernetes, `SYS_ADMIN` without apparmor is effectively root on the host. running in a user namespace avoids this, since container root maps to an unprivileged host user and `SYS_ADMIN` only applies inside the container.

rootless runtimes use a user namespace by default, so unit sandboxing is safe there out of the box. on rootful runtimes and kubernetes, enable user namespaces if you want unit sandboxing without exposing the host:

- **podman** add `--userns=auto:size=65536` to the sandboxing flags. the host needs a `containers` range in `/etc/subuid` and `/etc/subgid` (the default size of 1024 has no room for `User=` and `DynamicUser=`)
- **nerdctl** `nerdctl --userns-remap <user> run`, adding `writable-cgroups=true` alongside the sandboxing flags
- **docker** only daemon-wide via `userns-remap` in `daemon.json` -- there is no per-container user namespace, so on plain rootful docker you have to pick either unit sandboxing or host isolation. with `userns-remap` on, cgroups are already writable, so the minimal setup takes no flags and `writable-cgroups=true` is refused
- **kubernetes** `hostUsers: false`, together with the runtime class below
- **[sysbox](https://github.com/nestybox/sysbox)** `--runtime=sysbox-runc` with no other flags (sandboxing included), once journald has `ReadKMsg=no`

### runtime notes

- **nerdctl** `--systemd=always` is not used here, since nerdctl stops the container with `SIGRTMIN+3` regardless of `--stop-signal`, which pebble ignores
- **kubernetes minimal setup** needs both:
  - a runtime class whose containerd (2.1+) runtime has `cgroup_writable = true` (set by whoever runs the nodes)
  - `seccompProfile: {type: RuntimeDefault}` -- pods have no seccomp profile by default, and with apparmor on the node systemd hangs at boot without one

## how it works

pebble has to be pid 1 of the container, and systemd refuses to run in system mode unless it is pid 1. so pebble preloads [`pid2-shim`](systemd/259-26.04/files/pid2-shim/) into systemd so it sees itself as pid 1. apart from that systemd is a normal child of pebble, and units systemd starts don't get the shim:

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

- **a tool says this isn't a systemd machine** `/proc/1/comm` is `pebble` here, and some tools look there. tools which check for `/run/systemd/system` get it right.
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

the code in this repo is [Apache-2.0](LICENSE). what is in the image keeps its own licence. systemd is LGPL-2.1-or-later (with GPL-2.0-or-later parts), and pebble is GPL-3.0. per-package copyright files are under `/usr/share/doc/<pkg>/copyright` in the image.
