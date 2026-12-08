#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 AERA | Erez Yaary
# AERA-Gateway's tools/sync-backup.sh (kept in EBackup's gate/ for the
# hand-over; AERA-Gateway's session copies it to its tools/):
# gateway/backupgate.py and test_backupgate.py from EBackup
# (github.com/whomper/EBackup, gate/), at COMMIT (default: EBackup's main),
# and gateway/EBACKUP that commit. They are EBackup's: change them there,
# never here (a change made only in this copy is lost at the next sync).
# Sync at each EBackup commit EBackup names.
#
#   tools/sync-backup.sh [COMMIT]
set -e
cd "$(dirname "$0")/.."
ref=${1:-main}
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
git clone -q --filter=blob:none --no-checkout https://github.com/whomper/EBackup "$tmp/e"
git -C "$tmp/e" sparse-checkout set --no-cone /gate/backupgate.py /gate/test_backupgate.py
git -C "$tmp/e" -c advice.detachedHead=false checkout -q "$ref"
cp "$tmp/e/gate/backupgate.py" "$tmp/e/gate/test_backupgate.py" gateway/
chmod 755 gateway/backupgate.py
git -C "$tmp/e" rev-parse HEAD > gateway/EBACKUP
echo "gateway/backupgate.py: EBackup $(cat gateway/EBACKUP)"
