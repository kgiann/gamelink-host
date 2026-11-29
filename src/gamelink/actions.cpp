/**
 * @file src/gamelink/actions.cpp
 * @brief Definitions for the GameLink host actions API: per-client permissions, actions and their HTTP answers.
 */
// standard includes
#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <fstream>
#include <iterator>
#include <set>
#include <sstream>
#include <system_error>
#include <unordered_map>

// lib includes
#include <boost/property_tree/ptree.hpp>
#include <boost/property_tree/xml_parser.hpp>
#include <nlohmann/json.hpp>

// local includes
#include "src/gamelink/actions.h"
#include "src/gamelink/appinfo.h"
#include "src/gamelink/pointer.h"
#include "src/gamelink/steam.h"
#include "src/gamelink/stream_shell.h"
#include "src/logging.h"
#include "src/rtsp.h"

using namespace std::literals;

namespace gamelink::actions {
  config_t config = defaults;

  namespace {
    /**
     * @brief Longest accepted quit timeout.
     */
    constexpr int max_quit_timeout_seconds = 300;

    /**
     * @brief How often the quit worker checks the game.
     */
    constexpr auto quit_poll_interval = 250ms;

    /**
     * @brief Names of the actions, in action_e order.
     */
    constexpr std::array<std::string_view, static_cast<std::size_t>(action_e::count)> action_names {
      "status"sv,
      "sleep"sv,
      "cancel_sleep"sv,
      "quit_game"sv,
      "focus_steam"sv,
      "close_window"sv,
      "steam_library"sv,
      "steam_launch"sv,
      "take_over"sv,
      "pointer"sv,
    };

    /**
     * @brief Executables of Steam itself.
     */
    constexpr std::array steam_images {
      "steam.exe"sv,
      "steamwebhelper.exe"sv,
      "steamservice.exe"sv,
      "steamerrorreporter.exe"sv,
      "steamerrorreporter64.exe"sv,
      "gameoverlayui.exe"sv,
      "gameoverlayui64.exe"sv,
      "steamsysinfo.exe"sv,
    };

    /**
     * @brief Executables of the Windows shell, the system and the host, never closed by quit_game.
     */
    constexpr std::array shell_images {
      "explorer.exe"sv,
      "dwm.exe"sv,
      "csrss.exe"sv,
      "winlogon.exe"sv,
      "wininit.exe"sv,
      "services.exe"sv,
      "lsass.exe"sv,
      "smss.exe"sv,
      "svchost.exe"sv,
      "sihost.exe"sv,
      "ctfmon.exe"sv,
      "fontdrvhost.exe"sv,
      "taskhostw.exe"sv,
      "runtimebroker.exe"sv,
      "searchhost.exe"sv,
      "searchapp.exe"sv,
      "startmenuexperiencehost.exe"sv,
      "shellexperiencehost.exe"sv,
      "shellhost.exe"sv,
      "textinputhost.exe"sv,
      "applicationframehost.exe"sv,
      "conhost.exe"sv,
      "gamelink.exe"sv,
      "gamelinksvc.exe"sv,
      "sunshine.exe"sv,
      "sunshinesvc.exe"sv,
    };

    /**
     * @brief Lower-case a string (ASCII only, enough for executable names and paths).
     *
     * @param text Text.
     * @return Lower-case copy.
     */
    std::string lower(std::string_view text) {
      std::string result {text};
      std::ranges::transform(result, result.begin(), [](unsigned char ch) {
        return (char) std::tolower(ch);
      });
      return result;
    }

    /**
     * @brief File name part of a path, lower-cased.
     *
     * @param path Full path or bare file name, with `\` or `/` separators.
     * @return File name.
     */
    std::string file_name(std::string_view path) {
      if (const auto slash = path.find_last_of("\\/"sv); slash != std::string_view::npos) {
        path.remove_prefix(slash + 1);
      }
      return lower(path);
    }

    /**
     * @brief Whether a path lies in a Steam library's game folder.
     *
     * @param path Full path.
     * @return `true` for paths containing `\steamapps\common\`.
     */
    bool in_steam_library(std::string_view path) {
      auto normalized = lower(path);
      std::ranges::replace(normalized, '/', '\\');
      return normalized.find("\\steamapps\\common\\"sv) != std::string::npos;
    }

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

    /**
     * @brief Parse a JSON array of permission names into a mask.
     *
     * @param list JSON value that should be an array of strings.
     * @param owner Client key or `default`, for warnings.
     * @param warnings Receives a message for each unknown or malformed name.
     * @return Permissions.
     */
    mask_t parse_permission_array(const nlohmann::json &list, std::string_view owner, std::vector<std::string> &warnings) {
      mask_t mask = 0;
      if (!list.is_array()) {
        warnings.emplace_back("permissions of \""s + std::string {owner} + "\" are not a list"s);
        return mask;
      }
      for (const auto &entry : list) {
        if (!entry.is_string()) {
          warnings.emplace_back("ignoring a permission of \""s + std::string {owner} + "\" that is not a string"s);
          continue;
        }
        const auto name = entry.get<std::string>();
        if (name == "all"sv) {
          mask |= all_permissions;
        } else if (const auto action = parse_action(name)) {
          mask |= bit(*action);
        } else {
          warnings.emplace_back("unknown permission \""s + name + "\" for \""s + std::string {owner} + "\""s);
        }
      }
      return mask;
    }

