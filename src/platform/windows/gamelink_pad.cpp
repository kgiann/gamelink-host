/**
 * @file src/platform/windows/gamelink_pad.cpp
 * @brief GameLink pad gamepad backend: controllers that Steam sees as Bluetooth pads.
 */
// local includes
#include "gamelink_pad.h"

// standard includes
#include <algorithm>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <vector>

// local includes
#include "src/logging.h"
#include "src/platform/windows/gamelink_pad_device.h"
#include "src/platform/windows/gamelink_shell.h"

using namespace std::literals;

namespace gamelink::pad {
  namespace {
    constexpr std::uint16_t motion_report_rate = 100;  ///< Motion samples per second requested from the client.

    /**
     * @brief Slot operations on the real device nodes and HID handles.
     */
    class device_slot_ops_t: public slot_ops_t {
    public:
      bool node_exists(unsigned slot) override {
        return win::query_node(slot) != win::node_state_e::missing;
      }

      bool node_enabled(unsigned slot) override {
        const auto state = win::query_node(slot);
        return state == win::node_state_e::enabled || state == win::node_state_e::failed;
      }

      bool set_enabled(unsigned slot, bool enabled) override {
        const DWORD result = win::set_node_enabled(slot, enabled);
        if (result != ERROR_SUCCESS) {
          // A node Windows will not switch fails the same way on every retry: warn once per error.
          auto &level = result == last_error_[slot] ? debug : warning;
          BOOST_LOG(level) << "GameLink pad: cannot "sv << (enabled ? "enable"sv : "disable"sv) << " slot "sv << slot << ": error "sv << result;
        }
        last_error_[slot] = result;
        return result == ERROR_SUCCESS;
      }

      bool open(unsigned slot) override {
        const auto path = win::hid_path(slot);
        if (!path) {
          return false;
        }
        const DWORD result = handles_[slot].open(*path);
        if (result != ERROR_SUCCESS) {
          BOOST_LOG(warning) << "GameLink pad: cannot open slot "sv << slot << ": error "sv << result;
        }
        return result == ERROR_SUCCESS;
      }

      void close(unsigned slot) override {
        handles_[slot].close();
      }

      bool send_state(unsigned slot, const host_state_t &state) override {
        return handles_[slot].send_state(state) == ERROR_SUCCESS;
      }

      bool unplug(unsigned slot) override {
        const DWORD result = win::unplug_node(slot);
        if (result != ERROR_SUCCESS && result != ERROR_NOT_FOUND) {
          BOOST_LOG(warning) << "GameLink pad: cannot unplug slot "sv << slot << ": error "sv << result;
        }
        return result == ERROR_SUCCESS;
      }

      std::optional<feedback_t> read_feedback(unsigned slot) override {
        return handles_[slot].read_feedback();
      }

      bool set_address(unsigned slot, const std::optional<address_t> &address) override {
        const DWORD result = win::set_node_address(slot, address);
        if (result != ERROR_SUCCESS) {
          BOOST_LOG(warning) << "GameLink pad: cannot set the address of slot "sv << slot << ": error "sv << result;
        }
        return result == ERROR_SUCCESS;
      }

      void set_steam_name(kind_e kind, const address_t &address, const std::string &name) override {
        const auto id = steam_controller_id(kind, address);
        if (id.empty()) {
          return;
        }
        const auto folder = steam_controller_config_folder();
        if (folder.empty()) {
          BOOST_LOG(info) << "GameLink pad: no Steam controller settings folder; Steam's name for "sv << id << " stays as it is"sv;
          return;
        }
        const auto file = folder / ("preferences_" + id + ".vdf");
        std::string text;
        std::error_code ec;
        if (std::filesystem::exists(file, ec)) {
          std::ifstream in {file, std::ios::binary};
          std::ostringstream buffer;
          buffer << in.rdbuf();
          if (!in) {
            BOOST_LOG(warning) << "GameLink pad: cannot read "sv << file.string();
            return;
          }
          text = buffer.str();
        }
        const auto edit = set_steam_controller_name(text, name);
        if (edit.result == name_edit_t::result_e::invalid) {
          BOOST_LOG(warning) << "GameLink pad: "sv << file.string() << " is not a controller preferences file; not naming "sv << id;
          return;
        }
        if (edit.result == name_edit_t::result_e::unchanged) {
          return;
        }
        // Write a new file, then replace the old one, so Steam never reads half a file.
        auto temporary = file;
        temporary += ".gamelink";
        {
          std::ofstream out {temporary, std::ios::binary | std::ios::trunc};
          out << edit.text;
          if (!out) {
            BOOST_LOG(warning) << "GameLink pad: cannot write "sv << temporary.string();
            return;
          }
        }
        std::filesystem::rename(temporary, file, ec);
        if (ec) {
          BOOST_LOG(warning) << "GameLink pad: cannot replace "sv << file.string() << ": "sv << ec.message();
          std::filesystem::remove(temporary, ec);
          return;
        }
        BOOST_LOG(info) << "GameLink pad: Steam's name for "sv << id << " is now \""sv << name << '"';
      }

