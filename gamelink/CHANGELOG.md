# Changelog

GameLink's changes on top of upstream Sunshine, newest first. Each entry says what was wrong or missing, what
changed (with the files or identifiers involved), and how it was checked. Upstream's own changes are not listed here.

## [main]

### Display changes stick after wake
- After g1 woke, the virtual display did not stay the only or primary display: Windows restored its saved layout a
  moment after the switch, so Steam and games opened on the physical monitor. Upstream regression
  SunshineStream/Sunshine#5942 (display changes no longer saved to Windows' display database).
- `src/display_device.cpp` passes `true` to `WinDisplayDevice` again, the candidate fix from upstream #6140.
- Checked on g1 after a wake: the Dell stays off while streaming and the game opens on the virtual display.

### Host renamed to GameLink
- The fork still presented itself as Sunshine.
- `project(GameLink)`, so logs, tray and version strings say GameLink; on Windows the host builds as `gamelink.exe` and
  the service as `gamelinksvc.exe` registered as `GameLinkService` (`gamelink/cmake/branding.cmake`, overridable names
  in `tools/sunshinesvc.cpp`). Config files are `gamelink.conf`, `gamelink.log`, `gamelink_state.json`. The English web
  UI says GameLink.

### Native stream shell (Windows)
- The taskbar, cursor and Steam focus were handled by prep-cmd scripts on g1, which were not crash-safe; there was no
  sleep on disconnect and no way for the client to tell a GameLink host.
- New conf-only options, all off by default: `gamelink_hide_cursor`, `gamelink_hide_taskbar`, `gamelink_focus_steam`,
  `gamelink_sleep_on_disconnect`, `gamelink_sleep_delay`, `gamelink_keep_focus` (`src/gamelink/stream_shell.*`,
  `src/platform/windows/gamelink_shell.*`; hooks in `stream.cpp`, `config.cpp`, `main.cpp`). The taskbar is restored
  at startup if `config\gamelink_shell.state` says it was left hidden. Steam focus parks the cursor on the streamed
  display and reopens Big Picture there, unless a game is already running. A launch or resume request cancels a
  pending sleep. Keep focus brings the game or Big Picture back when the desktop stays in front for 5 s, as when a
  game hangs while quitting. `/serverinfo` adds `GameLinkVersion` and `GameLinkFeatures`.
- Cursor hiding also blanks the Windows system cursors while streaming, since a game's cursor showed up in the frame
  with capture-side hiding alone.
- Deployed on g1; the 43 new unit tests pass. Checked on a live stream from the Apple TV: taskbar hidden, Big Picture
  in front, sleep 30 s after disconnect. Cursor stays hidden in
  GTA V. Keep focus is not yet checked on a live stream.

### Host MAC and broadcast address out of git
- `wake-g1.sh` carried g1's MAC and the LAN broadcast address as defaults, in a public fork.
- They now come from an untracked file, `~/.config/gamelink/host.env` (or `GAMELINK_CONFIG`), or from the environment;
  the script says what to set when g1 is asleep and they are missing. The values were also removed from the branch's
  history.
- Ran `wake-g1.sh` with the config file in place and with it missing.

### `main` is the GameLink branch
- GameLink work had no home branch: `master` mirrored upstream and everything else was a `gamelink/*` branch.
- `main` now holds GameLink and is the fork's default branch on GitHub; `master` tracks `upstream/master` and is only
  fast-forwarded. Feature work goes on `gamelink/*` branches cut from `main`. `gamelink/README.md` says how to update.

### Build scripts for the Windows host
- The fork had no way to build on g1 from the Mac.
- `gamelink/scripts/remote-build.sh` wakes g1 with Wake-on-LAN (`wake-g1.sh`), pushes the current commit straight to
  g1 over SSH (GitHub is not involved), checks out the pushed branch there and runs `g1-build.ps1` with MSYS2 UCRT64.
  `g1-deps.sh` installs the build dependencies once. Setup is in `gamelink/README.md`.
- g1's SSH shell is cmd, so the git pack helpers run with MSYS2's PATH (`remote.g1.uploadpack` / `receivepack`).
- Built `build\sunshine.exe` on g1 from `gamelink/build-scripts`.
