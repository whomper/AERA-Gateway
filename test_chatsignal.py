# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 AERA | Erez Yaary
"""chatsignal and chatpics (24 Dec 2026): EChat's Signal network behind chatgate, against a stand-in signal-cli
(fakesignal.py) and a real socket; no Signal account, number or traffic."""

import io
import os
import secrets
import shutil
import socket
import tempfile
import threading
import time
import unittest

import chatgate as cg
import chatpics
import chatsignal
from fakesignal import FakeSignal
from test_chatgate import Wire


def jpeg(w=800, h=600, color=(200, 30, 30), progressive=False):
    from PIL import Image
    out = io.BytesIO()
    Image.new("RGB", (w, h), color).save(out, "JPEG", quality=90, progressive=progressive)
    return out.getvalue()


def png(w=40, h=30):
    from PIL import Image
    out = io.BytesIO()
    Image.new("RGB", (w, h), (10, 120, 10)).save(out, "PNG")
    return out.getvalue()


class Base(unittest.TestCase):
    linked = True

    def setUp(self):
        self.dir = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, self.dir, True)
        self.saved = (cg.Config.state, cg.Config.allow, cg.HELLO_WAIT, cg.IDLE,
                      chatsignal.SignalNetwork.socket_path, chatsignal.SignalNetwork.retry)
        self.addCleanup(self.restore)
        cg.Config.state, cg.Config.allow = self.dir, []
        self.secret = cg.normal(cg.make_secret())
        with open(os.path.join(self.dir, "secret"), "w") as f:
            f.write(self.secret + "\n")
        self.sock = os.path.join(self.dir, "socket")
        chatsignal.SignalNetwork.socket_path = self.sock
        chatsignal.SignalNetwork.retry = 0.2
        self.fake = FakeSignal(self.sock, linked=self.linked)
        self.addCleanup(self.fake.stop)
        self.gate = cg.Gate()
        self.srv = socket.socket()
        self.srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.srv.bind(("127.0.0.1", 0))
        self.srv.listen(8)
        self.port = self.srv.getsockname()[1]
        self.addCleanup(self.srv.close)
        threading.Thread(target=self.accept, daemon=True).start()

    def restore(self):
        for net in self.gate.nets.values():
            net.shutdown()
        cg.Config.state, cg.Config.allow, cg.HELLO_WAIT, cg.IDLE = self.saved[:4]
        chatsignal.SignalNetwork.socket_path, chatsignal.SignalNetwork.retry = self.saved[4:]

    def accept(self):
        while True:
            try:
                conn, addr = self.srv.accept()
            except OSError:
                return
            threading.Thread(target=self.gate.connection, args=(conn, addr), daemon=True).start()

    def connect(self, caps=None):
        """a paired connection, past OK: (the wire, the lines opening gave)"""
        w = Wire(self.port)
        self.addCleanup(w.close)
        cn = secrets.token_hex(16)
        w.send("HELLO", "1", "signal", "0.9", cn, *([caps] if caps else []))
        c = w.line()
        self.assertEqual(c[0], "C", c)
        self.assertEqual(c[4], cg.proof(self.secret, "gw1", "signal", cn, c[3]))
        w.send("AUTH", cg.proof(self.secret, "at1", "signal", c[3], cn))
        ok = w.line()
        self.assertEqual(ok[0], "OK", ok)
        return w, [w.line()]

    def until(self, w, first, n=20):
        """lines up to and including the first one that starts with the fields of first"""
        got = []
        for _ in range(n):
            line = w.line()
            got.append(line)
            if line is None or line == "timeout" or line[:len(first)] == first:
                break
        return got

    def chat_id(self, w, title):
        w.send("LIST", "0", "50")
        for line in self.until(w, ["E"]):
            if line[0] == "I" and line[6] == title:
                return line[1]
        self.fail("no chat " + title)

    def wait(self, cond, secs=5):
        end = time.time() + secs
        while time.time() < end:
            if cond():
                return True
            time.sleep(0.05)
        return False


def env(source, text, ts, name="Ann Example", **more):
    d = {"message": text, "timestamp": ts}
    d.update(more)
    return {"sourceUuid": source, "sourceNumber": "+15550100001", "sourceName": name, "sourceDevice": 1,
            "timestamp": ts, "dataMessage": d}


class LinkTest(Base):
    linked = False

    def test_link_by_qr_to_ready_and_the_chats(self):
        w, first = self.connect()
        self.assertEqual(first, [["A", "UNLINKED"]])
        w.send("LINK")
        got = w.line()
        self.assertEqual(got[:3], ["A", "WAIT", "Linking..."]) if got[1] == "WAIT" else None
        qr = got if got[1] == "QR" else w.line()
        self.assertEqual(qr[:3], ["A", "QR", "60"])
        self.assertTrue(qr[3].startswith("sgnl://linkdevice?"))
        self.assertLessEqual(len(qr[3].encode()), 150)
        w.send("LINK")                                    # (while it runs: refused)
        self.assertEqual(w.line()[:3], ["X", "409", "LINK"])
        again = w.line(timeout=4)                          # the first QR ran out unscanned: a fresh one
        self.assertEqual(again[:2], ["A", "QR"])
        self.assertNotEqual(again[3], qr[3])
        self.fake.scan.set()
        rest = self.until(w, ["A", "READY"])
        self.assertEqual(rest[-1], ["A", "READY"], rest)
        self.assertEqual(self.fake.called("finishLink")[0]["deviceName"], "EChat")
        self.assertEqual(self.chat_id(w, "Ann Example")[0], "c")

    def test_ten_codes_without_a_scan_end_in_linkfail(self):
        chatsignal.LINK_TRIES = 2
        self.addCleanup(setattr, chatsignal, "LINK_TRIES", 10)
        self.fake.scan_wait = 0.1
        old = chatsignal.QR_SECONDS
        chatsignal.QR_SECONDS = 0
        self.addCleanup(setattr, chatsignal, "QR_SECONDS", old)
        w, _ = self.connect()
        w.send("LINK")
        got = self.until(w, ["A", "UNLINKED"], 12)
        self.assertIn(["A", "LINKFAIL", "timeout"], got)
        self.assertEqual(got[-1], ["A", "UNLINKED"])

    def test_not_signed_in_is_409(self):
        w, _ = self.connect()
        w.send("LIST", "0", "10")
        self.assertEqual(w.line(), ["X", "409", "LIST", "not signed in"])