    private:
      /**
       * @brief The console user's Steam controller settings folder,
       *        `<Steam>\steamapps\common\Steam Controller Configs\<account>\config`.
       * @details The account is Steam's active user, else the only account folder there is.
       * @return The folder, or an empty path if there is none or several and no active user.
       */
      static std::filesystem::path steam_controller_config_folder() {
        const auto steam = shell::windows::desktop::steam_path();
        if (steam.empty()) {
          return {};
        }
        const auto configs = std::filesystem::path {steam} / "steamapps" / "common" / "Steam Controller Configs";
        std::error_code ec;
        if (const auto user = shell::windows::desktop::steam_active_user(); user != 0) {
          if (auto folder = configs / std::to_string(user) / "config"; std::filesystem::is_directory(folder, ec)) {
            return folder;
          }
        }
        std::vector<std::filesystem::path> accounts;
        for (const auto &entry : std::filesystem::directory_iterator {configs, ec}) {
          const auto name = entry.path().filename().wstring();
          if (!name.empty() && std::ranges::all_of(name, [](wchar_t c) {
                return std::iswdigit(c) != 0;
              }) &&
              std::filesystem::is_directory(entry.path() / "config", ec)) {
            accounts.push_back(entry.path() / "config");
          }
        }
        return accounts.size() == 1 ? accounts.front() : std::filesystem::path {};
      }

      std::array<win::hid_handle_t, backend_t::slot_count> handles_;
      std::array<DWORD, backend_t::slot_count> last_error_ {};  ///< Last set_enabled() result per slot.
    };
  }  // namespace

  std::unique_ptr<slot_ops_t> make_device_slot_ops() {
    return std::make_unique<device_slot_ops_t>();
  }

  kind_e kind_for(std::string_view gamepad, const platf::gamepad_arrival_t &metadata) {
    if (gamepad == "switch"sv) {
      return kind_e::switch_pro;
    }
    if (gamepad == "ds4"sv || gamepad == "ds5"sv) {
      return kind_e::dualsense;
    }
    if (gamepad == "x360"sv || gamepad == "xone"sv || gamepad == "xseries"sv) {
      return kind_e::xbox;
    }
    switch (metadata.type) {
      case LI_CTYPE_NINTENDO:
        return kind_e::switch_pro;
      case LI_CTYPE_XBOX:
        return kind_e::xbox;
      default:
        // PlayStation pads, and pads the client could not identify: the DualSense carries everything Moonlight
        // can send (gyro, touchpad, battery).
        return kind_e::dualsense;
    }
  }

  backend_t::backend_t(std::unique_ptr<slot_ops_t> ops, bool start_worker):
      ops_ {std::move(ops)} {
    for (unsigned slot = 0; slot < slot_count; ++slot) {
      if (!ops_->node_exists(slot)) {
        continue;
      }
      available_ = true;
      // A pad left enabled by a crash would show up in Steam as a controller nobody holds. The worker turns it
      // off: a disable that an application vetoes takes about five seconds.
      slots_[slot].enabled = ops_->node_enabled(slot);
    }
    if (available_) {
      BOOST_LOG(info) << "GameLink pad: driver found, pads will be Bluetooth controllers"sv;
      for (unsigned kind = 0; kind < kind_count; ++kind) {
        if (!ops_->node_exists(first_node(static_cast<kind_e>(kind)))) {
          BOOST_LOG(warning) << "GameLink pad: no "sv << kind_name(static_cast<kind_e>(kind))
                             << " nodes; reinstall the GameLink pad driver to add them. Those pads use another kind."sv;
        }
      }
    } else {
      BOOST_LOG(warning) << "GameLink pad: driver not installed (no ROOT\\GAMELINKPAD nodes); falling back to the other gamepad drivers"sv;
    }
    if (start_worker && available_) {
      thread_ = std::thread {&backend_t::worker, this};
    }
  }

