# IPTV Origin: the IPTV-only build

`tools/build.sh` always builds with `-DSB_IPTV=1 -DSB_IPTVONLY=1`, into one package: `tools/package.sh` makes
`build/<id>_<version>_arm.ipk`. The app id is `io.github.abdelrahman7gab.iptvorigin`.

`SB_IPTV` turns on the on-TV IPTV addon, which came from AIOStreams Origin's "AIOStreams + IPTV" build. `SB_IPTVONLY`
makes that addon the only source:
- Being "signed in" means a provider is saved (`iptv.json`). The sign-in screen is the provider page
  (`screens/login.c`, `L.iptv == 2`). A successful Save and test goes into the app.
- The addon list is the IPTV addon alone. The library stays on the TV, and no AIOStreams call is ever made.
- Each film or series category of the provider is a catalog of its own (`grp_catalogs`). The first 59 are separate;
  past 60, the rest share "Other". Each catalog becomes a row: Movies (the Home board) shows the film groups, and
  Series (the old Discover board, as a Home-style board) shows the series groups. Rows load as they are reached, and
  only the first page of each is asked for.
- Live TV is the third tab. It opens All channels, with one tab per live category.
- Search results carry a "Movie", "Series" or "Live" chip.
- Settings has no AIOStreams, Stremio, Keys or Log out entries. "IPTV provider" opens the provider page, and Remove
  there signs out.

The AIOStreams sections below describe what the code does when `SB_IPTVONLY` is off (upstream AIOStreams Origin).

## Why

