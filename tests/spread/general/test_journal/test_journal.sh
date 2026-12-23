#!/usr/bin/env bash
# REGRESSION: `journalctl --follow` only watches journal directories which exist
# when it starts, so an empty /var/log left `pebble logs` empty for good

source common.sh

name=$(launch_rock journal --tmpfs /var/log "${BOOT_FLAGS[@]}")
trap 'dump_and_remove "$name"' EXIT

wait_ready "$name" 60 1
wait_logged "$name" 'systemd-journald\[[0-9]+\]: Journal started'
wait_logged "$name" 'systemd\[[0-9]+\]: Reached target multi-user\.target'