  backend_t::~backend_t() {
    {
      std::lock_guard lock {mutex_};
      stop_ = true;
    }
    wake_.notify_all();
    if (thread_.joinable()) {
      thread_.join();
    }
    for (unsigned slot = 0; slot < slot_count; ++slot) {
      if (slots_[slot].open) {
        ops_->close(slot);
      }
      if (slots_[slot].enabled) {
        ops_->unplug(slot);
        ops_->set_enabled(slot, false);
      }
    }
  }

  bool backend_t::available() const {
    return available_;
  }

  void backend_t::set_open_timeout(std::chrono::milliseconds timeout) {
    std::lock_guard lock {mutex_};
    open_timeout_ = timeout;
  }

  std::optional<unsigned> backend_t::free_slot_locked(kind_e wanted) {
    // The wanted kind first, then the others, so a controller stays a GameLink pad while any node is free.
    std::array<kind_e, kind_count> order {wanted, kind_e::dualsense, kind_e::switch_pro};
    if (wanted == kind_e::dualsense) {
      order = {kind_e::dualsense, kind_e::switch_pro, kind_e::xbox};
    } else if (wanted == kind_e::switch_pro) {
      order = {kind_e::switch_pro, kind_e::dualsense, kind_e::xbox};
    }
    for (const auto kind : order) {
      for (unsigned slot = first_node(kind); slot < first_node(kind) + slots_per_kind; ++slot) {
        // A stuck node (Windows neither starts nor stops it) would leave the controller without a pad.
        if (!slots_[slot].active && !slots_[slot].stuck && ops_->node_exists(slot)) {
          return slot;
        }
      }
    }
    return std::nullopt;
  }

  void backend_t::take_slot_locked(unsigned slot, int global_index, std::uint8_t client_index, platf::feedback_queue_t feedback_queue, const std::optional<identity_t> &identity) {
    auto &s = slots_[slot];
    const auto kind = kind_of_node(slot);
    std::vector<address_t> in_use;
    for (unsigned other = 0; other < slot_count; ++other) {
      if (other != slot && slots_[other].active) {
        in_use.push_back(slots_[other].address.address);
      }
    }
    s.address = choose_address(identity, slot, in_use);
    s.identity = identity;
    s.name = identity ? identity->name : std::string {};
    s.active = true;
    s.global_index = global_index;
    s.client_index = client_index;
    s.feedback_queue = std::move(feedback_queue);
    s.state = resting_state(kind);
    s.last_feedback = feedback_t {};
    s.timeout_logged = false;
    s.restart_logged = false;
    // A node still up from an earlier controller gets the full open timeout too.
    s.enabled_at = std::chrono::steady_clock::now();
    ++s.generation;
    if (s.feedback_queue && kind != kind_e::xbox) {
      s.feedback_queue->raise(platf::gamepad_feedback_msg_t::make_motion_event_state(s.client_index, LI_MOTION_TYPE_ACCEL, motion_report_rate));
      s.feedback_queue->raise(platf::gamepad_feedback_msg_t::make_motion_event_state(s.client_index, LI_MOTION_TYPE_GYRO, motion_report_rate));
    }
    if (identity) {
      BOOST_LOG(info) << "GameLink pad: slot "sv << slot << " is \""sv << s.name << "\" with address "sv << format_address(s.address.address) << " (from the "sv
                      << address_source_name(s.address.source) << ')';
      if (identity->address && s.address.source != address_source_e::client) {
        BOOST_LOG(warning) << "GameLink pad: another pad already has address "sv << format_address(*identity->address) << "; slot "sv << slot << " uses its "sv
                           << address_source_name(s.address.source) << " address"sv;
      }
    }
  }

  bool backend_t::move_stuck_locked(unsigned slot) {
    auto &s = slots_[slot];
    const auto target = free_slot_locked(kind_of_node(slot));
    s.stuck = true;
    if (!target) {
      return false;
    }
    BOOST_LOG(warning) << "GameLink pad: slot "sv << slot << " does not come up; moving gamepad "sv << s.global_index << " to slot "sv << *target;
    take_slot_locked(*target, s.global_index, s.client_index, std::move(s.feedback_queue), s.identity);
    s.active = false;
    s.global_index = -1;
    s.feedback_queue = {};
    s.restart = false;
    s.disable_retry_at = {};
    ++s.generation;
    return true;
  }

