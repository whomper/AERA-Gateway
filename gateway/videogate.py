#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 AERA | Erez Yaary
"""videogate - video for EVideo through the Gateway (port 8780).

EVideo (any Atari) asks this service for a video by its address (YouTube
or any site yt-dlp knows, or a plain MP4 link) and gets the picture made
ready for its screen: decoded and scaled by ffmpeg, reduced to the
screen's own format and sent as the 16-pixel groups that changed (aeravid,
beside this file). The Atari only copies. The protocol is EVideo's
(github.com/whomper/EVideo, docs/DESIGN.md section 3):

    GET /version  ->  "videogate 1.0, ffmpeg 6.1, yt-dlp 2026.11.30"

    GET /info?url=URL
        text/plain, UTF-8, one "key<TAB>value" a line: title, channel,
        duration (s, 0 unknown), width, height, fps, live (0 or 1)

    GET /play?url=URL&fmt=F&w=W&h=H&fps=R&snd=none&at=S&kbs=K&par=P
        fmt   mono, st2, st4, f6, f8, tc16, c8: the screen's format
        w, h  the most the picture may take, in the screen's pixels
              (w 16-640, a multiple of 16; h 8-480); the picture keeps
              the video's shape inside it, its width a multiple of 16
        fps   frames a second x 100, 200-2500 (1250: 12.5)
        snd   none (sound comes with EVideo 0.3)
        at    where to start, in seconds (0)
        kbs   the most KB a second the Atari wants (8-4000; 0 no limit)
        par   the screen's pixel, its width over its height x 100 (100;
              ST medium 50)
        col   screen (the default), grey, or bw (black and white)
        pal   st2 and st4 only: the screen's own colours, 4 or 16 x RRGGBB
              in hex, for a picture dithered to them (the Atari keeps its
              palette); without it the Gateway chooses the video's own
      -> 200, Content-Type: application/x-aera-video, then packets: each
         u8 type, u8 flags, u16 0, u32 length (always even), the body:
           H  u16 version 1, u16 format (1 mono, 2 st2, 4 st4, 6 f6,
              8 f8, 16 tc16, 108 c8), u16 w, u16 h, u16 fps x 100,
              u16 sound (0), u32 rate (0), u32 duration ms (0 unknown or
              live), u16 title's length, the title (Latin-1, ? for what
              it lacks), a 0 to make it even
           W  u16 per mille or 0xFFFF, a short text: working
           P  u16 first pen, u16 count, count x R, G, B
           V  u32 time in ms from `at`, u16 runs, the runs (flag 1: the
              whole picture)
           E  u16 0 ended or 1 failed, a line of text; then it closes
    Errors before the stream: a status and one line "videogate: why"
    (400 a parameter, 403 not from the home network or an address on
    it, 404 no such page or video, 502 the site or yt-dlp failed, 503
    too many at once).

Pacing (DESIGN.md 3.4): the first two seconds as fast as the link takes
them, then in real time. aeravid codes each frame against what it sent,
so a frame the Atari's link can't take in its time is left out and the
next carries the change. Over kbs, the threshold goes up, then the frame
rate halves. A paused Atari stops reading: after 10 minutes the
connection is closed.

The rules are aeragate's: the home network only, or --allow; nothing on
the home network reached without --allow-local: yt-dlp and ffmpeg go out
only through videogate's own proxy on the loopback (CheckedProxy), which
checks every host they connect to, a redirect's included, and connects
only to the address it checked; ffmpeg reads only http(s) and HLS. The log says who
watched which host, how long and how much, never the address's path or
the title. --jobs videos at once (2); ffmpeg and aeravid at a low
priority, ffmpeg with --memory-mb.

Standard Python 3 only; yt-dlp, ffmpeg and aeravid (built from
aeravid.c) beside it.
"""

import argparse
import json
import os
import re
import resource
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qsl, urlsplit, urlunsplit

HERE = os.path.dirname(os.path.abspath(__file__))
for d in (HERE, os.path.join(HERE, "..", "gateway")):
    if os.path.exists(os.path.join(d, "aeragate.py")):
        sys.path.insert(0, d)
        break
import aeragate  # noqa: E402

