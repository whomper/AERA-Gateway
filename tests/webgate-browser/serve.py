# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 AERA | Erez Yaary
"""webgate with --browser for tests/webgate-browser.sh: the proxy on
PORT, the extension's side on 127.0.0.1:8281 (where webgate-ext asks),
and a site on SITE whose page shows its cookies by script and notes the
Cookie headers it was sent. Usage: serve.py GATEWAY_DIR WORK PORT SITE"""
import html
import http.server
import os
import sys
import threading
from http.server import ThreadingHTTPServer

gateway, work, port, site = sys.argv[1], sys.argv[2], int(sys.argv[3]), int(sys.argv[4])
sys.path.insert(0, gateway)
import webgate  # noqa: E402

webgate.Config.browser = True
webgate.Config.allow_local = True       # the site is on 127.0.0.1
webgate.Config.verbose = True
webgate.Config.snapshot_wait = 30
heard = open(os.path.join(work, "site-heard.txt"), "a")


class Site(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        heard.write("%s %s\n" % (self.path, self.headers.get("Cookie")))
        heard.flush()
        b = (b'<!DOCTYPE html><title>C</title><p id=p>no script</p><script>'
             b'document.getElementById("p").textContent = "jar[" + document.cookie + "]"</script>')
        self.send_response(200)
        self.send_header("Content-Type", "text/html")
        self.send_header("Content-Length", str(len(b)))
        self.end_headers()
        self.wfile.write(b)

    def do_POST(self):
        """a login: what came, and from where; the site's own cookie set"""
        body = self.rfile.read(int(self.headers.get("Content-Length") or 0)).decode()
        heard.write("POST %s %s\n" % (self.path, self.headers.get("Cookie")))
        heard.flush()
        b = ("<!DOCTYPE html><title>In</title><p>posted[%s] origin[%s] type[%s]" % (
            html.escape(body), html.escape(self.headers.get("Origin") or ""),
            html.escape(self.headers.get("Content-Type") or ""))).encode()
        self.send_response(200)
        self.send_header("Content-Type", "text/html")
        self.send_header("Set-Cookie", "sid=the-sites-login; Path=/; Max-Age=3600")
        self.send_header("Content-Length", str(len(b)))
        self.end_headers()
        self.wfile.write(b)

    def log_message(self, *a):
        pass


for p, h in ((8281, webgate.ExtHandler), (port, webgate.Handler), (site, Site)):
    s = ThreadingHTTPServer(("127.0.0.1", p), h)
    s.daemon_threads = True
    threading.Thread(target=s.serve_forever, daemon=True).start()
print("READY", flush=True)
threading.Event().wait()
