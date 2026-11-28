/**
 * @file tests/unit/platform/windows/test_gamelink_shell.cpp
 * @brief Tests for the Windows GameLink stream shell backend helpers.
 */

// test includes
#include "../../../tests_common.h"

#ifdef _WIN32
  // standard includes
  #include <string>

  // local includes
  #include <src/gamelink/stream_shell.h>
  #include <src/platform/windows/gamelink_shell.h>

using namespace std::literals;

TEST(WindowsGameLinkShellTest, RecognisesTaskbarWindowClasses) {
  using gamelink::shell::windows::is_taskbar_class;
  EXPECT_TRUE(is_taskbar_class(L"Shell_TrayWnd"));
  EXPECT_TRUE(is_taskbar_class(L"Shell_SecondaryTrayWnd"));
  EXPECT_FALSE(is_taskbar_class(L"shell_traywnd"));
  EXPECT_FALSE(is_taskbar_class(L"Progman"));
  EXPECT_FALSE(is_taskbar_class(L""));
}

TEST(WindowsGameLinkShellTest, RecognisesTheBigPictureWindow) {
  using gamelink::shell::windows::is_big_picture_window;
  constexpr auto helper = L"C:\\Program Files (x86)\\Steam\\bin\\cef\\cef.win64\\steamwebhelper.exe"sv;
  EXPECT_TRUE(is_big_picture_window(helper, L"Steam Big Picture Mode"));
  EXPECT_TRUE(is_big_picture_window(L"C:/Steam/SteamWebHelper.EXE", L"STEAM BIG PICTURE MODE"));
  EXPECT_TRUE(is_big_picture_window(L"steamwebhelper.exe", L"Big Picture"));
  EXPECT_FALSE(is_big_picture_window(helper, L"Steam"));
  EXPECT_FALSE(is_big_picture_window(helper, L""));
  EXPECT_FALSE(is_big_picture_window(L"C:\\Steam\\steam.exe", L"Steam Big Picture Mode"));
  EXPECT_FALSE(is_big_picture_window(L"C:\\Steam\\notsteamwebhelper.exe", L"Steam Big Picture Mode"));
  EXPECT_FALSE(is_big_picture_window(L"", L"Steam Big Picture Mode"));
}

TEST(WindowsGameLinkShellTest, RecognisesSteamProcesses) {
  using gamelink::shell::windows::is_steam_process;
  EXPECT_TRUE(is_steam_process(L"C:\\Program Files (x86)\\Steam\\steam.exe"));
  EXPECT_TRUE(is_steam_process(L"C:/Steam/bin/cef/SteamWebHelper.exe"));
  EXPECT_TRUE(is_steam_process(L"steam.exe"));
  EXPECT_FALSE(is_steam_process(L"C:\\Games\\Hades\\Hades.exe"));
  EXPECT_FALSE(is_steam_process(L"C:\\Games\\notsteam.exe"));
  EXPECT_FALSE(is_steam_process(L""));
}

TEST(WindowsGameLinkShellTest, DetectsWindowsCoveringAMonitor) {
  using gamelink::shell::windows::covers_monitor;
  using gamelink::shell::windows::rect_t;
  const rect_t monitor {1920, 0, 3840, 1080};
  EXPECT_TRUE(covers_monitor({1920, 0, 3840, 1080}, monitor));
  EXPECT_TRUE(covers_monitor({1912, -8, 3848, 1088}, monitor));
  EXPECT_FALSE(covers_monitor({1920, 0, 3840, 1040}, monitor));
  EXPECT_FALSE(covers_monitor({0, 0, 1920, 1080}, monitor));
}

TEST(WindowsGameLinkShellTest, ParksTheCursorOnTheRightEdgeOfTheMonitor) {
  long x = 0;
  long y = 0;
  gamelink::shell::windows::cursor_park_point({-1920, 0, 0, 1080}, x, y);
  EXPECT_EQ(x, -1);
  EXPECT_EQ(y, 540);
  gamelink::shell::windows::cursor_park_point({0, 100, 2560, 1540}, x, y);
  EXPECT_EQ(x, 2559);
  EXPECT_EQ(y, 820);
}

