ARG BASE
FROM $BASE
COPY app.service /etc/systemd/system/
RUN systemctl enable app.service
