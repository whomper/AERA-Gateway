# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 AERA | Erez Yaary
"""The dashboard's Storage section (decided 19 Dec 2026, after a Pi's disk
filled): the free space of the disks, with a warning, and what each service
keeps where and how much, and whether it cleans itself. Sizes and paths
only, never a name or a word from a file. Measured with `du` at the lowest
CPU and disk priority, one folder at a time, at most once an hour and only
while the dashboard is looked at; the answers are kept in memory.

Standard Python 3 only."""

import os
import re
import subprocess
import threading
import time

WARN, BAD = 85, 95                   # percent full: the amber banner, the red one
EVERY = 3600                         # seconds between two measurings while the page is looked at
IDLE = 7200                          # seconds without a view: the measuring stops being refreshed
LIMIT = 900                          # seconds one folder may take


def mount_of(path, ismount=os.path.ismount):
    """the mount point the path is on"""
    path = os.path.abspath(path)
    while path != "/" and not ismount(path):
        path = os.path.dirname(path)
    return path


def disk_names(rows, disks, dev_of=lambda p: os.stat(p).st_dev):
    """each disk's "names": what the Gateway keeps on it, by the table's own words, in the table's order (decided
    2 Jan 2027: the disk's numbers are the whole disk's, so its heading says what is on it); the Gateway's code and
    Jellyfin's folders don't count"""
    def name(r):
        label = r["label"]
        for prefix in ("ftp \u00b7 media ", "ftp \u00b7 "):
            if label.startswith(prefix):
                label = label[len(prefix):]
                break
        return label[:1].upper() + label[1:]
    by_dev = {}
    for r in rows:
        if r["key"] in ("rest", "other"):
            continue
        for p in r["paths"][:1]:
            try:
                by_dev.setdefault(dev_of(p), []).append(name(r))
            except OSError:
                pass
    for d in disks:
        try:
            d["names"] = by_dev.get(dev_of(d["path"]), [])
        except OSError:
            d["names"] = []
    return disks


def disks(paths, statvfs=os.statvfs):
    """[{"mount", "total", "free", "pct"}] of the disks these paths are on (the first of each)"""
    seen, out = set(), []
    for p in paths:
        try:
            st = statvfs(p)
            dev = os.stat(p).st_dev
        except OSError:
            continue
        if dev in seen:
            continue
        seen.add(dev)
        total, free = st.f_blocks * st.f_frsize, st.f_bavail * st.f_frsize
        if total:
            out.append({"path": p, "mount": mount_of(p), "total": total, "free": free,
                        "pct": round((total - free) * 100 / total)})
    return out


def level(pct):
    return "bad" if pct >= BAD else "warn" if pct >= WARN else "ok"


def du(path, run=subprocess.run):
    """bytes under path (hard links once, other file systems not entered), or None"""
    try:
        r = run(["nice", "-n", "19", "ionice", "-c", "3", "du", "-sxb", path], capture_output=True, text=True,
                timeout=LIMIT)
    except (OSError, subprocess.SubprocessError):
        return None
    m = re.match(r"(\d+)\s", r.stdout or "")
    return int(m.group(1)) if m else None


def arg(args, name, default=None):
    """the value of --name in a unit's arguments"""
    args = args or []
    for i, a in enumerate(args):
        if a == name and i + 1 < len(args):
            return args[i + 1]
        if a.startswith(name + "="):
            return a.split("=", 1)[1]
    return default


