#!/usr/bin/env bash
# REGRESSION: the helper which runs generators thought its parent had died, since
# systemd had told it that it is pid 1. any package with an environment
# generator stopped the container from booting

source common.sh

IMAGE=spread-test-systemd-generators
docker build --build-arg "BASE=$SYSTEMD_IMAGE:latest" -t "$IMAGE:latest" .

name=$(launch_rock generators "${BOOT_FLAGS[@]}")
trap 'dump_and_remove "$name"' EXIT
wait_ready "$name" 20 1

docker exec "$name" systemctl show-environment | grep -qx 'GENERATED=yes'
[ "$(docker exec "$name" systemctl is-active generated.service)" = active ]
