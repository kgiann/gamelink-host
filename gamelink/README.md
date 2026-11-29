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
`--filter=-PlatformTestSuite.*:EncoderVariants/*:*Encoder*:*Display*:*Capture*`. The tests create real virtual pads,
keyboards and mice on g1 and switch its default audio device, so `--tests` refuses to run them while a client is
connected to the installed host (exit code 3). `/serverinfo` alone can't tell: it reports `SUNSHINE_SERVER_BUSY`
whenever the Big Picture app session is open, client or not. So when it is busy, the script counts the
`CLIENT CONNECTED`, `CLIENT DISCONNECTED` and `Ping Timeout` lines in `C:\Program Files\GameLink\config\gamelink.log`
(or `GAMELINK_LOG`), and refuses if a client is left or the log can't be read. Pass `--tests-while-streaming` to run
them anyway, and do not start `test_sunshine.exe` by hand during a stream.

## Changelog and to-do

`CHANGELOG.md` at the repository root records GameLink's changes on top of upstream, newest first. Keep it short: an
entry only for important changes (what was wrong or missing, what changed, how it was checked), no housekeeping.
`TODO.md` is the to-do list; it is maintained by hand, so tick items off but do not restructure it.

## Stream shell options

GameLink adds these `gamelink.conf` options (code in `src/gamelink/stream_shell.*` and
`src/platform/windows/gamelink_shell.*`). They are all on by default; set one to `disabled` to get upstream's
behaviour back. They are on the web UI's GameLink configuration tab (see [Web UI](#web-ui)). They take effect when
the first client connects and are undone when the last one disconnects.

| Option                         | Default    | Effect                                                                                     |
|--------------------------------|------------|--------------------------------------------------------------------------------------------|
| `gamelink_hide_cursor`         | `enabled`  | Keep the cursor out of the stream; on Windows also blank the system cursors.                |
| `gamelink_hide_taskbar`        | `enabled`  | Hide the taskbars and keep them hidden; cover the desktop with black. Windows.              |
| `gamelink_focus_steam`         | `enabled`  | Close Start or flyouts, park the cursor, reopen Big Picture on the streamed display.         |
| `gamelink_keep_focus`          | `enabled`  | Bring the game or Big Picture back, or close Start or a flyout, after 5 s in front.         |
| `gamelink_sleep_on_disconnect` | `enabled`  | Sleep the host after the last client disconnects, unless one reconnects first. Windows.     |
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
  restart of the host. The same thread keeps a black window (`GameLinkDesktopCover`) over the streamed display,
  directly in front of the desktop and behind every application window, so the desktop, its icons and its wallpaper
  never show in the stream, for example between two games or while Big Picture comes back. It never takes the
  foreground, is not in Alt+Tab, and goes away with the host, so there is nothing to undo after a crash. The host runs
  as `SYSTEM` in the console session (session 1 on g1, same as Explorer), which is
  what makes these window calls possible from the service.