def plan(found, shares=None, exists=os.path.exists):
    """the folders to show: [{"key", "label", "paths": [...], "note", "grows"}] for the services installed here
    (a path that isn't there is left out; shares: (Time Machine's folder and GB or None, {media name: folder}))"""
    rows = []

    def add(key, label, paths, note, grows=False):
        paths = [p for p in paths if p and exists(p)]
        if paths:
            rows.append({"key": key, "label": label, "paths": paths, "note": note, "grows": grows})
    tm, media = shares or (None, {})
    if "backup" in found:
        store = arg(found["backup"].get("args"), "--store", "/var/lib/backupgate")
        reserve = arg(found["backup"].get("args"), "--reserve", "1024")
        add("backup", "backup", [store],
            "keeps up to the Versions number set in EBackup (5 by default) of each set; writes stop when %s MB are "
            "left; a set no longer backed up is never pruned" % reserve, grows=True)
    if tm:
        add("ftp", "ftp \u00b7 Time Machine", [tm[0]],
            "a Mac's backups, capped at %d GB" % tm[1] if tm[1] else
            "a Mac's backups, with no cap (set one: install ftp --timemachine-size GB)", grows=not tm[1])
    for name, folder in sorted(media.items()):
        add("ftp", "ftp \u00b7 media " + name, [folder], "your own files", grows=False)
    if "ftp" in found:
        lib = arg(found["ftp"].get("args"), "--library")
        if lib:
            add("ftp", "ftp \u00b7 Library", [lib], "your documents; its cache is capped at 1 GB and its trash is "
                "emptied after 90 days")
    if "translate" in found:
        add("translate", "translate", ["/opt/translategate", "/var/lib/translategate"],
            "the engine and its models: fixed once installed")
    if "web" in found:
        add("web", "web", ["/var/lib/webgate"], "the browser's profile; its cache is capped (256 MB) and swept at "
            "every start")
    if "pdf" in found:
        add("pdf", "pdf", ["/var/lib/aera-word"], "LibreOffice's profile: fixed")
    if "video" in found:
        add("video", "video", ["/opt/videogate", "/var/lib/videogate"],
            "yt-dlp and Deno, replaced on each update; no videos kept")
    if "chat" in found:
        add("chat", "chat", ["/var/lib/chatgate", "/var/lib/chat-signal"],
            "the messages kept from the link on (the last 10,000) and signal-cli's keys: kept by an update and a remove")
    add("logs", "logs", ["/var/log/journal"], "journald, capped at 200 MB (set by the Gateway)")
    rest = ["/opt/aera-gateway", "/opt/claude-st", "/var/lib/dashgate", "/var/lib/netgate", "/var/lib/eftpgate",
            "/var/lib/claude-st"]
    add("rest", "the rest", rest, "code, settings and the Library's index: small")
    add("other", "Jellyfin (not the Gateway's)", ["/var/lib/jellyfin"], "not the Gateway's")
    return rows


class Meter:
    """the measuring, in a thread of its own, started by the first look at the page"""

    def __init__(self, measure=du, now=time.time):
        self.measure, self.now = measure, now
        self.lock = threading.Lock()
        self.rows, self.sizes = [], {}
        self.at = None               # when the last full measuring ended
        self.busy = False
        self.looked = 0.0

    def look(self, rows):
        """the page was looked at: measured now if never, or if an hour has passed"""
        t = self.now()
        with self.lock:
            self.looked = t
            self.rows = rows
            if self.busy or (self.at is not None and t - self.at < EVERY):
                return
            self.busy = True
        threading.Thread(target=self.run, args=(rows,), name="storage-measure", daemon=True).start()

    def run(self, rows):
        try:
            sizes = {}
            for r in rows:
                got = [self.measure(p) for p in r["paths"]]
                sizes[r["label"]] = sum(g for g in got if g) if any(g is not None for g in got) else None
                with self.lock:
                    self.sizes[r["label"]] = sizes[r["label"]]
            with self.lock:
                self.at = self.now()
        finally:
            with self.lock:
                self.busy = False

    def answer(self, rows):
        """(row, bytes or None) of each row, and when it was measured (None: not yet), and whether it is under way"""
        with self.lock:
            return [(r, self.sizes.get(r["label"])) for r in rows], self.at, self.busy


def worst(ds):
    return max((d["pct"] for d in ds), default=0)


def banner(ds, reserve_mb=None):
    """the warning's words for the fullest disk, or "" """
    if not ds:
        return ""
    d = max(ds, key=lambda x: x["pct"])
    if d["pct"] < WARN:
        return ""
    gb = lambda n: "%.1f GB" % (n / (1 << 30))        # noqa: E731
    text = "The disk is %d%% full: %s free of %s." % (d["pct"], gb(d["free"]), gb(d["total"]))
    if reserve_mb:
        text += " Backups stop when %s MB are left." % reserve_mb
    return text

