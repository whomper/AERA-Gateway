#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 AERA | Erez Yaary
"""sharegate - what one Gateway service may ask of another, through the Gateway
(decided 2 Jan 2027: "EWeb is the owner of web cookies, other services can ask
the gateway based on permissions and it in turn asks EWeb"). It runs inside
the dashboard's process (dashgate).

A service connects to the Gateway's socket and asks for a shared resource;
the Gateway knows who is asking (the kernel says which user, SO_PEERCRED),
looks in the owner's list of what that service may ask, and asks the resource's
owner over the owner's own socket. The first resource is a site's cookies:

    /run/aera-gateway/shared.sock     anyone on this computer may connect; who
                                      may have what is the list's, not the file's
        cookies SITE\\n               SITE: a lowercase host name, e.g. youtube.com
      -> ok LEN\\n<LEN bytes>         Netscape cookies.txt text, 1 MB at most
         none\\n                     allowed, but the owner has none (or didn't answer in time)
         refused\\n                  this service may not have that site's cookies, or a bad request

    /run/webgate/share.sock           webgate's own (EWeb's): the same ask and answers,
                                      for the Gateway alone (webgate:aera-share 0660); it also answers
                                      `held\\n` (what it holds, no values) and `forget SITE\\n`

    /etc/aera-gateway/shared.json     the owner's list (root:aera-share 0640, written
                                      by dashadmin; webgate reads it too): {"video": ["youtube.com"]}; nothing is
                                      allowed until it says so

The Gateway keeps no cookie anywhere: the answer goes from the owner's socket to
the asker and is forgotten. The log names the service and the site, never what
was sent. One request to a connection. Standard Python 3 only.
"""

import json
import os
import pwd
import re
import socket
import struct
import threading
import time

SOCKET = "/run/aera-gateway/shared.sock"
WEB_SOCKET = "/run/webgate/share.sock"
PERMISSIONS = "/etc/aera-gateway/shared.json"
MAX_BYTES = 1 << 20             # the largest answer taken
REQUEST_WAIT = 3.0              # seconds an asker has to send its line
OWNER_WAIT = 2.0                # seconds the owner has to answer
LINE_MAX = 300
SITE = re.compile(r"[a-z0-9]([a-z0-9-]*[a-z0-9])?(\.[a-z0-9]([a-z0-9-]*[a-z0-9])?)+")

# a service's user is its unit's name: the user -> its key in the Gateway's table
USERS = {"emailgate": "mail", "ecalgate": "dav", "eftpgate": "ftp", "webgate": "web", "pdfgate": "pdf",
         "translategate": "translate", "radiogate": "radio", "updategate": "update", "videogate": "video",
         "backupgate": "backup", "netgate": "net", "chatgate": "chat", "claude-st": "claude"}


def site_ok(site):
    return isinstance(site, str) and len(site) <= 253 and SITE.fullmatch(site) is not None


def permissions(path=PERMISSIONS):
    """{service key: [sites]} the owner allowed; what isn't a site of a known service is left out, and
    a missing or damaged list allows nothing"""
    try:
        with open(path) as f:
            d = json.load(f)
    except (OSError, ValueError):
        return {}
    out = {}
    if isinstance(d, dict):
        for k, sites in d.items():
            if k in USERS.values() and isinstance(sites, list):
                out[k] = sorted({s for s in sites if site_ok(s)})
    return out


def parse_ask(line):
    """the site of a well-formed "cookies SITE", else None"""
    try:
        text = line.decode("ascii")
    except UnicodeDecodeError:
        return None
    if not text.endswith("\n"):
        return None
    words = text[:-1].split(" ")
    if len(words) == 2 and words[0] == "cookies" and site_ok(words[1]):
        return words[1]
    return None


def read_line(conn, limit, wait):
    """(the first line, newline included and at most limit bytes, and whatever came after it) within wait
    seconds, or (None, b"")"""
    end = time.monotonic() + wait
    data = b""
    while b"\n" not in data[:limit]:
        left = end - time.monotonic()
        if left <= 0 or len(data) >= limit:
            return None, b""
        conn.settimeout(left)
        try:
            chunk = conn.recv(65536)
        except OSError:
            return None, b""
        if not chunk:
            return None, b""
        data += chunk
    i = data.index(b"\n")
    return data[:i + 1], data[i + 1:]


def read_exactly(conn, n, end, data=b""):
    """n bytes (data already read counts) within the time, or None"""
    while len(data) < n:
        left = end - time.monotonic()
        if left <= 0:
            return None
        conn.settimeout(left)
        try:
            chunk = conn.recv(min(65536, n - len(data)))
        except OSError:
            return None
        if not chunk:
            return None
        data += chunk
    return data[:n]