VERSION = "1.0"
URL_MAX = 2048
FORMATS = {"mono": 1, "st2": 2, "st4": 4, "f6": 6, "f8": 8, "tc16": 16, "c8": 108}
PAL_SIZE = {"st2": 4, "st4": 16, "f6": 64, "f8": 256, "c8": 64}
BASE_THRESH = {"mono": 0}           # the rest 8: videnc.py's defaults
LEAD = 2.0                          # seconds sent ahead: the preroll
LATE = 0.25                         # a frame later than this behind real time is left out
PAUSE_MAX = 600                     # seconds an Atari may stop reading
TITLE_MAX = 120


class Config:
    proxy = None                    # CheckedProxy: yt-dlp's and ffmpeg's way out
    allow = []
    allow_local = False
    ytdlp = "yt-dlp"
    ffmpeg = "ffmpeg"
    aeravid = os.path.join(HERE, "aeravid")
    jobs = threading.BoundedSemaphore(2)
    memory = 512 << 20
    timeout = 30
    verbose = False


class CheckedProxy:
    """A web proxy on the Pi's own loopback, for yt-dlp and ffmpeg alone: every
    connection either makes, a redirect's included, goes through it, and each
    host is checked as aeragate checks one (lookup: never the home network
    without --allow-local; dial: only the address that was checked). CONNECT
    for https (the TLS is the client's own, end to end, its certificate checked
    by yt-dlp or ffmpeg), and absolute-URI requests for plain http. A refused
    host gets 403 and a line in the log naming the host, never a path."""

    HEAD_MAX = 16384

    def __init__(self, allow_local):
        self.allow_local = allow_local
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.sock.bind(("127.0.0.1", 0))
        self.sock.listen(16)
        self.port = self.sock.getsockname()[1]
        self.url = "http://127.0.0.1:%d" % self.port
        threading.Thread(target=self.serve, daemon=True).start()

    def serve(self):
        while True:
            try:
                c, _ = self.sock.accept()
            except OSError:
                return
            threading.Thread(target=self.one, args=(c,), daemon=True).start()

    @staticmethod
    def answer(c, status, words):
        try:
            c.sendall(("HTTP/1.1 %d %s\r\nContent-Length: 0\r\nConnection: close\r\n\r\n" % (status, words)).encode())
        except OSError:
            pass

    def one(self, c):
        up = None
        try:
            c.settimeout(Config.timeout)
            head = b""
            while b"\r\n\r\n" not in head:
                d = c.recv(4096)
                if not d:
                    return
                head += d
                if len(head) > self.HEAD_MAX:
                    self.answer(c, 431, "Request Header Fields Too Large")
                    return
            head, _, rest = head.partition(b"\r\n\r\n")
            lines = head.decode("latin-1").split("\r\n")
            parts = lines[0].split(" ")
            if len(parts) != 3:
                self.answer(c, 400, "Bad Request")
                return
            method, target, version = parts
            if method == "CONNECT":
                host, _, port = target.rpartition(":")
                host = host.strip("[]")
                path = None
            else:
                u = urlsplit(target)
                if u.scheme != "http" or not u.hostname:
                    self.answer(c, 400, "Bad Request")
                    return
                host, port = u.hostname, str(u.port or 80)
                path = (u.path or "/") + ("?" + u.query if u.query else "")
            if not host or not port.isdigit() or not 0 < int(port) < 65536:
                self.answer(c, 400, "Bad Request")
                return
            try:
                addrs = aeragate.lookup(host, int(port), self.allow_local)
                up = aeragate.dial(addrs, Config.timeout)
            except aeragate.HomeNetwork:
                aeragate.say("videogate: refused %s, on the home network" % host)
                self.answer(c, 403, "Forbidden")
                return
            except OSError:
                self.answer(c, 502, "Bad Gateway")
                return
            if path is None:
                c.sendall(b"HTTP/1.1 200 Connection established\r\n\r\n")
                if rest:
                    up.sendall(rest)
            else:
                keep = [l for l in lines[1:] if l.split(":", 1)[0].strip().lower() not in
                        ("proxy-connection", "proxy-authorization", "connection", "keep-alive")]
                up.sendall(("%s %s %s\r\n" % (method, path, version)).encode("latin-1") +
                           "".join(l + "\r\n" for l in keep).encode("latin-1") + b"Connection: close\r\n\r\n" + rest)
            aeragate.relay(c, up, PAUSE_MAX, Config.timeout)
        except (OSError, ValueError, UnicodeError):
            pass
        finally:
            for s in (c, up):
                if s is not None:
                    try:
                        s.close()
                    except OSError:
                        pass


