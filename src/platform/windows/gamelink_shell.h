/**
 * @file src/platform/windows/gamelink_shell.h
 * @brief Declarations for the Windows GameLink stream shell backend.
 */
#pragma once

// standard includes
#include <chrono>
#include <string_view>

/**
 * @brief Helpers of the Windows GameLink stream shell backend that do not need a desktop.
 */
namespace gamelink::shell::windows {
  /**
   * @brief Whether a window class belongs to a taskbar.
   *
   * @param class_name Window class name.
   * @return `true` for `Shell_TrayWnd` (primary taskbar) and `Shell_SecondaryTrayWnd` (other monitors).
   */
  bool is_taskbar_class(std::wstring_view class_name);

  /**
   * @brief Whether a window is Steam Big Picture.
   *
   * @param image_path Full path of the process that owns the window.
   * @param title Window title.
   * @return `true` if the process is `steamwebhelper.exe` and the title mentions Big Picture.
   */
  bool is_big_picture_window(std::wstring_view image_path, std::wstring_view title);

  /**
   * @brief Whether a process image belongs to Steam (`steam.exe` or `steamwebhelper.exe`).
   *
   * @param image_path Full path of the process.
   * @return `true` for Steam's own processes.
   */
  bool is_steam_process(std::wstring_view image_path);

  /**
   * @brief Rectangle in virtual-screen coordinates, mirroring the Win32 `RECT` layout.
   */
  struct rect_t {
    long left;  ///< Left edge.
    long top;  ///< Top edge.
    long right;  ///< Right edge, exclusive.
    long bottom;  ///< Bottom edge, exclusive.
  };

  /**
   * @brief Whether a window covers a whole monitor, as a fullscreen game does.
   *
   * @param window Window rectangle.
   * @param monitor Monitor rectangle.
   * @return `true` if the window contains the monitor rectangle.
   */
  bool covers_monitor(const rect_t &window, const rect_t &monitor);

  /**
   * @brief Where to park the cursor on the streamed monitor: the middle of its right edge.
   *
   * Games that open on the monitor under the cursor then pick the streamed one, and the cursor stays clear of
   * Big Picture's controls. The cursor is not drawn into the stream when cursor hiding is on.
   *
   * @param monitor Monitor rectangle.
   * @param x Receives the x coordinate.
   * @param y Receives the y coordinate.
   */
  void cursor_park_point(const rect_t &monitor, long &x, long &y);

  /**
   * @brief Whether a window class belongs to the desktop or taskbar rather than an application.
   *
   * @param class_name Window class name.
   * @return `true` for `Progman`, `WorkerW` and the taskbar classes.
   */
  bool is_shell_class(std::wstring_view class_name);

  /**
   * @brief Whether a window class can belong to a shell overlay; a cheap filter before is_shell_overlay().
   *
   * @param class_name Window class name.
   * @return `true` for `Windows.UI.Core.CoreWindow`, `XamlExplorerHostIslandWindow`,
   *         `TopLevelWindowForOverflowXamlIsland` and popup menus (`#32768`).
   */
  bool is_shell_overlay_class(std::wstring_view class_name);

  /**
   * @brief Whether a window is a shell overlay that covers whatever is in front: the Start menu, Search, the quick
   *        settings and notification flyouts, Task View or Alt+Tab, the tray overflow, or a taskbar menu.
   *
   * Only says what kind of window it is; whether it is open (visible and not cloaked) is up to the caller.
   *
   * @param image_path Full path of the process that owns the window.
   * @param class_name Window class name.
   * @return `true` for a `Windows.UI.Core.CoreWindow` of `StartMenuExperienceHost.exe`, `SearchHost.exe`,
   *         `SearchApp.exe`, `ShellExperienceHost.exe` or `ShellHost.exe`, and for the other overlay classes when
   *         owned by `explorer.exe`.
   */
  bool is_shell_overlay(std::wstring_view image_path, std::wstring_view class_name);

  /**
   * @brief Next step when closing open shell overlays.
   */
  enum class dismiss_step_e {
    done,  ///< No overlay is open.
    escape,  ///< An overlay is in the foreground: press Escape.
    leave,  ///< An overlay looks open but is not in front: leave it, since Escape would reach Steam or the game.
  };

  /**
   * @brief Decide the next step when closing open shell overlays.
   *
   * Escape is only pressed while an overlay is in the foreground, so it never reaches Steam or the game. The Windows
   * key is never pressed: it reopens Start when the overlay state is misread.
   *
   * @param overlay_open Whether an overlay is open.
   * @param overlay_in_foreground Whether an open overlay is the foreground window.
   * @return The step to take.
   */
  dismiss_step_e next_dismiss_step(bool overlay_open, bool overlay_in_foreground);

  /**
   * @brief What kind of window is in the foreground, as seen by the focus watchdog.
   */
  enum class foreground_e {
    game,  ///< An application window that is neither Steam's nor the desktop: the game, its launcher or a dialog.
    steam,  ///< Big Picture, the Steam client or the Steam overlay.
    desktop,  ///< The desktop, the taskbar, an Explorer window or no window at all.
  };

  /**
   * @brief What the focus watchdog should do.
   */
  enum class focus_action_e {
    none,  ///< Leave the foreground alone.
    focus_game,  ///< Bring the last game window back to the front.
    focus_big_picture,  ///< Bring Big Picture to the front.
  };

  /**
   * @brief Decide what the focus watchdog should do.
   *
   * It only acts when the desktop has been in front for at least @p grace: it never takes the foreground from a game,
   * a launcher, a dialog or Steam, and the grace period covers the gap while a game starts.
   *
   * @param foreground What is in the foreground now.
   * @param game_window_visible Whether the last game window still exists and is visible.
   * @param desktop_for How long the desktop has been in front without interruption.
   * @param grace How long the desktop may be in front before the watchdog acts.
   * @return The action to take.
   */
  focus_action_e decide_focus(foreground_e foreground, bool game_window_visible, std::chrono::milliseconds desktop_for, std::chrono::milliseconds grace);
}  // namespace gamelink::shell::windows
