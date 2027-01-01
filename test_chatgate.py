# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 AERA | Erez Yaary
"""chatgate (24 Dec 2026): the listener, the framing, the opening and its proofs, the lockout and the limits of EChat's
GATEWAY-SIGNAL.md, protocol 1, against a real socket."""
import os
import secrets
import shutil
import socket
import tempfile
import threading
import time
import unittest

import chatgate as cg
import chatsignal


from fakesignal import FakeSignal  # noqa: E402


class Wire:
    """the Atari's side"""

    def __init__(self, port):
        self.s = socket.create_connection(("127.0.0.1", port), timeout=5)
        self.buf = b""

    def send(self, *fields):
        self.s.sendall(cg.make_line(*fields))

    def raw(self, data):
        self.s.sendall(data)

    def line(self, timeout=5):
        self.s.settimeout(timeout)
        while b"\n" not in self.buf:
            try:
                data = self.s.recv(4096)
            except socket.timeout:
                return "timeout"
            except ConnectionResetError:                  # (closed with our bytes unread: the same as a close)
                return None
            if not data:
                return None
            self.buf += data
        raw, self.buf = self.buf.split(b"\n", 1)
        return cg.split_line(raw)

    def close(self):
        self.s.close()


class Base(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, self.dir, True)
        self.saved = (cg.Config.state, cg.Config.allow, cg.Config.bind, cg.Config.port, cg.HELLO_WAIT, cg.IDLE)
        self.addCleanup(self.restore)
        cg.Config.state, cg.Config.allow = self.dir, []
        self.secret = cg.normal(cg.make_secret())
        with open(os.path.join(self.dir, "secret"), "w") as f:
            f.write(self.secret + "\n")
        self.sock = os.path.join(self.dir, "socket")
        chatsignal.SignalNetwork.socket_path = self.sock
        chatsignal.SignalNetwork.retry = 0.2
        self.gate = cg.Gate()
        self.srv = socket.socket()
        self.srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.srv.bind(("127.0.0.1", 0))
        self.srv.listen(8)
        self.port = self.srv.getsockname()[1]
        self.alive = True
        threading.Thread(target=self.accept, daemon=True).start()
        self.addCleanup(self.srv.close)

    def restore(self):
        for net in self.gate.nets.values():
            net.shutdown()
        cg.Config.state, cg.Config.allow, cg.Config.bind, cg.Config.port, cg.HELLO_WAIT, cg.IDLE = self.saved

    def accept(self):
        while True:
            try:
                conn, addr = self.srv.accept()
            except OSError:
                return
            threading.Thread(target=self.gate.connection, args=(conn, addr), daemon=True).start()

    def wire(self):
        w = Wire(self.port)
        self.addCleanup(w.close)
        return w

    def hello(self, w, network="signal", cnonce=None, caps=None):
        """HELLO through C: (cnonce, the C line)"""
        cnonce = cnonce or secrets.token_hex(16)
        w.send("HELLO", "1", network, "0.9", cnonce, *([caps] if caps else []))
        return cnonce, w.line()

    def passed(self, w, secret=None, caps=None):
        secret = secret or self.secret
        cnonce, c = self.hello(w, caps=caps)
        self.assertEqual(c[0], "C", c)
        w.send("AUTH", cg.proof(secret, "at1", "signal", c[3], cnonce))
        return cnonce, c


class FramingTest(unittest.TestCase):
    def test_escapes_round_trip(self):
        for text in ("plain", "a\tb", "line\nbreak", "back\\slash", "cr\rhere", "\\t literally", "", "\u05e9\u05dc\u05d5\u05dd \U0001f600"):
            self.assertEqual(cg.unesc(cg.esc(text)), text)
        self.assertEqual(cg.make_line("M", "a\tb", "", "x\ny"), b"M\ta\\tb\t\tx\\ny\n")
        self.assertEqual(cg.split_line(b"M\ta\\tb\t\tx\\ny"), ["M", "a\tb", "", "x\ny"])
        self.assertIsNone(cg.split_line(b"\xff\xfe"))
        self.assertEqual(cg.unesc("a\\qb"), "a\\qb")                  # (nothing else is an escape)

    def test_the_fixed_vectors_of_the_protocol(self):
        """PROTOCOL 3.2's, the same as EChat's: the network's name is in both proofs"""
        secret, cn, gn = "K7M2Q9XA4HBTR3WD", "000102030405060708090a0b0c0d0e0f", "f0e1d2c3b4a5968778695a4b3c2d1e0f"
        self.assertEqual(cg.proof(secret, "gw1", "signal", cn, gn),
                         "3cdeea4e812a2f3e0ef3d26f7fb460c57c7db00b91b8071a32ae53f5a47c4244")
        self.assertEqual(cg.proof(secret, "at1", "signal", gn, cn),
                         "d59b3cd7a2860d058fd90268a4994f2229fd0dfc878378efdbcd775bd00efc13")
        self.assertEqual(cg.proof(secret, "gw1", "telegram", cn, gn),
                         "231fe12badf15b4256bdb6f8e7947da12bad03beb439451fe13c7963c1b30291")
        self.assertEqual(cg.proof(secret, "at1", "telegram", gn, cn),
                         "84046a77eca92bef2f1307b65a66cc09dbea2e8e4c7ff0b572ebac8ae1babc82")

    def test_the_secret(self):
        s = cg.make_secret()
        self.assertRegex(s, r"^[0-9A-HJKMNP-TV-Z]{4}(-[0-9A-HJKMNP-TV-Z]{4}){3}$")
        self.assertTrue(cg.valid_secret(s))
        self.assertEqual(cg.normal(" ab12-cd34 ef56-gh78 "), "AB12CD34EF56GH78")
        self.assertFalse(cg.valid_secret("TOO-SHORT"))
        self.assertFalse(cg.valid_secret("IIII-IIII-IIII-IIII"))        # (I and O, L, U are not in the alphabet)
        self.assertNotEqual(s, cg.make_secret())