class Refused(Exception):
    """a request or an answer this service doesn't take: (status, words)"""

    def __init__(self, status, words):
        super().__init__(words)
        self.status, self.words = status, words


YOUTUBE = re.compile(r"(^|\.)(youtube\.com|youtube-nocookie\.com|youtu\.be)$")
YT_WORDS = ("watch", "shorts", "live", "embed", "v", "playlist", "channel", "user", "c")


def plain_url(url):
    """the address as yt-dlp knows it: its scheme and host in lowercase, as
    they mean the same in any case; on YouTube also the page's word (WATCH,
    SHORTS ...) and the query's names (V=, LIST=), never a video's own ID,
    which is case-sensitive. An address typed on the Atari with Caps Lock
    (HTTPS://WWW.YOUTUBE.COM/WATCH?V=ID) was no video yt-dlp knew: an
    empty list from its generic extractor"""
    try:
        u = urlsplit(url)
    except ValueError:
        return url
    if not u.scheme or not u.netloc:
        return url
    host = u.netloc.lower()
    path, query = u.path, u.query
    if YOUTUBE.search(host.split("@")[-1].split(":")[0]):
        parts = path.split("/")
        if len(parts) > 1 and parts[1].lower() in YT_WORDS:
            parts[1] = parts[1].lower()
        path = "/".join(parts)
        query = "&".join((kv.split("=", 1)[0].lower() + ("=" + kv.split("=", 1)[1] if "=" in kv else ""))
                         for kv in query.split("&")) if query else query
    return urlunsplit((u.scheme.lower(), host, path, query, u.fragment))


def checked_url(url):
    """the host of an http or https address, else Refused"""
    if not url or len(url) > URL_MAX or any(ord(c) <= 32 or ord(c) == 127 for c in url):
        raise Refused(400, "not a video's address")
    u = urlsplit(url)
    if u.scheme not in ("http", "https") or not u.hostname or u.username or u.password:
        raise Refused(400, "not a video's address")
    try:
        port = u.port or (443 if u.scheme == "https" else 80)
    except ValueError:
        raise Refused(400, "not a video's address")
    try:
        aeragate.lookup(u.hostname, port, Config.allow_local)
    except aeragate.HomeNetwork:
        raise Refused(403, "the address is on the home network")
    except OSError:
        raise Refused(502, "no such host")
    return u.hostname


def low(p, memory=None):
    try:
        if memory:
            resource.prlimit(p.pid, resource.RLIMIT_DATA, (memory, memory))
        resource.prlimit(p.pid, resource.RLIMIT_CORE, (0, 0))
        os.setpriority(os.PRIO_PROCESS, p.pid, 10)
    except (OSError, ValueError):
        pass


def version_of(cmd, pattern):
    try:
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=20)
        m = re.search(pattern, r.stdout)
        return m.group(1) if m else None
    except (OSError, subprocess.SubprocessError):
        return None


def child_env():
    """the environment for yt-dlp and ffmpeg: without the proxy variables, so that
    no no_proxy can send them round videogate's checked proxy"""
    return {k: v for k, v in os.environ.items()
            if k.lower() not in ("no_proxy", "http_proxy", "https_proxy", "all_proxy", "ftp_proxy")}


