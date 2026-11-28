/**
 * @file src/platform/windows/gamelink_actions.cpp
 * @brief Windows backend of the GameLink host actions: processes, closing and killing the game, Steam.
 *
 * The host runs as SYSTEM in the console session, so it can open, close and kill the console user's processes.
 * Window calls run on helper threads attached to the `Default` desktop (see gamelink_shell.h).
 */
// standard includes
#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <set>
#include <stop_token>
#include <string>
#include <thread>
#include <vector>

// platform includes
#include <Windows.h>

// TlHelp32.h needs the declarations from Windows.h first.
#include <TlHelp32.h>

// local includes
#include "src/gamelink/actions.h"
#include "src/gamelink/steam.h"
#include "src/gamelink/stream_shell.h"
#include "src/logging.h"
#include "src/platform/common.h"
#include "src/platform/windows/gamelink_shell.h"
#include "src/platform/windows/utf_utils.h"

using namespace std::literals;

namespace gamelink::actions {
  namespace {
    /**
     * @brief Longest wait for Big Picture to come to the front before a Steam page is opened.
     */
    constexpr auto page_wait = std::chrono::seconds {10};

    /**
     * @brief How often the wait for Big Picture checks the window in front.
     */
    constexpr auto page_poll = std::chrono::milliseconds {250};

    namespace desktop = shell::windows::desktop;

    /**
     * @brief Creation time of a process as one number.
     *
     * @param process Process handle with query access.
     * @return Creation time in 100 ns units, or 0 if it cannot be read.
     */
    std::uint64_t creation_time(HANDLE process) {
      FILETIME created {};
      FILETIME exited {};
      FILETIME kernel {};
      FILETIME user {};
      if (!GetProcessTimes(process, &created, &exited, &kernel, &user)) {
        return 0;
      }
      return (std::uint64_t {created.dwHighDateTime} << 32) | created.dwLowDateTime;
    }

    /**
     * @brief Open a process and check that it is still the same process, not a reused PID.
     *
     * @param process Process identity.
     * @param access Access rights besides query access.
     * @return Handle, or null if the process is gone or cannot be opened.
     */
    HANDLE open_same(const process_id_t &process, DWORD access) {
      HANDLE handle = OpenProcess(access | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process.pid);
      if (!handle) {
        return nullptr;
      }
      if (process.created != 0 && creation_time(handle) != process.created) {
        CloseHandle(handle);
        return nullptr;
      }
      return handle;
    }

    /**
     * @brief Whether an executable path names Steam's client, `steam.exe`.
     *
     * @param path Executable path.
     * @return `true` for `steam.exe`, any case.
     */
    bool file_name_is_steam_exe(std::wstring_view path) {
      const auto separator = path.find_last_of(L"\\/");
      const auto name = separator == std::wstring_view::npos ? path : path.substr(separator + 1);
      return _wcsicmp(std::wstring {name}.c_str(), L"steam.exe") == 0;
    }

    /**
     * @brief Host actions backend for Windows.
     */
    class windows_backend_t: public backend_t {
    public:
      bool supported() override {
        return true;
      }

      std::vector<process_t> processes() override {
        std::vector<process_t> result;
        HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snapshot == INVALID_HANDLE_VALUE) {
          BOOST_LOG(warning) << "GameLink: cannot list processes: "sv << GetLastError();
          return result;
        }
        PROCESSENTRY32W entry {};
        entry.dwSize = sizeof(entry);
        for (bool more = Process32FirstW(snapshot, &entry); more; more = Process32NextW(snapshot, &entry)) {
          process_t process;
          process.id.pid = entry.th32ProcessID;
          process.parent = entry.th32ParentProcessID;
          process.image = utf_utils::to_utf8(entry.szExeFile);
          DWORD session = 0;
          process.session = ProcessIdToSessionId(entry.th32ProcessID, &session) ? session : 0xFFFFFFFF;
          if (HANDLE handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID)) {
            process.id.created = creation_time(handle);
            std::array<wchar_t, MAX_PATH> path {};
            auto size = (DWORD) path.size();
            if (QueryFullProcessImageNameW(handle, 0, path.data(), &size)) {
              process.image = utf_utils::to_utf8({path.data(), size});
            }
            CloseHandle(handle);
          }
          result.push_back(std::move(process));
        }
        CloseHandle(snapshot);
        return result;
      }

      foreground_t foreground() override {
        desktop::foreground_info_t info;
        desktop::run([&info]() {
          info = desktop::foreground();
        });
        foreground_t result;
        result.pid = info.pid;
        result.fullscreen = info.fullscreen;
        result.steam = info.kind == shell::windows::foreground_e::steam;
        result.shell = info.kind == shell::windows::foreground_e::desktop;
        result.title = utf_utils::to_utf8(info.title);
        const auto separator = info.image_path.find_last_of(L"\\/");
        result.image = utf_utils::to_utf8(separator == std::wstring::npos ? info.image_path : info.image_path.substr(separator + 1));
        return result;
      }

      steam_app_t steam_app() override {
        steam_app_t app;
        app.id = desktop::steam_running_app();
        if (app.id != 0) {
          app.name = utf_utils::to_utf8(desktop::steam_app_name(app.id));
        }
        return app;
      }

      std::uint32_t console_session() override {
        return WTSGetActiveConsoleSessionId();
      }

