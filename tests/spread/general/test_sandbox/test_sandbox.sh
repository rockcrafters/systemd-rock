#!/usr/bin/env bash
# PrivateTmp= and friends need SYS_ADMIN, which also has to be enough to boot
# without writable-cgroups and a tmpfs on /run

source common.sh

IMAGE=spread-test-systemd-sandbox
docker build --build-arg "BASE=$SYSTEMD_IMAGE:latest" -t "$IMAGE:latest" .

name=$(launch_rock sandbox "${SANDBOX_FLAGS[@]}")
trap 'dump_and_remove "$name"' EXIT
wait_ready "$name" 60 1

docker exec "$name" systemctl start sandboxed.service
docker exec "$name" busybox test ! -e /var/tmp/private
