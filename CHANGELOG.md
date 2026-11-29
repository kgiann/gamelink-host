# Changelog

GameLink's changes on top of upstream Sunshine, newest first. Each entry says what was wrong or missing, what
changed (with the files or identifiers involved), and how it was checked. Upstream's own changes are not listed here.

## [main]

### Mouse mode on request
- On the Mac the client captured the mouse for the whole stream, but g1 has `mouse = disabled` and hides the cursor,
  so nothing moved or showed; enabling `mouse` would have let the Apple TV's remote swipes move a cursor in Big
  Picture.
- New action `GET /gamelink/action?id=pointer&state=on|off`, granted to every paired client: while on, that device's
  streams get their mouse input past `mouse = disabled` and the cursor shows in the stream; off, its last stream
  ending or `take_over` hide it again unless another stream still has it on (`src/gamelink/pointer.*`,
  `gamelink::shell::set_pointer_visible`, a condition on the mouse handlers in `src/input.cpp`).
- Unit tests for the registry, the action, the shell's cursor and the input handlers, run on g1.

### Take over another device's stream
- A device starting a stream while another one streamed joined that stream at the first device's resolution and
  HDR, and leaving could unplug the other device's controller: on 2026-11-29 the iPhone's stream ended and the Apple
  TV's pad 0 went with it. `/gamelink/status` also listed a device reconnecting over its own stale stream as another
  device.
- New permission-gated action `take_over` ends every stream with termination code `0x80474C01`, keeping the game
  open, so the device's next stream sets the virtual display up at its own mode (`rtsp_stream::end_sessions`,
  `stream::session::stop(session, reason)`). The ended device is disconnected only after it acknowledged the code,
  since its ENet drops unread messages when a disconnect arrives. `/launch` and `/resume` file a stream under the certificate of their own
  connection instead of the last one verified, so two devices no longer share pads. `clients` leaves out the asking
  device's own streams, now counted in `own_stream`.
- Unit tests for the action, the status split, the certificate choice, pads of two devices and the code reaching a
  loopback client, run on g1. Live: the iPhone took over the Apple TV's 4K stream and got 1920x1080.

### Steam knows each controller by its own Bluetooth address
- A GameLink pad's address came from its device node, so Steam saw "node 0", not the 8BitDo: names and settings
  followed the node, and every pad was "Nintendo Switch Pro Controller".
- New `GET /gamelink/pads` takes the client's controller table (id, name, type, address) per stream
  (`src/gamelink/pad_identity.*`). Each pad gets the controller's real address (else one hashed from its id), written
  to the node's `Device Parameters\GameLinkAddress` before enabling; the driver reports it as serial, Switch Pro
  device info and DualSense pairing address. The client's name goes into Steam's `preferences_<id>.vdf` and the
  node's Windows name; a late table re-creates a pad it names differently (`input::gamelink_pads_changed`).
- Unit tests for the table, address choice, vdf edit and backend, run on g1. Streaming from the Apple TV, Steam
  filed the pads as `NSP021a2b3c4d5e` and `NSP026f7a8b9cad` and Big Picture showed "8BitDo" and "GameSir" at once.

### A controller no longer waits on a pad node Windows will not start
- g1's Xbox node 8 got stuck (enabled, never started, no HID collection), so the Siri Remote, reported as an Xbox
  pad, had no pad, and the log said "cannot disable slot 8: error 31" every 5 to 30 s.
- A pad that is still missing after one restart now moves to the next free node, and a node that never appeared and
  will not turn off is skipped until a disable works (`src/platform/windows/gamelink_pad.cpp`). Those failures warn
  once, then log at debug.
- Backend unit tests with a fake node that will not start or stop.

### GameLink icons in place of Sunshine's
- The host still carried Sunshine's icons: the exe and installer icon, the tray icon and its playing, pausing and
  pairing states, the packaging icons for Linux and macOS, two old image routes, and many unused copies.
- New icons made from the client's app icon by `gamelink/icons/make-icons.sh`: `gamelink.ico` (exe and installer),
  `gamelink.png`, `gamelink.svg` and `gamelink.icns` (CPack, Linux, macOS, README) and `gamelink-tray*.svg` with a
  green play, amber pause or red lock badge (`src/system_tray.cpp`). Every Sunshine image file is gone, as are the
  `/images/sunshine.ico` and `/images/logo-sunshine-45.png` routes (`src/confighttp.cpp`), the build's copy of
  `logo-sunshine.svg` (`vite.config.js`) and the macOS DMG background and layout script.
- Tray, route and process unit tests and the web UI tests, built and run on g1.