TEST(WindowsGameLinkShellTest, RecognisesDesktopWindowClasses) {
  using gamelink::shell::windows::is_shell_class;
  EXPECT_TRUE(is_shell_class(L"Progman"));
  EXPECT_TRUE(is_shell_class(L"WorkerW"));
  EXPECT_TRUE(is_shell_class(L"Shell_TrayWnd"));
  EXPECT_TRUE(is_shell_class(L"Shell_SecondaryTrayWnd"));
  EXPECT_TRUE(is_shell_class(gamelink::shell::windows::desktop_cover_class));
  EXPECT_FALSE(is_shell_class(L"CabinetWClass"));
  EXPECT_FALSE(is_shell_class(L"SDL_app"));
}

TEST(WindowsGameLinkShellTest, RecognisesShellOverlayWindowClasses) {
  using gamelink::shell::windows::is_shell_overlay_class;
  EXPECT_TRUE(is_shell_overlay_class(L"Windows.UI.Core.CoreWindow"));
  EXPECT_TRUE(is_shell_overlay_class(L"XamlExplorerHostIslandWindow"));
  EXPECT_TRUE(is_shell_overlay_class(L"TopLevelWindowForOverflowXamlIsland"));
  EXPECT_TRUE(is_shell_overlay_class(L"#32768"));
  EXPECT_FALSE(is_shell_overlay_class(L"Shell_TrayWnd"));
  EXPECT_FALSE(is_shell_overlay_class(L"windows.ui.core.corewindow"));
  EXPECT_FALSE(is_shell_overlay_class(L""));
}

TEST(WindowsGameLinkShellTest, RecognisesStartSearchAndFlyoutWindows) {
  using gamelink::shell::windows::is_shell_overlay;
  constexpr auto core = L"Windows.UI.Core.CoreWindow"sv;
  const auto apps = L"C:\\Windows\\SystemApps\\"s;
  EXPECT_TRUE(is_shell_overlay(apps + L"Microsoft.Windows.StartMenuExperienceHost_cw5n1h2txyewy\\StartMenuExperienceHost.exe", core));
  EXPECT_TRUE(is_shell_overlay(apps + L"MicrosoftWindows.Client.CBS_cw5n1h2txyewy\\SearchHost.exe", core));
  EXPECT_TRUE(is_shell_overlay(apps + L"Microsoft.Windows.Search_cw5n1h2txyewy\\SearchApp.exe", core));
  EXPECT_TRUE(is_shell_overlay(apps + L"ShellExperienceHost_cw5n1h2txyewy\\ShellExperienceHost.EXE", core));
  EXPECT_TRUE(is_shell_overlay(apps + L"MicrosoftWindows.Client.Core_cw5n1h2txyewy\\ShellHost.exe", core));
  EXPECT_TRUE(is_shell_overlay(L"ShellHost.exe", core));

  // Store apps and other UWP windows share the class but are not overlays.
  EXPECT_FALSE(is_shell_overlay(L"C:\\Program Files\\WindowsApps\\Calculator\\CalculatorApp.exe", core));
  EXPECT_FALSE(is_shell_overlay(L"C:\\Windows\\explorer.exe", core));
  EXPECT_FALSE(is_shell_overlay(L"C:\\Tools\\NotStartMenuExperienceHost.exe", core));
}

