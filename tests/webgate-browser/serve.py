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


# a forum's page, made from scratch: Quick links a dropdown its script
# opens (phpBB's way: .dropdown-visible on its container, the .dropdown
# shown), a link its script sends elsewhere, and a line a listener on the
# whole document answers (jQuery's delegation)
FORUM = (b'<!DOCTYPE html><title>Forum</title><body><div id=page>'
         b'<ul class=nav><li class="dropdown-container"><a href="#" class="dropdown-trigger" id=ql>Quick links</a>'
         b'<div class="dropdown" style="display:none"><ul><li><a href="/faq">FAQ</a></li>'
         b'<li><a href="/members">Members</a></li></ul></div></li></ul>'
         b'<p><a href="#" id=go>Go on</a> <a href="/plain" id=plain>Plain</a></p>'
         b'<span id=deleg style="cursor:pointer">Delegated</span><p id=out></p>'
         b'<i id=spin class=spinner></i></div><div id=feed>' +
         b''.join(b'<p><img class=lazy src="data:image/gif;base64,R0lGODlhAQABAAAAACw=" alt=""><span data-age=0>'
                  b'a post</span></p>' for _ in range(40)) +
         b'</div><div id=dm data-state=closed><style>.menu{display:none}[data-state=open] .menu{display:block}</style>'
         b'<button id=dmb>Account</button><div class=menu>Sign out</div></div><script>'
         b'document.querySelector(".dropdown-trigger").addEventListener("click", function (e) {'
         b' e.preventDefault(); var m = document.createElement("div"); document.body.appendChild(m);'
         b' m.offsetWidth; document.body.removeChild(m);'     # (measuring, as phpBB\'s jQuery does)
         b' var c = this.parentNode; c.classList.toggle("dropdown-visible");'
         b' c.querySelector(".dropdown").style.display = c.classList.contains("dropdown-visible") ? "block" : "none"; });'
         b'document.getElementById("go").addEventListener("click", function (e) {'
         b' e.preventDefault(); location.href = "/busy"; });'
         b'setInterval(function () { document.getElementById("spin").classList.toggle("on"); }, 100);'
         # (what a page's own scripts write all the time, unseen: a lazy picture's src set again, a data-*
         # counter: 40 parts each, which made a press send the whole body, 14 Dec 2026)
         b'setInterval(function () { document.querySelectorAll("#feed img").forEach(function (i) {'
         b' i.setAttribute("src", i.getAttribute("src")); });'
         b' document.querySelectorAll("#feed span").forEach(function (t) { t.dataset.age = +t.dataset.age + 1; }); }, 100);'
         b'document.getElementById("dmb").addEventListener("click", function () {'
         b' document.getElementById("dm").dataset.state = "open"; });'     # (a menu its CSS shows by data-state)
         b'document.addEventListener("click", function (e) {'
         b' if (e.target.id === "deleg") document.getElementById("out").textContent = "answered"; });'
         b'</script>')


# an app's loading shell (a React root with one grey box while its data
# comes, 12 Dec 2026): one fills it after 3 s, the other never does
SHELL = (b'<!DOCTYPE html><title>App</title><body><div id=root><div style="direction: rtl;">'
         b'<div style="height: 100vh; width: 100%; background: rgb(245,245,245);"></div></div></div>')
SHELL_LATE = SHELL + (b'<script>setTimeout(function () { document.getElementById("root").innerHTML ='
                      b' "<h1>The statements came</h1><p>Twelve of them, as the data said.</p>"; }, 3000)</script>')
# a page whose text never stops changing (a ticking clock): sent at MOST,
# or sooner when a press went to it
BUSY = (b'<!DOCTYPE html><title>Busy</title><p id=p>no script</p><p id=t>0</p><script>'
        b'document.getElementById("p").textContent = "jar[" + document.cookie + "]";'
        b'setInterval(function () { var t = document.getElementById("t"); t.textContent = +t.textContent + 1; }, 100)'
        b'</script>')
# an app's loading screen with its own words, a hidden field and a logo
# (13 Dec 2026): not content; its page comes after 3 s
LOADER_LATE = (b'<!DOCTYPE html><title>App</title><body><input type=hidden name=t value=x>'
               b'<svg width=120 height=120><circle cx=60 cy=60 r=50 fill=teal /></svg>'
               b'<div id=root><div class="app-loader"><div class=spinner></div>Please wait while we load your invoice'
               b'</div></div><script>setTimeout(function () { document.getElementById("root").innerHTML ='
               b' "<h1>The invoice came</h1><p>Amount due, as the data said.</p>"; }, 3000)</script>')
PAGES = {"/forum": FORUM, "/shell-late": SHELL_LATE, "/shell-empty": SHELL, "/busy": BUSY, "/loader-late": LOADER_LATE}

# a forum behind Cloudflare (12 Dec 2026): its page sets the pass (an
# HttpOnly cookie, as cf_clearance), and its avatar answers the check to
# any request without it, as webgate's own are
PASSED = (b'<!DOCTYPE html><title>Forum</title><p>Welcome back, a member.</p>'
          b'<img src="/avatar.png" alt="avatar">')
CHECK = b'<!DOCTYPE html><title>Just a moment...</title><p>Enable JavaScript and cookies to continue'


def avatar(w=120, h=120):
    """a blue square as a PNG, made without Pillow (this job hasn't it)"""
    import struct
    import zlib

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data) & 0xFFFFFFFF)
    rows = b"".join(b"\0" + bytes((30, 90, 200)) * w for _ in range(h))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


AVATAR = avatar()


class Site(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        heard.write("%s %s\n" % (self.path, self.headers.get("Cookie")))
        heard.flush()
        if self.path == "/passed":
            self.send_response(200)
            self.send_header("Content-Type", "text/html")
            self.send_header("Set-Cookie", "pass=cleared; Path=/; HttpOnly; Max-Age=3600")
            self.send_header("Content-Length", str(len(PASSED)))
            self.end_headers()
            self.wfile.write(PASSED)
            return
        if self.path == "/avatar.png":
            ok = "pass=cleared" in (self.headers.get("Cookie") or "")
            body = AVATAR if ok else CHECK
            self.send_response(200 if ok else 403)
            self.send_header("Content-Type", "image/png" if ok else "text/html")
            if not ok:
                self.send_header("cf-mitigated", "challenge")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
            return
        if self.path in PAGES:
            self.send_response(200)
            self.send_header("Content-Type", "text/html")
            self.send_header("Content-Length", str(len(PAGES[self.path])))
            self.end_headers()
            self.wfile.write(PAGES[self.path])
            return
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
