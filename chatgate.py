#!/usr/bin/python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 AERA | Erez Yaary
"""chatgate: EChat's chat networks through the Gateway (decided 24 Dec 2026:
Signal first, signal-cli behind this service). The contract is EChat's
docs/GATEWAY-SIGNAL.md (protocol 1); this file keeps to it and says where it
doesn't yet.

What is here: the listener (plain TCP, the home network or --allow), the
framing (a line is TAB-separated fields, ended by LF, at most 4096 bytes,
the escapes \\\\ \\t \\n \\r), the opening (HELLO, the Gateway's proof C, the
Atari's AUTH, with HMAC-SHA256 over the pairing secret, a lockout after five
wrong proofs in 60 s), PING and BYE, the limits, and a registry of backends
(a network a HELLO may name). The backends' verbs (sign-in, chats, messages)
come after, one network at a time: "signal" is the first.

The pairing secret is made by the installer and kept in STATE/secret (0600,
the service user's): never on the wire, in a log or in a message. The log
names an address and counts, never a secret, a proof, a nonce, a name or a
text.

    chatgate.py [--port 8880] [--bind 0.0.0.0] [--allow ATARI_IP] [--state DIR] [-v]

Standard Python 3 only."""

import argparse
import hashlib
import hmac
import os
import re
import secrets
import socket
import sys
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import aeragate  # noqa: E402

VERSION = "0.1"
PROTOCOL = "1.0"
PORT = 8880                         # EChat's `chat`, proposed (the owner decides: kept as this one constant)
MAX_LINE = 4096
MAX_TEXT = 2000
MAX_PUT = 1 << 20
MAX_PHOTO = 196608
QR_LIFE = 60
HELLO_WAIT = 10                     # seconds a connection has to say a valid HELLO
IDLE = 90                           # seconds of silence after which the Gateway closes
CONNECTIONS = 3                     # at once; the next gets X 503
LOCK_TRIES, LOCK_WINDOW, LOCK_SECONDS = 5, 60, 300
CODE = "0123456789ABCDEFGHJKMNPQRSTVWXYZ"       # Crockford's base32
HEX32 = re.compile(r"[0-9a-f]{32}")
say = aeragate.say


class Config:
    port = PORT
    bind = "0.0.0.0"
    allow = []
    state = "/var/lib/chatgate"
    verbose = False


# ---------------------------------------------------------------- the secret

def make_secret():
    """16 Crockford base32 characters, 80 bits, as XXXX-XXXX-XXXX-XXXX"""
    s = "".join(secrets.choice(CODE) for _ in range(16))
    return "-".join(s[i:i + 4] for i in range(0, 16, 4))


def normal(text):
    """what a person typed, as the adapter sends it on: upper case, no spaces or dashes"""
    return re.sub(r"[\s-]", "", text or "").upper()


def valid_secret(text):
    n = normal(text)
    return len(n) == 16 and all(c in CODE for c in n)


def read_secret(path=None):
    """the pairing secret, normal form, or None when there is none (or it is not one)"""
    try:
        with open(path or os.path.join(Config.state, "secret")) as f:
            text = f.read().strip()
    except OSError:
        return None
    return normal(text) if valid_secret(text) else None


def proof(secret, label, network, first, second):
    """HMAC-SHA256 of "label:network:first:second" with the secret as the key, lower-case hex (PROTOCOL 3.2: the
    network's name is in both proofs, so one network's exchange is no use for another)"""
    return hmac.new(secret.encode(), ("%s:%s:%s:%s" % (label, network, first, second)).encode(),
                    hashlib.sha256).hexdigest()


def parse_caps(text):
    """the client's capabilities: key=value pairs joined by ;, keys lower case, what is not known is ignored"""
    caps = {}
    for part in (text or "").split(";"):
        k, eq, v = part.partition("=")
        if eq and k.strip():
            caps[k.strip().lower()] = v.strip()
    return caps


# ---------------------------------------------------------------- framing

ESCAPES = {"\\": "\\\\", "\t": "\\t", "\n": "\\n", "\r": "\\r"}
UNESCAPES = {"\\": "\\", "t": "\t", "n": "\n", "r": "\r"}


