/**
 * @file src/platform/windows/gamelink_shell.cpp
 * @brief Windows backend of the GameLink stream shell: taskbar keeper, Steam Big Picture focus and sleep.
 *
 * Sunshine runs as SYSTEM in the console session, the same session as Explorer. Window calls here run on helper
 * threads attached to the `Default` desktop, where Explorer and Steam live.
 */
// standard includes
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cwctype>
#include <future>
#include <map>
#include <mutex>
#include <optional>
#include <ranges>
#include <set>
#include <string>
#include <thread>
#include <vector>

// platform includes
#include <Windows.h>

// dwmapi.h, sddl.h and WtsApi32.h need the declarations from Windows.h first.
#include <dwmapi.h>
#include <sddl.h>
#include <WtsApi32.h>

// local includes
#include "src/display_device.h"
#include "src/gamelink/stream_shell.h"
#include "src/logging.h"
#include "src/platform/windows/gamelink_shell.h"

using namespace std::literals;

namespace gamelink::shell {
  namespace windows {
    namespace {
      /**
       * @brief Lowercase a wide string.
       *
       * @param text Text to convert.
       * @return Lowercased copy.
       */
      std::wstring lower(std::wstring_view text) {
        std::wstring result {text};
        std::ranges::transform(result, result.begin(), [](wchar_t ch) {
          return (wchar_t) std::towlower(ch);
        });
        return result;
      }

      /**
       * @brief File name part of a path.
       *
       * @param path Path with `\\` or `/` separators.
       * @return Text after the last separator, or the whole path.
       */
      std::wstring_view file_name(std::wstring_view path) {
        const auto separator = path.find_last_of(L"\\/");
        return separator == std::wstring_view::npos ? path : path.substr(separator + 1);
      }
    }  // namespace

    bool is_taskbar_class(std::wstring_view class_name) {
      return class_name == L"Shell_TrayWnd"sv || class_name == L"Shell_SecondaryTrayWnd"sv;
    }

    bool is_big_picture_window(std::wstring_view image_path, std::wstring_view title) {
      const auto path = lower(image_path);
      constexpr auto exe = L"steamwebhelper.exe"sv;
      if (path.size() < exe.size() || path.compare(path.size() - exe.size(), exe.size(), exe) != 0) {
        return false;
      }
      if (path.size() > exe.size()) {
        const auto separator = path[path.size() - exe.size() - 1];
        if (separator != L'\\' && separator != L'/') {
          return false;
        }
      }
      return lower(title).find(L"big picture"sv) != std::wstring::npos;
    }

    bool is_steam_process(std::wstring_view image_path) {
      const auto path = lower(image_path);
      const auto name = file_name(path);
      return name == L"steam.exe"sv || name == L"steamwebhelper.exe"sv;
    }

    bool covers_monitor(const rect_t &window, const rect_t &monitor) {
      return window.left <= monitor.left && window.top <= monitor.top && window.right >= monitor.right && window.bottom >= monitor.bottom;
    }

    void cursor_park_point(const rect_t &monitor, long &x, long &y) {
      x = monitor.right - 1;
      y = monitor.top + (monitor.bottom - monitor.top) / 2;
    }

    bool is_shell_class(std::wstring_view class_name) {
      return class_name == L"Progman"sv || class_name == L"WorkerW"sv || class_name == desktop_cover_class || is_taskbar_class(class_name);
    }

    bool is_shell_overlay_class(std::wstring_view class_name) {
      return class_name == L"Windows.UI.Core.CoreWindow"sv || class_name == L"XamlExplorerHostIslandWindow"sv ||
             class_name == L"TopLevelWindowForOverflowXamlIsland"sv || class_name == L"#32768"sv;
    }

    bool is_shell_overlay(std::wstring_view image_path, std::wstring_view class_name) {
      if (!is_shell_overlay_class(class_name)) {
        return false;
      }
      const auto path = lower(image_path);
      const auto name = file_name(path);
      if (class_name == L"Windows.UI.Core.CoreWindow"sv) {
        return name == L"startmenuexperiencehost.exe"sv || name == L"searchhost.exe"sv || name == L"searchapp.exe"sv ||
               name == L"shellexperiencehost.exe"sv || name == L"shellhost.exe"sv;
      }
      return name == L"explorer.exe"sv;
    }

    dismiss_step_e next_dismiss_step(bool overlay_open, bool overlay_in_foreground) {
      if (!overlay_open) {
        return dismiss_step_e::done;
      }
      return overlay_in_foreground ? dismiss_step_e::escape : dismiss_step_e::leave;
    }

    focus_action_e decide_focus(foreground_e foreground, bool game_window_visible, std::chrono::milliseconds desktop_for, std::chrono::milliseconds grace) {
      if (foreground != foreground_e::desktop || desktop_for < grace) {
        return focus_action_e::none;
      }
      return game_window_visible ? focus_action_e::focus_game : focus_action_e::focus_big_picture;
    }

    bool big_picture_needs_fit(const rect_t &window, const rect_t &monitor, bool minimised) {
      if (minimised) {
        return false;
      }
      return window.left != monitor.left || window.top != monitor.top || window.right != monitor.right || window.bottom != monitor.bottom;
    }

    bool big_picture_ready(bool in_front, const rect_t &window, const rect_t &monitor) {
      return in_front && !big_picture_needs_fit(window, monitor, false);
    }

    cover_placement_t place_cover(const std::vector<z_kind_e> &z_order) {
      const auto desktop = std::ranges::find(z_order, z_kind_e::desktop);
      const auto desktop_index = (std::size_t) (desktop - z_order.begin());
      const auto cover = std::ranges::find(z_order, z_kind_e::cover);
      const auto cover_index = (std::size_t) (cover - z_order.begin());

      if (cover != z_order.end() && cover_index < desktop_index) {
        const auto behind_cover = std::ranges::subrange(cover + 1, desktop);
        if (std::ranges::find(behind_cover, z_kind_e::window) == behind_cover.end()) {
          return {};
        }
      }

      cover_placement_t placement {.move = true};
      for (std::size_t i = std::min(desktop_index, z_order.size()); i > 0; --i) {
        if (z_order[i - 1] == z_kind_e::window) {
          placement.below = i - 1;
          break;
        }
      }
      return placement;
    }
  }  // namespace windows

  namespace {
    /**
     * @brief How often the taskbar keeper re-hides the taskbars as a fallback to the show event hook.
     */
    constexpr UINT keeper_timer_ms = 1000;

    /**
     * @brief How often the focus watchdog looks at the foreground window.
     */
    constexpr auto watchdog_interval = 1s;

    /**
     * @brief How long the desktop may be in front before the focus watchdog acts.
     */
    constexpr auto watchdog_grace = 5s;

    /**
     * @brief How long Steam focus keeps trying, for example while Big Picture is still opening.
     */
    constexpr auto focus_timeout = 20s;

    /**
     * @brief Delay between Steam focus attempts.
     */
    constexpr auto focus_interval = 500ms;

    /**
     * @brief How long Steam focus waits for the taskbar keeper to create the desktop cover before restarting Big
     *        Picture without it.
     */
    constexpr auto cover_wait = 500ms;

    /**
     * @brief How long the raised cover stays after the restarted Big Picture fills the stream, so it has painted.
     */
    constexpr auto cover_settle = 400ms;

    /**
     * @brief Longest wait for the restarted Big Picture to fill the stream before the raised cover drops anyway.
     */
    constexpr auto cover_ready_timeout = 3s;

    /**
     * @brief Longest time the cover stays raised while Big Picture does not come to the front at all.
     */
    constexpr auto cover_max_raised = 6s;

    /**
     * @brief Most steps taken when closing shell overlays before giving up.
     */
    constexpr int overlay_dismiss_steps = 3;

    /**
     * @brief Time for a shell overlay to react to a key press.
     */
    constexpr auto overlay_key_delay = 250ms;