TEST(WindowsGameLinkShellTest, RecognisesExplorerOverlaysOnlyFromExplorer) {
  using gamelink::shell::windows::is_shell_overlay;
  const auto explorer = L"C:\\Windows\\explorer.exe"s;
  EXPECT_TRUE(is_shell_overlay(explorer, L"XamlExplorerHostIslandWindow"));
  EXPECT_TRUE(is_shell_overlay(explorer, L"TopLevelWindowForOverflowXamlIsland"));
  EXPECT_TRUE(is_shell_overlay(L"C:\\WINDOWS\\Explorer.EXE", L"#32768"));

  // A game's own popup menu or Steam's windows are left alone.
  EXPECT_FALSE(is_shell_overlay(L"D:\\Games\\game.exe", L"#32768"));
  EXPECT_FALSE(is_shell_overlay(L"C:\\Program Files (x86)\\Steam\\steam.exe", L"#32768"));
  EXPECT_FALSE(is_shell_overlay(explorer, L"Shell_TrayWnd"));
  EXPECT_FALSE(is_shell_overlay(explorer, L"CabinetWClass"));
  EXPECT_FALSE(is_shell_overlay(L"", L"#32768"));
}

TEST(WindowsGameLinkShellTest, OverlayDismissalOnlyPressesEscapeWhileAnOverlayIsInFront) {
  using enum gamelink::shell::windows::dismiss_step_e;
  using gamelink::shell::windows::next_dismiss_step;

  EXPECT_EQ(next_dismiss_step(false, false), done);
  EXPECT_EQ(next_dismiss_step(true, true), escape);
  EXPECT_EQ(next_dismiss_step(true, false), leave);
}

TEST(WindowsGameLinkShellTest, FocusWatchdogActsOnlyAfterTheDesktopStaysInFront) {
  using enum gamelink::shell::windows::foreground_e;
  using enum gamelink::shell::windows::focus_action_e;
  using gamelink::shell::windows::decide_focus;
  constexpr auto grace = 5s;

  EXPECT_EQ(decide_focus(game, true, 0ms, grace), none);
  EXPECT_EQ(decide_focus(game, false, 60s, grace), none);
  EXPECT_EQ(decide_focus(steam, false, 60s, grace), none);
  EXPECT_EQ(decide_focus(desktop, true, 4999ms, grace), none);
  EXPECT_EQ(decide_focus(desktop, true, 5s, grace), focus_game);
  EXPECT_EQ(decide_focus(desktop, false, 5s, grace), focus_big_picture);
  EXPECT_EQ(decide_focus(desktop, false, 30s, grace), focus_big_picture);
}

TEST(WindowsGameLinkShellTest, BigPictureIsFittedUnlessItFillsTheStreamedMonitor) {
  using gamelink::shell::windows::big_picture_needs_fit;
  using gamelink::shell::windows::rect_t;
  const rect_t monitor {0, 0, 3840, 2160};
  EXPECT_FALSE(big_picture_needs_fit({0, 0, 3840, 2160}, monitor, false));
  // What Windows left after the virtual display replaced the physical monitor at a reconnect.
  EXPECT_TRUE(big_picture_needs_fit({0, 0, 1920, 1080}, monitor, false));
  EXPECT_TRUE(big_picture_needs_fit({0, 0, 5120, 2160}, monitor, false));
  EXPECT_TRUE(big_picture_needs_fit({7680, 0, 10560, 1620}, monitor, false));
  EXPECT_TRUE(big_picture_needs_fit({1, 0, 3840, 2160}, monitor, false));
  EXPECT_TRUE(big_picture_needs_fit({0, 1, 3840, 2160}, monitor, false));
  EXPECT_TRUE(big_picture_needs_fit({0, 0, 3840, 2159}, monitor, false));
  EXPECT_FALSE(big_picture_needs_fit({0, 0, 1920, 1080}, monitor, true));
  EXPECT_FALSE(big_picture_needs_fit({-1920, 0, 0, 1080}, {-1920, 0, 0, 1080}, false));
}