    /**
     * @brief Write an XML answer.
     *
     * @param tree Document, without the status code.
     * @param status_code Status code.
     * @return The answer.
     */
    response_t xml_response(boost::property_tree::ptree &tree, int status_code) {
      tree.put("root.<xmlattr>.status_code", status_code);
      std::ostringstream data;
      boost::property_tree::write_xml(data, tree);
      return {status_code, data.str()};
    }

    /**
     * @brief Successful answer to an action.
     *
     * @param action Action.
     * @param result Result name.
     * @return Document with `action` and `result`, still without the status code.
     */
    boost::property_tree::ptree action_tree(action_e action, std::string_view result) {
      boost::property_tree::ptree tree;
      tree.put("root.action", std::string {action_name(action)});
      tree.put("root.result", std::string {result});
      return tree;
    }

    peer_map_t peers;  ///< Verified TLS connections of the paired-client server.

    std::mutex streams_mutex;  ///< Guards streams.
    std::multiset<std::string> streams;  ///< Certificates of clients with a running stream.

    std::mutex global_mutex;  ///< Guards global_service.
    std::shared_ptr<service_t> global_service;  ///< Service created by init().

    /**
     * @brief Get the process-wide service.
     *
     * @return The service, or null before init() or after its guard is destroyed.
     */
    std::shared_ptr<service_t> current() {
      std::lock_guard lock {global_mutex};
      return global_service;
    }

    /**
     * @brief Destroys the process-wide service when the host shuts down.
     */
    class deinit_t: public platf::deinit_t {
    public:
      /**
       * @brief Release the process-wide service.
       */
      ~deinit_t() override {
        std::shared_ptr<service_t> service;
        {
          std::lock_guard lock {global_mutex};
          service.swap(global_service);
        }
      }
    };
  }  // namespace

  void apply_config(::config::config_map_t &vars, config_t &destination) {
    shell::take_bool(vars, "gamelink_actions"sv, destination.enabled);

    auto timeout = take(vars, "gamelink_quit_timeout"sv);
    if (!timeout.empty()) {
      int seconds = 0;
      auto [end, ec] = std::from_chars(timeout.data(), timeout.data() + timeout.size(), seconds);
      if (ec != std::errc {} || end != timeout.data() + timeout.size() || seconds < 1 || seconds > max_quit_timeout_seconds) {
        BOOST_LOG(warning) << "gamelink_quit_timeout must be a whole number of seconds from 1 to "sv << max_quit_timeout_seconds << ": "sv << timeout;
      } else {
        destination.quit_timeout = std::chrono::seconds {seconds};
      }
    }
  }

  std::string_view action_name(action_e action) {
    const auto index = static_cast<std::size_t>(action);
    return index < action_names.size() ? action_names[index] : ""sv;
  }

  std::optional<action_e> parse_action(std::string_view name) {
    for (std::size_t i = 0; i < action_names.size(); ++i) {
      if (action_names[i] == name) {
        return static_cast<action_e>(i);
      }
    }
    return std::nullopt;
  }

  std::string permission_list(mask_t permissions) {
    std::string result;
    for (std::size_t i = 0; i < action_names.size(); ++i) {
      if (permissions & bit(static_cast<action_e>(i))) {
        if (!result.empty()) {
          result += ',';
        }
        result += action_names[i];
      }
    }
    return result;
  }

  std::optional<permission_table_t> parse_permissions(std::string_view json, std::vector<std::string> &warnings) {
    const auto document = nlohmann::json::parse(json, nullptr, false);
    if (document.is_discarded() || !document.is_object()) {
      return std::nullopt;
    }

    permission_table_t table;
    if (const auto clients = document.find("clients"); clients != document.end()) {
      if (!clients->is_object()) {
        return std::nullopt;
      }
      for (const auto &[key, list] : clients->items()) {
        table.clients[key] = parse_permission_array(list, key, warnings);
      }
    }
    if (const auto fallback = document.find("default"); fallback != document.end()) {
      table.fallback = parse_permission_array(*fallback, "default"sv, warnings);
    }
    for (const auto &[key, value] : document.items()) {
      if (key != "clients"sv && key != "default"sv) {
        warnings.emplace_back("ignoring unknown key \""s + key + "\""s);
      }
    }
    return table;
  }

  mask_t lookup(const permission_table_t &table, const client_t &client) {
    if (!client.uuid.empty()) {
      if (const auto it = table.clients.find(client.uuid); it != table.clients.end()) {
        return it->second;
      }
    }
    if (!client.name.empty()) {
      if (const auto it = table.clients.find(client.name); it != table.clients.end()) {
        return it->second;
      }
    }
    return table.fallback;
  }

  permission_store_t::permission_store_t(std::filesystem::path file):
      file_ {std::move(file)} {
  }

  mask_t permission_store_t::permissions(const client_t &client) {
    std::lock_guard lock {mutex_};
    reload_if_changed();
    return lookup(table_, client);
  }

