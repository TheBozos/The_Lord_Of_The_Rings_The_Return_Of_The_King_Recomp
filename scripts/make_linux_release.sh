#!/usr/bin/env bash
# scripts/make_linux_release.sh <out>: the Linux downloads of HEAD, on any x86-64 Linux (WSL too), without root:
# ROTK_Recomp-<version>-linux.tar.gz, ROTK_Recomp-<version>-x86_64.AppImage and the AppImage's sources, each with its
# SHA-256. Needs git, Python 3, curl, mksquashfs and readelf. More options go to tools/make_release.py.
#
# The AppImage comes from BozoEngine's tools/appimage, at the commit tools/appimage.json names (docs/appimage.md there).
# The launcher is built with the AppImage's own compiler, so both downloads start on systems with glibc 2.28 or newer.
#   BOZO_APPIMAGE_WORK   the compiler set (default /var/tmp/bozo-appimage: its path is written into some programs)
#   BOZO_ENGINE_GIT      a BozoEngine clone with that commit, instead of the download
set -euo pipefail
[ $# -ge 1 ] || { echo "usage: $0 <out> [make_release.py options]" >&2; exit 2; }
root=$(cd "$(dirname "$0")/.." && pwd)
mkdir -p "$1"
out=$(cd "$1" && pwd)
shift
set_dir=${BOZO_APPIMAGE_WORK:-/var/tmp/bozo-appimage}
version=$(tr -d '[:space:]' < "$root/VERSION")
name=ROTK_Recomp-$version
commit=$(python3 -c 'import json, sys; print(json.load(open(sys.argv[1]))["engine_commit"])' "$root/tools/appimage.json")
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

mkdir "$work/engine"
if [ -n "${BOZO_ENGINE_GIT:-}" ]; then
    git -c safe.directory='*' -C "$BOZO_ENGINE_GIT" archive "$commit" tools/appimage LICENSE | tar x -C "$work/engine"
else
    curl -fsSL --retry 3 "https://github.com/TheBozos/BozoEngine/archive/$commit.tar.gz" | tar xz -C "$work/engine" --strip-components=1
fi
tool=$work/engine/tools/appimage
bash "$tool/toolset.sh" "$set_dir"

# The set as the AppImage has it, to build the launcher with.
PYTHONDONTWRITEBYTECODE=1 python3 -c 'import sys; sys.path.insert(0, sys.argv[1]); import appimage; appimage.Toolset(sys.argv[2], sys.argv[3]).fill()' \
    "$tool" "$set_dir/env" "$work/toolchain"

python3 "$root/tools/make_release.py" --linux --version "$version" --out "$out" --toolchain "$work/toolchain" "$@"
# git.kernel.org gives an empty file for this source: Debian's copy, the same bytes, goes first in the tool's cache (the
# tool checks it against its own SHA-256).
mkdir -p "$set_dir/downloads/sources"
[ -s "$set_dir/downloads/sources/keyutils-1.6.3.tar.gz" ] || curl -fsSL --retry 3 -o "$set_dir/downloads/sources/keyutils-1.6.3.tar.gz" \
    https://deb.debian.org/debian/pool/main/k/keyutils/keyutils_1.6.3.orig.tar.gz || true
python3 "$tool/appimage.py" --port "$root/tools/appimage.json" --toolset "$set_dir" \
    --release "$out/$name-linux.tar.gz" --out "$out" --sources
(cd "$out" && sha256sum -c "$name-linux.tar.gz.sha256" "$name-x86_64.AppImage.sha256" "$name-x86_64.AppImage-sources.tar.sha256")
