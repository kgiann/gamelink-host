/**
 * @file src/platform/windows/gamelink_shell.h
 * @brief Declarations for the Windows GameLink stream shell backend.
 */
#pragma once

// standard includes
#include <chrono>
#include <cstdint>
#include <functional>
#include <string>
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

/**
 * @brief Desktop operations of the Windows stream shell that the GameLink host actions reuse.
 *
 * Window functions must run inside run(), on a thread attached to the `Default` desktop.
 */
namespace gamelink::shell::windows::desktop {
  /**
   * @brief The window in front, as the host actions see it.
   */
  struct foreground_info_t {
    std::uint32_t pid = 0;  ///< Owning process, 0 when no window is in front.
    bool fullscreen = false;  ///< Whether it covers its monitor.
    foreground_e kind = foreground_e::desktop;  ///< Game, Steam or desktop, as the focus watchdog classifies it.
    std::wstring title;  ///< Window title.
    std::wstring image_path;  ///< Executable path of the owning process.
  };

  /**
   * @brief Run a function on a helper thread attached to the `Default` desktop and wait for it.
   *
   * @param function Function to run. It is not run if the thread cannot reach the desktop.
   * @return `true` if the function ran.
   */
  bool run(const std::function<void()> &function);

  /**
   * @brief Describe the window in front. Call inside run().
   *
   * @return Its description.
   */
  foreground_info_t foreground();

  /**
   * @brief Bring Big Picture to the front on the streamed display, or ask Steam to open it. Call inside run().
   *
   * Never closes Big Picture, unlike the stream shell's focus at stream start.
   *
   * @return `true` if Big Picture is in front or was asked to open.
   */
  bool show_big_picture();

  /**
   * @brief Close the window in front, as Alt+F4 does, unless it is Steam's or the desktop's. Call inside run().
   *
   * @return `true` if a window was asked to close.
   */
  bool close_foreground_window();

  /**
   * @brief Steam app ID the console user's Steam reports as running (`RunningAppID`).
   *
   * @return App ID, 0 when none or when it cannot be read.
   */
  std::uint32_t steam_running_app();

  /**
   * @brief Steam's name for an app, from the console user's Steam registry key.
   *
   * @param app_id App ID.
   * @return Name, or an empty string if unknown.
   */
  std::wstring steam_app_name(std::uint32_t app_id);

  /**
   * @brief Whether Big Picture is the window in front. Call inside run().
   *
   * @return `true` if it is.
   */
  bool big_picture_in_front();

  /**
   * @brief The console user's Steam folder: `SteamPath` in their Steam registry key, else the machine-wide
   *        `InstallPath`.
   *
   * @return The folder, or an empty string if neither is set.
   */
  std::wstring steam_path();

  /**
   * @brief Process ID of the console user's Steam client (`ActiveProcess\pid` in their Steam registry key).
   *
   * Steam leaves the value behind when it exits, so check that the process is still Steam.
   *
   * @return The process ID, 0 when unknown.
   */
  std::uint32_t steam_pid();
}  // namespace gamelink::shell::windows::desktop
