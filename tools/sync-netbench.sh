#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 AERA | Erez Yaary
# gateway/netbench.py from AERA-Atari (github.com/whomper/AERA-Atari,
# common/tests/netbench/netbench.py), at COMMIT (default: its main), and
# gateway/NETBENCH that commit: NETTEST's protocol, which netgate serves.
# It is common's: change it there, never here (a change made only in this
# copy is lost at the next sync).
#
#   tools/sync-netbench.sh [COMMIT]
set -e
cd "$(dirname "$0")/.."
ref=${1:-main}
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
git clone -q --filter=blob:none --no-checkout https://github.com/whomper/AERA-Atari "$tmp/a"
git -C "$tmp/a" sparse-checkout set --no-cone /common/tests/netbench/netbench.py
git -C "$tmp/a" -c advice.detachedHead=false checkout -q "$ref"
cp "$tmp/a/common/tests/netbench/netbench.py" gateway/netbench.py
git -C "$tmp/a" rev-parse HEAD > gateway/NETBENCH
echo "gateway/netbench.py: AERA-Atari $(cat gateway/NETBENCH)"
