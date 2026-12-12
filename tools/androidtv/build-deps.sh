#!/bin/bash
# Builds the native libraries Android TV needs, with the Android NDK, once per ABI, into build/atv-<abi>/deps:
#   libSDL2.so (SDL2's own Android.mk, ndk-build), libcurl.so (curl on mbedTLS, WebSockets on, the plain resolver: the
#   threaded one closes a descriptor twice and Android aborts the app for it; the app opens it by name)
#   tools/androidtv/build-deps.sh arm64-v8a | armeabi-v7a
# Needs only the NDK (no CMake): mbedTLS by its Makefile, curl by its configure, SDL2 by ndk-build. The three source
# archives are fetched once from their own release pages into $ORIGIN_BUILD/src and checked against the hashes below.
# Work folders live in $ORIGIN_BUILD (default ~/origin-build; make and ndk-build do not take paths with spaces).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
ABI="${1:-arm64-v8a}"; API="${API:-21}"
PRIV="${ORIGIN_BUILD:-$HOME/origin-build}"
ASDK="${ANDROID_HOME:-$HOME/Library/Android/sdk}"
NDK="${NDK:-$(ls -d "$ASDK"/ndk/* 2>/dev/null | tail -1)}"; NBIN="$NDK/toolchains/llvm/prebuilt/darwin-x86_64/bin"
[ -x "$NBIN/clang" ] || { echo "no Android NDK at '$NDK' (set NDK= or ANDROID_HOME=)"; exit 1; }
case "$ABI" in
  arm64-v8a) TRIPLE=aarch64-linux-android; CTRIPLE=aarch64-linux-android$API ;;
  armeabi-v7a) TRIPLE=arm-linux-androideabi; CTRIPLE=armv7a-linux-androideabi$API ;;
  *) echo "unknown ABI $ABI"; exit 1 ;;
esac
W="$PRIV/android/work-atv/$ABI"; OUT="$ROOT/build/atv-$ABI/deps"; mkdir -p "$W" "$OUT/lib" "$OUT/include" "$PRIV/src"
CC="$NBIN/clang --target=$CTRIPLE"; AR="$NBIN/llvm-ar"; RANLIB="$NBIN/llvm-ranlib"
FL="-ffile-prefix-map=$HOME=/src -ffile-prefix-map=$PRIV=/build"   # no local paths or folder names in the libraries
PG="-Wl,-z,max-page-size=16384 -Wl,-z,common-page-size=16384"      # 16 KB pages: Android 15+ devices with 16 KB pages refuse a library laid out for 4 KB
J="-j$(sysctl -n hw.ncpu 2>/dev/null || echo 4)"

fetch() { # name url sha256
  local f="$PRIV/src/$1"
  [ -f "$f" ] || { echo "== fetching $1"; curl -fL --retry 3 -o "$f.part" "$2" && mv "$f.part" "$f"; }
  echo "$3  $f" | shasum -a 256 -c - >/dev/null || { echo "error: $f does not match its known SHA-256"; exit 1; }
}
fetch mbedtls-3.6.2.tar.bz2 https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-3.6.2/mbedtls-3.6.2.tar.bz2 8b54fb9bcf4d5a7078028e0520acddefb7900b3e66fec7f7175bb5b7d85ccdca
fetch curl-8.11.1.tar.xz https://github.com/curl/curl/releases/download/curl-8_11_1/curl-8.11.1.tar.xz c7ca7db48b0909743eaef34250da02c19bc61d4f1dcedd6603f109409536ab56
fetch SDL2-2.30.12.tar.gz https://github.com/libsdl-org/SDL/releases/download/release-2.30.12/SDL2-2.30.12.tar.gz ac356ea55e8b9dd0b2d1fa27da40ef7e238267ccf9324704850d5d47375b48ea

