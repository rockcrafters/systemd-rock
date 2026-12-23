#!/usr/bin/env bash
# PrivateTmp= and friends need SYS_ADMIN, which also has to be enough to boot
# without writable-cgroups and a tmpfs on /run

source common.sh

name=$(launch_rock sandbox "${SANDBOX_FLAGS[@]}")
trap 'dump_and_remove "$name"' EXIT
wait_ready "$name" 60 1

docker exec -i "$name" sh -c 'cat > /run/systemd/system/sandboxed.service' <<'EOF'
[Service]
Type=oneshot
RemainAfterExit=yes
DynamicUser=yes
PrivateTmp=yes
ExecStart=touch /var/tmp/private
EOF
docker exec "$name" systemctl daemon-reload
docker exec "$name" systemctl start sandboxed.service
docker exec "$name" test ! -e /var/tmp/private