IPTV Stremio addons, such as [IPTV-Stremio-Addon](https://github.com/Abdelrahman-7gab/IPTV-Stremio-Addon) and its
upstream [Inside4ndroid/IPTV-Stremio-Addon](https://github.com/Inside4ndroid/IPTV-Stremio-Addon) (MIT), run in the
cloud. Many IPTV providers block cloud IP addresses, so the addon fails, even though playback happens on the TV anyway.
This build does the addon's work on the TV itself, over your home connection. The concept and edge cases come from
those addons (`addon.js`, `xtreamProvider.js`, `directProvider.js`). The code is a fresh C port, and no Node is involved.

## Design

`src/core/iptvaddon.c` is a built-in addon, like the AIOStreams one (`aioaddon.c`). `net.c` answers `iptv://` URLs
with Stremio-shaped JSON. `stremio.c` lists it as a second installed addon, named "IPTV", after AIOStreams.

- **Manifest**: `iptv.native`, types `tv`, `movie`, `series`, idPrefixes `iptv_`, resources catalog/meta/stream.
  - One `tv` catalog per live category. These become the All channels hub tabs and the Home "Live now" band. After
    59 categories, the rest share one "Other" tab (the hub holds 70 tabs).
  - A `movie` and a `series` catalog, both named "IPTV". Home shows them as "IPTV · Movies" and "IPTV · Series".
    Their genre extra lists the provider's categories.
  - Three search catalogs (channels, films, series), each capped at 40 matches.
- **IDs**: Xtream uses `iptv_l<stream>` (live), `iptv_v<stream>.<ext>` (film), `iptv_s<series>` (series) and
  `iptv_e<episode>.<ext>:<s>:<e>` (episode). M3U uses `iptv_<l|v|s>h<hash>`.
- **Meta**:
  - Live: `get_short_epg` (limit 2, base64 titles) gives "Now: 20:00–21:00 title / Next: …" in the description.
  - Films: `get_vod_info` gives plot, genre, date, runtime, backdrop and rating.
  - Series: `get_series_info` is fetched when the title opens and gives seasons and episodes.
  - M3U titles are built from the playlist itself.
- **Streams**: every stream is named "IPTV".
  - Live Xtream channels have two streams: `live/u/p/<id>.m3u8` ("HLS") first, then `.ts` ("MPEG-TS"), so the live
    failover tries both.
  - Films use `movie/u/p/<id>.<ext>` and episodes use `series/u/p/<id>.<ext>`.
  - M3U entries use the playlist's own URL.
- **Keeping it apart from AIOStreams**:
  - `addons.c` never asks AIOStreams about an `iptv_` id.
  - Search never merges an IPTV title into an AIOStreams one with the same name.
  - Cards carry an "IPTV" chip, and the title page's meta line starts with "IPTV".
  - The source list shows "IPTV".
  - Server syncs keep IPTV library entries.

## Providers

- **Xtream Codes**: `player_api.php` with `get_live_categories`, `get_live_streams`, `get_vod_categories`,
  `get_vod_streams`, `get_series_categories`, `get_series`, `get_series_info`, `get_vod_info` and `get_short_epg`.
  - First, `user_info.auth` and the account status are checked.
  - The user name and password are percent-encoded.
  - Films and series are listed newest first.
- **M3U**: a playlist URL. Each entry takes the name after `#EXTINF`'s first unquoted comma, plus `tvg-logo`,
  `group-title` and `tvg-name`. An entry's kind is decided by the first rule that matches:
  1. `/movie/`, `/series/` or `/live/` in the URL.
  2. A series group or name (`SxxEyy`, "Season", group "series"/"show"). Episodes are grouped by series name.
  3. A movie, VOD or film group.
  4. A file extension of `.mp4`, `.mkv`, `.avi` or `.mov`.
  5. Anything else is live.

  The reference addon also treats names ending in "HD", "FHD" or "4K" as films. This build leaves that rule out,
  because it turns most live channels into films.
- **XMLTV EPG URL**: saved but not used yet (TODO). Xtream "now/next" comes from `get_short_epg`.

## Memory and speed

The TV has a 1.2 GB budget, and providers list tens of thousands of entries.

- Lists are fetched and parsed on a background thread (`aio_bg`). The drawing thread never waits.
- Each entry takes 24 bytes plus its strings in one pool. The JSON is scanned in place, with no cJSON tree.
- The parsed lists are cached in `iptv.cache` (mode 0600) under the app's data folder. They refresh every 6 hours
  (10 minutes after a failure), and also on "Refresh now" or a settings change.
- Catalogs page 200 channels or 100 films/series at a time (the app reads at most 200 items from each later page).
  Live keeps up to 4000 channels per category in the IPTV build (1000 in the plain one), so a very large "Other" tab
  stops at 4000.

Measured on the Mac with the big mock (`AIO_MOCK_IPTV_BIG=1`: 20,000 channels in 80 categories, 30,000 films, 3,000 series):

| | Result |
|---|---|
| Parsed lists | 9.6 MB in memory, 5.6 MB on disk, 0.1 s to fetch and parse from the in-process mock |
| Peak process size, first fetch | 306 MB (the mock's own copies of the lists are included) |
| Peak process size, from the disk copy | 229–231 MB (with All channels open: 62 tabs, 18,750 channels) |
| Plain build, same Mac and mock data | 189 MB |
| M3U playlist, 50,000 entries | 9.5 MB in memory, peak 217 MB |

A real provider adds network time, and on the TV the ARM CPU parses more slowly than the Mac.

## Settings

Settings has an IPTV item (IPTV build only). It opens a page in the sign-in style, with the same on-screen keyboard:

- Source (Xtream Codes or M3U playlist).
- For Xtream: server, user name and password (masked).
- For M3U: playlist URL.
- EPG URL (optional).
- **Save and test**: saves the details, fetches the lists, and shows "N channels · N films · N series" or the error.
- **Refresh now** and **Remove**.

The details are kept in `iptv.json` (mode 0600) on the TV only. After any change, the addons sync again, and Live and
Home refresh.

## Privacy

- The app contacts only the server or playlist you configured, plus the logo and poster URLs the provider lists.
- Logs never contain URLs, user names, passwords or the provider's host. Lines say `[iptv] Xtream lists: N channels…`,
  and meta timings name the host class ("hosted").
- Credentials in memory are wiped after each request URL is built.

## Testing on the Mac

```sh
tools/build.sh mac
AIO_MOCK=1 SB_ASSETS=assets build/mac/aiostreams
tests/iptv/run.sh
```

The sign-in page opens. Without a saved provider, its form is pre-filled with the mock (`mock.aio` / `mock` / `mock`).
The fake Xtream server lives in `src/core/mock.c` and `tools/mock.json` (key `iptv`).

- Password `wrong` gives "Wrong user name or password."
- `http://mock.aio/get.php?username=mock&password=mock` serves the same data as an M3U playlist.
- Channels 101 (no HLS) and 111 (off air) exercise the failover.
- `AIO_MOCK_IPTV_BIG=1` serves the big lists.
- `SB_SEARCH_Q=<words>` (mock only) types a search for scripted screenshots.

## Known limits / to confirm on a real provider and TV

- Some panels block unknown User-Agents. The app sends `AIOStreams-webOS/<version>`.
- Some panels mishandle percent-encoded credentials in stream paths.
- `get_short_epg` times are shown in the provider's clock.
- The EPG is shown only in a channel's description. The Live UI does not show channel descriptions yet.
- Xtream catch-up and timeshift are not supported, and the XMLTV EPG URL is not used yet.
- An M3U series is grouped by name. Episodes without SxxEyy are numbered in playlist order.
- The rating from Xtream (`rating`) shows with the IMDb badge, as the provider usually copies it from TMDB or IMDb.
