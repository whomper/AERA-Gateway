#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 AERA | Erez Yaary
# aera-gateway on a real computer with systemd (CI's runner, or a spare
# Pi that runs none of the gateways yet): it takes over what the apps'
# own installers set up, with their settings; goes back to the old
# gateway when the new one can't start; installs fresh and removes; and
# its claude recipe leaves what ClaudeST's own pi/install.sh left.
#
#   sudo tests/systemd.sh            (needs the network: it fetches the apps)
set -euo pipefail
GW=$(cd "$(dirname "$0")/../gateway" && pwd)
W=$(mktemp -d)
fail() { echo "FAIL: $*" >&2; exit 1; }
ok() { echo "ok: $*"; }
# grep -q at a pipe's end reads only to its match: the program before it may
# then die of SIGPIPE, and pipefail fail the check that found what it sought;
# grepq reads it all
grepq() { grep "$@" >/dev/null; }
running() { systemctl is-active --quiet "$1" || { journalctl -u "$1" -n 20 --no-pager; fail "$1 isn't running"; }; }
listens() { ss -ltn "( sport = :$1 )" | grepq LISTEN || fail "nothing listens on port $1"; }
unit_has() { grep -q -- "$2" "/etc/systemd/system/$1.service" || { cat "/etc/systemd/system/$1.service"; fail "$1: no '$2'"; }; }

[ "$(id -u)" = 0 ] || fail "run it with sudo"
for repo in EMail:v1.30 ECal:v1.97 EFTP:v1.31 ClaudeST:v1.34; do
  git clone -q --depth 1 --branch "${repo#*:}" "https://github.com/whomper/${repo%:*}" "$W/${repo%:*}" 2>/dev/null
done

echo "== The apps' own installers, as a Pi has them today"
"$W/EMail/gateway/install.sh" --ports 2143,2587,2110 imap.invalid smtp.invalid:587
"$W/ECal/gateway/install.sh" --allow-local
"$W/EFTP/gateway/install.sh" --allow 127.0.0.1
mkdir -p /var/lib/eftpgate
echo "[sftp.example]:22 ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIOMqqnkVzrm0SdG6UOoqKLsabgH5C9okWi0dh2l9GKJl" \
  > /var/lib/eftpgate/known_hosts
cp /var/lib/eftpgate/known_hosts "$W/known_hosts"
"$GW/aera-gateway" status

echo "== update takes them over"
"$GW/aera-gateway" update
"$GW/aera-gateway" status
for s in emailgate ecalgate eftpgate; do
  running $s
  [ ! -e /usr/local/bin/$s.py ] || fail "/usr/local/bin/$s.py is still there"
  unit_has $s "^ExecStart=/usr/bin/python3 /opt/aera-gateway/$s.py "
done
unit_has emailgate "-v --ports 2143,2587,2110 imap.invalid smtp.invalid:587$"
unit_has ecalgate "--port 8180 --allow-local$"
unit_has eftpgate "--port 2121 --pasv-ports 30000-30099 --allow 127.0.0.1$"
cmp /var/lib/eftpgate/known_hosts "$W/known_hosts" || fail "the remembered SSH keys changed"
# the Library is off unless asked for (install ftp --library): an update adds none of it
! grep -q -- "--library" /etc/systemd/system/eftpgate.service || fail "an update turned the Library on"
! grep -q ReadWritePaths /etc/systemd/system/eftpgate.service || fail "an update made a folder writable"
[ ! -e /var/lib/eftpgate/library.db ] && [ ! -e /etc/aera-gateway/library-password ] || \
  fail "an update left the Library's files"
python3 - <<'PY'
import socket, urllib.request

def first_line(port):
    with socket.create_connection(("127.0.0.1", port), timeout=30) as s:
        return s.makefile("rb").readline().decode()

line = first_line(2143)
assert line.startswith("* BYE emailgate: can't reach imap.invalid:993"), line
line = first_line(2121)
assert line.startswith("220 eftpgate 1.1:"), line
page = urllib.request.urlopen("http://127.0.0.1:8180/", timeout=30).read().decode()
assert page.startswith("ecalgate 1.1 is running"), page
print("ok: the new gateways answer")
PY

echo "== A change; and the old one back when the new one can't start"
"$GW/aera-gateway" install dav --port 8181 --no-allow-local
unit_has ecalgate "--port 8181$"
listens 8181
python3 -m http.server --bind 127.0.0.1 8182 >/dev/null 2>&1 &
BLOCKER=$!
sleep 1
if "$GW/aera-gateway" install dav --port 8182; then fail "it took a port another program has"; fi
kill $BLOCKER
unit_has ecalgate "--port 8181$"
running ecalgate
listens 8181
ok "the one before runs again"

echo "== Removing, and installing afresh"
"$GW/aera-gateway" remove ftp
[ -e /var/lib/eftpgate/known_hosts ] || fail "remove took the remembered SSH keys"
"$GW/aera-gateway" remove dav
"$GW/aera-gateway" remove mail
[ ! -e /opt/aera-gateway ] || fail "/opt/aera-gateway is left after the last one"
"$GW/aera-gateway" install mail imap.invalid smtp.invalid pop.invalid
"$GW/aera-gateway" install dav
"$GW/aera-gateway" install ftp --allow 127.0.0.1 -v
"$GW/aera-gateway" install web
for s in emailgate ecalgate eftpgate webgate; do running $s; done
for p in 143 587 110 8180 2121 8280; do listens $p; done
python3 - <<'PY'
import urllib.request
page = urllib.request.urlopen("http://127.0.0.1:8280/", timeout=30).read().decode()
assert page.startswith("webgate ") and "is running" in page, page
print("ok: webgate answers")
PY
unit_has eftpgate "--port 2121 --pasv-ports 30000-30099 --allow 127.0.0.1 -v$"
[ ! -e /var/lib/eftpgate/library.db ] && [ ! -e /etc/aera-gateway/library-password ] || \
  fail "a plain install ftp set the Library up"
python3 - <<'PY'
import ftplib
f = ftplib.FTP()
f.connect("127.0.0.1", 2121, timeout=30)
try:
    f.login("library", "x")
    raise SystemExit("FAIL: a Library without --library")
except ftplib.error_perm as e:
    assert "isn't set up" in str(e), e
print("ok: no Library unless asked for")
PY
# the old way in, from an app's copy of gateway/
cp -r "$GW/." "$W/EMail/gateway/"
"$W/EMail/gateway/install.sh" --remove
[ ! -e /etc/systemd/system/emailgate.service ] || fail "EMail's install.sh --remove left emailgate"
"$GW/aera-gateway" remove dav
"$GW/aera-gateway" remove ftp
"$GW/aera-gateway" remove web
[ ! -e /opt/aera-gateway ] || fail "/opt/aera-gateway is left after the last one"
ok "fresh installs"

echo "== web --browser: the Pi's browser, out through webgate only"
# Ubuntu's Chromium is a snap: a stand-in that notes how it was started
# (EWeb's own tests drive a real one); Xvfb, xdotool and Pillow are real
cat > /usr/local/bin/chromium <<'SH'
#!/bin/sh
printf '%s\n' "$@" > /var/lib/webgate/chromium-args
exec sleep infinity
SH
chmod 755 /usr/local/bin/chromium
printf 'MemTotal:         948304 kB\n' > "$W/meminfo"
mount --bind "$W/meminfo" /proc/meminfo
if "$GW/aera-gateway" install web --browser; then umount /proc/meminfo; fail "--browser on a 1 GB Pi"; fi
umount /proc/meminfo
[ ! -e /etc/systemd/system/webgate.service ] || fail "a refused --browser left webgate"
"$GW/aera-gateway" install web --browser
sleep 3
for s in webgate webgate-screen webgate-browser; do running $s; done
listens 8280
listens 8281
unit_has webgate "--port 8280 --browser$"
unit_has webgate "^Environment=DISPLAY=:99$"
# (2 Jan 2027) the cookie socket for the Gateway's broker: webgate's, the group aera-share's; nothing is held at first
unit_has webgate "^SupplementaryGroups=aera-share"
unit_has webgate "^RuntimeDirectory=webgate"
unit_has webgate "^LimitCORE=0"
[ "$(stat -c '%a %U %G' /run/webgate/share.sock)" = "660 webgate aera-share" ] || fail "webgate's cookie socket isn't webgate:aera-share 0660"
python3 - <<'PY' || fail "webgate's cookie socket didn't answer as agreed"
import socket
def ask(line):
    c = socket.socket(socket.AF_UNIX); c.settimeout(5); c.connect("/run/webgate/share.sock"); c.sendall(line)
    out = b""
    while True:
        d = c.recv(100)
        if not d:
            return out
        out += d
assert ask(b"held\n") == b"ok 0\n", "held"
assert ask(b"cookies youtube.com\n") == b"refused\n", "an unlisted site"
assert ask(b"forget youtube.com\n") == b"none\n", "forget"
PY
[ "$(sudo -u webgate DISPLAY=:99 xdotool getdisplaygeometry)" = "1280 3072" ] || fail "no screen for the browser"
grep -qx -- "--proxy-server=http://127.0.0.1:8281" /var/lib/webgate/chromium-args || fail "the browser doesn't go through webgate"
grep -qx -- "--load-extension=/opt/aera-gateway/webgate-ext" /var/lib/webgate/chromium-args || fail "no webgate-ext"
grep -qx -- "--host-resolver-rules=MAP \* ~NOTFOUND, EXCLUDE 127.0.0.1" /var/lib/webgate/chromium-args \
  || fail "the browser resolves names itself"
grep -qx -- "--disable-quic" /var/lib/webgate/chromium-args || fail "the browser may use QUIC"
[ -e /opt/aera-gateway/webgate-ext/manifest.json ] || fail "webgate-ext isn't in /opt"
python3 - <<'PY'
import socket, urllib.error, urllib.request
# what the browser asks of webgate: a page at home, and a tunnel to one
o = urllib.request.build_opener(urllib.request.ProxyHandler({"http": "http://127.0.0.1:8281"}))
try:
    o.open("http://127.0.0.1:8180/", timeout=30)
    raise SystemExit("the browser's proxy let a page at home through")
except urllib.error.HTTPError as e:
    assert e.code == 403 and e.read().startswith(b"webgate: won't connect to the local network"), e
s = socket.create_connection(("127.0.0.1", 8281), timeout=30)
s.sendall(b"CONNECT localhost:8180 HTTP/1.1\r\nHost: localhost\r\n\r\n")
answer = s.recv(4096)
assert answer.startswith(b"HTTP/1.1 403"), answer
print("ok: the browser's way out keeps to the home-network rule")
PY
"$GW/aera-gateway" update
unit_has webgate "--browser$"
running webgate-browser
# the browser's disk kept small (decided 19 Dec 2026): a sweep before each start, a nightly restart
unit_has webgate-browser "--disk-cache-size=268435456"
systemctl is-enabled --quiet webgate-care.timer || fail "the browser's nightly sweep isn't enabled"
journalctl -u webgate-browser --no-pager | grepq "webgatecare: removed" || fail "the browser started without its sweep"
"$GW/aera-gateway" install web --no-browser
[ ! -e /etc/systemd/system/webgate-browser.service ] || fail "--no-browser left the browser"
"$GW/aera-gateway" install web --browser
[ -f /etc/systemd/journald.conf.d/aera-gateway.conf ] || fail "the log's cap isn't there"
"$GW/aera-gateway" remove web
[ ! -f /etc/systemd/journald.conf.d/aera-gateway.conf ] || [ -e /etc/systemd/system/ecalgate.service ] || \
  fail "the log's cap outlived the last gateway"
for u in webgate webgate-screen webgate-browser webgate-care; do
  [ ! -e /etc/systemd/system/$u.service ] || fail "remove web left $u"
