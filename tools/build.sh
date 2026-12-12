#!/bin/bash
# The formatting is rough and I'm not going to bother. Pull requests that fix it are welcome; complaints without one help neither me nor the end user.
# Builds IPTV Origin (native, from Stremio Origin by way of AIOStreams Origin) for one target:
#   tools/build.sh mac            -> build/mac/aiostreams        (the Mac preview, Homebrew SDL2 + OpenGL 2.1)
#   tools/build.sh webos          -> build/webos/aiostreams      (LG webOS, ARMv7, SDL2 + GLES2)
#   tools/build.sh atv-arm64      -> build/atv-arm64-v8a/libmain.so     (Android TV, 64-bit; tools/androidtv/apk.sh packs it)
#   tools/build.sh atv-armv7      -> build/atv-armeabi-v7a/libmain.so   (Android TV, 32-bit boxes)
#   tools/build.sh mac --run      -> build and start it
#   Always the IPTV-only build: -DSB_IPTV=1 -DSB_IPTVONLY=1 (docs/IPTV.md)
# Third-party code (FreeType, HarfBuzz, FriBidi, cJSON, stb) is compiled once per target into
# build/<target>/tp/libtp.a and reused until `--clean-tp`.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"; ROOT=.   # (the flags below are plain words: relative paths keep a checkout under a folder with spaces building)
ORIGIN_BUILD="${ORIGIN_BUILD:-$ROOT/toolchain}"   # the build folder (git-ignored): zig, the webOS SDK, an optional keys.env (tools/setup-toolchain.sh)
TARGET="${1:-mac}"; shift || true
RUN=0; CLEAN_TP=0
for a in "$@"; do case "$a" in --run) RUN=1;; --clean-tp) CLEAN_TP=1;; esac; done
B="$ROOT/build/$TARGET"; TP="$ROOT/third_party"
mkdir -p "$B/tp" "$B/obj"
ZIG="${ZIG:-$ORIGIN_BUILD/zig/zig}"
SDK="${SDK:-$ORIGIN_BUILD/sdk/arm-webos-linux-gnueabi_sdk-buildroot/arm-webos-linux-gnueabi/sysroot}"
if [ "$TARGET" = mac ]; then MACSDL="${MACSDL:-$(brew --prefix sdl2 2>/dev/null || dirname "$(dirname "$(command -v sdl2-config)")")}"; fi   # Homebrew sdl2 (or sdl2-compat)

