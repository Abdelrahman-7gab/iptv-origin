#!/bin/bash
# Builds the installable package: build/<id>_<version>_arm.ipk (tools/build.sh webos first).
# Adapted from stremio-origin/webos, GPL-3.0: tools/package.sh (no torrent engine; the DTS converter only when built)
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
APPID=$(sed -n 's/.*"id": *"\([^"]*\)".*/\1/p' "$ROOT/pkg/appinfo.json")
VERSION=$(sed -n 's/.*"version": *"\([^"]*\)".*/\1/p' "$ROOT/pkg/appinfo.json")
"$ROOT/tools/build.sh" webos >&2
BW="$ROOT/build/webos"; TAIL="_arm.ipk"
STAGE="$(mktemp -d)"; trap 'rm -rf "$STAGE"' EXIT
A="$STAGE/app"; mkdir -p "$A/assets"
cp "$ROOT"/pkg/{appinfo.json,icon.png,largeIcon.png,bgImage.png,imageForRecents.png} "$A/"
cp "$BW/aiostreams" "$A/aiostreams"; chmod 755 "$A/aiostreams"
if [ -f "$ROOT/build/webos/libsbdts.so" ] && ! grep -q sbd_prev_get "$ROOT/build/webos/libsbdts.so" && [ "${SBD_PREVIEW:-1}" != 0 ]; then
  echo "the converter library has no video decoders, so this package would have no seek previews: rebuild it (tools/build-ffmpeg.sh webos), or set SBD_PREVIEW=0 to package it without previews on purpose" >&2; exit 1; fi
if [ -f "$ROOT/build/webos/libsbdts.so" ]; then cp "$ROOT/build/webos/libsbdts.so" "$A/"; else echo "note: no build/webos/libsbdts.so (tools/build-ffmpeg.sh webos): DTS-only files will play without sound" >&2; fi
cp "$ROOT"/assets/{icon.png,logo.png,splashicon.png,splashbg.jpg,cacert.pem,whatsnew.json,awards.json} "$ROOT"/assets/icons*.json "$A/assets/"
cp -R "$ROOT/assets/fonts" "$ROOT/assets/i18n" "$ROOT/assets/sounds" "$ROOT/assets/guide" "$ROOT/assets/flags" "$A/assets/"
cp -R "$ROOT/third_party/licenses" "$A/licenses"; cp "$ROOT/LICENSE" "$A/licenses/AGPL-3.0.txt"
# nothing personal may travel in the package (the binary is stripped of build paths)
if grep -rl -e "$HOME" -e "$(basename "$HOME")@" "$STAGE" >/dev/null 2>&1; then echo "personal path in the package:"; grep -rl -e "$HOME" "$STAGE"; exit 1; fi
mkdir -p "$ROOT/build"
ares-package -n -o "$STAGE" "$A" >/dev/null # (made beside the stage, then named for its flavour: the other flavour's package stays)
IPK="$ROOT/build/${APPID}_${VERSION}${TAIL}"; mv -f "$STAGE/${APPID}_${VERSION}_arm.ipk" "$IPK"
python3 -I "$ROOT/tools/scrub_ipk.py" "$IPK" # (the archives would record the build machine's user and group)
echo "$IPK"