done
[ ! -e /etc/systemd/system/webgate-care.timer ] || fail "remove web left the nightly sweep's timer"
rm /usr/local/bin/chromium
ok "web --browser"

echo "== web: pictures as the Atari's pens, by aerapens behind its socket"
"$GW/aera-gateway" install web --allow-local
systemctl is-active --quiet webgate-pens.socket || fail "aerapens' socket isn't listening"
[ -x /opt/aera-gateway-pens/aerapens ] || fail "aerapens wasn't built"
[ -z "$(git -C "$GW/.." status --porcelain --ignored pens)" ] || fail "the build left files in the copy"
sleep 2
journalctl -u webgate --no-pager | grepq "webgate: pictures as pens by aerapens [0-9a-f]\{12\} v" \
  || { journalctl -u webgate -n 20 --no-pager; fail "webgate didn't find aerapens"; }
mkdir -p "$W/pics"
python3 - "$W/pics" <<'PY'
import sys
from PIL import Image
d = sys.argv[1]
Image.new("RGB", (1200, 800), (200, 120, 40)).save(d + "/photo.jpg", quality=90)
Image.new("RGB", (5000, 4000), (10, 200, 90)).save(d + "/huge.png")    # 20 MP: over aerapens' 16
PY
python3 -m http.server --bind 127.0.0.1 --directory "$W/pics" 8099 >/dev/null 2>&1 &
PICS=$!
sleep 1
python3 - <<'PY'
import http.client, zlib
st16 = bytes(range(48))
def ask(method, url, headers=None, body=None):
    c = http.client.HTTPConnection("127.0.0.1", 8280, timeout=60)
    c.request(method, url, body=body, headers=headers or {})
    r = c.getresponse()
    return r, r.read()
r, _ = ask("POST", "http://webgate/palette", body=st16)
crc = r.getheader("X-Gateway-Palette")
assert r.status == 204 and crc == "%08x" % zlib.crc32(st16), (r.status, crc)
want = {"X-Gateway-Picture": "fit=600; size=300x200; pens=16; pal=%s; ed=lj" % crc}
r, data = ask("GET", "http://127.0.0.1:8099/photo.jpg", want)
assert r.getheader("Content-Type") == "application/x-aera-pens", (r.getheaders(), data[:80])
assert r.getheader("X-Gateway-Pens").startswith("aerapens "), r.getheaders()
assert data[:4] == b"EWPN" and len(data) == 20 + 150 * 200, (data[:20], len(data))
print("ok: a photo as the Atari's pens, by", r.getheader("X-Gateway-Pens"))
want["X-Gateway-Picture"] = "fit=600; pens=16; pal=%s; ed=lj" % crc
r, data = ask("GET", "http://127.0.0.1:8099/huge.png", want)
assert r.status == 200 and r.getheader("Content-Type") in ("image/jpeg", "image/png"), r.getheaders()
assert r.getheader("X-Gateway-Pens") is None
print("ok: a 20-megapixel picture beyond aerapens comes as", r.getheader("Content-Type"))
PY
kill $PICS
# aerapens' own limits, as its unit sets them
[ "$(systemctl show -p LimitAS --value 'webgate-pens@x.service')" = 67108864 ] || fail "aerapens' memory isn't limited"
[ "$(systemctl show -p PrivateNetwork --value 'webgate-pens@x.service')" = yes ] || fail "aerapens has a network"
"$GW/aera-gateway" remove web
[ ! -e /etc/systemd/system/webgate-pens.socket ] || fail "remove web left aerapens' socket"
[ ! -e /opt/aera-gateway-pens ] || fail "remove web left aerapens"
command -v cc >/dev/null || fail "remove web took gcc"
ok "web: pens"

echo "== web: scripts compiled for EWeb, by aerajsc behind its socket"
"$GW/aera-gateway" install web --allow-local
systemctl is-active --quiet webgate-js.socket || fail "aerajsc's socket isn't listening"
[ -x /opt/aera-gateway-jsc/aerajsc ] || fail "aerajsc wasn't built"
[ -z "$(git -C "$GW/.." status --porcelain --ignored jsc)" ] || fail "the build left files in the copy"
sleep 2
TAG=$(journalctl -u webgate --no-pager | sed -n 's/.*webgate: scripts compiled by aerajsc //p' | tail -1)
[ -n "$TAG" ] || { journalctl -u webgate -n 20 --no-pager; fail "webgate didn't find aerajsc"; }
mkdir -p "$W/js"
python3 -c "print('var a = /x+/.test(\'xx\');\n' * 200)" > "$W/js/a.js"
echo "var = ;" > "$W/js/bad.js"
python3 -m http.server --bind 127.0.0.1 --directory "$W/js" 8099 >/dev/null 2>&1 &
JS=$!
sleep 1
python3 - "$TAG" <<'PY'
import http.client, sys
tag = sys.argv[1]
def ask(url, headers):
    c = http.client.HTTPConnection("127.0.0.1", 8280, timeout=60)
    c.request("GET", url, headers=headers)
    r = c.getresponse()
    return r, r.read()
r, data = ask("http://127.0.0.1:8099/a.js", {"X-Gateway-Script": tag})
assert r.getheader("Content-Type") == "application/x-eweb-qjs", (r.getheaders(), data[:80])
assert data.startswith(("EWQJS %s\n" % tag).encode()), data[:80]
print("ok: a script compiled for EWeb,", len(data), "bytes")
r, data = ask("http://127.0.0.1:8099/bad.js", {"X-Gateway-Script": tag})
assert r.getheader("X-Gateway-Script") is None and data == b"var = ;\n", (r.getheaders(), data)
r, data = ask("http://127.0.0.1:8099/a.js", {"X-Gateway-Script": "another"})
assert r.getheader("X-Gateway-Script") is None and data.startswith(b"var a"), r.getheaders()
print("ok: one that doesn't compile, and one for another QuickJS, as they came")
PY
kill $JS
[ "$(systemctl show -p PrivateNetwork --value 'webgate-js@x.service')" = yes ] || fail "aerajsc has a network"
grep -qx "MaxConnections=2" /etc/systemd/system/webgate-js.socket || fail "aerajsc's socket takes more than 2 at once"
# an update with the same jsc/ keeps the aerajsc built from it
"$GW/aera-gateway" update > "$W/update.out" 2>&1 || { cat "$W/update.out"; fail "update after scripts"; }
! grep -q "Building aerajsc" "$W/update.out" || fail "the same jsc/ built again"
systemctl is-active --quiet webgate-js.socket || fail "aerajsc's socket isn't listening after the update"
ok "the same aerajsc kept"
"$GW/aera-gateway" remove web
[ ! -e /etc/systemd/system/webgate-js.socket ] || fail "remove web left aerajsc's socket"
[ ! -e /opt/aera-gateway-jsc ] || fail "remove web left aerajsc"
ok "web: scripts"

echo "== pdf: pdfgate and aerapdf, built from pdf/ (EPDF's converter)"
dpkg-query -W -f='${Package}\n' | sort > "$W/debs-before"
"$GW/aera-gateway" install pdf --allow 127.0.0.1 > "$W/pdf.out" 2>&1 || { cat "$W/pdf.out"; fail "install pdf"; }
dpkg-query -W -f='${Package}\n' | sort | comm -13 "$W/debs-before" - > "$W/debs-new"
echo "LibreOffice, its fonts and what they need: $(wc -l < "$W/debs-new") packages," \
  "$(xargs dpkg-query -W -f='${Installed-Size}\n' < "$W/debs-new" | awk '{s += $1} END {printf "%d MB", s / 1024}')" \
  "installed ($(. /etc/os-release; echo "$PRETTY_NAME"))"
grep -q "Building aerapdf" "$W/pdf.out" || fail "aerapdf wasn't built"
running pdfgate
listens 8380
unit_has pdfgate "^ExecStart=/usr/bin/python3 /opt/aera-gateway/pdfgate.py --port 8380 --allow 127.0.0.1$"
unit_has pdfgate "^User=pdfgate"
[ -x /opt/aera-gateway-pdf/aerapdf ] || fail "no aerapdf in /opt/aera-gateway-pdf"
[ -z "$(git -C "$GW/.." status --porcelain --ignored pdf)" ] || fail "the build left files in the copy"
python3 "$GW/../tests/pdf/small-pdf.py" "$W/Wilhelmina.pdf" 3
/opt/aera-gateway-pdf/aerapdf --fonts /opt/aera-gateway-pdf/fonts "$W/Wilhelmina.pdf" "$W/direct.pdf" > /dev/null
/opt/aera-gateway-pdf/aerapdf --fonts /opt/aera-gateway-pdf/fonts --keep-original "$W/Wilhelmina.pdf" "$W/kept.pdf" > /dev/null
python3 - "$W" <<'PY'
import socket, sys
w = sys.argv[1]
def ask(req):
    s = socket.create_connection(("127.0.0.1", 8380), timeout=120)
    s.sendall(req)
    out = b""
    while True:
        b = s.recv(65536)
        if not b:
            return out
        out += b
r = ask(b"GET /version HTTP/1.0\r\n\r\n")
assert b"\r\n\r\naerapdf " in r, r
pdf = open(w + "/Wilhelmina.pdf", "rb").read()
r = ask(b"POST /convert?name=Wilhelmina.pdf HTTP/1.1\r\nHost: x\r\nContent-Length: %d\r\n\r\n" % len(pdf) + pdf)
at = r.rfind(b"HTTP/1.1 200")
assert at >= 0, r[:300]
head, _, body = r[at:].partition(b"\r\n\r\n")
assert body == open(w + "/direct.pdf", "rb").read(), (head, len(body))
r = ask(b"POST /convert?keep=1&name=Wilhelmina.pdf HTTP/1.1\r\nHost: x\r\nContent-Length: %d\r\n\r\n" % len(pdf) + pdf)
at = r.rfind(b"HTTP/1.1 200")
assert at >= 0, r[:300]
head, _, body = r[at:].partition(b"\r\n\r\n")
assert b"/Original" in body and body == open(w + "/kept.pdf", "rb").read(), (head, len(body))
r = ask(b"POST /convert?keep=2 HTTP/1.1\r\nHost: x\r\nContent-Length: %d\r\n\r\n" % len(pdf) + pdf)
assert r.startswith(b"HTTP/1.1 400"), r[:200]
r = ask(b"POST /convert HTTP/1.1\r\nHost: x\r\nContent-Length: 4\r\n\r\nnope")
assert r.startswith(b"HTTP/1.1 415") and r.endswith(b"pdfgate: not a PDF\n"), r
print("ok: /version, a PDF converted byte for byte as aerapdf does directly, keep=1 with its original pages, a refusal")
PY
echo "-- Word files through aera-word, the real LibreOffice (decided 3 Dec 2026)"
for p in libreoffice-writer-nogui fonts-crosextra-carlito fonts-crosextra-caladea fonts-liberation2; do
    dpkg -s "$p" > /dev/null 2>&1 || fail "install pdf didn't install $p"
done
for u in aera-word aera-word-bg; do
    systemctl is-active --quiet "$u.socket" || fail "$u.socket isn't listening"
    [ "$(stat -c '%a %G' /run/$u.sock)" = "660 aera-word-users" ] || fail "/run/$u.sock is open to others"
done
id -nG pdfgate | grepq -w aera-word-users || fail "pdfgate isn't in aera-word-users"
python3 - "$GW" <<'PY'
import socket, sys
sys.path.insert(0, sys.argv[1])
import test_word
doc = test_word.docx(["Minutes of the harbour committee", "A second paragraph"])
s = socket.create_connection(("127.0.0.1", 8380), timeout=200)
s.sendall(b"POST /convert?pages=mono&name=Minutes.docx HTTP/1.1\r\nHost: x\r\nContent-Length: %d\r\n\r\n" % len(doc) + doc)
r = b""
while True:
    b = s.recv(65536)
    if not b:
        break
    r += b
