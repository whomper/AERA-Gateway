#!/usr/bin/python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 AERA | Erez Yaary
"""What the computer itself says of its health, for the dashboard's health line
(decided 19 Dec 2026, after a failing SD card damaged a Pi's programs): run
every half hour by a root timer of the dashboard's (aera-health), because the
kernel's log and the disks' own reports need more than dashgate, which stays
an ordinary user. It writes one small file of counts and words, never a path,
a file name or a line of the log, into a folder of root's that dashgate only
reads (/var/lib/aera-health: dashgate's own folder would let it plant a link
where root writes):

    {"at": 1766000000, "sd": 3, "fs": 0, "throttled": {"now": false, "was": true},
     "smart": [{"device": "sda", "ok": true}], "days": 7}

  sd   the kernel's stalls and errors of the SD card or its controller (mmc) in the last 7 days
  fs   file-system and I/O errors in the same time (EXT4-fs errors, Buffer I/O error, I/O error)
  throttled   the Pi's own flags: under-voltage now / since it started
  smart       smartmontools' overall verdict of each disk it can read (an SD card has none)

Standard Python 3 only; smartctl and vcgencmd only if they are there."""

import json
import os
import re
import subprocess
import sys
import time

DAYS = 7
OUT = "/var/lib/aera-health/health.json"        # root's folder (StateDirectory): dashgate only reads it

SD = re.compile(r"mmc\d|mmcblk|mmc_rescan|mmc_blk", re.I)
SD_BAD = re.compile(r"timeout|timed out|error|blocked for more than|stuck|reset|CRC|retry|failed", re.I)
FS = re.compile(r"EXT4-fs.*error|EXT4-fs error|Buffer I/O error|blk_update_request: I/O error|I/O error, dev|"
                r"FAT-fs.*error|critical medium error|ext4_.*: .*(corrupt|checksum)", re.I)


def run(cmd, timeout=60):
    try:
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=timeout)
    except (OSError, subprocess.SubprocessError):
        return None
    return r.stdout


def kernel(text):
    """(sd, fs): the lines that are the SD card's trouble, and the file system's or the disk's"""
    sd = fs = 0
    for line in (text or "").splitlines():
        if FS.search(line):
            fs += 1
        elif SD.search(line) and SD_BAD.search(line):
            sd += 1
    return sd, fs


def throttled(text):
    """{"now": bool, "was": bool} of under-voltage from `vcgencmd get_throttled` ("throttled=0x50005"), or None"""
    m = re.search(r"0x([0-9a-fA-F]+)", text or "")
    if not m:
        return None
    n = int(m.group(1), 16)
    return {"now": bool(n & 0x1), "was": bool(n & 0x10000)}


def smart(scan, ask):
    """[{"device", "ok"}]: smartctl --scan's devices and what `smartctl -H` says of each (ask(args) -> its output)"""
    out = []
    for line in (scan or "").splitlines():
        m = re.match(r"(/dev/\S+)\s+(?:-d\s+(\S+))?", line)
        if not m:
            continue
        dev = m.group(1)
        text = ask([dev] + (["-d", m.group(2)] if m.group(2) else []))
        if not text:
            continue
        ok = re.search(r"overall-health self-assessment test result:\s*PASSED|SMART Health Status:\s*OK", text)
        bad = re.search(r"overall-health self-assessment test result:\s*FAILED|SMART Health Status:\s*(?!OK)\S+", text)
        if ok or bad:
            out.append({"device": os.path.basename(dev), "ok": bool(ok) and not bad})
    return out


def collect(now=None, ask_run=run):
    now = time.time() if now is None else now
    sd, fs = kernel(ask_run(["journalctl", "-k", "--no-pager", "-q", "--since", "%d days ago" % DAYS]))
    out = {"at": int(now), "days": DAYS, "sd": sd, "fs": fs}
    t = throttled(ask_run(["vcgencmd", "get_throttled"], 10))
    if t:
        out["throttled"] = t
    scan = ask_run(["smartctl", "--scan"], 20)
    if scan:
        out["smart"] = smart(scan, lambda args: ask_run(["smartctl", "-H"] + args, 30))
    return out


def write(path, data):
    """the report, whole or not at all, owned by whoever runs this (root) and readable by all: counts and words only.
    The folder is root's, so nobody else can put a link where this writes; a link there is refused all the same"""
    tmp = path + ".tmp"
    os.makedirs(os.path.dirname(path), exist_ok=True)
    try:
        os.unlink(tmp)
    except FileNotFoundError:
        pass
    fd = os.open(tmp, os.O_WRONLY | os.O_CREAT | os.O_EXCL | getattr(os, "O_NOFOLLOW", 0), 0o644)
    with os.fdopen(fd, "w") as f:
        json.dump(data, f, separators=(",", ":"))
    os.chmod(tmp, 0o644)
    os.replace(tmp, path)


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    out = argv[argv.index("--out") + 1] if "--out" in argv and argv.index("--out") + 1 < len(argv) else OUT
    data = collect()
    write(out, data)
    print("healthcheck: sd %d, fs %d, %d disk%s" % (data["sd"], data["fs"], len(data.get("smart", [])),
                                                    "" if len(data.get("smart", [])) == 1 else "s"))
    return 0


if __name__ == "__main__":
    sys.exit(main())
