# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 AERA | Erez Yaary
#
# The Gateway in a Docker container, as it is on a Raspberry Pi (decided
# 6 Dec 2026): systemd runs in it, and every service was installed by
# `aera-gateway install all`, the installer's own recipes, from this
# copy. The container is privileged (systemd). At its first start,
# docker/aera-gateway-docker gives the compose file's settings to the
# installer, service by service. Built from the repository's root:
#
#   docker build -f docker/Dockerfile -t aera-gateway .
#   docker build -f docker/Dockerfile --build-arg BROWSER=1 -t aera-gateway:browser .
#
# Linux arm64 (a 64-bit Raspberry Pi OS) and amd64. docker/compose.yml runs
# it; docs/DOCKER.md says how, and on which systems. tests/docker.sh checks
# that it is what a real install is.

FROM debian:trixie
ARG BROWSER=0
ENV container=docker LANG=C.UTF-8

# systemd, and what a Raspberry Pi OS has that the installer uses
RUN apt-get update -qq && DEBIAN_FRONTEND=noninteractive apt-get install -y -qq --no-install-recommends \
        systemd systemd-sysv python3 iproute2 procps ca-certificates openssl hostname passwd \
    && rm -rf /var/lib/apt/lists/*

# this copy, where the installer finds pdf/, pens/ and jsc/ beside it
COPY gateway /opt/aera-gateway-src/gateway
COPY pdf /opt/aera-gateway-src/pdf
COPY pens /opt/aera-gateway-src/pens
COPY jsc /opt/aera-gateway-src/jsc

# every service, as `install all` sets them up on a Pi (mail at the first
# start, with the provider's servers); Samba's share isn't (docs/DOCKER.md)
RUN export AERA_GATEWAY_IMAGE=1 DEBIAN_FRONTEND=noninteractive MAKEFLAGS="-j$(nproc)" \
    && rm -f /opt/aera-gateway-src/pdf/aerapdf /opt/aera-gateway-src/pdf/pdftext \
        /opt/aera-gateway-src/pdf/pdfedit /opt/aera-gateway-src/pens/aerapens /opt/aera-gateway-src/jsc/aerajsc \
    && ln -s /opt/aera-gateway-src/gateway/aera-gateway /usr/local/sbin/aera-gateway \
    && aera-gateway install all $([ "$BROWSER" = 1 ] && echo --browser) \
    && mkdir -p /srv/library \
    && apt-get clean && rm -rf /var/lib/apt/lists/* /root/.cache /tmp/*

# what a container has that a Pi hasn't: /data, the compose file's settings
# at its first start, the journal as its output (docker logs)
COPY --chmod=755 docker/aera-gateway-docker /usr/local/sbin/aera-gateway-docker
COPY --chmod=644 docker/aera-gateway-data.service docker/aera-gateway-docker.service \
     docker/aera-gateway-log.service /etc/systemd/system/
# (and nothing of the host's touched from the privileged container: its
# kernel modules, its kernel's settings, its network's on the host's network)
RUN SYSTEMD_OFFLINE=1 systemctl enable aera-gateway-data aera-gateway-docker aera-gateway-log \
    && SYSTEMD_OFFLINE=1 systemctl mask console-getty.service getty.target systemd-logind.service \
        systemd-firstboot.service systemd-modules-load.service systemd-sysctl.service systemd-binfmt.service \
        proc-sys-fs-binfmt_misc.automount

VOLUME /data
# mail 143 587 110, dav 8180, ftp 2121 and 30000-30099, web 8280, pdf 8380,
# translate 8480, radio 8580, update 8680, video 8780 (and UDP), backup 8980,
# net 8799 (UDP and TCP), ClaudeST 2323, the
# dashboard 8888 and its admin pages 8889
EXPOSE 143 587 110 8180 2121 30000-30099 8280 8380 8480 8580 8680 8780 8780/udp 8980 8799 8799/udp 2323 8888 8889
STOPSIGNAL SIGRTMIN+3
CMD ["/sbin/init"]
