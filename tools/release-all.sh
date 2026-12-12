#!/bin/bash
# Every file of an IPTV Origin release, from one tree, into build/release-<version>/ with their SHA-256s (SHA256SUMS):
#   io.github.abdelrahman7gab.iptvorigin_<version>_arm.ipk   LG webOS
#   iptv-origin-androidtv_<version>.apk                      Android TV / Google TV / Fire TV (both processors)
#   iptv-origin-android-phone_<version>-<abi>.apk            Android phones and tablets (one per processor)
# Upload them all to one GitHub release: core/update.c makes each build take only its own file.
# Needs the webOS toolchain (tools/setup-toolchain.sh, ares-package) and the Android tools (README, Android TV).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
VERSION=$(sed -n 's/.*"version": *"\([^"]*\)".*/\1/p' "$ROOT/pkg/appinfo.json")
OUT="$ROOT/build/release-$VERSION"; rm -rf "$OUT"; mkdir -p "$OUT"
cp "$("$ROOT/tools/package.sh")" "$OUT/"
for ABI in arm64-v8a armeabi-v7a; do "$ROOT/tools/androidtv/build-deps.sh" "$ABI" >&2; done   # (once; then nothing to do)
"$ROOT/tools/build.sh" atv-arm64 >&2; "$ROOT/tools/build.sh" atv-armv7 >&2
"$ROOT/tools/androidtv/apk.sh" release >&2
cp "$ROOT/build/apk/iptv-origin-androidtv_$VERSION.apk" "$OUT/"
for ABI in arm64-v8a armeabi-v7a; do IPTV=1 "$ROOT/tools/phone/build.sh" "$ABI" >&2; done   # (the phone: needs a path without spaces, as ~/origin-build/iptv-origin)
IPTV=1 "$ROOT/tools/phone/apk.sh" release >&2
cp "$ROOT"/build/apk-phone/iptv-origin-android-phone_"$VERSION"-*.apk "$OUT/"
(cd "$OUT" && shasum -a 256 *.ipk *.apk > SHA256SUMS)
echo "== release $VERSION: $OUT"; (cd "$OUT" && ls -l *.ipk *.apk | awk '{printf "%-70s %6.1f MB\n", $NF, $5/1048576}'; cat SHA256SUMS)
