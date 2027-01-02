#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 AERA | Erez Yaary
"""sharegate's tests: who may ask for a site's cookies, and what the Gateway passes on from the owner's
socket (a stand-in webgate here), with nothing kept and nothing of the cookies in the log"""

import json
import os
import socket
import tempfile
import threading
import time
import unittest

import sharegate

JAR = ("# Netscape HTTP Cookie File\n.example.test\tTRUE\t/\tTRUE\t0\tsid\tSECRETVALUE\n").encode()


class Owner:
    """a stand-in webgate: answers `cookies SITE` on its socket as told"""

    def __init__(self, path, answers):
        self.path, self.answers, self.asked, self.delay = path, answers, [], 0
        self.s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.s.bind(path)
        self.s.listen(4)
        threading.Thread(target=self.run, daemon=True).start()

    def run(self):
        while True:
            try:
                c, _ = self.s.accept()
            except OSError:
                return
            line = c.recv(300)
            self.asked.append(line)
            time.sleep(self.delay)
            site = line.decode().split()[1]
            a = self.answers.get(site, b"none\n")
            try:
                c.sendall(a)
            except OSError:
                pass
            c.close()

    def close(self):
        self.s.close()


class Base(unittest.TestCase):
    user = "videogate"

    def setUp(self):
        self.d = tempfile.mkdtemp()
        self.perms = os.path.join(self.d, "shared.json")
        self.owner_path = os.path.join(self.d, "web.sock")
        self.sock = os.path.join(self.d, "run", "shared.sock")
        self.log = []
        self.owner = Owner(self.owner_path, {"youtube.com": b"ok %d\n" % len(JAR) + JAR})
        self.addCleanup(self.owner.close)
        self.who = [self.user]
        self.b = sharegate.Broker(self.perms, self.owner_path, self.log.append, user_of=lambda c: self.who[0])
        self.b.start(self.sock)
        self.addCleanup(self.b.stop)

    def allow(self, d):
        with open(self.perms, "w") as f:
            json.dump(d, f)

    def ask(self, line=b"cookies youtube.com\n", wait=5):
        with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as c:
            c.settimeout(wait)
            c.connect(self.sock)
            c.sendall(line)
            out = b""
            while True:
                try:
                    chunk = c.recv(65536)
                except socket.timeout:
                    break
                if not chunk:
                    break
                out += chunk
            return out


class BrokerTest(Base):
    def test_nothing_is_allowed_until_the_list_says_so(self):
        self.assertEqual(self.ask(), b"refused\n")
        self.assertEqual(self.owner.asked, [])                      # (the owner isn't even asked)
        self.allow({"web": ["youtube.com"]})                        # another service's
        self.assertEqual(self.ask(), b"refused\n")
        self.allow({"video": ["youtube.com"]})
        self.assertEqual(self.ask(), b"ok %d\n" % len(JAR) + JAR)
        self.assertEqual(self.owner.asked, [b"cookies youtube.com\n"])

    def test_another_site_is_refused_and_the_owner_not_asked(self):
        self.allow({"video": ["youtube.com"]})
        self.assertEqual(self.ask(b"cookies example.org\n"), b"refused\n")
        self.assertEqual(self.ask(b"cookies www.youtube.com\n"), b"refused\n")      # (the site as listed, exactly)
        self.assertEqual(self.owner.asked, [])

    def test_a_bad_request_is_refused(self):
        self.allow({"video": ["youtube.com"]})
        for line in (b"cookies\n", b"cookies YouTube.com\n", b"cookies a b\n", b"cookies ..com\n", b"jar youtube.com\n",
                     b"cookies youtube.com/path\n", b"cookies localhost\n", b"cookies \xc3\xa9.com\n",
                     b"cookies " + b"a" * 250 + b".com\n"):
            self.assertEqual(self.ask(line), b"refused\n", line)
        self.assertEqual(self.owner.asked, [])

    def test_a_program_that_is_not_a_service_is_refused(self):
        self.allow({"video": ["youtube.com"]})
        self.who[0] = "erez"
        self.assertEqual(self.ask(), b"refused\n")
        self.who[0] = None
        self.assertEqual(self.ask(), b"refused\n")
        self.assertEqual(self.owner.asked, [])

    def test_none_when_the_owner_has_none_or_cannot_answer(self):
        self.allow({"video": ["youtube.com", "example.net"]})
        self.assertEqual(self.ask(b"cookies example.net\n"), b"none\n")                   # (EWeb: none)
        self.owner.answers["example.net"] = b"garbage\n"
        self.assertEqual(self.ask(b"cookies example.net\n"), b"none\n")
        self.owner.answers["example.net"] = b"ok 99999999\n"                             # (more than 1 MB)
        self.assertEqual(self.ask(b"cookies example.net\n"), b"none\n")
        self.owner.answers["example.net"] = b"ok 50\nshort"                              # (cut short)
        self.assertEqual(self.ask(b"cookies example.net\n"), b"none\n")
        self.owner.close()                                                                # (no owner at all)
        os.unlink(self.owner_path)
        self.assertEqual(self.ask(), b"none\n")

    def test_the_owners_refusal_reaches_the_asker(self):
        self.allow({"video": ["example.net"]})
        self.owner.answers["example.net"] = b"refused\n"                                 # (EWeb's own list has no such site)
        self.assertEqual(self.ask(b"cookies example.net\n"), b"refused\n")

    def test_a_slow_owner_is_given_two_seconds(self):
        self.allow({"video": ["youtube.com"]})
        self.owner.delay = 3
        t = time.time()
        self.assertEqual(self.ask(), b"none\n")
        self.assertLess(time.time() - t, 2.8)

    def test_the_log_names_service_and_site_and_never_the_cookies(self):
        self.allow({"video": ["youtube.com"]})
        self.ask()
        self.ask(b"cookies example.org\n")
        self.assertEqual(self.log, ["videogate asked for youtube.com's cookies: given".replace("videogate", "video"),
                                    "video asked for example.org's cookies: refused"])
        self.assertNotIn("SECRETVALUE", " ".join(self.log))

    def test_what_was_asked_is_told_to_the_admin_page_without_content(self):
        self.allow({"video": ["youtube.com"]})
        self.ask()
        (svc, site, t, word), = self.b.asked()
        self.assertEqual((svc, site, word), ("video", "youtube.com", "ok"))
        self.assertNotIn("SECRETVALUE", repr(self.b.asked()))

    def test_the_socket_is_open_to_connect_and_nothing_is_stored(self):
        self.assertEqual(os.stat(self.sock).st_mode & 0o777, 0o666)
        self.allow({"video": ["youtube.com"]})
        self.ask()
        for dirpath, _, files in os.walk(self.d):
            for f in files:
                if f.endswith(".sock"):
                    continue
                with open(os.path.join(dirpath, f), "rb") as fh:
                    self.assertNotIn(b"SECRETVALUE", fh.read(), f)

    def test_a_silent_or_cut_off_asker_gets_nothing_and_holds_nothing(self):
        with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as c:
            c.connect(self.sock)
            c.sendall(b"cookies youtu")                                   # (no end of line)
            c.settimeout(5)
            t = time.time()
            self.assertEqual(c.recv(10), b"")                             # (closed after its 3 seconds)
            self.assertLess(time.time() - t, 4.5)
        self.assertEqual(self.ask(b"cookies " + b"a" * 400), b"")         # (too long for a line)


