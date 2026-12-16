#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 AERA | Erez Yaary
#
# The Gateway's Docker image for real (decided 6 Dec 2026: it is the
# Gateway, systemd and all): the container on the host's network with the
# compose file's settings, each service answering on its port as its own
# user, the Library and the admin pages, what is kept surviving a new
# container, a service that stops started again, nothing of a key or a
# password in the log; and then the same settings installed for real by
# aera-gateway on a Debian of the same release, and the two compared
# (tests/manifest.py): they must be the same. Translate runs its stand-in
# engine (no models in CI), ClaudeST its demo backend, mail towards
# servers that don't exist.
#
#   tests/docker.sh [IMAGE]       (default: built here, aera-gateway:test)
#
# On a spare computer with Docker and nothing on the services' ports: the
# containers are privileged (systemd).
set -euo pipefail
# (a grep that reads the whole log: grep -q would end docker logs early, and pipefail fail it)
cd "$(dirname "$0")/.."
IMAGE=${1:-}
NAME=aera-gateway-test
REF=aera-gateway-test-real
VOL=aera-gateway-test-data
LIB=$(mktemp -d)
fail() { echo "FAIL: $*" >&2; docker logs "$NAME" 2>&1 | tail -60 >&2 || true; exit 1; }
ok() { echo "ok: $*"; }
cleanup() {
  docker rm -f "$NAME" "$REF" >/dev/null 2>&1 || true
  docker volume rm "$VOL" >/dev/null 2>&1 || true
  rm -rf "$LIB" 2>/dev/null || sudo rm -rf "$LIB" 2>/dev/null || true
}
trap cleanup EXIT
cleanup
mkdir -p "$LIB"

if [ -z "$IMAGE" ]; then
  IMAGE=aera-gateway:test
  docker build --progress=plain -f docker/Dockerfile -t "$IMAGE" . >/tmp/aera-docker-build.log 2>&1 \
    || { tail -60 /tmp/aera-docker-build.log; exit 1; }
fi
SYSTEMD=(--privileged --cgroupns=host -v /sys/fs/cgroup:/sys/fs/cgroup:rw --tmpfs /run --tmpfs /run/lock)

start() {         # start [MORE docker run OPTIONS]
  docker run -d -t --name "$NAME" --network host "${SYSTEMD[@]}" -v "$VOL:/data" -v "$LIB:/srv/library" \
    -e AERA_SERVICES=all -e AERA_ALLOW=127.0.0.1 -e AERA_MAIL="imap.invalid smtp.invalid:587" \
    -e AERA_ARGS_TRANSLATE="--engine stand-in" -e AERA_LIBRARY=1 \
    -e CLAUDE_BACKEND=demo -e CLAUDE_SESSION_KEY=sk-test-Wilhelmina "$@" "$IMAGE" >/dev/null
}
settled() {       # the compose file's settings given to the installer
  local state=""
  for _ in $(seq 1 600); do
    state=$(docker exec "$NAME" systemctl is-active aera-gateway-docker 2>/dev/null || true)
    case "$state" in active) return 0 ;; failed) break ;; esac
    sleep 1
  done
  docker exec "$NAME" journalctl -u aera-gateway-docker --no-pager 2>&1 | tail -60 >&2 || true
  fail "the settings weren't applied ($state)"
}
waitport() {
  for _ in $(seq 1 60); do
    (exec 3<>"/dev/tcp/127.0.0.1/$1") 2>/dev/null && return 0
    sleep 1
  done
  fail "nothing answers on port $1"
}

echo "== the services, each on its port, under the container's systemd"
start -e AERA_DASH_PASSWORD=Fennimore-Cooper-1
settled
for p in 143 587 8180 2121 8280 8380 8480 8580 8680 8780 8980 2323 8888 8889; do waitport "$p"; done
ok "mail, dav, ftp, web, pdf, translate, radio, update, video, claude, the dashboard and its admin pages answer"
failed=$(docker exec "$NAME" systemctl list-units --failed --plain --no-legend || true)
[ -z "$failed" ] || fail "units failed: $failed"
for u in aera-word.socket aera-word-bg.socket webgate-pens.socket webgate-js.socket videogate-update.timer \
         translategate-langs.path dashgate-admin.path; do
  [ "$(docker exec "$NAME" systemctl is-active "$u")" = active ] || fail "$u isn't active"
done
ok "nothing failed; aera-word, aerapens, aerajsc, video's updates, translate's languages and the admin pages' units"
docker exec "$NAME" systemctl show -p ExecStart eftpgate | grep -q -- "--library /srv/library" \
  || fail "the Library isn't eftpgate's"