at = r.rfind(b"HTTP/1.1 200")
assert at >= 0, r[-300:]
assert r[at:].partition(b"\r\n\r\n")[2].startswith(b"%PDF-"), r[at:at + 300]
# aera-word itself, as eftpgate uses it: no network inside
c = socket.socket(socket.AF_UNIX)
c.connect("/run/aera-word.sock")
c.sendall(b"not a Word file")
c.shutdown(socket.SHUT_WR)
got = c.recv(200)
assert got == b"error LibreOffice couldn't read it\n", got
print("ok: a .docx made here converted through pdfgate (LibreOffice, then aerapdf); aera-word refuses the rest")
PY
systemctl cat aera-word@.service | grepq "^PrivateNetwork=yes" || fail "aera-word has the network"
systemctl cat aera-word-bg@.service | grepq "^IOSchedulingClass=idle" || fail "aera-word-bg isn't at the lowest priority"
sleep 1
! journalctl -u pdfgate --no-pager | grepq -i "wilhelmina" || fail "the PDF's name is in the journal"
journalctl -u pdfgate --no-pager | grepq "127.0.0.1 200, " || fail "no log line for the conversion"
"$GW/aera-gateway" update > "$W/update.out" 2>&1 || { cat "$W/update.out"; fail "update with pdf"; }
! grep -q "Building aerapdf" "$W/update.out" || fail "the same pdf/ built again"
running pdfgate
id -nG pdfgate | grepq -w aera-translate || fail "pdfgate isn't in aera-translate"
systemctl is-active --quiet aera-word.socket || fail "the update took aera-word off"
# a Pi set up by 1.71 (pdfgate's line the same, no aera-word yet): an update gives it Word files
for u in aera-word aera-word-bg; do
    systemctl disable --now "$u.socket" > /dev/null 2>&1
    rm -f "/etc/systemd/system/$u.socket" "/etc/systemd/system/$u@.service" "/run/$u.sock"
done
systemctl daemon-reload
"$GW/aera-gateway" update > "$W/update.out" 2>&1 || { cat "$W/update.out"; fail "update from 1.71's pdf"; }
unit_has pdfgate "^ExecStart=/usr/bin/python3 /opt/aera-gateway/pdfgate.py --port 8380 --allow 127.0.0.1$"
systemctl is-active --quiet aera-word.socket && systemctl is-active --quiet aera-word-bg.socket || \
  fail "an update from 1.71 didn't set up aera-word"
# --no-word: aera-word off, kept so by an update; --word puts it back
"$GW/aera-gateway" install pdf --no-word > "$W/noword.out" 2>&1 || { cat "$W/noword.out"; fail "install pdf --no-word"; }
unit_has pdfgate "^ExecStart=/usr/bin/python3 /opt/aera-gateway/pdfgate.py --port 8380 --allow 127.0.0.1 --no-word$"
[ ! -e /etc/systemd/system/aera-word.socket ] && [ ! -e /run/aera-word.sock ] || fail "--no-word left aera-word"
"$GW/aera-gateway" update > "$W/update.out" 2>&1 || { cat "$W/update.out"; fail "update with --no-word"; }
unit_has pdfgate "^ExecStart=/usr/bin/python3 /opt/aera-gateway/pdfgate.py --port 8380 --allow 127.0.0.1 --no-word$"
[ ! -e /run/aera-word.sock ] || fail "an update put aera-word back after --no-word"
running pdfgate
"$GW/aera-gateway" install pdf --word > "$W/word.out" 2>&1 || { cat "$W/word.out"; journalctl -u pdfgate -n 30 --no-pager; fail "install pdf --word"; }
unit_has pdfgate "^ExecStart=/usr/bin/python3 /opt/aera-gateway/pdfgate.py --port 8380 --allow 127.0.0.1$"
systemctl is-active --quiet aera-word.socket || fail "--word didn't put aera-word back"
running pdfgate
ok "pdf (removed after translate, which it uses)"

echo "== the Library: eftpgate --library with the real aerapdf, pdftext and pdfedit (decided 1 Dec 2026)"
echo "tea at four" | "$GW/aera-gateway" install ftp --allow 127.0.0.1 --library /srv/library --library-password \
  > "$W/library.out" 2>&1 || { cat "$W/library.out"; fail "install ftp --library"; }
running eftpgate
unit_has eftpgate "--library /srv/library --library-password-file /etc/aera-gateway/library-password$"
unit_has eftpgate "^ReadWritePaths=/srv/library"
! grep -q "tea at four" /etc/systemd/system/eftpgate.service /etc/aera-gateway/library-password || \
  fail "the Library's password is in the clear"
[ "$(stat -c '%a %U %G' /etc/aera-gateway/library-password)" = "640 root eftpgate" ] || fail "the password's file is open"
python3 "$GW/../tests/pdf/small-pdf.py" "$W/Wilhelmina.pdf" 3
python3 "$GW/../tests/pdf/small-pdf.py" "$W/Insert.pdf" 1
python3 - "$W" <<'PY'
import ftplib, io, re, sys
w = sys.argv[1]
f = ftplib.FTP()
f.connect("127.0.0.1", 2121, timeout=120)
try:
    f.login("library", "wrong")
    raise SystemExit("FAIL: a wrong password let in")
except ftplib.error_perm:
    pass
f = ftplib.FTP()
f.connect("127.0.0.1", 2121, timeout=120)
assert f.login("LIBRARY", "tea at four").startswith("230 the Library: "), "no Library"
f.mkd("/Books")
f.sendcmd("SITE BASE 0")
r = f.storbinary("STOR /Books/Wilhelmina.pdf", open(w + "/Wilhelmina.pdf", "rb"))
m = re.fullmatch(r"226 stored (\d+) 1 master", r)
assert m, r
doc = m.group(1)
assert "AERA.pages=3;" in f.sendcmd("MLST /Books/Wilhelmina.pdf"), "pdftext didn't count the pages"
rows = []
assert f.retrlines("SITE SEARCH 0 50 Gateway converts", rows.append).startswith("226 found 1"), rows
# (the sixth field, 1.90's: the snippet, the matches between STX and ETX)
assert rows[0].startswith(doc + "\t1\t3\t") and rows[0].split("\t")[4] == "/Books/Wilhelmina.pdf", rows
assert "\x02Gateway\x03" in rows[0].split("\t")[5], rows
f.sendcmd("SITE VARIANT pages=mono&page_width=640&picture_width=640")
f.putcmd("SITE PREPARE /Books/Wilhelmina.pdf")
while True:
    r = f.getline()
    if not r.startswith("112 "):
        break
assert re.fullmatch(r"200 ready %s 1 \d+" % doc, r), r
got = io.BytesIO()
f.retrbinary("RETR /Books/Wilhelmina.pdf", got.write)
assert got.getvalue().startswith(b"%PDF") and got.getvalue() != open(w + "/Wilhelmina.pdf", "rb").read()
assert int(r.split()[-1]) == len(got.getvalue()), (r, len(got.getvalue()))
token = f.sendcmd("SITE EDIT BEGIN")[4:]
f.storbinary("STOR /.aera/edit/%s-1.pdf" % token, open(w + "/Insert.pdf", "rb"))
f.sendcmd("SITE BASE 1")
c = f.transfercmd("SITE EDIT %s /Books/Wilhelmina.pdf" % token)
c.sendall(b"M 1-1\r\nA1 1-1\r\nM 3-3\r\n")
c.close()
r = f.voidresp()
assert r == "226 stored %s 2 master" % doc, r
assert "AERA.ver=2;AERA.pages=3;" in f.sendcmd("MLST /Books/Wilhelmina.pdf"), "the edit's pages"
f.sendcmd("SITE BASE 1")
try:
    f.storbinary("STOR /Books/Wilhelmina.pdf", open(w + "/Wilhelmina.pdf", "rb"))
    raise SystemExit("FAIL: a stale store went in")
except ftplib.error_temp as e:
    assert str(e) == "450 changed elsewhere 2", e
f.delete("/Books/Wilhelmina.pdf")
f.quit()
print("ok: logged in, stored, counted and searched by pdftext, a variant by aerapdf, an edit by pdfedit, "
      "a stale store refused, the trash")
PY
ls /srv/library/.aera/trash | grepq "Wilhelmina.pdf" || fail "DELE didn't go to the trash"
[ -s /var/lib/eftpgate/library.db ] || fail "no index in /var/lib/eftpgate"
! journalctl -u eftpgate --no-pager | grepq -i "wilhelmina\|/Books" || fail "a document's name is in the journal"
journalctl -u eftpgate --no-pager | grepq "logged in to the Library" || fail "no log line for the Library"
"$GW/aera-gateway" update > "$W/update.out" 2>&1 || { cat "$W/update.out"; fail "update with the Library"; }
unit_has eftpgate "--library /srv/library --library-password-file /etc/aera-gateway/library-password$"
running eftpgate
echo "== the Library shared by Samba (install ftp --share; decided 2 Dec 2026)"
"$GW/aera-gateway" install ftp --share > "$W/share.out" 2>&1 || { cat "$W/share.out"; fail "install ftp --share"; }
grep -q "anyone on the home" "$W/share.out" || fail "--share didn't say who may change the Library"
systemctl is-active --quiet smbd || fail "smbd isn't running"
listens 445
testparm -s 2>/dev/null | grepq "^\[Library\]" || fail "no [Library] in Samba's settings"
command -v smbclient >/dev/null || { apt-get update -qq && apt-get install -y -qq smbclient >/dev/null; }
systemctl show smbd -p After | grepq network-online.target || fail "smbd doesn't start after the network"
[ "$(systemctl show smbd -p Restart --value)" = on-failure ] || fail "smbd isn't started again when it fails"
# an address that comes after smbd started (Wi-Fi slow at boot: the share was lost at each restart,
# 4 Dec 2026) is served at once, with nothing typed: a new interface's address, smbd untouched
modprobe dummy 2>/dev/null || true
ip link add aera-late0 type dummy && ip link set aera-late0 up
ip addr add 10.231.0.1/24 dev aera-late0
smbclient //10.231.0.1/Library -N -m SMB3 -c ls > "$W/late.out" 2>&1 || { cat "$W/late.out"; fail "an address that came after smbd isn't served"; }
ip link del aera-late0
# smbd killed: started again by itself
pid=$(systemctl show smbd -p MainPID --value)
kill -9 "$pid"
for i in $(seq 30); do
    [ "$(systemctl show smbd -p MainPID --value)" != "$pid" ] && systemctl is-active --quiet smbd && break
    sleep 1
done
systemctl is-active --quiet smbd || fail "smbd wasn't started again after it died"
for i in $(seq 15); do smbclient //127.0.0.1/Library -N -m SMB3 -c ls > /dev/null 2>&1 && break; sleep 1; done
smbclient //127.0.0.1/Library -N -m SMB3 -c ls > /dev/null 2>&1 || fail "the share didn't come back after smbd died"
ok "the share: a late address served, smbd back by itself after it died"
! testparm -s 2>/dev/null | grepq "^\[homes\]\|^\[printers\]" || fail "another share than the Library"
[ "$(stat -c %U /srv/library)" = aera-library ] || fail "the folder isn't the share's"
id -nG eftpgate | grepq -w aera-library || fail "eftpgate isn't in the share's group"
python3 "$GW/../tests/pdf/small-pdf.py" "$W/Dropped.pdf" 2
smbclient //127.0.0.1/Library -N -m SMB3 -c "mkdir Shared; put $W/Dropped.pdf Shared/Dropped.pdf" \
  > "$W/smb.out" 2>&1 || { cat "$W/smb.out"; fail "a guest couldn't write to the share"; }
