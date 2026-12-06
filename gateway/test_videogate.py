#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 AERA | Erez Yaary
"""videogate's tests: the service on this computer with real ffmpeg and
aeravid, a stand-in yt-dlp (a script that answers as yt-dlp -J does) and
the video on a small web server here; the stream read as EVideo reads it.

    python3 video/test_videogate.py [AERAVID]       (make test builds aeravid)

Needs ffmpeg. Standard Python only.
"""
import http.server
import json
import os
import shutil
import socket
import stat
import struct
import subprocess
import sys
import tempfile
import threading
import time
import urllib.error
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
AERAVID = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else os.path.join(HERE, "..", "build", "host", "aeravid"))
failed = 0


def check(ok, what):
    global failed
    print(("ok   " if ok else "FAIL ") + what, flush=True)
    failed += not ok


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    p = s.getsockname()[1]
    s.close()
    return p


class Quiet(http.server.SimpleHTTPRequestHandler):
    """a file server with Range (bytes=N- and N-M), as a video site's: ffmpeg seeks with it"""

    def log_message(self, *a):
        pass

    def send_head(self):
        rng = self.headers.get("Range", "")
        path = self.translate_path(self.path)
        if not rng.startswith("bytes=") or not os.path.isfile(path):
            return super().send_head()
        size = os.path.getsize(path)
        a, _, b = rng[6:].partition("-")
        start, end = int(a or 0), int(b) if b else size - 1
        if start >= size:
            self.send_error(416)
            return None
        f = open(path, "rb")
        f.seek(start)
        self.send_response(206)
        self.send_header("Content-Type", "video/x-matroska")
        self.send_header("Content-Range", "bytes %d-%d/%d" % (start, end, size))
        self.send_header("Content-Length", str(end - start + 1))
        self.send_header("Accept-Ranges", "bytes")
        self.end_headers()
        return f


def serve(folder):
    port = free_port()
    h = lambda *a, **k: Quiet(*a, directory=folder, **k)  # noqa: E731
    srv = http.server.ThreadingHTTPServer(("127.0.0.1", port), h)
    srv.handle_error = lambda *a: None      # (ffmpeg closes a connection it has seeked away from)
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    return srv, port


STANDIN = r'''#!/usr/bin/env python3
# a stand-in for yt-dlp: -J for the addresses the test knows, as yt-dlp answers
import json, sys
a = sys.argv[1:]
if a == ["--version"]:
    print("2099.01.01"); sys.exit(0)
url = a[-1]
known = json.load(open(%r))
# as yt-dlp does: the page fetched through the proxy it is given (only this computer's pages: the test's)
if "--proxy" in a and url.startswith("http://127.0.0.1"):
    import urllib.request, urllib.error
    px = a[a.index("--proxy") + 1]
    op = urllib.request.build_opener(urllib.request.ProxyHandler({"http": px, "https": px}))
    try:
        op.open(url, timeout=10).read()
    except urllib.error.HTTPError as e:
        if e.code == 403:
            print("ERROR: Unable to download webpage: HTTP Error 403: Forbidden (the proxy)", file=sys.stderr); sys.exit(1)
    except OSError as e:
        print("ERROR: " + str(e), file=sys.stderr); sys.exit(1)
if url not in known:
    print("ERROR: Unsupported URL: " + url, file=sys.stderr); sys.exit(1)
json.dump(known[url], sys.stdout)
'''


class Gate:
    def __init__(self, work, args):
        self.port = free_port()
        self.p = subprocess.Popen([sys.executable, os.path.join(HERE, "videogate.py"), "--bind", "127.0.0.1",
                                   "--port", str(self.port), "--yt-dlp", os.path.join(work, "yt-dlp"),
                                   "--aeravid", AERAVID] + args, stderr=open(os.path.join(work, "gate.log"), "a"))
        for _ in range(100):
            try:
                socket.create_connection(("127.0.0.1", self.port), 0.2).close()
                break
            except OSError:
                time.sleep(0.1)

    def get(self, path, timeout=60):
        try:
            with urllib.request.urlopen("http://127.0.0.1:%d%s" % (self.port, path), timeout=timeout) as r:
                return r.status, r.headers.get("Content-Type", ""), r.read()
        except urllib.error.HTTPError as e:
            return e.code, "", e.read()

    def stop(self):
        self.p.terminate()
        self.p.wait()