class OpeningTest(Base):
    def test_the_whole_opening(self):
        w = self.wire()
        cnonce, c = self.hello(w)
        self.assertEqual(c[:3], ["C", "1.0", cg.VERSION])
        gnonce = c[3]
        self.assertRegex(gnonce, r"^[0-9a-f]{32}$")
        self.assertEqual(c[4], cg.proof(self.secret, "gw1", "signal", cnonce, gnonce))     # the Gateway proves it knows the secret
        w.send("AUTH", cg.proof(self.secret, "at1", "signal", gnonce, cnonce))
        ok = w.line()
        self.assertEqual(ok[:8], ["OK", "1.0", "4096", "2000", "1048576", "196608", "60", "24576"])
        self.assertEqual(ok[8], "net=signal;caps=groups,photos,sendphotos,reply,receipts,note;gw=" + cg.VERSION)
        self.assertEqual(w.line(), ["X", "502", "-", "signal-cli is not running"])       # (no signal-cli)
        w.send("PING")
        self.assertEqual(w.line(), ["p"])
        w.send("BYE")
        self.assertIsNone(w.line())

    def test_signal_cli_there_says_unlinked(self):
        fake = FakeSignal(self.sock)
        self.addCleanup(fake.stop)
        w = self.wire()
        self.passed(w)
        self.assertEqual(w.line()[0], "OK")
        self.assertEqual(w.line(), ["A", "UNLINKED"])

    def test_a_wrong_proof_is_401_and_a_close(self):
        w = self.wire()
        cnonce, c = self.hello(w)
        w.send("AUTH", "0" * 64)
        self.assertEqual(w.line(), ["X", "401", "AUTH", "wrong proof"])
        self.assertIsNone(w.line())

    def test_five_wrong_proofs_lock_the_address_out(self):
        for i in range(4):
            w = self.wire()
            self.hello(w)
            w.send("AUTH", "0" * 64)
            self.assertEqual(w.line()[1], "401")
        w = self.wire()
        self.hello(w)
        w.send("AUTH", "0" * 64)
        got = w.line()
        self.assertEqual(got[:3], ["X", "423", "AUTH"])
        self.assertEqual(got[3], str(cg.LOCK_SECONDS))
        w = self.wire()                                   # (and nothing at all for that address now, right one or not)
        w.send("HELLO", "1", "signal", "0.9", "0" * 32)
        self.assertIsNone(w.line())

    def test_a_right_proof_clears_the_count(self):
        for i in range(4):
            w = self.wire()
            self.hello(w)
            w.send("AUTH", "0" * 64)
            w.line()
        w = self.wire()
        self.passed(w)
        self.assertEqual(w.line()[0], "OK")
        for i in range(4):                               # (four more are fine: the count began again)
            w = self.wire()
            self.hello(w)
            w.send("AUTH", "0" * 64)
            self.assertEqual(w.line()[1], "401")

    def test_nothing_but_c_ok_x_before_auth(self):
        w = self.wire()
        self.hello(w)
        w.send("LIST", "0", "50")                         # (not AUTH: the connection ends, nothing about chats)
        self.assertIsNone(w.line())

    def test_bad_hello(self):
        w = self.wire()
        w.send("HELLO", "2", "signal", "0.9", "a" * 32)
        self.assertEqual(w.line(), ["X", "426", "HELLO", "1"])
        w = self.wire()
        w.send("HELLO", "1", "signal", "0.9", "XYZ")      # (a cnonce that is not 32 hex: closed)
        self.assertIsNone(w.line())
        w = self.wire()
        w.send("HELLO", "1", "telegram", "0.9", "a" * 32)
        self.assertEqual(w.line(), ["X", "421", "HELLO", "signal"])      # (not in 1.0)
        w = self.wire()
        w.send("HELLO", "1", "signal", "0.9", "a" * 32, "charset=latin1")
        self.assertEqual(w.line()[:3], ["X", "426", "HELLO"])

    def test_no_secret_no_service(self):
        os.remove(os.path.join(self.dir, "secret"))
        w = self.wire()
        w.send("HELLO", "1", "signal", "0.9", "a" * 32)
        self.assertEqual(w.line()[:3], ["X", "500", "HELLO"])

    def test_a_silent_connection_is_closed(self):
        cg.HELLO_WAIT = 0.3
        w = self.wire()
        self.assertIsNone(w.line(timeout=3))