  int backend_t::alloc(const platf::gamepad_id_t &id, const platf::gamepad_arrival_t &metadata, platf::feedback_queue_t feedback_queue) {
    if (!available_) {
      return -1;
    }
    std::unique_lock lock {mutex_};
    for (unsigned slot = 0; slot < slot_count; ++slot) {
      if (slots_[slot].active && slots_[slot].global_index == id.globalIndex) {
        return 0;
      }
    }
    const kind_e wanted = kind_for(gamepad_profile_, metadata);
    const auto slot = free_slot_locked(wanted);
    if (!slot) {
      BOOST_LOG(warning) << "GameLink pad: all pad nodes are taken; gamepad "sv << id.globalIndex << " uses another driver"sv;
      return -1;
    }
    const auto kind = kind_of_node(*slot);
    BOOST_LOG(info) << "Gamepad "sv << id.globalIndex << " will be a GameLink pad (Bluetooth "sv << kind_name(kind) << ") in slot "sv << *slot << " (client type "sv
                    << static_cast<int>(metadata.type) << ", gamepad = "sv << gamepad_profile_ << ')';
    if (kind != wanted) {
      BOOST_LOG(warning) << "GameLink pad: no free "sv << kind_name(wanted) << " node for gamepad "sv << id.globalIndex;
    }
    take_slot_locked(*slot, id.globalIndex, id.clientRelativeIndex, std::move(feedback_queue), metadata.gamelink_identity);
    lock.unlock();
    wake_.notify_all();
    return 0;
  }

  int backend_t::rebind(const platf::gamepad_id_t &id, platf::feedback_queue_t feedback_queue) {
    std::lock_guard lock {mutex_};
    for (auto &s : slots_) {
      if (s.active && s.global_index == id.globalIndex) {
        s.client_index = id.clientRelativeIndex;
        s.feedback_queue = std::move(feedback_queue);
        s.last_feedback = feedback_t {};
        if (s.feedback_queue) {
          s.feedback_queue->raise(platf::gamepad_feedback_msg_t::make_motion_event_state(s.client_index, LI_MOTION_TYPE_ACCEL, motion_report_rate));
          s.feedback_queue->raise(platf::gamepad_feedback_msg_t::make_motion_event_state(s.client_index, LI_MOTION_TYPE_GYRO, motion_report_rate));
        }
        return 0;
      }
    }
    return -1;
  }

  std::optional<unsigned> backend_t::slot_of(int nr) const {
    std::lock_guard lock {mutex_};
    for (unsigned slot = 0; slot < slot_count; ++slot) {
      if (slots_[slot].active && slots_[slot].global_index == nr) {
        return slot;
      }
    }
    return std::nullopt;
  }

  bool backend_t::has(int nr) const {
    return slot_of(nr).has_value();
  }

  std::optional<host_state_t> backend_t::state_of(int nr) const {
    std::lock_guard lock {mutex_};
    for (const auto &s : slots_) {
      if (s.active && s.global_index == nr) {
        return s.state;
      }
    }
    return std::nullopt;
  }

  std::optional<address_t> backend_t::address_of(int nr) const {
    std::lock_guard lock {mutex_};
    for (const auto &s : slots_) {
      if (s.active && s.global_index == nr) {
        return s.address.address;
      }
    }
    return std::nullopt;
  }

  void backend_t::free(int nr) {
    {
      std::lock_guard lock {mutex_};
      for (unsigned slot = 0; slot < slot_count; ++slot) {
        auto &s = slots_[slot];
        if (!s.active || s.global_index != nr) {
          continue;
        }
        s.active = false;
        s.global_index = -1;
        s.feedback_queue = {};
        ++s.generation;
        if (s.open) {
          // Neutral state first, so nothing stays held while Windows tears the pad down.
          ops_->send_state(slot, resting_state(kind_of_node(slot)));
          ops_->close(slot);
          s.open = false;
        }
        BOOST_LOG(info) << "GameLink pad: slot "sv << slot << " released"sv;
      }
    }
    wake_.notify_all();
  }

  void backend_t::send_locked(unsigned slot) {
    auto &s = slots_[slot];
    if (s.open && !ops_->send_state(slot, s.state)) {
      BOOST_LOG(warning) << "GameLink pad: lost slot "sv << slot << ", reopening"sv;
      ops_->close(slot);
      s.open = false;
      s.enabled_at = std::chrono::steady_clock::now();
    }
  }

  void backend_t::set_swap_face_buttons(bool enabled) {
    swap_face_buttons_ = enabled;
  }

