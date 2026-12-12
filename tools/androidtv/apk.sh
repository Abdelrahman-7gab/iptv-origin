#!/usr/bin/env bash
# The formatting is rough and I'm not going to bother. Pull requests that fix it are welcome; complaints without one help neither me nor the end user.
# Builds the IPTV Origin Android TV APK into build/apk/: ONE APK holding both library sets (64-bit arm64-v8a and 32-bit
# armeabi-v7a); Android installs the one the device runs.
# Usage: [IPTV=1] tools/androidtv/apk.sh [debug|release]
#   (after tools/build.sh atv-arm64 AND tools/build.sh atv-armv7, with the same IPTV=; IPTV=1: the Bundled IPTV build,
#   same application id, label "AIOStreams Bundled IPTV")
# Tools, all overridable: ANDROID_HOME (default ~/Library/Android/sdk), GRADLE (default: gradle on PATH), JAVA_HOME (a JDK
# 17-23; else SDKMAN's current one or /usr/libexec/java_home), ATV_KEYS (the release keystore's folder, default
# ~/origin-build/android/keys: tv.jks + tv.properties, created on the first release build, never in the repo)
set -euo pipefail

MODE="${1:-debug}"
case "$MODE" in
  debug|release) ;;
  *) echo "usage: $0 [debug|release]" >&2; exit 2 ;;
esac
TASK="assemble$(tr '[:lower:]' '[:upper:]' <<< "${MODE:0:1}")${MODE:1}"
IPTV=1; SUF=""; NAME=iptv-origin-androidtv   # (IPTV Origin: one build, always IPTV-only)

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
PHONE="$ROOT/androidtv"
KEYS="${ATV_KEYS:-$HOME/origin-build/android/keys}"
PROPS="$KEYS/tv.properties"

export ANDROID_HOME="${ANDROID_HOME:-$HOME/Library/Android/sdk}"
export ANDROID_SDK_ROOT="$ANDROID_HOME"
GRADLE="${GRADLE:-$(command -v gradle || true)}"
NDK="${NDK:-$(ls -d "$ANDROID_HOME"/ndk/* 2>/dev/null | tail -1)}"; NM="$NDK/toolchains/llvm/prebuilt/darwin-x86_64/bin"

[ -d "$ANDROID_HOME" ] || { echo "error: Android SDK not found at $ANDROID_HOME" >&2; exit 1; }
[ -n "$GRADLE" ] && [ -x "$GRADLE" ] || { echo "error: Gradle not found (brew install gradle, or GRADLE=/path/to/gradle)" >&2; exit 1; }
[ -x "$NM/llvm-nm" ] || { echo "error: no Android NDK under $ANDROID_HOME/ndk (or NDK=)" >&2; exit 1; }

# AGP 8.7 runs on JDK 17-23; pick one by real version
jdk_major() { "$1/bin/java" -version 2>&1 | sed -n 's/.*version "\([0-9]*\).*/\1/p' | head -1; }
JDK=""
for c in "${JAVA_HOME:-}" "$HOME/.sdkman/candidates/java/current" "$(/usr/libexec/java_home -v 21 2>/dev/null || true)" "$(/usr/libexec/java_home -v 17 2>/dev/null || true)"; do
  [ -n "$c" ] && [ -x "$c/bin/java" ] || continue
  major="$(jdk_major "$c")"
  if [ "$major" -ge 17 ] && [ "$major" -le 23 ]; then JDK="$c"; break; fi
done
[ -n "$JDK" ] || { echo "error: no JDK 17-23 found (set JAVA_HOME)" >&2; exit 1; }
export JAVA_HOME="$JDK"
echo "JDK: $JAVA_HOME"

# Local SDK location for Gradle (git-ignored).
printf 'sdk.dir=%s\n' "$ANDROID_HOME" > "$PHONE/local.properties"

