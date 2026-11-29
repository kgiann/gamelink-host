/**
 * @file src/gamelink/stream_shell.cpp
 * @brief Definitions for the GameLink stream shell: cursor, taskbar, Steam focus and sleep handling around streams.
 */
// standard includes
#include <algorithm>
#include <cctype>
#include <charconv>
#include <fstream>
#include <iterator>
#include <system_error>
#include <vector>

// local includes
#include "src/gamelink/actions.h"
#include "src/gamelink/stream_shell.h"
#include "src/gamelink/virtual_display.h"
#include "src/globals.h"
#include "src/logging.h"

using namespace std::literals;

namespace gamelink::shell {
  config_t config = defaults;

  namespace {
    /**
     * @brief Longest accepted sleep grace period.
     */
    constexpr int max_sleep_delay_seconds = 3600;

    /**
     * @brief Remove and return a configuration entry.
     *
     * @param vars Parsed configuration entries.
     * @param name Key to take.
     * @return The value, or an empty string if the key is missing.
     */
    std::string take(::config::config_map_t &vars, std::string_view name) {
      auto it = vars.find(name);
      if (it == vars.end()) {
        return {};
      }
      auto value = std::move(it->second);
      vars.erase(it);
      return value;
    }

    std::mutex global_mutex;  ///< Guards global_controller.
    std::shared_ptr<controller_t> global_controller;  ///< Controller created by init().

    /**
     * @brief Get the process-wide controller.
     *
     * @return The controller, or null before init() or after its guard is destroyed.
     */
    std::shared_ptr<controller_t> current() {
      std::lock_guard lock {global_mutex};
      return global_controller;
    }

    /**
     * @brief Destroys the process-wide controller when Sunshine shuts down.
     */
    class deinit_t: public platf::deinit_t {
    public:
      /**
       * @brief Release the process-wide controller.
       */
      ~deinit_t() override {
        std::shared_ptr<controller_t> controller;
        {
          std::lock_guard lock {global_mutex};
          controller.swap(global_controller);
        }
      }
    };
  }  // namespace

  void take_bool(::config::config_map_t &vars, std::string_view name, bool &destination) {
    auto value = take(vars, name);
    if (value.empty()) {
      return;
    }
    std::ranges::transform(value, value.begin(), [](unsigned char ch) {
      return (char) std::tolower(ch);
    });
    destination = value == "true"sv || value == "yes"sv || value == "enable"sv || value == "enabled"sv || value == "on"sv || value == "1"sv;
  }

  void apply_config(::config::config_map_t &vars, config_t &destination) {
    take_bool(vars, "gamelink_hide_cursor"sv, destination.hide_cursor);
    take_bool(vars, "gamelink_hide_taskbar"sv, destination.hide_taskbar);
    take_bool(vars, "gamelink_focus_steam"sv, destination.focus_steam);
    take_bool(vars, "gamelink_keep_focus"sv, destination.keep_focus);
    take_bool(vars, "gamelink_sleep_on_disconnect"sv, destination.sleep_on_disconnect);

    auto delay = take(vars, "gamelink_sleep_delay"sv);
    if (!delay.empty()) {
      int seconds = 0;
      auto [end, ec] = std::from_chars(delay.data(), delay.data() + delay.size(), seconds);
      if (ec != std::errc {} || end != delay.data() + delay.size() || seconds < 0 || seconds > max_sleep_delay_seconds) {
        BOOST_LOG(warning) << "gamelink_sleep_delay must be a whole number of seconds from 0 to "sv << max_sleep_delay_seconds << ": "sv << delay;
      } else {
        destination.sleep_delay = std::chrono::seconds {seconds};
      }
    }
  }