! smbclient //127.0.0.1/Library -N -m NT1 -c ls > /dev/null 2>&1 || fail "SMB1 let in"
! smbclient //127.0.0.1/Library -N -c "ls .aera/*" 2>/dev/null | grepq "variants" || fail "the share shows .aera"
python3 - <<'PY'
import ftplib, re, time
def look():
    f = ftplib.FTP()
    f.connect("127.0.0.1", 2121, timeout=60)
    f.login("library", "tea at four")
    rows = []
    f.retrlines("MLSD /Shared", rows.append)
    found = []
    f.retrlines("SITE SEARCH 0 50 Gateway converts", found.append)
    f.quit()
    return [r for r in rows if r.endswith(" Dropped.pdf") or r.endswith(" Moved.pdf")], found
for _ in range(60):             # within a minute
    rows, found = look()
    if rows and "AERA.id=" in rows[0] and found:
        break
    time.sleep(1)
else:
    raise SystemExit("FAIL: a file written through the share wasn't in the Library within a minute: %r" % rows)
doc = re.search(r"AERA\.id=(\d+)", rows[0]).group(1)
assert any(r.split("\t")[4] == "/Shared/Dropped.pdf" for r in found), found
open("/tmp/aera-share-doc", "w").write(doc)
print("ok: written through the share, in MLSD and SITE SEARCH within a minute")
PY
smbclient //127.0.0.1/Library -N -c "rename Shared/Dropped.pdf Shared/Moved.pdf" > /dev/null || fail "rename over the share"
python3 - "$GW" <<'PY'
import sys
sys.path.insert(0, sys.argv[1])
import test_word
open("/tmp/aera-minutes.docx", "wb").write(test_word.docx(["The harbour committee met on Tuesday", "two"]))
PY
smbclient //127.0.0.1/Library -N -m SMB3 -c "put /tmp/aera-minutes.docx Shared/Minutes.docx" > /dev/null || fail "a .docx through the share"
python3 - <<'PY'
import ftplib, time
# stored as it came: found by its words at once, no PDF made (decided 19 Dec 2026)
for _ in range(60):
    f = ftplib.FTP()
    f.connect("127.0.0.1", 2121, timeout=60)
    f.login("library", "tea at four")
    rows, found = [], []
    f.retrlines("MLSD /Shared", rows.append)
    f.retrlines("SITE SEARCH 0 50 harbour committee", found.append)
    f.quit()
    row = next((r for r in rows if r.endswith(" Minutes.docx")), "")
    if "AERA.kind=word" in row and any(r.split("\t")[4] == "/Shared/Minutes.docx" for r in found):
        break
    time.sleep(1)
else:
    raise SystemExit("FAIL: a Word file in the Library wasn't found by its words within a minute: %r" % row)
assert "AERA.pages" not in row, row
print("ok: a .docx in the Library found by SITE SEARCH as it was stored, no PDF made")
# its PDF made when EPDF asks (PREPARE LATER: made in the background, then its pages known)
f = ftplib.FTP()
f.connect("127.0.0.1", 2121, timeout=60)
f.login("library", "tea at four")
f.sendcmd("SITE VARIANT pages=mono")
assert f.sendcmd("SITE PREPARE LATER /Shared/Minutes.docx").startswith("200"), "prepare later"
f.quit()
for _ in range(180):
    f = ftplib.FTP()
    f.connect("127.0.0.1", 2121, timeout=60)
    f.login("library", "tea at four")
    rows = []
    f.retrlines("MLSD /Shared", rows.append)
    f.quit()
    row = next((r for r in rows if r.endswith(" Minutes.docx")), "")
    if "AERA.kind=word;AERA.pages=1" in row:
        break
    time.sleep(1)
else:
    raise SystemExit("FAIL: a Word file in the Library wasn't made a PDF when asked, in 3 minutes: %r" % row)
print("ok: a .docx in the Library made a PDF when asked")
PY
id -nG eftpgate | grepq -w aera-word-users || fail "eftpgate isn't in aera-word-users"
journalctl -u eftpgate --no-pager | grepq "made a Word file a PDF" || fail "no log line for the Word file"
! journalctl -u eftpgate --no-pager | grepq -i "minutes" || fail "the Word file's name is in the journal"
python3 - <<'PY'
import ftplib, re, time
doc = open("/tmp/aera-share-doc").read()
for _ in range(60):
    f = ftplib.FTP()
    f.connect("127.0.0.1", 2121, timeout=60)
    f.login("library", "tea at four")
    rows = []
    f.retrlines("MLSD /Shared", rows.append)
    f.quit()
    moved = [r for r in rows if r.endswith(" Moved.pdf") and "AERA.id=" in r]
    if moved:
        break
    time.sleep(1)
else:
    raise SystemExit("FAIL: the renamed file isn't in the Library")
assert "AERA.id=%s;" % doc in moved[0], (doc, moved)
print("ok: renamed through the share, the same AERA.id")
PY
rm -f /tmp/aera-share-doc
! journalctl -u eftpgate --no-pager | grepq -i "dropped\|moved\.pdf\|/Shared" || fail "a shared file's name is in the journal"
"$GW/aera-gateway" update > "$W/update.out" 2>&1 || { cat "$W/update.out"; fail "update with the share"; }
grep -q "^\[Library\]" /etc/samba/smb.conf || fail "an update took the share off"
systemctl is-active --quiet smbd || fail "smbd isn't running after an update"
"$GW/aera-gateway" install ftp --no-share > /dev/null
[ ! -e /etc/samba/smb.conf ] || ! grep -q "^\[Library\]" /etc/samba/smb.conf || fail "--no-share left the share"
! systemctl is-active --quiet smbd || fail "--no-share left smbd running"
ok "the Library's share"
# media folders shared beside it (decided 7 Dec 2026: a media server's, Jellyfin's): what is put
# there is the folder's owner's and readable by all, the folder's own owner kept
useradd -m -s /usr/sbin/nologin aeramedia
chmod 755 /home/aeramedia
mkdir -p "/home/aeramedia/My Music"
chown aeramedia:aeramedia "/home/aeramedia/My Music"
"$GW/aera-gateway" install ftp --media "Music=/home/aeramedia/My Music" > "$W/media.out" 2>&1 \
  || { cat "$W/media.out"; fail "install ftp --media"; }
grepq "smb://" "$W/media.out" || { cat "$W/media.out"; fail "no address for the media share"; }
systemctl is-active --quiet smbd || fail "smbd isn't running for the media share"
echo "a song" > "$W/song.mp3"
smbclient //127.0.0.1/Music -N -m SMB3 -c "put $W/song.mp3 song.mp3; mkdir Album" > /dev/null 2>&1 \
  || fail "couldn't write through the media share"
[ "$(stat -c '%U %a' "/home/aeramedia/My Music/song.mp3")" = "aeramedia 644" ] || fail "the song isn't its owner's, 644"
[ "$(stat -c '%U %a' "/home/aeramedia/My Music/Album")" = "aeramedia 755" ] || fail "the folder isn't its owner's, 755"
runuser -u nobody -- cat "/home/aeramedia/My Music/song.mp3" | grepq "a song" || fail "another user can't read the song"
smbclient //127.0.0.1/Library -N -m SMB3 -c "ls" > /dev/null 2>&1 && fail "the Library is shared without --share"
"$GW/aera-gateway" install ftp --no-media > /dev/null
! systemctl is-active --quiet smbd || fail "--no-media left smbd running"
[ "$(stat -c '%U' "/home/aeramedia/My Music")" = aeramedia ] || fail "the media folder's owner changed"
userdel -r aeramedia 2>/dev/null || true
ok "a media folder shared, written as its owner, readable by its media server"
# Time Machine's share (decided 10 Dec 2026): behind a password, Samba's Apple extension on,
# the folder theirs alone; a guest refused; an update asks nothing and keeps it
mkdir -p /srv/aera-tm
echo "tea at four" | "$GW/aera-gateway" install ftp --timemachine /srv/aera-tm --timemachine-size 10 \
  > "$W/tm.out" 2>&1 || { cat "$W/tm.out"; fail "install ftp --timemachine"; }
grepq "smb://.*/TimeMachine" "$W/tm.out" || { cat "$W/tm.out"; fail "no address for Time Machine's share"; }
! grepq "tea at four" "$W/tm.out" || fail "the password is in the install's output"
systemctl is-active --quiet smbd || fail "smbd isn't running for Time Machine"
systemctl is-active --quiet avahi-daemon || fail "avahi-daemon isn't running for Time Machine's Bonjour"
grepq "_adisk._tcp" /etc/avahi/services/aera-timemachine.service || fail "Time Machine isn't announced by Bonjour"
testparm -s 2>/dev/null | grepq -i "fruit:time machine = yes" || { testparm -s 2>/dev/null | tail -20; fail "Time Machine isn't on in Samba"; }
testparm -s 2>/dev/null | grepq "fruit:time machine max size = 10G" || fail "no size limit in Samba"
echo "a backup" > "$W/backup.bin"
smbclient //127.0.0.1/TimeMachine -U "timemachine%tea at four" -m SMB3 -c "put $W/backup.bin backup.bin" \
  > /dev/null 2>&1 || fail "couldn't write to Time Machine's share with its password"
[ "$(stat -c '%U' /srv/aera-tm/backup.bin)" = timemachine ] || fail "the backup isn't timemachine's"
[ "$(stat -c '%U %a' /srv/aera-tm)" = "timemachine 700" ] || fail "the Time Machine folder isn't theirs alone"
smbclient //127.0.0.1/TimeMachine -N -m SMB3 -c "ls" > /dev/null 2>&1 && fail "a guest opened Time Machine's share"
smbclient //127.0.0.1/TimeMachine -U "timemachine%wrong one" -m SMB3 -c "ls" > /dev/null 2>&1 && \
  fail "a wrong password opened Time Machine's share"
"$GW/aera-gateway" update < /dev/null > "$W/update.out" 2>&1 || { cat "$W/update.out"; fail "update with Time Machine"; }
grepq "^\[TimeMachine\]" /etc/samba/smb.conf || fail "an update took Time Machine's share off"
smbclient //127.0.0.1/TimeMachine -U "timemachine%tea at four" -m SMB3 -c "ls" > /dev/null 2>&1 \
  || fail "the password lost after an update"
"$GW/aera-gateway" install ftp --no-timemachine > /dev/null
! grepq "TimeMachine" /etc/samba/smb.conf 2>/dev/null || fail "--no-timemachine left the share"
[ -e /srv/aera-tm/backup.bin ] || fail "--no-timemachine took the backups"
[ ! -e /etc/avahi/services/aera-timemachine.service ] || fail "--no-timemachine left Bonjour's announcement"
rm -rf /srv/aera-tm
ok "Time Machine's share: its password, Samba's Apple extension, a guest refused, kept by an update"
"$GW/aera-gateway" install ftp --no-library > /dev/null
[ ! -e /etc/aera-gateway/library-password ] || fail "--no-library left the password"
[ -e /srv/library/.aera ] || fail "--no-library took the documents"
"$GW/aera-gateway" remove ftp
ok "the Library"

echo "== translate: translategate with the stand-in engine (no model in CI)"
"$GW/aera-gateway" install translate --engine stand-in --allow 127.0.0.1
running translategate
listens 8480
unit_has translategate "^ExecStart=/usr/bin/python3 /opt/aera-gateway/translategate.py --port 8480 --allow 127.0.0.1 --local /run/translategate/local.sock$"
unit_has translategate "^User=translategate"
unit_has translategate "^MemoryMax=1G"
unit_has translategate "^OOMScoreAdjust=-300"
[ ! -e /opt/translategate/venv ] || fail "the stand-in set up an engine"
# the local socket, for webgate and pdfgate: the group's only
[ "$(stat -c '%a %U %G' /run/translategate/local.sock)" = "660 translategate aera-translate" ] || \
  { stat /run/translategate/local.sock; fail "the local socket isn't translategate's and its group's only"; }