  void permission_store_t::invalidate() {
    std::lock_guard lock {mutex_};
    loaded_time_.reset();
  }

  const std::filesystem::path &permission_store_t::file() const {
    return file_;
  }

  void permission_store_t::reload_if_changed() {
    std::error_code ec;
    const auto time = std::filesystem::last_write_time(file_, ec);
    if (ec) {
      if (loaded_time_) {
        BOOST_LOG(info) << "GameLink: "sv << file_.filename().string() << " is gone, no client may run actions"sv;
      }
      loaded_time_.reset();
      table_ = {};
      return;
    }
    const auto size = std::filesystem::file_size(file_, ec);
    if (loaded_time_ && *loaded_time_ == time && loaded_size_ == size) {
      return;
    }
    loaded_time_ = time;
    loaded_size_ = ec ? 0 : size;

    std::ifstream in {file_, std::ios::binary};
    const std::string contents {std::istreambuf_iterator<char> {in}, std::istreambuf_iterator<char> {}};
    std::vector<std::string> warnings;
    auto table = parse_permissions(contents, warnings);
    for (const auto &message : warnings) {
      BOOST_LOG(warning) << "GameLink: "sv << file_.filename().string() << ": "sv << message;
    }
    if (!table) {
      BOOST_LOG(warning) << "GameLink: "sv << file_.filename().string() << " is not valid, no client may run actions"sv;
      table_ = {};
      return;
    }
    table_ = std::move(*table);
    BOOST_LOG(info) << "GameLink: loaded action permissions for "sv << table_.clients.size() << " client(s)"sv;
  }

  peer_map_t::peer_map_t(std::size_t capacity):
      capacity_ {std::max<std::size_t>(capacity, 1)} {
  }

  void peer_map_t::remember(const std::string &key, const std::string &cert) {
    std::lock_guard lock {mutex_};
    std::erase_if(entries_, [&key](const auto &entry) {
      return entry.first == key;
    });
    if (entries_.size() >= capacity_) {
      entries_.erase(entries_.begin());
    }
    entries_.emplace_back(key, cert);
  }

  std::string peer_map_t::find(const std::string &key) {
    std::lock_guard lock {mutex_};
    for (const auto &[entry_key, cert] : entries_) {
      if (entry_key == key) {
        return cert;
      }
    }
    return {};
  }

  void peer_verified(const std::string &key, const std::string &cert) {
    peers.remember(key, cert);
  }

  std::string peer_cert(const std::string &key) {
    return peers.find(key);
  }

  std::string peer_key(std::string_view address, unsigned short port) {
    return std::string {address} + ':' + std::to_string(port);
  }

  void stream_client_started(const std::string &cert) {
    {
      std::lock_guard lock {streams_mutex};
      streams.insert(cert);
    }
    pointer::registry().stream_started(cert);
  }

  void stream_client_stopped(const std::string &cert) {
    {
      std::lock_guard lock {streams_mutex};
      if (const auto it = streams.find(cert); it != streams.end()) {
        streams.erase(it);
      }
    }
    pointer::registry().stream_stopped(cert);
  }

  std::vector<std::string> stream_clients() {
    std::lock_guard lock {streams_mutex};
    return {streams.begin(), streams.end()};
  }

  stream_split_t split_stream_clients(const std::vector<std::string> &certs, std::string_view own_cert) {
    stream_split_t split;
    for (const auto &cert : certs) {
      if (!own_cert.empty() && cert == own_cert) {
        ++split.own;
      } else {
        split.others.push_back(cert);
      }
    }
    return split;
  }

  std::string stream_cert(std::string_view connection_cert, std::string_view last_verified) {
    return std::string {connection_cert.empty() ? last_verified : connection_cert};
  }

  std::size_t rtsp_stream_control_t::end_all(std::uint32_t reason) {
    return rtsp_stream::end_sessions(reason);
  }

  bool is_steam_image(std::string_view image) {
    return std::ranges::find(steam_images, std::string_view {file_name(image)}) != steam_images.end();
  }

  bool is_protected_image(std::string_view image) {
    const auto name = file_name(image);
    return is_steam_image(name) || std::ranges::find(shell_images, std::string_view {name}) != shell_images.end();
  }

