# Notes for agents

IPTV Origin shares its engine, tools and layout with AIOStreams Origin. The owner's rules, and the skills for
installing on devices, releasing and deploying the server, live in that repo:
`Abdelrahman-7gab/aiostreams-origin` → `CLAUDE.md` and `.claude/skills/`. Read them first.

Specific to IPTV Origin:
- Ask the owner before publishing any release.
- Files: `io.github.abdelrahman7gab.iptvorigin_<v>_arm.ipk` (LG), `iptv-origin-androidtv_<v>.apk` (Android TV),
  `iptv-origin-android-phone_<v>-<abi>.apk` (phones). After every release run `tools/tv-link.sh v<version>`.
- This repo is public: no network addresses, passphrases, tokens, keys or provider details in it.
