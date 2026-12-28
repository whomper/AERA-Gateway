# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 AERA | Erez Yaary
"""chatpics: the pictures of EChat's chat networks (EChat's docs/GATEWAY-PROTOCOL.md 8): down as a baseline JPEG that
fits the Atari (a Falcon, TT or CT60 decodes it) or as the screen's own pens through aerapens (an ST or STE), and up
as the user's own JPEG or PNG, sent as it is. Pillow (python3-pil) makes the JPEGs; aerapens is the one web's install
builds, behind a socket of its own for this service (chatgate-pens, systemd's, one aerapens a connection).

Nothing here logs a picture, a name or a path. Standard library, and Pillow."""

import io
import os
import re
import socket
import time
import zlib

PENS_SOCKET = "/run/chatgate-pens.sock"
PENS_TIME = 6
PENS_ANSWER_MAX = 1 << 20
ICON_MAX = 24576                    # the largest chat picture the Gateway sends for ICON (OK's seventh number)
ICON_BOX = 256                      # no chat picture is made larger than this on a side, whatever ICON asks for
PIXELS = 40_000_000                 # a picture beyond this is refused, not opened
RAW_KEPT = 8                        # pictures kept in memory as they came, the oldest dropped
MADE_KEPT = 16
JPEG_MAGIC, PNG_MAGIC = b"\xff\xd8\xff", b"\x89PNG\r\n\x1a\n"
SIZE = re.compile(r"([1-9][0-9]{0,3})x([1-9][0-9]{0,3})")
NAME = re.compile(r"[^A-Za-z0-9._-]")


def sock_ask(path, request, wait=PENS_TIME, most=PENS_ANSWER_MAX):
    """the answer of the tool behind the socket (systemd starts one a connection), or None"""
    if not path or not os.path.exists(path):
        return None
    deadline = time.monotonic() + wait
    try:
        with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as s:
            s.settimeout(wait)
            s.connect(path)
            s.sendall(request)
            s.shutdown(socket.SHUT_WR)
            parts, size = [], 0
            while True:
                left = deadline - time.monotonic()
                if left <= 0:
                    return None
                s.settimeout(left)
                b = s.recv(65536)
                if not b:
                    break
                parts.append(b)
                size += len(b)
                if size > most:
                    return None
            return b"".join(parts)
    except OSError:
        return None


def pens_request(n, w, h, rgb, data):
    """aerapens' request (EWEBST.PRG's decoders, "t": the pens the ST would make byte for byte)"""
    return (b"AEPQ\1t" + bytes([n - 1, 0]) + w.to_bytes(2, "big") + h.to_bytes(2, "big") +
            len(data).to_bytes(4, "big") + rgb + data)


