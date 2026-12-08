# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 AERA | Erez Yaary
"""What a Gateway is, as lines to compare: run on a computer the installer
set up (python3 - < tests/manifest.py). tests/docker.sh compares the
Docker image's with a real install's with the same settings (decided
6 Dec 2026: the image is an exact copy of the Gateway):
  - every unit and drop-in the installer wrote, line by line, and which
    are enabled;
  - the units running, and the ports listening;
  - the services' users and their groups;
  - the programs in /opt (the gateways' code by its sum; what is built or
    fetched there by its name);
  - what each service says it is (/version, /status).
The image's own units (aera-gateway-data, -docker, -log, and those it
masks) are its alone, and Samba's share isn't in it (docs/DOCKER.md).
/opt/translategate isn't compared: the image has translate's engine in
its venv, beside the stand-in engine both run in CI."""

import glob
import hashlib
import os
import re
import subprocess
import urllib.request

OURS = re.compile(r"^(emailgate|ecalgate|eftpgate|webgate|pdfgate|translategate|radiogate|updategate|videogate|backupgate|"
                  r"dashgate|claude-st|aera-word|aera-wordconv|aera-translate|aera-word-users|aerahelper)")
DOCKER_OWN = re.compile(r"^aera-gateway-(data|docker|log)\.service$")
# the services' ports (on the host's network, the host's own are there too)
PORTS = {110, 143, 587, 2121, 2323, 8180, 8280, 8380, 8480, 8580, 8680, 8780, 8980, 8888, 8889}


def out(*cmd):
    return subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                          universal_newlines=True).stdout


def sha(path):
    with open(path, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()[:16]


lines = []
for path in sorted(glob.glob("/etc/systemd/system/**", recursive=True)):
    name = os.path.relpath(path, "/etc/systemd/system")
    base = os.path.basename(name)
    if not OURS.match(base) or DOCKER_OWN.match(base):
        continue
    if os.path.islink(path):
        lines.append("link %s -> %s" % (name, os.readlink(path)))
    elif os.path.isfile(path):
        with open(path) as f:
            lines += ["unit %s: %s" % (name, line.rstrip("\n")) for line in f]
for unit in out("systemctl", "list-units", "--all", "--plain", "--no-legend", "--type=service,socket,timer,path"
                ).splitlines():
    words = unit.split()
    if words and OURS.match(words[0]) and "@" not in words[0]:
        lines.append("state %s %s" % (words[0], words[3]))
for p in sorted({int(m) for m in re.findall(r":(\d+)\s", out("ss", "-ltnH"))} & PORTS):
    lines.append("port %d" % p)
for entry in sorted(out("getent", "passwd").splitlines()):
    user = entry.split(":")[0]
    if OURS.match(user):
        lines.append("user %s: %s" % (user, " ".join(sorted(out("id", "-nG", user).split()))))
for path in sorted(glob.glob("/opt/aera-gateway/**", recursive=True)):
    if os.path.isfile(path):
        lines.append("file %s %s" % (path, sha(path)))
for d in ("/opt/aera-gateway-pdf", "/opt/aera-gateway-pens", "/opt/aera-gateway-jsc", "/opt/videogate",
          "/opt/claude-st/bridge"):
    for path in sorted(glob.glob(d + "/*")):
        lines.append("there %s" % path)
for port, path in ((8180, "/"), (8380, "/version"), (8480, "/status"), (8580, "/version"), (8680, "/version"),
                   (8780, "/version"), (8980, "/v1/")):
    try:
        with urllib.request.urlopen("http://127.0.0.1:%d%s" % (port, path), timeout=20) as r:
            text = r.read().decode("utf-8", "replace")
    except OSError as e:
        text = "(%s)" % type(e).__name__
    # (what changes from one minute to the next: how long it has run, the connections)
    for line in text.splitlines()[:8]:
        if not re.match(r"(uptime|since|requests|connections|load|free)\b", line):
            lines.append("says %d%s: %s" % (port, path, line))
print("\n".join(lines))