def probe(url, height=0):
    """yt-dlp's account of the video, and with height its picture's stream
    (the smallest at least that high, else the largest): a dict"""
    checked_url(url)
    sel = "bv*[height>=%d][protocol^=http]/bv*[protocol^=http]/b[protocol^=http]/bv*/b" % height if height else "b/bv*"
    args = [Config.ytdlp, "--no-config", "--no-playlist", "--playlist-items", "1", "--no-warnings", "-J",
            "-f", sel, "-S", "+res,+br"]
    if Config.proxy:
        args += ["--proxy", Config.proxy.url]
    args += ["--", url]
    try:
        r = subprocess.run(args, capture_output=True, timeout=Config.timeout * 2, env=child_env())
    except subprocess.TimeoutExpired:
        raise Refused(502, "the site took too long")
    except OSError:
        raise Refused(502, "no yt-dlp on the Gateway")
    if r.returncode != 0:
        err = r.stderr.decode("utf-8", "replace").strip().splitlines()
        why = err[-1] if err else "yt-dlp failed"
        why = re.sub(r"^ERROR:\s*", "", why)
        if re.search(r"unsupported url|not a valid url|no video|404|not found|unavailable", why, re.I):
            raise Refused(404, "no video at that address")
        raise Refused(502, why[:100])
    try:
        info = json.loads(r.stdout)
    except ValueError:
        raise Refused(502, "yt-dlp's answer unreadable")
    if not isinstance(info, dict):
        raise Refused(502, "yt-dlp's answer unreadable")
    return the_video(info)


def the_video(info):
    """the video yt-dlp's answer is about: an address it reads as a list (a
    playlist, a channel) gives its first entry (probe asks for one)"""
    if info.get("_type") in ("playlist", "multi_video"):
        for e in info.get("entries") or []:
            if isinstance(e, dict):
                return e
        # (an empty list: what yt-dlp's generic extractor makes of a page
        # with no video it knows)
        raise Refused(404, "no video at that address")
    return info


def media_of(info):
    """where the picture's stream is in yt-dlp's answer, or None: the format
    chosen at the top, or as one of the downloads or formats it lists, or
    its manifest (yt-dlp's -J puts it in any of these as its version and the
    site have it)"""
    def first_url(lst):
        if isinstance(lst, list):
            for f in lst:
                if isinstance(f, dict) and isinstance(f.get("url"), str) and f["url"]:
                    return f["url"]
        return None
    for m in (info.get("url"), first_url(info.get("requested_downloads")),
              first_url(info.get("requested_formats")), info.get("manifest_url")):
        if isinstance(m, str) and m:
            return m
    return None


def why_none(info):
    """what yt-dlp gave where it gave no stream, for the Gateway's log: its
    kind, the format chosen and how many it listed; no address in it"""
    fs = [f for f in info.get("formats") or [] if isinstance(f, dict)]
    protos = sorted(set(str(f.get("protocol")) for f in fs))
    return "yt-dlp gave %s, format %s (%s), %d formats (%s), %d with an address" % (
        info.get("_type") or "a video", info.get("format_id") or "none", info.get("protocol") or "-",
        len(fs), ", ".join(protos[:6]) or "-", sum(1 for f in fs if f.get("url")))


def num(v, default=0):
    try:
        return float(v) if v is not None else default
    except (TypeError, ValueError):
        return default