  void backend_t::set_gamepad_profile(std::string gamepad) {
    std::lock_guard lock {mutex_};
    gamepad_profile_ = gamepad.empty() ? "auto"s : std::move(gamepad);
  }

  void backend_t::update(int nr, const platf::gamepad_state_t &state) {
    std::lock_guard lock {mutex_};
    for (unsigned slot = 0; slot < slot_count; ++slot) {
      auto &s = slots_[slot];
      if (!s.active || s.global_index != nr) {
        continue;
      }
      // Only Nintendo prints A and B the other way round from the button positions.
      const bool swap = swap_face_buttons_ && kind_of_node(slot) == kind_e::switch_pro;
      s.state.buttons = swap ? swap_face_buttons(state.buttonFlags) : state.buttonFlags;
      s.state.left_trigger = state.lt;
      s.state.right_trigger = state.rt;
      s.state.left_x = state.lsX;
      s.state.left_y = state.lsY;
      s.state.right_x = state.rsX;
      s.state.right_y = state.rsY;
      send_locked(slot);
    }
  }

  void backend_t::motion(const platf::gamepad_motion_t &motion) {
    std::lock_guard lock {mutex_};
    for (unsigned slot = 0; slot < slot_count; ++slot) {
      auto &s = slots_[slot];
      if (!s.active || s.global_index != motion.id.globalIndex) {
        continue;
      }
      const auto counts = motion_to_device(kind_of_node(slot), motion.motionType, motion.x, motion.y, motion.z);
      if (!counts) {
        continue;
      }
      (motion.motionType == LI_MOTION_TYPE_ACCEL ? s.state.accel : s.state.gyro) = *counts;
      send_locked(slot);
    }
  }

  void backend_t::battery(const platf::gamepad_battery_t &battery) {
    std::lock_guard lock {mutex_};
    for (unsigned slot = 0; slot < slot_count; ++slot) {
      auto &s = slots_[slot];
      if (!s.active || s.global_index != battery.id.globalIndex) {
        continue;
      }
      if (battery.percentage != LI_BATTERY_PERCENTAGE_UNKNOWN) {
        s.state.battery_percent = battery.percentage > 100 ? 100 : battery.percentage;
      }
      if (battery.state != LI_BATTERY_STATE_UNKNOWN) {
        s.state.battery_state = battery.state;
      }
      send_locked(slot);
    }
  }

