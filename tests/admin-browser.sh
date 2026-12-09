#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 AERA | Erez Yaary
# dashgate's admin pages through a real headless Chromium (Playwright),
# over HTTPS: signing in, a log, a change, a restart and signing out, and
# that dashadmin was asked exactly that (decided 29 Nov 2026, after 1.63's
# sign-in that no browser could pass).
#
#   tests/admin-browser.sh        (needs node with playwright, and openssl)
set -e
here=$(cd "$(dirname "$0")" && pwd)
work=$(mktemp -d)
port=18889
python3 "$here/admin-browser/serve.py" "$here/../gateway" "$work" "$port" > "$work/serve.log" 2>&1 &
srv=$!
trap 'kill $srv 2>/dev/null; rm -rf "$work"' EXIT
i=0
until grep -q READY "$work/serve.log"; do
  i=$((i + 1)); [ $i -lt 100 ] || { cat "$work/serve.log"; echo "FAIL: dashgate didn't start" >&2; exit 1; }
  sleep 0.1
done
node "$here/admin-browser/browse.js" "$port"
python3 - "$work/asked.jsonl" <<'PY'
import json, sys
asked = [json.loads(l) for l in open(sys.argv[1])]
kinds = [(a["do"], a.get("key"), a.get("allow")) for a in asked if a["do"] != "auto"]
autos = [a["every"] for a in asked if a["do"] == "auto"]
assert ("set", "web", ["192.168.1.60", "192.168.1.61"]) in kinds, kinds
assert ("restart", "web", None) in kinds, kinds
assert all(k == "web" for _, k, _ in kinds), kinds
assert autos == [12], autos
print("ok: dashadmin asked to set the automatic update, log, change and restart webgate, and nothing else")
PY
! grep -q "tea at four" "$work/serve.log" || { echo "FAIL: the password is in dashgate's log" >&2; exit 1; }
