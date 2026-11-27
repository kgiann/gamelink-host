# gamelink-host

GameLink's fork of [LizardByte/Sunshine](https://github.com/LizardByte/Sunshine). GameLink-specific files live under
`gamelink/`, so rebasing on upstream stays simple. `master` mirrors upstream and is only ever fast-forwarded from it; `main` is the GameLink branch and the fork's default.
Feature work goes on short-lived `gamelink/*` branches cut from `main`. To take upstream changes, fast-forward `master`
(`git fetch upstream && git branch -f master upstream/master`), then merge `master` into `main`.
Changes are never proposed upstream: `upstream` is pull-only.

## Building on the Windows host (g1)

One-time setup on g1:

1. `winget install MSYS2.MSYS2` and `winget install OpenJS.NodeJS.LTS`
2. In an MSYS2 UCRT64 shell: `gamelink/scripts/g1-deps.sh`
3. Clone into `C:\Users\kgiann\code\gamelink-host` with `--recurse-submodules`, then in that clone:
   `git config receive.denyCurrentBranch updateInstead`

On the Mac, add g1 as a git remote (g1's SSH shell is cmd, so the pack helpers need MSYS2's PATH to find `git`):

```bash
git remote add g1 ssh://g1/c/Users/kgiann/code/gamelink-host
git config remote.g1.uploadpack "C:/msys64/usr/bin/env.exe PATH=/usr/bin git-upload-pack"
git config remote.g1.receivepack "C:/msys64/usr/bin/env.exe PATH=/usr/bin git-receive-pack"
```

Then, from any branch:

```bash
gamelink/scripts/remote-build.sh
```

It wakes g1 with Wake-on-LAN if it is asleep, pushes the current commit straight to g1 (GitHub is not involved),
and runs `g1-build.ps1` there. Commit first: only committed work reaches g1. The output is `build\sunshine.exe` on
g1. Pass `--reconfigure` after CMake changes. The host's MAC and broadcast address are not kept in git. Put them in an untracked file,
`~/.config/gamelink/host.env` (or the path in `GAMELINK_CONFIG`), which `wake-g1.sh` reads:

```bash
GAMELINK_HOST_MAC=aa:bb:cc:dd:ee:ff
GAMELINK_BROADCAST=192.0.2.255
# GAMELINK_HOST=g1   # optional, the ssh host name
```

The same variables set in the environment take the place of the file.

## Changelog and to-do

`gamelink/CHANGELOG.md` records GameLink's changes on top of upstream, newest first: add an entry with every change
(what was wrong or missing, what changed with the files or identifiers involved, how it was checked).
`gamelink/TODO.md` is the to-do list; it is maintained by hand, so tick items off but do not restructure it.