case "$TARGET" in
  mac)
    CC="cc"; CXX="c++"; AR="ar"; WEBPCC="cc"
    TFLAGS="-DSB_MAC=1 -I$MACSDL/include -I$MACSDL/include/SDL2"
    LIBS="$($MACSDL/bin/sdl2-config --libs) -Wl,-framework,OpenGL -Wl,-framework,AVFoundation -Wl,-framework,CoreMedia -Wl,-framework,CoreVideo -Wl,-framework,Foundation -Wl,-framework,QuartzCore -lcurl -liconv -lz"   # (AVFoundation: the preview plays the streams)
    PLAT=mac ;;
  webos)
    CC="$ZIG cc -target arm-linux-gnueabi.2.12 -mcpu=cortex_a9 -mfloat-abi=softfp"
    WEBPCC="$ZIG cc -target arm-linux-gnueabi.2.12 -mcpu=cortex_a9-neon -mfloat-abi=softfp"   # libwebp's NEON paths break this compiler's backend: plain C there
    CXX="$ZIG c++ -target arm-linux-gnueabi.2.12 -mcpu=cortex_a9 -mfloat-abi=softfp"
    AR="$ZIG ar"
    TFLAGS="-DSB_WEBOS=1 -D_FILE_OFFSET_BITS=64 -idirafter $SDK/usr/include"   # after the compiler's own libc headers: the SDK's old glibc headers must not mix with them
    LIBS="$SDK/usr/lib/libSDL2.so $SDK/usr/lib/libGLESv2.so $SDK/usr/lib/libz.so -ldl -lpthread -lm"
    PLAT=webos ;;
  atv-arm64|atv-armv7)   # Android TV: the NDK's clang, SDL2 and curl from tools/androidtv/build-deps.sh, API 21 and up
    case "$TARGET" in atv-arm64) ABI=arm64-v8a; TRIPLE=aarch64-linux-android21;; *) ABI=armeabi-v7a; TRIPLE=armv7a-linux-androideabi21;; esac
    D="$ROOT/build/atv-$ABI/deps"; B="$ROOT/build/atv-$ABI"; [ "${IPTV:-0}" = 1 ] && { B="$B-iptv"; [ -d "$B/tp" ] || { [ -f "$ROOT/build/atv-$ABI/tp/libtp.a" ] && mkdir -p "$B" && cp -R "$ROOT/build/atv-$ABI/tp" "$B/tp"; } || true; }; mkdir -p "$B/tp" "$B/obj"
    ASDK="${ANDROID_HOME:-$HOME/Library/Android/sdk}"; NDK="${NDK:-$(ls -d "$ASDK"/ndk/* 2>/dev/null | tail -1)}"; NBIN="$NDK/toolchains/llvm/prebuilt/darwin-x86_64/bin"
    [ -x "$NBIN/clang" ] || { echo "no Android NDK at '$NDK' (set NDK= or ANDROID_HOME=)"; exit 1; }
    CC="$NBIN/clang --target=$TRIPLE -fPIC"; CXX="$NBIN/clang++ --target=$TRIPLE -fPIC"; AR="$NBIN/llvm-ar"; WEBPCC="$CC"
    [ -f "$D/lib/libSDL2.so" ] || { echo "no $D/lib/libSDL2.so: run tools/androidtv/build-deps.sh $ABI first"; exit 1; }
    TFLAGS="-DSB_ANDROIDTV=1 -DSTBI_NEON -D_FILE_OFFSET_BITS=64 -I$D/include -include $ROOT/src/platform/androidtv/compat.h"
    APPID="${APPID:-io.github.abdelrahman7gab.iptvorigin}"   # (androidtv/app/build.gradle's applicationId)
    LIBS="-L$D/lib -lSDL2 -lGLESv2 -lEGL -llog -landroid -lz -lm -ldl -static-libstdc++"
    PLAT=androidtv ;;
  *) echo "unknown target $TARGET"; exit 1;;