  std::vector<process_id_t> select_game(const std::vector<process_t> &snapshot, std::uint32_t foreground_pid, std::uint32_t self_pid, std::uint32_t console_session) {
    std::unordered_map<std::uint32_t, const process_t *> by_pid;
    for (const auto &process : snapshot) {
      by_pid[process.id.pid] = &process;
    }
    std::unordered_map<std::uint32_t, std::vector<const process_t *>> children;
    for (const auto &process : snapshot) {
      const auto parent = by_pid.find(process.parent);
      // A parent created after the child is a reused PID, not the real parent.
      if (parent != by_pid.end() && parent->second != &process && parent->second->id.created <= process.id.created) {
        children[process.parent].push_back(&process);
      }
    }

    const auto eligible = [&](const process_t &process) {
      return process.id.pid != 0 && process.id.pid != self_pid && process.session == console_session && !is_protected_image(process.image);
    };

    std::vector<process_id_t> selected;
    std::set<std::uint32_t> seen;
    // Adds a process and everything it started, skipping protected processes and what they started.
    std::function<void(const process_t &)> add_tree = [&](const process_t &process) {
      if (!eligible(process) || !seen.insert(process.id.pid).second) {
        return;
      }
      selected.push_back(process.id);
      if (const auto it = children.find(process.id.pid); it != children.end()) {
        for (const auto *child : it->second) {
          add_tree(*child);
        }
      }
    };

    for (const auto &process : snapshot) {
      if (process.session != console_session || file_name(process.image) != "steam.exe"sv) {
        continue;
      }
      if (const auto it = children.find(process.id.pid); it != children.end()) {
        for (const auto *child : it->second) {
          add_tree(*child);
        }
      }
    }
    for (const auto &process : snapshot) {
      if (in_steam_library(process.image)) {
        add_tree(process);
      }
    }
    if (foreground_pid != 0) {
      if (const auto it = by_pid.find(foreground_pid); it != by_pid.end()) {
        add_tree(*it->second);
      }
    }
    return selected;
  }

  bool null_backend_t::supported() {
    return false;
  }

  std::vector<process_t> null_backend_t::processes() {
    return {};
  }

  foreground_t null_backend_t::foreground() {
    return {};
  }

  steam_app_t null_backend_t::steam_app() {
    return {};
  }

  std::uint32_t null_backend_t::console_session() {
    return 0;
  }

  std::uint32_t null_backend_t::self_pid() {
    return 0;
  }

  void null_backend_t::close(const std::vector<process_id_t> &) {
    // Nothing to close on platforms without an implementation.
  }

  bool null_backend_t::running(const process_id_t &) {
    return false;
  }

  void null_backend_t::terminate(const process_id_t &) {
    // Nothing to kill on platforms without an implementation.
  }

  bool null_backend_t::show_big_picture() {
    return false;
  }

  bool null_backend_t::close_foreground_window() {
    return false;
  }

  std::filesystem::path null_backend_t::steam_root() {
    return {};
  }

  bool null_backend_t::steam_running() {
    return false;
  }

  bool null_backend_t::big_picture_in_front() {
    return false;
  }

  bool null_backend_t::launch_steam_app(std::uint32_t) {
    return false;
  }

  bool null_backend_t::open_steam_page(std::uint32_t) {
    return false;
  }

#ifndef _WIN32
  std::unique_ptr<backend_t> make_platform_backend() {
    return std::make_unique<null_backend_t>();
  }
#endif

  std::string_view quit_state_name(quit_state_e state) {
    switch (state) {
      case quit_state_e::closing:
        return "closing"sv;
      case quit_state_e::killing:
        return "killing"sv;
      case quit_state_e::launching:
        return "launching"sv;
      case quit_state_e::idle:
        break;
    }
    return "idle"sv;
  }

  std::string_view quit_result_name(quit_result_e result) {
    switch (result) {
      case quit_result_e::closed:
        return "closed"sv;
      case quit_result_e::killed:
        return "killed"sv;
      case quit_result_e::no_game:
        return "no_game"sv;
      case quit_result_e::failed:
        return "failed"sv;
      case quit_result_e::none:
        break;
    }
    return ""sv;
  }

  quit_machine_t::quit_machine_t(backend_t &backend, std::chrono::milliseconds close_timeout, std::chrono::milliseconds kill_timeout, std::chrono::milliseconds launch_wait):
      backend_ {backend},
      close_timeout_ {close_timeout},
      kill_timeout_ {kill_timeout},
      launch_wait_ {launch_wait} {
  }

  bool quit_machine_t::start(clock_t::time_point now, std::uint32_t launch_after) {
    if (state_ != quit_state_e::idle) {
      return false;
    }
    launch_app_ = launch_after;
    quit_app_ = launch_after != 0 ? backend_.steam_app().id : 0;
    targets_ = select();
    if (targets_.empty()) {
      BOOST_LOG(info) << "GameLink: quit_game found no game to quit"sv;
      result_ = quit_result_e::no_game;
      if (launch_app_ != 0) {
        finish(quit_result_e::no_game, now);
      }
      return true;
    }
    BOOST_LOG(info) << "GameLink: asking "sv << targets_.size() << " game process(es) to close"sv;
    backend_.close(targets_);
    state_ = quit_state_e::closing;
    deadline_ = now + close_timeout_;
    return true;
  }