docker exec "$NAME" systemctl show -p ExecStart emailgate | grep -q -- "--allow 127.0.0.1" \
  || fail "mail's --allow"
ok "the settings: the Library in the mounted folder, the Atari's address"

python3 - <<'PY'
import socket, ssl, urllib.request
def get(url, **h):
    req = urllib.request.Request(url, headers=h)
    with urllib.request.urlopen(req, timeout=20) as r:
        return r.status, dict(r.getheaders()), r.read()
st, _, body = get("http://127.0.0.1:8180/")
assert st == 200 and b"ecalgate" in body, body
st, _, body = get("http://127.0.0.1:8380/version")
assert body.startswith(b"aerapdf "), body
st, _, body = get("http://127.0.0.1:8480/status")
assert body.startswith(b"translategate 1\nengine stand-in"), body
st, _, body = get("http://127.0.0.1:8580/version")
assert body.startswith(b"radiogate ") and b"ffmpeg none" not in body, body
st, _, body = get("http://127.0.0.1:8780/version")
assert body.startswith(b"videogate ") and b"ffmpeg none" not in body and not body.rstrip().endswith(b"yt-dlp none"), body
proxy = urllib.request.ProxyHandler({"http": "http://127.0.0.1:8280"})
op = urllib.request.build_opener(proxy)
with op.open("http://webgate/", timeout=20) as r:
    assert r.headers.get("X-Gateway-Translate") == "1"
with op.open("http://webgate/scripts", timeout=20) as r:
    assert r.read().startswith(b"aerajsc "), "no aerajsc"
s = socket.create_connection(("127.0.0.1", 2121), timeout=10)
assert s.recv(200).startswith(b"220 eftpgate"), "no eftpgate banner"
s.close()
ctx = ssl.create_default_context()
ctx.check_hostname, ctx.verify_mode = False, ssl.CERT_NONE      # (the Gateway's own certificate)
with urllib.request.urlopen("https://127.0.0.1:8889/", timeout=20, context=ctx) as r:
    assert b"password" in r.read().lower()
print("ok: dav, pdf, translate, radio, video (with yt-dlp), web (with aerajsc), ftp and the admin pages answer")
import json, time
for _ in range(20):
    st, _, body = get("http://127.0.0.1:8888/status.json")
    d = json.loads(body)
    svc = {s["key"]: s for s in d["services"]}
    if svc["dav"]["total"] >= 1 and svc["web"]["total"] >= 1:
        break
    time.sleep(1)
assert d["gateway"]["where"] == "container" and d["gateway"]["version"], d["gateway"]
assert all(svc[k]["state"] == "running" for k in ("mail", "dav", "ftp", "web", "pdf", "translate", "radio",
                                                  "update", "video", "backup", "net", "claude")), \
    [(k, s["state"]) for k, s in svc.items()]
assert svc["dav"]["total"] >= 1 and svc["web"]["total"] >= 1 and svc["ftp"]["total"] >= 1, \
    [(k, s["total"]) for k, s in svc.items()]
assert d["ataris"][0]["ip"] == "127.0.0.1", d["ataris"]
assert "imap.invalid" in d["settings"]["mail"], d["settings"]
st, h, body = get("http://127.0.0.1:8888/")
assert b"AERA-Gateway" in body and b"in a Docker container" in body
print("ok: the dashboard: every service running under systemd, the connections counted, in a Docker container")
PY

docker exec -i "$NAME" setpriv --reuid pdfgate --regid pdfgate --init-groups -- \
  /opt/aera-gateway/translateclient.py --to en <<<"Die Katze ist nicht da, und der Hund ist gut." | grep -q "en: DIE KATZE" \
  || fail "pdfgate's user can't use translategate's local socket"
ok "translategate's local socket, for pdfgate and webgate"

for u in emailgate ecalgate eftpgate webgate pdfgate translategate radiogate updategate videogate backupgate netgate dashgate claude-st; do
  [ "$(docker exec "$NAME" ps -o user= -C python3,python | grep -cx "$u" || true)" -ge 1 ] \
    || [ "$(docker exec "$NAME" systemctl show -p User --value "$u")" = "$u" ] || fail "$u isn't its own user"
done
docker exec "$NAME" ps -o user=,args= -C python3,python | grep -E '^root .*/opt/aera-gateway/' \
  && fail "a service runs as root"
ok "each service as its own user"

! docker logs "$NAME" 2>&1 | grep -c -e Wilhelmina -e Fennimore >/dev/null || fail "a key or a password is in the log"
docker exec "$NAME" grep -q "^CLAUDE_SESSION_KEY=sk-test-Wilhelmina$" /etc/claude-st/claude-st.env \
  || fail "the session key wasn't kept"
