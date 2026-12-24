#!/usr/bin/env bash
# without SYS_ADMIN /run is a directory of the container and not a tmpfs, so it
# is still there after a restart. systemd must not find what the last boot left
# in it, but has to keep it over a re-exec

source common.sh

IMAGE=spread-test-systemd-restart
docker build --build-arg "BASE=$SYSTEMD_IMAGE:latest" -t "$IMAGE:latest" .

name=$(launch_rock restart "${BOOT_FLAGS[@]}")
trap 'dump_and_remove "$name"' EXIT

function left() { docker exec "$name" systemctl show left.service -p "$1" --value; }

function boot_and_leave() {
    wait_ready "$name" 60 1
    [ "$(docker exec "$name" systemctl is-system-running)" = running ]
    if docker exec "$name" busybox grep ' /run ' /proc/mounts; then exit 1; fi

    docker exec "$name" busybox test ! -e /run/left
    [ "$(left LoadState)" = not-found ]

    # a transient unit like systemd-run creates
    docker exec "$name" busybox mkdir -p /run/systemd/transient /run/left/over
    docker exec "$name" busybox sh -c \
        'printf "[Service]\nExecStart=busybox sleep infinity\n" > /run/systemd/transient/left.service'
    docker exec "$name" systemctl daemon-reload
    docker exec "$name" systemctl start left.service
}

boot_and_leave
pid=$(left MainPID)
docker exec "$name" systemctl daemon-reexec
wait_ready "$name" 20 0.5
docker exec "$name" busybox test -d /run/left/over
[ "$(left MainPID)" = "$pid" ]

docker restart -t 30 "$name"
boot_and_leave

docker kill -s KILL "$name"
docker start "$name"
boot_and_leave
