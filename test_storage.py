# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 AERA | Erez Yaary
"""The Storage section (19 Dec 2026): the disks, the warning, the folders and how they are measured."""
import os
import shutil
import subprocess
import tempfile
import time
import unittest

import dashgate
import storage


class PlanTest(unittest.TestCase):
    def test_each_installed_service_its_folders(self):
        found = {"backup": {"args": ["--store", "/srv/backup", "--reserve", "2048"]},
                 "ftp": {"args": ["--library", "/srv/library"]}, "web": {"args": []}, "video": {"args": []},
                 "translate": {"args": []}, "pdf": {"args": []}}
        rows = storage.plan(found, (("/srv/tm", 500), {"Films": "/srv/films"}), exists=lambda p: True)
        by = {r["label"]: r for r in rows}
        self.assertEqual(by["backup"]["paths"], ["/srv/backup"])
        self.assertIn("2048 MB", by["backup"]["note"])
        self.assertIn("Versions number set in EBackup (5 by default)", by["backup"]["note"])
        self.assertTrue(by["backup"]["grows"])
        self.assertIn("capped at 500 GB", by["ftp \u00b7 Time Machine"]["note"])
        self.assertFalse(by["ftp \u00b7 Time Machine"]["grows"])
        self.assertEqual(by["ftp \u00b7 media Films"]["paths"], ["/srv/films"])
        self.assertIn("trash is emptied after 90 days", by["ftp \u00b7 Library"]["note"])
        self.assertEqual(by["translate"]["paths"], ["/opt/translategate", "/var/lib/translategate"])
        for label in ("web", "pdf", "video", "logs", "the rest", "Jellyfin (not the Gateway's)"):
            self.assertIn(label, by)

    def test_no_cap_on_time_machine_is_said_and_absent_paths_are_left_out(self):
        rows = storage.plan({"ftp": {"args": []}}, (("/srv/tm", None), {}), exists=lambda p: p == "/srv/tm")
        self.assertEqual([r["label"] for r in rows], ["ftp \u00b7 Time Machine"])
        self.assertIn("no cap", rows[0]["note"])
        self.assertTrue(rows[0]["grows"])

    def test_nothing_installed_nothing_planned(self):
        self.assertEqual(storage.plan({}, None, exists=lambda p: False), [])


class DiskTest(unittest.TestCase):
    def test_levels_and_banner(self):
        self.assertEqual([storage.level(p) for p in (10, 84, 85, 94, 95, 100)], ["ok", "ok", "warn", "warn", "bad", "bad"])
        ds = [{"path": "/", "total": 59 << 30, "free": int(5.3 * (1 << 30)), "pct": 91}]
        self.assertEqual(storage.banner(ds, "1024"),
                         "The disk is 91% full: 5.3 GB free of 59.0 GB. Backups stop when 1024 MB are left.")
        self.assertEqual(storage.banner([dict(ds[0], pct=50)]), "")
        self.assertEqual(storage.banner([]), "")

    def test_one_disk_once(self):
        d = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, d, True)
        os.makedirs(d + "/a")
        got = storage.disks([d, d + "/a"])
        self.assertEqual(len(got), 1)
        self.assertEqual(got[0]["path"], d)
        self.assertTrue(0 <= got[0]["pct"] <= 100)


class MeasureTest(unittest.TestCase):
    def test_du_reads_the_bytes_and_survives_a_failure(self):
        class R:
            stdout = "123456\t/srv/backup\n"
        seen = []
        self.assertEqual(storage.du("/srv/backup", run=lambda cmd, **k: seen.append(cmd) or R), 123456)
        self.assertEqual(seen[0], ["nice", "-n", "19", "ionice", "-c", "3", "du", "-sxb", "/srv/backup"])
        self.assertIsNone(storage.du("/x", run=lambda *a, **k: (_ for _ in ()).throw(OSError())))
        R.stdout = ""
        self.assertIsNone(storage.du("/x", run=lambda *a, **k: R))

    def test_a_real_folder(self):
        d = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, d, True)
        with open(d + "/f", "wb") as f:
            f.write(b"x" * 5000)
        os.link(d + "/f", d + "/g")                       # (a hard link counted once)
        if shutil.which("du") and shutil.which("nice") and shutil.which("ionice"):
            n = storage.du(d)
            self.assertTrue(n is None or 5000 <= n < 20000, n)

    def test_the_meter_measures_once_an_hour_and_sums_a_rows_folders(self):
        clock, calls = [1000.0], []

        def measure(p):
            calls.append(p)
            return {"/a": 100, "/b": 50}.get(p)
        m = storage.Meter(measure=measure, now=lambda: clock[0])
        rows = [{"label": "x", "paths": ["/a", "/b"], "note": "", "grows": False},
                {"label": "y", "paths": ["/none"], "note": "", "grows": False}]
        m.look(rows)
        for _ in range(100):
            if m.at is not None:
                break
            time.sleep(0.01)
        got, at, busy = m.answer(rows)
        self.assertEqual([(r["label"], n) for r, n in got], [("x", 150), ("y", None)])
        self.assertEqual((at, busy), (1000.0, False))
        calls.clear()
        clock[0] += 600
        m.look(rows)                                      # (under an hour: not again)
        time.sleep(0.05)
        self.assertEqual(calls, [])
        clock[0] += 3600
        m.look(rows)
        for _ in range(100):
            if calls:
                break
            time.sleep(0.01)
        self.assertEqual(sorted(set(calls)), ["/a", "/b", "/none"])