### Host actions on by default, permissions granted in the web UI
- The actions API had to be turned on in `gamelink.conf`, and permissions meant editing `gamelink_permissions.json`.
- `gamelink_actions` now defaults to `enabled` on Windows; a fresh install still allows nothing until a client is
  granted permissions. Troubleshooting has a "GameLink app permissions" card: each paired client, the default and
  unpaired entries, with grouped toggles and "Everything"; changes apply at once (`/api/gamelink/permissions`,
  `src/gamelink/permissions.*`, `GameLinkPermissions.vue`).
- Unit, endpoint and vitest tests, run on g1. Deployed on g1 without the option line: turning a test client down to
  "See host status" in the card took effect at once (`/serverinfo` lists only `status`, the library answers 403).

### Steam opens the GameLink Xbox pad
- A client controller reported as Xbox got a GameLink Xbox pad that Steam never opened: Steam's SDL leaves Xbox pads
  on Windows to XInput, which only lists pads with Microsoft's xinputhid filter, and ours had none.
- Xbox pad nodes now carry the hardware ID `GAMELINKPAD\VID_045E&PID_0B13&IG_00`, so Windows' own xinputhid binds to
  the pad, and the pad presents the real controller's Bluetooth report descriptor (`src/gamelink/pad/xbox.cpp`,
  `src/platform/windows/gamelink_pad_device.*`). Rerun `install-driver.ps1` to recreate the Xbox nodes. No battery
  level in Steam for Xbox pads.
- Unit tests on g1; checked with `gamelinkpadctl test 8` (XInput, Steam) and live: the Siri Remote as an Xbox pad
  shows Xbox prompts in Big Picture. A DualSense test pad also opens in Steam as Bluetooth.

### More Info opens the game's page in Big Picture
- The Top Shelf's More Info could only land on Big Picture's home: the host had no way to show one game.
- New `/gamelink/steam/open?appid=` (permission `steam_library`, installed games only): stops a Big Picture restart
  still running, brings Big Picture to the front and opens `steam://nav/games/details/<id>` (`src/gamelink/actions.*`,
  `src/platform/windows/gamelink_actions.cpp`). Every answer is logged.
- Unit tests for the answers and permissions, run on g1. Checked live from the Apple TV's More Info (client sends
  `gamelinkDirectLaunch=1`): Stray's and Hollow Knight's pages opened in Big Picture, no restart, no flash.

### Big Picture fills the stream again, nothing of Windows shows, no intro before a direct launch
- After a game quit or a Top Shelf switch, Big Picture covered only part of the stream (1920x1080 of 3840x2160), the
  desktop showed between two games, and a Top Shelf launch played Big Picture's startup movie first. Cause, seen on
  g1: on every disconnect and reconnect Windows moves and resizes windows as the virtual display and the physical
  monitor swap, and Big Picture never sized itself back; a game was running at the reconnect, so the host left it alone.
- The host now resizes Big Picture to fill the streamed display whenever it brings it back, every second in the focus
  watchdog, and at a reconnect mid-game. While the taskbar is hidden, a black window covers the desktop on the
  streamed display, and the whole stream while Big Picture restarts at a connect (`src/platform/windows/gamelink_shell.*`).
  A client's `/launch` or `/resume` with `gamelinkDirectLaunch=1` skips the Big Picture restart for that stream
  (`src/nvhttp.cpp`, `src/gamelink/stream_shell.*`).
- Unit tests for the fit, the cover and the direct-launch hint, built and run on g1. Checked live from the Apple TV: a
  connect into Big Picture (intro), Top Shelf launch and switch (no intro, no desktop), force-quit after a mid-game
  reconnect, and a game exiting by itself (Big Picture full screen each time).

### Steam library, artwork and game launch for the client
- A client could quit the game but not see or start another one: the only app is Big Picture, and the host had no
  view of the Steam library.
- New `/gamelink/steam/library`, `/gamelink/steam/art` and `/gamelink/steam/launch` (with `replace=1` to switch games)
  on the actions API, gated by the `steam_library` and `steam_launch` permissions; `/gamelink/status` gains
  `steam_running` and `big_picture`. Read from Steam's own files, no Steam login (`src/gamelink/steam.*`,
  `src/gamelink/actions.*`).
- Unit tests with manifests shaped like g1's, built and run on g1; library, artwork, status and the error answers
  checked against the deployed host on g1, as were launching Hollow Knight and switching to RetroArch
  (`replace=1`: closed in 1 s, RetroArch in front 7 s after the request).

