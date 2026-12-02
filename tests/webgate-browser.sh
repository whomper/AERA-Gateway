#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 AERA | Erez Yaary
# webgate and webgate-ext through a real headless Chromium (Playwright):
# EWeb's cookies handed over with a snapshot reach only that page, never
# Cloudflare's, never stay in the browser, never in the log (decided
# 2 Dec 2026).
#
#   tests/webgate-browser.sh      (needs node with playwright; uses 127.0.0.1:8281)
set -e
here=$(cd "$(dirname "$0")" && pwd)
work=$(mktemp -d)
port=18280
site=18099
python3 "$here/webgate-browser/serve.py" "$here/../gateway" "$work" "$port" "$site" > "$work/serve.log" 2>&1 &
srv=$!
trap 'kill $srv 2>/dev/null; rm -rf "$work"' EXIT
i=0
until grep -q READY "$work/serve.log"; do
  i=$((i + 1)); [ $i -lt 100 ] || { cat "$work/serve.log"; echo "FAIL: webgate didn't start" >&2; exit 1; }
  sleep 0.1
done
node "$here/webgate-browser/browse.js" "$work/profile" "$port" "$site"
grep -q "snapshot" "$work/serve.log" || { cat "$work/serve.log"; echo "FAIL: webgate logged no snapshot" >&2; exit 1; }
! grep -q "tea-at-four\|member" "$work/serve.log" || { echo "FAIL: a cookie is in webgate's log" >&2; exit 1; }
echo "ok: webgate's log names no cookie"
