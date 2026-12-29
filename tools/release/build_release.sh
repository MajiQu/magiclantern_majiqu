#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Build the complete release package for the Canon 5D Mark III (firmware 1.2.3) from this source tree:
#   ML core (autoexec.bin + ML/modules/5D3_123.sym) + the 14 release modules + fonts/data/cropmarks/scripts,
#   WITHOUT the development kit (lvdbg, lvtest). Output: <out>/<name>/ (card layout) + <out>/<name>.zip.
#
# Usual entry points (from the repository root):
#   make release                          # same as: make -C platform/5D3.123 release
#   make release RELEASE_VERSION=1.0 RELEASE_OUT=/some/dir
# Direct use:
#   tools/release/build_release.sh [--version V] [--out DIR] [--prebuilt DIR] [--allow-dirty]
#     --prebuilt DIR   do not compile; take autoexec.bin, 5D3_123.sym and the 14 .mo from DIR
#                      (e.g. the exact binaries that passed the camera test gate) and only check + package them;
#                      DIR/BUILD_ID.txt and DIR/magiclantern.elf (written by a normal build) are used when present.
#
# Toolchain: the ML core MUST be built with arm-none-eabi-gcc 8.3.1 (the tested compiler). A core built with
# gcc 12 does not start on the camera. Override the expected version only if you know what you are doing:
#   RELEASE_GCC=<version> (default 8.3.1). Every compiled object is checked via its .comment section.
set -euo pipefail

TOP=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
PLAT="$TOP/platform/5D3.123"
MODDIR="$TOP/modules"
VERSION="${RELEASE_VERSION:-1.0}"
OUT="${RELEASE_OUT:-$TOP/release}"
GCCV="${RELEASE_GCC:-8.3.1}"
PREBUILT=""
ALLOW_DIRTY="${RELEASE_ALLOW_DIRTY:-0}"
while [ $# -gt 0 ]; do
  case "$1" in
    --version) VERSION="$2"; shift 2 ;;
    --out) OUT="$2"; shift 2 ;;
    --prebuilt) PREBUILT="$2"; shift 2 ;;
    --allow-dirty) ALLOW_DIRTY=1; shift ;;
    *) echo "build_release: unknown argument $1" >&2; exit 1 ;;
  esac
done
NAME="${RELEASE_NAME:-THE_KING_IS_BACK}_v${VERSION}_5D3_123"

# Release set. Build order matters: mlv_lite and silent both link silent/lossless.o
# (same order as the upstream modules/Makefile.modules.default list).
OURS=(lvfix crop_rec mlv_lite lvplay ui sd_uhs)
UPSTREAM=(mlv_snd lua file_man dual_iso silent ettr focus_sq bench)   # bench: a1ex, off by default (not in core_modules)
BUILD_ORDER=(focus_sq mlv_lite mlv_snd dual_iso silent lua crop_rec file_man ettr bench sd_uhs lvfix lvplay ui)

BUILD_ID=$(git -C "$TOP" describe --always --dirty --tags 2>/dev/null || echo unknown)
if [ -n "$PREBUILT" ] && [ -f "$PREBUILT/BUILD_ID.txt" ]; then
  BUILD_ID=$(head -1 "$PREBUILT/BUILD_ID.txt")   # the source of the prebuilt binaries (written by a previous build)
else
  case "$BUILD_ID" in
    *-dirty) if [ "$ALLOW_DIRTY" != 1 ]; then
               echo "build_release: source tree is dirty ($BUILD_ID) - commit first (or RELEASE_ALLOW_DIRTY=1 for a local try)" >&2; exit 1
             fi ;;
  esac
fi

if [ -z "$PREBUILT" ]; then
  echo "== build_release: compiling core + ${#BUILD_ORDER[@]} modules from $BUILD_ID (expected gcc $GCCV)"
  command -v arm-none-eabi-gcc >/dev/null || { echo "build_release: arm-none-eabi-gcc not in PATH" >&2; exit 1; }
  echo "   arm-none-eabi-gcc in PATH: $(command -v arm-none-eabi-gcc) ($(arm-none-eabi-gcc -dumpversion))"
  # the core: 'make clean' in the platform dir does not clean tcc/, so clean it explicitly (no mixed objects)
  make -C "$TOP/tcc" clean >/dev/null
  make -C "$PLAT" clean >/dev/null
  make -C "$PLAT"
  for m in "${BUILD_ORDER[@]}"; do make -C "$MODDIR/$m" clean >/dev/null; done
  # 'nodep' = .mo + .sym without the python2 checkdep step; dependencies are checked by check_release.py below
  for m in "${BUILD_ORDER[@]}"; do make -C "$MODDIR/$m" nodep; done
  # binaries + core ELF kept next to the package (<name>_bin/) for archiving and later checks
  mkdir -p "$OUT"; BIN="$OUT/${NAME}_bin"
  [ -e "$BIN" ] && mv "$BIN" "${BIN}_old_$(date -u +%Y%m%d_%H%M%S)"
  mkdir -p "$BIN"
  cp "$PLAT/autoexec.bin" "$PLAT/5D3_123.sym" "$BIN/"
  cp "$PLAT/magiclantern" "$BIN/magiclantern.elf"   # core ELF: for the compiler check, not packaged
  echo "$BUILD_ID" > "$BIN/BUILD_ID.txt"
  for m in "${OURS[@]}" "${UPSTREAM[@]}"; do cp "$MODDIR/$m/$m.mo" "$BIN/"; done