class ChatTest(Base):
    def setUp(self):
        super().setUp()
        self.w, self.first = self.connect()
        self.assertEqual(self.first[0], ["A", "READY"])
        self.assertEqual(self.w.line(), ["S", "Online"])

    def test_list(self):
        w = self.w
        w.send("LIST", "0", "50")
        got = self.until(w, ["E"])
        self.assertEqual(got[0][:2], ["L", "4"])                    # (the blocked contact is not listed)
        rows = {r[6]: r for r in got if r[0] == "I"}
        self.assertEqual(set(rows), {"Ann Example", "Ben Example", "Family Example", "Note to Self"})
        self.assertEqual(rows["Note to Self"][3], "N")
        self.assertEqual(rows["Family Example"][2], "G")
        self.assertEqual(rows["Ann Example"][2], "U")
        for r in rows.values():
            self.assertRegex(r[1], r"^c[0-9]+$")
            self.assertNotIn("Example-", r[1])                      # (nothing of Signal's in an id)
        self.assertEqual(got[-1], ["E", "0", str(len(rows))])

    def test_a_second_list_within_two_seconds_is_429(self):
        self.w.send("LIST", "0", "50")
        self.until(self.w, ["E"])
        self.w.send("LIST", "0", "50")
        self.assertEqual(self.w.line()[:3], ["X", "429", "LIST"])

    def test_incoming_message_history_and_pages(self):
        w, f = self.w, self.fake
        ann = self.chat_id(w, "Ann Example")
        w.send("OPEN", ann, "0", "30")
        self.assertEqual(w.line(), ["G", ann, "N", "30", "0"])
        base = int(time.time() * 1000)
        for i in range(3):
            f.push(env(f.ANN, "hello %d" % i, base + i))
        got = [w.line() for _ in range(6)]                           # per message: its M and the changed row
        ms = [g for g in got if g[0] == "M"]
        self.assertEqual([m[10] for m in ms], ["hello 0", "hello 1", "hello 2"])
        m = ms[0]
        self.assertEqual(m[1], ann)
        self.assertEqual(m[4:10], ["-", "", "-", "T", "-", "-"])      # flags, sender (one-to-one: none), reply, kind, extra, tag
        self.assertTrue(m[2].isdigit() and m[3].isdigit())
        ids = [int(x[2]) for x in ms]
        self.assertEqual(ids, sorted(ids))
        rows = [g for g in got if g[0] == "I"]
        self.assertEqual(rows[-1][5], "3")                            # unread
        w.send("OPEN", ann, str(ids[2]), "30")
        page = self.until(w, ["G"])
        self.assertEqual([p[10] for p in page if p[0] == "M"], ["hello 0", "hello 1"])
        self.assertEqual(page[-1], ["G", ann, "O", "30", "2"])
        w.send("NEXT", ann, str(ids[0]), "30")
        page = self.until(w, ["G"])
        self.assertEqual([p[10] for p in page if p[0] == "M"], ["hello 1", "hello 2"])
        self.assertEqual(page[-1][2], "W")

    def test_a_message_for_a_chat_not_open_is_only_a_row(self):
        w, f = self.w, self.fake
        self.chat_id(w, "Ann Example")
        f.push(env(f.ANN, "while you looked elsewhere", int(time.time() * 1000)))
        row = w.line()
        self.assertEqual(row[0], "I")
        self.assertEqual((row[5], row[7]), ("1", "while you looked elsewhere"))

    def test_group_messages_carry_the_sender(self):
        w, f = self.w, self.fake
        fam = self.chat_id(w, "Family Example")
        w.send("OPEN", fam, "0", "30")
        w.line()
        ts = int(time.time() * 1000)
        f.push(env(f.BEN, "dinner at 8?", ts, name="Ben Example", groupInfo={"groupId": f.GROUP}))
        m = w.line()
        self.assertEqual((m[0], m[1], m[5], m[10]), ("M", fam, "Ben Example", "dinner at 8?"))
        row = w.line()
        self.assertEqual(row[7], "Ben: dinner at 8?")

    def test_send_answers_with_its_tag_and_a_quote(self):
        w, f = self.w, self.fake
        ann = self.chat_id(w, "Ann Example")
        w.send("OPEN", ann, "0", "30")
        w.line()
        f.push(env(f.ANN, "are you there?", 1700000000000))
        theirs = w.line()
        w.line()
        w.send("SEND", ann, theirs[2], "t1", "yes, here\nand\ttabs")
        m = w.line()
        self.assertEqual(m[0:2], ["M", ann])
        self.assertEqual((m[4], m[6], m[7], m[9], m[10]), ("o", theirs[2], "T", "t1", "yes, here\nand\ttabs"))
        sent = f.called("send")[0]
        self.assertEqual(sent["message"], "yes, here\nand\ttabs")
        self.assertEqual(sent["recipient"], [f.ANN])
        self.assertEqual((sent["quoteTimestamp"], sent["quoteAuthor"], sent["quoteMessage"]),
                         (1700000000000, f.ANN, "are you there?"))
        self.assertEqual(w.line()[0], "I")

    def test_send_errors(self):
        w, f = self.w, self.fake
        ann = self.chat_id(w, "Ann Example")
        w.send("SEND", ann, "0", "t1", "")
        self.assertEqual(w.line()[:3], ["X", "400", "SEND:t1"])
        w.send("SEND", ann, "0", "t2", "x" * 2001)
        self.assertEqual(w.line()[:3], ["X", "413", "SEND:t2"])
        w.send("SEND", "c99999", "0", "t3", "hi")
        self.assertEqual(w.line()[:3], ["X", "404", "SEND:t3"])
        w.send("SEND", ann, "0", "bad tag!", "hi")
        self.assertEqual(w.line()[:2], ["X", "400"])
        f.send_result = {"timestamp": 5, "results": [{"type": "UNREGISTERED_FAILURE"}]}
        w.send("SEND", ann, "0", "t4", "hi")
        self.assertEqual(w.line()[:3], ["X", "422", "SEND:t4"])
        f.send_result = {"timestamp": 5, "results": [{"type": "RATE_LIMIT_FAILURE", "retryAfterSeconds": 42}]}
        w.send("SEND", ann, "0", "t5", "hi")
        self.assertEqual(w.line()[:3], ["X", "429", "SEND:t5"])
        self.assertEqual(w.line()[:2], ["Z", "42"])
        f.send_result = {"timestamp": 5, "results": [{"type": "NETWORK_FAILURE"}]}
        w.send("SEND", ann, "0", "t6", "hi")
        self.assertEqual(w.line()[:3], ["X", "503", "SEND:t6"])

    def test_a_group_the_account_may_not_write_in(self):
        self.fake.groups[0]["permissionSendMessage"] = "ONLY_ADMINS"
        self.fake.push({"sourceUuid": self.fake.ME_ID, "sourceDevice": 1, "timestamp": 5, "syncMessage": {"groups": {}}})
        net = self.gate.nets["signal"]
        self.assertTrue(self.wait(lambda: "R" in (net.store.chat_by_key(self.fake.GROUP)["flags"])))
        w = self.w
        fam = self.chat_id(w, "Family Example")
        w.send("SEND", fam, "0", "t1", "hi")
        self.assertEqual(w.line()[:3], ["X", "403", "SEND:t1"])

    def test_read_marks_send_receipts_and_lower_unread(self):
        w, f = self.w, self.fake
        ann = self.chat_id(w, "Ann Example")
        w.send("OPEN", ann, "0", "30")
        w.line()
        f.push(env(f.ANN, "one", 1700000000001))
        f.push(env(f.ANN, "two", 1700000000002))
        got = [w.line() for _ in range(4)]
        last = [g for g in got if g[0] == "M"][-1][2]
        w.send("OPEN", ann, "0", "30")                            # (OPEN marks nothing read)
        self.until(w, ["G"])
        self.assertEqual(f.called("sendReceipt"), [])
        w.send("READ", ann, last)
        row = w.line()
        self.assertEqual((row[0], row[5]), ("I", "0"))
        r = f.called("sendReceipt")[0]
        self.assertEqual((r["recipient"], r["targetTimestamp"], r["type"]), ([f.ANN], [1700000000001, 1700000000002], "read"))

    def test_receipts_deletes_and_edits_arrive_as_events(self):
        w, f = self.w, self.fake
        ann = self.chat_id(w, "Ann Example")
        w.send("OPEN", ann, "0", "30")
        w.line()
        w.send("SEND", ann, "0", "t1", "mine")
        mine = w.line()
        w.line()
        sent_ts = f.called("send")[0] and None
        stamp = [m for m in self.gate.nets["signal"].store.find_out(self.gate.nets["signal"].store.message(int(mine[2]))["ts"])][0]["ts"]
        f.push({"sourceUuid": f.ANN, "sourceDevice": 1, "timestamp": 9, "receiptMessage": {"isRead": True, "timestamps": [stamp]}})
        self.assertEqual(w.line(), ["R", ann, mine[2]])
        f.push(env(f.ANN, "oops", 1700000000100))
        theirs = w.line()
        w.line()
        f.push({"sourceUuid": f.ANN, "sourceDevice": 1, "timestamp": 1700000000200,
                "editMessage": {"targetSentTimestamp": 1700000000100, "dataMessage": {"message": "fixed", "timestamp": 1700000000200}}})
        edited = w.line()
        self.assertEqual((edited[2], edited[4], edited[10]), (theirs[2], "e", "fixed"))
        w.line()
        f.push({"sourceUuid": f.ANN, "sourceDevice": 1, "timestamp": 1700000000300,
                "dataMessage": {"timestamp": 1700000000300, "remoteDelete": {"timestamp": 1700000000100}}})
        self.assertEqual(w.line(), ["D", ann, theirs[2]])
        self.assertIsNone(sent_ts)

    def test_what_the_phone_sent_is_outgoing(self):
        w, f = self.w, self.fake
        ann = self.chat_id(w, "Ann Example")
        w.send("OPEN", ann, "0", "30")
        w.line()
        f.push({"sourceUuid": f.ME_ID, "sourceDevice": 1, "timestamp": 1700000000400,
                "syncMessage": {"sentMessage": {"destinationUuid": f.ANN, "timestamp": 1700000000400,
                                                "message": "sent from my phone"}}})
        m = w.line()
        self.assertEqual((m[0], m[1], m[4], m[10]), ("M", ann, "o", "sent from my phone"))

    def test_attachments_are_one_row_each(self):
        w, f = self.w, self.fake
        ann = self.chat_id(w, "Ann Example")
        w.send("OPEN", ann, "0", "30")
        w.line()
        f.push(env(f.ANN, "look", 1700000000500, attachments=[
            {"contentType": "image/jpeg", "id": "a1", "width": 640, "height": 480},
            {"contentType": "image/png", "id": "a2", "width": 10, "height": 20},
            {"contentType": "audio/aac", "id": "a3"},
            {"contentType": "application/pdf", "id": "a4", "filename": "notes.pdf", "size": 12288}]))
        rows = [w.line() for _ in range(4)]
        self.assertEqual([(r[7], r[8], r[10]) for r in rows], [
            ("P", "640x480", "look"), ("P", "10x20", ""), ("X", "Voice message", ""), ("X", "File: notes.pdf (12 KB)", "")])
        ids = [int(r[2]) for r in rows]
        self.assertEqual(ids, list(range(ids[0], ids[0] + 4)))        # consecutive

    def test_long_text_is_cut_with_dots_and_an_unknown_verb_is_405_once(self):
        w, f = self.w, self.fake
        ann = self.chat_id(w, "Ann Example")
        w.send("OPEN", ann, "0", "30")
        w.line()
        f.push(env(f.ANN, "é" * 1500, 1700000000600))
        m = w.line()
        w.line()
        self.assertTrue(m[10].endswith("..."))
        self.assertLessEqual(len(m[10].encode()), 2000)
        m[10].encode().decode("utf-8")
        w.send("FROB")
        self.assertEqual(w.line()[:3], ["X", "405", "FROB"])

    def test_signout_wipes_and_says_unlinked(self):
        w = self.w
        self.chat_id(w, "Ann Example")
        w.send("SIGNOUT")
        got = [w.line() for _ in range(3)]
        self.assertEqual(got[0], ["A", "OUT", "signout"])
        self.assertEqual(got.count(["A", "UNLINKED"]), 1)             # (once)
        self.assertEqual(w.line(timeout=0.5), "timeout")
        self.assertEqual(len(self.fake.called("deleteLocalAccountData")), 1)
        self.assertEqual(self.gate.nets["signal"].store.list_chats(), [])

    def test_removed_on_the_phone_is_out_unlinked_and_stays_so(self):
        """signal-cli's authorization failure in its receiving: A OUT unlinked, then A UNLINKED; a restart of
        signal-cli lists the account still, but it is not ours any more"""
        w, f = self.w, self.fake
        f.exception("AuthorizationFailedException", "Authorization failed!")
        self.assertEqual(w.line(), ["A", "OUT", "unlinked"])
        self.assertEqual(w.line(), ["A", "UNLINKED"])
        self.assertEqual(w.line(timeout=0.5), "timeout")
        w.send("LIST", "0", "10")
        self.assertEqual(w.line()[:3], ["X", "409", "LIST"])
        w2, first = self.connect()                                    # (a new connection hears the same)
        self.assertEqual(first, [["A", "UNLINKED"]])

    def test_away_for_thirty_days_is_out_expired(self):
        net = self.gate.nets["signal"]
        net.phone_seen = time.time() - 31 * 86400
        self.fake.exception("AuthorizationFailedException")
        self.assertEqual(self.w.line(), ["A", "OUT", "expired"])
        self.assertEqual(self.w.line(), ["A", "UNLINKED"])

    def test_signal_unreachable_is_h_degraded_then_h_ok(self):
        w, f = self.w, self.fake
        f.exception("UnknownHostException", "chat.signal.org")
        self.assertEqual(w.line(), ["H", "degraded", "0", "Signal is not reachable from the Gateway"])
        f.exception("SocketTimeoutException")                          # (told once while it lasts)
        self.assertEqual(w.line(timeout=0.5), "timeout")
        f.push(env(f.ANN, "back", int(time.time() * 1000)))
        self.assertEqual(w.line(), ["H", "ok", "0", "Signal is reachable again"])
        self.assertEqual(w.line()[0], "I")

    def test_signal_cli_going_away_is_502(self):
        self.fake.stop()
        self.assertEqual(self.w.line()[:3], ["X", "502", "-"])

    def test_the_phone_offline_warns(self):
        net = self.gate.nets["signal"]
        net.phone_seen = time.time() - 8 * 86400
        net.sweep(time.time())
        got = self.w.line()
        self.assertEqual(got[:3], ["H", "offline", "8"])
        net.sweep(time.time())                                       # (not again for the same step)
        self.assertEqual(self.w.line(timeout=0.3), "timeout")
        self.fake.push({"sourceUuid": self.fake.ANN, "sourceDevice": 1, "timestamp": 5, "typingMessage": {}})
        self.assertEqual(self.w.line(), ["H", "offline", "0", "Phone seen again"])


