# IPTV Origin for LG webOS (unofficial)

> **Built on [stremio-origin](https://github.com/stremio-origin/webos)** by way of
> [AIOStreams Origin](https://github.com/Abdelrahman-7gab/aiostreams-origin). It is stremio-origin's fast native TV app
> (its screens, player, subtitles and speed) with one source only: **your IPTV provider**, fetched by the TV itself.
> All credit for the app goes to the stremio-origin authors; see [Licences and credits](#licences-and-credits).

A native IPTV app for LG webOS TVs. Sign in with your IPTV provider (Xtream Codes, or an M3U playlist URL), then
watch its films, series and live channels. There is no Stremio or AIOStreams account, server or addon.

Unofficial, and not affiliated with Stremio, Stremio Origin, AIOStreams or LG.

## What you get
- **Sign-in is your IPTV provider.** Pick Xtream Codes (server, user name, password) or M3U (playlist URL), then
  press **Save and test**. The details stay on the TV (`iptv.json`, readable by the app only).
- **Three tabs: Series, Movies (the start page) and Live TV.**
  - Movies has one row for each of your provider's film categories (for example "Top 10 Egyptian movies").
  - Series has one row for each of its series categories.
  - Live TV opens All channels: a tab for each live category, channel up/down zapping, and HLS-to-TS failover.
  - A provider with more than 60 film or series categories gets one "Other" row for the rest.
- **Search** (the corner icon, or the green key) covers films, series and channels. Each result is marked
  **Movie**, **Series** or **Live**.
- The player, subtitles, Continue Watching, the library (kept on this TV), Player Studio, Home Studio, languages
  and other general settings are the same as stremio-origin's.
- The app id is `io.github.abdelrahman7gab.iptvorigin`, so it installs next to AIOStreams or Stremio Origin.
- The update check reads this repository's releases.

## Download
Get the latest `io.github.abdelrahman7gab.iptvorigin_<version>_arm.ipk` from the
[releases page](https://github.com/Abdelrahman-7gab/iptv-origin/releases/latest) and install it as below.

## Android phones and tablets
Get `iptv-origin-android-phone_<version>-arm64-v8a.apk` from the same releases page (use `-armeabi-v7a` on an older
32-bit phone), open it on the phone and allow installing from your browser or file manager. Sign in with your
provider as on the TV. Home has a Live TV row and a row for each provider category, with Series and Movies filters,
and Search splits its results into Movies, Series and Live TV. The phone app is built on stremio-origin's
[android-phone](https://github.com/stremio-origin/android-phone) app (GPL-3.0), by way of AIOStreams Origin.

## Install on Android TV with Downloader
The easiest way: no computer, nothing to type but a number.

**Downloader code: `7998191`** (or `aftv.news/7998191` in any browser)

1. On the TV, install **Downloader** (by AFTVnews) from the Google Play Store or Amazon Appstore.
2. Allow it to install apps: Settings → Apps → Security & restrictions (Fire TV: Settings → My Fire TV →
   Developer options) → **Unknown sources** → turn on **Downloader**.
3. Open Downloader, type the code above in the address box and press **Go**. (Instead of the code you can type
   the full address: `https://github.com/Abdelrahman-7gab/iptv-origin/releases/latest/download/iptv-origin-androidtv.apk`)
4. When it finishes downloading, press **Install**, then **Open**. Downloader offers to delete the file afterwards:
   say yes.

The code always gets the newest Android TV version. To update later, do the same again, or use the app's own
update notice.

## Install on your TV
You need an LG account and the TV in Developer Mode:
1. On the TV, install **Developer Mode** from the LG Content Store and sign in with your LG account.
2. Turn **Dev Mode Status** on (the TV restarts), then turn **Key Server** on.

**Without a terminal:** use [webOS Dev Manager](https://github.com/webosbrew/dev-manager-desktop). Add the TV, type
the passphrase shown in the Developer Mode app, then install the `.ipk`.

**With a terminal** (the [webOS CLI](https://webostv.developer.lge.com/develop/tools/cli-installation), `npm i -g @webos-tools/cli`):
```sh
ares-setup-device                 # add the TV: its IP, port 9922, user "prisoner"
ares-novacom --device tv --getkey # then type the 6-character passphrase from the Developer Mode app yourself
ares-install --device tv io.github.abdelrahman7gab.iptvorigin_<version>_arm.ipk
```
Developer Mode lasts a limited time. Open the Developer Mode app now and then and press **Extend**. If it runs out,
LG removes the apps you installed this way.

## If nothing plays
Most providers send video over plain http (port 80). Some home connections intercept all plain http. For example,
WE / TE Data in Egypt sends every http request to a notice page once a line has used its monthly quota. When that
happens, the lists still load but nothing plays. To fix it:
- Check your quota, then restart the router.
- Open `http://example.com` in a browser on the same Wi-Fi to see whether plain http works.
- A VPN on the router also gets around it.

For a diagnosis, launch the app with `{"iptvProbe":1}`. It logs where a few links lead, by kind only, with no
addresses or logins. Design, limits and the mock provider are in [docs/IPTV.md](docs/IPTV.md).

## Build it yourself (Apple silicon Mac)
```sh
tools/setup-toolchain.sh   # zig and the webOS SDK into toolchain/ (~400 MB, once)
tools/build.sh mac --run   # Mac preview (needs Homebrew sdl2)
tools/build.sh webos       # the TV binary
tools/package.sh           # build/<id>_<version>_arm.ipk
tests/iptv/run.sh          # the IPTV addon against the mock provider
tools/release-all.sh       # every release file into build/release-<version>/
tools/tv-link.sh v<version> # after publishing ANY release (phone-only too): attaches iptv-origin-androidtv.apk, the Downloader link
```
Every build is IPTV-only (`-DSB_IPTV=1 -DSB_IPTVONLY=1`). The AIOStreams code from upstream is still in the tree,
but this build never uses it, which keeps merges from aiostreams-origin simple. `tools/make-icons.py` draws the icon.

## Privacy
The app talks only to the IPTV provider you set up, plus the logo and poster addresses that provider lists. It never
writes your provider's details to the logs, and it sends no crash reports, logs or analytics.

## Licences and credits
This combined work is AGPL-3.0 ([LICENSE](LICENSE)). The parts from stremio-origin stay GPL-3.0 (GPLv3 §13 allows
the combination).
- [stremio-origin/webos](https://github.com/stremio-origin/webos) (GPL-3.0): the app itself (almost all of `src/`,
  `assets/`, `tests/` and most of `tools/`). Its licence is in `third_party/licenses/stremio-origin-LICENSE`, and the
  per-file notices are kept.
- [AIOStreams Origin](https://github.com/Abdelrahman-7gab/aiostreams-origin) (AGPL-3.0): the fork this app comes
  from, which first carried the on-TV IPTV addon.
- [IPTV-Stremio-Addon](https://github.com/Abdelrahman-7gab/IPTV-Stremio-Addon) and its upstream
  [Inside4ndroid/IPTV-Stremio-Addon](https://github.com/Inside4ndroid/IPTV-Stremio-Addon) (MIT): the concept and the
  provider handling (Xtream Codes, M3U) that `src/core/iptvaddon.c` ports to C.
- [openlgtv/buildroot-nc4](https://github.com/openlgtv/buildroot-nc4): the webOS SDK the build uses.
- The third-party libraries are listed in `third_party/licenses/README.txt`: FreeType, HarfBuzz, FriBidi, libass,
  cJSON, stb, qrcodegen, libwebp, SDL2, micro-ecc, crypto-algorithms, FFmpeg (optional), libdovi (optional), and
  the Lucide and Phosphor icons.