  bool quit_machine_t::tick(clock_t::time_point now) {
    if (state_ == quit_state_e::idle) {
      return false;
    }
    if (state_ == quit_state_e::launching) {
      // Steam clears RunningAppID a second or two after the game exits; launching earlier can be refused.
      const auto running = backend_.steam_app().id;
      if ((running == 0 || running != quit_app_) || now >= deadline_) {
        launch();
        return false;
      }
      return true;
    }
    prune();
    if (targets_.empty()) {
      finish(state_ == quit_state_e::closing ? quit_result_e::closed : quit_result_e::killed, now);
      return state_ != quit_state_e::idle;
    }
    if (now < deadline_) {
      return true;
    }
    if (state_ == quit_state_e::closing) {
      // Also catch processes the game started while it was closing.
      for (const auto &process : select()) {
        if (std::ranges::find(targets_, process) == targets_.end()) {
          targets_.push_back(process);
        }
      }
      BOOST_LOG(info) << "GameLink: the game did not close in time, killing "sv << targets_.size() << " process(es)"sv;
      for (const auto &process : targets_) {
        backend_.terminate(process);
      }
      state_ = quit_state_e::killing;
      deadline_ = now + kill_timeout_;
      return true;
    }
    BOOST_LOG(warning) << "GameLink: "sv << targets_.size() << " game process(es) survived being killed"sv;
    finish(quit_result_e::failed, now);
    return false;
  }

  quit_state_e quit_machine_t::state() const {
    return state_;
  }

  quit_result_e quit_machine_t::result() const {
    return result_;
  }

  std::uint32_t quit_machine_t::launch_app() const {
    return launch_app_;
  }

  std::vector<process_id_t> quit_machine_t::select() {
    const auto front = backend_.foreground();
    const auto foreground_pid = front.fullscreen && !front.steam && !front.shell ? front.pid : 0;
    return select_game(backend_.processes(), foreground_pid, backend_.self_pid(), backend_.console_session());
  }

  void quit_machine_t::prune() {
    std::erase_if(targets_, [this](const process_id_t &process) {
      return !backend_.running(process);
    });
  }

  void quit_machine_t::finish(quit_result_e result, clock_t::time_point now) {
    BOOST_LOG(info) << "GameLink: quit_game finished: "sv << quit_result_name(result);
    result_ = result;
    targets_.clear();
    if (launch_app_ != 0 && result != quit_result_e::failed) {
      state_ = quit_state_e::launching;
      deadline_ = now + launch_wait_;
      return;
    }
    if (launch_app_ != 0) {
      BOOST_LOG(warning) << "GameLink: not starting Steam app "sv << launch_app_ << ", the old game is still running"sv;
      launch_app_ = 0;
    }
    state_ = quit_state_e::idle;
    backend_.show_big_picture();
  }

  void quit_machine_t::launch() {
    BOOST_LOG(info) << "GameLink: starting Steam app "sv << launch_app_;
    if (!backend_.launch_steam_app(launch_app_)) {
      BOOST_LOG(warning) << "GameLink: could not ask Steam to start app "sv << launch_app_;
      backend_.show_big_picture();
    }
    launch_app_ = 0;
    state_ = quit_state_e::idle;
  }

  bool shell_sleep_control_t::request(std::chrono::seconds delay) {
    return shell::request_sleep(delay);
  }

  bool shell_sleep_control_t::cancel() {
    return shell::cancel_sleep();
  }

  std::optional<std::chrono::seconds> shell_sleep_control_t::remaining() {
    return shell::sleep_remaining();
  }

  response_t error_response(int status_code, std::string_view message) {
    boost::property_tree::ptree tree;
    tree.put("root.<xmlattr>.status_message", std::string {message});
    return xml_response(tree, status_code);
  }

  service_t::service_t(std::unique_ptr<backend_t> backend, std::unique_ptr<sleep_control_t> sleep, std::filesystem::path permissions_file, config_t options, std::unique_ptr<stream_control_t> streams):
      backend_ {std::move(backend)},
      sleep_ {std::move(sleep)},
      streams_ {std::move(streams)},
      permissions_ {std::move(permissions_file)},
      options_ {options},
      quit_ {*backend_, options.quit_timeout} {
  }

  service_t::~service_t() {
    {
      std::lock_guard lock {quit_mutex_};
      quit_stop_ = true;
    }
    quit_cv_.notify_all();
    if (quit_thread_.joinable()) {
      quit_thread_.join();
    }
  }

  bool service_t::enabled() {
    return options_.enabled && backend_->supported();
  }

  mask_t service_t::permissions(const client_t &client) {
    return enabled() ? permissions_.permissions(client) : 0;
  }

  const std::filesystem::path &service_t::permissions_file() const {
    return permissions_.file();
  }

  void service_t::reload_permissions() {
    permissions_.invalidate();
  }

  bool service_t::allowed(const client_t &client, action_e action, response_t &error) {
    if (!options_.enabled) {
      error = error_response(404, "GameLink actions are disabled"sv);
      return false;
    }
    if (!backend_->supported()) {
      error = error_response(503, "GameLink actions are not supported on this host"sv);
      return false;
    }
    if (!((permissions_.permissions(client) | granted_to_all) & bit(action))) {
      BOOST_LOG(info) << "GameLink: action "sv << action_name(action) << " from \""sv << client.name << "\": denied"sv;
      error = error_response(403, "This client is not allowed to use "s + std::string {action_name(action)});
      return false;
    }
    return true;
  }

