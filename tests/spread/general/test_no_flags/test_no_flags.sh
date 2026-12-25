#!/usr/bin/env bash
# the container must not pretend that it is up if systemd can't run

source common.sh

name=$(launch_rock no_flags)
trap 'dump_and_remove "$name"' EXIT

# pebble exits with 10 for a failed service, or with 1 if it was still starting
[[ "$(timeout 60 docker wait "$name")" =~ ^(1|10)$ ]]