    /**
     * @brief How long the streamed monitor's rectangle is reused before it is looked up again.
     */
    constexpr auto streamed_rect_max_age = 2s;

    /**
     * @brief Most top-level windows looked at when placing the desktop cover.
     */
    constexpr std::size_t cover_max_windows = 4096;

    std::atomic<UINT> taskbar_created_message {0};  ///< Registered `TaskbarCreated` message.

    std::atomic<HWND> desktop_cover {nullptr};  ///< The desktop cover, owned by the taskbar keeper thread.
    std::atomic<bool> cover_raised {false};  ///< Whether the cover is on top of everything, hiding a Big Picture restart.

    /**
     * @brief Make the calling thread per-monitor DPI aware, so window and monitor rectangles are in physical pixels.
     */
    void use_physical_pixels() {
      using set_context_fn = HANDLE(WINAPI *)(HANDLE);
      static const auto set_context = reinterpret_cast<set_context_fn>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetThreadDpiAwarenessContext"));
      if (set_context) {
        set_context(reinterpret_cast<HANDLE>(-4));  // DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2
      }
    }

    /**
     * @brief Attach the calling thread to the `Default` desktop, where Explorer and Steam windows live.
     *
     * Must run before the thread creates windows or hooks. Also makes the thread per-monitor DPI aware.
     *
     * @return `true` on success.
     */
    bool attach_to_default_desktop() {
      use_physical_pixels();
      HDESK desktop = OpenDesktopW(L"Default", 0, FALSE, GENERIC_ALL);
      if (!desktop) {
        BOOST_LOG(warning) << "GameLink: cannot open the Default desktop: "sv << GetLastError();
        return false;
      }
      const bool ok = SetThreadDesktop(desktop);
      if (!ok) {
        BOOST_LOG(warning) << "GameLink: cannot attach to the Default desktop: "sv << GetLastError();
      }
      CloseDesktop(desktop);
      return ok;
    }

    /**
     * @brief Call a function for every taskbar window on the thread's desktop.
     *
     * @param f Function taking an `HWND`.
     */
    template<class F>
    void for_each_taskbar(F &&f) {
      if (HWND primary = FindWindowW(L"Shell_TrayWnd", nullptr)) {
        f(primary);
      }
      HWND secondary = nullptr;
      while ((secondary = FindWindowExW(nullptr, secondary, L"Shell_SecondaryTrayWnd", nullptr))) {
        f(secondary);
      }
    }

    /**
     * @brief Hide every visible taskbar.
     */
    void hide_taskbars() {
      for_each_taskbar([](HWND hwnd) {
        if (IsWindowVisible(hwnd)) {
          ShowWindow(hwnd, SW_HIDE);
        }
      });
    }

    /**
     * @brief Show every hidden taskbar.
     */
    void show_taskbars() {
      for_each_taskbar([](HWND hwnd) {
        if (!IsWindowVisible(hwnd)) {
          ShowWindow(hwnd, SW_SHOWNA);
        }
      });
    }

    /**
     * @brief Re-hide a taskbar as soon as Explorer shows it again.
     *
     * @param hwnd Window that was shown.
     * @param id_object Object that was shown; only whole windows matter.
     */
    void CALLBACK on_window_shown(HWINEVENTHOOK, DWORD, HWND hwnd, LONG id_object, LONG, DWORD, DWORD) {
      if (id_object != OBJID_WINDOW || !hwnd) {
        return;
      }
      std::array<wchar_t, 64> class_name {};
      const int length = GetClassNameW(hwnd, class_name.data(), (int) class_name.size());
      if (length > 0 && windows::is_taskbar_class({class_name.data(), (size_t) length})) {
        ShowWindow(hwnd, SW_HIDE);
      }
    }

    void keep_desktop_covered();

    /**
     * @brief Window procedure of the hidden keeper window; re-hides the taskbars when Explorer recreates them, and
     *        keeps the desktop covered on its timer.
     *
     * @param hwnd Keeper window.
     * @param message Message identifier.
     * @param wparam Message parameter.
     * @param lparam Message parameter.
     * @return Result of the message.
     */
    LRESULT CALLBACK keeper_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
      if (message == WM_TIMER || (message != 0 && message == taskbar_created_message.load())) {
        hide_taskbars();
        keep_desktop_covered();
        return 0;
      }
      return DefWindowProcW(hwnd, message, wparam, lparam);
    }

    /**
     * @brief Get the full image path of the process that owns a window.
     *
     * @param hwnd Window to inspect.
     * @return Image path, or an empty string.
     */
    std::wstring window_image_path(HWND hwnd) {
      DWORD pid = 0;
      GetWindowThreadProcessId(hwnd, &pid);
      HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
      if (!process) {
        return {};
      }
      std::array<wchar_t, MAX_PATH> path {};
      auto size = (DWORD) path.size();
      std::wstring result;
      if (QueryFullProcessImageNameW(process, 0, path.data(), &size)) {
        result.assign(path.data(), size);
      }
      CloseHandle(process);
      return result;
    }

    /**
     * @brief Find the visible Steam Big Picture window.
     *
     * @return Window handle, or null.
     */
    HWND find_big_picture() {
      HWND found = nullptr;
      EnumWindows(
        [](HWND hwnd, LPARAM param) -> BOOL {
          if (!IsWindowVisible(hwnd)) {
            return TRUE;
          }
          std::array<wchar_t, 256> title {};
          const int length = GetWindowTextW(hwnd, title.data(), (int) title.size());
          if (length <= 0) {
            return TRUE;
          }
          if (windows::is_big_picture_window(window_image_path(hwnd), {title.data(), (size_t) length})) {
            *reinterpret_cast<HWND *>(param) = hwnd;
            return FALSE;
          }
          return TRUE;
        },
        reinterpret_cast<LPARAM>(&found)
      );
      return found;
    }

    /**
     * @brief Convert a Win32 rectangle.
     *
     * @param r Win32 rectangle.
     * @return The same rectangle as a windows::rect_t.
     */
    windows::rect_t to_rect(const RECT &r) {
      return {r.left, r.top, r.right, r.bottom};
    }

    /**
     * @brief Get the rectangle of a monitor.
     *
     * @param monitor Monitor handle.
     * @param rect Receives the monitor rectangle.
     * @return `true` on success.
     */
    bool monitor_rect(HMONITOR monitor, RECT &rect) {
      MONITORINFO monitor_info {};
      monitor_info.cbSize = sizeof(monitor_info);
      if (!GetMonitorInfoW(monitor, &monitor_info)) {
        return false;
      }
      rect = monitor_info.rcMonitor;
      return true;
    }

    /**
     * @brief Describe a monitor for the log: device name, rectangle and whether it is primary.
     *
     * @param monitor Monitor handle.
     * @return Description such as `\\.\DISPLAY1 0,0 3840x2160 primary`.
     */
    std::string describe_monitor(HMONITOR monitor) {
      MONITORINFOEXW monitor_info {};
      monitor_info.cbSize = sizeof(monitor_info);
      if (!GetMonitorInfoW(monitor, &monitor_info)) {
        return "unknown";
      }
      const auto &r = monitor_info.rcMonitor;
      std::string name;
      for (const wchar_t *ch = monitor_info.szDevice; *ch; ++ch) {
        name += (char) *ch;
      }
      return name + ' ' + std::to_string(r.left) + ',' + std::to_string(r.top) + ' ' + std::to_string(r.right - r.left) + 'x' +
             std::to_string(r.bottom - r.top) + ((monitor_info.dwFlags & MONITORINFOF_PRIMARY) ? " primary" : "");
    }