- **Steam focus:** the streamed display is the one `output_name` maps to, or the primary display. If a game is
  running (a fullscreen window that is not Steam's is in front, or Steam's `RunningAppID` for the console user is set,
  which also catches a game left in the background after a wake), it does nothing. Otherwise it moves the
  cursor to the right edge of the streamed display, closes Big Picture (`steam://close/bigpicture`) and reopens it so
  it opens there, then retries bringing it to the front for 20 s; the reopened Big Picture plays Steam's startup movie.
  Meanwhile the desktop cover (see Taskbar) is raised on top of everything, so Steam's own window and Big Picture
  opening in a window before it goes fullscreen never show; it drops back once Big Picture is in front and fills the
  stream (at most 6 s).
  A client that will launch a game as soon as the stream starts (the GameLink client's Top Shelf) adds
  `gamelinkDirectLaunch=1` to its `/launch` or `/resume` request: that stream does not restart Big Picture, so no
  startup movie or its sound plays before the game, and Big Picture is only resized to the streamed display. A Steam
  launch (`/gamelink/steam/launch`) also stops a focus still running, so it does not pull Big Picture over the game.
  Games that open on the monitor under the cursor or where
  Big Picture is then use the streamed display; a game that remembers its own monitor can still pick another one while
  a physical monitor is on (set its display to Auto or primary). To get past Windows' foreground lock it tries
  `SetForegroundWindow`, then attaching to the foreground thread's input, then a synthetic Alt tap.
- **Keep focus:** while a client is connected a watchdog looks at the foreground window every second. It remembers the
  last application window in front (the game, its launcher, a dialog). When the desktop, the taskbar or Explorer (or no
  window) has been in front for 5 s, it brings that window back, or Big Picture if it is gone, hidden or minimised, as
  when a game hangs while quitting. It never takes the foreground from an application or from Steam, so Steam's overlay
  and dialogs still work; a local user clicking the desktop during a stream gets Big Picture back after 5 s. It also
  keeps Big Picture filling the streamed display: Windows moves and resizes windows when the virtual display and the
  physical monitor swap at each disconnect and reconnect, and Big Picture does not size itself back, so after a game
  it could come back at a quarter of the display. Bringing Big Picture to the front (Steam focus, keep focus,
  `quit_game`, `focus_steam`) resizes it too.
- **Sleep:** `SetSuspendState` (sleep, not hibernate, wake events allowed so Wake-on-LAN keeps working). A client's launch or
  resume request during the grace period cancels it, before its stream starts; the log says `GameLink: sleep cancelled`.
- **Client detection:** `/serverinfo` always has `<GameLinkVersion>1</GameLinkVersion>` and
  `<GameLinkFeatures>` with the enabled features, for example `cursor,taskbar,steam_focus,keep_focus,sleep` (empty if none;
  `virtual_display` is added when the GameLink virtual display is on, `actions` when the host actions API is).

These replace `C:\Scripts\SteamPrepare.ps1`, `SteamReset.ps1`, `HideTaskbar.ps1`, `HideSystemCursor.ps1` and
`FocusSteam.ps1` on g1.

GameLink also changes two upstream defaults: `dd_configuration_option` is `ensure_only_display` (upstream: `disabled`)
and `dd_config_revert_on_disconnect` is `enabled` (upstream: `disabled`), in the host and in the web UI.
`ensure_only_display` switches the physical monitor off while a client is connected. With it left on
(`ensure_primary`), Steam reopens Big Picture on the physical monitor even when the virtual display is primary and the
cursor is on it, and games launched from Big Picture follow it there. Reverting on disconnect gives the monitor back
and removes the virtual display when the last client leaves, rather than when the app quits.

So a GameLink install with both drivers needs none of the GameLink options. g1's `gamelink.conf` sets only
`gamelink_pad_swap_face_buttons = enabled` and `gamepad = switch` on top of upstream options such as `mouse`.

## GameLink pad (controllers)

`gamepad_driver = gamelink`, the default on Windows, makes every client controller a **Switch Pro Controller, DualSense
or Xbox Wireless Controller that Windows, SDL and Steam see as a Bluetooth pad**. Steam draws a controller's battery only for Bluetooth
pads, so this is what makes the battery level the client reports show in Big Picture. Steam's UI code
(`steamui\sp.js`) gates the battery icon on `is_bluetooth`. Steam opens pads through SDL, and SDL decides Bluetooth from
the compatible IDs of the HID device's parent node. Virtual pads made with Windows' Virtual HID Framework
(libvirtualhid, libvirtualgamepad) have no compatible IDs, so they always count as wired USB.

Which kind a controller becomes follows the `gamepad` setting:

| `gamepad` | Pad |
| --- | --- |
| `auto` (default) | From the type the client reports: Nintendo → Switch Pro, PlayStation → DualSense, Xbox → Xbox. A controller the client cannot identify becomes a DualSense. |
| `switch` | Always Switch Pro |
| `ds4`, `ds5` | Always DualSense |
| `x360`, `xone`, `xseries` | Always Xbox |

The GameLink client sets the reported type per controller ("Report to Host As" on the controller's remap screen), so
with `auto` each controller can be a different kind.

| Kind | Nodes | IDs | Battery in Steam | Gyro | Notes |
| --- | --- | --- | --- | --- | --- |
| Switch Pro | `0000`-`0003` | 057E:2009 | yes | yes | Checked on g1. Touchpad dropped. |
| DualSense | `0004`-`0007` | 054C:0CE6 | expected | yes | Steam opens it as Bluetooth (checked on g1 with `gamelinkpadctl test 4`). Follows SDL's HIDAPI PS5 Bluetooth path. Touchpad not forwarded yet. |
| Xbox | `0008`-`0011` | 045E:0B13 | no | no | Checked on g1. Steam opens it through Windows' xinputhid filter and XInput (see below), which give it no battery level. |

How it works:

- `gamelink/driver` is a UMDF 2 HID minidriver, one instance per pad. The node number picks the kind
  (`gamelink::pad::kind_of_node`), and the kind's `gamelink::pad::device_t` answers its console protocol. The protocol
  code is shared with the host in `src/gamelink/pad/`: `switch_pro.cpp` (device info, SPI calibration reads, simple
  0x3F and full 0x30 reports, IMU and player light subcommands, rumble; parts adapted from Nonary/libvirtualgamepad,
  MIT), `dualsense.cpp` (CRC-sealed 0x31 reports, pairing, firmware and calibration feature reports, rumble and player
  LEDs from the 0x31 output) and `xbox.cpp` (0x01 state, 0x04 battery and 0x03 rumble reports). Layouts follow SDL's
  HIDAPI drivers, which is what Steam reads them with.
- Each pad is a root device node `ROOT\GAMELINKPAD\0000`-`0011` with the compatible ID `GAMELINKPAD\BTHENUM`. SDL only
  looks for the substring `BTHENUM`, and no Windows INF matches this ID, so driver ranking cannot pick the inbox
  Bluetooth HID driver instead.
- Xbox pads need Microsoft's xinputhid filter. On Windows, SDL (and so Steam) treats a 045E:0B13 pad as an XInput
  device: its DirectInput backend skips it, and its HID backend skips every `\\?\HID#` Xbox pad. Without xinputhid,
  XInput never lists the pad, so Steam never opens it. So the Xbox nodes' first hardware ID is
  `GAMELINKPAD\VID_045E&PID_0B13&IG_00` (then `ROOT\GAMELINKPAD` for the driver INF). HIDClass names a pad's HID
  collection after its parent's hardware IDs, which makes it `HID\VID_045E&PID_0B13&IG_00`. Windows' own
  `xinputhid.inf` matches that ID and puts the filter on the collection, as for a real pad. xinputhid reads the pad by its
  usages, so the Xbox pad presents the real controller's Bluetooth report descriptor, with GameLink's battery and
  feature reports added as vendor reports at the end.
- The host enables a node when a client controller arrives and turns it off when the controller leaves or its client
  disconnects, so idle pads are not in Steam's list. A pad appears about 35 ms after enabling. The host sends state
  with vendor feature report 0xA0 and polls rumble from 0xA1 every 4 ms. At startup it turns off any pad a crash left
  enabled.
- Turning a pad off is an unplug, then a disable. Steam's web helper keeps every Switch pad open and vetoes a plain
  disable (Kernel-PnP event 225), and each vetoed attempt made Steam drop and re-add the pad. So the host first sends
  feature report 0xA2, and the driver fails its device (`WdfDeviceSetFailed`): Windows surprise-removes the pad, as
  when a Bluetooth pad goes out of range, and nothing can veto that. The next enable restarts a node left failed.
- Each pad has a Bluetooth address, which is also its HID serial number, the address in the Switch Pro's device info
  and the DualSense's pairing report. Steam files a controller's settings and name under it
  (`Steam Controller Configs\<account>\config\preferences_NSP<address>.vdf` for a Switch Pro, `DS<address>` for a
  DualSense; Xbox pads by model). Without more, a pad has its node's address `02:47:4C:50:41:<node>`. The GameLink
  client sends `GET /gamelink/pads?uniqueid=…&pads=<base64url JSON>` before it reports controllers: per controller
  number an `id`, the user's `name`, the `type` and, when the Apple TV knows it, the controller's real `address`. The
  host keeps that table for the client's streaming session (`src/gamelink/pad_identity.*`) and gives the pad the
  controller's own address (else `02` and five bytes of SHA-256 of `gamelink-pad:<id>`; never one another active pad
  has). It writes the address to `GameLinkAddress` (REG_BINARY) in the node's `Device Parameters` key before enabling
  the node, where the driver reads it in device add, and removes it when the node is turned off. A node still up
  with another address is restarted. Before enabling, it also sets `"name"` in that controller's Steam preferences
  file to the client's name, keeping every other key, so Steam knows the 8BitDo as itself with the user's name
  (Big Picture shows it at once), and names the node "GameLink <name>" for Device Manager. A table that arrives after
  a controller's pad was made, and names it differently, makes that pad again with the new identity.
- A pad that has not appeared 5 s after a restart (Windows neither starts nor stops its node, as g1's node 8 did on
  2026-11-29) is left: its controller moves to the next free node, and new controllers skip that node until the
  host manages to turn it off. A reboot, or `pnputil /restart-device "ROOT\GAMELINKPAD\0008"`, frees it.
- Up to four pads of each kind. When the wanted kind has no free node, for example with a driver installed before the
  DualSense and Xbox nodes existed, the controller takes another GameLink kind. Only when every node is taken, or the
  driver is missing, does it fall through to libvirtualhid and then ViGEm as with `gamepad_driver = all`.
- Gyro and accelerometer are requested from the client at 100 Hz for Switch Pro and DualSense pads. The Switch player
  lights and DualSense lightbar have no Moonlight equivalent, so they stay on the host.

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

`install-driver.ps1` creates all twelve nodes; run it again after updating from a four-node install to add the
DualSense and Xbox nodes. It also removes and recreates Xbox nodes from installs before 2026-11-28, which lack the
xinputhid hardware ID.

`gamelinkpadctl.exe` (elevated) checks a pad without a stream (`N` is the node, 0-11):

- `status` lists the nodes.
- `enable N` and `disable N` switch a node.
- `unplug N` sends the unplug request (0xA2) to an enabled pad.
- `test N 40 60` enables slot N for 60 s with a 40 % discharging battery and presses B once a second.

`Steam\logs\controller.txt` shows a GameLink pad as `SDL Mapping for 57e/2009: 0500…` (`54c/ce6` for a DualSense,
`45e/b13` for an Xbox pad). The leading `0500` is SDL's Bluetooth bus; a wired pad shows `0300`.

Then restart the service. `gamepad_driver = gamelink` is the default on Windows, shown as "GameLink Pads" in the web
UI's driver list and as "Use GameLink pads" on its GameLink tab; set `all` to go back to upstream's
libvirtualhid-then-ViGEm order.

Buttons map by position: the client's bottom face button is where Nintendo prints B. To map by label instead on Switch
Pro pads, so the bottom button is the Switch A button (and the left one Y), add `gamelink_pad_swap_face_buttons =
enabled` (also on the GameLink tab). DualSense and Xbox pads always map by position, which matches their labels. Steam's own "Use Nintendo Button Layout" setting changes what Steam does with the buttons, on top of this.

## GameLink virtual display

`gamelink_virtual_display = enabled` makes the host **create its own virtual display at the mode the client asks for**
(the width, height and frame rate in its launch or resume request) when the first client connects, stream that
display, and remove it after the last client disconnects. The separately installed MTT Virtual Display Driver and its
fixed mode list are then not needed. The option is on by default on Windows (off elsewhere) and on the web UI's
GameLink tab. Code:
`src/gamelink/virtual_display.*` (options, mode choice, create/remove state machine) and
`src/platform/windows/gamelink_vdisplay*.*` (the driver client); the hooks are in `src/display_device.cpp`.

The driver is [SudoVDA](https://github.com/SudoMaker/SudoVDA) (MIT/CC0, the driver Apollo uses), built from a pinned
commit and signed by GameLink like the pad driver. The build patches one thing: SudoVDA hands out connector slots
round-robin, which gave every new display another monitor instance (`UID256`, `UID257`, ...) and device ID; the patched
driver takes the lowest free slot, so the GameLink display is always the same monitor. Why SudoVDA rather than Vibeshine's libvirtualdisplay: a small,
stable IOCTL protocol, crash safety built into the driver (below), HDR on Windows 11 24H2 and later (g1 runs 25H2), and no
third-party certificate to trust.

How it works:

- **Mode:** the client's size (clamped to 640x480 to 7680x4320) and frame rate. A client that sends no size gets
  1920x1080 at 60 Hz. A reconnect at the same mode keeps the display; another mode recreates it.
- **Display policy:** the existing `dd_*` options apply to the virtual display: the host points `output_name` at it
  (and back to the configured value afterwards), so `dd_configuration_option = ensure_only_display` makes it the only
  display while streaming and `dd_hdr_option` turns HDR on when the client asks for HDR. Resolution and refresh rate
  follow `dd_resolution_option` and `dd_refresh_rate_option` as before (both `automatic` by default). With
  `dd_configuration_option = disabled`, Windows simply extends the desktop onto the new display.
- **Removal:** on the last disconnect the host reverts the display layout as usual (`dd_config_revert_on_disconnect`,
  or when the app quits) and removes the virtual display once the revert has finished, so Windows goes back to the
  layout it had. If the revert has not finished `dd_config_revert_delay` plus 15 s later, the display is removed anyway
  and Windows falls back to the physical monitor. With revert on disconnect off and the app still running, the display
  stays until the app quits, as the layout does.
- **Crash safety:** SudoVDA removes every display it created when nobody has talked to it for 3 s (its watchdog,
  `HKLM\SOFTWARE\SudoMaker\SudoVDA\watchdog`), and the host pings it every second while a display exists. A crashed or
  killed host therefore loses the display within seconds and Windows brings the physical monitor back. The host
  also keeps `config\gamelink_vdisplay.state` while a display exists; at the next start it removes a display that is
  still there, after upstream's startup revert of the display layout.
- **Sleep:** with `gamelink_sleep_on_disconnect` the display is removed before the host sleeps (removal takes about
  `dd_config_revert_delay` after the disconnect, the sleep delay is longer). If the host sleeps mid-stream and the display
  is gone on wake, it is the same as a crash.
- **Fallback:** if the driver is missing or creating the display fails, the host logs it and streams the configured
  `output_name` instead, or the primary display when it is unset. A host without SudoVDA therefore streams as upstream
  does, with an error line in the log for each stream.
- `GameLinkFeatures` in `/serverinfo` lists `virtual_display` while the option is on.

The display shows up as monitor "GameLink" (`Root\SudoMaker\SudoVDA` adapter) with the same monitor ID every time, so
Windows and the display layer recognise it across sessions. SudoVDA renders on the GPU with the most video memory
(the RTX 5060 on g1, not the AMD iGPU); its `gpuName` registry value overrides that.

### Install, check and remove the driver

Needs the same Visual Studio 2022 Build Tools and WDK 10.0.26100 as the pad driver. From an elevated PowerShell on g1,
in the checkout:

```powershell
gamelink\vdd\install-vdd.ps1        # builds if needed, lists what it changes, asks, then installs
```

That one step trusts the self-signed certificate `CN=GameLink Display Driver` (code signing only, private key not
exportable, created on first build in the building user's `CurrentUser\My`) in `LocalMachine\Root` and
`TrustedPublisher`, adds the package to the driver store and creates the driver's root device. The driver runs in user
mode, so test-signing mode is not needed. `gamelink\vdd\build-vdd.ps1` builds without installing (output in
`build\gamelinkvdd\` and `build\gamelinkvddctl.exe`); run it and `install-vdd.ps1` again to update. An update
usually needs a reboot before Windows loads the new driver (the script says so); the old one keeps working until then.

Then restart `GameLinkService`; `gamelink_virtual_display` is on by default. `output_name` is only used when the
virtual display cannot be created, and with no stream running (at startup, the host probes encoders on it). Left
unset, both use the primary display.

`build\gamelinkvddctl.exe` (elevated, not while streaming) checks the driver without a stream: `status` prints the
protocol version and watchdog, `add 3840 2160 120 30` adds the GameLink display at that mode for 30 s, and `remove`
removes it.

Remove the driver, its device and certificate with:

```powershell
gamelink\vdd\uninstall-vdd.ps1      # elevated; set gamelink_virtual_display = disabled first
```

### Going back to the MTT driver

While the MTT driver is still installed, set `gamelink_virtual_display = disabled` and `output_name` to the MTT
display's device ID (`{9acddf6d-43cc-576e-9aff-0c5fc80b4cc8}` on g1), and restart `GameLinkService`: the host streams the
MTT display again, nothing else changes. Uninstall SudoVDA with
`uninstall-vdd.ps1` if wanted.

Once the virtual display has been checked on a live stream, MTT can be removed (elevated): `pnputil /remove-device
ROOT\DISPLAY\0000` and `pnputil /delete-driver oem50.inf /uninstall` (check the names first with
`pnputil /enum-devices /class Display` and `pnputil /enum-drivers`; `C:\VirtualDisplayDriver` holds its settings). To go
back to it after that, reinstall it with its own installer (Virtual Display Driver by VirtualDrivers/MikeTheTech),
set `output_name` to its display's device ID (the host logs the available devices at startup) and disable the GameLink
virtual display.

## Host actions API

The host actions API lets paired clients ask the host to **sleep, cancel a pending sleep, force-quit the game,
bring Big Picture back, close the window in front, report status, list the installed Steam games with their artwork,
and start or switch to one**, each allowed per client. On by default (Windows), but a client may do nothing until it is
granted permissions; `gamelink_actions = disabled` turns the API off. The options are on the web UI's GameLink tab,
the permissions on its Troubleshooting page. Code: `src/gamelink/actions.*` (options, permissions, request handling,
quit state machine), `src/gamelink/permissions.*` (the web UI's edits of the permissions file),
`src/platform/windows/gamelink_actions.cpp` (processes, windows, Steam), `src/gamelink/steam.*` (Steam library files and
artwork); the routes are in `src/nvhttp.cpp`, the web UI's in `src/confighttp.cpp`. Windows only.

| Option                  | Default    | Effect                                                                         |
|-------------------------|------------|--------------------------------------------------------------------------------|
| `gamelink_actions`      | `enabled`  | Serve the endpoints below and advertise them (Windows; `disabled` elsewhere).  |
| `gamelink_quit_timeout` | `10`       | Seconds (1 to 300) `quit_game` (and a game switch) waits for the game to close before killing it. |

### Permissions

Per-client permissions live in `config\gamelink_permissions.json` next to `gamelink.conf`. **A fresh install has no
file, which allows nothing** but `pointer`: with the API on, a paired client gets `403` for every other endpoint and
only `pointer` in `<GameLinkActions>` until permissions are granted. A client is matched by its UUID (from `gamelink_state.json`) or else
by its name (as in the web UI's client list); clients not listed get `default`. `all` means every permission, including
ones added later. A missing or invalid file allows nothing; unknown names are logged and ignored.

Grant them in the web UI under **Troubleshooting → GameLink app permissions**: one row per paired client, the `default`
row ("Other devices") and a row per entry of a client that is no longer paired. Each change is written at once (atomic
replace, same format as by hand; other entries, unknown keys and key order are kept) and the host re-reads the file
without a restart. A paired client without an entry shows the default; changing it creates an entry under its name.
"Use default" removes a client's entry. Unpairing a client keeps its entry, listed as "Not paired" until forgotten; it
applies again if a device pairs under that name, as when a client is re-paired after a rename (the host has no rename,
so a new name means a new pairing and a new entry; the old one stays until forgotten). An invalid file is shown, not
overwritten. The file can still be edited by hand; the host also re-reads it when it changes.

```json
{
  "clients": {
    "GameLink - Apple TV": ["all"],
    "iPhone - GameLink": ["status", "sleep", "cancel_sleep", "focus_steam"]
  },
  "default": []
}
```

| Permission     | Allows                                                                                                |
|----------------|-------------------------------------------------------------------------------------------------------|
| `status`       | `/gamelink/status`                                                                                     |
| `sleep`        | Sleep the host in 3 s. A cancel, or any client's launch or resume, cancels it. Also during a stream.   |
| `cancel_sleep` | Cancel a pending sleep: the disconnect grace period or a requested one.                               |
| `quit_game`    | Force-quit the game (below), then bring Big Picture to the front.                                     |
| `focus_steam`  | Bring Big Picture to the front, or ask Steam to open it. Never closes it.                             |
| `close_window` | Close the window in front as Alt+F4 does (`WM_SYSCOMMAND`/`SC_CLOSE`), unless it is Steam's or the desktop's. |
| `steam_library`| `/gamelink/steam/library`, `/gamelink/steam/art` and `/gamelink/steam/open`                           |
| `steam_launch` | `/gamelink/steam/launch`; replacing a running game also needs `quit_game`                              |
| `take_over`    | End every running stream (below) so the asking device's next stream gets the host to itself.           |
| `pointer`      | Mouse mode for the asking device's own streams (below). **Every paired client has it**; it is not in the file or the web UI. |

### Endpoints

On the paired-client HTTPS server (port 47984), authenticated by the client certificate like `/launch`. Answers are
GameStream-style XML: `<root status_code="...">`, with `status_message` on errors (`400` bad or missing `id`, `401`
unknown client, `403` not allowed, `404` actions off or unknown action, `409` refused in this state, `500` failed,
`503` not supported on this host).

- `GET /gamelink/status`: `game_running` (Steam's `RunningAppID`, or a fullscreen non-Steam window in front),
  `steam_app_id`, `game_name`, `foreground` and `foreground_process` (the window in front), `steam_running` (the
  console user's `steam.exe`, from `ActiveProcess\pid`), `big_picture` (Big Picture is in front), `sleep_pending`,
  `sleep_in` (seconds, while pending), `quit_state` (`idle`, `closing`, `killing`, `launching` while a game switch
  waits to start the next game), `quit_result` (`closed`, `killed`,
  `no_game`, `failed`, empty before the first quit; the last run's while one runs), `clients` with one `client` per
  running stream of another device, and `own_stream` (the asking device's own streams, normally 0; 1 while a stale
  stream of it has not timed out yet, up to the 10 s ping timeout). Steam updates `RunningAppID` a second or two after
  a game exits, so poll rather than trust one answer.
- `GET /gamelink/action?id=<permission>`: answers at once with `action` and `result` (`sleep`: `scheduled` plus
  `sleep_in`; `cancel_sleep`: `cancelled` or `none`; `quit_game`: `started` or `no_game`, or 409 while one runs;
  `focus_steam`: `done`; `close_window`: `closed`, or 409 when Steam or the desktop is in front; `take_over`: `ended`
  or `none`, plus `ended` with the number of streams ended; `pointer`: `on`, `off` or `none`).
- `GET /gamelink/action?id=pointer&state=on|off`: mouse mode (below). `400` without `state=on` or `state=off`.

**Take over.** A device calls `take_over` just before its own `/launch` or `/resume`. The host ends every stream,
the asking device's stale one included, and answers once they have all ended; the app (Big Picture and the game)
keeps running. Each ended device gets a control-stream termination with code `0x80474C01`, and the host disconnects
it only once that message is acknowledged (an immediate disconnect makes the client's ENet drop it). moonlight-common-c
hands the code to `connectionTerminated` unchanged (as the int -2142811135), so its app can say another device took over. Its
pads leave with its stream. The asking device's stream then starts with no other session, so the display (the
GameLink virtual display) is set up again for its resolution, frame rate and HDR. Without `take_over`, a second
device joins the running display as upstream does: same mode and HDR as the first, scaled to its resolution.

**Mouse mode (`pointer`).** g1 keeps `mouse = disabled` and the stream shell hides the cursor, so no pointer ever
shows unless a device asks for one. `state=on` applies to the asking device's own streams (found by its certificate):
their mouse input (relative and absolute moves, buttons, both scroll wheels) is used although `mouse` is disabled, and
the cursor is shown in the stream (system cursors put back, cursor drawn into the frames). `state=off`, the end of the
device's last stream, or `take_over` drops that device's mouse input again and hides the cursor again, unless another
device's stream still has mouse mode on. A new stream of the device starts with it off. Answer:
`<action>pointer</action><result>on</result>` (or `off`); `none` when the device has no running stream, and nothing
changes. Streams that never ask (the Apple TV, older clients) stay ignored. Touch and pen input stay off. With
`gamelink_hide_cursor` off the cursor is already shown, so only the mouse input changes. Code:
`src/gamelink/pointer.*`, `gamelink::shell::set_pointer_visible`, one condition per mouse handler in `src/input.cpp`.

`/serverinfo` over HTTPS adds `<GameLinkActions>` with the comma-separated permissions of the asking client, always
including `pointer` (empty when the API is off), and `GameLinkFeatures` lists `actions` and `steam`. Over plain HTTP nothing is added, so
unpaired scanners learn nothing about it.

The requesting client is identified by the certificate its own TLS connection verified with (one hook in the HTTPS
server's handshake records it by peer address and port), not by upstream's last verified certificate, which can be
another client's when two connect at once. `/launch` and `/resume` use it too, so a second device's stream is filed
under its own certificate: its pads, its name in `clients`, and what ends with it.

### Steam library

The Steam endpoints work inside the one "Steam Big Picture" app: `/applist` is unchanged, so other Moonlight clients
see no difference. They read what Steam keeps on disk for the console user, never Steam's servers, so they need no
Steam login or Web API key. The Steam folder is `SteamPath` in the user's `Software\Valve\Steam` key (else
`InstallPath` under `HKLM\SOFTWARE\WOW6432Node\Valve\Steam`).

- `GET /gamelink/steam/library`: one `<app>` per installed game with `id`, `name`, `last_played` (Unix seconds, 0 =
  never), `state` (`ready`, or `update` when Steam will update it first), `running` (1 for Steam's `RunningAppID`) and
  `art` (the kinds the art endpoint has, comma-separated). Newest played first, then by name. A game counts when its
  `steamapps\appmanifest_<id>.acf` in any library of `steamapps\libraryfolders.vdf` says it is fully installed and its
  install folder exists. Steamworks Common Redistributables, the Steam Linux Runtimes, Proton and SteamVR are left out.
  Read fresh on each request. Optional, when Steam has them: `logo_pinned` (`BottomLeft`, `UpperLeft`, `CenterCenter`,
  `UpperCenter`, `BottomCenter`), `logo_width_pct` and `logo_height_pct` (the logo box in percent of the hero image),
  Steam's default logo placement (`common > library_assets > logo_position`), as text exactly as Steam stores it. They
  come from the binary `appcache\appinfo.vdf` (versions 28 and 29; `src/gamelink/appinfo.*`), parsed once and again
  when the file changes; any other version or a broken file leaves them out. A position the user changed in Steam is
  not read.
- `GET /gamelink/steam/art?appid=<id>&kind=<kind>`: the image bytes with `Content-Type` `image/jpeg` or `image/png`;
  errors are XML. Kinds: `portrait` (2:3 cover, 300x450 on g1: `library_600x900_2x`, `library_600x900`, `library_capsule`),
  `header` (`header`, `library_header`), `hero` (`library_hero`), `logo` (`logo.png`), `icon` (32x32). They come from
  `appcache\librarycache\<id>\`, flat or in Steam's hash subfolders, or the old `<id>_<file>` names. Only these fixed
  names are tried, so nothing in the request becomes a path. Steam caches art for what it has shown, so a game may lack
  some kinds.
- `GET /gamelink/steam/launch?appid=<id>[&replace=1]`: starts an installed game (`steam://rungameid/<id>`, through the
  same URL path the stream shell uses for Big Picture); answers `action`, `result`, `steam_app_id`, `game_name`.
  `result` is `started`, `already_running` (that game is Steam's running app; nothing happens) or `switching`. With
  another game running it answers 409 with that game's `steam_app_id` and `game_name`, unless `replace=1` (needs
  `quit_game` too): then the host force-quits the running game as `quit_game` does, waits up to 15 s for Steam to clear
  `RunningAppID`, and starts the new one instead of bringing Big Picture back (`quit_state` is `launching` meanwhile).
  If the old game survives the kill, nothing is started. An app that is not installed answers 404, so a client cannot
  start installs or purchases. 409 also while a quit runs.
- `GET /gamelink/steam/open?appid=<id>` (permission `steam_library`): shows an installed game's page in Big Picture on
  the streamed display, also while a game runs. The host stops a Big Picture restart still running from the stream's
  start, brings Big Picture to the front (opening it if needed), waits up to 10 s for its window, then asks Steam for
  `steam://nav/games/details/<id>`. Answers `<action>steam_open</action><result>opened</result><steam_app_id>`. Errors
  as for `launch`: 400 bad `appid`, 403 no `steam_library`, 404 not installed, 503 Steam not installed or not running
  (it is not started for this), 500 if Steam could not be asked. Every answer is logged. Clients should open the
  stream with `gamelinkDirectLaunch=1` when they will ask for a page, so Big Picture is not restarted (and its startup
  movie not played) first.

Returning to the library needs nothing new: `quit_game` ends on Big Picture, and `focus_steam` brings it in front of a
running game.

### Force-quit

`quit_game` picks the game as every process `steam.exe` started (directly or not) that is not Steam's, every process
whose executable is in a Steam library (`steamapps\common`, which catches GTA V after its Rockstar launcher broke the
parent chain), and the owner of a fullscreen non-Steam window in front, each with what it started. It never picks
Steam's own processes, Explorer and other shell or system processes, the host, or anything outside the console
session, and follows a parent link only if the parent is older than the child (PIDs get reused). It sends `WM_CLOSE`
to their visible top-level windows, waits `gamelink_quit_timeout`, looks again for processes the game started
meanwhile, kills what is left, and brings Big Picture back. The log says `GameLink: quit_game finished: ...`.

### Sleep with a game still open

`gamelink_sleep_on_disconnect` schedules the sleep when the last client disconnects whether or not a game is running;
nothing in GameLink checks for one. Applications cannot veto `SetSuspendState`; a driver can fail it, and the log then
says `GameLink: SetSuspendState failed`. With `dd_config_revert_on_disconnect` the layout is reverted first, so the
game window moves to the physical monitor before the sleep and back on reconnect.

## Web UI

The configuration UI (`https://<host>:47990`, sources in `src_assets/common/assets/web`) is GameLink's own: the
GameLink icon, wordmark and blue colours (`gamelink.css`, loaded after upstream's `sunshine.css`, recolours the Light,
Dark and Auto themes; the other themes keep upstream's palette).

- **Home** shows the host's name, the running build (the commit from the version string, `HostStatusCard.vue`), which
  GameLink features are on, and "What's new in GameLink": the root `CHANGELOG.md`, inlined by Vite at build time
  (`gamelink_changelog.js` imports `CHANGELOG.md?raw`), newest three entries first with a button for the rest.
- **Configuration** opens on a **GameLink** tab (`configs/tabs/GameLink.vue`) with the stream shell, sleep, GameLink
  pad, virtual display and host actions options. Its defaults in `configs/config_tabs.json` must match the host's (the
  virtual display and host actions are off by default away from Windows, `applyGamelinkPlatformDefaults`), because
  saving drops values equal to them. Every upstream option is still on the other tabs.
- **Troubleshooting** has a **GameLink app permissions** card after the paired devices (`GameLinkPermissions.vue`, over
  `GET`/`POST /api/gamelink/permissions`, behind the web UI's login and CSRF check; see [Permissions](#permissions)).
- **Featured Apps** is no longer in the navbar; the Applications page links to it.

Nothing in the UI or the host looks for updates: upstream's GitHub release and pre-release checks (home page,
Applications, the Virtual HID Broker "latest release" column on Troubleshooting) are gone, the `notify_pre_releases`
option is removed from the host, the UI and `docs/configuration.md` (a leftover line in `gamelink.conf` only logs an "Unrecognized configurable option" warning),
and so are upstream's website, documentation, Discord, discussion and donation links (also the tray's Donate menu).
The GameLink options are documented in the GameLink section of `docs/configuration.md`. Links that remain go to driver
downloads (Virtual HID Broker and ViGEmBus releases pages), and two upstream data services are still used on demand:
the cover-art search on Applications (LizardByte's GameDB on GitHub) and the Featured Apps directory
(`app.lizardbyte.dev`).

Preview the UI without a host: `npm ci`, then `SUNSHINE_ASSETS_DIR=<dir> npx vite build` and serve
`<dir>/assets/web` with any static server that answers `/api/*` (the pages need `/api/config`); `npx vitest run`
runs the UI tests.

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
