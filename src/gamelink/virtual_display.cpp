/**
 * @file src/gamelink/virtual_display.cpp
 * @brief Definitions for the GameLink virtual display: a display created at the client's mode while streaming.
 */
// standard includes
#include <algorithm>
#include <atomic>
#include <fstream>
#include <sstream>
#include <system_error>

// local includes
#include "src/gamelink/stream_shell.h"
#include "src/gamelink/virtual_display.h"
#include "src/logging.h"
#include "src/rtsp.h"

using namespace std::literals;

namespace gamelink::vdisplay {
  config_t config = defaults;

  namespace {
    std::mutex global_mutex;  ///< Guards global_controller.
    std::shared_ptr<controller_t> global_controller;  ///< Controller created by init().

    std::atomic<int> preparing {0};  ///< Number of live prepare() guards.

    std::mutex output_mutex;  ///< Guards saved_output_name and writes to `config::video.output_name`.
    std::optional<std::string> saved_output_name;  ///< Configured `output_name` while it points at the virtual display.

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
     * @brief Put the configured `output_name` back if it was replaced by the virtual display's device ID.
     */
    void restore_output_name() {
      std::lock_guard lock {output_mutex};
      if (saved_output_name) {
        ::config::video.output_name = std::move(*saved_output_name);
        saved_output_name.reset();
      }
    }

    /**
     * @brief Point `output_name` at the virtual display, remembering the configured value.
     *
     * @param device_id Device ID of the virtual display.
     */
    void use_output_name(const std::string &device_id) {
      std::lock_guard lock {output_mutex};
      if (!saved_output_name) {
        saved_output_name = ::config::video.output_name;
      }
      ::config::video.output_name = device_id;
    }

    /**
     * @brief Time to wait for a scheduled revert before removing the display anyway.
     *
     * @return `dd_config_revert_delay` plus removal_grace.
     */
    std::chrono::milliseconds removal_deadline() {
      return ::config::video.dd.config_revert_delay + removal_grace;
    }

    /**
     * @brief Marks a session's display layout as being applied, so revert requests leave the display alone.
     */
    class prepare_guard_t: public platf::deinit_t {
    public:
      /**
       * @brief Start ignoring revert requests.
       */
      prepare_guard_t() {
        ++preparing;
      }

      /**
       * @brief Stop ignoring revert requests.
       */
      ~prepare_guard_t() override {
        --preparing;
      }
    };

    /**
     * @brief Destroys the process-wide controller when the host shuts down.
     */
    class deinit_t: public platf::deinit_t {
    public:
      /**
       * @brief Release the process-wide controller, which removes the display, and restore `output_name`.
       */
      ~deinit_t() override {
        std::shared_ptr<controller_t> controller;
        {
          std::lock_guard lock {global_mutex};
          controller.swap(global_controller);
        }
        controller.reset();
        restore_output_name();
      }
    };
  }  // namespace

  void apply_config(::config::config_map_t &vars, config_t &destination) {
    shell::take_bool(vars, "gamelink_virtual_display"sv, destination.enabled);
  }

  mode_t select_mode(int width, int height, int fps) {
    if (width <= 0 || height <= 0) {
      return fallback_mode;
    }

    mode_t mode;
    mode.width = std::clamp(static_cast<std::uint32_t>(width), min_width, max_width);
    mode.height = std::clamp(static_cast<std::uint32_t>(height), min_height, max_height);
    if (fps <= 0) {
      mode.refresh_millihz = default_refresh_millihz;
    } else if (fps <= 1000) {
      mode.refresh_millihz = static_cast<std::uint32_t>(fps) * 1000;
    } else {
      mode.refresh_millihz = static_cast<std::uint32_t>(fps);
    }
    return mode;
  }

  std::string to_string(const mode_t &mode) {
    std::ostringstream out;
    out << mode.width << 'x' << mode.height << '@' << mode.refresh_millihz / 1000;
    if (const auto fraction = mode.refresh_millihz % 1000; fraction != 0) {
      out << '.' << (fraction < 100 ? "0"sv : ""sv) << (fraction < 10 ? "0"sv : ""sv) << fraction;
    }
    return out.str();
  }

  std::optional<std::string> null_backend_t::create(const mode_t &) {
    return std::nullopt;
  }

  bool null_backend_t::remove() {
    return true;
  }

#ifndef _WIN32
  std::unique_ptr<backend_t> make_platform_backend() {
    return std::make_unique<null_backend_t>();
  }
#endif

  controller_t::controller_t(std::unique_ptr<backend_t> backend, std::filesystem::path state_file):
      backend_ {std::move(backend)},
      state_file_ {std::move(state_file)} {
  }

  controller_t::~controller_t() {
    cancel_removal();
    std::lock_guard lock {mutex_};
    if (active_) {
      remove_locked();
    }
  }