### GameLink pad back after a client reconnects
- After a disconnect where Steam vetoed the pad's disable, the next stream's pad never appeared ("did not appear
  within 5 s"): the unplugged node stays up with its pad gone, and enabling it again does nothing. And when a killed
  client relaunched before its old stream timed out, the old stream's teardown destroyed the pads the new stream
  shared with it, so all its controller input was dropped ("ControllerNumber not allocated").
- The pad backend now turns an unplugged node off and on before reuse, and restarts any pad that does not appear in
  time (`src/platform/windows/gamelink_pad*.cpp`). `input::detach` counts each client's live streams and leaves the
  client's pads alone until its last stream stops (`src/input.cpp`, `src/stream.cpp`).
- Unit tests for both, built and run on g1.

### Web UI made GameLink's own, with no update checks and the changelog on Home
- The web UI was Sunshine's with the name swapped: yellow theme and logo, LizardByte, Discord and donation links,
  GameLink options only in `gamelink.conf`, and it asked GitHub for Sunshine releases on Home and Applications and for
  Virtual HID Broker releases on Troubleshooting.
- Now: GameLink icon, wordmark and blues (`gamelink.css`); Home shows the running build's commit, the enabled GameLink
  features and this changelog, bundled at build time (`gamelink_changelog.js`); a GameLink configuration tab for the
  stream shell, sleep, pad, virtual display and host actions options; every GitHub release lookup, the `notify_pre_releases` option,
  upstream support links and the tray's Donate menu removed; Featured Apps moved off the navbar.
- Checked with new vitest tests (100 % coverage of the new files), the updated tray and config consistency tests on
  g1, and by looking at the deployed pages on g1.

### Stream audio kept after a dropout
- Mid-stream, the stream went silent: tests run on g1 briefly removed Steam Streaming Speakers, Windows made another
  device the default, and the host reopened capture on the speakers without making them the default again (upstream
  only catches a default change while capture is open).
- After reopening capture on its virtual sink, the host switches the default back when it changed
  (`audio::reclaim_sink` in `src/audio.cpp`). `g1-build.sh --tests` refuses to run `test_sunshine` while the host is
  streaming (`--tests-while-streaming` overrides).
- Unit tests for `reclaim_sink`.

### GameLink features on by default
- A fresh install behaved like upstream until a list of GameLink options was added to `gamelink.conf`.
- The stream shell options, the virtual display (Windows) and `gamepad_driver = gamelink` (Windows) are now on by
  default, and `dd_configuration_option` / `dd_config_revert_on_disconnect` default to `ensure_only_display` /
  `enabled`; each can still be set back. Without SudoVDA or the pad driver the host streams the configured or primary
  display and uses the other gamepad drivers. The web UI shows "GameLink Pads" as the Windows default.
- Unit and web UI tests for the defaults; checked on g1 with a trimmed `gamelink.conf`.

### Host actions API with per-client permissions (Windows)
- A client could not sleep the host on demand, cancel a pending sleep, or quit a game that hung on exit (GTA V had to
  be closed by hand on g1), and nothing controlled which paired client may do what.
- With `gamelink_actions = enabled`, `/gamelink/status` and `/gamelink/action?id=` on the paired-client HTTPS server
  offer `sleep`, `cancel_sleep`, `quit_game` (WM_CLOSE to the Steam-started game, kill after `gamelink_quit_timeout`,
  never Steam), `focus_steam` and `close_window`, each allowed per client in `config\gamelink_permissions.json`;
  `/serverinfo` over HTTPS lists the asking client's permissions in `GameLinkActions`. Requests are tied to the
  certificate of their own TLS connection. Code in `src/gamelink/actions.*` and `src/platform/windows/gamelink_actions.cpp`.
- Unit tests pass on g1. Tried live on g1 with a test client: permissions (re-read on edit, 403), status, sleep,
  cancel, `focus_steam`, and `quit_game` on Hollow Knight (closed) and GTA V (launcher, Social Club and BattlEye
  killed after 10 s, Steam kept). Not yet tried: `close_window` on a real pop-up, the stream client list, and
  sleep on disconnect with a game open.

### GameLink pads for every controller type: Switch Pro, DualSense and Xbox
- Every client controller became a Switch Pro pad, whatever it was, and `gamepad = auto` had no effect with
  `gamepad_driver = gamelink`. Other types needed libvirtualhid or ViGEm, which Steam sees as wired, so no battery.
- The GameLink pad driver now presents three Bluetooth controllers, picked by device node: `0000`-`0003` Switch Pro,
  `0004`-`0007` DualSense (054C:0CE6), `0008`-`0011` Xbox Wireless Controller (045E:0B13). Each kind is a
  `gamelink::pad::device_t` in `src/gamelink/pad/` (`switch_pro.*`, `dualsense.*`, `xbox.*`) behind the shared
  0xA0/0xA1/0xA2 host channel in `pad.*`; the DualSense and Xbox layouts follow SDL's HIDAPI drivers.
  `gamepad = auto` picks the kind from the client's controller type (Nintendo -> Switch Pro, PlayStation and unknown
  -> DualSense, Xbox -> Xbox), a fixed value forces one kind, and a full kind falls back to another GameLink kind
  before libvirtualhid or ViGEm. `install-driver.ps1` now creates twelve nodes.