  response_t service_t::status(const client_t &client, const std::vector<std::string> &stream_clients, std::size_t own_streams) {
    response_t error;
    if (!allowed(client, action_e::status, error)) {
      return error;
    }

    const auto app = backend_->steam_app();
    const auto front = backend_->foreground();
    const bool fullscreen_game = front.pid != 0 && front.fullscreen && !front.steam && !front.shell;
    const auto remaining = sleep_->remaining();

    boost::property_tree::ptree tree;
    tree.put("root.game_running", app.id != 0 || fullscreen_game ? 1 : 0);
    tree.put("root.steam_app_id", app.id);
    tree.put("root.game_name", !app.name.empty() ? app.name : fullscreen_game ? front.title :
                                                                                ""s);
    tree.put("root.foreground", front.title);
    tree.put("root.foreground_process", front.image);
    tree.put("root.steam_running", backend_->steam_running() ? 1 : 0);
    tree.put("root.big_picture", backend_->big_picture_in_front() ? 1 : 0);
    tree.put("root.sleep_pending", remaining ? 1 : 0);
    if (remaining) {
      tree.put("root.sleep_in", remaining->count());
    }
    {
      std::lock_guard lock {quit_mutex_};
      tree.put("root.quit_state", std::string {quit_state_name(quit_.state())});
      tree.put("root.quit_result", std::string {quit_result_name(quit_.result())});
    }
    auto &clients = tree.put_child("root.clients", {});
    for (const auto &name : stream_clients) {
      clients.add("client", name);
    }
    tree.put("root.own_stream", own_streams);
    return xml_response(tree, 200);
  }

  response_t service_t::action(const client_t &client, const std::optional<std::string> &id, const std::optional<std::string> &state) {
    if (!id || id->empty()) {
      return options_.enabled ? error_response(400, "Missing action id"sv) : error_response(404, "GameLink actions are disabled"sv);
    }
    const auto action = parse_action(*id);
    if (!action) {
      return error_response(404, "Unknown action"sv);
    }
    if (*action == action_e::status) {
      return error_response(400, "Use /gamelink/status for the status"sv);
    }
    if (*action == action_e::steam_library || *action == action_e::steam_launch) {
      return error_response(400, "Use /gamelink/steam/ for the Steam library"sv);
    }
    response_t error;
    if (!allowed(client, *action, error)) {
      return error;
    }

    std::string_view result;
    switch (*action) {
      case action_e::sleep:
        {
          if (!sleep_->request(sleep_request_delay)) {
            return error_response(503, "Sleep is not available"sv);
          }
          auto tree = action_tree(*action, "scheduled"sv);
          tree.put("root.sleep_in", sleep_request_delay.count());
          BOOST_LOG(info) << "GameLink: action sleep from \""sv << client.name << "\": scheduled"sv;
          return xml_response(tree, 200);
        }
      case action_e::cancel_sleep:
        result = sleep_->cancel() ? "cancelled"sv : "none"sv;
        break;
      case action_e::quit_game:
        {
          std::unique_lock lock {quit_mutex_};
          if (quit_.state() != quit_state_e::idle) {
            return error_response(409, "A quit is already running"sv);
          }
          lock.unlock();
          if (!start_quit()) {
            return error_response(409, "A quit is already running"sv);
          }
          lock.lock();
          result = quit_.state() == quit_state_e::idle ? quit_result_name(quit_.result()) : "started"sv;
          break;
        }
      case action_e::focus_steam:
        if (!backend_->show_big_picture()) {
          return error_response(500, "Could not bring Big Picture to the front"sv);
        }
        result = "done"sv;
        break;
      case action_e::close_window:
        if (!backend_->close_foreground_window()) {
          return error_response(409, "No window to close"sv);
        }
        result = "closed"sv;
        break;
      case action_e::take_over:
        {
          // Ends the requester's own stale stream too: the new stream then starts with no other session, so the
          // display is set up again for its resolution, frame rate and HDR while the game stays open.
          const std::size_t ended = streams_ ? streams_->end_all(take_over_termination_code) : 0;
          auto tree = action_tree(*action, ended > 0 ? "ended"sv : "none"sv);
          tree.put("root.ended", ended);
          BOOST_LOG(info) << "GameLink: action take_over from \""sv << client.name << "\": ended "sv << ended << " stream(s)"sv;
          return xml_response(tree, 200);
        }
      case action_e::pointer:
        if (!state || (*state != "on"sv && *state != "off"sv)) {
          return error_response(400, "state must be on or off"sv);
        }
        result = pointer::result_name(client.cert.empty() ? pointer::result_e::none : pointer::registry().request(client.cert, *state == "on"sv));
        break;
      case action_e::status:
      case action_e::steam_library:
      case action_e::steam_launch:
      case action_e::count:
        return error_response(404, "Unknown action"sv);
    }
    BOOST_LOG(info) << "GameLink: action "sv << action_name(*action) << " from \""sv << client.name << "\": "sv << result;
    auto tree = action_tree(*action, result);
    return xml_response(tree, 200);
  }

