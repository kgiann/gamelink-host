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

Run the unit tests too with `--tests` (turns on `BUILD_TESTS` in g1's build directory and runs `test_sunshine`
afterwards), or a subset with `--filter=GameLink*`. Over SSH there is no desktop, and the display and encoder tests
crash `test_sunshine`; skip them with
`--filter=-PlatformTestSuite.*:EncoderVariants/*:*Encoder*:*Display*:*Capture*`.

## Changelog and to-do

`CHANGELOG.md` at the repository root records GameLink's changes on top of upstream, newest first. Keep it short: an
entry only for important changes (what was wrong or missing, what changed, how it was checked), no housekeeping.
`TODO.md` is the to-do list; it is maintained by hand, so tick items off but do not restructure it.

## Stream shell options

GameLink adds these `gamelink.conf` options (code in `src/gamelink/stream_shell.*` and
`src/platform/windows/gamelink_shell.*`). They all default to off, so a config without them behaves like upstream.
They are not in the web UI, but the web UI keeps them when it saves the config. They take effect when the first client
connects and are undone when the last one disconnects.

| Option                         | Default    | Effect                                                                                     |
|--------------------------------|------------|--------------------------------------------------------------------------------------------|
| `gamelink_hide_cursor`         | `disabled` | Keep the cursor out of the stream; on Windows also blank the system cursors.                |
| `gamelink_hide_taskbar`        | `disabled` | Hide `Shell_TrayWnd` and every `Shell_SecondaryTrayWnd`, and keep them hidden. Windows.     |
| `gamelink_focus_steam`         | `disabled` | Close Start or flyouts, park the cursor, reopen Big Picture on the streamed display.         |
| `gamelink_keep_focus`          | `disabled` | Bring the game or Big Picture back, or close Start or a flyout, after 5 s in front.         |
| `gamelink_sleep_on_disconnect` | `disabled` | Sleep the host after the last client disconnects, unless one reconnects first. Windows.     |
| `gamelink_sleep_delay`         | `30`       | Seconds (0 to 3600) to wait before that sleep.                                             |

Details:

- **Cursor:** turns off the host's internal cursor drawing (`display_cursor`), the same switch as the cursor toggle
  shortcut. That is not enough once some games are running, because their cursor ends up in the captured frame, so on
  Windows it also replaces the system cursors with blank ones (`SetSystemCursor`), as the old prep script did, and puts
  copies of the originals back on stop. `gamelink_shell.state` lists `system_cursor` meanwhile; after a crash, startup
  reloads the cursor scheme with `SPI_SETCURSORS`. A game that draws its own cursor sprite still shows it.
- **Taskbar:** a helper thread on the `Default` desktop hides the taskbars, then re-hides them as soon as Explorer shows
  one (a `EVENT_OBJECT_SHOW` hook), when Explorer restarts (`TaskbarCreated`) and every second as a fallback. While the
  taskbar is hidden, `gamelink_shell.state` exists in the config directory. At startup the host shows the taskbar
  if that file exists or the option is on, so a crash or a killed process never leaves it hidden for longer than the
  restart of the host. The host runs as `SYSTEM` in the console session (session 1 on g1, same as Explorer), which is
  what makes these window calls possible from the service.
- **Steam focus:** the streamed display is the one `output_name` maps to, or the primary display. If a game is
  running (a fullscreen window that is not Steam's is in front, or Steam's `RunningAppID` for the console user is set,
  which also catches a game left in the background after a wake), it does nothing. Otherwise it moves the
  cursor to the right edge of the streamed display, closes Big Picture (`steam://close/bigpicture`) and reopens it so it
  opens there, then retries bringing it to the front for 20 s. Games that open on the monitor under the cursor or where
  Big Picture is then use the streamed display; a game that remembers its own monitor can still pick another one while
  a physical monitor is on (set its display to Auto or primary). To get past Windows' foreground lock it tries
  `SetForegroundWindow`, then attaching to the foreground thread's input, then a synthetic Alt tap.
- **Keep focus:** while a client is connected a watchdog looks at the foreground window every second. It remembers the
  last application window in front (the game, its launcher, a dialog). When the desktop, the taskbar or Explorer (or no
  window) has been in front for 5 s, it brings that window back, or Big Picture if it is gone, hidden or minimised, as
  when a game hangs while quitting. It never takes the foreground from an application or from Steam, so Steam's overlay
  and dialogs still work; a local user clicking the desktop during a stream gets Big Picture back after 5 s.
- **Sleep:** `SetSuspendState` (sleep, not hibernate, wake events allowed so Wake-on-LAN keeps working). A client's launch or
  resume request during the grace period cancels it, before its stream starts; the log says `GameLink: sleep cancelled`.
- **Client detection:** `/serverinfo` always has `<GameLinkVersion>1</GameLinkVersion>` and
  `<GameLinkFeatures>` with the enabled features, for example `cursor,taskbar,steam_focus,keep_focus,sleep` (empty if none).

