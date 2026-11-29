#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 AERA | Erez Yaary
# gateway/updategate.py and its tests from EUpdate (github.com/whomper/EUpdate,
# gate/), at COMMIT (default: EUpdate's main), and gateway/EUPDATE that commit.
# updategate is EUpdate's: change it there, never here (a change made only in
# this copy is lost at the next sync). Sync at each EUpdate commit EUpdate names.
#
#   tools/sync-update.sh [COMMIT]
set -e
cd "$(dirname "$0")/.."
ref=${1:-main}
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
git clone -q --filter=blob:none --no-checkout https://github.com/whomper/EUpdate "$tmp/e"
git -C "$tmp/e" sparse-checkout set --no-cone /gate/updategate.py /gate/test_updategate.py
git -C "$tmp/e" -c advice.detachedHead=false checkout -q "$ref"
cp "$tmp/e/gate/updategate.py" "$tmp/e/gate/test_updategate.py" gateway/
chmod 755 gateway/updategate.py
git -C "$tmp/e" rev-parse HEAD > gateway/EUPDATE
echo "gateway/updategate.py: EUpdate $(cat gateway/EUPDATE)"
