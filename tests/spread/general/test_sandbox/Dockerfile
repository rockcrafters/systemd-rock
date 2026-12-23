ARG BASE
FROM $BASE
COPY --from=busybox:musl /bin/busybox /usr/local/bin/
COPY sandboxed.service /etc/systemd/system/