def owner_call(line, path=WEB_SOCKET, wait=OWNER_WAIT):
    """(word, bytes) of webgate's answer to one line: ("ok", bytes) for `ok LEN` and its bytes, or "none" or "refused";
    a missing socket, a wrong answer or none in time is "none" """
    end = time.monotonic() + wait
    try:
        with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as c:
            c.settimeout(wait)
            c.connect(path)
            c.sendall(line.encode("ascii"))
            head, rest = read_line(c, 64, max(0.01, end - time.monotonic()))
            if head is None:
                return "none", b""
            words = head.decode("ascii", "replace").split()
            if words in (["refused"], ["none"]):
                return words[0], b""
            if len(words) == 2 and words[0] == "ok" and words[1].isdigit() and 0 <= int(words[1]) <= MAX_BYTES:
                data = read_exactly(c, int(words[1]), end, rest) if int(words[1]) else b""
                return ("ok", data) if data is not None else ("none", b"")
            return "none", b""
    except OSError:
        return "none", b""


def ask_owner(site, path=WEB_SOCKET, wait=OWNER_WAIT):
    """(word, bytes) of webgate's answer to "cookies SITE": ("ok", text), ("none", b"") or ("refused", b"")"""
    word, data = owner_call("cookies %s\n" % site, path, wait)
    return ("none", b"") if word == "ok" and not data else (word, data)


def held(path=WEB_SOCKET):
    """[(site, count, seconds ago, Atari's address)] webgate holds (no value): the admin page's; [] when none or
    it doesn't answer"""
    word, data = owner_call("held\n", path)
    rows = []
    if word == "ok":
        for line in data.decode("utf-8", "replace").splitlines():
            f = line.split("\t")
            if len(f) == 4 and site_ok(f[0]) and f[1].isdigit() and f[2].isdigit():
                rows.append((f[0], int(f[1]), int(f[2]), f[3][:64]))
    return rows


def forget(site, path=WEB_SOCKET):
    """True when webgate has deleted the site's set"""
    return site_ok(site) and owner_call("forget %s\n" % site, path)[0] == "ok"


def peer_user(conn):
    """the name of the user on the other end of a Unix connection, or None"""
    try:
        pid, uid, gid = struct.unpack("3i", conn.getsockopt(socket.SOL_SOCKET, socket.SO_PEERCRED,
                                                             struct.calcsize("3i")))
        return pwd.getpwuid(uid).pw_name
    except (OSError, KeyError, struct.error):
        return None


class Broker:
    def __init__(self, perms=PERMISSIONS, owner=WEB_SOCKET, log=print, now=time.time, user_of=peer_user):
        self.perms, self.owner, self.log, self.now, self.user_of = perms, owner, log, now, user_of
        self.lock = threading.Lock()
        self.busy = threading.BoundedSemaphore(16)      # (this many askers at once; more are sent away)
        self.last = {}                  # (service key, site) -> (time, what was said)
        self.server = None

    def note(self, service, site, word):
        with self.lock:
            self.last[(service, site)] = (self.now(), word)

    def handle(self, conn):
        """one asker's whole conversation"""
        if not self.busy.acquire(blocking=False):
            conn.close()
            return
        try:
            line, _ = read_line(conn, LINE_MAX, REQUEST_WAIT)
            user = self.user_of(conn)
            service = USERS.get(user or "")
            site = parse_ask(line) if line is not None else None
            if line is None:
                return
            if site is None or service is None:
                self.log("%s: a request it doesn't take" % (service or "a program that isn't a Gateway service"))
                conn.sendall(b"refused\n")
                return
            if site not in permissions(self.perms).get(service, ()):
                self.note(service, site, "refused")
                self.log("%s asked for %s's cookies: refused" % (service, site))
                conn.sendall(b"refused\n")
                return
            word, data = ask_owner(site, self.owner)
            self.note(service, site, word)
            self.log("%s asked for %s's cookies: %s" % (service, site, {"ok": "given", "none": "none", "refused":
                                                                       "refused by EWeb"}[word]))
            if word == "ok":
                conn.sendall(b"ok %d\n" % len(data) + data)
            else:
                conn.sendall(word.encode("ascii") + b"\n")
        except OSError:
            pass
        finally:
            self.busy.release()
            try:
                conn.close()
            except OSError:
                pass

    def start(self, path=SOCKET):
        """listening on path (a folder of root's or the dashboard's own), any user may connect"""
        os.makedirs(os.path.dirname(path), mode=0o755, exist_ok=True)
        try:
            os.unlink(path)
        except FileNotFoundError:
            pass
        s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        old = os.umask(0)
        try:
            s.bind(path)
        finally:
            os.umask(old)
        os.chmod(path, 0o666)
        s.listen(16)
        self.server = s
        threading.Thread(target=self.serve, args=(s,), daemon=True).start()
        return s

    def serve(self, s):
        while True:
            try:
                conn, _ = s.accept()
            except OSError:
                return
            threading.Thread(target=self.handle, args=(conn,), daemon=True).start()

    def stop(self):
        if self.server is not None:
            self.server.close()
            self.server = None

    def held(self):
        return held(self.owner)

    def forget(self, site):
        return forget(site, self.owner)

    def asked(self):
        """[(service key, site, time, what was said)], the latest first"""
        with self.lock:
            return sorted(((k[0], k[1], t, w) for k, (t, w) in self.last.items()), key=lambda x: -x[2])