[ "$(stat -c '%a' /run/translategate)" = 750 ] || fail "/run/translategate is open to others"
python3 - "$GW" <<'PY'
import sys
sys.path.insert(0, sys.argv[1])
import translateclient as tc
text, used, same = tc.translate("Hallo Wilhelmina, das ist gut.", "en")
assert (text, used, same) == ("en: HALLO WILHELMINA, DAS IST GUT.", "de", False), (text, used, same)
print("ok: the local socket, as webgate and pdfgate use it")
PY
# pdfgate's translate=CODE: aerapdf runs translateclient as pdfgate's user,
# which reaches the local socket through its group (joined at its install)
python3 - "$W" <<'PY'
import socket, sys, zlib, re
w = sys.argv[1]
pdf = open(w + "/Wilhelmina.pdf", "rb").read()
s = socket.create_connection(("127.0.0.1", 8380), timeout=120)
s.sendall(b"POST /convert?translate=de&name=Wilhelmina.pdf HTTP/1.1\r\nHost: x\r\nContent-Length: %d\r\n\r\n"
          % len(pdf) + pdf)
r = b""
while True:
    b = s.recv(65536)
    if not b:
        break
    r += b
at = r.rfind(b"HTTP/1.1 200")
assert at >= 0, r[-300:]
head, _, body = r[at:].partition(b"\r\n\r\n")
assert b"\r\nX-Translate-From: en\r\n" in head, head
assert body.count(b"/Translation ") == 3, body.count(b"/Translation ")
assert body != open(w + "/direct.pdf", "rb").read()
print("ok: a PDF converted and translated (translate=de), through translategate's local socket")
PY
"$GW/aera-gateway" remove pdf
[ ! -e /etc/systemd/system/pdfgate.service ] || fail "remove pdf left its unit"
[ ! -e /etc/systemd/system/aera-word.socket ] && [ ! -e /run/aera-word.sock ] || fail "remove pdf left aera-word"
[ ! -e /opt/aera-gateway-pdf ] || fail "remove pdf left aerapdf"
[ -e /opt/aera-gateway/translate-phrases.tsv ] || fail "translate-phrases.tsv isn't in /opt"
python3 - <<'PY'
import socket
def ask(req):
    s = socket.create_connection(("127.0.0.1", 8480), timeout=20)
    s.sendall(req)
    out = b""
    while True:
        b = s.recv(65536)
        if not b:
            return out
        out += b
r = ask(b"GET /status HTTP/1.0\r\n\r\n")
assert r.endswith(b"\r\n\r\ntranslategate 1\nengine stand-in 1\nready\n"), r
body = "Dear Wilhelmina,\nthe meeting moved to 10:30, see https://example.com/m.\n\nBye".encode()
r = ask(b"POST /translate?to=en&from=de HTTP/1.0\r\nContent-Length: %d\r\n\r\n" % len(body) + body)
head, _, text = r.partition(b"\r\n\r\n")
assert head.startswith(b"HTTP/1.0 200") and b"X-Translate-From: de" in head, head
assert text == "en: DEAR WILHELMINA, THE MEETING MOVED TO 10:30, SEE https://example.com/m.\n\nen: BYE".encode(), text
r = ask(b"POST /translate?to=en HTTP/1.0\r\nContent-Length: 9000\r\n\r\n")
assert r.startswith(b"HTTP/1.0 413") and r.endswith(b"translategate: the text is over 8 KB\n"), r
print("ok: status, a letter's lines joined and a URL kept, a refusal")
PY
sleep 1
! journalctl -u translategate --no-pager | grepq -i "wilhelmina" || fail "a word of the text is in the journal"
journalctl -u translategate --no-pager | grepq "127.0.0.1 de>en 200, " || fail "no log line for the translation"
# the Languages page: a request, the job (with an index and models of the
# test's own, as file: URLs), the models in place, translategate again
systemctl is-active --quiet translategate-langs.path || fail "the languages' job isn't watching"
mkdir -p /srv/tl-fake /etc/systemd/system/translategate-langs.service.d
python3 - "$GW" <<'PY'
import sys
sys.path.insert(0, sys.argv[1])
from test_translatelangs import fake_index
print(fake_index("/srv/tl-fake", [("he", "en"), ("en", "he")]))
PY
chmod -R a+rX /srv/tl-fake
printf '[Service]\nEnvironment=TRANSLATELANGS_INDEX=file:///srv/tl-fake/index.json\n' \
  > /etc/systemd/system/translategate-langs.service.d/test.conf
systemctl daemon-reload
python3 - <<'PY'
import socket, time
def ask(req):
    s = socket.create_connection(("127.0.0.1", 8480), timeout=20)
    s.sendall(req)
    out = b""
    while True:
        b = s.recv(65536)
        if not b:
            return out.partition(b"\r\n\r\n")
        out += b
head, _, body = ask(b"POST /languages HTTP/1.0\r\nContent-Length: 2\r\n\r\nhe")
assert head.startswith(b"HTTP/1.0 202") and body == b"job 1\n", (head, body)
for _ in range(60):
    time.sleep(1)
    try:
        _, _, body = ask(b"GET /job HTTP/1.0\r\n\r\n")
    except OSError:
        continue                        # (translategate starting again)
    if not body.startswith(b"job 1\nrunning"):
        break
assert body == b"job 1\ndone\n", body
for _ in range(20):
    time.sleep(1)
    try:
        _, _, body = ask(b"GET /languages?all=1 HTTP/1.0\r\n\r\n")
        break
    except OSError:
        pass
assert b"\nhe\tHebrew\t230\tinstalled\n" in body and b"used_mb 230\n" in body, body
print("ok: the Languages page's request, its job and the models in place")
PY
[ -e /opt/translategate/models/he_en/model/model.bin ] || fail "the job didn't put he>en in place"
[ "$(stat -c %U /opt/translategate/models/he_en)" = translategate ] || fail "the job's models aren't translategate's"
for _ in $(seq 30); do      # (the job restarts it a moment after the page answered: not at that instant)
  journalctl -u translategate --no-pager | grepq "starting again with them" && break
  sleep 1
done
journalctl -u translategate --no-pager | grepq "starting again with them" || fail "translategate didn't start again"
rm -rf /etc/systemd/system/translategate-langs.service.d /srv/tl-fake
systemctl daemon-reload
"$GW/aera-gateway" update > "$W/update.out" 2>&1 || { cat "$W/update.out"; fail "update with translate"; }
unit_has translategate "translategate.py --port 8480 --allow 127.0.0.1 --local /run/translategate/local.sock$"
running translategate
"$GW/aera-gateway" remove translate
[ ! -e /etc/systemd/system/translategate.service ] || fail "remove translate left its unit"
[ ! -e /etc/systemd/system/translategate-langs.path ] || fail "remove translate left the languages' job"
[ ! -e /opt/translategate ] || fail "remove translate left /opt/translategate"
ok "translate"

echo "== radio: radiogate (EPlay's web radio), ffmpeg for what isn't MP3"
"$GW/aera-gateway" install radio --allow 127.0.0.1 --allow-local > "$W/radio.out" 2>&1 || \
  { cat "$W/radio.out"; fail "install radio"; }
running radiogate
listens 8580
unit_has radiogate "^ExecStart=/usr/bin/python3 /opt/aera-gateway/radiogate.py --port 8580 --allow 127.0.0.1 --allow-local$"
unit_has radiogate "^User=radiogate"
unit_has radiogate "^MemoryMax=768M"
command -v ffmpeg >/dev/null || fail "install radio didn't put ffmpeg in"
mkdir -p "$W/Wilhelmina"
ffmpeg -hide_banner -loglevel error -f lavfi -i sine=frequency=440:duration=8 -ac 2 -b:a 128k "$W/Wilhelmina/a.mp3"
ffmpeg -hide_banner -loglevel error -f lavfi -i sine=frequency=440:duration=8 -ac 2 -c:a libvorbis "$W/Wilhelmina/a.ogg"
ffmpeg -hide_banner -loglevel error -f lavfi -i color=red:s=300x200 -frames:v 1 "$W/Wilhelmina/cover.png"
(cd "$W" && exec python3 -m http.server 8590 --bind 127.0.0.1 > /dev/null 2>&1) &
station=$!
sleep 1
python3 - "$W" <<'PY'
import socket, sys
w = sys.argv[1]
def ask(path):
    s = socket.create_connection(("127.0.0.1", 8580), timeout=60)
    s.sendall(b"GET %s HTTP/1.0\r\n\r\n" % path)
    out = b""
    while True:
        b = s.recv(65536)
        if not b:
            return out
        out += b
r = ask(b"/version")
assert b"\r\n\r\nradiogate 1.3, ffmpeg " in r and not r.endswith(b"ffmpeg none\n"), r
head, _, body = ask(b"/stream?url=http%3A%2F%2F127.0.0.1%3A8590%2FWilhelmina%2Fa.mp3").partition(b"\r\n\r\n")
assert head.startswith(b"HTTP/1.0 200") and b"Content-Type: audio/mpeg" in head, head
assert body == open(w + "/Wilhelmina/a.mp3", "rb").read(), len(body)
head, _, body = ask(b"/stream?url=http%3A%2F%2F127.0.0.1%3A8590%2FWilhelmina%2Fa.ogg").partition(b"\r\n\r\n")
assert head.startswith(b"HTTP/1.0 200") and b"Content-Type: audio/mpeg" in head, head
assert len(body) > 50000 and (body[:3] == b"ID3" or body[0] == 0xFF), (len(body), body[:4])
head, _, body = ask(b"/stream?url=file%3A%2F%2F%2Fetc%2Fpasswd").partition(b"\r\n\r\n")
assert head.startswith(b"HTTP/1.0 400") and body.startswith(b"radiogate: "), (head, body)
head, _, body = ask(b"/art?url=http%3A%2F%2F127.0.0.1%3A8590%2FWilhelmina%2Fcover.png").partition(b"\r\n\r\n")
assert head.startswith(b"HTTP/1.0 200") and b"Content-Type: image/jpeg" in head and body[:2] == b"\xff\xd8", head
print("ok: /version, an MP3 station as it came, an Ogg one converted by ffmpeg, a cover as a 64x64 JPEG, a refusal")
PY
kill $station
sleep 1
! journalctl -u radiogate --no-pager | grepq -i "wilhelmina" || fail "a station's path is in the journal"
journalctl -u radiogate --no-pager | grepq "127.0.0.1 listened to 127.0.0.1 for " || fail "no log line for a station"
"$GW/aera-gateway" update > "$W/update.out" 2>&1 || { cat "$W/update.out"; fail "update with radio"; }
unit_has radiogate "radiogate.py --port 8580 --allow 127.0.0.1 --allow-local$"
running radiogate
"$GW/aera-gateway" remove radio
[ ! -e /etc/systemd/system/radiogate.service ] || fail "remove radio left its unit"
ok "radio"

echo "== update: updategate (EUpdate's way to GitHub on an ST)"
"$GW/aera-gateway" install update --allow 127.0.0.1 > "$W/update-svc.out" 2>&1 || \
  { cat "$W/update-svc.out"; fail "install update"; }
running updategate
listens 8680
unit_has updategate "^ExecStart=/usr/bin/python3 /opt/aera-gateway/updategate.py --port 8680 --allow 127.0.0.1$"
unit_has updategate "^User=updategate"
python3 - <<'PY'
import re, socket
def ask(line):
    s = socket.create_connection(("127.0.0.1", 8680), timeout=60)
    s.sendall(line + b"\r\nConnection: close\r\n\r\n")
    out = b""
    while True:
        b = s.recv(65536)
        if not b:
            return out
        out += b
