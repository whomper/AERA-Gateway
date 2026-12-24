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


def proof(secret, label, first, second):
    return hmac.new(secret.encode(), ("%s:%s:%s" % (label, first, second)).encode(), hashlib.sha256).hexdigest()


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


# ---------------------------------------------------------------- the backends

class Backend:
    """a chat network behind the service: asked for its first lines once a connection has passed AUTH and for each
    verb after (handle returns False for a verb it does not know)"""
    name = ""

    def opening(self, conn):
        return []

    def handle(self, conn, verb, fields):
        return False


class SignalBackend(Backend):
    """signal-cli behind the service (EChat's docs/GATEWAY-SIGNAL.md): not connected yet. Until signal-cli's
    JSON-RPC socket is there, it says so (X 502) and nothing else"""
    name = "signal"
    socket_path = "/run/chat-signal/socket"

    def opening(self, conn):
        if not os.path.exists(self.socket_path):
            return [("X", "502", "-", "signal-cli is not running")]
        return [("A", "UNLINKED")]


BACKENDS = {"signal": SignalBackend}


# ---------------------------------------------------------------- a connection

class Gate:
    def __init__(self):
        self.lockout = Lockout()
        self.open = 0
        self.lock = threading.Lock()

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
        self.backend = None
        self.told_unknown = False
        self.authed = False
        self.lines = []             # the times of the lines in the last 10 s (the rate limit)

    def send(self, *fields):
        self.conn.sendall(make_line(*fields))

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
        left = self.gate.lockout.left(self.host)
        if left:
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
        factory = BACKENDS.get(network)
        secret = read_secret()
        if factory is None or secret is None:
            self.send("X", "404" if secret else "500", "HELLO", "no such network" if secret else "no pairing secret")
            return
        gnonce = secrets.token_hex(16)
        self.send("C", PROTOCOL, VERSION, gnonce, proof(secret, "gw1", cnonce, gnonce))
        got = self.read(HELLO_WAIT)
        if not isinstance(got, list) or got[0] != "AUTH" or len(got) < 2:
            return
        want = proof(secret, "at1", gnonce, cnonce)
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
        self.backend = factory()
        self.send("OK", PROTOCOL, MAX_LINE, MAX_TEXT, MAX_PUT, MAX_PHOTO, QR_LIFE)
        for line in self.backend.opening(self):
            self.send(*line)
        say("%s: connected (%s)" % (self.host, network))
        self.loop()
        say("%s: closed" % self.host)

    def loop(self):
        idle = 0.0
        while True:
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
                self.send("X", "429", verb, "too many requests")
                self.send("Z", "10", "Too many requests")
                continue
            if verb == "PING":
                self.send("p")
            elif verb == "BYE":
                return
            elif not self.backend.handle(self, verb, got[1:]):
                if not self.told_unknown:
                    self.told_unknown = True
                    self.send("X", "405", verb[:20], "unknown verb")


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
