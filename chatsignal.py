# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 AERA | Erez Yaary
"""chatsignal: the Signal network of chatgate (EChat's docs/GATEWAY-PROTOCOL.md and GATEWAY-SIGNAL.md, protocol 1).
signal-cli runs as a unit of its own and chatgate talks to its JSON-RPC daemon on a Unix socket: linking as a device
by QR, the contacts and groups, messages in and out, read receipts. signal-cli keeps no history for a linked device,
so the messages are kept in chatstore.py from the link on.

The log names counts and states, never a message, name, number, UUID, key or path. Standard library only (Pillow
comes in chatpics.py, for the pictures)."""

import base64
import hashlib
import json
import queue
import re
import socket
import threading
import time

import chatpics
import chatstore

SOCKET = "/run/chat-signal/socket"
DEVICE_NAME = "EChat"
RPC_WAIT = 30                       # seconds signal-cli has to answer (a SEND: X 504 after)
LINK_TRIES = 10                     # QR codes about a minute apart, then A LINKFAIL timeout
PAGE = 30
LIST_MAX = 200
ICON_RPC_WAIT = 10                  # seconds signal-cli has to give an avatar
ICON_RECHECK = 6 * 3600             # a picture handed out is looked at again after this long (the contact may have changed it)
ICON_NONE_KEEP = 3600               # "no picture" is believed this long
ICON_KEPT = 256                     # chats whose picture state is held (the made JPEGs are small)
ICON_RAW_KEPT = 8                   # avatars held as signal-cli gave them, the oldest dropped
PICTURES = ("image/jpeg", "image/png", "image/gif", "image/webp", "image/bmp")
OFFLINE_DAYS = (7, 14, 21, 25, 28, 29)
TAG = re.compile(r"[A-Za-z0-9]{1,8}")
CHAT = re.compile(r"c([0-9]{1,18})")


def cut(text, n, dots=False):
    """text of at most n bytes, cut at a character boundary (with ... when asked and cut)"""
    b = text.encode("utf-8")
    if len(b) <= n:
        return text
    keep = n - 3 if dots else n
    return b[:keep].decode("utf-8", "ignore") + ("..." if dots else "")


def cid_of(text):
    m = CHAT.fullmatch(text or "")
    return int(m.group(1)) if m else None


def first_name(name):
    return (name or "").split(" ")[0]


class RpcError(Exception):
    def __init__(self, code, message):
        super().__init__(message)
        self.code, self.message = code, message


class Rpc:
    """JSON-RPC 2.0 to signal-cli, one JSON object a line; notifications go to on_notify"""

    def __init__(self, path, on_notify, on_lost):
        self.path, self.on_notify, self.on_lost = path, on_notify, on_lost
        self.sock = None
        self.pending = {}
        self.next_id = 1
        self.lock = threading.Lock()
        self.wlock = threading.Lock()

    def connect(self):
        s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        s.settimeout(5)
        try:
            s.connect(self.path)
        except OSError:
            s.close()
            raise
        s.settimeout(None)
        self.sock = s
        threading.Thread(target=self.reader, args=(s,), daemon=True).start()

    def close(self):
        s, self.sock = self.sock, None
        if s:
            try:
                s.close()
            except OSError:
                pass

    def reader(self, s):
        buf = b""
        try:
            while True:
                data = s.recv(65536)
                if not data:
                    break
                buf += data
                while b"\n" in buf:
                    line, buf = buf.split(b"\n", 1)
                    if line.strip():
                        self.dispatch(line)
        except OSError:
            pass
        with self.lock:
            lost = [p for p in self.pending.values()]
            self.pending = {}
        for p in lost:
            p["error"] = (-1, "signal-cli closed the connection")
            p["event"].set()
        if self.sock is s:
            self.sock = None
            self.on_lost()

    def dispatch(self, line):
        try:
            msg = json.loads(line)
        except ValueError:
            return
        if not isinstance(msg, dict):
            return
        if "id" in msg and msg.get("id") is not None and ("result" in msg or "error" in msg):
            with self.lock:
                p = self.pending.pop(msg["id"], None)
            if p:
                if "error" in msg:
                    e = msg["error"] or {}
                    p["error"] = (e.get("code", 0), e.get("message", ""))
                else:
                    p["result"] = msg.get("result")
                p["event"].set()
        elif msg.get("method"):
            try:
                self.on_notify(msg["method"], msg.get("params") or {})
            except Exception:                   # (a bad envelope never stops the reader)
                pass

    def call(self, method, params=None, timeout=RPC_WAIT):
        s = self.sock
        if s is None:
            raise RpcError(-1, "signal-cli is not running")
        with self.lock:
            rid = self.next_id
            self.next_id += 1
            p = {"event": threading.Event()}
            self.pending[rid] = p
        data = (json.dumps({"jsonrpc": "2.0", "id": rid, "method": method, "params": params or {}}) + "\n").encode()
        try:
            with self.wlock:
                s.sendall(data)
        except OSError:
            with self.lock:
                self.pending.pop(rid, None)
            raise RpcError(-1, "signal-cli is not running")
        if not p["event"].wait(timeout):
            with self.lock:
                self.pending.pop(rid, None)
            raise RpcError(-2, "signal-cli did not answer in time")
        if "error" in p:
            raise RpcError(*p["error"])
        return p.get("result")