  std::string features(const config_t &options, bool platform_supported) {
    std::vector<std::string_view> names;
    if (options.hide_cursor) {
      names.emplace_back("cursor"sv);
    }
    if (platform_supported) {
      if (options.hide_taskbar) {
        names.emplace_back("taskbar"sv);
      }
      if (options.focus_steam) {
        names.emplace_back("steam_focus"sv);
      }
      if (options.keep_focus) {
        names.emplace_back("keep_focus"sv);
      }
      if (options.sleep_on_disconnect) {
        names.emplace_back("sleep"sv);
      }
    }

    std::string result;
    for (const auto &name : names) {
      if (!result.empty()) {
        result += ',';
      }
      result += name;
    }
    return result;
  }

  std::string features() {
    auto result = features(config, platform_supported());
    if (vdisplay::config.enabled && platform_supported()) {
      result += result.empty() ? "virtual_display"sv : ",virtual_display"sv;
    }
    if (actions::config.enabled && platform_supported()) {
      result += result.empty() ? "actions,steam"sv : ",actions,steam"sv;
    }
    return result;
  }

  bool null_backend_t::hide_taskbar() {
    return false;
  }

  void null_backend_t::show_taskbar() {
    // Nothing to show on platforms without a taskbar implementation.
  }

  bool null_backend_t::hide_system_cursor() {
    return false;
  }

  void null_backend_t::show_system_cursor(bool) {
    // No system cursors to restore on platforms without a cursor implementation.
  }

  void null_backend_t::focus_steam(bool) {
    // Nothing to focus on platforms without a Steam focus implementation.
  }

  void null_backend_t::stop_focus() {
    // No focus attempt runs on platforms without a Steam focus implementation.
  }

  void null_backend_t::start_focus_watchdog() {
    // No foreground window to watch on platforms without a focus implementation.
  }

  void null_backend_t::stop_focus_watchdog() {
    // No focus watchdog runs on platforms without a focus implementation.
  }

  bool null_backend_t::sleep() {
    return false;
  }

#ifndef _WIN32
  std::unique_ptr<backend_t> make_platform_backend() {
    return std::make_unique<null_backend_t>();
  }

  bool platform_supported() {
    return false;
  }
#endif

  controller_t::controller_t(std::unique_ptr<backend_t> backend, std::filesystem::path state_file):
      backend_ {std::move(backend)},
      state_file_ {std::move(state_file)} {
  }

  controller_t::~controller_t() {
    cancel_sleep();

    std::lock_guard lock {state_mutex_};
    backend_->stop_focus();
    stop_watchdog();
    restore_cursor();
    if (taskbar_hidden_) {
      restore_taskbar();
    }
  }

  void controller_t::startup(const config_t &options) {
    std::lock_guard lock {state_mutex_};
    std::error_code ec;
    std::string state;
    if (std::filesystem::exists(state_file_, ec)) {
      std::ifstream file {state_file_};
      state.assign(std::istreambuf_iterator<char> {file}, std::istreambuf_iterator<char> {});
    }
    // Files written before the cursor was tracked contain only "taskbar_hidden".
    const bool taskbar_left_hidden = state.find("taskbar"sv) != std::string::npos;
    const bool cursor_left_hidden = state.find("system_cursor"sv) != std::string::npos;

    if (options.hide_taskbar || taskbar_left_hidden) {
      BOOST_LOG(info) << "GameLink: restoring the taskbar at startup"sv;
      backend_->show_taskbar();
    }
    if (cursor_left_hidden) {
      BOOST_LOG(info) << "GameLink: restoring the system cursors at startup"sv;
      backend_->show_system_cursor(true);
    }
    std::filesystem::remove(state_file_, ec);
  }