# mbedTLS with its own locks (MBEDTLS_THREADING_C + _PTHREAD): TLS 1.3 handshakes create and destroy keys in one table for
# the whole process (PSA key slots), and the app runs many connections at once; without the locks two handshakes raced on a
# slot and the app aborted in psa_wipe_key_slot (upstream 1.2.0 reports). -O2: 32-bit boxes do AES in software
if [ ! -f "$OUT/lib/libmbedtls.a" ]; then
  echo "== mbedTLS ($ABI)"
  rm -rf "$W/mbedtls"; mkdir -p "$W/mbedtls"; tar -xjf "$PRIV/src/mbedtls-3.6.2.tar.bz2" -C "$W/mbedtls" --strip-components 1
  (cd "$W/mbedtls" && python3 scripts/config.py set MBEDTLS_THREADING_C && python3 scripts/config.py set MBEDTLS_THREADING_PTHREAD)
  make -C "$W/mbedtls/library" $J CC="$CC" AR="$AR" CFLAGS="-O2 -fPIC $FL" libmbedcrypto.a libmbedx509.a libmbedtls.a >/dev/null
  rm -rf "$W/mbedtls-prefix"; mkdir -p "$W/mbedtls-prefix/lib" "$W/mbedtls-prefix/include"   # (a copy without spaces in its path, for curl's configure)
  cp "$W"/mbedtls/library/libmbed{crypto,x509,tls}.a "$W/mbedtls-prefix/lib/"; cp -R "$W/mbedtls/include/mbedtls" "$W/mbedtls/include/psa" "$W/mbedtls-prefix/include/"
  cp "$W"/mbedtls-prefix/lib/*.a "$OUT/lib/"; cp -R "$W"/mbedtls-prefix/include/* "$OUT/include/"
  rm -f "$OUT/lib/libcurl.so"   # (curl links mbedTLS in: made again with it)
fi
# curl's functions must be visible: the app opens libcurl.so by name and looks them up (a static curl hides them by default)
if [ -f "$OUT/lib/libcurl.so" ] && ! "$NBIN/llvm-nm" -D --defined-only "$OUT/lib/libcurl.so" | grep -q " curl_easy_init$"; then rm -f "$OUT/lib/libcurl.so"; fi
if [ ! -f "$OUT/lib/libcurl.so" ]; then
  echo "== curl ($ABI)"
  rm -rf "$W/curl"; mkdir -p "$W/curl"; tar -xJf "$PRIV/src/curl-8.11.1.tar.xz" -C "$W/curl" --strip-components 1
  (cd "$W/curl" && ./configure --host=$TRIPLE CC="$CC" AR="$AR" RANLIB="$RANLIB" CFLAGS="-O2 -fPIC $FL" CPPFLAGS="-I$W/mbedtls-prefix/include" LDFLAGS="-L$W/mbedtls-prefix/lib" \
     --disable-shared --enable-static --disable-symbol-hiding --with-pic --with-mbedtls="$W/mbedtls-prefix" --with-zlib --enable-websockets --disable-threaded-resolver \
     --without-libpsl --without-libssh2 --without-nghttp2 --without-brotli --without-zstd --without-libidn2 --disable-ldap --disable-ldaps \
     --without-ca-bundle --without-ca-path --without-ca-fallback --disable-docs --disable-manual >/dev/null && make -C lib $J >/dev/null)
  $CC -shared -o "$OUT/lib/libcurl.so" -Wl,-soname,libcurl.so -Wl,--whole-archive "$W/curl/lib/.libs/libcurl.a" -Wl,--no-whole-archive \
    "$OUT/lib/libmbedtls.a" "$OUT/lib/libmbedx509.a" "$OUT/lib/libmbedcrypto.a" -lz -Wl,--gc-sections $PG
  "$NBIN/llvm-strip" --strip-unneeded "$OUT/lib/libcurl.so"
  rm -rf "$OUT/include/curl"; cp -R "$W/curl/include/curl" "$OUT/include/"
fi
if [ ! -f "$OUT/lib/libSDL2.so" ]; then
  echo "== SDL2 ($ABI)"
  rm -rf "$W/sdl"; mkdir -p "$W/sdl"; tar -xzf "$PRIV/src/SDL2-2.30.12.tar.gz" -C "$W/sdl" --strip-components 1
  "$NDK/ndk-build" $J NDK_PROJECT_PATH="$W/sdl" APP_BUILD_SCRIPT="$W/sdl/Android.mk" APP_ABI=$ABI APP_PLATFORM=android-$API APP_STL=c++_static \
    APP_MODULES=SDL2 APP_SUPPORT_FLEXIBLE_PAGE_SIZES=true APP_CFLAGS="$FL" NDK_OUT="$W/sdl/obj" NDK_LIBS_OUT="$W/sdl/libs" >/dev/null
  cp "$W/sdl/libs/$ABI/libSDL2.so" "$OUT/lib/"; rm -rf "$OUT/include/SDL2"; mkdir -p "$OUT/include/SDL2"; cp "$W"/sdl/include/*.h "$OUT/include/SDL2/"
fi
ls -l "$OUT/lib/"*.so | awk '{printf "%s  %.1f MB\n", $NF, $5/1048576}'