r = ask(b"GET / HTTP/1.1")
assert r.startswith(b"HTTP/1.1 200") and re.search(rb"updategate [0-9.]+ is running", r), r
r = ask(b"GET https://example.org/ HTTP/1.1\r\nHost: example.org")
assert r.startswith(b"HTTP/1.1 403") and b"updategate: goes to GitHub only" in r, r
r = ask(b"GET http://api.github.com/ HTTP/1.1\r\nHost: api.github.com")
assert r.startswith(b"HTTP/1.1 403") and b"updategate: https only" in r, r       # (7.3: never in clear)
r = ask(b"GET https://api.github.com:22/ HTTP/1.1\r\nHost: api.github.com:22")
assert r.startswith(b"HTTP/1.1 403") and b"(443)" in r, r
r = ask(b"GET https://api.github.com/repos/whomper/EUpdate/releases/latest HTTP/1.1\r\nHost: api.github.com\r\nUser-Agent: EUpdate test")
assert r.split(b" ")[1] in (b"200", b"403"), r[:200]       # GitHub's answer (403: its hour's limit)
print("ok: the banner, a host that isn't GitHub, http and another port refused, GitHub's API answered")
PY
! journalctl -u updategate --no-pager | grepq "/repos/" || fail "a path is in updategate's journal"
"$GW/aera-gateway" update > "$W/update.out" 2>&1 || { cat "$W/update.out"; fail "update with update"; }
unit_has updategate "updategate.py --port 8680 --allow 127.0.0.1$"
running updategate
"$GW/aera-gateway" remove update
[ ! -e /etc/systemd/system/updategate.service ] || fail "remove update left its unit"
ok "update"

echo "== video: videogate (EVideo's videos), aeravid built here, yt-dlp and Deno fetched, their daily update"
"$GW/aera-gateway" install video --allow 127.0.0.1 --allow-local > "$W/video.out" 2>&1 || \
  { cat "$W/video.out"; fail "install video"; }
running videogate
listens 8780
unit_has videogate "^ExecStart=/usr/bin/python3 /opt/aera-gateway/videogate.py --port 8780 --allow 127.0.0.1 --allow-local --aeravid /opt/videogate/bin/aeravid --cookie-socket /run/aera-gateway/shared.sock$"
unit_has videogate "^User=videogate"
unit_has videogate "^Environment=PATH=/opt/videogate/bin:"
command -v ffmpeg >/dev/null || fail "install video didn't put ffmpeg in"
for f in aeravid yt-dlp; do [ -x /opt/videogate/bin/$f ] || fail "no $f in /opt/videogate/bin"; done
case $(uname -m) in aarch64|x86_64) [ -x /opt/videogate/bin/deno ] || fail "no Deno in /opt/videogate/bin";; esac
[ "$(stat -c %U /opt/videogate/bin /opt/videogate/bin/yt-dlp | sort -u)" = videogate-update ] || \
  fail "yt-dlp's folder isn't its updater's"
/opt/videogate/bin/yt-dlp --version > /dev/null || fail "yt-dlp doesn't run"
systemctl is-enabled --quiet videogate-update.timer || fail "the daily update isn't on"
systemctl start videogate-update.service || { journalctl -u videogate-update -n 20 --no-pager; fail "the update failed"; }
/opt/videogate/bin/yt-dlp --version > /dev/null || fail "yt-dlp doesn't run after its update"
[ "$(systemctl show videogate-update.service -p ProtectSystem --value)" = strict ] && \
  systemctl show videogate-update.service -p ReadWritePaths --value | grepq -x "/opt/videogate/bin" || \
  fail "the updater may write elsewhere than its folder"
mkdir -p "$W/Wilhelmina"
# (its index at the front: python's http.server answers no byte range, and
# bullseye's ffmpeg 4.3, seeking to an index at the end, got no frames from
# it in about one play in three; a video site's server answers ranges)
ffmpeg -hide_banner -loglevel error -f lavfi -i testsrc=size=320x240:rate=25 -t 4 -pix_fmt yuv420p -movflags +faststart \
  "$W/Wilhelmina/v.mp4"
(cd "$W" && exec python3 -m http.server 8790 --bind 127.0.0.1 > /dev/null 2>&1) &
site=$!
sleep 1
python3 - <<'PY' || { journalctl -u videogate -n 40 --no-pager; fail "a video didn't play (videogate's journal above)"; }
import socket, struct
from urllib.parse import quote
def ask(path, most=1 << 20):
    s = socket.create_connection(("127.0.0.1", 8780), timeout=120)
    s.sendall(b"GET %s HTTP/1.0\r\n\r\n" % path.encode())
    out = b""
    while len(out) < most:
        b = s.recv(65536)
        if not b:
            break
        out += b
    s.close()
    return out
r = ask("/version")
assert b"\r\n\r\nvideogate " in r and not r.rstrip().endswith(b"yt-dlp none"), r
url = quote("http://127.0.0.1:8790/Wilhelmina/v.mp4", safe="")
head, _, body = ask("/info?url=" + url).partition(b"\r\n\r\n")
assert head.startswith(b"HTTP/1.0 200") and body.startswith(b"title\t"), (head, body)   # (a plain MP4: no size from yt-dlp)
head, _, body = ask("/play?url=%s&fmt=mono&w=320&h=200&fps=1250&snd=none" % url).partition(b"\r\n\r\n")
assert head.startswith(b"HTTP/1.0 200") and b"application/x-aera-video" in head, head
kinds, i = [], 0
while i + 8 <= len(body):
    t, fl, z, n = struct.unpack(">BBHL", body[i:i + 8])
    kinds.append(chr(t))
    i += 8 + n
assert kinds[0] == "H" and "V" in kinds and kinds[-1] == "E", kinds[:5] + kinds[-3:]
head, _, body = ask("/play?url=%s&fmt=mono&w=320&h=200&fps=1250&snd=none" % quote("file:///etc/passwd", safe="")).partition(b"\r\n\r\n")
assert head.startswith(b"HTTP/1.0 400") and body.startswith(b"videogate: "), (head, body)
print("ok: /version with yt-dlp's, /info and a video played by yt-dlp, ffmpeg and aeravid, a refusal")
PY
kill $site
sleep 1
! journalctl -u videogate --no-pager | grepq -i "wilhelmina" || fail "a video's path is in the journal"
"$GW/aera-gateway" update > "$W/update.out" 2>&1 || { cat "$W/update.out"; fail "update with video"; }
unit_has videogate "videogate.py --port 8780 --allow 127.0.0.1 --allow-local --aeravid /opt/videogate/bin/aeravid --cookie-socket /run/aera-gateway/shared.sock$"
! grep -q "Downloading yt-dlp\|Installing gcc, to build aeravid" "$W/update.out" || fail "an update fetched or built again"
running videogate
"$GW/aera-gateway" remove video
[ ! -e /etc/systemd/system/videogate.service ] && [ ! -e /etc/systemd/system/videogate-update.timer ] && \
  [ ! -e /opt/videogate ] || fail "remove video left its unit, its timer or its tools"
! id videogate-update > /dev/null 2>&1 || fail "remove video left the updater's user"
ok "video"

echo "== backup: backupgate (EBackup's backups), a store of its own, a backup made and read back"
"$GW/aera-gateway" install backup --allow 127.0.0.1 --store /srv/aera-backups > "$W/backup.out" 2>&1 || \
  { cat "$W/backup.out"; fail "install backup"; }
grepq ext4 "$W/backup.out" || fail "install backup doesn't say the store needs ext4"
running backupgate
listens 8980
unit_has backupgate "^ExecStart=/usr/bin/python3 /opt/aera-gateway/backupgate.py --port 8980 --store /srv/aera-backups --allow 127.0.0.1$"
unit_has backupgate "^User=backupgate"
[ "$(systemctl show backupgate.service -p ProtectSystem --value)" = strict ] && \
  systemctl show backupgate.service -p ReadWritePaths --value | grepq -x "/srv/aera-backups" || \
  fail "backupgate may write elsewhere than its store"
[ "$(stat -c %U /srv/aera-backups)" = backupgate ] || fail "the store isn't backupgate's"
GW="$GW" python3 - <<'PY'
import http.client, os, subprocess, zlib
from urllib.parse import urlencode
c = http.client.HTTPConnection("127.0.0.1", 8980, timeout=30)
def busy():
    r = subprocess.run([os.environ["GW"] + "/aera-gateway", "busy"], capture_output=True, text=True)
    return r.returncode, r.stdout
def req(method, path, body=None):
    c.request(method, path, body=body)
    r = c.getresponse()
    return r.status, r.read()
st, out = req("GET", "/v1/")
assert st == 200 and out.startswith(b"backupgate "), out
data = b"Wilhelmina's letter\r\n" * 500
q = lambda **k: urlencode(dict(a="Falcon", s="Docs", **k))
assert req("POST", "/v1/begin?" + q(), b"")[0] == 200
st, out = req("POST", "/v1/put?" + q(p="C:\\LETTERS\\WILHELM.TXT", off=0, size=len(data), date=0x5588,
                                   time=0x9000, attr=0x20, crc="%08x" % (zlib.crc32(data) & 0xFFFFFFFF)), data)
assert (st, out) == (200, b"safe\n"), (st, out)
# (the automatic update waits for it: a backup under way, decided 14 Dec 2026; this connection is the
# loopback's, which doesn't count)
assert busy() == (0, "In use: a backup of Falcon under way\n"), busy()
lst = "%d\t%d\t%d\t%d\t%s\n" % (len(data), 0x5588, 0x9000, 0x20, "C:\\LETTERS\\WILHELM.TXT")
assert req("POST", "/v1/list?" + q(first=1), lst.encode())[0] == 200
st, out = req("POST", "/v1/commit?" + q(keep=5), b"")
assert st == 200, (st, out)
st, out = req("GET", "/v1/versions?" + q())
v = out.decode().splitlines()[0].split("\t")[0]
st, out = req("GET", "/v1/file?" + q(v=v, p="C:\\LETTERS\\WILHELM.TXT"))
assert st == 200 and out == data, (st, len(out))
assert busy()[0] == 1, busy()
print("ok: a backup made, its version listed and its file read back; busy while it was under way, not after")
PY
! journalctl -u backupgate --no-pager | grepq -i "wilhelm" || fail "a file's path is in backupgate's journal"
"$GW/aera-gateway" update > "$W/update.out" 2>&1 || { cat "$W/update.out"; fail "update with backup"; }
unit_has backupgate "backupgate.py --port 8980 --store /srv/aera-backups --allow 127.0.0.1$"
running backupgate
"$GW/aera-gateway" remove backup
[ ! -e /etc/systemd/system/backupgate.service ] || fail "remove backup left its unit"
[ -n "$(find /srv/aera-backups/Falcon/Docs -name WILHELM.TXT)" ] || fail "remove backup took the backups"
rm -rf /srv/aera-backups
ok "backup"

echo "== net: netgate (NETTEST's partner, decided 16 Dec 2026), a stand-in NETTEST over UDP and TCP"
"$GW/aera-gateway" install net --allow 127.0.0.1 > "$W/net.out" 2>&1 || { cat "$W/net.out"; fail "install net"; }
running netgate
listens 8799
ss -lun "( sport = :8799 )" | grepq 8799 || fail "netgate doesn't listen on UDP 8799"
unit_has netgate "^ExecStart=/usr/bin/python3 /opt/aera-gateway/netgate.py --port 8799 --allow 127.0.0.1$"
unit_has netgate "^StateDirectory=netgate"
python3 - <<'PY'
import socket
u = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
u.settimeout(5)
a = ("127.0.0.1", 8799)
u.sendto(b"HELLO", a)
assert u.recvfrom(100)[0].startswith(b"HELLO netbench "), "no HELLO"
u.sendto(b"SINK", a)
assert u.recvfrom(100)[0] == b"SINKING"
for i in range(200):
    u.sendto(b"D" + bytes(999), a)