class PictureTest(Base):
    def setUp(self):
        super().setUp()
        self.fake.picture = jpeg(1600, 1200)

    def photo(self, caps=None):
        w, _ = self.connect(caps)
        w.line()
        ann = self.chat_id(w, "Ann Example")
        w.send("OPEN", ann, "0", "30")
        w.line()
        self.fake.push(env(self.fake.ANN, "pic", 1700000000700,
                           attachments=[{"contentType": "image/jpeg", "id": "a1", "width": 1600, "height": 1200}]))
        m = w.line()
        w.line()
        return w, ann, m

    def block(self, w, line):
        """P's block read off the wire"""
        n = int(line[5])
        while len(w.buf) < n + 1:
            w.buf += w.s.recv(65536)
        data, w.buf = w.buf[:n], w.buf[n + 1:]
        return data

    def test_jpeg_fits_the_asked_size_and_bytes_and_is_baseline(self):
        from PIL import Image
        w, ann, m = self.photo("picture=jpeg;maxpic=640x400")
        w.send("PIC", ann, m[2], "0", "320x240", "32768")
        while True:
            p = w.line()
            if p[0] == "P":
                break
        self.assertEqual(p[:3], ["P", ann, m[2]])
        data = self.block(w, p)
        self.assertEqual(len(data), int(p[5]))
        self.assertLessEqual(len(data), 32768)
        im = Image.open(io.BytesIO(data))
        self.assertEqual(im.format, "JPEG")
        self.assertFalse(im.info.get("progressive"))
        self.assertLessEqual(im.size[0], 320)
        self.assertLessEqual(im.size[1], 240)
        self.assertEqual(p[3], "%dx%d" % im.size)
        w.send("PIC", ann, m[2], "1", "1024x768", "196608")           # (never beyond what HELLO's maxpic said)
        while True:
            p = w.line()
            if p[0] == "P":
                break
        self.assertLessEqual(Image.open(io.BytesIO(self.block(w, p))).size[0], 640)

    def test_a_picture_that_is_gone_is_p_with_a_reason_and_no_block(self):
        self.fake.picture = b""
        w, ann, m = self.photo()
        w.send("PIC", ann, m[2], "0", "320x240", "32768")
        while True:
            p = w.line()
            if p[0] == "P":
                break
        self.assertEqual(p[3:6], ["0x0", "The picture is no longer on the Gateway", "0"])
        w.send("PING")
        self.assertEqual(w.line(), ["p"])

    def test_pic_of_something_that_is_no_picture_is_404(self):
        w, ann, m = self.photo()
        w.send("PIC", ann, "999999", "0", "320x240", "32768")
        self.assertEqual(w.line()[:3], ["X", "404", "PIC"])

    def test_pens_need_the_palette_then_aerapens(self):
        w, ann, m = self.photo("picture=pens;colors=2;maxpic=640x400")
        w.send("PAL", "2", "000000ffffff")
        crc = chatpics.palette_crc(bytes.fromhex("000000ffffff"))
        self.assertEqual(w.line(), ["K", crc])
        w.send("PIC", ann, m[2], "0", "240x180", "16384", "pens=2;pal=00000000")
        while True:
            k = w.line()
            if k[0] == "K":
                break
        self.assertEqual(k, ["K", "need", ann, m[2]])
        w.send("PIC", ann, m[2], "0", "240x180", "16384", "pens=2;pal=" + crc)
        while True:
            p = w.line()
            if p[0] == "P":
                break
        self.assertEqual(p[3], "0x0")                                 # (no aerapens socket in this test)
        self.assertIn("pictures for this screen are not available", p[4])    # (EChat matches this phrase)
        self.assertLessEqual(len(p[4].encode()), 60)                     # (a reason is at most 60 bytes)
        self.assertIn("install web", p[4])

    def test_pens_through_a_stand_in_aerapens(self):
        """aerapens' answer as the socket gives it: the header, then EWPN pens, checked before they go on"""
        sock = os.path.join(self.dir, "pens.sock")
        pens = b"EWPN" + bytes([1, 1, 0, 1]) + (8).to_bytes(2, "big") + (2).to_bytes(2, "big") + \
            (8).to_bytes(2, "big") + (2).to_bytes(2, "big") + b"\0" * 4 + b"\xaa\x55"
        self.assertEqual(len(pens), 22)
        srv = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        srv.bind(sock)
        srv.listen(2)
        self.addCleanup(srv.close)
        seen = []

        def serve():
            while True:
                try:
                    c, _ = srv.accept()
                except OSError:
                    return
                data = b""
                while True:
                    b = c.recv(65536)
                    if not b:
                        break
                    data += b
                seen.append(data)
                c.sendall(b"aerapens COMMON BUILD\n" + pens)
                c.close()
        threading.Thread(target=serve, daemon=True).start()
        w, ann, m = self.photo("picture=pens;colors=2")
        self.gate.nets["signal"].pictures.pens_socket = sock
        w.send("PAL", "2", "000000ffffff")
        crc = w.line()[1]
        w.send("PIC", ann, m[2], "0", "8x2", "100", "pens=2;pal=" + crc)
        while True:
            p = w.line()
            if p[0] == "P":
                break
        self.assertEqual(p[3], "8x2")
        self.assertEqual(self.block(w, p), pens)
        self.assertEqual(seen[0][:8], b"AEPQ\1t\x01\x00")
        self.assertIn(bytes.fromhex("000000ffffff"), seen[0])

    def pens_server(self):
        """a stand-in aerapens: EWPN pens as big as the request says (its w x h), a byte a pen"""
        sock = os.path.join(self.dir, "pens2.sock")
        srv = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        srv.bind(sock)
        srv.listen(4)
        self.addCleanup(srv.close)
        self.requests = []

        def serve():
            while True:
                try:
                    c, _ = srv.accept()
                except OSError:
                    return
                data = b""
                while True:
                    b = c.recv(65536)
                    if not b:
                        break
                    data += b
                n, w, h = data[6] + 1, int.from_bytes(data[8:10], "big"), int.from_bytes(data[10:12], "big")
                self.requests.append((n, w, h))
                depth = 1 if n <= 2 else 2 if n <= 4 else 4 if n <= 16 else 8
                out = b"EWPN" + bytes([1, depth, 0, n - 1]) + w.to_bytes(2, "big") + h.to_bytes(2, "big") + \
                    w.to_bytes(2, "big") + h.to_bytes(2, "big") + b"\0" * 4 + b"\0" * (h * ((w * depth + 7) // 8))
                c.sendall(b"aerapens COMMON BUILD\n" + out)
                c.close()
        threading.Thread(target=serve, daemon=True).start()
        self.gate.nets["signal"].pictures.pens_socket = sock

    def ask_pens(self, w, ann, m, colors, box, limit):
        w.send("PAL", str(colors), "".join("%02x%02x%02x" % (i % 256, i % 256, i % 256) for i in range(colors)))
        crc = w.line()[1]
        w.send("PIC", ann, m[2], "1", box, str(limit), "pens=%d;pal=%s" % (colors, crc))
        while True:
            p = w.line()
            if p[0] == "P":
                return p

    def test_pens_keep_the_pictures_shape_and_the_byte_limit(self):
        """the picture (4:3) in a box of another shape is fitted, not stretched; the answer is never over the
        limit, smaller until it is; and what can't be made small enough is P 0x0 with a reason"""
        w, ann, m = self.photo("picture=pens;colors=256;maxpic=640x480")
        self.pens_server()
        p = self.ask_pens(w, ann, m, 256, "240x240", 196608)
        self.assertEqual((p[3], self.requests[-1]), ("240x180", (256, 240, 180)))      # (4:3 inside the box)
        self.assertEqual(len(self.block(w, p)), int(p[5]))
        p = self.ask_pens(w, ann, m, 256, "640x480", 196608)                           # (640x480 at a byte a pen: 307220)
        data = self.block(w, p)
        self.assertLessEqual(len(data), 196608)
        self.assertEqual(p[3].split("x")[0] + "x" + p[3].split("x")[1], p[3])
        pw, ph = (int(x) for x in p[3].split("x"))
        self.assertAlmostEqual(pw / ph, 4 / 3, delta=0.05)
        p = self.ask_pens(w, ann, m, 256, "240x320", 30000)
        data = self.block(w, p)
        self.assertLessEqual(len(data), 30000)
        pw, ph = (int(x) for x in p[3].split("x"))
        self.assertAlmostEqual(pw / ph, 4 / 3, delta=0.05)
        p = self.ask_pens(w, ann, m, 256, "240x180", 30)                               # (nothing that size has 30 bytes)
        self.assertEqual((p[3], p[5]), ("0x0", "0"))
        self.assertIn("won't fit", p[4])

    def test_put_sends_the_users_file_as_it_is(self):
        w, ann, m = self.photo()
        data = jpeg(64, 48)
        w.raw(cg.make_line("PUT", ann, "0", "t9", "my photo.jpg", "Look!", str(len(data))) + data + b"\n")
        got = w.line()
        self.assertEqual((got[0], got[1], got[4], got[7], got[8], got[9], got[10]), ("M", ann, "o", "P", "64x48", "t9", "Look!"))
        sent = self.fake.called("send")[0]
        self.assertTrue(sent["attachment"][0].startswith("data:image/jpeg;filename=my_photo.jpg;base64,"))
        self.assertEqual(sent["message"], "Look!")
        w.line()
        w.send("PIC", ann, got[2], "0", "320x240", "32768")           # (a picture sent is shown from memory)
        while True:
            p = w.line()
            if p[0] == "P":
                break
        self.assertEqual(p[3], "64x48")

    def test_put_refusals(self):
        w, ann, m = self.photo()
        data = jpeg(32, 24)                                           # (a caption over 2000 bytes: refused, the line stays in step)
        w.raw(cg.make_line("PUT", ann, "0", "t0", "x.jpg", "c" * 2001, str(len(data))) + data + b"\n")
        self.assertEqual(w.line()[:3], ["X", "413", "PUT:t0"])
        w.send("PING")
        self.assertEqual(w.line(), ["p"])
        self.assertEqual(self.fake.called("send"), [])
        data = b"GIF89a" + b"\0" * 20
        w.raw(cg.make_line("PUT", ann, "0", "t1", "x.gif", "", str(len(data))) + data + b"\n")
        self.assertEqual(w.line()[:3], ["X", "415", "PUT:t1"])
        w.send("PING")
        self.assertEqual(w.line(), ["p"])                              # (the block was read: the line stays in step)
        # an oversize PUT, its block on the way: the X 413 is heard (the connection ends cleanly, no reset) and it ends
        w.raw(cg.make_line("PUT", ann, "0", "t2", "big.jpg", "", str(2 << 20)) + b"\xff" * 300000)
        self.assertEqual(w.line()[:3], ["X", "413", "PUT:t2"])
        self.assertIsNone(w.line())


class IconTest(Base):
    """the chats' pictures (docs/GATEWAY-PROTOCOL-ICONS.md): the seventh number of OK, the version at the end of I, ICON and
    its answer N. Every picture here is made by the test (a flat colour and a square: no real face or file)"""

    def setUp(self):
        super().setUp()
        f = self.fake
        self.ann_raw = png(640, 640)
        self.fam_raw = jpeg(512, 384, (30, 30, 200), progressive=True)
        f.avatars = {f.ANN: self.ann_raw, f.GROUP: self.fam_raw}
        f.contacts[0]["profile"] = {"hasAvatar": True, "lastUpdateTimestamp": 1700000000000}
        f.contacts[1]["profile"] = {"hasAvatar": False, "lastUpdateTimestamp": 1700000000001}

    def start(self, caps=None):
        w, first = self.connect(caps)
        self.ok = None
        w.line()                                                      # S Online
        return w

    def rows(self, w):
        for sess in self.gate.nets["signal"].sessions:
            sess.last_list = 0                                          # (LIST is once in 2 s; the tests ask more often)
        w.send("LIST", "0", "50")
        return {r[6]: r for r in self.until(w, ["E"]) if r[0] == "I"}

    def answer(self, w):
        while True:
            line = w.line()
            if line[0] in ("N", "X"):
                return line

    def block(self, w, n):
        while len(w.buf) < n + 1:
            w.buf += w.s.recv(65536)
        data, w.buf = w.buf[:n], w.buf[n + 1:]
        return data

    def test_ok_has_the_pictures_number_and_the_network_words_move_on(self):
        w = Wire(self.port)
        self.addCleanup(w.close)
        cn = secrets.token_hex(16)
        w.send("HELLO", "1", "signal", "0.9", cn)
        c = w.line()
        w.send("AUTH", cg.proof(self.secret, "at1", "signal", c[3], cn))
        ok = w.line()
        self.assertEqual(ok[:8], ["OK", "1.0", "4096", "2000", "1048576", "196608", "60", "24576"])
        self.assertTrue(ok[8].startswith("net=signal;"))

    def test_rows_end_with_the_versions(self):
        w = self.start()
        rows = self.rows(w)
        for r in rows.values():
            self.assertEqual(len(r), 9, r)
            self.assertRegex(r[8], r"^(-|[A-Za-z0-9_.-]{1,16})$")
        self.assertRegex(rows["Ann Example"][8], r"^u[0-9a-f]{11}$")      # (not fetched yet: the profile's own stamp)
        self.assertEqual(rows["Ben Example"][8], "-")                    # signal-cli says she has none
        self.assertEqual(rows["Family Example"][8], "u0")                 # (nothing known: ask once)
        self.assertEqual(self.fake.called("getAvatar"), [])               # (and nothing is fetched for the list)

    def test_icon_answers_a_baseline_jpeg_that_fits_and_the_row_then_has_its_version(self):
        from PIL import Image
        w = self.start()
        ann = self.rows(w)["Ann Example"][1]
        w.send("ICON", ann, "64x64", "24576")
        n = self.answer(w)
        self.assertEqual(n[:2], ["N", ann])
        self.assertEqual(n[2], hashlib_sha(self.ann_raw))
        self.assertEqual(n[4], "-")
        data = self.block(w, int(n[5]))
        im = Image.open(io.BytesIO(data))
        self.assertEqual((im.format, n[3]), ("JPEG", "%dx%d" % im.size))
        self.assertLessEqual(im.size[0], 64)
        self.assertLessEqual(im.size[1], 64)
        self.assertLessEqual(len(data), 24576)
        self.assertFalse(im.info.get("progressive"))
        self.assertEqual(im.layer[0][1:3], (2, 2))                        # 4:2:0
        w.send("PING")
        self.assertEqual(w.line(), ["p"])                                # (the block was whole: the line stays in step)
        w.send("PING")
        w.line()
        self.assertEqual(self.rows(w)["Ann Example"][8], n[2])           # the row now carries what was sent
        w.send("ICON", ann, "64x64", "24576")                            # again: the same, nothing asked of signal-cli
        self.assertEqual(self.answer(w)[2], n[2])
        self.assertEqual(len(self.fake.called("getAvatar")), 1)

    def test_a_group_and_a_progressive_source(self):
        from PIL import Image
        w = self.start()
        fam = self.rows(w)["Family Example"][1]
        w.send("ICON", fam, "64x64", "24576")
        n = self.answer(w)
        self.assertEqual(n[2], hashlib_sha(self.fam_raw))
        im = Image.open(io.BytesIO(self.block(w, int(n[5]))))
        self.assertFalse(im.info.get("progressive"))
        self.assertEqual(self.fake.called("getAvatar")[0], {"account": self.fake.ME, "groupId": self.fake.GROUP})

    def test_none_is_n_with_no_block_and_is_not_asked_again(self):
        w = self.start()
        ben = self.rows(w)["Ben Example"][1]
        w.send("ICON", ben, "64x64", "24576")
        self.assertEqual(w.line(), ["N", ben, "-", "0x0", "No picture", "0"])
        w.send("PING")
        self.assertEqual(w.line(), ["p"])
        calls = len(self.fake.called("getAvatar"))
        w.send("ICON", ben, "64x64", "24576")
        self.assertEqual(w.line()[:5], ["N", ben, "-", "0x0", "No picture"])
        self.assertEqual(len(self.fake.called("getAvatar")), calls)
        self.assertEqual(self.rows(w)["Ben Example"][8], "-")

    def test_unknown_chat_and_bad_lines(self):
        w = self.start()
        w.send("ICON", "c99999", "64x64", "24576")
        self.assertEqual(w.line()[:3], ["X", "404", "ICON"])
        w.send("ICON", "zz", "64x64", "24576")
        self.assertEqual(w.line()[:3], ["X", "404", "ICON"])
        w.send("ICON", "c1", "sixtyfour", "24576")
        self.assertEqual(w.line()[:3], ["X", "400", "ICON"])
        w.send("ICON", "c1")
        self.assertEqual(w.line()[:3], ["X", "400", "ICON"])

    def test_the_size_and_the_bytes_asked_are_kept_and_the_gateways_own_limits_too(self):
        from PIL import Image
        w = self.start()
        ann = self.rows(w)["Ann Example"][1]
        w.send("ICON", ann, "32x24", "900")
        n = self.answer(w)
        data = self.block(w, int(n[5]))
        im = Image.open(io.BytesIO(data))
        self.assertLessEqual(im.size[0], 32)
        self.assertLessEqual(im.size[1], 24)
        self.assertLessEqual(len(data), 900)
        w.send("ICON", ann, "4000x4000", "9999999")
        n = self.answer(w)
        data = self.block(w, int(n[5]))
        self.assertLessEqual(max(Image.open(io.BytesIO(data)).size), 256)
        self.assertLessEqual(len(data), 24576)
        w.send("ICON", ann, "64x64", "40")                               # (a limit nothing fits)
        n = self.answer(w)
        self.assertEqual(n, ["N", ann, "-", "0x0", "the picture won't fit", "0"])
        w.send("PING")
        self.assertEqual(w.line(), ["p"])

    def test_the_picture_leaves_no_source_metadata(self):
        from PIL import Image
        src = io.BytesIO()
        ex = Image.Exif()
        ex[0x010e] = "a description that must not travel"
        Image.new("RGB", (200, 200), (9, 99, 9)).save(src, "JPEG", exif=ex.tobytes())
        self.fake.avatars[self.fake.ANN] = src.getvalue()
        w = self.start()
        w.send("ICON", self.rows(w)["Ann Example"][1], "64x64", "24576")
        n = self.answer(w)
        data = self.block(w, int(n[5]))
        self.assertNotIn(b"Exif", data)
        self.assertNotIn(b"must not travel", data)

    def test_a_changed_picture_is_a_new_version_and_the_row_says_so(self):
        w = self.start()
        ann = self.rows(w)["Ann Example"][1]
        w.send("ICON", ann, "64x64", "24576")
        old = self.answer(w)
        self.block(w, int(old[5]))
        newraw = png(300, 300)
        self.fake.avatars[self.fake.ANN] = newraw
        self.fake.contacts[0]["profile"]["lastUpdateTimestamp"] = 1700000999000
        self.fake.push({"sourceNumber": self.fake.ME, "sourceDevice": 1, "timestamp": 1,
                        "syncMessage": {"type": "CONTACTS"}})
        row = self.until(w, ["I", ann])[-1]                              # (pushed: the row now needs a fetch)
        self.assertEqual(row[:2], ["I", ann])
        self.assertNotEqual(row[8], old[2])
        self.assertRegex(row[8], r"^u[0-9a-f]{11}$")
        w.send("ICON", ann, "64x64", "24576")
        new = self.answer(w)
        self.assertEqual(new[2], hashlib_sha(newraw))
        self.assertNotEqual(new[2], old[2])
        self.block(w, int(new[5]))

    def test_a_picture_changed_without_a_sync_is_found_by_the_recheck(self):
        w = self.start()
        ann = self.rows(w)["Ann Example"][1]
        w.send("ICON", ann, "64x64", "24576")
        old = self.answer(w)
        self.block(w, int(old[5]))
        net = self.gate.nets["signal"]
        net.icon_recheck(time.time())                                    # (too early: nothing is asked)
        self.assertEqual(len(self.fake.called("getAvatar")), 1)
        self.fake.avatars[self.fake.ANN] = png(100, 100)
        net.icon_recheck(time.time() + chatsignal.ICON_RECHECK + 1)
        row = self.until(w, ["I", ann])[-1]
        self.assertEqual(row[8], hashlib_sha(self.fake.avatars[self.fake.ANN]))

    def test_a_signal_cli_without_getavatar_answers_none_and_is_not_asked_again(self):
        self.fake.avatar_rpc = False
        w = self.start()
        ann = self.rows(w)["Ann Example"][1]
        w.send("ICON", ann, "64x64", "24576")
        self.assertEqual(w.line()[:5], ["N", ann, "-", "0x0", "No picture"])
        w.send("ICON", self.rows(w)["Family Example"][1], "64x64", "24576")
        self.assertEqual(w.line()[2:4], ["-", "0x0"])
        self.assertEqual(len(self.fake.called("getAvatar")), 1)
        self.assertEqual(self.rows(w)["Ann Example"][8], "-")

    def test_signal_cli_not_answering_is_none_and_not_remembered(self):
        w = self.start()
        net = self.gate.nets["signal"]
        ann = self.rows(w)["Ann Example"][1]
        saved = net.rpc.call

        def slow(method, params=None, timeout=30):
            if method == "getAvatar":
                raise chatsignal.RpcError(-2, "signal-cli did not answer in time")
            return saved(method, params, timeout)
        net.rpc.call = slow
        w.send("ICON", ann, "64x64", "24576")
        self.assertEqual(w.line()[:5], ["N", ann, "-", "0x0", "Signal did not answer"])
        net.rpc.call = saved
        w.send("ICON", ann, "64x64", "24576")
        self.assertEqual(self.answer(w)[2], hashlib_sha(self.ann_raw))

    def test_busy_is_429_and_z(self):
        w = self.start()
        ann = self.rows(w)["Ann Example"][1]
        net = self.gate.nets["signal"]
        net.icon_lock.acquire()
        try:
            w.send("ICON", ann, "64x64", "24576")
            self.assertEqual(w.line()[:3], ["X", "429", "ICON"])
            self.assertEqual(w.line()[0], "Z")
        finally:
            net.icon_lock.release()
        w.send("ICON", ann, "64x64", "24576")
        self.assertEqual(self.answer(w)[0], "N")

    def test_stop_does_not_cancel_an_icon(self):
        w = self.start()
        ann = self.rows(w)["Ann Example"][1]
        w.send("ICON", ann, "64x64", "24576")
        w.send("STOP")
        n = self.answer(w)
        self.assertEqual(n[0], "N")
        self.assertEqual(len(self.block(w, int(n[5]))), int(n[5]))

    def test_without_pillow_there_are_no_pictures(self):
        old = chatpics.have_pillow
        chatpics.have_pillow = lambda: False
        self.addCleanup(setattr, chatpics, "have_pillow", old)
        w = Wire(self.port)
        self.addCleanup(w.close)
        cn = secrets.token_hex(16)
        w.send("HELLO", "1", "signal", "0.9", cn)
        c = w.line()
        w.send("AUTH", cg.proof(self.secret, "at1", "signal", c[3], cn))
        self.assertEqual(w.line()[6:8], ["60", "0"])
        w.line()
        w.line()
        rows = self.rows(w)
        self.assertTrue(all(r[8] == "-" for r in rows.values()))
        w.send("ICON", rows["Ann Example"][1], "64x64", "24576")
        self.assertEqual(w.line()[:3], ["X", "405", "ICON"])

    def test_the_log_has_counts_only(self):
        w = self.start()
        net = self.gate.nets["signal"]
        rows = self.rows(w)
        w.send("ICON", rows["Ann Example"][1], "64x64", "24576")
        self.block(w, int(self.answer(w)[5]))
        w.send("ICON", rows["Ben Example"][1], "64x64", "24576")
        w.line()
        import aeragate
        said = []
        old = aeragate.say
        aeragate.say = lambda *a: said.append(" ".join(str(x) for x in a))
        self.addCleanup(setattr, aeragate, "say", old)
        net.icon_log(time.time())
        self.assertEqual(said, ["icons: 1 sent, 1 none"])
        net.icon_log(time.time() + 1)
        self.assertEqual(len(said), 1)                                   # (nothing new, nothing said)

    def test_not_signed_in_is_409(self):
        w = self.start()
        self.gate.nets["signal"].state = "unlinked"
        w.send("ICON", "c1", "64x64", "24576")
        self.assertEqual(w.line()[:3], ["X", "409", "ICON"])


def hashlib_sha(raw):
    import hashlib
    return hashlib.sha256(raw).hexdigest()[:12]


class MakeJpegTest(unittest.TestCase):
    def test_a_baseline_jpeg_that_fits_goes_through_unchanged(self):
        data = jpeg(300, 200)
        out, size = chatpics.make_jpeg(data, 320, 240, 1 << 20)
        self.assertEqual((out, size), (data, "300x200"))

    def test_a_progressive_one_is_made_again_baseline(self):
        from PIL import Image
        data = jpeg(300, 200, progressive=True)
        out, size = chatpics.make_jpeg(data, 320, 240, 1 << 20)
        self.assertNotEqual(out, data)
        self.assertFalse(Image.open(io.BytesIO(out)).info.get("progressive"))

    def test_fresh_is_always_made_again_without_the_sources_metadata(self):
        data = jpeg(40, 40)
        out, size = chatpics.make_jpeg(data, 64, 64, 24576, fresh=True)
        self.assertEqual(size, "40x40")
        self.assertNotEqual(out, data)                       # (a baseline one that fits goes through, unless fresh)
        self.assertEqual(chatpics.make_jpeg(data, 64, 64, 24576)[0], data)

    def test_png_with_alpha_and_not_a_picture(self):
        from PIL import Image
        buf = io.BytesIO()
        Image.new("RGBA", (50, 50), (0, 0, 0, 0)).save(buf, "PNG")
        out, size = chatpics.make_jpeg(buf.getvalue(), 320, 240, 1 << 20)
        self.assertEqual(out[:3], b"\xff\xd8\xff")
        self.assertEqual(chatpics.make_jpeg(b"not a picture", 320, 240, 1000)[0], None)

    def test_a_tiny_limit_makes_it_smaller_until_it_fits_or_says_so(self):
        out, size = chatpics.make_jpeg(jpeg(1600, 1200), 640, 400, 3000)
        self.assertTrue(out is None or len(out) <= 3000)

    def test_kind_by_magic(self):
        self.assertEqual(chatpics.kind_of(jpeg(8, 8)), "jpeg")
        self.assertEqual(chatpics.kind_of(png()), "png")
        self.assertIsNone(chatpics.kind_of(b"GIF89a"))


class StoreTest(unittest.TestCase):
    def test_keeps_the_last_messages_and_wipes(self):
        import chatstore
        d = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, d, True)
        old = chatstore.KEEP
        chatstore.KEEP = 5
        self.addCleanup(setattr, chatstore, "KEEP", old)
        s = chatstore.Store(d)
        self.assertEqual(oct(os.stat(d).st_mode & 0o777), "0o700")
        self.assertEqual(oct(os.stat(s.path).st_mode & 0o777), "0o600")
        c = s.ensure_chat("k1", "U", "A")
        ids = [s.add(c["id"], 1000 + i, "a", "A", False, "m%d" % i)[0] for i in range(8)]
        self.assertEqual([m["text"] for m in s.page(c["id"], 0, 30)], ["m3", "m4", "m5", "m6", "m7"])
        self.assertEqual(s.add(c["id"], 1007, "a", "A", False, "again"), (ids[7], False))   # (the same message twice)
        s.wipe()
        self.assertEqual(s.list_chats(), [])


if __name__ == "__main__":
    unittest.main()
