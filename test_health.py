# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 AERA | Erez Yaary
"""The health line (19 Dec 2026): healthcheck.py's counts and the dashboard's words."""
import json
import os
import shutil
import tempfile
import unittest

import dashgate
import healthcheck as hc

KERNEL = """\
Dec 18 22:31:02 pi kernel: INFO: task mmc_rescan:123 blocked for more than 120 seconds.
Dec 18 23:22:40 pi kernel: mmc0: timeout waiting for hardware interrupt.
Dec 18 23:38:11 pi kernel: mmcblk0: error -110 sending status command, retrying
Dec 19 00:01:01 pi kernel: EXT4-fs error (device mmcblk0p2): ext4_lookup:1855: inode #1234: comm x: iget: checksum invalid
Dec 19 00:02:02 pi kernel: Buffer I/O error on dev mmcblk0p2, logical block 5, async page read
Dec 19 00:03:00 pi kernel: usb 1-1: new high-speed USB device number 4
Dec 19 00:04:00 pi kernel: mmc0: new high speed SDHC card at address 0001
"""


class CollectTest(unittest.TestCase):
    def test_kernel_lines_are_counted_never_kept(self):
        self.assertEqual(hc.kernel(KERNEL), (3, 2))        # (the new card line and the USB one say nothing wrong)
        self.assertEqual(hc.kernel(""), (0, 0))
        self.assertEqual(hc.kernel(None), (0, 0))

    def test_throttled(self):
        self.assertEqual(hc.throttled("throttled=0x50005\n"), {"now": True, "was": True})
        self.assertEqual(hc.throttled("throttled=0x0\n"), {"now": False, "was": False})
        self.assertEqual(hc.throttled("throttled=0x50000"), {"now": False, "was": True})
        self.assertIsNone(hc.throttled("error"))
        self.assertIsNone(hc.throttled(None))

    def test_smart(self):
        scan = "/dev/sda -d sat # /dev/sda [SAT], ATA device\n/dev/sdb -d sat # x\n"
        said = {"/dev/sda": "SMART overall-health self-assessment test result: PASSED\n",
                "/dev/sdb": "SMART overall-health self-assessment test result: FAILED!\n"}
        got = hc.smart(scan, lambda args: said.get(args[0]))
        self.assertEqual(got, [{"device": "sda", "ok": True}, {"device": "sdb", "ok": False}])
        self.assertEqual(hc.smart("/dev/sdc -d scsi # x\n", lambda args: "Unsupported device\n"), [])
        self.assertEqual(hc.smart(None, lambda args: ""), [])

    def test_collect_and_write(self):
        def ask(cmd, timeout=60):
            if cmd[0] == "journalctl":
                self.assertIn("7 days ago", cmd)
                return KERNEL
            if cmd[0] == "vcgencmd":
                return "throttled=0x10000\n"
            if cmd[:2] == ["smartctl", "--scan"]:
                return "/dev/sda -d sat # x\n"
            return "SMART overall-health self-assessment test result: PASSED\n"
        data = hc.collect(now=1766000000.0, ask_run=ask)
        self.assertEqual(data, {"at": 1766000000, "days": 7, "sd": 3, "fs": 2,
                                "throttled": {"now": False, "was": True}, "smart": [{"device": "sda", "ok": True}]})
        d = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, d, True)
        out = os.path.join(d, "x", "health.json")
        hc.write(out, data)
        with open(out) as f:
            self.assertEqual(json.load(f), data)
        self.assertEqual(os.stat(out).st_mode & 0o777, 0o644)
        # nothing there: the counts alone
        data = hc.collect(now=1.0, ask_run=lambda cmd, timeout=60: None)
        self.assertEqual(data, {"at": 1, "days": 7, "sd": 0, "fs": 0})


class SafetyTest(unittest.TestCase):
    def test_a_planted_link_is_not_followed(self):
        """root writes the report: a link left where it writes must not take it anywhere else"""
        d = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, d, True)
        victim = os.path.join(d, "victim")
        with open(victim, "w") as f:
            f.write("precious")
        out = os.path.join(d, "health.json")
        os.symlink(victim, out + ".tmp")
        hc.write(out, {"at": 1})
        with open(victim) as f:
            self.assertEqual(f.read(), "precious")
        with open(out) as f:
            self.assertEqual(json.load(f), {"at": 1})
        self.assertFalse(os.path.islink(out))

    def test_the_report_has_only_counts_and_words(self):
        data = hc.collect(now=1.0, ask_run=lambda cmd, timeout=60: "mmc0: timeout\n/dev/secret/path\n")
        self.assertTrue(set(data) <= {"at", "days", "sd", "fs", "throttled", "smart"}, data)
        self.assertNotIn("secret", json.dumps(data))


class LineTest(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, self.dir, True)
        self.old = dashgate.Config.health
        dashgate.Config.health = os.path.join(self.dir, "health.json")
        self.addCleanup(setattr, dashgate.Config, "health", self.old)

    def report(self, **k):
        rep = {"at": 1000, "days": 7, "sd": 0, "fs": 0}
        rep.update(k)
        with open(dashgate.Config.health, "w") as f:
            json.dump(rep, f)

    def test_nothing_known_nothing_said(self):
        self.assertIsNone(dashgate.health_of({}, now=1000))

    def test_clean_is_one_green_line(self):
        self.report(smart=[{"device": "sda", "ok": True}])
        got = dashgate.health_of({}, now=1100)
        self.assertEqual([x["level"] for x in got], ["ok"])
        self.assertIn("no disk errors in the kernel's log for 7 days, sda healthy", got[0]["text"])

    def test_trouble_in_words(self):
        self.report(sd=3, fs=2, throttled={"now": False, "was": True}, smart=[{"device": "sdb", "ok": False}])
        got = dashgate.health_of({}, now=1100)
        by = {x["text"].split(" ")[0] + " " + x["text"].split(" ")[1]: x for x in got}
        texts = " | ".join(x["text"] for x in got)
        self.assertIn("The kernel reports 2 file-system or disk errors in the last 7 days: back up now", texts)
        self.assertIn("3 SD-card stalls or errors in the last 7 days. Back up, then replace the card", texts)
        self.assertIn("under-voltage since it started", texts)
        self.assertIn("Disk sdb reports that it is failing (SMART): back up now.", texts)
        self.assertEqual(sorted({x["level"] for x in got}), ["bad", "warn"])
        self.assertTrue(by)
        self.report(sd=12)
        self.assertEqual(dashgate.health_of({}, now=1100)[0]["level"], "bad")

    def test_old_report_and_restarting_services(self):
        self.report()
        got = dashgate.health_of({"video": {"state": "running", "restarts": 12}, "web": {"state": "stopped",
                                                                                          "restarts": 5},
                                  "dav": {"state": "running", "restarts": 1}}, now=1000 + 3 * 3600)
        texts = " | ".join(x["text"] for x in got)
        self.assertIn("more than 2 hours old", texts)
        self.assertIn("videogate has restarted 12 times since it started.", texts)
        self.assertIn("webgate stopped after 5 restarts.", texts)
        self.assertNotIn("ecalgate", texts)

    def test_the_part(self):
        self.assertIn("hidden", dashgate.part_health({}))
        html = dashgate.part_health({"health": [{"level": "bad", "text": "Disk sda <b>"}, {"level": "ok", "text": "fine"}]})
        self.assertIn('class="card pad health bad"', html)
        self.assertIn('<li class="hl bad">Disk sda &lt;b&gt;</li>', html)


if __name__ == "__main__":
    unittest.main()