u.sendto(b"SINKEND", a)
while True:
    d = u.recvfrom(100)[0]
    if d.startswith(b"SINKSTAT"):
        break
c = socket.create_connection(a, timeout=10)
c.sendall(b"SINK\n" + bytes(300000))
c.close()
u.sendto(b"REPORT driver=AERANEC rwin=4380 verdict=ring_full", a)
assert u.recvfrom(100)[0] == b"REPORTED"
print("ok: HELLO, a UDP SINK, a TCP SINK and a REPORT answered")
PY
# (a run is kept once its Atari is quiet for a minute)
i=0
until [ -s /var/lib/netgate/runs.jsonl ]; do
  i=$((i + 1)); [ $i -lt 90 ] || { journalctl -u netgate -n 20 --no-pager; fail "netgate kept no run"; }
  sleep 1
done
python3 - <<'PY'
import json
[r] = [json.loads(l) for l in open("/var/lib/netgate/runs.jsonl")]
assert r["atari"] == "127.0.0.1" and r["udp_in"][0]["datagrams"] >= 1 and r["tcp_in"][0]["bytes"] == 300000, r
assert r["report"] == {"driver": "AERANEC", "rwin": 4380, "verdict": "ring_full"}, r
print("ok: the run kept, its figures and the Atari's report")
PY
journalctl -u netgate --no-pager | grepq "127.0.0.1 ran NETTEST" || fail "netgate's log has no line for the run"
# (systemd counts what netgate sent and received: the dashboard's speeds now, 16 Dec 2026)
e=$(systemctl show -p IPIngressBytes --value netgate)
case $e in ''|*[!0-9]*) fail "systemd counts no bytes for netgate ($e)";; esac
[ "$e" -ge 300000 ] || fail "systemd counted $e bytes into netgate, fewer than were sent"
"$GW/aera-gateway" update > "$W/update.out" 2>&1 || { cat "$W/update.out"; fail "update with net"; }
running netgate
[ -s /var/lib/netgate/runs.jsonl ] || fail "an update lost netgate's runs"
"$GW/aera-gateway" remove net
[ ! -e /etc/systemd/system/netgate.service ] || fail "remove net left its unit"
ok "net"

echo "== chat: chatgate (EChat's Signal gateway; chat-signal branch), signal-cli's unit, a stand-in signal-cli"
# the stand-in: fakesignal.py's daemon on the socket the unit names, as the program signal-cli would be
mkdir -p /opt/signal-cli/bin
cp "$GW/fakesignal.py" /opt/signal-cli/bin/fakesignal.py
cat > /opt/signal-cli/bin/signal-cli <<'SH'
#!/usr/bin/python3
import os, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fakesignal
path = sys.argv[sys.argv.index("--socket") + 1]
fakesignal.FakeSignal(path, linked=True)
os.chmod(path, 0o660)
while True:
    time.sleep(60)
SH
chmod 755 /opt/signal-cli/bin/signal-cli
"$GW/aera-gateway" install chat --allow 127.0.0.1 > "$W/chat.out" 2>&1 || { cat "$W/chat.out"; fail "install chat"; }
running chatgate
running chat-signal
listens 8880
unit_has chatgate "^ExecStart=/usr/bin/python3 /opt/aera-gateway/chatgate.py --port 8880 --allow 127.0.0.1$"
unit_has chatgate "^StateDirectoryMode=0700"
unit_has chat-signal "^IPAddressDeny=10.0.0.0/8"
unit_has chat-signal "^MemoryMax=512M"
SECRET=$(sed -n 's/^   \([0-9A-Z]\{4\}-[0-9A-Z]\{4\}-[0-9A-Z]\{4\}-[0-9A-Z]\{4\}\)$/\1/p' "$W/chat.out")
[ -n "$SECRET" ] || { cat "$W/chat.out"; fail "install chat didn't show the secret"; }
[ "$(stat -c '%a %U' /var/lib/chatgate/secret)" = "600 chatgate" ] || fail "the secret isn't 0600 chatgate's"
[ "$(stat -c '%a' /var/lib/chatgate)" = "700" ] || fail "chatgate's folder isn't 0700"
cat > "$W/chat-client.py" <<'PY'
import os, secrets, socket, sys, time
sys.path.insert(0, os.environ["GW"])
import chatgate as cg
secret = cg.normal(sys.argv[1])
s = socket.create_connection(("127.0.0.1", 8880), timeout=10)
buf = b""
def line():
    global buf
    while b"\n" not in buf:
        d = s.recv(4096)
        if not d:
            return None
        buf += d
    raw, buf = buf.split(b"\n", 1)
    return cg.split_line(raw)
cn = secrets.token_hex(16)
s.sendall(cg.make_line("HELLO", "1", "signal", "0.9", cn, "picture=jpeg"))
c = line()
assert c[0] == "C" and c[4] == cg.proof(secret, "gw1", "signal", cn, c[3]), c
s.sendall(cg.make_line("AUTH", cg.proof(secret, sys.argv[2] if len(sys.argv) > 2 else "at1", "signal", c[3], cn)))
ok = line()
if ok[0] != "OK":
    print(" ".join(ok)); sys.exit(3)
for _ in range(2):
    got = line()
    if got == ["A", "READY"]:
        break
assert got == ["A", "READY"], got
s.sendall(cg.make_line("LIST", "0", "50"))
titles = []
while True:
    got = line()
    if got[0] == "I":
        titles.append(got[6])
    if got[0] == "E":
        break
assert "Ann Example" in titles and "Family Example" in titles, titles
print("chat ok")
PY
GW="$GW" python3 "$W/chat-client.py" "$SECRET" > "$W/chat-client.out" 2>&1 || { cat "$W/chat-client.out"; journalctl -u chatgate -u chat-signal -n 30 --no-pager; fail "a paired connection to chatgate"; }
GW="$GW" python3 "$W/chat-client.py" "$SECRET" at2 > "$W/chat-client2.out" 2>&1 && fail "chatgate took a wrong proof"
grepq "401" "$W/chat-client2.out" || { cat "$W/chat-client2.out"; fail "a wrong proof wasn't X 401"; }
journalctl -u chatgate --no-pager | grepq "$SECRET" && fail "chatgate's log has the secret"
"$GW/aera-gateway" update > "$W/update.out" 2>&1 || { cat "$W/update.out"; fail "update with chat"; }
running chatgate
GW="$GW" python3 "$W/chat-client.py" "$SECRET" > "$W/chat-client.out" 2>&1 || { cat "$W/chat-client.out"; fail "an update lost chatgate's secret"; }
"$GW/aera-gateway" remove chat
[ ! -e /etc/systemd/system/chatgate.service ] || fail "remove chat left its unit"
[ ! -e /etc/systemd/system/chat-signal.service ] || fail "remove chat left signal-cli's unit"
[ -s /var/lib/chatgate/secret ] || fail "remove chat took the secret"
"$GW/aera-gateway" install chat --allow 127.0.0.1 > "$W/chat.out" 2>&1 || { cat "$W/chat.out"; fail "install chat again"; }
"$GW/aera-gateway" remove chat --forget
[ ! -e /var/lib/chatgate ] || fail "remove chat --forget left the folder"
rm -rf /opt/signal-cli
ok "chat"

echo "== auto-update: a timer runs update-pi.sh --if-new every HOURS (decided 9 Dec 2026)"
if [ -d "$GW/../.git" ]; then
  "$GW/aera-gateway" auto-update --every 6 > "$W/auto.out" 2>&1 || { cat "$W/auto.out"; fail "auto-update --every 6"; }
  systemd-analyze verify /etc/systemd/system/aera-gateway-autoupdate.service \
    /etc/systemd/system/aera-gateway-autoupdate.timer || fail "the automatic update's units don't verify"
  systemctl is-enabled --quiet aera-gateway-autoupdate.timer || fail "the automatic update's timer isn't on"
  systemctl is-active --quiet aera-gateway-autoupdate.timer || fail "the automatic update's timer isn't running"
  [ -n "$(systemctl show aera-gateway-autoupdate.timer -p NextElapseUSecMonotonic --value)" ] || \
    fail "the automatic update's timer has no next run"
  "$GW/aera-gateway" status | grepq "Automatic update: every 6 hours" || fail "status doesn't show the automatic update"
  "$GW/aera-gateway" auto-update --off > /dev/null
  [ ! -e /etc/systemd/system/aera-gateway-autoupdate.timer ] || fail "auto-update --off left its timer"
  ok "auto-update"
else
  echo "(no git copy here: auto-update not tried)"
fi

echo "== Spotify, as 1.61 and 1.62 left it: an update removes it (decided 28 Nov 2026)"
useradd --system --no-create-home --shell /usr/sbin/nologin spotgate
mkdir -p /opt/spotgate /var/lib/spotgate
printf '#!/bin/sh\nexec sleep infinity\n' > /opt/spotgate/go-librespot
chmod 755 /opt/spotgate/go-librespot
echo "signed in" > /var/lib/spotgate/state.json
mkdir -p /run/aera && mkfifo /run/aera/spotify.pcm
printf '[Service]\nUser=spotgate\nExecStart=/opt/spotgate/go-librespot --config_dir /var/lib/spotgate\n[Install]\nWantedBy=multi-user.target\n' \
  > /etc/systemd/system/spotgate-player.service
printf '[Service]\nUser=spotgate\nExecStart=/usr/bin/python3 /opt/aera-gateway/spotgate.py --port 8581\n[Install]\nWantedBy=multi-user.target\n' \
  > /etc/systemd/system/spotgate.service
systemctl daemon-reload
systemctl enable --now spotgate-player.service
"$GW/aera-gateway" update > "$W/update.out" 2>&1 || { cat "$W/update.out"; fail "update with 1.62's Spotify"; }
grep -q "spotgate removed" "$W/update.out" || { cat "$W/update.out"; fail "update didn't say Spotify went"; }
for u in spotgate spotgate-player; do
  [ ! -e /etc/systemd/system/$u.service ] || fail "$u's unit is still there"
  ! systemctl is-active --quiet $u || fail "$u still runs"
done
[ ! -e /opt/spotgate ] && [ ! -e /var/lib/spotgate ] && [ ! -e /run/aera ] || \
  fail "Spotify's player, pipe or sign-in is still there"
! id spotgate 2>/dev/null || fail "the user spotgate is still there"
ok "Spotify from 1.61 and 1.62 removed by an update"

echo "== dash: dashgate, the dashboard; the gateways tell it through aeragate"
"$GW/aera-gateway" install dash > "$W/dash.out" 2>&1 || { cat "$W/dash.out"; fail "install dash"; }
running dashgate
listens 8888
unit_has dashgate "^ExecStart=/usr/bin/python3 /opt/aera-gateway/dashgate.py --port 8888$"
unit_has dashgate "^User=dashgate"
unit_has dashgate "^RuntimeDirectory=aera-dash"
[ -S /run/aera-dash/events.sock ] || fail "no /run/aera-dash/events.sock"
unit_has dashgate "^SupplementaryGroups=aera-share"
getent group aera-share >/dev/null || fail "no group aera-share"
# (decided 2 Jan 2027) the broker's socket: open to connect, and a program that is no Gateway service is refused
[ "$(stat -c '%a' /run/aera-gateway/shared.sock)" = "666" ] || fail "the shared socket isn't /run/aera-gateway/shared.sock, 0666"
python3 - <<'PY' || fail "the broker didn't refuse a program that is no service"
import socket
c = socket.socket(socket.AF_UNIX); c.settimeout(5); c.connect("/run/aera-gateway/shared.sock")
c.sendall(b"cookies youtube.com\n")
got = c.recv(100)
raise SystemExit(0 if got == b"refused\n" else "answered %r" % got)
PY
# the health line's root job (decided 19 Dec 2026): its program and units root's and not writable by others, and its
# report, in a folder of root's, root's and readable by all, with counts and words only
for f in /opt/aera-gateway /opt/aera-gateway/healthcheck.py /etc/systemd/system/aera-health.service \
         /etc/systemd/system/aera-health.timer; do
  [ "$(stat -c %U "$f")" = root ] && [ $(( 0$(stat -c %a "$f") & 022 )) = 0 ] || fail "$f isn't root's, or is writable by others"
