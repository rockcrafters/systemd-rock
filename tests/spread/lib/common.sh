# Set bash options
set -eux

# enough to boot systemd, and what unit sandboxing takes. see the readme
BOOT_FLAGS=(--security-opt writable-cgroups=true --tmpfs /run)
SANDBOX_FLAGS=(--cap-add SYS_ADMIN --security-opt apparmor=unconfined)

function launch_rock() {
    # launch_rock NAME [docker run flags...]: the systemd rock, or $IMAGE
    local name="test_systemd_$1"; shift
    docker rm -f "$name" &>/dev/null || true
    docker run -d --name "$name" "$@" "${IMAGE:-$SYSTEMD_IMAGE}:latest" > /dev/null
    echo "$name"
}

function wait_ready() {
    # wait_ready NAME [tries] [nap]: systemd finished booting
    local name="$1" tries="${2:-60}" nap="${3:-2}" i
    for ((i = 0; i < tries; i++)); do
        if docker exec "$name" systemctl is-active default.target 2>/dev/null; then
            return 0
        fi
        sleep "$nap"
    done
    printf 'timed out waiting for systemd in %s\n' "$name" >&2
    docker logs "$name" 2>&1 | tail -40 || true
    docker exec "$name" pebble logs systemd 2>&1 | tail -40 || true
    return 1
}

function wait_logged() {
    # wait_logged NAME PATTERN [tries] [nap]: PATTERN shows up in `pebble logs`
    local name="$1" pattern="$2" tries="${3:-20}" nap="${4:-0.5}" i
    for ((i = 0; i < tries; i++)); do
        if docker exec "$name" pebble logs -n all journal | grep -qE "$pattern"; then
            return 0
        fi
        sleep "$nap"
    done
    printf 'no %s in the pebble logs of %s\n' "$pattern" "$name" >&2
    return 1
}

function dump_and_remove() {
    # dump_and_remove NAME: for EXIT traps
    local name="$1"
    docker logs "$name" 2>&1 | tail -30 || true
    docker exec "$name" pebble logs systemd 2>&1 | tail -20 || true
    docker exec "$name" systemctl --failed --no-pager --plain 2>/dev/null || true
    docker rm --force "$name" &>/dev/null || true
}