docker exec "$NAME" stat -c '%a %U:%G' /data/claude-st/etc/claude-st.env | grep -q "^640 root:claude-st$" \
  || fail "ClaudeST's settings are open to others"
docker logs "$NAME" 2>&1 | grep -c "translategate: local de>en 200" >/dev/null || fail "the services' log isn't the container's"
ok "ClaudeST's key kept in /data, never in the log; the journal in docker logs"

echo "== the same settings, installed for real by aera-gateway on Debian trixie: the two are the same"
docker build -q -t aera-gateway-test-real - >/dev/null <<'EOF'
FROM debian:trixie
ENV container=docker
RUN apt-get update -qq && DEBIAN_FRONTEND=noninteractive apt-get install -y -qq --no-install-recommends \
        systemd systemd-sysv python3 iproute2 procps ca-certificates openssl hostname passwd \
    && rm -rf /var/lib/apt/lists/*
STOPSIGNAL SIGRTMIN+3
CMD ["/sbin/init"]
EOF
docker run -d --name "$REF" "${SYSTEMD[@]}" -v "$PWD:/src:ro" aera-gateway-test-real >/dev/null
for _ in $(seq 1 60); do
  case "$(docker exec "$REF" systemctl is-system-running 2>/dev/null || true)" in running|degraded) break ;; esac
  sleep 1
done
docker exec "$REF" bash -c '
set -e
cp -a /src /aera && cd /aera
rm -rf pdf/build pens/build jsc/build pdf/aerapdf pdf/pdftext pdf/pdfedit pens/aerapens jsc/aerajsc
export DEBIAN_FRONTEND=noninteractive MAKEFLAGS=-j$(nproc)
ag=gateway/aera-gateway
$ag install translate --engine stand-in --allow 127.0.0.1
$ag install all --allow 127.0.0.1 --mail imap.invalid smtp.invalid:587
$ag install ftp --library /srv/library
echo Fennimore-Cooper-1 | $ag install dash --password
$ag install claude --network --atari 127.0.0.1 --backend demo
' >/tmp/aera-real-install.log 2>&1 || { tail -60 /tmp/aera-real-install.log; fail "the real install"; }
docker exec "$REF" systemctl restart dashgate     # (its counts, as the image's: none yet)
sleep 3
docker exec -i "$NAME" python3 - <tests/manifest.py >/tmp/aera-manifest-image.txt
docker exec -i "$REF" python3 - <tests/manifest.py >/tmp/aera-manifest-real.txt
[ "$(wc -l </tmp/aera-manifest-real.txt)" -gt 200 ] || fail "the real install's manifest is short"
diff -u /tmp/aera-manifest-real.txt /tmp/aera-manifest-image.txt || fail "the image isn't what a real install is"
ok "the image is a real install: $(grep -c '^unit ' /tmp/aera-manifest-image.txt) unit lines, \
$(grep -c '^port ' /tmp/aera-manifest-image.txt) ports, $(grep -c '^user ' /tmp/aera-manifest-image.txt) users, \
$(grep -c '^file ' /tmp/aera-manifest-image.txt) files, the same"
docker rm -f "$REF" >/dev/null

echo "== a new container keeps /data"
docker exec "$NAME" sh -c 'echo "[sftp.example]:22 ssh-ed25519 AAAA" > /var/lib/eftpgate/known_hosts'
docker rm -f "$NAME" >/dev/null
start
settled
waitport 2121
waitport 8889
docker exec "$NAME" grep -q "sftp.example" /var/lib/eftpgate/known_hosts || fail "known_hosts was lost"
docker exec "$NAME" grep -q "^CLAUDE_SESSION_KEY=sk-test-Wilhelmina$" /etc/claude-st/claude-st.env \
  || fail "the key was lost"
ok "the SSH host keys, ClaudeST's key and the admin pages' password kept"

echo "== a service that stops starts again"
docker exec "$NAME" systemctl kill -s KILL radiogate
sleep 8
waitport 8580
ok "radiogate started again"

echo "== a restart of the same container: the settings as they were"
docker restart -t 30 "$NAME" >/dev/null
settled
docker exec "$NAME" journalctl -b -u aera-gateway-docker --no-pager | grep -q "nothing to do" \
  || fail "the settings were applied again"
waitport 8888
ok "the same settings aren't installed again"

docker stop -t 30 "$NAME" >/dev/null
# (systemd halts: every service stopped, then "Halting system."; in a container it says so with 130)
docker logs "$NAME" 2>&1 | grep -c "Halting system" >/dev/null || fail "it didn't stop cleanly"
ok "stopped cleanly"
echo "All good."