    /**
     * @brief Find an active monitor by its device name.
     *
     * @param device Device name such as `\\.\DISPLAY8`.
     * @return Monitor handle, or null if no active monitor has that name.
     */
    HMONITOR monitor_by_device(const std::wstring &device) {
      struct search_t {
        const std::wstring &device;
        HMONITOR monitor = nullptr;
      } search {device};

      EnumDisplayMonitors(
        nullptr,
        nullptr,
        [](HMONITOR monitor, HDC, LPRECT, LPARAM param) -> BOOL {
          auto &search = *reinterpret_cast<search_t *>(param);
          MONITORINFOEXW monitor_info {};
          monitor_info.cbSize = sizeof(monitor_info);
          if (GetMonitorInfoW(monitor, &monitor_info) && search.device == monitor_info.szDevice) {
            search.monitor = monitor;
            return FALSE;
          }
          return TRUE;
        },
        reinterpret_cast<LPARAM>(&search)
      );
      return search.monitor;
    }

    std::mutex streamed_mutex;  ///< Guards streamed_device and streamed_looked_up.
    std::wstring streamed_device;  ///< Device name `output_name` mapped to at the last lookup; empty for the primary.
    std::chrono::steady_clock::time_point streamed_looked_up;  ///< When `output_name` was last looked up.

    /**
     * @brief Find the monitor the host streams from, and remember its device name.
     *
     * Uses `output_name` when it maps to an active display, otherwise the primary monitor. Mapping `output_name` waits
     * for display changes in progress.
     *
     * @return Monitor handle.
     */
    HMONITOR streamed_monitor() {
      std::wstring device;
      if (!::config::video.output_name.empty()) {
        const auto display_name = display_device::map_output_name(::config::video.output_name);
        device.assign(display_name.begin(), display_name.end());
      }
      HMONITOR monitor = device.empty() ? nullptr : monitor_by_device(device);
      {
        std::lock_guard lock {streamed_mutex};
        streamed_device = monitor ? device : std::wstring {};
        streamed_looked_up = std::chrono::steady_clock::now();
      }
      return monitor ? monitor : MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
    }