  void controller_t::stream_started(const config_t &options) {
    cancel_sleep();

    std::lock_guard lock {state_mutex_};

    if (options.hide_cursor && !cursor_hidden_) {
      saved_cursor_ = display_cursor;
      display_cursor = false;
      cursor_hidden_ = true;
      BOOST_LOG(info) << "GameLink: cursor hidden from the stream"sv;

      // Write the state first so a crash while hiding still restores the cursors on the next start.
      system_cursor_hidden_ = true;
      write_state();
      if (backend_->hide_system_cursor()) {
        BOOST_LOG(info) << "GameLink: system cursors blanked"sv;
      } else {
        system_cursor_hidden_ = false;
        write_state();
      }
    }

    if (options.hide_taskbar && !taskbar_hidden_) {
      taskbar_hidden_ = true;
      write_state();
      if (backend_->hide_taskbar()) {
        BOOST_LOG(info) << "GameLink: taskbar hidden"sv;
      } else {
        taskbar_hidden_ = false;
        write_state();
      }
    }

    if (options.focus_steam) {
      const bool direct_launch = direct_launch_ && std::chrono::steady_clock::now() - *direct_launch_ < direct_launch_max_age;
      if (direct_launch) {
        BOOST_LOG(info) << "GameLink: the client launches a game directly, not restarting Big Picture"sv;
      }
      backend_->focus_steam(!direct_launch);
    }
    direct_launch_.reset();

    if (options.keep_focus && !watchdog_running_) {
      backend_->start_focus_watchdog();
      watchdog_running_ = true;
    }
  }

  void controller_t::client_connecting(bool direct_launch) {
    cancel_sleep();
    std::lock_guard lock {state_mutex_};
    if (direct_launch) {
      direct_launch_ = std::chrono::steady_clock::now();
    } else {
      direct_launch_.reset();
    }
  }

  bool controller_t::direct_launch_pending() {
    std::lock_guard lock {state_mutex_};
    return direct_launch_ && std::chrono::steady_clock::now() - *direct_launch_ < direct_launch_max_age;
  }

  void controller_t::game_launching() {
    std::lock_guard lock {state_mutex_};
    backend_->stop_focus();
  }

  void controller_t::stream_stopped(const config_t &options) {
    {
      std::lock_guard lock {state_mutex_};
      backend_->stop_focus();
      stop_watchdog();
      restore_cursor();
      if (taskbar_hidden_) {
        restore_taskbar();
      }
    }

    if (options.sleep_on_disconnect) {
      BOOST_LOG(info) << "GameLink: sleeping in "sv << options.sleep_delay.count() << "s unless a client reconnects"sv;
      schedule_sleep(options.sleep_delay);
    }
  }

  bool controller_t::sleep_pending() {
    std::lock_guard lock {sleep_mutex_};
    return sleep_pending_;
  }

  void controller_t::request_sleep(std::chrono::milliseconds delay) {
    BOOST_LOG(info) << "GameLink: a client asked to sleep, sleeping in "sv << std::chrono::duration_cast<std::chrono::seconds>(delay).count() << "s unless a client reconnects"sv;
    schedule_sleep(delay);
  }

  bool controller_t::cancel_pending_sleep() {
    return cancel_sleep();
  }

  std::optional<std::chrono::seconds> controller_t::sleep_remaining() {
    std::lock_guard lock {sleep_mutex_};
    if (!sleep_pending_) {
      return std::nullopt;
    }
    const auto left = sleep_deadline_ - std::chrono::steady_clock::now();
    if (left <= std::chrono::steady_clock::duration::zero()) {
      return 0s;
    }
    return std::chrono::ceil<std::chrono::seconds>(left);
  }

  bool controller_t::taskbar_hidden() {
    std::lock_guard lock {state_mutex_};
    return taskbar_hidden_;
  }

  bool controller_t::system_cursor_hidden() {
    std::lock_guard lock {state_mutex_};
    return system_cursor_hidden_;
  }

  void controller_t::set_pointer_visible(bool visible) {
    std::lock_guard lock {state_mutex_};
    if (!cursor_hidden_ || visible == pointer_shown_) {
      return;
    }
    pointer_shown_ = visible;
    display_cursor = visible;
    if (visible) {
      if (system_cursor_hidden_) {
        backend_->show_system_cursor(false);
        system_cursor_hidden_ = false;
        write_state();
      }
      return;
    }
    // Write the state first so a crash while hiding still restores the cursors on the next start.
    system_cursor_hidden_ = true;
    write_state();
    if (!backend_->hide_system_cursor()) {
      system_cursor_hidden_ = false;
      write_state();
    }
  }