      std::uint32_t self_pid() override {
        return GetCurrentProcessId();
      }

      void close(const std::vector<process_id_t> &processes) override {
        std::set<DWORD> pids;
        for (const auto &process : processes) {
          pids.insert(process.pid);
        }
        desktop::run([&pids]() {
          struct context_t {
            const std::set<DWORD> *pids;  ///< Processes to close.
            int closed = 0;  ///< Windows sent WM_CLOSE.
          } context {&pids};

          EnumWindows(
            [](HWND hwnd, LPARAM param) -> BOOL {
              auto &ctx = *reinterpret_cast<context_t *>(param);
              DWORD pid = 0;
              GetWindowThreadProcessId(hwnd, &pid);
              if (ctx.pids->contains(pid) && IsWindowVisible(hwnd) && !GetWindow(hwnd, GW_OWNER)) {
                PostMessageW(hwnd, WM_CLOSE, 0, 0);
                ++ctx.closed;
              }
              return TRUE;
            },
            reinterpret_cast<LPARAM>(&context)
          );
          BOOST_LOG(info) << "GameLink: sent WM_CLOSE to "sv << context.closed << " game window(s)"sv;
        });
      }

      bool running(const process_id_t &process) override {
        HANDLE handle = open_same(process, SYNCHRONIZE);
        if (!handle) {
          return false;
        }
        const bool alive = WaitForSingleObject(handle, 0) == WAIT_TIMEOUT;
        CloseHandle(handle);
        return alive;
      }

      void terminate(const process_id_t &process) override {
        HANDLE handle = open_same(process, PROCESS_TERMINATE);
        if (!handle) {
          return;
        }
        if (!TerminateProcess(handle, 1)) {
          BOOST_LOG(warning) << "GameLink: cannot kill process "sv << process.pid << ": "sv << GetLastError();
        }
        CloseHandle(handle);
      }

      bool show_big_picture() override {
        bool ok = false;
        desktop::run([&ok]() {
          ok = desktop::show_big_picture();
        });
        return ok;
      }

      bool close_foreground_window() override {
        bool ok = false;
        desktop::run([&ok]() {
          ok = desktop::close_foreground_window();
        });
        return ok;
      }

      std::filesystem::path steam_root() override {
        return std::filesystem::path {desktop::steam_path()};
      }

      bool steam_running() override {
        const auto pid = desktop::steam_pid();
        if (pid == 0) {
          return false;
        }
        HANDLE handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid);
        if (!handle) {
          return false;
        }
        std::array<wchar_t, MAX_PATH> path {};
        auto size = (DWORD) path.size();
        // Steam leaves its last PID in the registry; a reused PID is not Steam.
        const bool steam = WaitForSingleObject(handle, 0) == WAIT_TIMEOUT && QueryFullProcessImageNameW(handle, 0, path.data(), &size) &&
                           file_name_is_steam_exe({path.data(), size});
        CloseHandle(handle);
        return steam;
      }

      bool big_picture_in_front() override {
        bool front = false;
        desktop::run([&front]() {
          front = desktop::big_picture_in_front();
        });
        return front;
      }

      bool launch_steam_app(std::uint32_t app_id) override {
        // Stop the Steam focus started with the stream, so it does not pull Big Picture over the starting game.
        shell::game_launching();
        platf::open_url(steam::launch_url(app_id));
        return true;
      }

      bool open_steam_page(std::uint32_t app_id) override {
        // Stop a Big Picture restart still running from the stream's start; it would close the page again.
        shell::game_launching();
        // Answer at once (clients wait 5 s) and open the page once Big Picture is in front, so the page opens in it
        // on the streamed display, also over a running game. Starting a new thread stops and joins the previous one.
        page_ = std::jthread {[app_id](const std::stop_token &stop) {
          show_page(stop, app_id);
        }};
        return true;
      }

    private:
      /**
       * @brief Bring Big Picture to the front, waiting up to page_wait for it, then ask Steam for an app's page.
       *
       * @param stop Set when a newer request or the host's shutdown replaces this one.
       * @param app_id App ID.
       */
      static void show_page(const std::stop_token &stop, std::uint32_t app_id) {
        bool front = false;
        const auto deadline = std::chrono::steady_clock::now() + page_wait;
        for (int attempt = 0; !stop.stop_requested() && std::chrono::steady_clock::now() < deadline; ++attempt) {
          desktop::run([&front]() {
            front = desktop::big_picture_in_front();
          });
          if (front) {
            break;
          }
          // Brings an open Big Picture forward at once; asking a starting one to open again every second is harmless.
          if (attempt % 4 == 0) {
            desktop::run([]() {
              desktop::show_big_picture();
            });
          }
          std::this_thread::sleep_for(page_poll);
        }
        if (stop.stop_requested()) {
          return;
        }
        if (!front) {
          BOOST_LOG(warning) << "GameLink: Big Picture is not in front; asking Steam for the page of "sv << app_id << " anyway"sv;
        }
        platf::open_url(steam::details_url(app_id));
      }

      std::jthread page_;  ///< Opens the requested Steam page; joined when replaced or on destruction.
    };
  }  // namespace

  std::unique_ptr<backend_t> make_platform_backend() {
    return std::make_unique<windows_backend_t>();
  }
}  // namespace gamelink::actions
