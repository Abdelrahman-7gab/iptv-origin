#!/bin/bash
# tests/iptv/run.sh : the IPTV build's on-TV addon (src/core/iptvaddon.c) against the mock provider (core/mock.c):
# Xtream and M3U lists parsed with the right counts, a wrong password refused, and no credentials or host in the log.
# Needs: tools/build.sh mac
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"; BIN="$ROOT/build/mac/aiostreams"; [ -x "$BIN" ] || { echo "build first: tools/build.sh mac"; exit 1; }
T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT
run() { # <name> <iptv.json> -> the run's log in $T/<name>.log
  local H="$T/$1" D; D="$H/Library/Application Support/IPTV-Origin"; mkdir -p "$D"; (umask 077; printf '%s' "$2" > "$D/iptv.json")
  (cd "$ROOT" && HOME="$H" AIO_MOCK=1 SB_ASSETS=assets SB_SHOT="$T/$1.png" SB_SHOT_FRAME=400 SB_SHOT_EXIT=1 "$BIN" > "$T/$1.log" 2>&1) & local P=$!
  for _ in $(seq 1 30); do sleep 1; grep -q "\[iptv\] \(.* lists:\|fetch failed\)" "$T/$1.log" 2>/dev/null && break; done; kill $P 2>/dev/null || true; wait $P 2>/dev/null || true; }
run x '{"type":"xtream","server":"mock.aio","user":"mock","pass":"mock"}'
run m '{"type":"m3u","url":"http://mock.aio/get.php?username=mock&password=mock&type=m3u_plus"}'
run w '{"type":"xtream","server":"http://mock.aio","user":"mock","pass":"wrong"}'
fail=0; want() { grep -q "$2" "$T/$1.log" || { echo "FAIL $1: no \"$2\""; fail=1; }; }
want x "\[iptv\] Xtream lists: 12 channels in 5 tabs, 6 films, 2 series"
want m "\[iptv\] M3U lists: 12 channels in 5 tabs, 6 films, 1 series, 4 episodes"
want w "fetch failed (Xtream): Wrong user name or password."
want x "\[addons\] sync: the IPTV addon, 13 catalogs"   # 3 film groups, 2 series groups, 5 live tabs, 3 searches: the groups are the rows
if grep -h "mock\.aio\|mock/mock\|username=\|password=" "$T"/*.log; then echo "FAIL: the log names the provider or its credentials"; fail=1; fi
[ $fail = 0 ] && echo "iptv: ok"; exit $fail