  bool controller_t::pointer_shown() {
    std::lock_guard lock {state_mutex_};
    return pointer_shown_;
  }

  void controller_t::restore_taskbar() {
    backend_->show_taskbar();
    taskbar_hidden_ = false;
    write_state();
  }

  void controller_t::restore_cursor() {
    pointer_shown_ = false;
    if (cursor_hidden_) {
      display_cursor = saved_cursor_;
      cursor_hidden_ = false;
    }
    if (system_cursor_hidden_) {
      backend_->show_system_cursor(false);
      system_cursor_hidden_ = false;
      write_state();
    }
  }

  void controller_t::stop_watchdog() {
    if (watchdog_running_) {
      backend_->stop_focus_watchdog();
      watchdog_running_ = false;
    }
  }

  bool controller_t::focus_watchdog_running() {
    std::lock_guard lock {state_mutex_};
    return watchdog_running_;
  }

  void controller_t::write_state() {
    std::error_code ec;
    if (!taskbar_hidden_ && !system_cursor_hidden_) {
      std::filesystem::remove(state_file_, ec);
      return;
    }
    std::ofstream file {state_file_, std::ios::trunc};
    if (taskbar_hidden_) {
      file << "taskbar\n";
    }
    if (system_cursor_hidden_) {
      file << "system_cursor\n";
    }
  }

  void controller_t::schedule_sleep(std::chrono::milliseconds delay) {
    cancel_sleep();

    std::lock_guard lock {sleep_mutex_};
    sleep_pending_ = true;
    sleep_deadline_ = std::chrono::steady_clock::now() + delay;
    sleep_thread_ = std::thread {[this, delay]() {
      std::unique_lock lock {sleep_mutex_};
      if (sleep_cv_.wait_for(lock, delay, [this]() {
            return !sleep_pending_;
          })) {
        return;
      }
      sleep_pending_ = false;
      lock.unlock();

      BOOST_LOG(info) << "GameLink: no client reconnected, putting the host to sleep"sv;
      if (!backend_->sleep()) {
        BOOST_LOG(warning) << "GameLink: the sleep request failed"sv;
      }
    }};
  }

  bool controller_t::cancel_sleep() {
    bool was_pending;
    {
      std::lock_guard lock {sleep_mutex_};
      was_pending = sleep_pending_;
      sleep_pending_ = false;
    }
    sleep_cv_.notify_all();
    if (sleep_thread_.joinable()) {
      sleep_thread_.join();
    }
    if (was_pending) {
      BOOST_LOG(info) << "GameLink: sleep cancelled"sv;
    }
    return was_pending;
  }

  std::unique_ptr<platf::deinit_t> init(const std::filesystem::path &state_file) {
    auto controller = std::make_shared<controller_t>(make_platform_backend(), state_file);
    controller->startup(config);
    {
      std::lock_guard lock {global_mutex};
      global_controller = std::move(controller);
    }
    return std::make_unique<deinit_t>();
  }

  void stream_started() {
    if (auto controller = current()) {
      controller->stream_started(config);
    }
  }

  void stream_stopped() {
    if (auto controller = current()) {
      controller->stream_stopped(config);
    }
  }

  void client_connecting(bool direct_launch) {
    if (auto controller = current()) {
      controller->client_connecting(direct_launch);
    }
  }

  void game_launching() {
    if (auto controller = current()) {
      controller->game_launching();
    }
  }

  void set_pointer_visible(bool visible) {
    if (auto controller = current()) {
      controller->set_pointer_visible(visible);
    }
  }

  bool request_sleep(std::chrono::milliseconds delay) {
    auto controller = current();
    if (!controller) {
      return false;
    }
    controller->request_sleep(delay);
    return true;
  }

  bool cancel_sleep() {
    auto controller = current();
    return controller && controller->cancel_pending_sleep();
  }

  std::optional<std::chrono::seconds> sleep_remaining() {
    auto controller = current();
    return controller ? controller->sleep_remaining() : std::nullopt;
  }
}  // namespace gamelink::shell