def esc(field):
    return "".join(ESCAPES.get(c, c) for c in str(field))


def unesc(field):
    out, i = [], 0
    while i < len(field):
        c = field[i]
        if c == "\\" and i + 1 < len(field) and field[i + 1] in UNESCAPES:
            out.append(UNESCAPES[field[i + 1]])
            i += 2
        else:
            out.append(c)
            i += 1
    return "".join(out)


def make_line(*fields):
    """the bytes of one line: the fields escaped and joined by TAB, ended by LF"""
    return ("\t".join(esc(f) for f in fields) + "\n").encode("utf-8")


def split_line(raw):
    """the fields of one received line (bytes without its LF), unescaped; None when it isn't UTF-8"""
    try:
        text = raw.decode("utf-8")
    except UnicodeDecodeError:
        return None
    return [unesc(f) for f in text.split("\t")]


# ---------------------------------------------------------------- the lockout

class Lockout:
    """five wrong AUTHs from one address within 60 s: nothing for it for a while (X 423)"""

    def __init__(self, now=time.time):
        self.now, self.fails, self.until = now, {}, {}
        self.lock = threading.Lock()

    def left(self, addr):
        with self.lock:
            return max(0, int(self.until.get(addr, 0) - self.now() + 0.999))

    def failed(self, addr):
        """a wrong proof from addr: the seconds it is locked out for, or 0"""
        t = self.now()
        with self.lock:
            recent = [x for x in self.fails.get(addr, []) if t - x < LOCK_WINDOW] + [t]
            self.fails[addr] = recent
            if len(recent) >= LOCK_TRIES:
                self.until[addr] = t + LOCK_SECONDS
                self.fails[addr] = []
                return LOCK_SECONDS
        return 0

    def passed(self, addr):
        with self.lock:
            self.fails.pop(addr, None)


# ---------------------------------------------------------------- the networks

def networks():
    """the networks a HELLO may name: a backend each, the same interface (opening, handle, attach, detach)"""
    import chatsignal
    return {"signal": chatsignal.SignalNetwork}


# ---------------------------------------------------------------- a connection

class Gate:
    def __init__(self):
        self.lockout = Lockout()
        self.open = 0
        self.lock = threading.Lock()
        self.factories = networks()
        self.nets = {}                  # the backends made so far, one a network

    def network(self, name):
        with self.lock:
            net = self.nets.get(name)
            if net is None:
                net = self.nets[name] = self.factories[name](self, os.path.join(Config.state, name))
                net.max_put, net.max_photo = MAX_PUT, MAX_PHOTO
            return net

    def connection(self, conn, addr):
        host = addr[0]
        try:
            if not aeragate.client_ok(host, Config.allow):
                say("%s: refused" % host)
                return
            with self.lock:
                if self.open >= CONNECTIONS:
                    over = True
                else:
                    over, self.open = False, self.open + 1
            if over:
                conn.sendall(make_line("X", "503", "-", "too many connections"))
                return
            try:
                Session(self, conn, host).run()
            finally:
                with self.lock:
                    self.open -= 1
        except OSError:
            pass
        finally:
            try:
                conn.close()
            except OSError:
                pass