    /**
     * @brief Get the streamed monitor's rectangle for the checks that run every second.
     *
     * Looks up `output_name` at most every streamed_rect_max_age, and only when allowed to; otherwise finds the monitor
     * by the device name of the last lookup, which never waits for a display change.
     *
     * @param rect Receives the rectangle.
     * @param may_look_up Whether this thread may wait for a display change in progress. The taskbar keeper must not:
     *                    a display change waits for its windows to handle `WM_DISPLAYCHANGE`.
     * @return `true` if the rectangle is known.
     */
    bool streamed_monitor_rect(RECT &rect, bool may_look_up) {
      std::wstring device;
      bool stale = false;
      {
        std::lock_guard lock {streamed_mutex};
        device = streamed_device;
        stale = std::chrono::steady_clock::now() - streamed_looked_up >= streamed_rect_max_age;
      }
      if (may_look_up && stale) {
        return monitor_rect(streamed_monitor(), rect);
      }
      HMONITOR monitor = device.empty() ? nullptr : monitor_by_device(device);
      return monitor_rect(monitor ? monitor : MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY), rect);
    }

    /**
     * @brief Describe a rectangle for the log.
     *
     * @param r Rectangle.
     * @return Description such as `1920x1080 at 0,0`.
     */
    std::string describe_rect(const RECT &r) {
      return std::to_string(r.right - r.left) + 'x' + std::to_string(r.bottom - r.top) + " at " + std::to_string(r.left) + ',' + std::to_string(r.top);
    }

    /**
     * @brief Resize Big Picture to fill the streamed monitor, if it does not already.
     *
     * @param hwnd Big Picture's window.
     * @return `true` if it was resized.
     */
    bool fit_big_picture(HWND hwnd) {
      RECT window {};
      RECT monitor {};
      if (!GetWindowRect(hwnd, &window) || !streamed_monitor_rect(monitor, true)) {
        return false;
      }
      if (!windows::big_picture_needs_fit(to_rect(window), to_rect(monitor), IsIconic(hwnd))) {
        return false;
      }
      SetWindowPos(hwnd, nullptr, monitor.left, monitor.top, monitor.right - monitor.left, monitor.bottom - monitor.top, SWP_NOZORDER | SWP_NOACTIVATE);
      BOOST_LOG(info) << "GameLink: resized Steam Big Picture from "sv << describe_rect(window) << " to fill the streamed display, "sv << describe_rect(monitor);
      return true;
    }

    /**
     * @brief Move a window onto the streamed monitor, covering it, if it is on another monitor.
     *
     * @param hwnd Window to move.
     */
    void move_to_streamed_monitor(HWND hwnd) {
      HMONITOR target = streamed_monitor();
      if (MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST) == target) {
        return;
      }
      RECT r {};
      if (!monitor_rect(target, r)) {
        return;
      }
      const auto from = describe_monitor(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST));
      SetWindowPos(hwnd, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE);
      BOOST_LOG(info) << "GameLink: moved Steam Big Picture from "sv << from << " to the streamed display"sv;
    }

    /**
     * @brief Whether a fullscreen window that is not Steam's is in the foreground, as on a reconnect mid-game.
     *
     * @return `true` if a game appears to be running in the foreground.
     */
    bool game_in_foreground() {
      HWND foreground = GetForegroundWindow();
      if (!foreground || windows::is_steam_process(window_image_path(foreground))) {
        return false;
      }
      RECT window {};
      RECT monitor {};
      if (!GetWindowRect(foreground, &window) || !monitor_rect(MonitorFromWindow(foreground, MONITOR_DEFAULTTONEAREST), monitor)) {
        return false;
      }
      return windows::covers_monitor(to_rect(window), to_rect(monitor));
    }

    /**
     * @brief Log every monitor on the desktop and which one is streamed.
     */
    void log_monitors() {
      std::string list;
      EnumDisplayMonitors(
        nullptr,
        nullptr,
        [](HMONITOR monitor, HDC, LPRECT, LPARAM param) -> BOOL {
          auto &out = *reinterpret_cast<std::string *>(param);
          out += out.empty() ? "" : "; ";
          out += describe_monitor(monitor);
          return TRUE;
        },
        reinterpret_cast<LPARAM>(&list)
      );
      BOOST_LOG(info) << "GameLink: monitors: "sv << list << " | streamed: "sv << describe_monitor(streamed_monitor());
    }

    /**
     * @brief Classify the foreground window for the focus watchdog.
     *
     * @param foreground Foreground window, or null.
     * @return What kind of window it is.
     */
    windows::foreground_e classify_foreground(HWND foreground) {
      if (!foreground) {
        return windows::foreground_e::desktop;
      }
      std::array<wchar_t, 64> class_name {};
      const int length = GetClassNameW(foreground, class_name.data(), (int) class_name.size());
      if (length > 0 && windows::is_shell_class({class_name.data(), (size_t) length})) {
        return windows::foreground_e::desktop;
      }
      const auto image = window_image_path(foreground);
      if (length > 0 && windows::is_shell_overlay(image, {class_name.data(), (size_t) length})) {
        return windows::foreground_e::desktop;
      }
      if (windows::is_steam_process(image) || image.ends_with(L"gameoverlayui64.exe") || image.ends_with(L"gameoverlayui.exe")) {
        return windows::foreground_e::steam;
      }
      std::wstring name = image.substr(image.find_last_of(L"\\/") + 1);
      std::ranges::transform(name, name.begin(), [](wchar_t ch) {
        return (wchar_t) std::towlower(ch);
      });
      return name == L"explorer.exe" ? windows::foreground_e::desktop : windows::foreground_e::game;
    }

    /**
     * @brief Describe a window for the log: process name, window class, title and whether it is hung or iconic.
     *
     * @param hwnd Window to describe, or null.
     * @return Description such as `GTA5_Enhanced.exe [sgaWindow] "Grand Theft Auto V"`.
     */
    std::string describe_window(HWND hwnd) {
      if (!hwnd) {
        return "(none)";
      }
      auto narrow = [](std::wstring_view text) {
        std::string out;
        for (const wchar_t ch : text) {
          out += (ch < 128) ? (char) ch : '?';
        }
        return out;
      };
      const auto image = window_image_path(hwnd);
      std::array<wchar_t, 64> class_name {};
      const int class_length = GetClassNameW(hwnd, class_name.data(), (int) class_name.size());
      std::array<wchar_t, 128> title {};
      const int title_length = GetWindowTextW(hwnd, title.data(), (int) title.size());
      std::string result = narrow(std::wstring_view {image}.substr(image.find_last_of(L"\\/") + 1));
      result += " [" + narrow({class_name.data(), (size_t) std::max(class_length, 0)}) + "] \"";
      result += narrow({title.data(), (size_t) std::max(title_length, 0)}) + '"';
      if (IsHungAppWindow(hwnd)) {
        result += " hung";
      }
      if (IsIconic(hwnd)) {
        result += " minimised";
      }
      return result;
    }

    /**
     * @brief Registry path of the console user's Steam key under `HKEY_USERS`.
     *
     * @return Path such as `S-1-5-21-...\\Software\\Valve\\Steam`, or an empty string when nobody is logged on.
     */
    std::wstring console_user_steam_key() {
      HANDLE token = nullptr;
      if (!WTSQueryUserToken(WTSGetActiveConsoleSessionId(), &token)) {
        return {};
      }
      std::array<BYTE, 256> buffer {};
      DWORD size = 0;
      std::wstring key;
      if (GetTokenInformation(token, TokenUser, buffer.data(), (DWORD) buffer.size(), &size)) {
        LPWSTR sid = nullptr;
        if (ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER *>(buffer.data())->User.Sid, &sid)) {
          key = std::wstring {sid} + L"\\Software\\Valve\\Steam";
          LocalFree(sid);
        }
      }
      CloseHandle(token);
      return key;
    }

    /**
     * @brief Whether Steam reports a running game for the console user (`RunningAppID` in their Steam registry key).
     *
     * Catches a game that is running but not in the foreground, for example after the host woke from sleep.
     *
     * @return `true` if Steam has a game running.
     */
    bool steam_game_running() {
      const auto app_id = windows::desktop::steam_running_app();
      if (app_id != 0) {
        BOOST_LOG(info) << "GameLink: Steam reports running app "sv << app_id;
      }
      return app_id != 0;
    }

    /**
     * @brief Move the cursor onto the streamed monitor.
     */
    void park_cursor() {
      RECT monitor {};
      if (!monitor_rect(streamed_monitor(), monitor)) {
        return;
      }
      long x = 0;
      long y = 0;
      windows::cursor_park_point(to_rect(monitor), x, y);
      if (SetCursorPos((int) x, (int) y)) {
        BOOST_LOG(info) << "GameLink: cursor moved to the streamed display"sv;
      } else {
        BOOST_LOG(warning) << "GameLink: cannot move the cursor: "sv << GetLastError();
      }
    }

    /**
     * @brief Press and release a key with SendInput().
     *
     * @param key Virtual-key code.
     */
    void tap_key(WORD key) {
      std::array<INPUT, 2> input {};
      input[0].type = INPUT_KEYBOARD;
      input[0].ki.wVk = key;
      input[1].type = INPUT_KEYBOARD;
      input[1].ki.wVk = key;
      input[1].ki.dwFlags = KEYEVENTF_KEYUP;
      SendInput((UINT) input.size(), input.data(), sizeof(INPUT));
    }

    /**
     * @brief Activate a window despite Windows' foreground lock, without moving it.
     *
     * Tries a plain SetForegroundWindow(), then attaching to the foreground thread's input, then a synthetic Alt tap,
     * which Windows treats as user input that unlocks foreground changes. When a closed (cloaked) Start window keeps
     * the foreground, none of these work, so the last resort, only while a cloaked window is in front, is a synthetic
     * click on the window's right edge, halfway down, where the cursor is parked while streaming anyway.
     *
     * @param hwnd Window to activate.
     * @return `true` if the window is in the foreground.
     */
    bool force_foreground(HWND hwnd) {
      if (GetForegroundWindow() == hwnd) {
        return true;
      }
      SetForegroundWindow(hwnd);
      if (GetForegroundWindow() == hwnd) {
        return true;
      }

      const DWORD self = GetCurrentThreadId();
      HWND foreground = GetForegroundWindow();
      const DWORD foreground_thread = foreground ? GetWindowThreadProcessId(foreground, nullptr) : 0;
      if (foreground_thread && foreground_thread != self && AttachThreadInput(self, foreground_thread, TRUE)) {
        BringWindowToTop(hwnd);
        SetForegroundWindow(hwnd);
        AttachThreadInput(self, foreground_thread, FALSE);
      }
      if (GetForegroundWindow() == hwnd) {
        return true;
      }

      tap_key(VK_MENU);
      SetForegroundWindow(hwnd);
      if (GetForegroundWindow() == hwnd) {
        return true;
      }

      // Only click past a hidden window, so a click never lands in a game that just would not come forward.
      DWORD cloaked = 0;
      HWND blocker = GetForegroundWindow();
      if (!blocker || FAILED(DwmGetWindowAttribute(blocker, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) || !cloaked) {
        return false;
      }
      RECT r {};
      if (!GetWindowRect(hwnd, &r) || r.right <= r.left || r.bottom <= r.top) {
        return false;
      }
      BOOST_LOG(info) << "GameLink: a hidden window keeps the foreground, clicking "sv << describe_window(hwnd);
      SetCursorPos(r.right - 2, r.top + (r.bottom - r.top) / 2);
      std::array<INPUT, 2> click {};
      click[0].type = INPUT_MOUSE;
      click[0].mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
      click[1].type = INPUT_MOUSE;
      click[1].mi.dwFlags = MOUSEEVENTF_LEFTUP;
      SendInput((UINT) click.size(), click.data(), sizeof(INPUT));
      for (int i = 0; i < 10 && GetForegroundWindow() != hwnd; ++i) {
        std::this_thread::sleep_for(20ms);
      }
      return GetForegroundWindow() == hwnd;
    }

    /**
     * @brief Restore a window, move it onto the streamed monitor and bring it to the foreground.
     *
     * @param hwnd Window to activate.
     * @return `true` if the window is in the foreground.
     */
    bool bring_to_front(HWND hwnd) {
      if (IsIconic(hwnd)) {
        ShowWindow(hwnd, SW_RESTORE);
      }
      move_to_streamed_monitor(hwnd);
      return force_foreground(hwnd);
    }

    /**
     * @brief Restore Big Picture, make it fill the streamed monitor and bring it to the foreground.
     *
     * @param hwnd Big Picture's window.
     * @return `true` if it is in the foreground.
     */
    bool bring_big_picture_to_front(HWND hwnd) {
      if (IsIconic(hwnd)) {
        ShowWindow(hwnd, SW_RESTORE);
      }
      fit_big_picture(hwnd);
      return force_foreground(hwnd);
    }

    /**
     * @brief Classify a top-level window for the desktop cover's placement.
     *
     * @param hwnd Window to classify.
     * @param cover The desktop cover.
     * @return Its kind.
     */
    windows::z_kind_e z_kind(HWND hwnd, HWND cover) {
      if (hwnd == cover) {
        return windows::z_kind_e::cover;
      }
      if (!IsWindowVisible(hwnd) || IsIconic(hwnd)) {
        return windows::z_kind_e::other;
      }
      DWORD cloaked = 0;
      if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) {
        return windows::z_kind_e::other;
      }
      std::array<wchar_t, 64> class_name {};
      const int length = GetClassNameW(hwnd, class_name.data(), (int) class_name.size());
      const std::wstring_view name {class_name.data(), (size_t) std::max(length, 0)};
      if (name == L"Progman"sv || name == L"WorkerW"sv) {
        return windows::z_kind_e::desktop;
      }
      RECT r {};
      if ((GetWindowLongW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) || !GetWindowRect(hwnd, &r) || r.right <= r.left || r.bottom <= r.top) {
        return windows::z_kind_e::other;
      }
      return windows::z_kind_e::window;
    }

    /**
     * @brief Keep the desktop cover over the whole streamed monitor, directly in front of the desktop.
     *
     * Runs on the taskbar keeper thread, which owns the cover, so it never waits for a display change.
     */
    void keep_desktop_covered() {
      HWND cover = desktop_cover;
      RECT monitor {};
      if (!cover || cover_raised || !streamed_monitor_rect(monitor, false)) {
        return;
      }
      std::vector<HWND> order;
      std::vector<windows::z_kind_e> kinds;
      for (HWND hwnd = GetTopWindow(nullptr); hwnd && order.size() < cover_max_windows; hwnd = GetWindow(hwnd, GW_HWNDNEXT)) {
        order.push_back(hwnd);
        kinds.push_back(z_kind(hwnd, cover));
      }
      const auto placement = windows::place_cover(kinds);
      RECT current {};
      GetWindowRect(cover, &current);
      const bool resize = !EqualRect(&current, &monitor) || !IsWindowVisible(cover);
      if (!placement.move && !resize) {
        return;
      }
      UINT flags = SWP_NOACTIVATE | SWP_SHOWWINDOW;
      HWND insert_after = HWND_TOP;
      if (!placement.move) {
        flags |= SWP_NOZORDER;
      } else if (placement.below) {
        insert_after = order[*placement.below];
      }
      SetWindowPos(cover, insert_after, monitor.left, monitor.top, monitor.right - monitor.left, monitor.bottom - monitor.top, flags);
    }

    /**
     * @brief Put the desktop cover on top of every window on the streamed display, to hide a Big Picture restart.
     *
     * Waits up to cover_wait for the taskbar keeper to create the cover at stream start. Called by the Steam focus
     * thread; the keeper leaves the cover alone until lower_cover().
     *
     * @return `true` if the cover is raised.
     */
    bool raise_cover() {
      const auto deadline = std::chrono::steady_clock::now() + cover_wait;
      while (!desktop_cover && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(20ms);
      }
      HWND cover = desktop_cover;
      RECT monitor {};
      if (!cover || !streamed_monitor_rect(monitor, true)) {
        return false;
      }
      cover_raised = true;
      SetWindowPos(cover, HWND_TOPMOST, monitor.left, monitor.top, monitor.right - monitor.left, monitor.bottom - monitor.top, SWP_NOACTIVATE | SWP_SHOWWINDOW);
      BOOST_LOG(info) << "GameLink: covering the stream while Big Picture restarts"sv;
      return true;
    }

    /**
     * @brief Put a raised cover back directly behind a window, normally Big Picture.
     *
     * @param in_front Window to put the cover behind, or null to leave its place to the taskbar keeper.
     */
    void lower_cover(HWND in_front) {
      HWND cover = desktop_cover;
      if (!cover_raised.exchange(false) || !cover) {
        return;
      }
      constexpr UINT flags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE;
      SetWindowPos(cover, HWND_NOTOPMOST, 0, 0, 0, 0, flags);
      if (in_front && IsWindow(in_front)) {
        SetWindowPos(cover, in_front, 0, 0, 0, 0, flags);
      }
      BOOST_LOG(info) << "GameLink: stream uncovered"sv;
    }

    /**
     * @brief Whether a restarted Big Picture can be shown: it is in front and fills the streamed monitor.
     *
     * @param hwnd Big Picture's window.
     * @return `true` if it is ready.
     */
    bool big_picture_ready(HWND hwnd) {
      RECT window {};
      RECT monitor {};
      return GetWindowRect(hwnd, &window) && streamed_monitor_rect(monitor, false) &&
             windows::big_picture_ready(GetForegroundWindow() == hwnd, to_rect(window), to_rect(monitor));
    }

    /**
     * @brief Put the desktop cover back in front of the desktop when the foreground changes, as when a game exits.
     */
    void CALLBACK on_foreground_changed(HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD) {
      keep_desktop_covered();
    }

    /**
     * @brief Window procedure of the desktop cover: black, never activated, follows display changes.
     *
     * @param hwnd Cover window.
     * @param message Message identifier.
     * @param wparam Message parameter.
     * @param lparam Message parameter.
     * @return Result of the message.
     */
    LRESULT CALLBACK cover_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
      switch (message) {
        case WM_MOUSEACTIVATE:
          return MA_NOACTIVATE;
        case WM_DISPLAYCHANGE:
          keep_desktop_covered();
          return 0;
        default:
          return DefWindowProcW(hwnd, message, wparam, lparam);
      }
    }

    /**
     * @brief Create the desktop cover on the calling thread and place it.
     *
     * The cover is a black window over the streamed monitor, directly in front of the desktop, so the desktop, its
     * icons and its wallpaper never show in the stream, for example between two games. It never takes the
     * foreground, is not in Alt+Tab, and goes away with the thread or the process.
     *
     * @return The cover, or null.
     */
    HWND create_desktop_cover() {
      HINSTANCE instance = GetModuleHandleW(nullptr);
      const std::wstring class_name {windows::desktop_cover_class};
      WNDCLASSEXW window_class {};
      window_class.cbSize = sizeof(window_class);
      window_class.lpfnWndProc = cover_proc;
      window_class.hInstance = instance;
      window_class.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
      window_class.lpszClassName = class_name.c_str();
      RegisterClassExW(&window_class);
      HWND cover = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, class_name.c_str(), L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, instance, nullptr);
      if (!cover) {
        BOOST_LOG(warning) << "GameLink: cannot create the desktop cover: "sv << GetLastError();
        return nullptr;
      }
      cover_raised = false;
      desktop_cover = cover;
      keep_desktop_covered();
      BOOST_LOG(info) << "GameLink: desktop covered on the streamed display"sv;
      return cover;
    }

    /**
     * @brief Find the open shell overlay: the foreground window when it is a Start, Search, flyout, Task View or
     *        taskbar menu window.
     *
     * Only the foreground window counts, and only while it is not cloaked: an open overlay always takes the
     * foreground, while a closed Start window stays around cloaked and can even keep the foreground (Escape does
     * nothing to it; `force_foreground` clicks past it).
     *
     * @param ignored Windows to leave out, such as ones that would not close earlier.
     * @return The open overlay, or an empty list.
     */
    std::vector<HWND> find_shell_overlays(const std::set<HWND> &ignored = {}) {
      HWND foreground = GetForegroundWindow();
      if (!foreground || ignored.contains(foreground)) {
        return {};
      }
      std::array<wchar_t, 64> class_name {};
      const int length = GetClassNameW(foreground, class_name.data(), (int) class_name.size());
      if (length <= 0 || !windows::is_shell_overlay(window_image_path(foreground), {class_name.data(), (size_t) length})) {
        return {};
      }
      DWORD cloaked = 0;
      if (SUCCEEDED(DwmGetWindowAttribute(foreground, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) {
        return {};
      }
      return {foreground};
    }

    /**
     * @brief Close the open Start menu, Search, flyouts, Task View and taskbar menus, so they do not cover Steam or
     *        the game.
     *
     * Presses Escape while an overlay is in the foreground, as the old prep script did. Never presses the Windows key.
     *
     * @param ignored Overlays to leave alone.
     * @return `true` if no overlay is left in front.
     */
    bool dismiss_shell_overlays(const std::set<HWND> &ignored = {}) {
      for (int step = 0; step < overlay_dismiss_steps; ++step) {
        const auto open = find_shell_overlays(ignored);
        if (step == 0 && !open.empty()) {
          BOOST_LOG(info) << "GameLink: closing shell overlay "sv << describe_window(open.front());
        }
        switch (windows::next_dismiss_step(!open.empty(), !open.empty() && GetForegroundWindow() == open.front())) {
          case windows::dismiss_step_e::done:
            if (step > 0) {
              BOOST_LOG(info) << "GameLink: shell overlay closed"sv;
            }
            return true;
          case windows::dismiss_step_e::leave:
            return true;
          case windows::dismiss_step_e::escape:
            tap_key(VK_ESCAPE);
            std::this_thread::sleep_for(overlay_key_delay);
            break;
        }
      }
      const auto left = find_shell_overlays(ignored);
      if (!left.empty()) {
        BOOST_LOG(warning) << "GameLink: could not close shell overlay "sv << describe_window(left.front());
      }
      return left.empty();
    }

    /**
     * @brief System cursor identifiers replaced while streaming (the `OCR_*` values), as the old prep script did.
     */
    constexpr std::array<DWORD, 15> system_cursor_ids {32512, 32513, 32514, 32515, 32516, 32640, 32641, 32642, 32643, 32644, 32645, 32646, 32648, 32649, 32650};

    /**
     * @brief Create a fully transparent 32x32 cursor.
     *
     * @return Cursor handle; SetSystemCursor() takes ownership of it.
     */
    HCURSOR create_blank_cursor() {
      std::array<BYTE, 128> and_mask;
      std::array<BYTE, 128> xor_mask {};
      and_mask.fill(0xFF);
      return CreateCursor(nullptr, 0, 0, 32, 32, and_mask.data(), xor_mask.data());
    }

    /**
     * @brief Run a function on a short-lived thread attached to the `Default` desktop and wait for it.
     *
     * @param f Function to run.
     */
    template<class F>
    void run_on_default_desktop(F &&f) {
      std::thread {[&f]() {
        attach_to_default_desktop();
        f();
      }}.join();
    }

    /**
     * @brief Enable a privilege in the process token.
     *
     * @param name Privilege name.
     * @return `true` if the privilege is enabled.
     */
    bool enable_privilege(const wchar_t *name) {
      HANDLE token = nullptr;
      if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token)) {
        return false;
      }
      TOKEN_PRIVILEGES privileges {};
      privileges.PrivilegeCount = 1;
      privileges.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
      bool ok = LookupPrivilegeValueW(nullptr, name, &privileges.Privileges[0].Luid) &&
                AdjustTokenPrivileges(token, FALSE, &privileges, 0, nullptr, nullptr) &&
                GetLastError() == ERROR_SUCCESS;
      CloseHandle(token);
      return ok;
    }

    /**
     * @brief Stream shell backend for Windows.
     */
    class windows_backend_t: public backend_t {
    public:
      /**
       * @brief Stop the taskbar keeper and focus threads.
       */
      ~windows_backend_t() override {
        stop_focus_watchdog();
        stop_focus();
        stop_keeper();
      }

      bool hide_taskbar() override {
        if (keeper_.joinable()) {
          return true;
        }
        std::promise<DWORD> started;
        auto started_future = started.get_future();
        keeper_ = std::thread {[promise = std::move(started)]() mutable {
          keeper_main(promise);
        }};
        keeper_thread_id_ = started_future.get();
        if (!keeper_thread_id_) {
          keeper_.join();
          return false;
        }
        return true;
      }

      void show_taskbar() override {
        if (keeper_.joinable()) {
          // The keeper shows the taskbars from its own thread, which is attached to the right desktop.
          stop_keeper();
          return;
        }
        std::thread {[]() {
          if (attach_to_default_desktop()) {
            show_taskbars();
          }
        }}.join();
      }

      bool hide_system_cursor() override {
        bool ok = false;
        run_on_default_desktop([this, &ok]() {
          for (const auto id : system_cursor_ids) {
            if (!saved_cursors_.contains(id)) {
              // LoadCursor returns the shared system cursor; keep a copy so the user's scheme can be put back.
              if (HCURSOR current = LoadCursorW(nullptr, MAKEINTRESOURCEW(id))) {
                if (HCURSOR copy = CopyIcon(current)) {
                  saved_cursors_[id] = copy;
                }
              }
            }
            if (HCURSOR blank = create_blank_cursor(); blank && SetSystemCursor(blank, id)) {
              ok = true;
            }
          }
        });
        return ok;
      }

      void show_system_cursor(bool after_crash) override {
        run_on_default_desktop([this, after_crash]() {
          if (after_crash || saved_cursors_.empty()) {
            // Reload the cursor scheme from the registry; the copies of the original cursors died with the crash.
            SystemParametersInfoW(SPI_SETCURSORS, 0, nullptr, 0);
            return;
          }
          for (const auto &[id, cursor] : saved_cursors_) {
            SetSystemCursor(cursor, id);
          }
          saved_cursors_.clear();
        });
      }

      void focus_steam(bool restart_big_picture) override {
        stop_focus();
        {
          std::lock_guard lock {focus_mutex_};
          focus_stop_ = false;
        }
        focus_ = std::thread {[this, restart_big_picture]() {
          focus_main(restart_big_picture);
        }};
      }

      void stop_focus() override {
        {
          std::lock_guard lock {focus_mutex_};
          focus_stop_ = true;
        }
        focus_cv_.notify_all();
        if (focus_.joinable()) {
          focus_.join();
        }
      }

      void start_focus_watchdog() override {
        stop_focus_watchdog();
        {
          std::lock_guard lock {watchdog_mutex_};
          watchdog_stop_ = false;
        }
        watchdog_ = std::thread {[this]() {
          watchdog_main();
        }};
      }

      void stop_focus_watchdog() override {
        {
          std::lock_guard lock {watchdog_mutex_};
          watchdog_stop_ = true;
        }
        watchdog_cv_.notify_all();
        if (watchdog_.joinable()) {
          watchdog_.join();
        }
      }

      bool sleep() override {
        HMODULE powrprof = LoadLibraryExW(L"powrprof.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!powrprof) {
          return false;
        }
        using set_suspend_state_fn = BOOLEAN(WINAPI *)(BOOLEAN, BOOLEAN, BOOLEAN);
        auto set_suspend_state = reinterpret_cast<set_suspend_state_fn>(GetProcAddress(powrprof, "SetSuspendState"));
        bool ok = false;
        if (set_suspend_state) {
          if (!enable_privilege(L"SeShutdownPrivilege")) {
            BOOST_LOG(warning) << "GameLink: cannot enable the shutdown privilege: "sv << GetLastError();
          }
          // Sleep (not hibernate), allow wake events so Wake-on-LAN keeps working.
          ok = set_suspend_state(FALSE, FALSE, FALSE);
          if (!ok) {
            BOOST_LOG(warning) << "GameLink: SetSuspendState failed: "sv << GetLastError();
          }
        }
        FreeLibrary(powrprof);
        return ok;
      }

    private:
      /**
       * @brief Body of the taskbar keeper thread.
       *
       * Hides the taskbars and covers the desktop on the streamed display, then keeps them so with a show event hook,
       * a foreground event hook, the `TaskbarCreated` message and a timer until it receives `WM_QUIT`. Shows the
       * taskbars and removes the cover before returning.
       *
       * @param started Receives the thread identifier once the message queue exists, or 0 if the thread cannot reach
       *                the `Default` desktop and returns at once.
       */
      static void keeper_main(std::promise<DWORD> &started) {
        const bool attached = attach_to_default_desktop();

        // Create the message queue before publishing the thread id, so WM_QUIT can be posted to it.
        MSG msg;
        PeekMessageW(&msg, nullptr, WM_USER, WM_USER, PM_NOREMOVE);
        started.set_value(attached ? GetCurrentThreadId() : 0);
        if (!attached) {
          return;
        }

        taskbar_created_message = RegisterWindowMessageW(L"TaskbarCreated");

        HINSTANCE instance = GetModuleHandleW(nullptr);
        WNDCLASSEXW window_class {};
        window_class.cbSize = sizeof(window_class);
        window_class.lpfnWndProc = keeper_proc;
        window_class.hInstance = instance;
        window_class.lpszClassName = L"GameLinkTaskbarKeeper";
        RegisterClassExW(&window_class);

        // A hidden top-level window: broadcast messages such as TaskbarCreated do not reach message-only windows.
        HWND window = CreateWindowExW(WS_EX_TOOLWINDOW, window_class.lpszClassName, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, instance, nullptr);
        if (window) {
          // Explorer runs at medium integrity and Sunshine as SYSTEM, so allow its broadcast through UIPI.
          ChangeWindowMessageFilterEx(window, taskbar_created_message, MSGFLT_ALLOW, nullptr);
          SetTimer(window, 1, keeper_timer_ms, nullptr);
        } else {
          BOOST_LOG(warning) << "GameLink: cannot create the taskbar keeper window: "sv << GetLastError();
          SetTimer(nullptr, 0, keeper_timer_ms, nullptr);
        }
        HWINEVENTHOOK hook = SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_SHOW, nullptr, on_window_shown, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
        HWINEVENTHOOK foreground_hook = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, on_foreground_changed, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);

        hide_taskbars();
        HWND cover = create_desktop_cover();

        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
          if (msg.message == WM_TIMER && !msg.hwnd) {
            hide_taskbars();
            keep_desktop_covered();
            continue;
          }
          TranslateMessage(&msg);
          DispatchMessageW(&msg);
        }

        if (hook) {
          UnhookWinEvent(hook);
        }
        if (foreground_hook) {
          UnhookWinEvent(foreground_hook);
        }
        if (cover) {
          desktop_cover = nullptr;
          DestroyWindow(cover);
        }
        if (window) {
          DestroyWindow(window);
        }
        show_taskbars();
      }

      /**
       * @brief Stop the taskbar keeper and wait for it to show the taskbars.
       */
      void stop_keeper() {
        if (!keeper_.joinable()) {
          return;
        }
        PostThreadMessageW(keeper_thread_id_, WM_QUIT, 0, 0);
        keeper_.join();
        keeper_thread_id_ = 0;
      }

      /**
       * @brief Wait for the focus thread's stop request.
       *
       * @param duration Longest time to wait.
       * @return `true` if the thread should stop.
       */
      bool wait_for_stop(std::chrono::milliseconds duration) {
        std::unique_lock lock {focus_mutex_};
        return focus_cv_.wait_for(lock, duration, [this]() {
          return focus_stop_;
        });
      }

      /**
       * @brief Close Big Picture if it is open, so it reopens on the streamed display.
       *
       * Waits up to five seconds for the window to go away.
       *
       * @return `false` if the thread was asked to stop.
       */
      bool close_big_picture() {
        if (!find_big_picture()) {
          return true;
        }
        platf::open_url("steam://close/bigpicture");
        for (int i = 0; i < 20 && find_big_picture(); ++i) {
          if (wait_for_stop(250ms)) {
            return false;
          }
        }
        return true;
      }

      /**
       * @brief Body of the Steam focus thread.
       *
       * Closes any open Start menu, Search or flyout first, as one left open before sleep covers everything after a
       * wake. Then, unless a game is already running: parks the cursor on the streamed display, restarts Big Picture
       * there behind the raised desktop cover, and retries focusing it until it succeeds or times out; the cover drops
       * once Big Picture fills the stream. For a direct launch it only resizes Big Picture to the streamed display.
       *
       * @param restart_big_picture Whether to restart Big Picture; `false` for a direct launch.
       */
      void focus_main(bool restart_big_picture) {
        if (!attach_to_default_desktop()) {
          return;
        }
        dismiss_shell_overlays();
        if (game_in_foreground() || steam_game_running()) {
          BOOST_LOG(info) << "GameLink: a game is running, leaving Steam alone"sv;
          // Windows may have resized Big Picture while the displays changed; have it ready for when the game ends.
          if (HWND big_picture = find_big_picture()) {
            fit_big_picture(big_picture);
          }
          return;
        }
        log_monitors();
        park_cursor();
        if (!restart_big_picture) {
          // A direct launch: the game comes next, so leave Big Picture where it is, only sized to the stream.
          if (HWND big_picture = find_big_picture()) {
            fit_big_picture(big_picture);
          }
          return;
        }
        // Steam's own window shows while Big Picture is closed, and the new Big Picture opens in a window before it
        // goes fullscreen: hide both behind the cover until Big Picture fills the stream.
        raise_cover();

        struct cover_guard_t {
          HWND in_front = nullptr;  ///< Window to put the cover behind when it drops.

          /**
           * @brief Drop the cover however the focus ends.
           */
          ~cover_guard_t() {
            lower_cover(in_front);
          }
        } cover_guard;

        if (!close_big_picture()) {
          return;
        }
        platf::open_url("steam://open/bigpicture");

        const auto deadline = std::chrono::steady_clock::now() + focus_timeout;
        const auto cover_deadline = std::chrono::steady_clock::now() + cover_max_raised;
        std::unique_lock lock {focus_mutex_};
        while (!focus_stop_ && std::chrono::steady_clock::now() < deadline) {
          lock.unlock();
          if (cover_raised && std::chrono::steady_clock::now() >= cover_deadline) {
            BOOST_LOG(warning) << "GameLink: Big Picture did not come to the front in time, uncovering the stream"sv;
            lower_cover(nullptr);
          }
          HWND window = find_big_picture();
          const bool focused = window && bring_big_picture_to_front(window);
          lock.lock();
          if (focused) {
            // An overlay that opened meanwhile would still cover Big Picture, even though it is the foreground window.
            if (!find_shell_overlays().empty()) {
              lock.unlock();
              dismiss_shell_overlays();
              bring_big_picture_to_front(window);
              lock.lock();
            }
            BOOST_LOG(info) << "GameLink: Steam Big Picture is in the foreground"sv;
            lock.unlock();
            cover_guard.in_front = window;
            if (cover_raised) {
              const auto ready_deadline = std::chrono::steady_clock::now() + cover_ready_timeout;
              while (!big_picture_ready(window) && std::chrono::steady_clock::now() < ready_deadline) {
                if (wait_for_stop(50ms)) {
                  return;
                }
                fit_big_picture(window);
              }
              wait_for_stop(cover_settle);
            }
            return;
          }
          focus_cv_.wait_for(lock, focus_interval, [this]() {
            return focus_stop_;
          });
        }
        if (!focus_stop_) {
          BOOST_LOG(warning) << "GameLink: could not bring Steam Big Picture to the foreground"sv;
        }
      }

      /**
       * @brief Body of the focus watchdog thread.
       *
       * Remembers the last game window that was in front, and when the desktop has been in front for
       * watchdog_grace brings that window back, or Big Picture if the game window is gone or hidden (a game stuck
       * while quitting, for example). Keeps Big Picture filling the streamed display meanwhile. An open Start menu, Search or flyout counts as the desktop, and one that stays
       * open for watchdog_grace is closed, even when it covers a game that is still the foreground window. Overlays
       * that do not close are left alone afterwards.
       */
      void watchdog_main() {
        if (!attach_to_default_desktop()) {
          return;
        }
        HWND game_window = nullptr;
        HWND last_foreground = nullptr;
        auto desktop_since = std::chrono::steady_clock::now();
        bool desktop_in_front = false;
        std::set<HWND> stubborn_overlays;
        auto overlay_since = std::chrono::steady_clock::now();
        bool overlay_open = false;

        std::unique_lock lock {watchdog_mutex_};
        while (!watchdog_cv_.wait_for(lock, watchdog_interval, [this]() {
          return watchdog_stop_;
        })) {
          lock.unlock();
          HWND foreground = GetForegroundWindow();
          const auto kind = classify_foreground(foreground);
          const auto now = std::chrono::steady_clock::now();
          if (foreground != last_foreground) {
            // Log every foreground change while streaming: it is the only view into the console session.
            BOOST_LOG(info) << "GameLink: foreground: "sv << describe_window(foreground);
            last_foreground = foreground;
          }
          std::erase_if(stubborn_overlays, [](HWND overlay) {
            return !IsWindow(overlay);
          });
          if (find_shell_overlays(stubborn_overlays).empty()) {
            overlay_open = false;
          } else if (!overlay_open) {
            overlay_open = true;
            overlay_since = now;
          } else if (now - overlay_since >= watchdog_grace) {
            BOOST_LOG(info) << "GameLink: a shell overlay stayed open while streaming, closing it"sv;
            if (!dismiss_shell_overlays(stubborn_overlays)) {
              for (HWND overlay : find_shell_overlays(stubborn_overlays)) {
                stubborn_overlays.insert(overlay);
              }
            }
            overlay_open = false;
          }
          if (kind == windows::foreground_e::game) {
            game_window = foreground;
          }
          if (kind != windows::foreground_e::desktop) {
            desktop_in_front = false;
          } else if (!desktop_in_front) {
            desktop_in_front = true;
            desktop_since = now;
          }

          // Windows resizes Big Picture when the displays change, as at a reconnect; keep it filling the stream.
          if (HWND big_picture = find_big_picture()) {
            fit_big_picture(big_picture);
          }

          const bool game_visible = game_window && IsWindow(game_window) && IsWindowVisible(game_window) && !IsIconic(game_window);
          const auto desktop_for = desktop_in_front ? std::chrono::duration_cast<std::chrono::milliseconds>(now - desktop_since) : 0ms;
          switch (windows::decide_focus(kind, game_visible, desktop_for, watchdog_grace)) {
            case windows::focus_action_e::focus_game:
              BOOST_LOG(info) << "GameLink: the desktop was in front, bringing the game back"sv;
              bring_to_front(game_window);
              desktop_in_front = false;
              break;
            case windows::focus_action_e::focus_big_picture:
              {
                BOOST_LOG(info) << "GameLink: the desktop was in front with no game window, bringing Big Picture back"sv;
                game_window = nullptr;
                if (HWND big_picture = find_big_picture()) {
                  bring_big_picture_to_front(big_picture);
                } else {
                  platf::open_url("steam://open/bigpicture");
                }
                desktop_in_front = false;
                break;
              }
            case windows::focus_action_e::none:
              break;
          }
          lock.lock();
        }
      }

      std::thread watchdog_;  ///< Focus watchdog thread.
      std::mutex watchdog_mutex_;  ///< Guards watchdog_stop_.
      std::condition_variable watchdog_cv_;  ///< Wakes the watchdog when it should stop.
      bool watchdog_stop_ = false;  ///< Whether the watchdog should stop.

      std::map<DWORD, HCURSOR> saved_cursors_;  ///< Copies of the system cursors replaced by hide_system_cursor().

      std::thread keeper_;  ///< Taskbar keeper thread.
      DWORD keeper_thread_id_ = 0;  ///< Thread identifier of the keeper, for WM_QUIT.

      std::thread focus_;  ///< Steam focus thread.
      std::mutex focus_mutex_;  ///< Guards focus_stop_.
      std::condition_variable focus_cv_;  ///< Wakes the focus thread when it should stop.
      bool focus_stop_ = false;  ///< Whether the focus thread should stop.
    };
  }  // namespace

  std::unique_ptr<backend_t> make_platform_backend() {
    return std::make_unique<windows_backend_t>();
  }

  bool platform_supported() {
    return true;
  }
}  // namespace gamelink::shell

