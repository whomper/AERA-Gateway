#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright (C) 2026 AERA | Erez Yaary
# gateway/videogate.py, aeravid.c and test_videogate.py from EVideo
# (github.com/whomper/EVideo, video/), at COMMIT (default: EVideo's main),
# and gateway/EVIDEO that commit. They are EVideo's: change them there,
# never here (a change made only in this copy is lost at the next sync).
# Sync at each EVideo commit EVideo names.
#
#   tools/sync-video.sh [COMMIT]
set -e
cd "$(dirname "$0")/.."
ref=${1:-main}
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
git clone -q --filter=blob:none --no-checkout https://github.com/whomper/EVideo "$tmp/e"
git -C "$tmp/e" sparse-checkout set --no-cone /video/videogate.py /video/aeravid.c /video/test_videogate.py
git -C "$tmp/e" -c advice.detachedHead=false checkout -q "$ref"
cp "$tmp/e/video/videogate.py" "$tmp/e/video/aeravid.c" "$tmp/e/video/test_videogate.py" gateway/
chmod 755 gateway/videogate.py
git -C "$tmp/e" rev-parse HEAD > gateway/EVIDEO
echo "gateway/videogate.py: EVideo $(cat gateway/EVIDEO)"