class CapsTest(Base):
    def test_colors_and_colours_are_both_read(self):
        """EChat's `colors` (US English, 25 Dec 2026) and the older `colours` mean the same: the number of pens"""
        for key in ("colors", "colours"):
            w = self.wire()
            self.passed(w, caps="picture=pens;%s=16;maxpic=320x200" % key)
            self.assertEqual(w.line()[0], "OK")
            sess = []
            for _ in range(50):
                sess = [s for net in self.gate.nets.values() for s in net.sessions if s.colors == 16]
                if sess:
                    break
                time.sleep(0.05)
            self.assertTrue(sess, key)
            self.assertEqual((sess[-1].picture, sess[-1].maxpic), ("pens", (320, 200)))
            w.send("BYE")
            for _ in range(50):
                if self.gate.open == 0:
                    break
                time.sleep(0.05)


class LimitsTest(Base):
    def authed(self):
        w = self.wire()
        self.passed(w)
        w.line()                                          # OK
        w.line()                                          # A / X 502
        return w

    def test_a_long_line_is_400_and_the_connection_goes_on(self):
        w = self.authed()
        w.raw(b"SEND\tc1\t0\tt1\t" + b"x" * 5000 + b"\nPING\n")
        self.assertEqual(w.line(), ["X", "400", "-", "malformed line"])
        self.assertEqual(w.line(), ["p"])

    def test_a_line_that_is_not_utf8(self):
        w = self.authed()
        w.raw(b"SEND\t\xff\xfe\nPING\n")
        self.assertEqual(w.line()[:2], ["X", "400"])
        self.assertEqual(w.line(), ["p"])

    def test_an_unknown_verb_is_told_once(self):
        w = self.authed()
        w.send("FROBNICATE")
        self.assertEqual(w.line(), ["X", "405", "FROBNICATE", "unknown verb"])
        w.send("FROBNICATE2")
        w.send("PING")
        self.assertEqual(w.line(), ["p"])                 # (nothing for the second)

    def test_the_fourth_connection_is_503(self):
        ws = [self.authed() for _ in range(cg.CONNECTIONS)]
        w = self.wire()
        self.assertEqual(w.line(), ["X", "503", "-", "too many connections"])
        ws[0].send("BYE")
        for _ in range(50):
            if self.gate.open < cg.CONNECTIONS:
                break
            time.sleep(0.05)
        w = self.wire()
        self.passed(w)
        self.assertEqual(w.line()[0], "OK")

    def test_thirty_lines_in_ten_seconds_then_429_and_z(self):
        w = self.authed()
        for _ in range(31):
            w.send("PING")
        seen = [w.line() for _ in range(32)]
        self.assertEqual(seen[:30], [["p"]] * 30)
        self.assertEqual(seen[30], ["X", "429", "PING", "too many requests"])
        self.assertEqual(seen[31], ["Z", "10", "Too many requests"])

    def test_the_gateway_closes_after_silence(self):
        cg.IDLE = 1
        w = self.authed()
        self.assertIsNone(w.line(timeout=8))


class AllowTest(Base):
    def test_a_refused_address_is_closed_without_a_word(self):
        cg.Config.allow = ["192.168.1.60"]
        w = self.wire()
        w.send("HELLO", "1", "signal", "0.9", "a" * 32)
        self.assertIsNone(w.line())


class SourceTest(unittest.TestCase):
    def test_the_proof_is_compared_in_constant_time_and_the_log_names_no_secret(self):
        with open(os.path.join(os.path.dirname(cg.__file__), "chatgate.py")) as f:
            text = f.read()
        self.assertIn("hmac.compare_digest", text)
        for line in text.splitlines():
            if "say(" in line:
                self.assertNotRegex(line, r"secret\)|proof\)|nonce\)|%\s*secret|%\s*proof", line)


if __name__ == "__main__":
    unittest.main()
