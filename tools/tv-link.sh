#!/usr/bin/env bash
# tv-link.sh TAG: attaches the newest Android TV APK to release TAG as iptv-origin-androidtv.apk, a name with no
# version, so releases/latest/download/iptv-origin-androidtv.apk (the Downloader code) always works.
# Run it after every release, phone-only ones too. The in-app updater ignores this name (it looks for
# iptv-origin-androidtv_<version>.apk). From AIOStreams Origin's tools/tv-link.sh.
set -euo pipefail
TAG=${1:?usage: tools/tv-link.sh TAG}
R=Abdelrahman-7gab/iptv-origin F=iptv-origin-androidtv.apk
T=$(mktemp -d); trap 'rm -rf "${T:?}"' EXIT
src=""
for t in $(gh release list -R $R --limit 50 --exclude-drafts --exclude-pre-releases --json tagName --jq '.[].tagName'); do
  a=$(gh release view "$t" -R $R --json assets --jq '[.assets[].name|select(startswith("iptv-origin-androidtv_"))][0] // empty')
  [ -n "$a" ] && { src="$t $a"; break; }
done
[ -n "$src" ] || { echo "no Android TV APK in any release"; exit 1; }
set -- $src; echo "using $2 from $1"
gh release download "$1" -R $R -p "$2" -D "$T"
want=$(gh api "repos/$R/releases/tags/$1" --jq ".assets[]|select(.name==\"$2\")|.digest" | sed 's/^sha256://')   # (gh release view gives no digest)
got=$(shasum -a 256 "$T/$2" | cut -c1-64); [ "$want" = "$got" ] || { echo "checksum mismatch for $2"; exit 1; }
cp "$T/$2" "$T/$F"
gh release download "$TAG" -R $R -p SHA256SUMS -D "$T/s" 2>/dev/null || mkdir -p "$T/s"
{ grep -v " $F\$" "$T/s/SHA256SUMS" 2>/dev/null || true; (cd "$T" && shasum -a 256 "$F"); } > "$T/SHA256SUMS"
gh release upload "$TAG" -R $R --clobber "$T/$F" "$T/SHA256SUMS"
echo "attached $F to $TAG"