class SignalNetwork:
    """the one Signal account behind the service, shared by the connections that speak for it"""
    name = "signal"
    caps = "groups,photos,sendphotos,reply,receipts,note"
    socket_path = SOCKET
    sweep_every = 30

    def __init__(self, gate=None, folder=None):
        self.gate = gate
        self.folder = folder
        self.store = chatstore.Store(folder)
        self.rpc = Rpc(self.socket_path, self.notify, self.lost)
        self.sessions = []
        self.lock = threading.RLock()
        self.state = "off"                  # off | unlinked | linking | ready
        self.account = None                 # the linked number (or uuid)
        self.self_id = None                 # what the account's own messages are keyed as
        self.qr = None
        self.started = False
        self.linking = False
        self.phone_seen = None
        self.warned = 0
        self.degraded = False
        self.stop = False
        self.inbox = queue.Queue()
        self.first = threading.Event()      # set once the first look at signal-cli's socket is done
        self.max_photo = 196608
        self.max_put = 1 << 20
        self.pictures = chatpics.Pictures(self)
        # the chats' pictures (ICON): nothing is written to disk for them; signal-cli keeps the avatars
        self.icon_max = chatpics.ICON_MAX if chatpics.have_pillow() else 0      # OK's seventh number: 0, no pictures
        self.icons = {}                     # chat id -> {"tok": version or None (no picture), "at": time, "raw", "made"}
        self.icon_hint = {}                 # chat id -> the version token the row carries before the picture was fetched
        self.icon_lock = threading.Lock()   # one picture at a time, whoever asks
        self.icon_ok = True                 # signal-cli has a getAvatar at all
        self.icon_sent = self.icon_none = 0
        self.icon_logged = (0, 0)
        self.icon_log_time = 0.0

    # ------------------------------------------------------------ the sessions

    def join(self, session):
        """a connection that has passed AUTH: the lines it opens with, and from then on the events"""
        self.ensure_started()
        self.first.wait(3)
        with self.lock:
            lines = self.opening(session)
            self.sessions.append(session)
        return lines

    def detach(self, session):
        with self.lock:
            if session in self.sessions:
                self.sessions.remove(session)

    def broadcast(self, *line, only_open=None):
        with self.lock:
            sessions = list(self.sessions)
        for s in sessions:
            if only_open is None or s.open_chat == only_open:
                s.send(*line)

    def ensure_started(self):
        with self.lock:
            if self.started:
                return
            self.started = True
        threading.Thread(target=self.supervise, daemon=True).start()
        threading.Thread(target=self.work, daemon=True).start()

    def shutdown(self):
        self.stop = True
        self.rpc.close()

    # ------------------------------------------------------------ the supervisor

    def supervise(self):
        last = 0
        while not self.stop:
            if self.rpc.sock is None:
                try:
                    self.rpc.connect()
                except OSError:
                    self.set_state("off")
                    self.first.set()
                    time.sleep(self.retry_wait())
                    continue
                self.begin()
                self.first.set()
            now = time.time()
            if now - last >= self.sweep_every:
                last = now
                self.sweep(now)
            time.sleep(1)

    retry = 3

    def retry_wait(self):
        return self.retry

    def begin(self):
        """connected to signal-cli: which account, if any"""
        try:
            accounts = self.rpc.call("listAccounts")
        except RpcError:
            self.rpc.close()
            return
        mine = self.store.get("account")
        found = [a.get("number") or a.get("aci") for a in accounts or [] if isinstance(a, dict)]
        found = [a for a in found if a]
        if found and self.store.get("unlinked") == "1":
            found = []                      # (removed on the phone: signal-cli still lists it, but it is not ours any more)
        if found:
            self.account = mine if mine in found else found[0]
            self.after_link()
        else:
            self.account = None
            self.set_state("unlinked")

    def lost(self):
        self.set_state("off")

    def set_state(self, state):
        with self.lock:
            if self.state == state:
                return
            self.state = state
            if state == "off":
                self.broadcast("X", "502", "-", "signal-cli is not running")
            elif state == "unlinked":
                self.broadcast("A", "UNLINKED")
            elif state == "ready":
                self.broadcast("A", "READY")

    def after_link(self):
        self.store.put("account", self.account or "")
        self.store.put("unlinked", "0")
        self.self_id = self.account
        self.phone_seen = float(self.store.get("phone_seen", time.time()))
        try:
            self.sync_chats()           # (before A READY: the first LIST finds the chats)
        except RpcError:
            pass
        self.set_state("ready")

    def opening(self, session):
        if self.state == "off":
            return [("X", "502", "-", "signal-cli is not running")]
        if self.state == "unlinked":
            return [("A", "UNLINKED")]
        if self.state == "linking":
            out = [("A", "WAIT", "Linking...")]
            return out + ([("A", "QR", str(int(self.qr[1])), self.qr[0])] if self.qr else [])
        return [("A", "READY"), ("S", "Online")]

    def acct(self, params=None):
        p = dict(params or {})
        if self.account:
            p["account"] = self.account
        return p

    # ------------------------------------------------------------ linking

    def link(self, session):
        with self.lock:
            if self.state != "unlinked" or self.linking:
                session.send("X", "409", "LINK", "already linked or linking")
                return
            self.linking = True
        self.set_state("linking")
        threading.Thread(target=self.link_run, daemon=True).start()

    def link_run(self):
        reason = "timeout"
        try:
            for _ in range(LINK_TRIES):
                try:
                    uri = self.rpc.call("startLink", {})["deviceLinkUri"]
                except (RpcError, KeyError, TypeError):
                    reason = "error"
                    break
                if len(uri.encode()) > 150:
                    reason = "toolong"
                    break
                self.qr = (uri, QR_SECONDS)
                self.broadcast("A", "QR", str(QR_SECONDS), uri)
                try:
                    res = self.rpc.call("finishLink", {"deviceLinkUri": uri, "deviceName": DEVICE_NAME},
                                        timeout=QR_SECONDS + 5)
                except RpcError as e:
                    if e.code == -2 or "timed out" in e.message.lower():
                        continue
                    reason = "limit" if "limit" in e.message.lower() else (
                        "refused" if "refus" in e.message.lower() or "denied" in e.message.lower() else "error")
                    break
                self.broadcast("A", "WAIT", "Linking...")
                number = res.get("number") if isinstance(res, dict) else None
                self.account = number or self.account
                if not self.account:
                    try:
                        found = self.rpc.call("listAccounts") or []
                        self.account = (found[0].get("number") or found[0].get("aci")) if found else None
                    except (RpcError, AttributeError, IndexError):
                        pass
                self.qr = None
                self.linking = False
                self.after_link()
                return
        finally:
            self.linking = False
        self.qr = None
        self.broadcast("A", "LINKFAIL", reason)
        self.set_state("unlinked")          # (A UNLINKED, once)

    def signout(self, session):
        """the local data of the account and the store (the phone's list keeps the entry until the user removes it)"""
        if self.account and self.state in ("ready",):
            try:
                self.rpc.call("deleteLocalAccountData", self.acct({"ignoreRegistered": True}))
            except RpcError:
                pass
        self.store.wipe()
        self.account = None
        self.self_id = None
        self.pictures.raw.clear()
        self.pictures.made.clear()
        self.icons.clear()
        self.icon_hint.clear()
        was = self.state
        self.broadcast("A", "OUT", "signout")
        self.set_state("unlinked")          # (A UNLINKED, once)
        if was == "unlinked":
            self.broadcast("A", "UNLINKED")
        self.broadcast("S", "Remove EChat from Signal's linked devices on your phone too")

    # ------------------------------------------------------------ chats

    def sync_chats(self):
        mine = self.self_id
        changed = []
        for c in self.rpc.call("listContacts", self.acct()) or []:
            if not isinstance(c, dict):
                continue
            key = c.get("uuid") or c.get("number")
            if not key:
                continue
            me = key == mine or c.get("number") == mine
            title = "Note to Self" if me else c.get("name") or c.get("nickName") or c.get("profileName") or c.get("number") or ""
            if isinstance(c.get("profile"), dict):
                title = title or " ".join(x for x in (c["profile"].get("givenName"), c["profile"].get("familyName")) if x)
            row = self.store.ensure_chat(key, "U", title or "Unknown")
            blocked = 1 if c.get("isBlocked") else 0
            flags = "".join(sorted(set(row["flags"]) - set("MN")))
            if c.get("muted") or c.get("isMuted"):
                flags += "M"
            if me:
                flags += "N"
            self.store.set_flags(row["id"], flags, blocked)
            self.hint_icon(row["id"], self.contact_hint(c), changed)
        for g in self.rpc.call("listGroups", self.acct({"detailed": True})) or []:
            if not isinstance(g, dict) or not g.get("id"):
                continue
            row = self.store.ensure_chat(g["id"], "G", g.get("name") or "Group", g["id"])
            ro = g.get("isMember") is False or (g.get("permissionSendMessage") == "ONLY_ADMINS"
                                                and not self.is_admin(g))
            flags = "".join(sorted(set(row["flags"]) - set("RM")))
            flags += "R" if ro else ""
            flags += "M" if g.get("isMuted") or g.get("muted") else ""
            self.store.set_flags(row["id"], flags, 1 if g.get("isBlocked") else 0)
        for cid in changed:                 # (a contact's profile changed: the row's version changes, the Atari asks again)
            chat = self.store.chat(cid)
            if chat is not None and not chat["hidden"]:
                self.broadcast(*self.row(chat))

    @staticmethod
    def contact_hint(c):
        """the version a contact's row carries before her picture has been fetched, from the profile data of
        listContacts: "-" when signal-cli says she has none, else a token of the profile's own update stamp (it changes
        when she changes her profile, so the Atari asks again), "u0" when signal-cli says nothing"""
        prof = c.get("profile") if isinstance(c.get("profile"), dict) else {}
        if prof.get("hasAvatar") is False:
            return "-"
        stamp = prof.get("lastUpdateTimestamp")
        if stamp is None:
            return "u0"
        return "u" + hashlib.sha256(str(stamp).encode()).hexdigest()[:11]

    def hint_icon(self, cid, hint, changed):
        old = self.icon_hint.get(cid)
        self.icon_hint[cid] = hint
        if old is not None and old != hint:
            self.icons.pop(cid, None)       # (what was fetched is out of date)
            changed.append(cid)

    def is_admin(self, g):
        for a in g.get("admins") or g.get("adminMembers") or []:
            v = a.get("uuid") or a.get("number") if isinstance(a, dict) else a
            if v and v in (self.account, self.self_id):
                return True
        return False

    def row(self, chat):
        """the I line of a chat"""
        flags = "".join(c for c in "PMRN" if c in chat["flags"]) or "-"
        label = chat["preview"]
        m = self.store.last(chat["id"])
        if chat["kind"] == "G" and m is not None and not m["out"] and m["name"]:
            label = "%s: %s" % (first_name(m["name"]), label)
        return ("I", "c%d" % chat["id"], chat["kind"], flags, str(chat["last_time"]), str(chat["unread"]),
                cut(chat["title"], 63), cut(label, 63), self.icon_token(chat) if self.icon_max else "-")

    # ------------------------------------------------------------ the chats' pictures (ICON)

    def icon_token(self, chat):
        """the picture's version for the row: what was fetched (a token of the picture's own bytes), else what
        signal-cli's profile data hints, else "u0": ask once"""
        ent = self.icons.get(chat["id"])
        if ent is not None:
            if ent["tok"]:
                return ent["tok"]
            if time.time() - ent["at"] < ICON_NONE_KEEP:
                return "-"
        return self.icon_hint.get(chat["id"], "u0") if self.icon_ok else "-"

    def avatar_of(self, chat):
        """(the avatar's bytes or None, whether None is signal-cli's answer: False when it did not answer at all).
        signal-cli's getAvatar [K, unverified here: the method's name and its parameters]; where it has none the
        answer is none, never an error"""
        if not self.icon_ok:
            return None, True
        if chat["kind"] == "G":
            tries = [{"groupId": chat["group_id"]}]
        else:
            tries = [{"profile": chat["key"]}, {"contact": chat["key"]}]
        for params in tries:
            try:
                res = self.rpc.call("getAvatar", self.acct(params), timeout=ICON_RPC_WAIT)
            except RpcError as e:
                if e.code == -32601:
                    self.icon_ok = False        # (this signal-cli has no getAvatar: no more asking)
                    return None, True
                if e.message.startswith("signal-cli "):         # (the connection's own words: it did not answer at all;
                    return None, False                          # signal-cli's own error, -1 for "no avatar", is an answer)
                continue
            try:
                data = base64.b64decode((res.get("data") if isinstance(res, dict) else res) or "")
            except (ValueError, TypeError):
                data = b""
            if data:
                return data, True
        return None, True

    def icon_for(self, chat, w, h, limit):
        """(version, WxH, JPEG, "") or ("-", "", None, why) for ICON; the caller holds icon_lock"""
        cid, now = chat["id"], time.time()
        ent = self.icons.get(cid)
        if ent is not None and not ent["tok"] and now - ent["at"] < ICON_NONE_KEEP:
            return self.icon_answer(None, "No picture")
        key = (w, h, limit)
        if ent is not None and ent["tok"] and key in ent["made"]:
            out, size = ent["made"][key]
            return self.icon_answer((ent["tok"], size, out, ""))
        raw = ent["raw"] if ent is not None and ent["tok"] else None
        if raw is None:
            raw, definite = self.avatar_of(chat)
            if raw is None:
                if definite:
                    self.icons[cid] = {"tok": None, "at": now, "raw": None, "made": {}}
                    self.icon_trim()
                return self.icon_answer(None, "No picture" if definite else "Signal did not answer")
        tok = hashlib.sha256(raw).hexdigest()[:12]
        if ent is None or ent["tok"] != tok:
            ent = self.icons[cid] = {"tok": tok, "at": now, "raw": raw, "made": {}}
        ent["raw"] = raw
        out, size = chatpics.make_jpeg(raw, w, h, limit, fresh=True)
        if out is None:
            return self.icon_answer(None, size)
        ent["made"][key] = (out, size)
        if len(ent["made"]) > 4:
            ent["made"].pop(next(iter(ent["made"])))
        self.icon_trim()
        return self.icon_answer((tok, size, out, ""))

    def icon_answer(self, got, why=""):
        """the counts the log keeps (never a name or a picture), and the answer as it is"""
        if got is None:
            self.icon_none += 1
            return "-", "", None, why
        self.icon_sent += 1
        return got

    def icon_trim(self):
        """the newest ICON_KEPT chats keep their state, the newest ICON_RAW_KEPT their raw avatar"""
        order = list(self.icons)
        for c in order[:-ICON_KEPT]:
            self.icons.pop(c, None)
        for c in order[:-ICON_RAW_KEPT]:
            if c in self.icons:
                self.icons[c]["raw"] = None

    def icon_recheck(self, now):
        """one picture handed out long ago, looked at again: when the contact changed it, the row says so"""
        if not self.icon_max or not self.icon_ok or self.state != "ready" or not self.icon_lock.acquire(False):
            return
        try:
            for cid, ent in list(self.icons.items()):
                if not ent["tok"] or now - ent["at"] < ICON_RECHECK:
                    continue
                chat = self.store.chat(cid)
                if chat is None:
                    self.icons.pop(cid, None)
                    return
                raw, definite = self.avatar_of(chat)
                if not definite:
                    return
                tok = hashlib.sha256(raw).hexdigest()[:12] if raw else None
                self.icons.pop(cid, None)
                self.icons[cid] = {"tok": tok, "at": now, "raw": raw if tok else None, "made": {}}
                if tok != ent["tok"]:
                    self.broadcast(*self.row(chat))
                return
        finally:
            self.icon_lock.release()

    def icon_log(self, now):
        """counts only, now and then: "icons: 12 sent, 3 none" """
        n = (self.icon_sent, self.icon_none)
        if n != self.icon_logged and now - self.icon_log_time >= 60:
            import aeragate
            aeragate.say("icons: %d sent, %d none" % n)
            self.icon_logged, self.icon_log_time = n, now

    def do_list(self, session, f):
        if len(f) < 2 or not f[0].isdigit() or not f[1].isdigit() or int(f[1]) < 1:
            session.send("X", "400", "LIST", "LIST <offset> <n>")
            return
        now = time.monotonic()
        if now - session.last_list < 2:
            session.send("X", "429", "LIST", "one LIST every 2 seconds")
            return
        session.last_list = now
        off, n = int(f[0]), min(int(f[1]), 50)
        rows = self.store.list_chats()[:LIST_MAX]
        page = rows[off:off + n]
        session.send("L", str(len(rows)), str(sum(1 for r in rows if r["unread"])))
        for r in page:
            session.send(*self.row(r))
        session.send("E", str(off), str(len(page)))

    # ------------------------------------------------------------ history

    def mline(self, chat, m, tag="-"):
        flags = ("o" if m["out"] else "") + ("r" if m["out"] and m["read"] else "") + ("e" if m["edited"] else "")
        if m["kind"] == "S":
            flags += "s"
        sender = "" if (m["out"] or chat["kind"] != "G") else cut(m["name"], 40)
        return ("M", "c%d" % chat["id"], str(m["id"]), str(m["ts"] // 1000), flags or "-", sender,
                str(m["reply"]) if m["reply"] else "-", "T" if m["kind"] == "S" else m["kind"], m["extra"] or "-",
                tag, cut(m["text"], 2000, True))

    def do_open(self, session, f, newer=False):
        verb = "NEXT" if newer else "OPEN"
        chat = self.chat_of(session, verb, f[0] if f else "")
        if chat is None:
            return
        if len(f) < 3 or not f[1].isdigit() or not f[2].isdigit() or int(f[2]) < 1:
            session.send("X", "400", verb, "%s <chat> <id> <n>" % verb)
            return
        n = min(int(f[2]), PAGE)
        if newer:
            rows = self.store.after(chat["id"], int(f[1]), n)
            direction = "W"
        else:
            rows = self.store.page(chat["id"], int(f[1]), n)
            direction = "O" if int(f[1]) else "N"
            session.open_chat = chat["id"]
        for m in rows:
            session.send(*self.mline(chat, m))
        session.send("G", "c%d" % chat["id"], direction, str(n), str(len(rows)))

    def chat_of(self, session, verb, text):
        cid = cid_of(text)
        chat = self.store.chat(cid) if cid is not None else None
        if chat is None:
            session.send("X", "404", verb, "no such chat")
        return chat

    def do_close(self, session, f):
        if f and cid_of(f[0]) == session.open_chat:
            session.open_chat = None

    # ------------------------------------------------------------ sending

    def do_send(self, session, f):
        if len(f) < 4 or not TAG.fullmatch(f[2]):
            session.send("X", "400", "SEND", "SEND <chat> <reply> <tag> <text>")
            return
        tag, text = f[2], f[3]
        ctx = "SEND:" + tag
        if not text:
            session.send("X", "400", ctx, "nothing to send")
            return
        if len(text.encode("utf-8")) > 2000:
            session.send("X", "413", ctx, "the text is too long")
            return
        self.send_out(session, f[0], f[1], tag, ctx, text, None, None)

    def send_out(self, session, chat_text, reply_text, tag, ctx, text, attachment, extra, kept=None):
        if self.state != "ready":
            session.send("X", "409" if self.state != "off" else "502", ctx,
                         "not signed in" if self.state != "off" else "signal-cli is not running")
            return
        chat = self.chat_of(session, ctx, chat_text)
        if chat is None:
            return
        if "R" in chat["flags"]:
            session.send("X", "403", ctx, "you can't write in this chat")
            return
        params = self.acct({"message": text})
        if chat["kind"] == "G":
            params["groupId"] = chat["group_id"]
        else:
            params["recipient"] = [chat["key"]]
        quoted = self.store.message(int(reply_text)) if reply_text.isdigit() and int(reply_text) else None
        if quoted is not None and quoted["chat"] == chat["id"]:
            params.update({"quoteTimestamp": quoted["ts"], "quoteAuthor": quoted["author"] if not quoted["out"]
                           else (self.self_id or ""), "quoteMessage": quoted["text"][:200]})
        if attachment:
            params["attachment"] = [attachment]
        try:
            res = self.rpc.call("send", params)
        except RpcError as e:
            if e.code == -2:
                session.send("X", "504", ctx, "signal-cli did not answer in time; the message may or may not have gone")
            elif e.code == -1:
                session.send("X", "502", ctx, "signal-cli is not running")
            else:
                session.send("X", "422", ctx, "Signal refused it")
            return
        ts = (res or {}).get("timestamp") if isinstance(res, dict) else None
        problem = self.send_problem(res)
        if problem:
            code, words, wait = problem
            session.send("X", code, ctx, words)
            if wait:
                self.broadcast("Z", str(wait), words)
            return
        if not isinstance(ts, int):
            ts = int(time.time() * 1000)
        mid, new = self.store.add(chat["id"], ts, self.self_id or "", "", True, text if not attachment else extra[1],
                                  "T" if not attachment else "P", "" if not attachment else extra[0], read=0,
                                  reply=quoted["id"] if quoted is not None else 0)
        m = self.store.message(mid)
        if kept is not None:
            self.pictures.keep("m%d" % mid, kept)
        chat = self.store.refresh_chat(chat["id"])
        session.send(*self.mline(chat, m, tag))
        self.broadcast(*self.row(chat))
        with self.lock:
            others = [s for s in self.sessions if s is not session and s.open_chat == chat["id"]]
        for s in others:
            s.send(*self.mline(chat, m))

    @staticmethod
    def send_problem(res):
        """(code, words, pause) when the send did not go to anyone, else None"""
        results = (res or {}).get("results") if isinstance(res, dict) else None
        if not results:
            return None
        types = [str(r.get("type", "")) for r in results if isinstance(r, dict)]
        if any(t == "SUCCESS" for t in types) or not types:
            return None
        t = types[0]
        if "RATE_LIMIT" in t:
            wait = next((r.get("retryAfterSeconds") for r in results if isinstance(r, dict)
                         and isinstance(r.get("retryAfterSeconds"), int)), None)
            return "429", "Signal asks for a pause", wait or 300
        if "UNREGISTERED" in t:
            return "422", "that contact can't be reached on Signal", 0
        if "NETWORK" in t:
            return "503", "Signal is not reachable from the Gateway", 0
        return "422", "Signal refused it", 0

    def do_read(self, session, f):
        if len(f) < 2 or not f[1].isdigit():
            session.send("X", "400", "READ", "READ <chat> <id>")
            return
        chat = self.chat_of(session, "READ", f[0])
        if chat is None:
            return
        pairs = self.store.mark_read(chat["id"], int(f[1]))
        by_author = {}
        for author, ts in pairs:
            by_author.setdefault(author, []).append(ts)
        for author, stamps in by_author.items():
            try:
                self.rpc.call("sendReceipt", self.acct({"recipient": [author], "targetTimestamp": stamps,
                                                       "type": "read"}))
            except RpcError:
                pass                              # (the mark is kept here; the phone's badge is the phone's)
        self.broadcast(*self.row(self.store.refresh_chat(chat["id"])))

    # ------------------------------------------------------------ what arrives

    def notify(self, method, params):
        """from the reader thread: queued, since handling an envelope may itself call signal-cli"""
        if method == "receive" and isinstance(params, dict) and \
                (isinstance(params.get("envelope"), dict) or isinstance(params.get("exception"), dict)):
            self.inbox.put(params)

    def work(self):
        while not self.stop:
            try:
                env = self.inbox.get(timeout=1)
            except queue.Empty:
                continue
            try:
                if isinstance(env.get("exception"), dict):
                    self.problem(env["exception"])
                if isinstance(env.get("envelope"), dict):
                    self.envelope(env["envelope"])
            except Exception:               # (one bad envelope never stops the rest)
                pass

    DOWN = ("IOException", "SocketException", "SocketTimeoutException", "ConnectException", "UnknownHostException",
            "SSLException", "ClosedChannelException", "WebSocketUnavailableException", "TimeoutException",
            "NoRouteToHostException", "ConnectionClosedException")

    def problem(self, exc):
        """signal-cli's own report that its receiving failed: the device was unlinked on the phone (an authorization
        failure; "expired" when the phone had been away for the 30 days), or Signal can't be reached"""
        kind = str(exc.get("type") or "")
        if "AuthorizationFailed" in kind or "Unauthorized" in kind:
            days = (time.time() - self.phone_seen) / 86400 if self.phone_seen else 0
            self.store.put("unlinked", "1")
            self.broadcast("A", "OUT", "expired" if days >= 30 else "unlinked")
            self.set_state("unlinked")
        elif kind.endswith(self.DOWN) and not self.degraded:
            self.degraded = True
            self.broadcast("H", "degraded", "0", "Signal is not reachable from the Gateway")

    def envelope(self, env):
        if self.degraded:
            self.degraded = False
            self.broadcast("H", "ok", "0", "Signal is reachable again")
        if env.get("sourceDevice") == 1:
            self.phone_seen = time.time()
            self.store.put("phone_seen", str(self.phone_seen))
            if self.warned:
                self.warned = 0
                self.broadcast("H", "offline", "0", "Phone seen again")
        source = env.get("sourceUuid") or env.get("sourceNumber") or env.get("source") or ""
        name = env.get("sourceName") or ""
        ts = env.get("timestamp") or int(time.time() * 1000)
        if isinstance(env.get("dataMessage"), dict):
            self.data_message(env["dataMessage"], source, name, ts, False, None)
        elif isinstance(env.get("editMessage"), dict):
            e = env["editMessage"]
            self.edit_message(e.get("targetSentTimestamp"), e.get("dataMessage") or {}, source, False, None)
        elif isinstance(env.get("syncMessage"), dict):
            self.sync_message(env["syncMessage"], source)
        elif isinstance(env.get("receiptMessage"), dict):
            self.receipt(env["receiptMessage"], source)

    def chat_for(self, data, other, name):
        """the chat a data message belongs to: its group, or the other person (a one-to-one chat)"""
        g = (data.get("groupInfo") or {}).get("groupId") if isinstance(data.get("groupInfo"), dict) else None
        if g:
            return self.store.ensure_chat(g, "G", "", g)
        if not other:
            return None
        row = self.store.ensure_chat(other, "U", name or "")
        if not row["title"]:
            row = self.store.ensure_chat(other, "U", name or "Unknown")
        return row

    def data_message(self, data, source, name, ts, out, other):
        chat = self.chat_for(data, other if out else source, name if not out else "")
        if chat is None:
            return
        if isinstance(data.get("remoteDelete"), dict):
            self.delete_remote(chat, source if not out else (self.self_id or ""), data["remoteDelete"].get("timestamp"))
            return
        text = data.get("message") or ""
        atts = [a for a in data.get("attachments") or [] if isinstance(a, dict)]
        reply = 0
        q = data.get("quote")
        if isinstance(q, dict) and q.get("id") is not None:
            qa = q.get("authorUuid") or q.get("author") or ""
            hit = self.store.find(chat["id"], qa, q.get("id")) or self.store.find(chat["id"], self.self_id or "", q.get("id"))
            reply = hit["id"] if hit else 0
        expires = ts + data["expiresInSeconds"] * 1000 if data.get("expiresInSeconds") else 0
        author = (self.self_id or "") if out else source
        who = "" if out else name
        added = []
        if not atts:
            if not text:
                kind = "X" if data.get("sticker") else None
                if kind is None:
                    return                      # (a reaction, a typing mark: nothing to show)
                text, extra = "", "Sticker"
                mid, new = self.store.add(chat["id"], ts, author, who, out, "", "X", extra, "", reply, expires, 0)
            else:
                mid, new = self.store.add(chat["id"], ts, author, who, out, text, "T", "", "", reply, expires, 0)
            added.append((mid, new))
        for i, a in enumerate(atts):
            kind, extra, body = self.attachment_row(a)
            if body is not None:
                text, kind, extra = body, "T", ""      # (a long message sent as a text attachment)
                caption = ""
            else:
                caption = text if i == 0 else ""
            mid, new = self.store.add(chat["id"], ts, author, who, out, caption if kind != "T" else text, kind, extra,
                                      str(a.get("id") or i), reply, expires, 0)
            added.append((mid, new))
        chat = self.store.refresh_chat(chat["id"])
        any_new = False
        for mid, new in added:
            if new:
                any_new = True
                self.broadcast(*self.mline(chat, self.store.message(mid)), only_open=chat["id"])
        if any_new:
            self.broadcast(*self.row(chat))

    def attachment_row(self, a):
        """(kind, extra, body): P with its size, or X with the words; body is text of a long message"""
        ct = a.get("contentType") or ""
        if ct == "text/x-signal-plain":
            try:
                res = self.rpc.call("getAttachment", self.acct({"id": a.get("id")}))
                return "T", "", base64.b64decode((res or {}).get("data", "")).decode("utf-8", "replace")
            except (RpcError, ValueError):
                return "X", "Long message", None
        if ct in PICTURES:
            w, h = a.get("width"), a.get("height")
            return "P", ("%dx%d" % (w, h)) if w and h else "-", None
        if ct.startswith("audio/"):
            return "X", "Voice message", None
        if ct.startswith("video/"):
            return "X", "Video", None
        size = a.get("size") or 0
        nm = a.get("filename") or "file"
        kb = "%d KB" % max(1, size // 1024) if size else ""
        return "X", cut("File: %s%s" % (nm, " (%s)" % kb if kb else ""), 40), None

    def edit_message(self, target, data, source, out, other):
        chat = self.chat_for(data, other if out else source, "")
        if chat is None or target is None:
            return
        m = self.store.find(chat["id"], (self.self_id or "") if out else source, target)
        if m is None:
            return
        self.store.edit(m["id"], data.get("message") or "")
        chat = self.store.refresh_chat(chat["id"])
        self.broadcast(*self.mline(chat, self.store.message(m["id"])), only_open=chat["id"])
        self.broadcast(*self.row(chat))

    def delete_remote(self, chat, author, ts):
        m = self.store.find(chat["id"], author, ts) if ts else None
        if m is None:
            return
        self.drop_message(chat, m)

    def drop_message(self, chat, m):
        self.store.delete(m["id"])
        chat = self.store.refresh_chat(chat["id"])
        self.broadcast("D", "c%d" % chat["id"], str(m["id"]), only_open=chat["id"])
        self.broadcast(*self.row(chat))

    def sync_message(self, sync, source):
        sent = sync.get("sentMessage")
        if isinstance(sent, dict):
            other = sent.get("destinationUuid") or sent.get("destinationNumber") or sent.get("destination") or ""
            if isinstance(sent.get("editMessage"), dict):
                e = sent["editMessage"]
                self.edit_message(e.get("targetSentTimestamp"), e.get("dataMessage") or {}, source, True, other)
            else:
                self.data_message(sent, source, "", sent.get("timestamp") or int(time.time() * 1000), True, other)
        for r in sync.get("readMessages") or []:
            if not isinstance(r, dict):
                continue
            who = r.get("senderUuid") or r.get("sender") or ""
            row = self.store.chat_by_key(who)
            if row is not None:
                self.store.mark_read_ts(row["id"], who, r.get("timestamp"))
                self.broadcast(*self.row(self.store.refresh_chat(row["id"])))
        if "contacts" in sync or "groups" in sync or sync.get("type") in ("CONTACTS", "GROUPS"):
            try:
                self.sync_chats()
            except RpcError:
                pass

    def receipt(self, rc, source):
        if not rc.get("isRead"):
            return
        for ts in rc.get("timestamps") or []:
            for m in self.store.find_out(ts):
                if self.store.mark_out_read(m["id"]):
                    self.broadcast("R", "c%d" % m["chat"], str(m["id"]), only_open=m["chat"])

    # ------------------------------------------------------------ time

    def sweep(self, now):
        self.icon_recheck(now)
        self.icon_log(now)
        for m in self.store.expired(now):
            chat = self.store.chat(m["chat"])
            if chat is not None:
                self.drop_message(chat, m)
        if self.phone_seen and self.state == "ready":
            days = int((now - self.phone_seen) // 86400)
            due = [d for d in OFFLINE_DAYS if d <= days and d > self.warned]
            if due:
                self.warned = due[-1]
                self.broadcast("H", "offline", str(days),
                               "Phone not seen for %d days: open Signal on it, or this device is dropped at 30" % days)

    # ------------------------------------------------------------ the verbs

    def handle(self, session, verb, f):
        if verb == "LINK":
            if f and f[0] not in ("qr", ""):
                session.send("X", "426", "LINK", "only the QR way")
            else:
                self.link(session)
            return True
        if verb == "SIGNOUT":
            self.signout(session)
            return True
        if verb == "STOP":
            session.pic_queue = 0
            return True
        table = {"LIST": self.do_list, "OPEN": self.do_open, "NEXT": lambda s, x: self.do_open(s, x, True),
                 "CLOSE": self.do_close, "SEND": self.do_send, "READ": self.do_read,
                 "PAL": self.pictures.pal, "PIC": self.pictures.pic, "PUT": self.pictures.put}
        if self.icon_max:
            table["ICON"] = self.pictures.icon
        if verb not in table:
            return False
        if self.state != "ready":
            session.send("X", "502" if self.state == "off" else "409", verb,
                         "signal-cli is not running" if self.state == "off" else "not signed in")
            if verb == "PUT" and len(f) > 5 and f[5].isdigit():
                session.skip_block = int(f[5])
            return True
        table[verb](session, f)
        return True


QR_SECONDS = 60