  void controller_t::startup(std::chrono::milliseconds deadline) {
    std::error_code ec;
    if (!std::filesystem::exists(state_file_, ec)) {
      return;
    }
    BOOST_LOG(info) << "GameLink: a virtual display may be left from the previous run; removing it after the display layout is restored"sv;
    {
      std::lock_guard lock {mutex_};
      active_ = true;
      armed_ = true;
    }
    schedule_removal(deadline);
  }

  std::optional<std::string> controller_t::prepare(const config_t &options, const mode_t &mode) {
    if (!options.enabled) {
      return std::nullopt;
    }
    cancel_removal();

    std::lock_guard lock {mutex_};
    armed_ = false;
    if (active_ && mode_ == mode && !device_id_.empty()) {
      BOOST_LOG(info) << "GameLink: keeping the virtual display at "sv << to_string(mode);
      return device_id_;
    }
    if (active_) {
      remove_locked();
    }

    {
      std::ofstream file {state_file_, std::ios::trunc};
      file << "virtual_display\n";
    }
    active_ = true;

    auto device_id = backend_->create(mode);
    if (!device_id || device_id->empty()) {
      BOOST_LOG(error) << "GameLink: could not create the virtual display at "sv << to_string(mode) << "; streaming the configured display instead"sv;
      remove_locked();
      return std::nullopt;
    }

    mode_ = mode;
    device_id_ = *device_id;
    BOOST_LOG(info) << "GameLink: virtual display "sv << device_id_ << " created at "sv << to_string(mode);
    return device_id_;
  }

  void controller_t::revert_requested(std::chrono::milliseconds deadline) {
    {
      std::lock_guard lock {mutex_};
      if (!active_) {
        return;
      }
      armed_ = true;
    }
    schedule_removal(deadline);
  }

  bool controller_t::reverted() {
    {
      std::lock_guard lock {mutex_};
      if (!active_ || !armed_) {
        return false;
      }
      remove_locked();
    }
    cancel_removal();
    return true;
  }

  bool controller_t::active() {
    std::lock_guard lock {mutex_};
    return active_;
  }

  std::optional<mode_t> controller_t::mode() {
    std::lock_guard lock {mutex_};
    return mode_;
  }

  bool controller_t::removal_pending() {
    std::lock_guard lock {removal_mutex_};
    return removal_pending_;
  }

  bool controller_t::remove_locked() {
    const bool removed = backend_->remove();
    if (removed) {
      BOOST_LOG(info) << "GameLink: virtual display removed"sv;
    } else {
      BOOST_LOG(warning) << "GameLink: could not remove the virtual display; the driver removes it once the host stops pinging it"sv;
    }
    active_ = false;
    armed_ = false;
    mode_.reset();
    device_id_.clear();
    std::error_code ec;
    std::filesystem::remove(state_file_, ec);
    restore_output_name();
    return removed;
  }

  void controller_t::schedule_removal(std::chrono::milliseconds deadline) {
    cancel_removal();

    std::lock_guard lock {removal_mutex_};
    removal_pending_ = true;
    removal_thread_ = std::thread {[this, deadline]() {
      std::unique_lock lock {removal_mutex_};
      if (removal_cv_.wait_for(lock, deadline, [this]() {
            return !removal_pending_;
          })) {
        return;
      }
      removal_pending_ = false;
      lock.unlock();

      std::lock_guard state_lock {mutex_};
      if (active_ && armed_) {
        BOOST_LOG(warning) << "GameLink: the display layout was not restored in time; removing the virtual display anyway"sv;
        remove_locked();
      }
    }};
  }

  void controller_t::cancel_removal() {
    {
      std::lock_guard lock {removal_mutex_};
      removal_pending_ = false;
    }
    removal_cv_.notify_all();
    if (removal_thread_.joinable() && removal_thread_.get_id() != std::this_thread::get_id()) {
      removal_thread_.join();
    }
  }

  std::unique_ptr<platf::deinit_t> init(const std::filesystem::path &state_file, std::unique_ptr<backend_t> backend) {
    auto controller = std::make_shared<controller_t>(std::move(backend), state_file);
    controller->startup(removal_deadline());
    {
      std::lock_guard lock {global_mutex};
      global_controller = std::move(controller);
    }
    return std::make_unique<deinit_t>();
  }

  std::unique_ptr<platf::deinit_t> init(const std::filesystem::path &state_file) {
    return init(state_file, make_platform_backend());
  }

  std::unique_ptr<platf::deinit_t> prepare(const rtsp_stream::launch_session_t &session) {
    auto guard = std::make_unique<prepare_guard_t>();
    if (!config.enabled) {
      return guard;
    }
    auto controller = current();
    if (!controller) {
      return guard;
    }

    if (auto device_id = controller->prepare(config, select_mode(session.width, session.height, session.fps))) {
      use_output_name(*device_id);
    } else {
      restore_output_name();
    }
    return guard;
  }

  void revert_requested() {
    if (preparing > 0) {
      return;
    }
    if (auto controller = current()) {
      controller->revert_requested(removal_deadline());
    }
  }

  void reverted() {
    if (auto controller = current()) {
      controller->reverted();
    }
  }
}  // namespace gamelink::vdisplay