def packets(data):
    out, i = [], 0
    while i + 8 <= len(data):
        t, fl, z, n = struct.unpack(">BBHL", data[i:i + 8])
        out.append((chr(t), fl, data[i + 8:i + 8 + n], z, n))
        i += 8 + n
    return out, i == len(data)


def q(**kw):
    from urllib.parse import urlencode
    return urlencode(kw)


def main():
    if not os.access(AERAVID, os.X_OK):
        sys.exit("test_videogate: no aeravid at %s (make test builds it)" % AERAVID)
    work = tempfile.mkdtemp()
    www = os.path.join(work, "www")
    os.makedirs(www)
    clip = os.path.join(www, "clip.mkv")
    subprocess.run(["ffmpeg", "-v", "error", "-f", "lavfi", "-i", "testsrc2=size=480x270:rate=25:duration=4",
                    "-c:v", "ffv1", clip], check=True)
    srv, wport = serve(www)
    media = "http://127.0.0.1:%d/clip.mkv" % wport
    page = "https://videos.example.org/watch?v=abc"
    home = "http://127.0.0.1:%d/watch" % wport
    known = {
        page: {"title": "A test card – café 漢", "channel": "AERA", "duration": 4, "width": 480,
               "height": 270, "fps": 25, "is_live": False, "url": media, "http_headers": {"User-Agent": "test"}},
        home: {"title": "home", "duration": 4, "width": 480, "height": 270, "url": media},
        "https://videos.example.org/nourl": {"title": "x", "width": 480, "height": 270},
        "https://videos.example.org/broken": {"title": "x", "width": 480, "height": 270,
                                              "url": "http://127.0.0.1:%d/none.mkv" % wport},
    }
    with open(os.path.join(work, "known.json"), "w") as f:
        json.dump(known, f)
    yt = os.path.join(work, "yt-dlp")
    with open(yt, "w") as f:
        f.write(STANDIN % os.path.join(work, "known.json"))
    os.chmod(yt, os.stat(yt).st_mode | stat.S_IEXEC)
    # videos.example.org must resolve for the address check: the test's own hosts file is not ours to
    # change, so the "page" is checked through a name that resolves: localhost stands in with --allow-local
    g = Gate(work, ["--allow-local"])
    try:
        s, _, b = g.get("/version")
        check(s == 200 and b.startswith(b"videogate 1.0, ffmpeg ") and b"yt-dlp 2099.01.01" in b, "/version: %r" % b[:60])
        s, _, b = g.get("/nothing")
        check(s == 404, "an unknown page: 404")
        # the page's address must be checked: example.org's name may not resolve in a sandbox
        try:
            socket.getaddrinfo("videos.example.org", 443)
            page_ok = True
        except OSError:
            page_ok = False
        url = page if page_ok else home
        if not page_ok:
            known[home] = dict(known[page])
            with open(os.path.join(work, "known.json"), "w") as f:
                json.dump(known, f)
        s, ct, b = g.get("/info?" + q(url=url))
        lines = dict(l.split("\t", 1) for l in b.decode("utf-8").splitlines())
        check(s == 200 and lines.get("width") == "480" and lines.get("duration") == "4" and lines.get("live") == "0",
              "/info: %s" % sorted(lines.items())[:4])
        s, ct, b = g.get("/play?" + q(url=url, fmt="st4", w=320, h=200, fps=1250))
        pk, whole = packets(b)
        kinds = "".join(p[0] for p in pk)
        check(s == 200 and ct == "application/x-aera-video", "/play: 200, application/x-aera-video")
        check(whole and all(p[4] % 2 == 0 and p[3] == 0 for p in pk), "every packet whole, even and its third field 0")
        check(kinds.startswith("HWPV") and kinds.endswith("E") and set(kinds[3:-1]) == {"V"},
              "the order: head, working, palette, frames, end (%s...%s)" % (kinds[:5], kinds[-2:]))
        ver, fmt, w, h, fps, snd, rate, dur, tl = struct.unpack(">HHHHHHLLH", pk[0][2][:22])
        title = pk[0][2][22:22 + tl].decode("latin-1")
        # 480x270 (16:9) inside 320x200 with square pixels: 320 x 180
        check((ver, fmt, w, h, fps, snd, rate, dur) == (1, 4, 320, 180, 1250, 0, 0, 4000),
              "the head: %s" % ((ver, fmt, w, h, fps, snd, rate, dur),))
        check(title == "A test card ? café ?", "the title in Latin-1, ? for what it lacks: %r" % title)
        vs = [p for p in pk if p[0] == "V"]
        times = [struct.unpack(">L", p[2][:4])[0] for p in vs]
        check(45 <= len(vs) <= 50 and times == sorted(times) and times[0] == 0, "%d frames for 4 s at 12.5, in time order" % len(vs))
        check(vs[0][1] == 1 and all(p[1] == 0 for p in vs[1:]), "the first frame marked whole, no other")
        e = pk[-1][2]
        check(struct.unpack(">H", e[:2])[0] == 0, "it ends with 0: ended (%r)" % e[2:])
        # ST medium: pixels half as wide, the picture as many pixels across, half as high
        s, ct, b = g.get("/play?" + q(url=url, fmt="st2", w=640, h=200, fps=625, par=50))
        pk, _ = packets(b)
        ver, fmt, w, h = struct.unpack(">HHHH", pk[0][2][:8])
        # 16:9 in 640x200 of half-wide pixels: all 640 across (320 square), 180 high
        check((fmt, w, h) == (2, 640, 180), "st2, par 50: %dx%d" % (w, h))
        # the start later on: fewer frames, times from 0
        s, ct, b = g.get("/play?" + q(url=url, fmt="mono", w=160, h=96, fps=1250, at=2))
        pk, _ = packets(b)
        vs = [p for p in pk if p[0] == "V"]
        dur = struct.unpack(">L", pk[0][2][16:20])[0]
        check(20 <= len(vs) <= 26 and dur == 2000 and "P" not in "".join(p[0] for p in pk),
              "at=2: %d frames, 2000 ms left, no palette for mono" % len(vs))
        # the limit: kbs low, the same video sends less
        s, ct, b1 = g.get("/play?" + q(url=url, fmt="tc16", w=320, h=200, fps=1250))
        s, ct, b2 = g.get("/play?" + q(url=url, fmt="tc16", w=320, h=200, fps=1250, kbs=60))
        check(len(b2) < len(b1), "kbs=60 sends less than no limit (%d < %d KB)" % (len(b2) // 1024, len(b1) // 1024))
        # grey: no colour in the palette; bw: black and white only; pal: the screen's colours as given
        def palette_of(b):
            pk, _ = packets(b)
            p = [x for x in pk if x[0] == "P"][0][2]
            n = struct.unpack(">H", p[2:4])[0]
            return [tuple(p[4 + 3 * i:7 + 3 * i]) for i in range(n)]
        s, _, b = g.get("/play?" + q(url=url, fmt="st4", w=160, h=96, fps=1250, col="grey"))
        check(s == 200 and all(r == g_ == b_ for r, g_, b_ in palette_of(b)), "col=grey: a palette of greys")
        s, _, b = g.get("/play?" + q(url=url, fmt="st4", w=160, h=96, fps=1250, col="bw"))
        check(s == 200 and set(palette_of(b)) == {(0, 0, 0), (255, 255, 255)}, "col=bw: black and white")
        mine = "ffffff000000ff000000ff00" + "0000ff" + "00ffff" + "ffff00" + "ff00ff" + "bbbbbb" * 8
        s, _, b = g.get("/play?" + q(url=url, fmt="st4", w=160, h=96, fps=1250, pal=mine))
        check(s == 200 and palette_of(b) == [tuple(bytes.fromhex(mine)[i:i + 3]) for i in range(0, 48, 3)],
              "pal=: the screen's 16 colours used as given")
        s, _, b = g.get("/play?" + q(url=url, fmt="f6", w=160, h=96, fps=1250))
        check(s == 200 and palette_of(b)[63] == (0, 0, 0), "f6: its last pen, 255, black")
        for bad in (dict(col="red"), dict(pal="ffffff"), dict(pal="zz" * 48)):
            s, _, b = g.get("/play?" + q(url=url, fmt="st4", w=160, h=96, fps=1250, **bad))
            check(s == 400, "400 for %s" % bad)
        # bad requests
        for bad, why in ((dict(fmt="st4", w=320, h=200, fps=1250), "no url"),
                         (dict(url=url, fmt="xx", w=320, h=200, fps=1250), "a format"),
                         (dict(url=url, fmt="st4", w=100, h=200, fps=1250), "w not a multiple of 16"),
                         (dict(url=url, fmt="st4", w=320, h=2000, fps=1250), "h too large"),
                         (dict(url=url, fmt="st4", w=320, h=200, fps=50), "fps too low"),
                         (dict(url=url, fmt="st4", w=320, h=200, fps=1250, snd="s8m"), "sound, not yet"),
                         (dict(url="ftp://x/y", fmt="st4", w=320, h=200, fps=1250), "not http"),
                         (dict(url="http://a b/", fmt="st4", w=320, h=200, fps=1250), "a space in the address")):
            s, _, b = g.get("/play?" + q(**bad))
            check(s == 400 and b.startswith(b"videogate: "), "400 for %s: %r" % (why, b.strip()[:50]))
        s, _, b = g.get("/play?" + q(url="https://videos.example.org/nourl", fmt="st4", w=320, h=200, fps=1250))
        check(s in (502, 404), "no stream in yt-dlp's answer: %d" % s)
        # the stream where yt-dlp's -J may put it: only in requested_downloads; an address it reads as a
        # list (its first video); none at all (502, and the Gateway's log says what yt-dlp gave, no address)
        base = "http://127.0.0.1:%d/" % wport
        vid = {"title": "x", "duration": 4, "width": 480, "height": 270}
        known[base + "dl"] = dict(vid, requested_downloads=[{"format_id": "160", "url": media}])
        known[base + "list"] = {"_type": "playlist", "title": "a list", "entries": [dict(vid, url=media)]}
        known[base + "none"] = dict(vid, format_id="160", protocol="https",
                                    formats=[{"format_id": "160", "protocol": "https"}])
        with open(os.path.join(work, "known.json"), "w") as f:
            json.dump(known, f)
        for name in ("dl", "list"):
            s, _, b = g.get("/play?" + q(url=base + name, fmt="mono", w=160, h=96, fps=1250))
            pk, _ = packets(b)
            check(s == 200 and any(p[0] == "V" for p in pk), "the stream found: %s (%d, %d frames)" % (
                {"dl": "only in requested_downloads", "list": "a list's first video"}[name], s,
                sum(1 for p in pk if p[0] == "V")))
        known[base + "empty"] = {"_type": "playlist", "title": "a page", "entries": []}
        with open(os.path.join(work, "known.json"), "w") as f:
            json.dump(known, f)
        s, _, b = g.get("/play?" + q(url=base + "empty", fmt="mono", w=160, h=96, fps=1250))
        check(s == 404 and b"no video at that address" in b, "an empty list (yt-dlp's generic page): 404, no video (%d)" % s)
        s, _, b = g.get("/play?" + q(url=base + "none", fmt="mono", w=160, h=96, fps=1250))
        glog = open(os.path.join(work, "gate.log")).read()
        check(s == 502 and b"no stream for that video" in b and
              "no stream for that video: yt-dlp gave a video, format 160 (https), 1 formats (https), 0 with an address" in glog,
              "no stream: 502, and the log says what yt-dlp gave")
        s, _, b = g.get("/info?" + q(url="http://127.0.0.1:%d/unknown" % wport))
        check(s == 404, "an address yt-dlp doesn't know: 404 (%r)" % b.strip()[:60])
        known["http://127.0.0.1:%d/broken" % wport] = known["https://videos.example.org/broken"]
        with open(os.path.join(work, "known.json"), "w") as f:
            json.dump(known, f)
        s, _, b = g.get("/play?" + q(url="http://127.0.0.1:%d/broken" % wport, fmt="st4", w=320, h=200, fps=1250))
        pk, _ = packets(b)
        check(s == 200 and pk[-1][0] == "E" and struct.unpack(">H", pk[-1][2][:2])[0] == 1,
              "a stream that doesn't open: E with 1 (%r)" % (pk[-1][2][2:60] if pk else b""))
        # two at once, a third refused
        import concurrent.futures as cf
        with cf.ThreadPoolExecutor(3) as ex:
            fs = [ex.submit(g.get, "/play?" + q(url=url, fmt="tc16", w=320, h=200, fps=1250)) for _ in range(3)]
            codes = sorted(f.result()[0] for f in fs)
        check(codes == [200, 200, 503], "two at once, the third 503: %s" % codes)
        # an Atari that stops reading: the service carries on with others
        sk = socket.create_connection(("127.0.0.1", g.port))
        sk.sendall(("GET /play?%s HTTP/1.0\r\n\r\n" % q(url=url, fmt="st4", w=320, h=200, fps=1250)).encode())
        time.sleep(1)
        s, _, b = g.get("/version", timeout=10)
        check(s == 200, "one Atari paused (not reading), another served")
        sk.close()
    finally:
        g.stop()
    # the proxy yt-dlp and ffmpeg go through: every host checked, a CONNECT's too
    sys.path.insert(0, HERE)
    import videogate
    # an address typed with Caps Lock: the scheme, the host and YouTube's words in lowercase, the ID as typed
    for typed, want in (
            ("HTTPS://WWW.YOUTUBE.COM/WATCH?V=1x8aWahcXTg", "https://www.youtube.com/watch?v=1x8aWahcXTg"),
            ("https://YouTube.com/Shorts/AbCdEfGhIjK", "https://youtube.com/shorts/AbCdEfGhIjK"),
            ("HTTPS://YOUTU.BE/1x8aWahcXTg?SI=XyZ", "https://youtu.be/1x8aWahcXTg?si=XyZ"),
            ("https://www.youtube.com/watch?v=1x8aWahcXTg&LIST=PLaBc&t=30s",
             "https://www.youtube.com/watch?v=1x8aWahcXTg&list=PLaBc&t=30s"),
            ("HTTPS://VIDEOS.EXAMPLE.ORG/Clip/ABC.MP4", "https://videos.example.org/Clip/ABC.MP4")):
        got = videogate.plain_url(typed)
        check(got == want, "the address as yt-dlp knows it: %s -> %s" % (typed, got))
    for allow, want in ((False, 403), (True, 200)):
        px = videogate.CheckedProxy(allow)
        # (a raw request: urllib leaves the proxy out for 127.0.0.1 where no_proxy says so)
        sk = socket.create_connection(("127.0.0.1", px.port), 5)
        sk.sendall(("GET http://127.0.0.1:%d/clip.mkv HTTP/1.0\r\nHost: x\r\n\r\n" % wport).encode())
        resp = b""
        while b"\r\n\r\n" not in resp or len(resp.partition(b"\r\n\r\n")[2]) < 16:
            d = sk.recv(65536)
            if not d:
                break
            resp += d
        sk.close()
        got = int(resp.split(b" ")[1]) if resp.startswith(b"HTTP/") else 0
        body = resp.partition(b"\r\n\r\n")[2][:16]
        check(got == want and (want != 200 or body == open(clip, "rb").read(16)),
              "the proxy, %s --allow-local: a page on this computer %d" % ("with" if allow else "without", got))
        sk = socket.create_connection(("127.0.0.1", px.port), 5)
        sk.sendall(("CONNECT 127.0.0.1:%d HTTP/1.1\r\nHost: x\r\n\r\n" % wport).encode())
        first = sk.recv(64).split(b"\r\n")[0]
        sk.close()
        check((b" 403 " in first) == (not allow) and (b" 200 " in first) == allow,
              "the proxy's CONNECT, %s --allow-local: %r" % ("with" if allow else "without", first))
        sk = socket.create_connection(("127.0.0.1", px.port), 5)
        sk.sendall(b"GET ftp://127.0.0.1/x HTTP/1.1\r\n\r\n")
        check(b" 400 " in sk.recv(64), "the proxy refuses what isn't http (400)")
        sk.close()
    # without --allow-local: an address on the home network refused
    g = Gate(work, [])
    try:
        s, _, b = g.get("/play?" + q(url=home, fmt="st4", w=320, h=200, fps=1250))
        check(s == 403 and b"home network" in b, "without --allow-local, a home address: 403 (%r)" % b.strip())
    finally:
        g.stop()
    # only the Atari named by --allow
    g = Gate(work, ["--allow", "192.168.1.77"])
    try:
        s, _, b = g.get("/version")
        check(s == 403, "--allow another address: this computer refused, 403")
    finally:
        g.stop()
    srv.shutdown()
    log = open(os.path.join(work, "gate.log")).read()
    check("clip.mkv" not in log and "/watch" not in log, "the log names hosts, never a path")
    shutil.rmtree(work, ignore_errors=True)
    print("videogate: %s" % ("all passed" if not failed else "%d FAILED" % failed))
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