class PageTest(unittest.TestCase):
    def d(self, **k):
        st = {"disks": [{"path": "/", "total": 59 << 30, "free": int(5.3 * (1 << 30)), "pct": 91}], "level": "warn",
              "banner": "The disk is 91% full: 5.3 GB free of 59.0 GB.",
              "rows": [{"label": "backup", "paths": ["/srv/backup"], "note": "keeps every old version",
                        "bytes": 41 << 30, "grows": True},
                       {"label": "web", "paths": ["/var/lib/webgate"], "note": "the browser's profile", "bytes": None,
                        "grows": False}],
              "measured": 1000.0, "measuring": False}
        st.update(k)
        return {"gateway": {"now": 1060.0}, "storage": st, "services": []}

    def test_the_section(self):
        html = dashgate.part_storage(self.d())
        self.assertIn('<div class="warnbar warn" role="status">The disk is 91% full', html)
        self.assertIn("5.3 GB free of 59 GB", html)
        self.assertIn('<td class="num2 hotn">41 GB</td>', html)               # (over a quarter of the disk: red)
        self.assertIn("/srv/backup", html)
        self.assertIn("keeps every old version", html)
        self.assertIn("\u2026</td>", html)                                       # (not measured yet)
        self.assertIn("measured ", html)

    def test_red_and_not_measured(self):
        html = dashgate.part_storage(self.d(level="bad", measured=None))
        self.assertIn("warnbar bad", html)
        self.assertIn("measuring", html)
        self.assertIn('hidden', dashgate.part_storage({"gateway": {"now": 1.0}}))

    def test_status_carries_it_only_when_wanted(self):
        old = dashgate.Config.storage
        self.addCleanup(setattr, dashgate.Config, "storage", old)
        dashgate.Config.storage = False
        self.assertIsNone(dashgate.storage_of({"web": {"args": []}}))
        dashgate.Config.storage = True
        saved = dashgate.METER
        self.addCleanup(setattr, dashgate, "METER", saved)
        dashgate.METER = storage.Meter(measure=lambda p: 1000)
        got = dashgate.storage_of({"web": {"args": []}})
        self.assertTrue(got is None or got["disks"])             # (the paths of this machine)

    def test_the_browser_tag(self):
        self.assertEqual(dashgate.browser_tag(None), "")
        self.assertEqual(dashgate.browser_tag({"state": "active", "sub": "running", "restarts": 0}), "")
        self.assertIn("browser failed", dashgate.browser_tag({"state": "failed", "sub": "failed", "restarts": 5}))
        self.assertIn("restarting, 2104 times",
                      dashgate.browser_tag({"state": "activating", "sub": "auto-restart", "restarts": 2104}))

    def test_the_browsers_state_is_read(self):
        d = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, d, True)
        for n in ("webgate", "webgate-browser"):
            with open("%s/%s.service" % (d, n), "w") as f:
                f.write("[Service]\nExecStart=/usr/bin/python3 /opt/aera-gateway/webgate.py --port 8280\n")
        old = dashgate.Config.units
        self.addCleanup(setattr, dashgate.Config, "units", old)
        dashgate.Config.units = d

        def run(cmd, **k):
            out = "ActiveState=failed\nSubState=failed\nNRestarts=5\n" if "webgate-browser.service" in cmd else \
                "ActiveState=active\nActiveEnterTimestampMonotonic=1000000\n"
            return subprocess.CompletedProcess(cmd, 0, out, "")
        found = dashgate.from_systemd(run=run)
        self.assertEqual(found["web"]["browser"], {"state": "failed", "sub": "failed", "restarts": 5})
        st = dashgate.Stats()
        s = [x for x in dashgate.status(st, "", found, None, {})["services"] if x["key"] == "web"][0]
        self.assertEqual(s["browser"]["state"], "failed")
        self.assertIn("browser failed", dashgate.part_services({"gateway": {"now": 1.0}, "services": [s]}))


if __name__ == "__main__":
    unittest.main()