namespace gamelink::shell::windows::desktop {
  bool run(const std::function<void()> &function) {
    bool ran = false;
    std::thread {[&function, &ran]() {
      if (attach_to_default_desktop()) {
        function();
        ran = true;
      }
    }}.join();
    return ran;
  }

  foreground_info_t foreground() {
    foreground_info_t info;
    HWND window = GetForegroundWindow();
    info.kind = classify_foreground(window);
    if (!window) {
      return info;
    }
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    info.pid = pid;
    info.image_path = window_image_path(window);
    std::array<wchar_t, 256> title {};
    if (const int length = GetWindowTextW(window, title.data(), (int) title.size()); length > 0) {
      info.title.assign(title.data(), (size_t) length);
    }
    RECT window_rect {};
    RECT monitor {};
    info.fullscreen = GetWindowRect(window, &window_rect) && monitor_rect(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), monitor) &&
                      covers_monitor(to_rect(window_rect), to_rect(monitor));
    return info;
  }

  bool show_big_picture() {
    if (HWND big_picture = find_big_picture()) {
      return bring_big_picture_to_front(big_picture);
    }
    BOOST_LOG(info) << "GameLink: Big Picture is not open, asking Steam to open it"sv;
    platf::open_url("steam://open/bigpicture");
    return true;
  }

  bool close_foreground_window() {
    HWND window = GetForegroundWindow();
    if (!window || classify_foreground(window) != foreground_e::game) {
      return false;
    }
    BOOST_LOG(info) << "GameLink: closing the window in front: "sv << describe_window(window);
    // What Alt+F4 sends; the application can still ask before closing.
    return PostMessageW(window, WM_SYSCOMMAND, SC_CLOSE, 0);
  }

  std::uint32_t steam_running_app() {
    const auto key = console_user_steam_key();
    if (key.empty()) {
      return 0;
    }
    DWORD app_id = 0;
    DWORD size = sizeof(app_id);
    if (RegGetValueW(HKEY_USERS, key.c_str(), L"RunningAppID", RRF_RT_REG_DWORD, nullptr, &app_id, &size) != ERROR_SUCCESS) {
      return 0;
    }
    return app_id;
  }

  std::wstring steam_app_name(std::uint32_t app_id) {
    const auto key = console_user_steam_key();
    if (key.empty() || app_id == 0) {
      return {};
    }
    const auto app_key = key + L"\\Apps\\" + std::to_wstring(app_id);
    std::array<wchar_t, 256> name {};
    DWORD size = (DWORD) (name.size() * sizeof(wchar_t));
    if (RegGetValueW(HKEY_USERS, app_key.c_str(), L"Name", RRF_RT_REG_SZ, nullptr, name.data(), &size) != ERROR_SUCCESS) {
      return {};
    }
    return {name.data()};
  }

  bool big_picture_in_front() {
    HWND big_picture = find_big_picture();
    return big_picture && big_picture == GetForegroundWindow();
  }

  std::wstring steam_path() {
    std::array<wchar_t, MAX_PATH> path {};
    if (const auto key = console_user_steam_key(); !key.empty()) {
      DWORD size = (DWORD) (path.size() * sizeof(wchar_t));
      if (RegGetValueW(HKEY_USERS, key.c_str(), L"SteamPath", RRF_RT_REG_SZ, nullptr, path.data(), &size) == ERROR_SUCCESS && path[0] != L'\0') {
        return {path.data()};
      }
    }
    DWORD size = (DWORD) (path.size() * sizeof(wchar_t));
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\WOW6432Node\\Valve\\Steam", L"InstallPath", RRF_RT_REG_SZ, nullptr, path.data(), &size) == ERROR_SUCCESS) {
      return {path.data()};
    }
    return {};
  }

  std::uint32_t steam_active_user() {
    const auto key = console_user_steam_key();
    if (key.empty()) {
      return 0;
    }
    DWORD user = 0;
    DWORD size = sizeof(user);
    const auto process_key = key + L"\\ActiveProcess";
    if (RegGetValueW(HKEY_USERS, process_key.c_str(), L"ActiveUser", RRF_RT_REG_DWORD, nullptr, &user, &size) != ERROR_SUCCESS) {
      return 0;
    }
    return user;
  }

  std::uint32_t steam_pid() {
    const auto key = console_user_steam_key();
    if (key.empty()) {
      return 0;
    }
    DWORD pid = 0;
    DWORD size = sizeof(pid);
    const auto process_key = key + L"\\ActiveProcess";
    if (RegGetValueW(HKEY_USERS, process_key.c_str(), L"pid", RRF_RT_REG_DWORD, nullptr, &pid, &size) != ERROR_SUCCESS) {
      return 0;
    }
    return pid;
  }
}  // namespace gamelink::shell::windows::desktop