These replace `C:\Scripts\SteamPrepare.ps1`, `SteamReset.ps1`, `HideTaskbar.ps1`, `HideSystemCursor.ps1` and
`FocusSteam.ps1` on g1. The g1 config for GameLink is:

```
gamelink_hide_cursor = enabled
gamelink_hide_taskbar = enabled
gamelink_focus_steam = enabled
gamelink_keep_focus = enabled
gamelink_sleep_on_disconnect = enabled
gamelink_sleep_delay = 30
dd_configuration_option = ensure_only_display
dd_config_revert_on_disconnect = enabled
```

`ensure_only_display` switches the physical monitor off while a client is connected. With it left on
(`ensure_primary`), Steam reopens Big Picture on the physical monitor even when the virtual display is primary and the
cursor is on it, and games launched from Big Picture follow it there.

## GameLink pad (controllers)

`gamepad_driver = gamelink` makes every client controller a **Nintendo Switch Pro Controller that Windows, SDL and
Steam see as a Bluetooth pad**. Steam draws a controller's battery only for Bluetooth pads, so this is what makes the
battery level the client reports show in Big Picture. Steam's UI code (`steamui\sp.js`) gates the battery icon on
`is_bluetooth`. Steam opens pads through SDL, and SDL decides Bluetooth from the compatible IDs of the HID device's
parent node. Virtual pads made with Windows' Virtual HID Framework (libvirtualhid, libvirtualgamepad) have no compatible
IDs, so they always count as wired USB.

How it works:

- `gamelink/driver` is a UMDF 2 HID minidriver, one instance per pad. It answers the Switch Pro's Bluetooth protocol
  (device info, SPI calibration reads, simple 0x3F and full 0x30 reports, IMU and player light subcommands, rumble).
  The protocol code is shared with the host in `src/gamelink/pad/switch_pro.cpp` (parts adapted from
  Nonary/libvirtualgamepad, MIT).
- Each pad is a root device node `ROOT\GAMELINKPAD\0000`-`0003` with the compatible ID `GAMELINKPAD\BTHENUM`. SDL only
  looks for the substring `BTHENUM`, and no Windows INF matches this ID, so driver ranking cannot pick the inbox
  Bluetooth HID driver instead.
- The host enables a slot's node when a client controller arrives and turns it off when the controller leaves or its
  client disconnects, so idle pads are not in Steam's list. A pad appears about 35 ms after enabling. The host sends
  state with vendor feature report 0xA0 and polls rumble from 0xA1 every 4 ms. At startup it turns off any pad a crash
  left enabled.
- Turning a pad off is an unplug, then a disable. Steam's web helper keeps every Switch pad open and vetoes a plain
  disable (Kernel-PnP event 225), and each vetoed attempt made Steam drop and re-add the pad. So the host first sends
  feature report 0xA2, and the driver fails its device (`WdfDeviceSetFailed`): Windows surprise-removes the pad, as
  when a Bluetooth pad goes out of range, and nothing can veto that. The next enable restarts a node left failed.
- Up to four pads. A fifth controller, or any controller while the driver is missing, falls through to libvirtualhid
  and then ViGEm as with `gamepad_driver = all`, so the libvirtualhid path stays usable.
- Gyro and accelerometer are requested from the client at 100 Hz. Touchpad events are dropped (the Pro Controller has
  none). The Switch player lights have no Moonlight equivalent, so they stay on the host.

### Build, install and remove the driver

Building needs Visual Studio 2022 Build Tools (C++ workload) and the Windows Driver Kit 10.0.26100. g1 has both since
2026-11-27 (`winget install Microsoft.VisualStudio.2022.BuildTools` with the VCTools workload, and
`winget install Microsoft.WindowsWDK.10.0.26100`). The host itself still builds with MSYS2.

From PowerShell on g1, in the checkout:

```powershell
gamelink\driver\build-driver.ps1                  # build\gamelinkpad\ (inf, dll, cat, cer) and build\gamelinkpadctl.exe
gamelink\driver\install-driver.ps1                # elevated
```

`build-driver.ps1` signs the catalog and DLL with a self-signed certificate, `CN=GameLink Pad Driver`. The certificate
is limited to code signing, is created on first use in the building user's `CurrentUser\My`, and its private key is
not exportable. `install-driver.ps1` trusts that certificate in `LocalMachine\Root` and `TrustedPublisher`, adds the
package to the driver store (`pnputil /add-driver`), and creates the four pad nodes, disabled. The driver runs in user
mode (WUDFHost), so Windows test-signing mode is not needed.

Remove everything (the nodes, the driver package and the certificate) with:

```powershell
gamelink\driver\uninstall-driver.ps1              # elevated
```

To update the driver, run `build-driver.ps1` then `install-driver.ps1` again. Each build gets a newer `DriverVer`, so
Windows takes the new package. Existing nodes pick it up when they are next enabled, or straight away after
`pnputil /restart-device "ROOT\GAMELINKPAD\0000"`.

