#!/bin/sh
# Builds the Linux release: the AppImage, the runtime and the build kit, staged from this checkout. Unlike the Windows
# zip, nothing here comes from another platform's build: the Linux package is what Set up needs on a Linux machine
# (the lifter, the SDK sources, the builder, the shader translator), and pkp is compiled by the player from their dump.
#
#   game-build/scripts/make-linux.sh <out dir> <version> [arch]
#
# Needs the launcher's release package in build/launcher (fetch-launcher.sh linux-<arch>), the runtime (PKP_RT_DLL=ON, see
# docs/linux-port.md) and the linux shader harness (tools/shaders, dotnet publish -r linux-<arch>) in build/.
#
# One archive (release_names.rs in the launcher), also left unpacked in <out dir>:
#   Recompia-<v>-linux-<x86_64|aarch64>.tar.gz   Recompia-<v>/ with Recompia.AppImage and the starter under the old name,
#                                                PokopiaLauncher.AppImage (the launcher repository's stub/old-name.sh), so shortcuts of an install
#                                                from before the rename keep working
set -eu
out=${1:?usage: make-linux.sh <out dir> <version> [arch]}
repo=$(cd "$(dirname "$0")/../.." && pwd)
version=${2:?usage: make-linux.sh <out dir> <version> [arch]}
arch=${3:-}
if [ -z "$arch" ]; then
    case "$(uname -m)" in
        aarch64|arm64) arch="arm64" ;;
        *) arch="x64" ;;
    esac
fi
case "$arch" in
    arm64) token="aarch64" ;;
    x64) token="x86_64" ;;
    *) echo "unknown arch $arch (x64 or arm64)" >&2; exit 1 ;;
esac
name="Recompia-$version"
pkg="$out/$name"

rt="$repo/build/rtdll/libpkp_rt.so"
[ -f "$rt" ] || { echo "no runtime at $rt (cmake -DPKP_RT_DLL=ON, target pkp_rt)" >&2; exit 1; }
# the 2.0.1a twin (PKP_GAME_BUILD=201), built into its own dir by the same workflow
rt201="$repo/build/rtdll201/libpkp_rt201.so"
[ -f "$rt201" ] || { echo "no 2.0.1a runtime at $rt201 (cmake -DPKP_RT_DLL=ON -DPKP_GAME_BUILD=201, target pkp_rt)" >&2; exit 1; }
# the co-op runtimes (game-build/world, PKP_RT_DLL=ON), built into a dir of their own too
rtworld="$repo/build/rtworld"
for f in librecompia_server_rt.so librecompia_world_rt.so; do
    [ -f "$rtworld/$f" ] || { echo "no co-op runtime at $rtworld/$f (cmake -S game-build/world -DPKP_RT_DLL=ON)" >&2; exit 1; }
done
launcher="$repo/build/launcher"
[ -f "$launcher/Recompia.AppImage" ] || { echo "no launcher at $launcher (game-build/scripts/fetch-launcher.sh linux-$token build/launcher)" >&2; exit 1; }
harness="$repo/build/harness"
# Existence, not the mode: an uploaded artifact comes back 0644 (modes are not part of the transport), so the copy below is
# made executable instead. A win-x64 publish has spirv_harness.exe and no spirv_harness, which this still catches.
[ -f "$harness/spirv_harness" ] || { echo "no shader harness at $harness (dotnet publish -r linux-$arch)" >&2; exit 1; }

rm -rf "$pkg"
mkdir -p "$pkg/tools/build/sdk" "$pkg/tools/shaders" "$pkg/assets" "$pkg/licenses"

# the launcher as it was released: its program, the starter, tools/pokohex (the save editor) and licenses/launcher
cp -R "$launcher/." "$pkg/"
# the runtime
install -m 755 "$rt" "$pkg/libpkp_rt.so"
install -m 755 "$rt" "$pkg/tools/build/sdk/libpkp_rt.so"
install -m 755 "$rt201" "$pkg/libpkp_rt201.so"
install -m 755 "$rt201" "$pkg/tools/build/sdk/libpkp_rt201.so"
for f in librecompia_server_rt.so librecompia_world_rt.so; do
    install -m 755 "$rtworld/$f" "$pkg/$f"                     # the launcher copies it beside the co-op programs
    install -m 755 "$rtworld/$f" "$pkg/tools/build/sdk/$f"     # pkp_coop.py links the programs against it
done