done
systemctl is-enabled --quiet aera-health.timer || fail "the health timer isn't on"
systemctl start aera-health.service || fail "the health report didn't run"
[ "$(stat -c '%U %a' /var/lib/aera-health)" = "root 755" ] || fail "/var/lib/aera-health isn't root's 755"
[ "$(stat -c '%U %a' /var/lib/aera-health/health.json)" = "root 644" ] || fail "health.json isn't root's 644"
python3 - <<'PY'
import json
d = json.load(open("/var/lib/aera-health/health.json"))
assert set(d) <= {"at", "days", "sd", "fs", "throttled", "smart"}, d
assert all(isinstance(d[k], int) for k in ("at", "days", "sd", "fs")), d
print("ok: the health report: root's, counts and words only")
PY
systemctl is-active --quiet ecalgate || "$GW/aera-gateway" install dav > /dev/null
python3 - <<'PY'
import json, time, urllib.request
urllib.request.urlopen("http://127.0.0.1:8180/", timeout=30).read()
for _ in range(20):
    d = json.loads(urllib.request.urlopen("http://127.0.0.1:8888/status.json", timeout=30).read())
    svc = {s["key"]: s for s in d["services"]}
    if svc["dav"]["total"] >= 1:
        break
    time.sleep(0.5)
assert svc["dav"]["state"] == "running" and svc["dav"]["since"], svc["dav"]
assert svc["dav"]["total"] >= 1, svc["dav"]          # told by ecalgate, in its own sandbox
assert svc["radio"]["state"] == "not installed", svc["radio"]
# its version, told by the running process itself (decided 19 Dec 2026): within seconds, the installed one
for _ in range(60):
    d = json.loads(urllib.request.urlopen("http://127.0.0.1:8888/status.json", timeout=30).read())
    svc = {s["key"]: s for s in d["services"]}
    v = svc["dav"].get("version") or {}
    if v.get("state") == "ok" and v.get("told") and v["told"] == v.get("installed"):
        break
    time.sleep(0.5)
else:
    raise SystemExit("FAIL: ecalgate's version isn't told by its process: %r %r" % (svc["dav"], d["gateway"]))
st = d.get("storage")                  # the Storage section (decided 19 Dec 2026): disks, and a row for the logs
assert st and st["disks"] and any(r["label"] == "logs" for r in st["rows"]), st
assert d["gateway"]["where"] == "systemd" and d["gateway"]["version"], d["gateway"]
assert d["ataris"] and d["ataris"][0]["ip"] == "127.0.0.1", d["ataris"]
page = urllib.request.urlopen("http://127.0.0.1:8888/", timeout=30)
assert b"AERA-Gateway" in page.read() and "script-src 'self'" in page.headers["Content-Security-Policy"]
print("ok: the page, each service's state from systemd, a dav connection counted")
PY
# the admin pages (decided 28 Nov 2026): a password from a script's stdin,
# HTTPS with the Pi's own certificate, a service's log and a change of its
# settings done as root by dashadmin, through the installer at the place
# update-pi.sh links it to
ln -sfn "$GW/aera-gateway" /usr/local/bin/aera-gateway
echo "tea at four" | "$GW/aera-gateway" install dash --password > "$W/dash.out" 2>&1 || \
  { cat "$W/dash.out"; fail "install dash --password"; }
grep -q "tea at four" "$W/dash.out" /etc/systemd/system/dashgate.service /etc/aera-gateway/dash-admin && \
  fail "the admin password is in the clear"
unit_has dashgate "^ExecStart=/usr/bin/python3 /opt/aera-gateway/dashgate.py --port 8888 --admin-port 8889$"
running dashgate
listens 8889
[ "$(stat -c '%a %U %G' /etc/aera-gateway/dash-admin)" = "640 root dashgate" ] || fail "the password's hash isn't root's"
[ "$(stat -c '%a %U' /var/lib/dashgate/admin.key)" = "600 dashgate" ] || fail "the certificate's key is open"
[ "$(stat -c '%a %U %G' /var/lib/dashgate-admin)" = "750 root dashgate" ] || fail "dashadmin's answers are open"
systemctl is-active --quiet dashgate-admin.path || fail "dashgate-admin.path isn't watching"
python3 - <<'PY'
import http.client, re, ssl, subprocess, time
from urllib.parse import urlencode
ctx = ssl.create_default_context(cafile="/var/lib/dashgate/admin.crt")
ctx.check_hostname = False              # (127.0.0.1 here; the Pi's own names and addresses in its certificate)
def ask(method, path, form=None, cookie=None):
    c = http.client.HTTPSConnection("127.0.0.1", 8889, timeout=180, context=ctx)
    # (what a browser sends with a form: its page's origin, or "null")
    h = {"Content-Type": "application/x-www-form-urlencoded", "Origin": "null"} if form is not None else {}
    if cookie:
        h["Cookie"] = cookie
    c.request(method, path, body=urlencode(form) if form is not None else None, headers=h)
    r = c.getresponse()
    return r.status, r, r.read().decode()
st, r, body = ask("GET", "/")
assert st == 200 and 'type="password"' in body, (st, body[:200])
assert ask("POST", "/login", {"password": "wrong"})[0] == 403
st, r, _ = ask("POST", "/login", {"password": "tea at four"})
assert st == 303, st
cookie = r.getheader("Set-Cookie").split(";")[0]
st, _, body = ask("GET", "/s/dav", cookie=cookie)
assert st == 200 and "Statistics" in body and "ecalgate" in body, (st, body[:300])
assert "Started" in body or "ecalgate" in body.split("Log", 1)[1], "no log lines"
csrf = re.search(r'name="csrf" value="([^"]+)"', body).group(1)
st, _, _ = ask("POST", "/s/dav", {"csrf": csrf, "do": "set", "allow": "127.0.0.1", "has_allow_local": "1",
                                  "has_verbose": "1", "verbose": "1"}, cookie)
assert st == 303, st
st, _, body = ask("GET", "/s/dav", cookie=cookie)
assert "Done" in body, body[:2000]
unit = open("/etc/systemd/system/ecalgate.service").read()
assert "--allow 127.0.0.1" in unit and " -v" in unit, unit
assert subprocess.run(["systemctl", "is-active", "--quiet", "ecalgate"]).returncode == 0
st, _, _ = ask("POST", "/s/dav", {"csrf": "not it", "do": "restart"}, cookie)
assert st == 403, st
print("ok: the admin pages over HTTPS: signed in, a log, a change done by the installer as root, a bad token refused")
PY
! journalctl -u dashgate --no-pager | grepq "tea at four" || fail "the admin password is in the journal"
"$GW/aera-gateway" install dav --allow any --no-verbose > /dev/null
"$GW/aera-gateway" update > "$W/update.out" 2>&1 || { cat "$W/update.out"; fail "update with dash"; }
unit_has dashgate "dashgate.py --port 8888 --admin-port 8889$"
running dashgate
"$GW/aera-gateway" install dash --no-admin > /dev/null
unit_has dashgate "dashgate.py --port 8888$"
[ ! -e /etc/aera-gateway/dash-admin ] || fail "--no-admin left the password"
"$GW/aera-gateway" remove dash
[ ! -e /etc/systemd/system/dashgate.service ] || fail "remove dash left its unit"
[ ! -e /etc/systemd/system/dashgate-admin.path ] || fail "remove dash left dashadmin's job"
rm -f /usr/local/bin/aera-gateway
ok "dash"

echo "== claude: the recipe leaves what ClaudeST's pi/install.sh left, then takes AERA-Gateway's own bridge"
snap() {
  mkdir -p "$1"
  grep -v '^#' /etc/claude-st/claude-st.env > "$1/env"    # the settings; the notes name today's commands
  stat -c '%a %U:%G' /etc/claude-st/claude-st.env > "$1/env.stat"
  cp /etc/systemd/system/claude-st.service "$1/unit"
  stat -c '%a' /etc/systemd/system/claude-st.service > "$1/unit.stat"
  (cd /opt/claude-st/bridge && for f in *; do echo "$f $(stat -c %a "$f") $(md5sum < "$f")"; done) > "$1/bridge"
  getent passwd claude-st | cut -d: -f6,7 > "$1/user"
  # (its groups no longer: pi/install.sh put it in dialout for the serial cable, gone with ClaudeST 2.3)
}
# pi/install.sh 1.34 stops quietly on a Pi without --allow in its settings
# (a new one, serial, --atari any): grep finds nothing and pipefail ends it
sed -i "s/^cur_atari=\$(grep -o -- '--allow \[^ \]\*' <<<\"\$args\"/cur_atari=\$( (grep -o -- '--allow [^ ]*' <<<\"\$args\" || true)/" \
  "$W/ClaudeST/pi/install.sh"
grep -q "|| true) | awk" "$W/ClaudeST/pi/install.sh" || fail "can't mend pi/install.sh's --allow line"
"$W/ClaudeST/pi/install.sh" --network --atari 192.168.1.60 --backend demo < /dev/null
snap "$W/old"
"$W/ClaudeST/pi/install.sh" --uninstall
rm -rf /etc/claude-st /var/lib/claude-st
userdel claude-st
"$GW/aera-gateway" install claude --from "$W/ClaudeST" --network --atari 192.168.1.60 --backend demo < /dev/null
snap "$W/new"
diff -r "$W/old" "$W/new" || fail "the claude recipe differs from pi/install.sh"
sleep 3
running claude-st
listens 2323
sed -i 's/^CLAUDE_SESSION_KEY=$/CLAUDE_SESSION_KEY=sk-test-not-a-key/' /etc/claude-st/claude-st.env
# an update takes the bridge that comes with AERA-Gateway (claude-st/, moved
# from ClaudeST on 9 Nov 2026), every setting and key kept
"$GW/aera-gateway" update < /dev/null
grep -q "^CLAUDE_SESSION_KEY=sk-test-not-a-key$" /etc/claude-st/claude-st.env || fail "update lost the key"
grep -q "^CLAUDE_ST_ARGS=--backend demo --tcp 0.0.0.0:2323 --allow 192.168.1.60$" /etc/claude-st/claude-st.env \
  || fail "update changed the settings"
for f in claude_bridge.py backends.py atari_text.py requirements.txt; do
  cmp -s "$GW/claude-st/bridge/$f" "/opt/claude-st/bridge/$f" || fail "update didn't put AERA-Gateway's $f in place"
done
[ ! -e /opt/claude-st/bridge/test_bridge.py ] || fail "the bridge's tests were installed"
cmp -s "$GW/claude-st/claude-st.service" /etc/systemd/system/claude-st.service || fail "the unit isn't AERA-Gateway's"
grep -q "^AERA-Gateway " /opt/claude-st/SOURCE || fail "SOURCE doesn't name AERA-Gateway"
sleep 3
running claude-st
listens 2323
"$GW/aera-gateway" remove claude
[ -e /etc/claude-st/claude-st.env ] || fail "remove took ClaudeST's settings"
[ ! -e /opt/claude-st ] || fail "remove left /opt/claude-st"
ok "claude"
echo "All good."
