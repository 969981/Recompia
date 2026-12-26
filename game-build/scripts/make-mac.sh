#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Builds the macOS release: a zip whose root is Recompia-<version>/ holding the launcher binary Recompia, the payload
# make-payload.sh staged and the runtime dylib. No .app and no signature: the player unpacks the zip anywhere and starts the
# launcher from there, as on Windows and Linux, and the note in the zip walks them through the one-time Open Anyway macOS asks
# for. The package ships no game code: Set up lifts and compiles pkp from the player's own dump.
#
# One zip (release_names.rs in the launcher), in <out dir>:
#   Recompia-<v>-macos-aarch64.zip     Recompia-<v>/ with Recompia and the starter under the old name, PokopiaLauncher
#                                      (the launcher repository's stub/old-name.sh), so shortcuts of an install from before the rename keep working
#
#   game-build/scripts/make-mac.sh <launcher dir> <payload dir> <version> <out dir>
#
# Needs the launcher's release package (fetch-launcher.sh macos-aarch64 <launcher dir>) and the runtime dylib (PKP_RT_DLL=ON, docs/macos-port.md).
set -eu
usage="usage: make-mac.sh <launcher dir> <payload dir> <version> <out dir>"
launcher=$(cd "${1:?$usage}" && pwd)
payload=$(cd "${2:?$usage}" && pwd)
version=${3:?$usage}
mkdir -p "${4:?$usage}"
out=$(cd "$4" && pwd)
repo=$(cd "$(dirname "$0")/../.." && pwd)
name="Recompia-$version"

[ -x "$launcher/Recompia" ] || { echo "no launcher at $launcher (game-build/scripts/fetch-launcher.sh macos-aarch64 $launcher)" >&2; exit 1; }
[ -d "$payload/tools/build" ] || { echo "no payload at $payload (game-build/scripts/make-payload.sh)" >&2; exit 1; }
[ -f "$repo/work/build/rtb/libpkp_rt.dylib" ] || { echo "no runtime dylib at work/build/rtb (cmake --build --target pkp_rt)" >&2; exit 1; }
[ -f "$repo/work/build/rtb201/libpkp_rt201.dylib" ] || { echo "no 2.0.1a runtime dylib at work/build/rtb201 (-DPKP_GAME_BUILD=201, target pkp_rt)" >&2; exit 1; }

# The layout the launcher expects (paths::exe_dir): tools/ next to the binary, and the runtime dylib twice — beside the binary,
# as pkp_rt.dll sits beside Recompia.exe on Windows, and in tools/build/sdk, which is where Set up copies it from into the
# game folder.
stage=$(mktemp -d)
root="$stage/$name"
mkdir -p "$root/tools/build/sdk"
cp -R "$payload/." "$root/"
# the launcher as it was released: its program, the starter, tools/pokohex (the save editor) and licenses/launcher
cp -R "$launcher/." "$root/"
# what the launcher reads about this package: its version, and the shader translator's revision
printf '%s\n' "$version" > "$root/tools/build/version.txt"
cp "$repo/tools/shaders/translator_rev.txt" "$root/tools/build/"
# The launcher runs the apphost itself (host.rs: apphost.is_file() -> command(&apphost)), and a payload that came back through
# an artifact has no mode: without this the shipped zip carries tools/harness/spirv_harness as 0644 and Set up fails EACCES.
chmod +x "$root/tools/harness/spirv_harness"
cp "$repo/work/build/rtb/libpkp_rt.dylib" "$root/libpkp_rt.dylib"
cp "$repo/work/build/rtb/libpkp_rt.dylib" "$root/tools/build/sdk/libpkp_rt.dylib"
# the 2.0.1a twin (PKP_GAME_BUILD=201), same two places
cp "$repo/work/build/rtb201/libpkp_rt201.dylib" "$root/libpkp_rt201.dylib"
cp "$repo/work/build/rtb201/libpkp_rt201.dylib" "$root/tools/build/sdk/libpkp_rt201.dylib"
# the build kit's pgo folder, as in the Windows and Linux packages: pkp_build.py loads pkp_pgo.py from it. No profile tools
# (pgo/tools) here, so the launcher does not offer the optimized build on macOS (gamebuild.rs can_optimize)
mkdir -p "$root/tools/build/pgo"
for f in pkp_pgo.py profile_writer.cpp session.nxs; do
    cp "$repo/game-build/release_b/pgo/$f" "$root/tools/build/pgo/$f"
done
# The fetched per-machine tools (python-build-standalone, lz4, capstone) belong to a game folder: Set up fetches them there. A
# payload that came back from a build machine that ran the launcher carries one under tools/macos; in the release it is 78 MB
# that nothing reads (tools_dir_for() is the game folder). Bytecode caches are build leftovers as well.
rm -rf "$root/tools/macos"
find "$root" -name __pycache__ -type d -prune -exec rm -rf {} + 2>/dev/null || true
# the licence texts and notices the README promises, with the root licence
sh "$repo/game-build/scripts/stage-licenses.sh" "$root/licenses"
cp "$repo/LICENSE" "$root/LICENSE.txt"
# what RecompLauncher reads at the top of a release (its docs/DEVELOPERS.md): which launcher file to start, the saves to back up
cp "$repo/game-build/release_b/recomplauncher.json" "$root/recomplauncher.json"
# An artifact round trip leaves com.apple.provenance on the files; harmless, but no reason to ship it.
xattr -cr "$root" 2>/dev/null || true

# the note names the launcher file and folder of its zip
note() {
    cat > "$1/How to open Recompia.txt" <<TXT
Recompia is not notarized by Apple, so macOS refuses to open it the first time. This is expected.

1. Unpack the zip anywhere you like (the folder can stay where it is; nothing is installed).
2. Start $2 once and let macOS say it cannot be opened. Close that dialog.
3. Open System Settings, Privacy and Security, and scroll down to the Security section.
   There is a line about $2 being blocked: press "Open Anyway", then "Open".
4. From then on it opens like any other program.

On macOS 14 and older you can also right-click $2, choose Open, and confirm.

If System Settings shows no such line, remove the download flag in Terminal instead:

   xattr -dr com.apple.quarantine /path/to/$3

Licences: LICENSE.txt and the licenses folder.

The folder is the whole release: the launcher, tools/ (the lifter, the SDK and the shader translator), and libpkp_rt.dylib. A
game folder is made by the launcher's Set up from your own dump; no game code is shipped here.
TXT
}
note "$root" Recompia "$name"

# nothing above may have replaced a file of the launcher's
diff -r "$launcher" "$root" | grep -v "^Only in $root" && { echo "the launcher in the package is not the one released" >&2; exit 1; }
zip="$out/$name-macos-aarch64.zip"
rm -f "$zip"
ditto -c -k --sequesterRsrc --keepParent "$root" "$zip"
rm -rf "$stage"
echo "built $zip"
