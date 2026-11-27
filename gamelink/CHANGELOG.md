# Changelog

GameLink's changes on top of upstream Sunshine, newest first. Each entry says what was wrong or missing, what
changed (with the files or identifiers involved), and how it was checked. Upstream's own changes are not listed here.

## [gamelink]

### Build scripts for the Windows host
- The fork had no way to build on g1 from the Mac.
- `gamelink/scripts/remote-build.sh` wakes g1 with Wake-on-LAN (`wake-g1.sh`), pushes the current commit straight to
  g1 over SSH (GitHub is not involved), checks out the pushed branch there and runs `g1-build.ps1` with MSYS2 UCRT64.
  `g1-deps.sh` installs the build dependencies once. Setup is in `gamelink/README.md`.
- g1's SSH shell is cmd, so the git pack helpers run with MSYS2's PATH (`remote.g1.uploadpack` / `receivepack`).
- Built `build\sunshine.exe` on g1 from `gamelink/build-scripts`.
