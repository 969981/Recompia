#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Gets the launcher a release package carries: the newest release of https://github.com/Dittobyte/launcher, checked against its
# checksums. The launcher has its own version there and updates itself from there; nothing in this repository names a version of it.
#
#   game-build/scripts/fetch-launcher.sh <platform> <out dir>   unpacks the package for windows-x64, linux-x86_64, linux-aarch64 or
#                                                               macos-aarch64 into <out dir> (emptied first): the launcher, the
#                                                               starter under its old name, tools/pokohex/ (the save editor) and licenses/launcher/
#   game-build/scripts/fetch-launcher.sh --tag                  prints the newest release's tag
#
# LAUNCHER_TAG: take this release instead (release.yml: every package of a run carries the same one).
set -eu
repo=https://github.com/Dittobyte/launcher
get() { curl -fsSL --retry 5 --retry-delay 3 "$@"; }

tag=${LAUNCHER_TAG:-}
if [ -z "$tag" ]; then
    # the page of the newest release redirects to its tag; no GitHub API, so no request limit
    tag=$(get -o /dev/null -w '%{url_effective}' "$repo/releases/latest" | sed -n 's|.*/releases/tag/||p')
fi
case "$tag" in
    v[0-9]*.[0-9]*.[0-9]*) ;;
    *) echo "::error::$repo has no release to take the launcher from: run its Release workflow with a version first" >&2; exit 1 ;;
esac
[ "${1:-}" = --tag ] && { echo "$tag"; exit 0; }

platform=${1:?usage: fetch-launcher.sh <platform> <out dir>}
out=${2:?usage: fetch-launcher.sh <platform> <out dir>}
case "$platform" in
    windows-x64|macos-aarch64) ext=zip ;;
    linux-x86_64|linux-aarch64) ext=tar.gz ;;
    *) echo "unknown platform $platform" >&2; exit 1 ;;
esac
name="Dittobyte-Launcher-${tag#v}"
file="$name-$platform.$ext"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
# to standard output: a Windows curl does not know the shell's /tmp
get "$repo/releases/download/$tag/SHA256SUMS.txt" > "$tmp/sums"
get "$repo/releases/download/$tag/$file" > "$tmp/$file"
want=$(tr -d '\r' < "$tmp/sums" | awk -v f="*$file" '$2 == f { print $1 }')
have=$( (sha256sum "$tmp/$file" 2>/dev/null || shasum -a 256 "$tmp/$file") | cut -d' ' -f1)
[ -n "$want" ] && [ "$want" = "$have" ] || { echo "::error::$file does not match the checksum of $tag" >&2; exit 1; }

mkdir "$tmp/x"
case "$(uname -s)-$ext" in
    # Windows: its own tar reads zip files. Git's shell on GitHub's machines has no unzip, and Git's tar reads no zip
    MINGW*-zip|MSYS*-zip) "$(cygpath -u "$SYSTEMROOT")/System32/tar.exe" -xf "$(cygpath -w "$tmp/$file")" -C "$(cygpath -w "$tmp/x")" ;;
    *-zip) unzip -q "$tmp/$file" -d "$tmp/x" ;;
    *) tar -xzf - -C "$tmp/x" < "$tmp/$file" ;;
esac
[ -d "$tmp/x/$name/licenses/launcher" ] || { echo "::error::$file is not laid out as expected" >&2; exit 1; }
rm -rf "$out"
mkdir -p "$out"
cp -R "$tmp/x/$name/." "$out/"
echo "launcher ${tag#v} ($platform) is in $out"