esac
OPT="-O2 -fno-strict-aliasing -ffunction-sections -fdata-sections"
if [ -n "${SB_FP:-}" ]; then OPT="$OPT -fno-omit-frame-pointer -marm"; fi  # SB_FP=1: frame pointers for the profiler
if [ -n "${ABI:-}" ]; then OPT="$OPT -gline-tables-only"; fi  # Android TV: line tables in the kept debug copy (libmain.dbg.so); the APK's library is stripped
if [ -n "${SB_ASAN:-}" ]; then OPT="-O1 -g -fsanitize=address -fno-omit-frame-pointer"; B="$B-asan"; mkdir -p "$B/tp" "$B/obj"; fi  # SB_ASAN=1 tools/build.sh mac: a sanitizer build in build/mac-asan
APPID="${APPID:-$(sed -n 's/.*"id": *"\([^"]*\)".*/\1/p' "$ROOT/pkg/appinfo.json")}"
TFLAGS="$TFLAGS -DSB_IPTV=1 -DSB_IPTVONLY=1"   # IPTV Origin: the on-TV IPTV addon is the only source
CFLAGS="$OPT -std=c11 -D_GNU_SOURCE -DSB_APP_ID=\"$APPID\" -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers $TFLAGS -I$ROOT/src -I$TP/freetype/include -I$TP/harfbuzz/src -I$TP/fribidi/lib -I$TP/config/fribidi -I$TP/cjson -I$TP/stb -I$TP/qrcodegen -I$TP/webp -I$TP/crypto -I$TP/libass"

# ---- built-in keys ------------------------------------------------------------------------
# The app's own keys (Trakt, TMDB) come from a private file outside the repo, KEYS=$ORIGIN_BUILD/keys.env
# by default (TRAKT_CLIENT_ID=..., TMDB_API_KEY=...; Trakt's app signs in with PKCE: no secret). They go into build/<target>/sbkeys.h, scrambled so they are
# not plain text in the binary. Without the file the build still works: each then needs a user's own key.
KEYS="${KEYS:-$ORIGIN_BUILD/keys.env}"
python3 -I - "$KEYS" "$B/sbkeys.h" "$TARGET" <<'PY'
import os, sys, hashlib
src, out = sys.argv[1], sys.argv[2]; kv = {}
if os.path.isfile(src):
    for ln in open(src):
        ln = ln.strip()
        if ln and not ln.startswith('#') and '=' in ln: k, v = ln.split('=', 1); kv[k.strip()] = v.strip().strip('"\'')
def arr(name):
    v = kv.get(name, '').encode(); pad = hashlib.sha256(b'sb:' + name.encode()).digest()
    return 'static const unsigned char SBK_%s[] = { %s0 }, SBK_%s_PAD[32] = { %s };\n#define SBK_%s_LEN %d\n' % (name, ''.join('%d,' % (c ^ pad[i % 32]) for i, c in enumerate(v)), name, ','.join(str(x) for x in pad), name, len(v))
body = '/* made by tools/build.sh from the private keys file: never commit */\n' + arr('TRAKT_CLIENT_ID') + arr('TMDB_API_KEY')
# the crash relay's address (stremio-origin's tools/crashrelay, not carried over): CRASH_URL in the keys file, or $SB_CRASH_URL; the TV's builds only
crash = os.environ.get('SB_CRASH_URL') or (kv.get('CRASH_URL', '') if sys.argv[3] == 'webos' else '') # (another target only when asked for: a test)
if crash and not ((crash.startswith('https://') or crash.startswith('http://127.0.0.1:')) and all(c.isalnum() or c in ':/.-_' for c in crash)): crash = ''
body += '#define SB_CRASH_URL "%s"\n' % crash
body += '#define SB_RELEASE %d\n' % (1 if os.environ.get('SB_RELEASE') else 0) # (SB_RELEASE=1: a build for people; development switches off)
if not os.path.isfile(out) or open(out).read() != body: open(out, 'w').write(body)
print('== keys built in: %s' % (', '.join(n for n in ('TRAKT_CLIENT_ID', 'TMDB_API_KEY') if kv.get(n)) or 'none (%s)' % src))
print('== crash reports: %s' % ('to ' + crash if crash else 'off (no CRASH_URL)'))
# the account entries' secret (SBX_G1, SBX_G2...: one per generation): never whole in the binary. A table of 256
# bytes that look random, and per generation two index rows and a correction row: byte i of the secret is
# T[A[i]] ^ T[B[i]] ^ C[i] (core/sbx.c). The layout is drawn from the secrets themselves, so the header is the same
# for the same file. No SBX_G1: SBX_GEN 0, and the account entries are never read or written.
import hmac
gens = []
g = 1
while kv.get('SBX_G%d' % g): gens.append(bytes.fromhex(kv['SBX_G%d' % g])); g += 1
out2 = os.path.join(os.path.dirname(out), 'sbxk.h')
if gens:
    seed = hashlib.sha256(b''.join(gens)).digest(); ctr = [0]
    def stream(n):
        o = b''
        while len(o) < n: ctr[0] += 1; o += hmac.new(seed, b'L' + ctr[0].to_bytes(4, 'big'), hashlib.sha256).digest()
        return o[:n]
    T = stream(256); rows = []
    for s in gens:
        A = stream(32); B = stream(32); C = bytes(s[i] ^ T[A[i]] ^ T[B[i]] for i in range(32)); rows.append((A, B, C))
    L = lambda b: ','.join(str(x) for x in b)
    body2 = '/* made by tools/build.sh from the private keys file: never commit */\n#define SBX_GEN %d\nstatic const unsigned char SBX_T[256] = { %s };\n' % (len(gens), L(T))
    body2 += 'static const unsigned char SBX_R[%d][3][32] = { %s };\n' % (len(gens), ', '.join('{ { %s }, { %s }, { %s } }' % (L(a), L(b), L(c)) for a, b, c in rows))
else: body2 = '/* made by tools/build.sh: no account secret in the keys file */\n#define SBX_GEN 0\n'
if not os.path.isfile(out2) or open(out2).read() != body2: open(out2, 'w').write(body2)
print('== account entries: %s' % ('generation %d' % len(gens) if gens else 'off (no secret)'))
PY
CFLAGS="$CFLAGS -I$B"
CFLAGS="$CFLAGS ${SB_EXTRA_CFLAGS:-}" # (development: e.g. -DSB_SUMMARIES=1 to try a held feature; touch the files it changes)

# ---- third-party ---------------------------------------------------------------------------
if [ $CLEAN_TP = 1 ]; then rm -rf "$B/tp"; mkdir -p "$B/tp"; fi
if [ ! -f "$B/tp/libtp.a" ]; then
  echo "== third-party ($TARGET)"
  TPQ="-w $OPT"
  FT="-DFT2_BUILD_LIBRARY -DFT_CONFIG_MODULES_H=<ftmodule-sb.h> -I$TP/config -I$TP/freetype/include"
  for f in base/ftbase base/ftinit base/ftsystem base/ftdebug base/ftbitmap base/ftglyph base/ftmm base/ftbbox base/ftsynth base/ftstroke \
           gzip/ftgzip truetype/truetype sfnt/sfnt smooth/smooth autofit/autofit psnames/psnames pshinter/pshinter cff/cff psaux/psaux; do
    $CC $TPQ $FT -c "$TP/freetype/src/$f.c" -o "$B/tp/ft_$(basename $f).o"
  done
  $CXX -w $OPT -std=c++11 -fno-exceptions -fno-rtti -DHAVE_FREETYPE=1 -DHAVE_PTHREAD=1 -I$TP/freetype/include -I$TP/harfbuzz/src \
    -c "$TP/harfbuzz/src/harfbuzz.cc" -o "$B/tp/harfbuzz.o"
  for f in "$TP"/fribidi/lib/fribidi*.c; do
    $CC $TPQ -DHAVE_CONFIG_H -I$TP/config/fribidi -I$TP/fribidi/lib -c "$f" -o "$B/tp/fb_$(basename "${f%.c}").o"
  done
  $CC $TPQ -c "$TP/cjson/cJSON.c" -o "$B/tp/cJSON.o"
  $CC $TPQ -c "$TP/qrcodegen/qrcodegen.c" -o "$B/tp/qrcodegen.o"
  for f in "$TP"/webp/src/dec/*.c "$TP"/webp/src/dsp/*.c "$TP"/webp/src/utils/*.c; do   # libwebp, decoder only
    case "$(basename "$f")" in *enc*|*writer*|*quant_levels_utils*|*_sse*|*_msa*|*_mips*) continue;; esac
    $WEBPCC $TPQ -DWEBP_REDUCE_CSP -I$TP/webp -c "$f" -o "$B/tp/webp_$(basename "${f%.c}").o"
  done
  $AR rcs "$B/tp/libtp.a" "$B"/tp/*.o
fi

if [ ! -f "$B/tp/libass.a" ]; then   # libass (styled ASS / SSA subtitles) on the FreeType, HarfBuzz and FriBidi above, no system font provider
  echo "== libass ($TARGET)"; mkdir -p "$B/tp/ass"
  for f in "$TP"/libass/libass/*.c "$TP"/libass/libass/c/*.c; do
    $CC -w $OPT -std=gnu11 -DHAVE_CONFIG_H -I$TP/config/libass -I$TP/libass/libass -I$TP/freetype/include -I$TP/harfbuzz/src -I$TP/fribidi/lib -I$TP/config/fribidi \
      -c "$f" -o "$B/tp/ass/$(basename "${f%.c}").o"
  done
  $CC -w $OPT -DFT2_BUILD_LIBRARY -DFT_CONFIG_MODULES_H="<ftmodule-sb.h>" -I$TP/config -I$TP/freetype/include -c "$TP/freetype/src/base/fttype1.c" -o "$B/tp/ass/ft_fttype1.o"   # (the Type 1 info libass asks FreeType for)
  $AR rcs "$B/tp/libass.a" "$B"/tp/ass/*.o
fi

# ---- the app -------------------------------------------------------------------------------
echo "== app ($TARGET)"
OBJS=()
STAMP="$B/obj/.appid"; if [ "$(cat "$STAMP" 2>/dev/null)" != "$APPID" ]; then rm -f "$B"/obj/*.o; echo "$APPID" > "$STAMP"; fi
for f in "$TP"/crypto/*.c; do   # SHA-256, AES, GCM, PBKDF2 (log sharing): small, built beside the app rather than into libtp.a
  o="$B/tp/crypto_$(basename "${f%.c}").o"; if [ ! -f "$o" ] || [ "$f" -nt "$o" ]; then $CC -w $OPT -I$TP/crypto -c "$f" -o "$o"; fi; OBJS+=("$o")
done
for f in "$ROOT"/src/core/*.c "$ROOT"/src/ui/*.c "$ROOT"/src/screens/*.c "$ROOT"/src/platform/$PLAT/*.c "$ROOT"/src/platform/$PLAT/*.m "$ROOT"/src/main.c; do   # (*.m: the Mac preview's Objective-C, none elsewhere)
  [ -f "$f" ] || continue
  o="$B/obj/$(echo "${f#$ROOT/src/}" | tr / _).o"
  if [ ! -f "$o" ] || [ "$f" -nt "$o" ] || [ -n "$(find "$ROOT/src" -name '*.h' -newer "$o" | head -1)" ] || [ "$B/sbkeys.h" -nt "$o" ] || [ "$B/sbxk.h" -nt "$o" ]; then
    case "$f" in *.m) $CC $CFLAGS -fobjc-arc -c "$f" -o "$o" ;;
      */core/sbx.c) $CC $CFLAGS -fstack-protector-strong -fvisibility=hidden -c "$f" -o "$o" ;;   # (the account codec: the compiler's hardening on its own file, the rest of the app as it was)
      *) $CC $CFLAGS -c "$f" -o "$o" ;; esac
  fi
  OBJS+=("$o")
