#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 AERA | Erez Yaary
# docs/dashboard.png, docs/configure.png and docs/configure-service.png, the
# README's pictures, made from dashgate's own pages with a made-up Gateway.
#
#   tools/readme-pictures/make.sh      (needs node with playwright, and openssl)
set -e
here=$(cd "$(dirname "$0")" && pwd)
work=$(mktemp -d)
python3 "$here/serve.py" "$here/../../gateway" "$work" 18898 18899 > "$work/serve.log" 2>&1 &
srv=$!
trap 'kill $srv 2>/dev/null; rm -rf "$work"' EXIT
i=0
until grep -q READY "$work/serve.log"; do
  i=$((i + 1)); [ $i -lt 100 ] || { cat "$work/serve.log"; exit 1; }
  sleep 0.1
done
node "$here/shoot.js" 18898 18899 "$here/../../docs"
echo "docs/dashboard.png, docs/configure.png, docs/configure-service.png"