- Unit tests for both new protocols (CRC-sealed DualSense reports, feature replies, battery, rumble; Xbox state,
  battery, rumble) and for kind selection; 127 GameLink tests pass on g1 and the driver package builds. Not yet
  checked with a live stream: whether Steam shows the DualSense battery, and whether it takes the Xbox pad at all
  (SDL 3.4+ leaves Windows HID Xbox pads to XInput, which needs xinputhid).

### GameLink pads turned off when a client leaves
- Pads of a disconnected client stayed in Steam (battery still shown, also seen from another client), and Windows kept
  showing "controller disconnected": Steam's web helper keeps Switch pads open and vetoes every disable (Kernel-PnP
  event 225), and the host retried every ~5 s, each attempt making Steam drop and re-add the pad.
- The driver takes a new feature report 0xA2 and fails its device, a surprise removal nothing can veto; the host
  unplugs before disabling, backs off 30 s when neither works, turns off leftover pads in the worker instead of at
  startup, and restarts failed nodes on enable (`gamelink/driver`, `src/platform/windows/gamelink_pad*`). With
  `gamepad_driver = gamelink`, a client's pads are freed when its session ends even while an app runs (`src/stream.cpp`).
- Unit tests for the backend (vetoed disables, backoff, re-alloc during disable) and the 0xA2 report, passing on g1.

### GameLink virtual display at the client's mode (Windows)
- The streamed display was MTT's separately installed Virtual Display Driver, whose modes come from a fixed list, so
  the host could not offer the client's exact mode and the display was not part of GameLink.
- With `gamelink_virtual_display = enabled` the host creates a SudoVDA display at the client's requested size and
  frame rate before the display layout is applied for the first client, points `output_name` at it so the existing
  `dd_*` policy and HDR handling apply to it, and removes it once the layout has been reverted after the last client
  (or after a deadline). The driver's watchdog and a state file make it crash-safe. Code in
  `src/gamelink/virtual_display.*` and `src/platform/windows/gamelink_vdisplay*.*`, hooks in `src/display_device.cpp`;
  SudoVDA is built from a pinned commit and signed by `gamelink/vdd/build-vdd.ps1`, installed in one step by
  `gamelink/vdd/install-vdd.ps1`.
- Unit tests for the option, mode choice, create/remove state machine and the display-device hooks.

### Start menu and flyouts closed when a stream starts
- A Start menu left open before g1 slept still covered Big Picture after waking and reconnecting, although Big Picture
  was the foreground window.
- With `gamelink_focus_steam`, the Windows backend first closes any open Start menu, Search, quick settings or
  notification flyout, Task View, tray overflow or taskbar menu on every connect: while such a window is in the
  foreground it presses Escape, as the old prep script did, and never the Windows key, which reopened Start
  (`src/platform/windows/gamelink_shell.*`). A closed Start window can keep the foreground while hidden (cloaked), and
  then only the controller's guide button reached Steam; when nothing else can move focus past it, a click on Big
  Picture's right edge does. With `gamelink_keep_focus`, an overlay in front counts as the desktop, and one left open
  for 5 s is closed.
- Unit tests for the overlay classifier and dismissal steps. Checked on g1: an open Start menu closes on connect, and
  from the desktop session, a click takes the foreground from a cloaked Start window when SetForegroundWindow, an Alt
  tap and SwitchToThisWindow do not. The click path has not yet run during a stream.

### GameLink pad: Bluetooth-style Switch Pro pads (Windows)
- Steam never showed a controller's battery: it draws it only for Bluetooth pads, and every VHF-based virtual pad
  (libvirtualhid, libvirtualgamepad) counts as wired USB. libvirtualhid also needs a paid licence and cannot be patched.
- New UMDF HID minidriver `gamelink/driver` (built with the WDK, self-signed, user mode) presents each pad as a Switch
  Pro Controller on `ROOT\GAMELINKPAD\000N` with the compatible ID `GAMELINKPAD\BTHENUM`, which SDL and Steam treat as
  Bluetooth. Protocol in `src/gamelink/pad/switch_pro.*`, host backend in `src/platform/windows/gamelink_pad*.*`,
  selected with `gamepad_driver = gamelink`; libvirtualhid and ViGEm remain as fallbacks. Buttons map by position;
  `gamelink_pad_swap_face_buttons = enabled` swaps A/B and X/Y to map them by label.
- SDL adds a Bluetooth Switch pad only after reading an input report, so the driver repeats its idle 0x3F report about
  once a second until the pad is switched to full mode; without it pads stayed hidden until a button press.
- Checked on g1 on live streams from the Apple TV: Big Picture shows the battery, Nintendo glyphs, gyro and rumble work,
  and two pads appear at connect without a button press, each ready 5-15 ms after the client's controller arrives, with
  all buttons working. Unit tests cover the protocol and the backend.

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
