# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 AERA | Erez Yaary
"""dashgate's admin pages for a real browser (tests/admin-browser.sh): the
pages over HTTPS on 127.0.0.1:PORT with a certificate made here, a password
of the test's own, a webgate unit to show and change, and a stand-in for
dashadmin (as root it would run the installer) that notes each request.

    python3 serve.py GATEWAY_DIR WORK_DIR PORT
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

work, port = sys.argv[2], int(sys.argv[3])
cert, key = os.path.join(work, "admin.crt"), os.path.join(work, "admin.key")
subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "1", "-subj", "/CN=aera-gateway",
                "-keyout", key, "-out", cert], check=True, capture_output=True)
with open(os.path.join(work, "dash-admin"), "w") as f:
    f.write(dashadmin.hash_password("tea at four", iterations=100000) + "\n")
os.makedirs(os.path.join(work, "units"), exist_ok=True)
with open(os.path.join(work, "units", "webgate.service"), "w") as f:
    f.write("[Service]\nExecStart=/usr/bin/python3 /opt/aera-gateway/webgate.py --port 8280 --allow 192.168.1.60\n")
C = dashgate.Config
C.units, C.admin_password = os.path.join(work, "units"), os.path.join(work, "dash-admin")
C.admin_request, C.admin_result = os.path.join(work, "admin", "request.json"), os.path.join(work, "result.json")
asked = os.path.join(work, "asked.jsonl")


def helper():
    while True:
        if os.path.exists(C.admin_request):
            with open(C.admin_request) as f:
                req = dashadmin.request(json.load(f))
            os.unlink(C.admin_request)
            with open(asked, "a") as f:
                f.write(json.dumps(req) + "\n")
            with open(C.admin_result, "w") as f:
                json.dump({"id": req["id"], "ok": True, "text": "192.168.1.60 went to example.org"}, f)
        time.sleep(0.05)


threading.Thread(target=helper, daemon=True).start()
dashgate.AdminHandler.stats, dashgate.AdminHandler.admin = dashgate.Stats(), dashgate.Admin()
srv = dashgate.AdminServer(("127.0.0.1", port), dashgate.AdminHandler, cert, key)
print("READY", flush=True)
srv.serve_forever()