  void backend_t::poll_once() {
    enum class action_e {
      none,
      enable,
      open,
      disable
    };

    struct work_t {
      action_e action = action_e::none;
      std::uint32_t generation = 0;
      bool restart = false;
      address_choice_t address;
      std::string name;
      bool log_restart = false;
    };

    std::array<work_t, slot_count> work {};
    {
      std::lock_guard lock {mutex_};
      const auto now = std::chrono::steady_clock::now();
      for (unsigned slot = 0; slot < slot_count; ++slot) {
        auto &s = slots_[slot];
        work[slot].generation = s.generation;
        if (s.active && !s.open && s.enabled && !s.restart && now - s.enabled_at > open_timeout_) {
          // Restarted once and still nothing: Windows is not starting this node. Give the controller another one.
          if (s.restart_logged && move_stuck_locked(slot)) {
            continue;
          }
          if (!s.timeout_logged) {
            BOOST_LOG(error) << "GameLink pad: slot "sv << slot << " did not appear within "sv << open_timeout_.count() << " ms; restarting it"sv;
            s.timeout_logged = true;
          }
          s.restart = true;
        }
        if (s.active && s.enabled && !s.open && !s.restart && s.node_address != s.address.address) {
          // The node is still up with another pad's address (or one left from before the host started): the driver
          // reads the address only when the node starts, so start it again.
          s.restart = true;
        }
        if (s.active && (!s.enabled || s.restart)) {
          work[slot].action = action_e::enable;
          work[slot].restart = s.enabled && s.restart;
          work[slot].log_restart = work[slot].restart && !s.restart_logged;
          s.restart_logged = s.restart_logged || work[slot].restart;
          work[slot].address = s.address;
          work[slot].name = s.name;
        } else if (s.active && !s.open) {
          work[slot].action = action_e::open;
        } else if (!s.active && s.enabled && !s.restart && now >= s.disable_retry_at) {
          work[slot].action = action_e::disable;
        }
      }
    }

    // Device node changes and HID enumeration can take a while: do them without the lock.
    std::array<bool, slot_count> done {};
    std::array<bool, slot_count> unplugged {};
    for (unsigned slot = 0; slot < slot_count; ++slot) {
      switch (work[slot].action) {
        case action_e::enable:
          if (work[slot].restart) {
            // Enabling a node that is already up does nothing, and Windows keeps an unplugged pad's node up with
            // its pad gone. Turn it off first (unplugged first, in case its pad is still there and held open); the
            // enable reports whether the restart worked.
            auto &level = work[slot].log_restart ? info : debug;
            BOOST_LOG(level) << "GameLink pad: restarting slot "sv << slot;
            ops_->unplug(slot);
            ops_->set_enabled(slot, false);
          }
          {
            const auto &address = work[slot].address;
            // The driver reads the address when the node starts, and Steam reads the name when the pad appears.
            ops_->set_address(slot, address.source == address_source_e::node ? std::nullopt : std::optional {address.address});
            if (!work[slot].name.empty() && address.source != address_source_e::node) {
              ops_->set_steam_name(kind_of_node(slot), address.address, work[slot].name);
            }
          }
          done[slot] = ops_->set_enabled(slot, true);
          break;
        case action_e::open:
          done[slot] = ops_->open(slot);
          break;
        case action_e::disable:
          // Unplug first: Windows then removes the pad even while Steam holds it open, and the disable that
          // follows no longer waits for applications to let go of it.
          unplugged[slot] = ops_->unplug(slot);
          done[slot] = ops_->set_enabled(slot, false);
          if (done[slot]) {
            ops_->set_address(slot, std::nullopt);
          }
          break;
        case action_e::none:
          break;
      }
    }

    std::lock_guard lock {mutex_};
    for (unsigned slot = 0; slot < slot_count; ++slot) {
      auto &s = slots_[slot];
      const bool stale = s.generation != work[slot].generation;
      switch (work[slot].action) {
        case action_e::enable:
          if (done[slot]) {
            s.enabled = true;
            s.appeared = false;
            s.restart = false;
            s.enabled_at = std::chrono::steady_clock::now();
            s.node_address = work[slot].address.address;
          }
          break;
        case action_e::open:
          if (!done[slot]) {
            break;
          }
          if (stale || !s.active) {
            ops_->close(slot);
            break;
          }
          s.open = true;
          s.appeared = true;
          BOOST_LOG(info) << "GameLink pad: slot "sv << slot << " ready after "sv
                          << std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - s.enabled_at).count() << " ms"sv;
          send_locked(slot);
          break;
        case action_e::disable:
          if (done[slot]) {
            s.enabled = false;
            s.restart = false;
            s.node_address = std::nullopt;
            s.disable_failures = 0;
            s.stuck = false;
            BOOST_LOG(info) << "GameLink pad: slot "sv << slot << " disabled"sv;
          } else if (unplugged[slot]) {
            // The pad is gone from Steam, but its node stays up: the next controller restarts it rather than
            // enabling it, which would do nothing. No retry here, so Steam is not made to drop the pad again.
            s.restart = true;
            BOOST_LOG(info) << "GameLink pad: slot "sv << slot << " unplugged"sv;
          } else {
            s.disable_retry_at = std::chrono::steady_clock::now() + disable_retry_interval;
            // Warn once; a node Windows will not switch off would otherwise fill the log every 30 s.
            // A pad that never appeared since its node was enabled, and whose node will not turn off, is stuck in
            // Windows: new controllers skip it until a disable works.
            s.stuck = s.stuck || !s.appeared;
            auto &level = ++s.disable_failures == 1 ? warning : debug;
            BOOST_LOG(level) << "GameLink pad: slot "sv << slot << " is still present; retrying every "sv << disable_retry_interval.count() << " s (attempt "sv
                             << s.disable_failures << ')';
          }
          break;
        case action_e::none:
          break;
      }

      if (s.active && s.open) {
        if (const auto feedback = ops_->read_feedback(slot); feedback && !(*feedback == s.last_feedback)) {
          if ((feedback->low_frequency != s.last_feedback.low_frequency || feedback->high_frequency != s.last_feedback.high_frequency) && s.feedback_queue) {
            s.feedback_queue->raise(platf::gamepad_feedback_msg_t::make_rumble(s.client_index, feedback->low_frequency, feedback->high_frequency));
          }
          s.last_feedback = *feedback;
        }
      }
    }
  }

  void backend_t::worker() {
    while (!stop_) {
      poll_once();
      std::unique_lock lock {mutex_};
      wake_.wait_for(lock, poll_interval, [this] {
        return stop_.load();
      });
    }
  }
}  // namespace gamelink::pad