  response_t service_t::steam_library(const client_t &client) {
    response_t error;
    if (!allowed(client, action_e::steam_library, error)) {
      return error;
    }
    const auto root = backend_->steam_root();
    if (root.empty()) {
      return error_response(503, "Steam is not installed for the console user"sv);
    }
    const auto running = backend_->steam_app().id;
    const auto logos = steam::cached_logo_positions(root);
    boost::property_tree::ptree tree;
    auto &apps = tree.put_child("root", {});
    for (const auto &game : steam::scan_library(root)) {
      boost::property_tree::ptree app;
      app.put("id", game.id);
      app.put("name", game.name);
      app.put("last_played", game.last_played);
      app.put("state", game.needs_update ? "update"s : "ready"s);
      app.put("running", game.id == running ? 1 : 0);
      app.put("art", steam::art_list(game.art));
      if (const auto logo = logos->find(game.id); logo != logos->end()) {
        app.put("logo_pinned", logo->second.pinned);
        if (!logo->second.width_pct.empty()) {
          app.put("logo_width_pct", logo->second.width_pct);
        }
        if (!logo->second.height_pct.empty()) {
          app.put("logo_height_pct", logo->second.height_pct);
        }
      }
      apps.add_child("app", app);
    }
    return xml_response(tree, 200);
  }

  response_t service_t::steam_art(const client_t &client, const std::optional<std::string> &app_id, const std::optional<std::string> &kind) {
    response_t error;
    if (!allowed(client, action_e::steam_library, error)) {
      return error;
    }
    const auto id = app_id ? steam::parse_app_id(*app_id) : std::nullopt;
    if (!id) {
      return error_response(400, "Missing or invalid appid"sv);
    }
    const auto art = kind ? steam::parse_art(*kind) : std::nullopt;
    if (!art) {
      return error_response(400, "Missing or invalid kind"sv);
    }
    const auto root = backend_->steam_root();
    const auto file = root.empty() ? std::nullopt : steam::find_art(root, *id, *art);
    if (!file) {
      return error_response(404, "Steam has no such image"sv);
    }
    std::ifstream in {*file, std::ios::binary};
    std::string bytes {std::istreambuf_iterator<char> {in}, std::istreambuf_iterator<char> {}};
    if (!in.good() && !in.eof()) {
      return error_response(500, "Could not read the image"sv);
    }
    return {200, std::move(bytes), std::string {steam::image_content_type(*file)}};
  }

  response_t service_t::steam_launch(const client_t &client, const std::optional<std::string> &app_id, bool replace) {
    response_t error;
    if (!allowed(client, action_e::steam_launch, error)) {
      return error;
    }
    const auto id = app_id ? steam::parse_app_id(*app_id) : std::nullopt;
    if (!id) {
      return error_response(400, "Missing or invalid appid"sv);
    }
    if (replace && !(permissions_.permissions(client) & bit(action_e::quit_game))) {
      BOOST_LOG(info) << "GameLink: Steam launch of "sv << *id << " from \""sv << client.name << "\": replace denied"sv;
      return error_response(403, "This client is not allowed to use quit_game"sv);
    }
    const auto root = backend_->steam_root();
    if (root.empty()) {
      return error_response(503, "Steam is not installed for the console user"sv);
    }
    const auto games = steam::scan_library(root);
    const auto *game = steam::find_game(games, *id);
    if (!game) {
      return error_response(404, "Not an installed Steam game"sv);
    }

    const auto launch_tree = [&](std::string_view result) {
      auto tree = boost::property_tree::ptree {};
      tree.put("root.action", "steam_launch"s);
      tree.put("root.result", std::string {result});
      tree.put("root.steam_app_id", *id);
      tree.put("root.game_name", game->name);
      BOOST_LOG(info) << "GameLink: Steam launch of "sv << *id << " from \""sv << client.name << "\": "sv << result;
      return xml_response(tree, 200);
    };

    std::unique_lock lock {quit_mutex_};
    if (quit_.state() != quit_state_e::idle) {
      return error_response(409, "A quit is already running"sv);
    }
    lock.unlock();

    const auto running = backend_->steam_app();
    if (running.id == *id) {
      return launch_tree("already_running"sv);
    }
    if (running.id != 0) {
      if (!replace) {
        boost::property_tree::ptree tree;
        tree.put("root.<xmlattr>.status_message", "Another game is running"s);
        tree.put("root.steam_app_id", running.id);
        tree.put("root.game_name", running.name);
        return xml_response(tree, 409);
      }
      if (!start_quit(*id)) {
        return error_response(409, "A quit is already running"sv);
      }
      return launch_tree("switching"sv);
    }
    if (!backend_->launch_steam_app(*id)) {
      return error_response(500, "Could not ask Steam to start the game"sv);
    }
    return launch_tree("started"sv);
  }

