/**
 * @file tests/unit/platform/windows/test_gamelink_shell.cpp
 * @brief Tests for the Windows GameLink stream shell backend helpers.
 */

// test includes
#include "../../../tests_common.h"

#ifdef _WIN32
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
  EXPECT_FALSE(is_shell_class(L"CabinetWClass"));
  EXPECT_FALSE(is_shell_class(L"SDL_app"));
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
