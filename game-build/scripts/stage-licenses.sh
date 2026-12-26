#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Fills a release package's licenses/ folder: the licence text of every component (tools/release/licenses, tools/shaders/licenses),
# and the project's own notices. The launcher's are in its release package (licenses/launcher). The Linux and macOS package scripts call
# it; make-release.ps1 does the same for the Windows zip.
#
#   game-build/scripts/stage-licenses.sh <licenses dir>
set -eu
dest=${1:?usage: stage-licenses.sh <licenses dir>}
repo=$(cd "$(dirname "$0")/../.." && pwd)
mkdir -p "$dest"
cp "$repo"/tools/release/licenses/* "$dest/"
cp "$repo"/tools/shaders/licenses/* "$dest/"
cp "$repo/runtime/THIRD_PARTY_NOTICES.md" "$dest/THIRD_PARTY_NOTICES.md"
cp "$repo/recomp/THIRD_PARTY.md" "$dest/THIRD_PARTY_RECOMP.md"
cp "$repo/CREDITS.md" "$dest/CREDITS.md"
