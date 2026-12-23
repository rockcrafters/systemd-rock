ARG BASE
FROM $BASE
COPY --from=busybox:musl /bin/busybox /usr/local/bin/
COPY environment-generator /etc/systemd/system-environment-generators/generated
COPY generator /etc/systemd/system-generators/generated