class Session:
    def __init__(self, gate, conn, host):
        self.gate, self.conn, self.host = gate, conn, host
        self.buf, self.dropping = b"", False
        self.net = None
        self.told_unknown = False
        self.authed = False
        self.lines = []             # the times of the lines in the last 10 s (the rate limit)
        self.wlock = threading.Lock()
        self.caps = {}
        self.picture = "jpeg"
        self.maxpic = (640, 400)
        self.colors = 0
        self.pals = {}              # PAL's palettes by their CRC
        self.open_chat = None
        self.last_list = 0.0
        self.pic_queue = 0
        self.close_after = False
        self.skip_block = 0

    def send(self, *fields):
        """one line, from this connection's thread or another's (events); a connection that is gone is no error"""
        try:
            with self.wlock:
                self.conn.sendall(make_line(*fields))
        except OSError:
            pass

    def send_block(self, fields, data):
        """a line whose last field is the byte count, the block and its LF, together"""
        try:
            with self.wlock:
                self.conn.sendall(make_line(*fields) + data + b"\n")
        except OSError:
            pass

    def read_block(self, n, timeout):
        """the n raw bytes of a block and its LF, or None when they do not come in time"""
        end = time.monotonic() + timeout
        while len(self.buf) < n + 1:
            left = end - time.monotonic()
            if left <= 0:
                return None
            self.conn.settimeout(left)
            try:
                data = self.conn.recv(65536)
            except OSError:
                return None
            if not data:
                return None
            self.buf += data
        block, self.buf = self.buf[:n], self.buf[n:]
        if self.buf[:1] == b"\n":
            self.buf = self.buf[1:]
        return block

    def read(self, timeout):
        """the fields of the next line; "long" (a line over 4096 bytes, dropped up to its LF), "bad" (not UTF-8),
        "timeout" (nothing whole within timeout seconds) or None (the peer closed)"""
        end = time.monotonic() + timeout
        while True:
            i = self.buf.find(b"\n")
            if self.dropping:
                if i >= 0:
                    self.buf, self.dropping = self.buf[i + 1:], False
                    return "long"
                self.buf = b""
            elif i >= 0:
                raw, self.buf = self.buf[:i], self.buf[i + 1:]
                if len(raw) + 1 > MAX_LINE:
                    return "long"
                fields = split_line(raw.rstrip(b"\r"))
                return "bad" if fields is None else fields
            elif len(self.buf) >= MAX_LINE:
                self.buf, self.dropping = b"", True
                continue
            left = end - time.monotonic()
            if left <= 0:
                return "timeout"
            self.conn.settimeout(left)
            try:
                data = self.conn.recv(4096)
            except socket.timeout:
                return "timeout"
            except OSError:
                return None
            if not data:
                return None
            self.buf += data

    def run(self):
        if self.gate.lockout.left(self.host):
            return                      # (locked out: no answer to that address for the seconds)
        got = self.read(HELLO_WAIT)
        while got == "long" or got == "bad":
            self.send("X", "400", "-", "malformed line")
            got = self.read(HELLO_WAIT)
        if not isinstance(got, list) or got[0] != "HELLO" or len(got) < 5:
            return
        major, network, cnonce = got[1], got[2], got[4]      # (got[3]: the app's version, for counts)
        if not major.isdigit() or int(major) != 1:
            self.send("X", "426", "HELLO", "1")
            return
        if not HEX32.fullmatch(cnonce):
            return
        self.caps = parse_caps(got[5] if len(got) > 5 else "")
        if self.caps.get("charset", "utf8") != "utf8":
            self.send("X", "426", "HELLO", "charset utf8 only")
            return
        if network not in self.gate.factories:
            self.send("X", "421", "HELLO", ",".join(sorted(self.gate.factories)))
            return
        secret = read_secret()
        if secret is None:
            self.send("X", "500", "HELLO", "no pairing secret")
            return
        self.picture = "pens" if self.caps.get("picture") == "pens" else "jpeg"
        # (the number of pens: `colors` since the US spelling of 25 Dec 2026, `colours` read as well)
        c = self.caps.get("colors") or self.caps.get("colours") or ""
        self.colors = int(c) if c in ("2", "4", "16", "256") else 0
        m = re.fullmatch(r"([1-9][0-9]{0,3})x([1-9][0-9]{0,3})", self.caps.get("maxpic", ""))
        if m:
            self.maxpic = (int(m.group(1)), int(m.group(2)))
        gnonce = secrets.token_hex(16)
        self.send("C", PROTOCOL, VERSION, gnonce, proof(secret, "gw1", network, cnonce, gnonce))
        got = self.read(HELLO_WAIT)
        if not isinstance(got, list) or got[0] != "AUTH" or len(got) < 2:
            return
        want = proof(secret, "at1", network, gnonce, cnonce)
        if not hmac.compare_digest(got[1].encode("utf-8", "replace"), want.encode()):
            wait = self.gate.lockout.failed(self.host)
            if wait:
                self.send("X", "423", "AUTH", str(wait))
                say("%s: locked out for %d s" % (self.host, wait))
            else:
                self.send("X", "401", "AUTH", "wrong proof")
                say("%s: wrong proof" % self.host)
            return
        self.gate.lockout.passed(self.host)
        self.authed = True
        self.net = self.gate.network(network)
        # (the seventh number is the pictures' (0: none); the network's own words moved one place on, to the ninth)
        self.send("OK", PROTOCOL, MAX_LINE, MAX_TEXT, MAX_PUT, MAX_PHOTO, QR_LIFE, getattr(self.net, "icon_max", 0),
                  "net=%s;caps=%s;gw=%s" % (network, self.net.caps, VERSION))
        try:
            for line in self.net.join(self):
                self.send(*line)
            say("%s: connected (%s)" % (self.host, network))
            self.loop()
            if self.close_after:
                self.linger()
        finally:
            self.net.detach(self)
        say("%s: closed" % self.host)

    def linger(self):
        """a close after an error (an oversize PUT, say) that the client still hears: our side is finished first
        (FIN), then what it is still sending is read and thrown away for a moment, so that closing on unread bytes
        does not reset the connection and take the X line with it"""
        try:
            self.conn.shutdown(socket.SHUT_WR)
            end, total = time.monotonic() + 2, 0
            while total < (4 << 20) and time.monotonic() < end:
                self.conn.settimeout(max(0.05, end - time.monotonic()))
                data = self.conn.recv(65536)
                if not data:
                    break
                total += len(data)
        except OSError:
            pass

    def loop(self):
        idle = 0.0
        while not self.close_after:
            t0 = time.monotonic()
            got = self.read(5)
            if got is None:
                return
            if got == "timeout":
                idle += time.monotonic() - t0
                if idle >= IDLE:
                    return
                continue
            idle = 0.0
            if got == "long" or got == "bad":
                self.send("X", "400", "-", "malformed line")
                continue
            verb = got[0]
            now = time.time()
            self.lines = [t for t in self.lines if now - t < 10] + [now]
            if len(self.lines) > 30:
                self.send("X", "429", verb[:20], "too many requests")
                self.send("Z", "10", "Too many requests")
                continue
            if verb == "PING":
                self.send("p")
            elif verb == "BYE":
                return
            elif not self.net.handle(self, verb, got[1:]):
                if not self.told_unknown:
                    self.told_unknown = True
                    self.send("X", "405", verb[:20], "unknown verb")
            if self.skip_block:
                n, self.skip_block = self.skip_block, 0
                if n > MAX_PUT or self.read_block(n, 30) is None:
                    return


