# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 AERA | Erez Yaary
"""The README's pictures of the dashboard and its Configure pages
(tools/readme-pictures/make.sh): dashgate's own pages, filled with a made-up
Gateway (its services, two Ataris on 192.168.1.x and where they went), served
on 127.0.0.1 for a real Chromium to photograph. Nothing comes from a real
Gateway.

    python3 serve.py GATEWAY_DIR WORK_DIR PORT ADMIN_PORT
"""
import json
import os
import subprocess
import sys
import threading
import time

sys.path.insert(0, sys.argv[1])
import dashadmin  # noqa: E402
import dashgate  # noqa: E402

work, port, admin_port = sys.argv[2], int(sys.argv[3]), int(sys.argv[4])
NOW = time.time()
UP = NOW - 3 * 86400 - 5 * 3600

# the made-up Gateway: what systemd would say of each service
ARGS = {
    "mail": ["--allow", "192.168.1.60,192.168.1.61", "imap.gmail.com", "smtp.gmail.com"],
    "dav": ["--allow", "192.168.1.60,192.168.1.61"],
    "ftp": ["--allow", "192.168.1.60,192.168.1.61"],
    "web": ["--allow", "192.168.1.60,192.168.1.61", "--browser"],
    "pdf": ["--allow", "192.168.1.60,192.168.1.61"],
    "radio": ["--allow", "192.168.1.60,192.168.1.61"],
    "update": ["--allow", "192.168.1.60,192.168.1.61"],
    "video": ["--allow", "192.168.1.60,192.168.1.61"],
    "backup": ["--allow", "192.168.1.60,192.168.1.61"],
    "claude": ["--allow", "192.168.1.60"],
}
FOUND = {k: {"state": "running", "since": UP, "args": a} for k, a in ARGS.items()}
dashgate.from_systemd = lambda run=None: {k: dict(v) for k, v in FOUND.items()}
dashgate.tcp_peers = lambda proc=None: {8280: [("192.168.1.60", 51234)], 8780: [("192.168.1.61", 50122)]}
dashgate.computer = lambda: {"mem_total": 4 << 30, "mem_used": int(1.3 * (1 << 30)), "disk_total": 59 << 30,
                             "disk_used": 17 << 30, "load": 12, "temp": 48, "up_since": UP}
dashgate.model = lambda: "Raspberry Pi 4 Model B Rev 1.5"
dashgate.own_address = lambda host_header="": "192.168.1.20"
dashgate.auto_update = lambda: 24
dashgate.unit_stats = lambda user, run=None: {"memory": 38 << 20, "cpu_ns": 412 * 10 ** 9, "restarts": 0,
                                              "pid": 812}
dashgate.Config.admin_port = admin_port

# what the Ataris did over the last hours
clock = [NOW - 7.5 * 3600]
stats = dashgate.Stats(now=lambda: clock[0])
VISITS = [
    ("mail", "192.168.1.60", "imap.gmail.com"), ("web", "192.168.1.60", "en.wikipedia.org"),
    ("dav", "192.168.1.61", "caldav.icloud.com"), ("web", "192.168.1.60", "www.bbc.co.uk"),
    ("radio", "192.168.1.61", "stream.example-radio.org"), ("mail", "192.168.1.61", "imap.mail.me.com"),
    ("video", "192.168.1.61", "www.youtube.com"), ("pdf", "192.168.1.60", ""),
    ("web", "192.168.1.60", "news.ycombinator.com"), ("update", "192.168.1.60", "github.com"),
    ("backup", "192.168.1.61", ""), ("mail", "192.168.1.60", "smtp.gmail.com"),
    ("web", "192.168.1.61", "www.atari-forum.com"), ("claude", "192.168.1.60", ""),
]
for i in range(150):
    key, ip, host = VISITS[i % len(VISITS)]
    clock[0] += 7.5 * 3600 / 150
    stats.seen(key, ip, True)
    if host:
        stats.went(key, ip, host)
clock[0] = NOW
stats.seen("web", "192.168.1.72", False)
stats.now = time.time

# the admin pages: a certificate, a password, and a stand-in for dashadmin
cert, key = os.path.join(work, "admin.crt"), os.path.join(work, "admin.key")
subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "1", "-subj", "/CN=aera-gateway",
                "-keyout", key, "-out", cert], check=True, capture_output=True)
with open(os.path.join(work, "dash-admin"), "w") as f:
    f.write(dashadmin.hash_password("pictures only", iterations=100000) + "\n")
os.makedirs(os.path.join(work, "units"), exist_ok=True)
C = dashgate.Config
C.units, C.admin_password = os.path.join(work, "units"), os.path.join(work, "dash-admin")
C.admin_request, C.admin_result = os.path.join(work, "admin", "request.json"), os.path.join(work, "result.json")
LOG = "\n".join("%s webgate: 192.168.1.60 went to %s" % (time.strftime("%H:%M:%S", time.localtime(NOW - 60 * n)), h)
                for n, h in ((9, "en.wikipedia.org"), (7, "www.bbc.co.uk"), (4, "news.ycombinator.com"),
                             (2, "www.atari-forum.com"), (1, "en.wikipedia.org")))


def helper():
    while True:
        if os.path.exists(C.admin_request):
            with open(C.admin_request) as f:
                req = dashadmin.request(json.load(f))
            os.unlink(C.admin_request)
            with open(C.admin_result, "w") as f:
                json.dump({"id": req["id"], "ok": True, "text": LOG if req["do"] == "log" else "Done."}, f)
        time.sleep(0.05)


threading.Thread(target=helper, daemon=True).start()
dashgate.Handler.stats = stats
dashgate.AdminHandler.stats, dashgate.AdminHandler.admin = stats, dashgate.Admin()
dash = dashgate.Server(("127.0.0.1", port), dashgate.Handler)
threading.Thread(target=dash.serve_forever, daemon=True).start()
adm = dashgate.AdminServer(("127.0.0.1", admin_port), dashgate.AdminHandler, cert, key)
print("READY", flush=True)
adm.serve_forever()