else
  BIN=$(cd "$PREBUILT" && pwd)
  echo "== build_release: packaging prebuilt binaries from $BIN (source tree $BUILD_ID)"
fi

for f in autoexec.bin 5D3_123.sym; do [ -f "$BIN/$f" ] || { echo "build_release: missing $BIN/$f" >&2; exit 1; }; done
for m in "${OURS[@]}" "${UPSTREAM[@]}"; do [ -f "$BIN/$m.mo" ] || { echo "build_release: missing $BIN/$m.mo" >&2; exit 1; }; done

mkdir -p "$OUT"
STAGE="$OUT/$NAME"
# never delete an older package: move it aside
[ -e "$STAGE" ] && mv "$STAGE" "${STAGE}_old_$(date -u +%Y%m%d_%H%M%S)"
[ -e "$OUT/$NAME.zip" ] && mv "$OUT/$NAME.zip" "$OUT/${NAME}_old_$(date -u +%Y%m%d_%H%M%S).zip"
mkdir -p "$STAGE/ML/modules" "$STAGE/ML/fonts" "$STAGE/ML/data" "$STAGE/ML/cropmks" "$STAGE/ML/scripts" \
         "$STAGE/ML/SETTINGS" "$STAGE/ML/LOGS" "$STAGE/ML/doc"

cp "$BIN/autoexec.bin" "$STAGE/"
cp "$PLAT/ML-SETUP.FIR" "$STAGE/"                         # only for a first-time install (sets the boot flag)
cp "$BIN/5D3_123.sym" "$STAGE/ML/modules/"
for m in "${OURS[@]}" "${UPSTREAM[@]}"; do cp "$BIN/$m.mo" "$STAGE/ML/modules/"; done
cp "$TOP"/data/fonts/*.rbf "$STAGE/ML/fonts/"
cp "$TOP"/data/vram/*.lut "$STAGE/ML/data/"
cp "$TOP"/data/cropmks/*.bmp "$STAGE/ML/cropmks/"
( cd "$TOP/scripts" && find . -type f -name '*.lua' | sort | while read -r f; do
    mkdir -p "$STAGE/ML/scripts/$(dirname "$f")"; cp "$f" "$STAGE/ML/scripts/$f"; done )
cp "$TOP/doc/README.user" "$STAGE/ML/README"
cp "$TOP/COPYING" "$STAGE/ML/doc/COPYING"
cp "$TOP/doc/TESTING.txt" "$STAGE/ML/doc/TESTING.txt"   # how the release was tested (method, criteria, results)
cp "$TOP/NOTICE" "$STAGE/ML/doc/NOTICE"            # GPL v2 2(a): changed files, period, credits
echo "$VERSION ($BUILD_ID)" > "$STAGE/ML/VERSION.TXT"   # read by the card installer on the project page (docs/install.js)
touch "$STAGE/ML/SETTINGS/.keep" "$STAGE/ML/LOGS/.keep"
# default config presets (Movie > Custom modes): data only, generated + checked against the source by presets_gen.py;
# no CURRENT.SET => the camera starts with the root config, a preset is used only after the user picks it (restart)
if [ -d "$TOP/data/settings" ]; then
    python3 -I "$TOP/tools/release/presets_gen.py" check --top "$TOP" || { echo "build_release: presets check failed" >&2; exit 1; }
    for d in "$TOP"/data/settings/*/; do cp -r "${d%/}" "$STAGE/ML/SETTINGS/"; done
fi
sed -e "s|@VERSION@|$VERSION|g" -e "s|@BUILD_ID@|$BUILD_ID|g" "$TOP/tools/release/README_RELEASE.txt.in" \
    > "$STAGE/README_${RELEASE_NAME:-THE_KING_IS_BACK}.txt"

ELF=""; [ -f "$BIN/magiclantern.elf" ] && ELF="$BIN/magiclantern.elf"
python3 -I "$TOP/tools/release/check_release.py" --stage "$STAGE" --zip "$OUT/$NAME.zip" --gcc "$GCCV" \
    --platform "$PLAT" --core-elf "$ELF" --source "$TOP" \
    --modules "$(IFS=,; echo "${OURS[*]},${UPSTREAM[*]}")"