done
if [ -n "${ABI:-}" ]; then   # Android TV: the shared library SDL's activity loads (symbols kept in libmain.dbg.so for crash addresses)
  $CXX $OPT -shared -Wl,--gc-sections -Wl,-z,max-page-size=16384 -Wl,-soname,libmain.so -o "$B/libmain.dbg.so" "${OBJS[@]}" "$B/tp/libass.a" "$B/tp/libtp.a" $LIBS
  "$NBIN/llvm-nm" -D -u --format=just-symbols "$B/libmain.dbg.so" | grep -q "^plat_\|^video_" && { echo "missing platform calls:"; "$NBIN/llvm-nm" -D -u --format=just-symbols "$B/libmain.dbg.so" | grep "^plat_\|^video_"; exit 1; }
  python3 -I -c 'import hashlib,sys; p=sys.argv[1]; d=bytearray(open(p,"rb").read()); i=d.find(b"SBBUILDID:"+b"."*32)
if i>=0: d[i+10:i+42]=hashlib.sha256(bytes(d)).hexdigest()[:32].encode(); open(p,"wb").write(d)' "$B/libmain.dbg.so"   # the build's id, as the TV's (tools/elfstrip.py)
  "$NBIN/llvm-strip" --strip-all -o "$B/libmain.so" "$B/libmain.dbg.so"
  ls -l "$B/libmain.so" | awk '{printf "%s  %.1f MB\n", $NF, $5/1048576}'; exit 0
elif [ "$TARGET" = mac ]; then
  $CXX $OPT -o "$B/aiostreams" "${OBJS[@]}" "$B/tp/libass.a" "$B/tp/libtp.a" $LIBS
else
  $CXX $OPT -Wl,--gc-sections -Wl,-T,"$ROOT/tools/webos-relocs.ld" -o "$B/aiostreams.dbg" "${OBJS[@]}" "$B/tp/libass.a" "$B/tp/libtp.a" $LIBS   # symbols kept: crash addresses resolve against it
  python3 -I "$ROOT/tools/relocs-check.py" "$B/aiostreams.dbg"   # (webOS 3 starts it only with them together)
  python3 -I "$ROOT/tools/elfstrip.py" "$B/aiostreams.dbg" "$B/aiostreams" && chmod +x "$B/aiostreams"   # the same link, stripped: crash addresses match the symbols byte for byte (two links came out apart)
fi
ls -l "$B/aiostreams" | awk '{printf "%s  %.1f MB\n", $NF, $5/1048576}'
[ $RUN = 1 ] && [ "$TARGET" = mac ] && exec "$B/aiostreams" "$ROOT/assets"
exit 0