def fit(sw, sh, w, h, par):
    """the picture inside w x h screen pixels, the video's shape kept on a
    screen whose pixel is par wide (its width over its height): (pw, ph),
    pw a multiple of 16"""
    if sw <= 0 or sh <= 0:
        return w, h
    shape = sw / sh                  # what the picture is, wide over high
    ph = h
    pw = ph * shape / par
    if pw > w:
        pw = w
        ph = pw * par / shape
    pw = max(16, int(pw) // 16 * 16)
    ph = max(8, min(h, int(round(ph))))
    return pw, ph


def latin1(s):
    return "".join(c if ord(c) < 256 and c.isprintable() else "?" for c in s)[:TITLE_MAX]


def packet(t, body, flags=0):
    if len(body) & 1:
        body += b"\0"
    return struct.pack(">BBHL", ord(t), flags, 0, len(body)) + body


def read_exactly(f, n):
    b = bytearray()
    while len(b) < n:
        c = f.read(n - len(b))
        if not c:
            break
        b += c
    return bytes(b)


def read_packet(f):
    h = read_exactly(f, 8)
    if len(h) < 8:
        return None
    t, fl, _, n = struct.unpack(">BBHL", h)
    return chr(t), fl, read_exactly(f, n)


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.0"
    server_version = "videogate/" + VERSION
    timeout = 60

    def log_message(self, fmt, *args):
        if Config.verbose and getattr(self, "command", None):
            aeragate.say("videogate: %s %s %s" % (self.client_address[0], self.command, urlsplit(self.path).path[:40]))

    def reply(self, status, text, ctype="text/plain", body=None):
        if body is None:
            body = ("videogate: %s\n" % text).encode("utf-8", "replace")
        try:
            self.send_response(status)
            self.send_header("Content-Type", ctype)
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
        except OSError:
            pass
        if status != 200:
            aeragate.say("videogate: %s %d (%s)" % (self.client_address[0], status, text))

    def do_GET(self):
        if not aeragate.client_ok(self.client_address[0], Config.allow):
            self.reply(403, "not from this computer")
            return
        u = urlsplit(self.path)
        q = dict(parse_qsl(u.query, keep_blank_values=True))
        try:
            if u.path == "/version":
                body = "videogate %s, ffmpeg %s, yt-dlp %s\n" % (
                    VERSION, version_of([Config.ffmpeg, "-version"], r"ffmpeg version (\S+)") or "none",
                    version_of([Config.ytdlp, "--version"], r"(\S+)") or "none")
                self.reply(200, "", body=body.encode())
            elif u.path == "/info":
                self.info(q.get("url", ""))
            elif u.path == "/play":
                self.play(q)
            else:
                self.reply(404, "no such page")
        except Refused as e:
            self.reply(e.status, e.words)

    def info(self, url):
        url = plain_url(url)
        host = checked_url(url)
        i = probe(url)
        lines = [("title", i.get("title") or ""), ("channel", i.get("channel") or i.get("uploader") or ""),
                 ("duration", "%d" % num(i.get("duration"))), ("width", "%d" % num(i.get("width"))),
                 ("height", "%d" % num(i.get("height"))), ("fps", "%g" % num(i.get("fps"))),
                 ("live", "1" if i.get("is_live") else "0")]
        body = "".join("%s\t%s\n" % (k, re.sub(r"[\t\r\n]", " ", str(v))) for k, v in lines)
        self.reply(200, "", "text/plain; charset=utf-8", body.encode("utf-8"))
        aeragate.say("videogate: %s asked about a video on %s" % (self.client_address[0], host))

    def params(self, q):
        def number(name, lo, hi, default=None):
            v = q.get(name)
            if v is None or v == "":
                if default is None:
                    raise Refused(400, "%s is missing" % name)
                return default
            try:
                n = float(v)
            except ValueError:
                raise Refused(400, "%s is not a number" % name)
            if not lo <= n <= hi:
                raise Refused(400, "%s out of %g to %g" % (name, lo, hi))
            return n
        fmt = q.get("fmt", "")
        if fmt not in FORMATS:
            raise Refused(400, "fmt: one of " + ", ".join(FORMATS))
        w = int(number("w", 16, 640))
        if w % 16:
            raise Refused(400, "w must be a multiple of 16")
        h = int(number("h", 8, 480))
        fps = number("fps", 200, 2500) / 100
        at = number("at", 0, 86400, 0)
        kbs = number("kbs", 0, 4000, 0)
        if 0 < kbs < 8:
            raise Refused(400, "kbs out of 8 to 4000")
        par = number("par", 25, 400, 100) / 100
        if q.get("snd", "none") != "none":
            raise Refused(400, "snd: none (sound comes later)")
        col = q.get("col", "screen")
        if col not in ("screen", "grey", "bw"):
            raise Refused(400, "col: screen, grey or bw")
        pal = None
        if q.get("pal"):
            n = PAL_SIZE.get(fmt)
            v = q["pal"]
            if fmt not in ("st2", "st4") or len(v) != n * 6 or not re.fullmatch(r"[0-9a-fA-F]+", v):
                raise Refused(400, "pal: 4 (st2) or 16 (st4) colours as RRGGBB")
            pal = bytes.fromhex(v)
        return fmt, w, h, fps, at, kbs, par, col, pal

    def play(self, q):
        fmt, w, h, fps, at, kbs, par, col, pal = self.params(q)
        url = plain_url(q.get("url", ""))
        host = checked_url(url)
        if not Config.jobs.acquire(blocking=False):
            raise Refused(503, "too many videos at once")
        t0, sent, why = time.time(), [0], "ended"
        try:
            info = probe(url, h)
            why = self.stream(info, fmt, w, h, fps, at, kbs, par, sent, col, pal)
        except Refused:
            raise
        except OSError:
            why = "the Atari closed it"
        finally:
            Config.jobs.release()
        aeragate.say("videogate: %s watched a video on %s for %d s, %d KB (%s)" %
                     (self.client_address[0], host, time.time() - t0, sent[0] // 1024, why))

    def stream(self, info, fmt, w, h, fps, at, kbs, par, sent, col="screen", pal=None):
        media = media_of(info)
        if not media:
            aeragate.say("videogate: no stream for that video: " + why_none(info))
            raise Refused(502, "no stream for that video")
        checked_url(media)
        pw, ph = fit(num(info.get("width")), num(info.get("height")), w, h, par)
        live = bool(info.get("is_live"))
        dur = 0 if live else int(max(0, num(info.get("duration")) - at) * 1000)
        title = latin1(info.get("title") or "").encode("latin-1")
        # ffmpeg: only the web, and nothing it is told by what it reads
        hdrs = "".join("%s: %s\r\n" % (k, v) for k, v in (info.get("http_headers") or {}).items()
                       if isinstance(k, str) and isinstance(v, str) and "\n" not in k + v and "\r" not in k + v)
        ff = [Config.ffmpeg, "-hide_banner", "-loglevel", "error", "-nostdin",
              "-protocol_whitelist", "http,https,tls,tcp,crypto,hls,httpproxy"]
        if Config.proxy:
            ff += ["-http_proxy", Config.proxy.url]
        if hdrs:
            ff += ["-headers", hdrs]
        if at > 0 and not live:
            ff += ["-ss", "%.3f" % at]
        ff += ["-i", media, "-an", "-sn", "-dn", "-threads", "2",
               "-vf", "%sfps=%g,scale=%d:%d:flags=area,setsar=1" % ("hue=s=0," if col != "screen" else "", fps, pw, ph),
               "-f", "rawvideo", "-pix_fmt", "rgb24", "pipe:1"]
        dec = subprocess.Popen(ff, stdout=subprocess.PIPE, stderr=subprocess.PIPE, env=child_env())
        low(dec, Config.memory)
        palfile = None
        if col == "bw" and fmt in PAL_SIZE:
            pal = b"\0\0\0" + b"\xff\xff\xff" * (PAL_SIZE[fmt] - 1)
        args = [Config.aeravid, fmt, str(pw), str(ph)]
        if pal:
            fd, palfile = tempfile.mkstemp(prefix="videogate-pal-")
            os.write(fd, pal)
            os.close(fd)
            args += ["--pal", palfile]
        enc = subprocess.Popen(args, stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        low(enc)
        err = []
        threading.Thread(target=lambda: err.extend(dec.stderr.read().decode("utf-8", "replace").splitlines()[-3:]),
                         daemon=True).start()
        self.connection.settimeout(PAUSE_MAX)

        def send(b):
            self.wfile.write(b)
            sent[0] += len(b)

        self.send_response(200)
        self.send_header("Content-Type", "application/x-aera-video")
        self.send_header("Cache-Control", "no-cache")
        self.end_headers()
        send(packet("H", struct.pack(">HHHHHHLLH", 1, FORMATS[fmt], pw, ph, int(round(fps * 100)), 0, 0, dur,
                                     len(title)) + title))
        send(packet("W", struct.pack(">H", 0xFFFF) + b"Fetching the video"))
        self.wfile.flush()
        frame = pw * ph * 3
        base = BASE_THRESH.get(fmt, 8)
        thresh, skip_every = base, 1
        window = []                     # (time, bytes) of what went out: the rate against kbs
        i = shown = 0
        start = None
        why = "ended"
        try:
            while True:
                fr = read_exactly(dec.stdout, frame)
                if len(fr) < frame:
                    break
                pts = i / fps
                i += 1
                now = time.time()
                if start is None:
                    start = now
                el = now - start
                if pts - el > LEAD:     # ahead: wait for its time
                    time.sleep(pts - el - LEAD)
                    el = time.time() - start
                if el - pts > LATE + LEAD and shown:      # behind real time: left out
                    continue
                if skip_every > 1 and i % skip_every and shown:
                    continue
                enc.stdin.write(b"F\0" + struct.pack(">HL", int(thresh * 16), int(pts * 1000)) + fr)
                enc.stdin.flush()
                while True:
                    p = read_packet(enc.stdout)
                    if p is None:
                        raise Refused(502, "the encoder stopped")
                    send(packet(p[0], p[2], p[1]))
                    if p[0] == "V":
                        break
                self.wfile.flush()
                shown += 1
                if kbs:
                    t = time.time()
                    window.append((t, sent[0]))
                    while window and window[0][0] < t - 2:
                        window.pop(0)
                    if len(window) > 4 and t - window[0][0] > 1:
                        rate = (window[-1][1] - window[0][1]) / (t - window[0][0]) / 1024
                        if rate > kbs:
                            if thresh < base + 24:
                                thresh += 4
                            elif skip_every < 4:
                                skip_every *= 2
                            window = window[-1:]
                        elif rate < kbs * 0.6 and (skip_every > 1 or thresh > base):
                            if skip_every > 1:
                                skip_every //= 2
                            else:
                                thresh -= 4
                            window = window[-1:]
            dec.wait(timeout=5)
            if not shown:
                e = err[-1] if err else "nothing came"
                send(packet("E", struct.pack(">H", 1) + ("The video can't be played: %s" % e[:80]).encode("latin-1", "replace")))
                why = "failed: " + e[:60]
            else:
                send(packet("E", struct.pack(">H", 0) + b"The end"))
            self.wfile.flush()
        except (OSError, socket.timeout):
            why = "the Atari closed it"
        except Refused as e:
            why = e.words
            try:
                send(packet("E", struct.pack(">H", 1) + e.words.encode("latin-1", "replace")))
            except OSError:
                pass
        finally:
            for p in (dec, enc):
                try:
                    p.kill()
                except OSError:
                    pass
                p.wait()
            for f in (dec.stdout, enc.stdin, enc.stdout):
                try:
                    f.close()
                except OSError:
                    pass
            if palfile:
                try:
                    os.unlink(palfile)
                except OSError:
                    pass
        return "%s, %d frames of %d" % (why, shown, i)


def parser():
    p = argparse.ArgumentParser(description="video for EVideo through the Gateway")
    p.add_argument("--bind", default="0.0.0.0")
    p.add_argument("--port", type=int, default=8780)
    p.add_argument("--allow", action="append", default=[], help="the Atari's address (again for more)")
    p.add_argument("--allow-local", action="store_true", help="videos on the home network too")
    p.add_argument("--yt-dlp", dest="ytdlp", help="yt-dlp (default /opt/videogate/bin/yt-dlp, else the PATH's)")
    p.add_argument("--ffmpeg", default="ffmpeg")
    p.add_argument("--aeravid", default=os.path.join(HERE, "aeravid"))
    p.add_argument("--jobs", type=int, default=2, help="videos at once")
    p.add_argument("--memory-mb", type=int, default=512, help="ffmpeg's memory")
    p.add_argument("--timeout", type=int, default=30, help="seconds a site may take to answer")
    p.add_argument("-v", "--verbose", action="store_true")
    return p


def main(argv=None):
    a = parser().parse_args(argv)
    Config.allow, Config.allow_local = a.allow, a.allow_local
    yt = a.ytdlp or ("/opt/videogate/bin/yt-dlp" if os.path.exists("/opt/videogate/bin/yt-dlp") else "yt-dlp")
    Config.ytdlp = shutil.which(yt) or yt
    Config.ffmpeg = shutil.which(a.ffmpeg) or a.ffmpeg
    Config.aeravid = a.aeravid
    Config.jobs = threading.BoundedSemaphore(max(1, a.jobs))
    Config.memory = a.memory_mb << 20
    Config.timeout = a.timeout
    Config.verbose = a.verbose
    Config.proxy = CheckedProxy(a.allow_local)
    srv = ThreadingHTTPServer((a.bind, a.port), Handler)
    srv.daemon_threads = True
    aeragate.say("videogate %s listening on %s:%d" % (VERSION, a.bind, a.port))
    if not os.access(Config.aeravid, os.X_OK):
        aeragate.say("videogate: no aeravid at %s: build it from aeravid.c" % Config.aeravid)
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
