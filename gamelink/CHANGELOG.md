# Changelog

GameLink's changes on top of upstream Sunshine, newest first. Each entry says what was wrong or missing, what
changed (with the files or identifiers involved), and how it was checked. Upstream's own changes are not listed here.

## [main]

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
