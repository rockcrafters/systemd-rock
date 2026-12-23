ARG BASE
FROM $BASE
COPY --from=busybox:musl /bin/busybox /usr/local/bin/
COPY app.service /etc/systemd/system/
RUN ["systemctl", "enable", "app.service"]
