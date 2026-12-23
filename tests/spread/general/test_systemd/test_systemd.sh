#!/usr/bin/env bash
# build on the systemd rock as a user would, with one enabled unit copied in.
# systemd has to start it at boot, restart it when it dies and stop it with the
# container.

source common.sh

# the rock has no shell. what runs in here comes from the image on top of it
rock=$(docker create "$SYSTEMD_IMAGE:latest")
docker export "$rock" | tar t > files.txt
docker rm "$rock"
grep -qx 'usr/lib/systemd/systemd' files.txt
if grep -E '(^|/)(ba|da|z|k)?sh$' files.txt; then exit 1; fi

IMAGE=spread-test-systemd-app
docker build --build-arg "BASE=$SYSTEMD_IMAGE:latest" -t "$IMAGE:latest" .

name=$(launch_rock systemd "${BOOT_FLAGS[@]}")
trap 'dump_and_remove "$name"' EXIT

wait_ready "$name" 60 1

[ "$(docker exec "$name" systemctl is-system-running)" = running ]
docker exec "$name" systemctl --version | grep -qE "^systemd ${SYSTEMD_VERSION%-*} "

# journald and dbus are alive inside the namespace
docker exec "$name" journalctl -b --no-pager -n 3 | grep -q .
docker exec "$name" dbus-send --system --print-reply --dest=org.freedesktop.DBus \
    /org/freedesktop/DBus org.freedesktop.DBus.NameHasOwner string:org.freedesktop.systemd1 |
    grep -q 'boolean true'

# what a unit prints reaches pebble, and so does the journal from before it
wait_logged "$name" 'busybox\[[0-9]+\]: hello from the app'
wait_logged "$name" 'systemd-journald\[[0-9]+\]: Journal started'

# the unit came up with the boot, and comes back after a kill
function app_pid() { docker exec "$name" systemctl show app.service -p MainPID --value; }
[ "$(docker exec "$name" systemctl is-active app.service)" = active ]
before=$(app_pid)
docker exec "$name" systemctl kill -s KILL app.service
for ((i = 0; i < 20; i++)); do
    after=$(app_pid)
    [ "$after" != 0 ] && [ "$after" != "$before" ] && break
    sleep 0.5
done
[ "$after" != 0 ] && [ "$after" != "$before" ]

# REGRESSION: with pebble in the root cgroup systemd could not turn controllers
# on, and dropped limits without a word
docker exec "$name" systemctl set-property --runtime app.service MemoryMax=20M
[ "$(docker exec "$name" busybox cat /sys/fs/cgroup/system.slice/app.service/memory.max)" = 20971520 ]

# REGRESSION: booting raised the host's fs.nr_open. comparing it before and after
# is no good, since a host which runs systemd has it at the max already
sysctl=/proc/$(docker exec "$name" busybox cat /sys/fs/cgroup/system.slice/app.service/cgroup.procs)/root/proc/sys/fs/nr_open
docker exec "$name" busybox test -r "$sysctl"
if docker exec "$name" busybox dd if="$sysctl" of="$sysctl"; then exit 1; fi

# a package upgrade re-executes systemd, which has to come back as pid 1 and
# keep its units
before=$(app_pid)
docker exec "$name" systemctl daemon-reexec
wait_ready "$name" 20 0.5
[ "$(app_pid)" = "$before" ]

# the unit is stopped with the container, not killed
docker exec "$name" busybox test ! -e /var/log/app-stopped
docker stop -t 30 "$name"
[ "$(docker inspect "$name" --format '{{.State.ExitCode}}')" = 0 ]
docker cp "$name:/var/log/app-stopped" - > /dev/null