TEST(WindowsGameLinkShellTest, RestartedBigPictureIsShownOnceItIsInFrontAndFillsTheStream) {
  using gamelink::shell::windows::big_picture_ready;
  const gamelink::shell::windows::rect_t monitor {0, 0, 3840, 2160};
  EXPECT_TRUE(big_picture_ready(true, {0, 0, 3840, 2160}, monitor));
  // Opening in a window before it goes fullscreen, or still behind Steam's own window.
  EXPECT_FALSE(big_picture_ready(true, {0, 0, 2879, 1710}, monitor));
  EXPECT_FALSE(big_picture_ready(false, {0, 0, 3840, 2160}, monitor));
  EXPECT_FALSE(big_picture_ready(false, {0, 0, 1920, 1080}, monitor));
}

TEST(WindowsGameLinkShellTest, DesktopCoverStaysDirectlyInFrontOfTheDesktop) {
  using enum gamelink::shell::windows::z_kind_e;
  using gamelink::shell::windows::place_cover;

  // Already behind every application window and in front of the desktop.
  auto placement = place_cover({other, window, window, cover, desktop, desktop});
  EXPECT_FALSE(placement.move);
  placement = place_cover({window, other, cover, other, desktop});
  EXPECT_FALSE(placement.move);

  // An application window behind the cover, as a game that went to the back: the cover goes behind it.
  placement = place_cover({window, cover, other, window, desktop});
  EXPECT_TRUE(placement.move);
  ASSERT_TRUE(placement.below);
  EXPECT_EQ(*placement.below, 3u);

  // The desktop came to the front, as with Show desktop: the cover goes behind the last window before it.
  placement = place_cover({window, desktop, other, cover});
  EXPECT_TRUE(placement.move);
  ASSERT_TRUE(placement.below);
  EXPECT_EQ(*placement.below, 0u);

  // Nothing but the desktop: the cover goes to the top.
  placement = place_cover({desktop, cover});
  EXPECT_TRUE(placement.move);
  EXPECT_FALSE(placement.below);
  placement = place_cover({other, desktop, window, cover});
  EXPECT_TRUE(placement.move);
  EXPECT_FALSE(placement.below);

  // A new cover is placed behind the last window in front of the desktop.
  placement = place_cover({window, other, window, other, desktop});
  EXPECT_TRUE(placement.move);
  ASSERT_TRUE(placement.below);
  EXPECT_EQ(*placement.below, 2u);

  // Without a desktop window, the cover belongs behind every window.
  placement = place_cover({window, cover, other});
  EXPECT_FALSE(placement.move);
  placement = place_cover({cover, window});
  EXPECT_TRUE(placement.move);
  ASSERT_TRUE(placement.below);
  EXPECT_EQ(*placement.below, 1u);
  placement = place_cover({});
  EXPECT_TRUE(placement.move);
  EXPECT_FALSE(placement.below);
}

TEST(WindowsGameLinkShellTest, FocusWatchdogStartsAndStopsCleanly) {
  auto backend = gamelink::shell::make_platform_backend();
  backend->stop_focus_watchdog();
  backend->start_focus_watchdog();
  backend->start_focus_watchdog();
  backend->stop_focus_watchdog();
}

TEST(WindowsGameLinkShellTest, TaskbarKeeperStartsAndStopsCleanly) {
  // Without an interactive desktop (for example over SSH) the keeper finds no taskbar; it must still start and
  // stop without hanging, and restoring without a keeper must be safe.
  auto backend = gamelink::shell::make_platform_backend();
  backend->show_taskbar();
  const bool hidden = backend->hide_taskbar();
  EXPECT_EQ(backend->hide_taskbar(), hidden);
  backend->show_taskbar();
  backend->show_taskbar();
  backend->stop_focus();
}

TEST(WindowsGameLinkShellTest, SystemCursorsCanBeBlankedAndRestored) {
  // Over SSH this changes only the SSH session's cursors; both calls must return without hanging.
  auto backend = gamelink::shell::make_platform_backend();
  backend->hide_system_cursor();
  backend->show_system_cursor(false);
  backend->show_system_cursor(true);
}
#endif