  response_t service_t::steam_open(const client_t &client, const std::optional<std::string> &app_id) {
    const auto refuse = [&](int status_code, std::string_view message) {
      BOOST_LOG(info) << "GameLink: Steam page of "sv << app_id.value_or(""s) << " for \""sv << client.name << "\": "sv << status_code << ' ' << message;
      return error_response(status_code, message);
    };
    response_t error;
    if (!allowed(client, action_e::steam_library, error)) {
      BOOST_LOG(info) << "GameLink: Steam page of "sv << app_id.value_or(""s) << " for \""sv << client.name << "\": "sv << error.status_code;
      return error;
    }
    const auto id = app_id ? steam::parse_app_id(*app_id) : std::nullopt;
    if (!id) {
      return refuse(400, "Missing or invalid appid"sv);
    }
    const auto root = backend_->steam_root();
    if (root.empty()) {
      return refuse(503, "Steam is not installed for the console user"sv);
    }
    if (!steam::find_game(steam::scan_library(root), *id)) {
      return refuse(404, "Not an installed Steam game"sv);
    }
    if (!backend_->steam_running()) {
      return refuse(503, "Steam is not running"sv);
    }
    if (!backend_->open_steam_page(*id)) {
      return refuse(500, "Could not ask Steam to show the game"sv);
    }
    BOOST_LOG(info) << "GameLink: Steam page of "sv << *id << " for \""sv << client.name << "\": opened"sv;
    boost::property_tree::ptree tree;
    tree.put("root.action", "steam_open"s);
    tree.put("root.result", "opened"s);
    tree.put("root.steam_app_id", *id);
    return xml_response(tree, 200);
  }

  quit_state_e service_t::quit_state() {
    std::lock_guard lock {quit_mutex_};
    return quit_.state();
  }

  bool service_t::wait_quit_idle(std::chrono::milliseconds timeout) {
    std::unique_lock lock {quit_mutex_};
    return quit_cv_.wait_for(lock, timeout, [this]() {
      return quit_.state() == quit_state_e::idle;
    });
  }

  bool service_t::start_quit(std::uint32_t launch_after) {
    std::thread finished;
    {
      std::lock_guard lock {quit_mutex_};
      if (quit_.state() != quit_state_e::idle) {
        return false;
      }
      finished = std::move(quit_thread_);
    }
    // The previous worker has seen the machine go idle and is exiting; join it outside the lock.
    if (finished.joinable()) {
      finished.join();
    }

    std::lock_guard lock {quit_mutex_};
    if (quit_.state() != quit_state_e::idle || quit_thread_.joinable() || quit_stop_) {
      return false;
    }
    quit_.start(quit_machine_t::clock_t::now(), launch_after);
    if (quit_.state() != quit_state_e::idle) {
      quit_thread_ = std::thread {[this]() {
        quit_worker();
      }};
    }
    return true;
  }

  void service_t::quit_worker() {
    std::unique_lock lock {quit_mutex_};
    while (!quit_stop_ && quit_.state() != quit_state_e::idle) {
      if (quit_cv_.wait_for(lock, quit_poll_interval, [this]() {
            return quit_stop_;
          })) {
        break;
      }
      quit_.tick(quit_machine_t::clock_t::now());
    }
    lock.unlock();
    quit_cv_.notify_all();
  }

  std::unique_ptr<platf::deinit_t> init(const std::filesystem::path &permissions_file) {
    auto service = std::make_shared<service_t>(make_platform_backend(), std::make_unique<shell_sleep_control_t>(), permissions_file, config, std::make_unique<rtsp_stream_control_t>());
    if (service->enabled()) {
      BOOST_LOG(info) << "GameLink: host actions enabled, permissions in "sv << permissions_file.string();
    }
    {
      std::lock_guard lock {global_mutex};
      global_service = std::move(service);
    }
    return std::make_unique<deinit_t>();
  }

  bool enabled() {
    auto service = current();
    return service && service->enabled();
  }

  std::string allowed_actions(const client_t &client) {
    auto service = current();
    if (!service || !service->enabled()) {
      return {};
    }
    return permission_list(service->permissions(client) | granted_to_all);
  }

  std::filesystem::path permissions_path() {
    if (auto service = current()) {
      return service->permissions_file();
    }
    return platf::appdata() / permissions_file_name;
  }

  void reload_permissions() {
    if (auto service = current()) {
      service->reload_permissions();
    }
  }

  response_t handle_status(const client_t &client, const std::vector<std::string> &stream_clients, std::size_t own_streams) {
    if (auto service = current()) {
      return service->status(client, stream_clients, own_streams);
    }
    return error_response(404, "GameLink actions are disabled"sv);
  }

  response_t handle_action(const client_t &client, const std::optional<std::string> &id, const std::optional<std::string> &state) {
    if (auto service = current()) {
      return service->action(client, id, state);
    }
    return error_response(404, "GameLink actions are disabled"sv);
  }

  response_t handle_steam_library(const client_t &client) {
    if (auto service = current()) {
      return service->steam_library(client);
    }
    return error_response(404, "GameLink actions are disabled"sv);
  }

  response_t handle_steam_art(const client_t &client, const std::optional<std::string> &app_id, const std::optional<std::string> &kind) {
    if (auto service = current()) {
      return service->steam_art(client, app_id, kind);
    }
    return error_response(404, "GameLink actions are disabled"sv);
  }

  response_t handle_steam_launch(const client_t &client, const std::optional<std::string> &app_id, bool replace) {
    if (auto service = current()) {
      return service->steam_launch(client, app_id, replace);
    }
    return error_response(404, "GameLink actions are disabled"sv);
  }

  response_t handle_steam_open(const client_t &client, const std::optional<std::string> &app_id) {
    if (auto service = current()) {
      return service->steam_open(client, app_id);
    }
    return error_response(404, "GameLink actions are disabled"sv);
  }
}  // namespace gamelink::actions