`gamelinkpadctl.exe` (elevated) checks a pad without a stream:

- `status` lists the nodes.
- `enable N` and `disable N` switch a node.
- `unplug N` sends the unplug request (0xA2) to an enabled pad.
- `test N 40 60` enables slot N for 60 s with a 40 % discharging battery and presses B once a second.

`Steam\logs\controller.txt` shows a GameLink pad as `SDL Mapping for 57e/2009: 0500…`. The leading `0500` is SDL's
Bluetooth bus; a wired pad shows `0300`.

Then set `gamepad_driver = gamelink` in `gamelink.conf` and restart the service. The value is conf-only: the web UI's
driver list does not offer it, so set it in the file.

Buttons map by position: the client's bottom face button is where Nintendo prints B. To map by label instead, so the
bottom button is the Switch A button (and the left one Y), add `gamelink_pad_swap_face_buttons = enabled`, also
conf-only. Steam's own "Use Nintendo Button Layout" setting changes what Steam does with the buttons, on top of this.

## Running GameLink on g1

GameLink builds as `gamelink.exe` with the service wrapper `tools\gamelinksvc.exe`, registered as `GameLinkService`
(names in `gamelink/cmake/branding.cmake`). It reads `config\gamelink.conf`, `apps.json`, `gamelink_state.json`
(paired clients, web UI login) and `credentials\` next to the exe, logs to `config\gamelink.log`, and finds `assets\`
relative to its working directory, which the service sets to the install folder. The exe links only Windows DLLs.

g1 runs it from `C:\Program Files\GameLink` since 2026-11-27. Stock Sunshine stays installed in
`C:\Program Files\Sunshine` with `SunshineService` stopped and disabled, so going back is a service switch.

### Virtual HID Broker

`main` needs Virtual HID Broker `2026.914.1218.10` or newer (`LIBVIRTUALHID_MINIMUM_VERSION` in `CMakeLists.txt`);
g1 has exactly that. Its MSI installs silently only if the driver catalog's signer is already in
`LocalMachine\TrustedPublisher`. LizardByte signs with short-lived "David Lane" certificates, so each release may bring a
new one: without it `pnputil` fails with "publisher ... not yet established as trusted", the MSI returns 1603 and its
rollback leaves the old driver and broker removed. Either run the MSI interactively and accept the prompt, or add the
signer of `drivers\windows\libvirtualhid.cat` (from `msiexec /a` extraction) to `TrustedPublisher` first. The driver
script's transcript is `C:\ProgramData\libvirtualhid\install-driver.log`.

The `Reset-LibVirtualHID` scheduled task (restarts the driver, broker and `SunshineService` on boot and wake) is disabled:
the new driver has the resume fix, and the task would fail on the disabled `SunshineService` before re-enabling
Ethernet. If controllers stop working after a wake, fix that in GameLink rather than re-enabling the task as it is.

### Deploy an update

After `remote-build.sh`, from an elevated PowerShell on g1:

```powershell
$src = 'C:\Users\kgiann\code\gamelink-host\build'
$dst = 'C:\Program Files\GameLink'
Stop-Service GameLinkService
Copy-Item "$src\gamelink.exe" $dst -Force
Copy-Item "$src\tools\gamelinksvc.exe" "$dst\tools" -Force
Remove-Item "$dst\assets" -Recurse -Force
Copy-Item "$src\assets" "$dst\assets" -Recurse
Start-Service GameLinkService
```

The first install also created the folder, copied the stock config (`sunshine.conf` to `gamelink.conf`,
`sunshine_state.json` to `gamelink_state.json`, `apps.json`, `credentials\`), turned on the stream shell options,
emptied the app's `prep-cmd`, dropped `global_prep_cmd`, added an inbound firewall rule "GameLink" for `gamelink.exe`,
and registered the service:

```powershell
New-Service -Name GameLinkService -DisplayName 'GameLink Service' -StartupType Automatic `
  -BinaryPathName '"C:\Program Files\GameLink\tools\gamelinksvc.exe"'
```

Backups of the stock config, the task definition and the install logs are in `C:\Users\kgiann\gamelink-backup\`.
Check a deploy with `curl http://g1.lan:47989/serverinfo` (look for `GameLinkVersion`) and `GameLink:` lines in the log.

### Go back to stock Sunshine

```powershell
Stop-Service GameLinkService
Set-Service GameLinkService -StartupType Disabled
Set-Service SunshineService -StartupType Automatic
Start-Service SunshineService
```

Stock Sunshine still has its own config with the old prep-cmd scripts. Stock 2026.906 was built for the older broker,
so if controllers misbehave there, update stock Sunshine to 2026.914 or later. Re-enable `Reset-LibVirtualHID` only with
stock Sunshine. If a crash ever leaves the taskbar hidden while the host is not running, restarting Explorer brings it
back.