# the build kit: what pkp_build.py runs from tools/build
for f in pkp_build.py pkp_coop.py dump_hashes.json fetch_dlss.py; do
    cp "$repo/game-build/release_b/$f" "$pkg/tools/build/$f"
done
# the optimized build (pkp_build.py --optimize), with its profile tools when build/pgo-tools/linux-<arch> has them
# (game-build/scripts/build-pgo-tools.sh; the launcher offers the option only with them: gamebuild.rs can_optimize)
mkdir -p "$pkg/tools/build/pgo"
for f in pkp_pgo.py profile_writer.cpp session.nxs; do
    cp "$repo/game-build/release_b/pgo/$f" "$pkg/tools/build/pgo/$f"
done
pgo_tools="$repo/build/pgo-tools/linux-$arch"
if [ -f "$pgo_tools/llvm-profdata" ] && [ -f "$pgo_tools/libclang_rt.profile.a" ]; then
    mkdir -p "$pkg/tools/build/pgo/tools"
    install -m 755 "$pgo_tools/llvm-profdata" "$pkg/tools/build/pgo/tools/llvm-profdata"
    install -m 644 "$pgo_tools/libclang_rt.profile.a" "$pkg/tools/build/pgo/tools/libclang_rt.profile.a"
fi
cp -R "$repo/recomp" "$pkg/tools/build/recomp"
find "$pkg/tools/build/recomp" -name __pycache__ -type d -exec rm -rf {} + 2>/dev/null || true
# what the package ships under tools/build/recomp: pkp_build.py stamps a build by these files only, so a file an older release
# left in an updated install (an update never removes one) does not change the stamp
(cd "$pkg/tools/build/recomp" && find . -type f ! -name '*.pyc' | sed 's|^\./||' | LC_ALL=C sort) > "$pkg/tools/build/recomp.files"
# what the launcher reads about this package: its version, and the shader translator's revision
printf '%s\n' "$version" > "$pkg/tools/build/version.txt"
cp "$repo/tools/shaders/translator_rev.txt" "$pkg/tools/build/"
cp "$repo/game-build/src/pkp_stub.cpp" "$repo/game-build/src/pkp_rt_api.h" "$pkg/tools/build/sdk/"

# the shader pipeline: the corpus extractor and a self-contained publish of the harness (its own .NET runtime)
cp "$repo/tools/shaders/ampere/extract_corpus.py" "$pkg/tools/shaders/"
cp -R "$harness" "$pkg/tools/harness"
chmod +x "$pkg/tools/harness/spirv_harness"   # the launcher runs the apphost itself, so it needs the mode

# what the game reads next to pkp: the keyboard and mouse prompt icons and the shared font (pkp_build.py copies both)
mkdir -p "$pkg/tools/build/sdk/kbm_icons" "$pkg/tools/build/sdk/fonts"
python3 "$repo/tools/kbm_icons.py" >/dev/null
cp "$repo/work/assets/kenney_input_prompts/Keyboard & Mouse/Default/"*.png "$pkg/tools/build/sdk/kbm_icons/"
cp "$repo/runtime/assets/fonts/DejaVuSans.ttf" "$pkg/tools/build/sdk/fonts/"
cp -R "$repo/runtime/assets/prompts" "$pkg/assets/prompts"

# licences and documents
sh "$repo/game-build/scripts/stage-licenses.sh" "$pkg/licenses"
cp "$repo/game-build/release_b/BUNDLED_TOOLS.txt" "$pkg/licenses/"
cp "$repo/LICENSE" "$pkg/LICENSE.txt"
# what RecompLauncher reads at the top of a release (its docs/DEVELOPERS.md): which launcher file to start, the saves to back up
cp "$repo/game-build/release_b/recomplauncher.json" "$pkg/recomplauncher.json"
cp "$repo/CHANGELOG.md" "$pkg/CHANGELOG.txt"
# the README names the launcher file of its archive
readmes() {
    sed -e "s/@VERSION@/$version/g" -e "s/@LAUNCHER@/$2/g" "$repo/game-build/release_b/README.linux.txt" > "$1/README.txt"
}
readmes "$pkg" Recompia.AppImage

# nothing above may have replaced a file of the launcher's
diff -r "$launcher" "$pkg" | grep -v "^Only in $pkg" && { echo "the launcher in the package is not the one released" >&2; exit 1; }
tar -C "$out" -czf "$out/$name-linux-$token.tar.gz" "$name"
echo "built $out/$name-linux-$token.tar.gz"
