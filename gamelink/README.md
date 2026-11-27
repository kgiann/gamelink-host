# gamelink-host

GameLink's fork of [LizardByte/Sunshine](https://github.com/LizardByte/Sunshine). GameLink-specific files live under
`gamelink/`, so rebasing on upstream stays simple. `master` tracks upstream; work happens on `gamelink/*` branches.

## Building on the Windows host (g1)

One-time setup on g1:

1. `winget install MSYS2.MSYS2` and `winget install OpenJS.NodeJS.LTS`
2. In an MSYS2 UCRT64 shell: `gamelink/scripts/g1-deps.sh`
3. Clone into `C:\Users\kgiann\code\gamelink-host` with `--recurse-submodules`

From the Mac, on any branch:

```bash
gamelink/scripts/remote-build.sh
```

It pushes the branch, wakes g1 with Wake-on-LAN if it is asleep, and runs `g1-build.ps1` there. The output is
`build\sunshine.exe` on g1. Pass `--reconfigure` after CMake changes. Override the host with `GAMELINK_HOST`,
`GAMELINK_HOST_MAC` and `GAMELINK_BROADCAST`.