# Native libraries: one set per ABI (git-ignored jniLibs), extracted on install (useLegacyPackaging).
JNI="$PHONE/app/src/main/jniLibs"
for ABI in arm64-v8a armeabi-v7a; do
  mkdir -p "$JNI/$ABI"
  rm -f "$JNI/$ABI"/*.so
  D="$ROOT/build/atv-$ABI/deps"; B="$ROOT/build/atv-$ABI$SUF"; T=atv-$([ $ABI = arm64-v8a ] && echo arm64 || echo armv7)
  [ -f "$B/libmain.so" ] || { echo "error: $ABI not built ($B/libmain.so): run IPTV=$IPTV tools/build.sh $T first, the APK carries both" >&2; exit 1; }
  NEWER=$(find "$ROOT/src" "$ROOT/tools/build.sh" -newer "$B/libmain.so" \( -name '*.c' -o -name '*.h' -o -name build.sh \) 2>/dev/null | head -1)
  [ -z "$NEWER" ] || { echo "error: $ABI's libmain.so is older than ${NEWER#$ROOT/}: run IPTV=$IPTV tools/build.sh $T" >&2; exit 1; }
  for f in "$D/lib/libSDL2.so" "$D/lib/libcurl.so" "$B/libmain.so"; do
    [ -f "$f" ] || { echo "error: missing $f (tools/androidtv/build-deps.sh $ABI)" >&2; exit 1; }
    cp "$f" "$JNI/$ABI/"
  done
  # optional, not built by this repo yet: the torrent engine (libsbengine.so), Dolby Vision conversion (libsbdts.so) and
  # the seek-preview decoder (libsbprev.so); without them the app hides or skips those features, as upstream's does
  for x in libsbengine.so libsbdts.so; do [ -f "$B/$x" ] && cp "$B/$x" "$JNI/$ABI/"; done
  PL="$ROOT/build/atv-prev/$ABI/libsbprev.so"; [ "${SB_PREVIEW_LIB:-1}" = 1 ] && [ -f "$PL" ] && cp "$PL" "$JNI/$ABI/"
done

# Every library loads on Android 5 (API 21): nothing it needs may be missing from the NDK's API 21 system libraries
for ABI in arm64-v8a armeabi-v7a; do
  sys="$NDK/toolchains/llvm/prebuilt/darwin-x86_64/sysroot/usr/lib/$([ $ABI = arm64-v8a ] && echo aarch64-linux-android || echo arm-linux-androideabi)/21"
  ls "$sys"/*.so >/dev/null 2>&1 || { echo "error: no Android 5 reference for $ABI in the NDK" >&2; exit 1; }
  defs=$(mktemp); for f in "$sys"/*.so "$JNI/$ABI"/*.so; do "$NM/llvm-nm" -D --defined-only --format=just-symbols "$f" 2>/dev/null || true; done | sed 's/@.*//' | sort -u > "$defs"
  for f in "$JNI/$ABI"/*.so; do
    miss=$("$NM/llvm-readelf" --dyn-syms "$f" | awk '$7=="UND" && $5!="WEAK" {print $8}' | sed 's/@.*//' | grep -v '^$' | sort -u | comm -23 - "$defs" | tr '\n' ' ' || true)
    [ -z "$miss" ] || { echo "error: $(basename "$f") ($ABI) needs what Android 5 lacks: $miss" >&2; rm -f "$defs"; exit 1; }
  done; rm -f "$defs"
done

# Release keystore, created once, outside the repo (the password only in tv.properties, readable by its owner alone)
if [ "$MODE" = release ] && [ ! -f "$PROPS" ]; then
  mkdir -p "$KEYS"; chmod 700 "$KEYS"
  STORE="$KEYS/tv.jks"
  PASS="$(openssl rand -hex 24)"   # 48 hex characters
  ( umask 077
    SBPASS="$PASS" "$JDK/bin/keytool" -genkeypair -keystore "$STORE" -storetype PKCS12 -storepass:env SBPASS -keypass:env SBPASS \
      -alias tv -keyalg RSA -keysize 4096 -validity 10000 -dname "CN=IPTV Origin" >/dev/null 2>&1
    printf 'storeFile=%s\nstorePassword=%s\nkeyAlias=tv\nkeyPassword=%s\n' "$STORE" "$PASS" "$PASS" > "$PROPS" )
  chmod 600 "$PROPS" "$STORE"
  echo "created keystore: $STORE (keep it and $PROPS: every later update must be signed with the same key)"
fi
[ "$MODE" = debug ] || [ -f "$PROPS" ] || { echo "error: no $PROPS" >&2; exit 1; }

"$GRADLE" -p "$PHONE" "$TASK" --console=plain -q -PsbIptv="$IPTV" -PsbKeyProps="$PROPS"

VERSION="$(python3 -I -c 'import json,sys; print(json.load(open(sys.argv[1]))["version"])' "$ROOT/pkg/appinfo.json")"   # (the TV app's version: one train)
OUTDIR="$PHONE/app/build/outputs/apk/$MODE"
SRC=""; for f in "$OUTDIR/app-$MODE.apk" "$OUTDIR/app-$MODE-unsigned.apk"; do [ -f "$f" ] && { SRC="$f"; break; }; done
[ -n "$SRC" ] || { echo "error: no APK found in $OUTDIR" >&2; exit 1; }
# both library sets, the same files in each (an APK missing one would install and fail on half of the devices)
L64=$(unzip -Z1 "$SRC" | sed -n 's#^lib/arm64-v8a/##p' | sort | tr '\n' ' '); L32=$(unzip -Z1 "$SRC" | sed -n 's#^lib/armeabi-v7a/##p' | sort | tr '\n' ' ')
[ -n "$L64" ] && [ "$L64" = "$L32" ] || { echo "error: the APK's library sets differ: arm64-v8a [$L64] armeabi-v7a [$L32]" >&2; exit 1; }
[ -z "$(unzip -Z1 "$SRC" | grep '^lib/' | grep -vE '^lib/(arm64-v8a|armeabi-v7a)/')" ] || { echo "error: the APK carries another processor's libraries" >&2; exit 1; }
mkdir -p "$ROOT/build/apk"
SFX=""; if [ "$MODE" = debug ]; then SFX=-debug; fi
DEST="$ROOT/build/apk/${NAME}_$VERSION$SFX.apk"; cp "$SRC" "$DEST"
echo "APK: $DEST ($(ls -lh "$DEST" | awk '{print $5}')), both processors: $L64"