class HeldTest(Base):
    def test_what_webgate_holds_is_listed_without_values_and_can_be_forgotten(self):
        rows = b"youtube.com\t7\t120\t192.168.1.60\nbad site\t1\t1\tx\nexample.net\tx\t1\ty\n"
        self.owner.answers["held"] = None
        orig = self.owner.run

        def run():
            while True:
                try:
                    c, _ = self.owner.s.accept()
                except OSError:
                    return
                line = c.recv(300)
                self.owner.asked.append(line)
                if line == b"held\n":
                    c.sendall(b"ok %d\n" % len(rows) + rows)
                elif line == b"forget youtube.com\n":
                    c.sendall(b"ok 0\n")
                else:
                    c.sendall(b"none\n")
                c.close()
        self.owner.close()
        os.unlink(self.owner_path)
        self.owner = Owner.__new__(Owner)
        self.owner.path, self.owner.answers, self.owner.asked, self.owner.delay = self.owner_path, {}, [], 0
        self.owner.s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.owner.s.bind(self.owner_path)
        self.owner.s.listen(4)
        self.addCleanup(self.owner.close)
        threading.Thread(target=run, daemon=True).start()
        del orig
        self.assertEqual(self.b.held(), [("youtube.com", 7, 120, "192.168.1.60")])
        self.assertTrue(self.b.forget("youtube.com"))
        self.assertFalse(self.b.forget("example.net"))
        self.assertFalse(self.b.forget("not a site"))
        self.assertEqual(self.owner.asked, [b"held\n", b"forget youtube.com\n", b"forget example.net\n"])

    def test_no_owner_holds_nothing(self):
        self.owner.close()
        os.unlink(self.owner_path)
        self.assertEqual(self.b.held(), [])
        self.assertFalse(self.b.forget("youtube.com"))


class ListTest(unittest.TestCase):
    def test_the_list_is_read_as_given_and_damage_allows_nothing(self):
        d = tempfile.mkdtemp()
        p = os.path.join(d, "s.json")
        self.assertEqual(sharegate.permissions(p), {})
        with open(p, "w") as f:
            f.write("{not json")
        self.assertEqual(sharegate.permissions(p), {})
        with open(p, "w") as f:
            json.dump({"video": ["youtube.com", "Bad Site", 5, "youtube.com"], "nosuch": ["a.com"], "web": "a.com"}, f)
        self.assertEqual(sharegate.permissions(p), {"video": ["youtube.com"]})

    def test_the_real_asker_is_a_user_of_this_computer(self):
        a, b = socket.socketpair(socket.AF_UNIX)
        self.addCleanup(a.close)
        self.addCleanup(b.close)
        import pwd
        self.assertEqual(sharegate.peer_user(a), pwd.getpwuid(os.getuid()).pw_name)


if __name__ == "__main__":
    unittest.main()
