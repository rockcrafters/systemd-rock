#!/usr/bin/env bash
# REGRESSION: systemd-shutdown waited 90s for the pebble service around it to
# die, so poweroff and exit hung

source common.sh

for case in "poweroff:0" "exit 7:10"; do
    name=$(launch_rock poweroff "${BOOT_FLAGS[@]}")
    trap 'dump_and_remove "$name"' EXIT
    wait_ready "$name" 60 1

    # shellcheck disable=SC2086
    docker exec "$name" systemctl ${case%:*} || true
    # pebble exits with 10 for any failed service
    [ "$(timeout 30 docker wait "$name")" = "${case#*:}" ]
done