def pens_answer(answer):
    """(the pens, "aerapens COMMON BUILD") from aerapens' answer, or None when it isn't a good one"""
    line, nl, out = (answer or b"").partition(b"\n")
    if not nl or not line.startswith(b"aerapens ") or len(line) > 200 or len(out) < 20 or out[:4] != b"EWPN":
        return None
    pw, ph, depth, mask = int.from_bytes(out[8:10], "big"), int.from_bytes(out[10:12], "big"), out[5], out[6] & 1
    if depth not in (1, 2, 4, 8) or len(out) != 20 + ph * ((pw * depth + 7) // 8 + (mask and (pw + 7) // 8)):
        return None
    return out, line.decode("ascii", "replace")


def palette_crc(rgb):
    return "%08x" % (zlib.crc32(rgb) & 0xffffffff)


def have_pillow():
    try:
        import PIL  # noqa: F401
    except ImportError:
        return False
    return True


def kind_of(data):
    """"jpeg", "png" or None by the first bytes"""
    if data[:3] == JPEG_MAGIC:
        return "jpeg"
    if data[:8] == PNG_MAGIC:
        return "png"
    return None


def open_image(data):
    """(Pillow's image, nothing) or (None, why not)"""
    try:
        from PIL import Image
    except ImportError:
        return None, "Pillow is not installed on the Gateway"
    try:
        im = Image.open(io.BytesIO(data))
        if im.size[0] * im.size[1] > PIXELS:
            return None, "the picture is too big"
        im.load()
        return im, ""
    except Exception:           # Pillow raises many kinds for what it can't read
        return None, "the Gateway can't read this picture"


def make_jpeg(data, maxw, maxh, maxbytes, fresh=False):
    """(a baseline JPEG that fits maxw x maxh and maxbytes, its WxH) or (None, why not). fresh: always made again, 4:2:0,
    with none of the source's metadata (the chats' pictures: a contact's own file never goes on as it is)"""
    im, why = open_image(data)
    if im is None:
        return None, why
    from PIL import Image, ImageOps
    w, h = im.size
    turned = (im.getexif() or {}).get(0x0112, 1) not in (1, 0)
    if not fresh and im.format == "JPEG" and not im.info.get("progressive") and not turned and w <= maxw and h <= maxh \
            and len(data) <= maxbytes and im.mode in ("RGB", "L"):
        return data, "%dx%d" % (w, h)
    im = ImageOps.exif_transpose(im)
    if im.mode in ("RGBA", "LA", "PA") or "transparency" in im.info:
        flat = Image.new("RGB", im.size, (255, 255, 255))
        flat.paste(im.convert("RGBA"), mask=im.convert("RGBA").split()[3])
        im = flat
    else:
        im = im.convert("RGB")
    im.thumbnail((maxw, maxh))
    for scale in (1.0, 0.8, 0.64, 0.5, 0.4, 0.3, 0.2):
        cur = im if scale == 1.0 else im.resize((max(8, int(im.size[0] * scale)), max(8, int(im.size[1] * scale))))
        for q in (85, 70, 55, 40, 30):
            out = io.BytesIO()
            cur.save(out, "JPEG", quality=q, progressive=False, optimize=True, **({"subsampling": 2} if fresh else {}))
            if out.tell() <= maxbytes:
                return out.getvalue(), "%dx%d" % cur.size
    return None, "the picture won't fit"


def pens_input(data):
    """data as aerapens takes it: a JPEG, PNG or GIF as it came; anything else Pillow reads as a PNG (upright)"""
    im, why = open_image(data)
    if im is None:
        return None
    from PIL import ImageOps
    orient = (im.getexif() or {}).get(0x0112, 1) if im.format in ("JPEG", "WEBP", "TIFF", "MPO") else 1
    turned = orient in (2, 3, 4, 5, 6, 7, 8)
    if im.format in ("JPEG", "PNG", "GIF") and not turned:
        return data, im.size
    im = ImageOps.exif_transpose(im)
    alpha = im.mode in ("RGBA", "LA", "PA") or "transparency" in im.info
    out = io.BytesIO()
    im.convert("RGBA" if alpha else "RGB").save(out, "PNG", compress_level=1)
    return out.getvalue(), im.size


def aspect_fit(sw, sh, w, h):
    """the size of a picture of sw x sh shown inside w x h with its shape kept, never larger than it is"""
    scale = min(w / sw, h / sh, 1.0)
    return max(1, int(sw * scale)), max(1, int(sh * scale))


def pens_bytes(w, h, n):
    """what EWPN pens of w x h with n pens take: a 20-byte head, then rows of whole bytes (no mask)"""
    depth = 1 if n <= 2 else 2 if n <= 4 else 4 if n <= 16 else 8
    return 20 + h * ((w * depth + 7) // 8)


class Pictures:
    """PAL, PIC and PUT of one network, for the sessions that speak for it"""

    def __init__(self, net):
        self.net = net
        self.raw = {}               # attachment id -> bytes
        self.made = {}
        self.pens_socket = PENS_SOCKET

    # ------------------------------------------------------------ PAL

    def pal(self, session, f):
        n = int(f[0]) if f and f[0].isdigit() else 0
        if n not in (2, 4, 16, 256) or len(f) < 2 or not re.fullmatch(r"[0-9a-fA-F]{%d}" % (6 * n), f[1]):
            session.send("X", "400", "PAL", "PAL <n> <hex>")
            return
        rgb = bytes.fromhex(f[1])
        crc = palette_crc(rgb)
        session.pals[crc] = rgb
        while len(session.pals) > 4:
            session.pals.pop(next(iter(session.pals)))
        session.send("K", crc)

    # ------------------------------------------------------------ PIC

    def source(self, chat, m):
        """the bytes of a picture message, or (None, why)"""
        key = m["att"] or ("m%d" % m["id"])
        if key in self.raw:
            return self.raw[key], ""
        if not m["att"]:
            return None, "The picture is no longer on the Gateway"
        from chatsignal import RpcError
        try:
            res = self.net.rpc.call("getAttachment", self.net.acct({"id": m["att"]}))
            import base64
            data = base64.b64decode((res or {}).get("data", ""))
        except (RpcError, ValueError):
            return None, "The picture is no longer on the Gateway"
        if not data:
            return None, "The picture is no longer on the Gateway"
        self.keep(key, data)
        return data, ""

    def keep(self, key, data):
        self.raw[key] = data
        while len(self.raw) > RAW_KEPT:
            self.raw.pop(next(iter(self.raw)))

    def answer(self, session, chat_id, mid, size, why, data):
        if data is None:
            session.send("P", chat_id, mid, "0x0", why[:60], "0")
        else:
            session.send_block(("P", chat_id, mid, size, "-", str(len(data))), data)

    def pic(self, session, f):
        if len(f) < 5 or not f[1].isdigit() or f[2] not in ("0", "1") or not SIZE.fullmatch(f[3]) or not f[4].isdigit():
            session.send("X", "400", "PIC", "PIC <chat> <id> <big> <WxH> <bytes>")
            return
        if session.pic_queue >= 2:
            session.send("X", "429", "PIC", "two pictures are waiting")
            return
        chat = self.net.chat_of(session, "PIC", f[0])
        m = self.net.store.message(int(f[1])) if f[1].isdigit() else None
        if chat is None:
            return
        if m is None or m["chat"] != chat["id"] or m["kind"] != "P":
            session.send("X", "404", "PIC", "no such picture")
            return
        w, h = (int(x) for x in SIZE.fullmatch(f[3]).groups())
        mw, mh = session.maxpic
        w, h = min(w, mw), min(h, mh)
        limit = min(int(f[4]), self.net.max_photo)
        opts = dict(p.split("=", 1) for p in (f[5] if len(f) > 5 else "").split(";") if "=" in p)
        session.pic_queue += 1
        try:
            self.make(session, chat, m, w, h, limit, opts)
        finally:
            session.pic_queue = max(0, session.pic_queue - 1)

    def make(self, session, chat, m, w, h, limit, opts):
        cid, mid = "c%d" % chat["id"], str(m["id"])
        session.send("W", "W", "0")
        data, why = self.source(chat, m)
        if data is None:
            self.answer(session, cid, mid, "", why, None)
            return
        if session.picture == "pens":
            crc = opts.get("pal", "")
            rgb = session.pals.get(crc)
            if rgb is None:
                session.send("K", "need", cid, mid)
                return
            key = (m["id"], "pens", crc, w, h, limit)
            if key not in self.made:
                if not os.path.exists(self.pens_socket):
                    # (EChat matches "for this screen are not available" and shows its own words)
                    self.answer(session, cid, mid, "", "pictures for this screen are not available: install web", None)
                    return
                made = self.make_pens(data, rgb, w, h, limit)
                if isinstance(made, str):
                    self.answer(session, cid, mid, "", made, None)
                    return
                self.remember(key, made)
            out, size = self.made[key]
        else:
            key = (m["id"], "jpeg", w, h, limit)
            if key not in self.made:
                out, size = make_jpeg(data, w, h, limit)
                if out is None:
                    self.answer(session, cid, mid, "", size, None)
                    return
                self.remember(key, (out, size))
            out, size = self.made[key]
        self.answer(session, cid, mid, size, "", out)

    def make_pens(self, data, rgb, w, h, limit):
        """(EWPN pens, "WxH") in the box w x h with the picture's own shape and at most limit bytes, or why not:
        aerapens is asked for the fitted size (never the box's: it would stretch), smaller until it fits"""
        src = pens_input(data)
        if src is None:
            return "the Gateway can't read this picture"
        src, (sw, sh) = src
        n = len(rgb) // 3
        fw, fh = aspect_fit(sw, sh, w, h)
        for _ in range(8):
            while pens_bytes(fw, fh, n) > limit and (fw > 8 or fh > 8):      # (by the size it will have)
                fw, fh = max(1, int(fw * 0.85)), max(1, int(fh * 0.85))
            if pens_bytes(fw, fh, n) > limit:
                break
            got = pens_answer(sock_ask(self.pens_socket, pens_request(n, fw, fh, rgb, src)))
            if got is None:
                return "the Gateway can't make this picture"
            out = got[0]
            if len(out) <= limit:
                return out, "%dx%d" % (int.from_bytes(out[8:10], "big"), int.from_bytes(out[10:12], "big"))
            fw, fh = max(1, int(fw * 0.8)), max(1, int(fh * 0.8))             # (a mask or the like made it larger)
        return "the picture won't fit"

    def remember(self, key, value):
        self.made[key] = value
        while len(self.made) > MADE_KEPT:
            self.made.pop(next(iter(self.made)))

    # ------------------------------------------------------------ ICON

    def icon(self, session, f):
        """ICON <chat> <max WxH> <max bytes>: the answer N <chat> <version> <WxH> <why> <bytes>, then the JPEG;
        N <chat> - 0x0 <why> 0 and no block when there is none (the pictures of chat lists, PROPOSAL-GATEWAY-ICONS)"""
        if len(f) < 3 or not SIZE.fullmatch(f[1]) or not f[2].isdigit():
            session.send("X", "400", "ICON", "ICON <chat> <WxH> <bytes>")
            return
        chat = self.net.chat_of(session, "ICON", f[0])
        if chat is None:
            return
        w, h = (min(int(x), ICON_BOX) for x in SIZE.fullmatch(f[1]).groups())
        limit = min(int(f[2]), self.net.icon_max)
        if not self.net.icon_lock.acquire(False):
            session.send("X", "429", "ICON", "busy with another picture")
            session.send("Z", "2", "Busy with another picture")
            return
        try:
            token, size, data, why = self.net.icon_for(chat, w, h, limit)
        finally:
            self.net.icon_lock.release()
        cid = "c%d" % chat["id"]
        if data is None:
            session.send("N", cid, "-", "0x0", why[:60], "0")
        else:
            session.send_block(("N", cid, token, size, "-", str(len(data))), data)

    # ------------------------------------------------------------ PUT

    def put(self, session, f):
        """PUT <chat> <reply> <tag> <name> <caption> <bytes>, then the block: the user's own JPEG or PNG, as it is"""
        from chatsignal import TAG
        if len(f) < 6 or not TAG.fullmatch(f[2]) or not f[5].isdigit():
            session.send("X", "400", "PUT", "PUT <chat> <reply> <tag> <name> <caption> <bytes>")
            session.close_after = True
            return
        tag, n = f[2], int(f[5])
        ctx = "PUT:" + tag
        if n > self.net.max_put or n < 1:
            session.send("X", "413" if n > 1 else "400", ctx, "the file is too big" if n > 1 else "no file")
            session.close_after = True      # (a block that size isn't read: the connection is closed)
            return
        data = session.read_block(n, 30)
        if data is None:
            session.send("X", "408", ctx, "the file did not arrive")
            session.close_after = True
            return
        if len(f[4].encode("utf-8")) > 2000:           # (the caption is text: the limit of a message's; spec-silent, refused)
            session.send("X", "413", ctx, "the caption is too long")
            return
        kind = kind_of(data)
        if kind is None:
            session.send("X", "415", ctx, "only a JPEG or PNG file can be sent")
            return
        im, why = open_image(data)
        if im is None:
            session.send("X", "415", ctx, "the Gateway can't read this picture")
            return
        name = NAME.sub("_", os.path.basename(f[3]))[:40] or "photo." + ("jpg" if kind == "jpeg" else "png")
        mime = "image/jpeg" if kind == "jpeg" else "image/png"
        import base64
        uri = "data:%s;filename=%s;base64,%s" % (mime, name, base64.b64encode(data).decode())
        size = "%dx%d" % im.size
        self.net.send_out(session, f[0], f[1], tag, ctx, f[4], uri, (size, f[4]), data)