# ---------------------------------------------------------------- serving

def serve(ready=None):
    gate = Gate()
    s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.bind((Config.bind, Config.port))
    s.listen(16)
    say("chatgate %s (protocol %s) listening on %s:%d" % (VERSION, PROTOCOL, Config.bind, s.getsockname()[1]))
    if read_secret() is None:
        say("no pairing secret in %s/secret: sudo aera-gateway install chat --new-secret" % Config.state)
    if ready:
        ready(gate, s)
    while True:
        conn, addr = s.accept()
        threading.Thread(target=gate.connection, args=(conn, addr), daemon=True).start()


def parser():
    ap = argparse.ArgumentParser(prog="chatgate.py", description="EChat's chat networks through the Gateway")
    ap.add_argument("--port", type=int, default=PORT, help="TCP (8880 by default)")
    ap.add_argument("--bind", default="0.0.0.0")
    ap.add_argument("--allow", action="append", default=[], metavar="IP",
                    help="only these Ataris (more: repeat, or IP1,IP2); the home network by default")
    ap.add_argument("--state", default=Config.state, help="the pairing secret and the store (%s)" % Config.state)
    ap.add_argument("-v", "--verbose", action="store_true")
    return ap


def main(argv=None):
    a = parser().parse_args(argv)
    Config.port, Config.bind, Config.state, Config.verbose = a.port, a.bind, a.state, a.verbose
    Config.allow = [x for v in a.allow for x in v.split(",") if x]
    os.makedirs(Config.state, exist_ok=True)
    serve()


if __name__ == "__main__":
    main()
