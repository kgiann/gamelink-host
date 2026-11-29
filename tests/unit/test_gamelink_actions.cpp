/**
 * @file tests/unit/test_gamelink_actions.cpp
 * @brief Tests for the GameLink host actions API: options, permissions, process selection, quit and answers.
 */

// test includes
#include "../tests_common.h"

// standard includes
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

// local includes
#include <src/config.h>
#include <src/gamelink/actions.h>
#include <src/gamelink/pointer.h>

using namespace std::literals;
namespace actions = gamelink::actions;

namespace {
  /**
   * @brief State shared between a test and the fake backend it hands to the code under test.
   */
  struct desktop_t {
    std::mutex mutex;  ///< Guards everything below.
    bool supported = true;  ///< Value of supported().
    std::vector<actions::process_t> processes;  ///< Value of processes().
    actions::foreground_t foreground;  ///< Value of foreground().
    actions::steam_app_t app;  ///< Value of steam_app().
    std::set<std::uint32_t> alive;  ///< PIDs that running() reports as running.
    std::set<std::uint32_t> ignore_close;  ///< PIDs that do not exit when closed.
    std::set<std::uint32_t> ignore_kill;  ///< PIDs that do not exit when killed.
    std::vector<std::uint32_t> closed;  ///< PIDs passed to close().
    std::vector<std::uint32_t> killed;  ///< PIDs passed to terminate().
    int big_picture = 0;  ///< show_big_picture() calls.
    bool big_picture_result = true;  ///< Value of show_big_picture().
    int close_window = 0;  ///< close_foreground_window() calls.
    bool close_window_result = true;  ///< Value of close_foreground_window().
    std::filesystem::path steam_root;  ///< Value of steam_root().
    bool steam_running = false;  ///< Value of steam_running().
    bool big_picture_in_front = false;  ///< Value of big_picture_in_front().
    std::vector<std::uint32_t> launched;  ///< App IDs passed to launch_steam_app().
    bool launch_result = true;  ///< Value of launch_steam_app().
    std::vector<std::uint32_t> opened;  ///< App IDs passed to open_steam_page().
    bool open_result = true;  ///< Value of open_steam_page().
    std::uint32_t app_pid = 0;  ///< Process whose exit makes Steam stop reporting the app; 0 to keep reporting it.
  };

  /**
   * @brief Backend that works on a desktop_t instead of the real desktop.
   */
  class fake_backend_t: public actions::backend_t {
  public:
    /**
     * @brief Create a backend over @p desktop.
     *
     * @param desktop Shared fake desktop.
     */
    explicit fake_backend_t(std::shared_ptr<desktop_t> desktop):
        desktop_ {std::move(desktop)} {
    }

    bool supported() override {
      std::lock_guard lock {desktop_->mutex};
      return desktop_->supported;
    }

    std::vector<actions::process_t> processes() override {
      std::lock_guard lock {desktop_->mutex};
      std::vector<actions::process_t> result;
      for (const auto &process : desktop_->processes) {
        if (desktop_->alive.contains(process.id.pid)) {
          result.push_back(process);
        }
      }
      return result;
    }

    actions::foreground_t foreground() override {
      std::lock_guard lock {desktop_->mutex};
      return desktop_->foreground;
    }

    actions::steam_app_t steam_app() override {
      std::lock_guard lock {desktop_->mutex};
      // Steam stops reporting the game once its processes are gone.
      if (desktop_->app_pid != 0 && !desktop_->alive.contains(desktop_->app_pid)) {
        desktop_->app = {};
      }
      return desktop_->app;
    }

    std::uint32_t console_session() override {
      return 1;
    }

    std::uint32_t self_pid() override {
      return 4242;
    }

    void close(const std::vector<actions::process_id_t> &processes) override {
      std::lock_guard lock {desktop_->mutex};
      for (const auto &process : processes) {
        desktop_->closed.push_back(process.pid);
        if (!desktop_->ignore_close.contains(process.pid)) {
          desktop_->alive.erase(process.pid);
        }
      }
    }

    bool running(const actions::process_id_t &process) override {
      std::lock_guard lock {desktop_->mutex};
      return desktop_->alive.contains(process.pid);
    }

    void terminate(const actions::process_id_t &process) override {
      std::lock_guard lock {desktop_->mutex};
      desktop_->killed.push_back(process.pid);
      if (!desktop_->ignore_kill.contains(process.pid)) {
        desktop_->alive.erase(process.pid);
      }
    }

    bool show_big_picture() override {
      std::lock_guard lock {desktop_->mutex};
      ++desktop_->big_picture;
      return desktop_->big_picture_result;
    }

    bool close_foreground_window() override {
      std::lock_guard lock {desktop_->mutex};
      ++desktop_->close_window;
      return desktop_->close_window_result;
    }

    std::filesystem::path steam_root() override {
      std::lock_guard lock {desktop_->mutex};
      return desktop_->steam_root;
    }

    bool steam_running() override {
      std::lock_guard lock {desktop_->mutex};
      return desktop_->steam_running;
    }

    bool big_picture_in_front() override {
      std::lock_guard lock {desktop_->mutex};
      return desktop_->big_picture_in_front;
    }

    bool launch_steam_app(std::uint32_t app_id) override {
      std::lock_guard lock {desktop_->mutex};
      desktop_->launched.push_back(app_id);
      return desktop_->launch_result;
    }

    bool open_steam_page(std::uint32_t app_id) override {
      std::lock_guard lock {desktop_->mutex};
      desktop_->opened.push_back(app_id);
      return desktop_->open_result;
    }

  private:
    std::shared_ptr<desktop_t> desktop_;  ///< Shared fake desktop.
  };

  /**
   * @brief State shared between a test and the fake sleep control.
   */
  struct sleep_state_t {
    std::mutex mutex;  ///< Guards everything below.
    bool accept = true;  ///< Value of request().
    std::optional<std::chrono::seconds> pending;  ///< Pending delay.
    int requests = 0;  ///< request() calls.
  };

  /**
   * @brief Sleep control that records requests instead of sleeping.
   */
  class fake_sleep_t: public actions::sleep_control_t {
  public:
    /**
     * @brief Create a sleep control over @p state.
     *
     * @param state Shared state.
     */
    explicit fake_sleep_t(std::shared_ptr<sleep_state_t> state):
        state_ {std::move(state)} {
    }

    bool request(std::chrono::seconds delay) override {
      std::lock_guard lock {state_->mutex};
      ++state_->requests;
      if (state_->accept) {
        state_->pending = delay;
      }
      return state_->accept;
    }

    bool cancel() override {
      std::lock_guard lock {state_->mutex};
      const bool was = state_->pending.has_value();
      state_->pending.reset();
      return was;
    }

    std::optional<std::chrono::seconds> remaining() override {
      std::lock_guard lock {state_->mutex};
      return state_->pending;
    }

  private:
    std::shared_ptr<sleep_state_t> state_;  ///< Shared state.
  };

  /**
   * @brief State shared between a test and the fake stream control.
   */
  struct streams_state_t {
    std::mutex mutex;  ///< Guards everything below.
    std::size_t running = 0;  ///< Streams that end_all() ends.
    std::vector<std::uint32_t> reasons;  ///< Reason of each end_all() call.
  };

  /**
   * @brief Stream control that counts streams instead of ending RTSP sessions.
   */
  class fake_streams_t: public actions::stream_control_t {
  public:
    /**
     * @brief Create a stream control over @p state.
     *
     * @param state Shared state.
     */
    explicit fake_streams_t(std::shared_ptr<streams_state_t> state):
        state_ {std::move(state)} {
    }

    std::size_t end_all(std::uint32_t reason) override {
      std::lock_guard lock {state_->mutex};
      state_->reasons.push_back(reason);
      return std::exchange(state_->running, 0);
    }

  private:
    std::shared_ptr<streams_state_t> state_;  ///< Shared state.
  };

  /**
   * @brief Build a process for a snapshot.
   *
   * @param pid Process ID.
   * @param parent Parent process ID.
   * @param image Executable path or name.
   * @param created Creation time.
   * @param session Session.
   * @return The process.
   */
  actions::process_t process(std::uint32_t pid, std::uint32_t parent, std::string image, std::uint64_t created = 100, std::uint32_t session = 1) {
    return {{pid, created}, parent, std::move(image), session};
  }

  /**
   * @brief PIDs of selected processes.
   *
   * @param ids Selected processes.
   * @return Their PIDs, in order.
   */
  std::vector<std::uint32_t> pids(const std::vector<actions::process_id_t> &ids) {
    std::vector<std::uint32_t> result;
    for (const auto &id : ids) {
      result.push_back(id.pid);
    }
    return result;
  }

  /**
   * @brief A Steam session with a game: Steam and its helpers, a launcher and the game it started.
   *
   * @return Processes, all in session 1.
   */
  std::vector<actions::process_t> steam_with_game() {
    return {
      process(4, 0, "System", 1, 0),
      process(500, 4, "C:\\Windows\\explorer.exe", 10),
      process(1000, 500, "C:\\Program Files (x86)\\Steam\\steam.exe", 20),
      process(1001, 1000, "C:\\Program Files (x86)\\Steam\\bin\\cef\\cef.win64\\steamwebhelper.exe", 21),
      process(1002, 1001, "steamwebhelper.exe", 22),
      process(2000, 1000, "D:\\SteamLibrary\\steamapps\\common\\Game\\launcher.exe", 30),
      process(2001, 2000, "D:\\SteamLibrary\\steamapps\\common\\Game\\game.exe", 31),
      process(2002, 2001, "C:\\Windows\\System32\\conhost.exe", 32),
      process(3000, 500, "C:\\Program Files\\Notepad\\notepad.exe", 40),
    };
  }

  /**
   * @brief Fixture with a fake desktop, a fake sleep control and a temporary permissions file.
   */
  class GameLinkActionsTest: public testing::Test {
  protected:
    /**
     * @brief Create the fakes and an empty permissions file path.
     */
    void SetUp() override {
      permissions_file_ = std::filesystem::temp_directory_path() / "sunshine_test_gamelink_permissions.json";  // NOSONAR(cpp:S5443): safe for tests
      std::filesystem::remove(permissions_file_);
      desktop_ = std::make_shared<desktop_t>();
      sleep_ = std::make_shared<sleep_state_t>();
      streams_ = std::make_shared<streams_state_t>();
    }

    /**
     * @brief Remove the permissions file.
     */
    void TearDown() override {
      std::filesystem::remove(permissions_file_);
      std::error_code ec;
      std::filesystem::remove_all(steam_root_, ec);
    }

    /**
     * @brief Create a Steam folder with Hollow Knight (with a portrait) and GTA V installed, and point the fake
     *        backend at it.
     */
    void make_steam() {
      steam_root_ = std::filesystem::temp_directory_path() / "sunshine_test_gamelink_actions_steam";  // NOSONAR(cpp:S5443): safe for tests
      std::filesystem::remove_all(steam_root_);
      const auto apps = steam_root_ / "steamapps";
      std::filesystem::create_directories(apps / "common" / "Hollow Knight");
      std::filesystem::create_directories(apps / "common" / "GTA");
      std::ofstream {apps / "appmanifest_367520.acf"} << R"("AppState" { "appid" "367520" "name" "Hollow Knight" "StateFlags" "4" "installdir" "Hollow Knight" "LastPlayed" "1795853465" })";
      std::ofstream {apps / "appmanifest_3240220.acf"} << R"("AppState" { "appid" "3240220" "name" "Grand Theft Auto V Enhanced" "StateFlags" "6" "installdir" "GTA" "LastPlayed" "1795846793" })";
      const auto cache = steam_root_ / "appcache" / "librarycache" / "367520";
      std::filesystem::create_directories(cache);
      std::ofstream {cache / "library_600x900.jpg", std::ios::binary} << "JPEGDATA";
      std::lock_guard lock {desktop_->mutex};
      desktop_->steam_root = steam_root_;
    }

    /**
     * @brief Write the permissions file.
     *
     * @param json Contents.
     */
    void write_permissions(const std::string &json) const {
      std::ofstream {permissions_file_, std::ios::trunc} << json;
    }

    /**
     * @brief Create a service over the fakes.
     *
     * @param options Options; enabled with a 1 s quit timeout by default.
     * @return New service.
     */
    std::unique_ptr<actions::service_t> make_service(actions::config_t options = {true, 1s}) {
      return std::make_unique<actions::service_t>(std::make_unique<fake_backend_t>(desktop_), std::make_unique<fake_sleep_t>(sleep_), permissions_file_, options, std::make_unique<fake_streams_t>(streams_));
    }

    /**
     * @brief Put a Steam session with a running game on the fake desktop.
     */
    void start_game() const {
      std::lock_guard lock {desktop_->mutex};
      desktop_->processes = steam_with_game();
      for (const auto &p : desktop_->processes) {
        desktop_->alive.insert(p.id.pid);
      }
    }

    std::filesystem::path permissions_file_;  ///< Temporary permissions file.
    std::filesystem::path steam_root_;  ///< Temporary Steam folder from make_steam(), if any.
    std::shared_ptr<desktop_t> desktop_;  ///< Fake desktop.
    std::shared_ptr<sleep_state_t> sleep_;  ///< Fake sleep state.
    std::shared_ptr<streams_state_t> streams_;  ///< Fake stream state.
    actions::client_t apple_tv_ {"GameLink - Apple TV", "11111111-1111-1111-1111-111111111111"};  ///< A client with every permission.
    actions::client_t iphone_ {"iPhone - GameLink", "22222222-2222-2222-2222-222222222222"};  ///< A client with some permissions.
    actions::client_t other_ {"batocera", "33333333-3333-3333-3333-333333333333"};  ///< A client that is not listed.
  };

  /**
   * @brief Permissions file used by most service tests.
   */
  constexpr auto standard_permissions = R"({
    "clients": {
      "GameLink - Apple TV": ["all"],
      "22222222-2222-2222-2222-222222222222": ["status", "sleep", "cancel_sleep"]
    },
    "default": []
  })";
}  // namespace

TEST(GameLinkActionsConfigTest, ValueInitialisedOptionsKeepTheApiOff) {
  const actions::config_t options;
  EXPECT_FALSE(options.enabled);
  EXPECT_EQ(options.quit_timeout, 10s);
}

TEST(GameLinkActionsConfigTest, HostDefaultsTurnTheApiOnWhereItIsSupported) {
  constexpr auto &options = actions::defaults;
#ifdef _WIN32
  EXPECT_TRUE(options.enabled);
#else
  EXPECT_FALSE(options.enabled);
#endif
  EXPECT_EQ(options.quit_timeout, 10s);
  EXPECT_EQ(actions::permissions_file_name, "gamelink_permissions.json");
}

TEST(GameLinkActionsConfigTest, MissingOptionsKeepTheDefaultsAndDisabledTurnsTheApiOff) {
  auto missing = config::parse_config("encoder = nvenc\n");
  auto options = actions::defaults;
  actions::apply_config(missing, options);
  EXPECT_EQ(options.enabled, actions::defaults.enabled);

  auto disabled = config::parse_config("gamelink_actions = disabled\n");
  actions::apply_config(disabled, options);
  EXPECT_FALSE(options.enabled);
  EXPECT_TRUE(disabled.empty());
}

TEST_F(GameLinkActionsTest, TheApiOnWithoutPermissionsAllowsNothing) {
  auto service = make_service({true, 10s});
  EXPECT_EQ(service->permissions(apple_tv_), 0u);
  for (const auto *name : {"sleep", "cancel_sleep", "quit_game", "focus_steam", "close_window"}) {
    EXPECT_EQ(service->action(apple_tv_, std::string {name}).status_code, 403) << name;
  }
  EXPECT_EQ(service->status(apple_tv_, {}).status_code, 403);
  EXPECT_EQ(service->steam_library(apple_tv_).status_code, 403);
  EXPECT_EQ(service->steam_launch(apple_tv_, "1"s, false).status_code, 403);

  write_permissions(R"({"clients": {}, "default": []})");
  EXPECT_EQ(service->permissions(apple_tv_), 0u);
  EXPECT_EQ(service->status(apple_tv_, {}).status_code, 403);
  EXPECT_EQ(desktop_->big_picture, 0);
  EXPECT_EQ(sleep_->requests, 0);
}

TEST_F(GameLinkActionsTest, ReloadPermissionsRereadsAFileThatLooksUnchanged) {
  write_permissions(R"({"clients": {"GameLink - Apple TV": ["close_window"]}})");
  auto service = make_service();
  EXPECT_EQ(service->permissions_file(), permissions_file_);
  EXPECT_EQ(service->permissions(apple_tv_), actions::bit(actions::action_e::close_window));

  // Same size and the same modification time: only the explicit reload notices the change.
  const auto time = std::filesystem::last_write_time(permissions_file_);
  write_permissions(R"({"clients": {"GameLink - Apple TV": ["steam_launch"]}})");
  std::filesystem::last_write_time(permissions_file_, time);
  EXPECT_EQ(service->permissions(apple_tv_), actions::bit(actions::action_e::close_window));
  service->reload_permissions();
  EXPECT_EQ(service->permissions(apple_tv_), actions::bit(actions::action_e::steam_launch));
}

TEST(GameLinkActionsConfigTest, ParsesAndConsumesItsOptions) {
  auto vars = config::parse_config("gamelink_actions = enabled\ngamelink_quit_timeout = 20\nencoder = nvenc\n");
  actions::config_t options;
  actions::apply_config(vars, options);
  EXPECT_TRUE(options.enabled);
  EXPECT_EQ(options.quit_timeout, 20s);
  ASSERT_EQ(vars.size(), 1);
  EXPECT_TRUE(vars.contains("encoder"sv));
}

TEST(GameLinkActionsConfigTest, RejectsInvalidQuitTimeouts) {
  for (const auto *value : {"0", "301", "-5", "ten", "5s"}) {
    auto vars = config::parse_config(std::string {"gamelink_quit_timeout = "} + value + "\n");
    actions::config_t options;
    actions::apply_config(vars, options);
    EXPECT_EQ(options.quit_timeout, 10s) << value;
    EXPECT_TRUE(vars.empty()) << value;
  }
}

TEST(GameLinkActionsConfigTest, SunshineConfigParsingFillsTheGlobalOptions) {
  const auto original_apps_file = config::stream.file_apps;
  const auto original_options = actions::config;
  const auto apps_file = std::filesystem::temp_directory_path() / "sunshine_test_gamelink_actions_apps.json";  // NOSONAR(cpp:S5443): safe for tests
  {
    std::ofstream {apps_file} << "{}";
  }
  config::stream.file_apps = apps_file.string();

  config::apply_config_for_test("gamelink_actions = enabled\ngamelink_quit_timeout = 7\n");
  EXPECT_TRUE(actions::config.enabled);
  EXPECT_EQ(actions::config.quit_timeout, 7s);

  actions::config = original_options;
  config::stream.file_apps = original_apps_file;
  std::filesystem::remove(apps_file);
}

TEST(GameLinkActionsNamesTest, EveryActionHasANameThatParsesBack) {
  for (unsigned i = 0; i < static_cast<unsigned>(actions::action_e::count); ++i) {
    const auto action = static_cast<actions::action_e>(i);
    const auto name = actions::action_name(action);
    EXPECT_FALSE(name.empty());
    EXPECT_EQ(actions::parse_action(name), action) << name;
  }
  EXPECT_EQ(actions::action_name(actions::action_e::count), "");
  EXPECT_FALSE(actions::parse_action("all"));
  EXPECT_FALSE(actions::parse_action("Sleep"));
  EXPECT_FALSE(actions::parse_action(""));
}

TEST(GameLinkActionsNamesTest, PermissionListFollowsActionOrder) {
  EXPECT_EQ(actions::permission_list(0), "");
  EXPECT_EQ(actions::permission_list(actions::bit(actions::action_e::sleep) | actions::bit(actions::action_e::status)), "status,sleep");
  EXPECT_EQ(actions::permission_list(actions::all_permissions), "status,sleep,cancel_sleep,quit_game,focus_steam,close_window,steam_library,steam_launch,take_over,pointer");
}

TEST(GameLinkActionsNamesTest, QuitStatesAndResultsHaveNames) {
  EXPECT_EQ(actions::quit_state_name(actions::quit_state_e::idle), "idle");
  EXPECT_EQ(actions::quit_state_name(actions::quit_state_e::closing), "closing");
  EXPECT_EQ(actions::quit_state_name(actions::quit_state_e::killing), "killing");
  EXPECT_EQ(actions::quit_state_name(actions::quit_state_e::launching), "launching");
  EXPECT_EQ(actions::quit_result_name(actions::quit_result_e::none), "");
  EXPECT_EQ(actions::quit_result_name(actions::quit_result_e::closed), "closed");
  EXPECT_EQ(actions::quit_result_name(actions::quit_result_e::killed), "killed");
  EXPECT_EQ(actions::quit_result_name(actions::quit_result_e::no_game), "no_game");
  EXPECT_EQ(actions::quit_result_name(actions::quit_result_e::failed), "failed");
}

TEST(GameLinkActionsPermissionsTest, ParsesClientsByNameOrUuidAndTheDefault) {
  std::vector<std::string> warnings;
  const auto table = actions::parse_permissions(R"({"clients": {"Apple TV": ["status", "quit_game"], "abcd": ["all"]}, "default": ["status"]})", warnings);
  ASSERT_TRUE(table);
  EXPECT_TRUE(warnings.empty());
  EXPECT_EQ(table->clients.at("Apple TV"), actions::bit(actions::action_e::status) | actions::bit(actions::action_e::quit_game));
  EXPECT_EQ(table->clients.at("abcd"), actions::all_permissions);
  EXPECT_EQ(table->fallback, actions::bit(actions::action_e::status));
}

TEST(GameLinkActionsPermissionsTest, WarnsAboutUnknownAndMalformedEntries) {
  std::vector<std::string> warnings;
  const auto table = actions::parse_permissions(R"({"clients": {"a": ["status", "reboot", 5], "b": "all"}, "default": {}, "extra": 1})", warnings);
  ASSERT_TRUE(table);
  EXPECT_EQ(table->clients.at("a"), actions::bit(actions::action_e::status));
  EXPECT_EQ(table->clients.at("b"), 0u);
  EXPECT_EQ(table->fallback, 0u);
  EXPECT_EQ(warnings.size(), 5);
}

TEST(GameLinkActionsPermissionsTest, RejectsFilesOfTheWrongShape) {
  std::vector<std::string> warnings;
  EXPECT_FALSE(actions::parse_permissions("", warnings));
  EXPECT_FALSE(actions::parse_permissions("{", warnings));
  EXPECT_FALSE(actions::parse_permissions("[]", warnings));
  EXPECT_FALSE(actions::parse_permissions(R"({"clients": []})", warnings));
  const auto empty = actions::parse_permissions("{}", warnings);
  ASSERT_TRUE(empty);
  EXPECT_TRUE(empty->clients.empty());
  EXPECT_EQ(empty->fallback, 0u);
}

TEST(GameLinkActionsPermissionsTest, LookupPrefersTheUuidThenTheNameThenTheDefault) {
  actions::permission_table_t table;
  table.clients["Apple TV"] = actions::bit(actions::action_e::status);
  table.clients["uuid-1"] = actions::bit(actions::action_e::sleep);
  table.fallback = actions::bit(actions::action_e::focus_steam);

  EXPECT_EQ(actions::lookup(table, {"Apple TV", "uuid-1"}), actions::bit(actions::action_e::sleep));
  EXPECT_EQ(actions::lookup(table, {"Apple TV", "uuid-2"}), actions::bit(actions::action_e::status));
  EXPECT_EQ(actions::lookup(table, {"iPhone", "uuid-2"}), actions::bit(actions::action_e::focus_steam));
  EXPECT_EQ(actions::lookup(table, {"", ""}), actions::bit(actions::action_e::focus_steam));
}

TEST_F(GameLinkActionsTest, PermissionStoreReloadsTheFileWhenItChanges) {
  actions::permission_store_t store {permissions_file_};
  EXPECT_EQ(store.permissions(apple_tv_), 0u);

  write_permissions(R"({"clients": {"GameLink - Apple TV": ["status"]}})");
  EXPECT_EQ(store.permissions(apple_tv_), actions::bit(actions::action_e::status));

  // A different size is enough to notice the change even within the file system's time resolution.
  write_permissions(R"({"clients": {"GameLink - Apple TV": ["status", "sleep"]}})");
  EXPECT_EQ(store.permissions(apple_tv_), actions::bit(actions::action_e::status) | actions::bit(actions::action_e::sleep));

  write_permissions("not json at all");
  EXPECT_EQ(store.permissions(apple_tv_), 0u);

  write_permissions(R"({"clients": {"GameLink - Apple TV": ["all"]}})");
  EXPECT_EQ(store.permissions(apple_tv_), actions::all_permissions);

  std::filesystem::remove(permissions_file_);
  EXPECT_EQ(store.permissions(apple_tv_), 0u);
}

TEST(GameLinkActionsPeersTest, RemembersEachConnectionsCertificate) {
  actions::peer_map_t map {2};
  EXPECT_EQ(map.find("10.0.0.2:50000"), "");
  map.remember("10.0.0.2:50000", "cert-a");
  map.remember("10.0.0.3:50001", "cert-b");
  EXPECT_EQ(map.find("10.0.0.2:50000"), "cert-a");
  EXPECT_EQ(map.find("10.0.0.3:50001"), "cert-b");

  // A new connection on the same address and port handshakes again and replaces the entry.
  map.remember("10.0.0.2:50000", "cert-c");
  EXPECT_EQ(map.find("10.0.0.2:50000"), "cert-c");

  // The oldest entry goes when the map is full.
  map.remember("10.0.0.4:50002", "cert-d");
  EXPECT_EQ(map.find("10.0.0.3:50001"), "");
  EXPECT_EQ(map.find("10.0.0.2:50000"), "cert-c");
  EXPECT_EQ(map.find("10.0.0.4:50002"), "cert-d");

  actions::peer_map_t tiny {0};
  tiny.remember("a", "1");
  tiny.remember("b", "2");
  EXPECT_EQ(tiny.find("a"), "");
  EXPECT_EQ(tiny.find("b"), "2");
}

TEST(GameLinkActionsPeersTest, GlobalPeerMapAndKeys) {
  EXPECT_EQ(actions::peer_key("192.168.1.5", 51234), "192.168.1.5:51234");
  EXPECT_EQ(actions::peer_key("::1", 1), "::1:1");
  actions::peer_verified(actions::peer_key("192.0.2.7", 40000), "cert-x");
  EXPECT_EQ(actions::peer_cert(actions::peer_key("192.0.2.7", 40000)), "cert-x");
  EXPECT_EQ(actions::peer_cert(actions::peer_key("192.0.2.7", 40001)), "");
}

TEST(GameLinkActionsStreamsTest, TracksOneEntryPerRunningStream) {
  const auto before = actions::stream_clients().size();
  actions::stream_client_started("cert-tv");
  actions::stream_client_started("cert-tv");
  actions::stream_client_started("cert-phone");
  EXPECT_EQ(actions::stream_clients().size(), before + 3);
  actions::stream_client_stopped("cert-tv");
  actions::stream_client_stopped("cert-unknown");
  EXPECT_EQ(actions::stream_clients().size(), before + 2);
  actions::stream_client_stopped("cert-tv");
  actions::stream_client_stopped("cert-phone");
  EXPECT_EQ(actions::stream_clients().size(), before);
}

TEST(GameLinkActionsStreamsTest, SplitsTheRequestersOwnStreamsFromOtherClients) {
  const std::vector<std::string> certs {"cert-tv", "cert-phone", "cert-tv"};
  const auto phone = actions::split_stream_clients(certs, "cert-phone");
  EXPECT_EQ(phone.own, 1u);
  EXPECT_EQ(phone.others, (std::vector<std::string> {"cert-tv", "cert-tv"}));

  const auto tv = actions::split_stream_clients(certs, "cert-tv");
  EXPECT_EQ(tv.own, 2u);
  EXPECT_EQ(tv.others, (std::vector<std::string> {"cert-phone"}));

  // An unknown requester has no streams of its own.
  const auto unknown = actions::split_stream_clients(certs, "");
  EXPECT_EQ(unknown.own, 0u);
  EXPECT_EQ(unknown.others, certs);
  EXPECT_TRUE(actions::split_stream_clients({}, "cert-tv").others.empty());
}

TEST(GameLinkActionsStreamsTest, FilesAStreamUnderItsOwnConnectionsCertificate) {
  // The iPhone's /resume, handled after the Apple TV's handshake made the TV's certificate the last verified one.
  EXPECT_EQ(actions::stream_cert("cert-phone", "cert-tv"), "cert-phone");
  EXPECT_EQ(actions::stream_cert("cert-tv", "cert-tv"), "cert-tv");
  // A connection the peer map does not know keeps upstream's choice.
  EXPECT_EQ(actions::stream_cert("", "cert-tv"), "cert-tv");
}

TEST(GameLinkActionsStreamsTest, TakeOverCodeReachesTheClientAsANegativeErrorCode) {
  EXPECT_EQ(actions::take_over_termination_code, 0x80474C01u);
  // moonlight-common-c passes unknown codes through unchanged; the client sees this int.
  EXPECT_EQ(static_cast<std::int32_t>(actions::take_over_termination_code), -2142811135);
}

TEST(GameLinkActionsStreamsTest, RtspStreamControlEndsNothingWithoutSessions) {
  actions::rtsp_stream_control_t control;
  EXPECT_EQ(control.end_all(actions::take_over_termination_code), 0u);
}

TEST(GameLinkActionsProcessTest, ClassifiesSteamAndProtectedExecutables) {
  EXPECT_TRUE(actions::is_steam_image("steam.exe"));
  EXPECT_TRUE(actions::is_steam_image("C:\\Program Files (x86)\\Steam\\STEAM.EXE"));
  EXPECT_TRUE(actions::is_steam_image("C:/Steam/bin/cef/steamwebhelper.exe"));
  EXPECT_TRUE(actions::is_steam_image("GameOverlayUI64.exe"));
  EXPECT_FALSE(actions::is_steam_image("steamapps\\common\\Game\\game.exe"));
  EXPECT_TRUE(actions::is_protected_image("steamservice.exe"));
  EXPECT_TRUE(actions::is_protected_image("C:\\Windows\\explorer.exe"));
  EXPECT_TRUE(actions::is_protected_image("gamelink.exe"));
  EXPECT_FALSE(actions::is_protected_image("GTA5_Enhanced.exe"));
}

TEST(GameLinkActionsProcessTest, SelectsWhatSteamStartedButNotSteamItself) {
  EXPECT_EQ(pids(actions::select_game(steam_with_game(), 0, 4242, 1)), (std::vector<std::uint32_t> {2000, 2001}));
}

TEST(GameLinkActionsProcessTest, SelectsGamesInASteamLibraryWhoseLauncherExited) {
  // Rockstar-style: Steam's child exited, so the game's parent link is broken.
  const std::vector snapshot {
    process(1000, 500, "C:\\Steam\\steam.exe", 20),
    process(2001, 1999, "E:\\SteamLibrary\\SteamApps\\Common\\Grand Theft Auto V Enhanced\\GTA5_Enhanced.exe", 31),
    process(2003, 2001, "E:\\SteamLibrary\\steamapps\\common\\Grand Theft Auto V Enhanced\\helper.exe", 32),
    process(2100, 1999, "C:\\Program Files\\Rockstar Games\\Launcher\\Launcher.exe", 33),
  };
  EXPECT_EQ(pids(actions::select_game(snapshot, 0, 4242, 1)), (std::vector<std::uint32_t> {2001, 2003}));
}

TEST(GameLinkActionsProcessTest, AddsTheForegroundFullscreenOwnerAndWhatItStarted) {
  auto snapshot = steam_with_game();
  snapshot.push_back(process(5000, 500, "C:\\Games\\other.exe", 50));
  snapshot.push_back(process(5001, 5000, "C:\\Games\\other_child.exe", 51));
  EXPECT_EQ(pids(actions::select_game(snapshot, 5000, 4242, 1)), (std::vector<std::uint32_t> {2000, 2001, 5000, 5001}));
  // An unknown foreground PID adds nothing.
  EXPECT_EQ(pids(actions::select_game(snapshot, 9999, 4242, 1)), (std::vector<std::uint32_t> {2000, 2001}));
}

TEST(GameLinkActionsProcessTest, NeverSelectsProtectedSelfOrOtherSessionProcesses) {
  const std::vector snapshot {
    process(1000, 500, "steam.exe", 20),
    process(4242, 1000, "C:\\Program Files\\GameLink\\host.exe", 21),
    process(2000, 1000, "C:\\Windows\\explorer.exe", 22),
    process(2001, 2000, "C:\\Games\\under_explorer.exe", 23),
    process(2002, 1000, "C:\\Games\\other_session.exe", 24, 0),
    process(3000, 1, "steam.exe", 25, 2),
    process(3001, 3000, "C:\\Games\\game_of_another_user.exe", 26, 2),
  };
  EXPECT_TRUE(actions::select_game(snapshot, 0, 4242, 1).empty());
  // Explorer as the foreground owner is protected too.
  EXPECT_TRUE(actions::select_game(snapshot, 2000, 4242, 1).empty());
}

TEST(GameLinkActionsProcessTest, DoesNotFollowAReusedParentPid) {
  const std::vector snapshot {
    process(1000, 500, "steam.exe", 50),
    // Its parent PID 1000 belonged to a process that exited; the new steam.exe got the PID later.
    process(2000, 1000, "C:\\Tools\\unrelated.exe", 10),
    process(2001, 2001, "C:\\Tools\\self_parent.exe", 60),
  };
  EXPECT_TRUE(actions::select_game(snapshot, 0, 4242, 1).empty());
}

TEST(GameLinkActionsProcessTest, NullBackendSupportsNothing) {
  actions::null_backend_t backend;
  EXPECT_FALSE(backend.supported());
  EXPECT_TRUE(backend.processes().empty());
  EXPECT_EQ(backend.foreground().pid, 0u);
  EXPECT_EQ(backend.steam_app().id, 0u);
  EXPECT_EQ(backend.console_session(), 0u);
  EXPECT_EQ(backend.self_pid(), 0u);
  backend.close({{1, 1}});
  EXPECT_FALSE(backend.running({1, 1}));
  backend.terminate({1, 1});
  EXPECT_FALSE(backend.show_big_picture());
  EXPECT_FALSE(backend.close_foreground_window());
  EXPECT_TRUE(backend.steam_root().empty());
  EXPECT_FALSE(backend.steam_running());
  EXPECT_FALSE(backend.big_picture_in_front());
  EXPECT_FALSE(backend.launch_steam_app(367520));
}

TEST(GameLinkActionsProcessTest, PlatformBackendMatchesPlatformSupport) {
  const auto backend = actions::make_platform_backend();
  ASSERT_NE(backend, nullptr);
#ifdef _WIN32
  EXPECT_TRUE(backend->supported());
#else
  EXPECT_FALSE(backend->supported());
#endif
}

TEST_F(GameLinkActionsTest, QuitClosesTheGameAndBringsBigPictureBack) {
  start_game();
  fake_backend_t backend {desktop_};
  actions::quit_machine_t machine {backend, 10s};
  const auto t0 = actions::quit_machine_t::clock_t::now();

  ASSERT_TRUE(machine.start(t0));
  EXPECT_EQ(machine.state(), actions::quit_state_e::closing);
  EXPECT_EQ(desktop_->closed, (std::vector<std::uint32_t> {2000, 2001}));
  EXPECT_FALSE(machine.start(t0));

  EXPECT_FALSE(machine.tick(t0 + 250ms));
  EXPECT_EQ(machine.state(), actions::quit_state_e::idle);
  EXPECT_EQ(machine.result(), actions::quit_result_e::closed);
  EXPECT_TRUE(desktop_->killed.empty());
  EXPECT_EQ(desktop_->big_picture, 1);
  EXPECT_TRUE(desktop_->alive.contains(1000));
  EXPECT_FALSE(machine.tick(t0 + 500ms));
}

TEST_F(GameLinkActionsTest, QuitKillsAGameThatDoesNotCloseInTime) {
  start_game();
  desktop_->ignore_close = {2001};
  fake_backend_t backend {desktop_};
  actions::quit_machine_t machine {backend, 10s};
  const auto t0 = actions::quit_machine_t::clock_t::now();

  ASSERT_TRUE(machine.start(t0));
  EXPECT_TRUE(machine.tick(t0 + 5s));
  EXPECT_EQ(machine.state(), actions::quit_state_e::closing);

  // A process the game started while closing is caught by the second look.
  {
    std::lock_guard lock {desktop_->mutex};
    desktop_->processes.push_back(process(2005, 2001, "D:\\SteamLibrary\\steamapps\\common\\Game\\crashpad.exe", 40));
    desktop_->alive.insert(2005);
  }
  EXPECT_TRUE(machine.tick(t0 + 10s));
  EXPECT_EQ(machine.state(), actions::quit_state_e::killing);
  EXPECT_EQ(desktop_->killed, (std::vector<std::uint32_t> {2001, 2005}));

  EXPECT_FALSE(machine.tick(t0 + 10250ms));
  EXPECT_EQ(machine.result(), actions::quit_result_e::killed);
  EXPECT_EQ(desktop_->big_picture, 1);
  EXPECT_TRUE(desktop_->alive.contains(1000));
  EXPECT_TRUE(desktop_->alive.contains(1001));
}

TEST_F(GameLinkActionsTest, QuitReportsProcessesThatSurviveBeingKilled) {
  start_game();
  desktop_->ignore_close = {2001};
  desktop_->ignore_kill = {2001};
  fake_backend_t backend {desktop_};
  actions::quit_machine_t machine {backend, 1s, 2s};
  const auto t0 = actions::quit_machine_t::clock_t::now();

  ASSERT_TRUE(machine.start(t0));
  EXPECT_TRUE(machine.tick(t0 + 1s));
  EXPECT_TRUE(machine.tick(t0 + 2s));
  EXPECT_EQ(machine.state(), actions::quit_state_e::killing);
  EXPECT_FALSE(machine.tick(t0 + 3s));
  EXPECT_EQ(machine.result(), actions::quit_result_e::failed);
  EXPECT_EQ(machine.state(), actions::quit_state_e::idle);
  EXPECT_EQ(desktop_->big_picture, 1);
}

TEST_F(GameLinkActionsTest, QuitWithNoGameDoesNothing) {
  {
    std::lock_guard lock {desktop_->mutex};
    desktop_->processes = {process(1000, 500, "steam.exe", 20), process(1001, 1000, "steamwebhelper.exe", 21)};
    desktop_->alive = {1000, 1001};
  }
  fake_backend_t backend {desktop_};
  actions::quit_machine_t machine {backend, 10s};
  ASSERT_TRUE(machine.start(actions::quit_machine_t::clock_t::now()));
  EXPECT_EQ(machine.state(), actions::quit_state_e::idle);
  EXPECT_EQ(machine.result(), actions::quit_result_e::no_game);
  EXPECT_TRUE(desktop_->closed.empty());
  EXPECT_EQ(desktop_->big_picture, 0);
}

TEST_F(GameLinkActionsTest, QuitIncludesTheFullscreenForegroundGameButNotSteamOrTheShell) {
  {
    std::lock_guard lock {desktop_->mutex};
    desktop_->processes = {process(1000, 500, "steam.exe", 20), process(6000, 500, "C:\\Games\\standalone.exe", 60)};
    desktop_->alive = {1000, 6000};
    desktop_->foreground = {6000, false, false, false, "Standalone", "standalone.exe"};
  }
  fake_backend_t backend {desktop_};
  actions::quit_machine_t windowed {backend, 10s};
  ASSERT_TRUE(windowed.start(actions::quit_machine_t::clock_t::now()));
  EXPECT_EQ(windowed.result(), actions::quit_result_e::no_game);

  desktop_->foreground.fullscreen = true;
  actions::quit_machine_t fullscreen {backend, 10s};
  ASSERT_TRUE(fullscreen.start(actions::quit_machine_t::clock_t::now()));
  EXPECT_EQ(desktop_->closed, (std::vector<std::uint32_t> {6000}));
}

TEST_F(GameLinkActionsTest, DisabledServiceAnswersNotFoundAndAllowsNothing) {
  write_permissions(standard_permissions);
  auto service = make_service({false, 10s});
  EXPECT_FALSE(service->enabled());
  EXPECT_EQ(service->permissions(apple_tv_), 0u);
  EXPECT_EQ(service->status(apple_tv_, {}).status_code, 404);
  EXPECT_EQ(service->action(apple_tv_, "sleep"s).status_code, 404);
  EXPECT_EQ(service->action(apple_tv_, std::nullopt).status_code, 404);
  EXPECT_EQ(sleep_->requests, 0);
}

TEST_F(GameLinkActionsTest, UnsupportedPlatformAnswersServiceUnavailable) {
  write_permissions(standard_permissions);
  desktop_->supported = false;
  auto service = make_service();
  EXPECT_FALSE(service->enabled());
  EXPECT_EQ(service->permissions(apple_tv_), 0u);
  const auto answer = service->action(apple_tv_, "sleep"s);
  EXPECT_EQ(answer.status_code, 503);
  EXPECT_NE(answer.body.find("status_code=\"503\""), std::string::npos);
}

TEST_F(GameLinkActionsTest, PermissionsDecideWhatEachClientMayDo) {
  write_permissions(standard_permissions);
  auto service = make_service();
  EXPECT_TRUE(service->enabled());
  EXPECT_EQ(service->permissions(apple_tv_), actions::all_permissions);
  EXPECT_EQ(actions::permission_list(service->permissions(iphone_)), "status,sleep,cancel_sleep");
  EXPECT_EQ(service->permissions(other_), 0u);

  EXPECT_EQ(service->action(iphone_, "focus_steam"s).status_code, 403);
  EXPECT_EQ(service->action(other_, "sleep"s).status_code, 403);
  EXPECT_EQ(service->status(other_, {}).status_code, 403);
  EXPECT_EQ(desktop_->big_picture, 0);
  EXPECT_EQ(sleep_->requests, 0);

  const auto denied = service->action(iphone_, "quit_game"s);
  EXPECT_NE(denied.body.find("not allowed to use quit_game"), std::string::npos);
}

TEST_F(GameLinkActionsTest, BadRequestsGetClearErrors) {
  write_permissions(standard_permissions);
  auto service = make_service();
  EXPECT_EQ(service->action(apple_tv_, std::nullopt).status_code, 400);
  EXPECT_EQ(service->action(apple_tv_, ""s).status_code, 400);
  EXPECT_EQ(service->action(apple_tv_, "reboot"s).status_code, 404);
  EXPECT_EQ(service->action(apple_tv_, "status"s).status_code, 400);
  EXPECT_EQ(service->action(apple_tv_, "steam_library"s).status_code, 400);
  EXPECT_EQ(service->action(apple_tv_, "steam_launch"s).status_code, 400);
}

TEST_F(GameLinkActionsTest, SleepIsScheduledShortlyAndCanBeCancelled) {
  write_permissions(standard_permissions);
  auto service = make_service();

  const auto answer = service->action(iphone_, "sleep"s);
  EXPECT_EQ(answer.status_code, 200);
  EXPECT_NE(answer.body.find("<action>sleep</action>"), std::string::npos);
  EXPECT_NE(answer.body.find("<result>scheduled</result>"), std::string::npos);
  EXPECT_NE(answer.body.find("<sleep_in>3</sleep_in>"), std::string::npos);
  EXPECT_EQ(sleep_->pending, actions::sleep_request_delay);

  const auto cancelled = service->action(iphone_, "cancel_sleep"s);
  EXPECT_NE(cancelled.body.find("<result>cancelled</result>"), std::string::npos);
  EXPECT_FALSE(sleep_->pending);
  const auto nothing = service->action(iphone_, "cancel_sleep"s);
  EXPECT_NE(nothing.body.find("<result>none</result>"), std::string::npos);

  sleep_->accept = false;
  EXPECT_EQ(service->action(iphone_, "sleep"s).status_code, 503);
}

TEST_F(GameLinkActionsTest, FocusSteamAndCloseWindowUseTheBackend) {
  write_permissions(standard_permissions);
  auto service = make_service();

  EXPECT_NE(service->action(apple_tv_, "focus_steam"s).body.find("<result>done</result>"), std::string::npos);
  EXPECT_EQ(desktop_->big_picture, 1);
  desktop_->big_picture_result = false;
  EXPECT_EQ(service->action(apple_tv_, "focus_steam"s).status_code, 500);

  EXPECT_NE(service->action(apple_tv_, "close_window"s).body.find("<result>closed</result>"), std::string::npos);
  EXPECT_EQ(desktop_->close_window, 1);
  desktop_->close_window_result = false;
  EXPECT_EQ(service->action(apple_tv_, "close_window"s).status_code, 409);
}

TEST_F(GameLinkActionsTest, QuitGameRunsInTheBackgroundAndRefusesASecondRun) {
  write_permissions(standard_permissions);
  start_game();
  desktop_->ignore_close = {2001};
  auto service = make_service({true, 1s});

  const auto started = service->action(apple_tv_, "quit_game"s);
  EXPECT_EQ(started.status_code, 200);
  EXPECT_NE(started.body.find("<result>started</result>"), std::string::npos);
  EXPECT_EQ(service->quit_state(), actions::quit_state_e::closing);
  EXPECT_EQ(service->action(apple_tv_, "quit_game"s).status_code, 409);

  ASSERT_TRUE(service->wait_quit_idle(10s));
  EXPECT_EQ(desktop_->killed, (std::vector<std::uint32_t> {2001}));
  const auto status = service->status(apple_tv_, {});
  EXPECT_NE(status.body.find("<quit_state>idle</quit_state>"), std::string::npos);
  EXPECT_NE(status.body.find("<quit_result>killed</quit_result>"), std::string::npos);

  // With the game gone, the next run finds nothing; a game started again is quit again by a new worker.
  const auto nothing = service->action(apple_tv_, "quit_game"s);
  EXPECT_NE(nothing.body.find("<result>no_game</result>"), std::string::npos);
  start_game();
  desktop_->ignore_close.clear();
  EXPECT_NE(service->action(apple_tv_, "quit_game"s).body.find("<result>started</result>"), std::string::npos);
  ASSERT_TRUE(service->wait_quit_idle(10s));
  EXPECT_NE(service->status(apple_tv_, {}).body.find("<quit_result>closed</quit_result>"), std::string::npos);
}

TEST_F(GameLinkActionsTest, DestroyingTheServiceStopsAQuitInProgress) {
  write_permissions(standard_permissions);
  start_game();
  desktop_->ignore_close = {2001};
  auto service = make_service({true, 60s});
  EXPECT_NE(service->action(apple_tv_, "quit_game"s).body.find("<result>started</result>"), std::string::npos);
  EXPECT_FALSE(service->wait_quit_idle(50ms));
  service.reset();
  EXPECT_TRUE(desktop_->killed.empty());
}

TEST_F(GameLinkActionsTest, TakeOverEndsEveryStreamAndTellsTheirClientsWhy) {
  write_permissions(R"({"clients": {"iPhone - GameLink": ["status", "take_over"]}})");
  auto service = make_service();
  streams_->running = 2;

  const auto answer = service->action(iphone_, "take_over"s);
  EXPECT_EQ(answer.status_code, 200);
  EXPECT_NE(answer.body.find("<action>take_over</action>"), std::string::npos);
  EXPECT_NE(answer.body.find("<result>ended</result>"), std::string::npos);
  EXPECT_NE(answer.body.find("<ended>2</ended>"), std::string::npos);
  EXPECT_EQ(streams_->reasons, (std::vector<std::uint32_t> {actions::take_over_termination_code}));

  // Nothing left to end: still a success, so the client can start its stream either way.
  const auto again = service->action(iphone_, "take_over"s);
  EXPECT_EQ(again.status_code, 200);
  EXPECT_NE(again.body.find("<result>none</result>"), std::string::npos);
  EXPECT_NE(again.body.find("<ended>0</ended>"), std::string::npos);
  // The game is left alone.
  EXPECT_TRUE(desktop_->closed.empty());
  EXPECT_TRUE(desktop_->killed.empty());
}

TEST_F(GameLinkActionsTest, TakeOverNeedsItsPermission) {
  write_permissions(standard_permissions);
  auto service = make_service();
  streams_->running = 1;
  EXPECT_EQ(service->action(iphone_, "take_over"s).status_code, 403);
  EXPECT_EQ(service->action(other_, "take_over"s).status_code, 403);
  EXPECT_TRUE(streams_->reasons.empty());
  // "all" includes it.
  EXPECT_EQ(service->action(apple_tv_, "take_over"s).status_code, 200);
  EXPECT_EQ(streams_->reasons.size(), 1u);
}

TEST_F(GameLinkActionsTest, TakeOverWithoutStreamControlEndsNothing) {
  write_permissions(standard_permissions);
  auto service = std::make_unique<actions::service_t>(std::make_unique<fake_backend_t>(desktop_), std::make_unique<fake_sleep_t>(sleep_), permissions_file_, actions::config_t {true, 1s});
  const auto answer = service->action(apple_tv_, "take_over"s);
  EXPECT_EQ(answer.status_code, 200);
  EXPECT_NE(answer.body.find("<result>none</result>"), std::string::npos);
}

TEST_F(GameLinkActionsTest, PointerTurnsMouseModeOnAndOffForTheClientsOwnStreams) {
  auto &registry = gamelink::pointer::registry();
  registry.reset();
  auto service = make_service();
  auto mac = iphone_;
  mac.cert = "MAC CERT";
  registry.stream_started(mac.cert);
  registry.stream_started("APPLE TV CERT");

  // No permissions file: pointer needs no grant.
  const auto on = service->action(mac, "pointer"s, "on"s);
  EXPECT_EQ(on.status_code, 200);
  EXPECT_NE(on.body.find("<action>pointer</action>"), std::string::npos);
  EXPECT_NE(on.body.find("<result>on</result>"), std::string::npos);
  EXPECT_TRUE(gamelink::pointer::accepts(mac.cert));
  EXPECT_FALSE(gamelink::pointer::accepts("APPLE TV CERT"));

  const auto off = service->action(mac, "pointer"s, "off"s);
  EXPECT_EQ(off.status_code, 200);
  EXPECT_NE(off.body.find("<result>off</result>"), std::string::npos);
  EXPECT_FALSE(gamelink::pointer::accepts(mac.cert));
  registry.reset();
}

TEST_F(GameLinkActionsTest, PointerWithoutAStreamAnswersNoneAndChangesNothing) {
  auto &registry = gamelink::pointer::registry();
  registry.reset();
  auto service = make_service();
  auto mac = iphone_;
  mac.cert = "MAC CERT";
  registry.stream_started("APPLE TV CERT");

  const auto answer = service->action(mac, "pointer"s, "on"s);
  EXPECT_EQ(answer.status_code, 200);
  EXPECT_NE(answer.body.find("<result>none</result>"), std::string::npos);
  EXPECT_FALSE(registry.visible());

  // A request whose certificate is unknown has no stream either.
  EXPECT_NE(service->action(iphone_, "pointer"s, "on"s).body.find("<result>none</result>"), std::string::npos);
  registry.reset();
}

TEST_F(GameLinkActionsTest, PointerNeedsAnOnOrOffStateAndTheApi) {
  auto service = make_service();
  EXPECT_EQ(service->action(iphone_, "pointer"s).status_code, 400);
  EXPECT_EQ(service->action(iphone_, "pointer"s, "toggle"s).status_code, 400);
  EXPECT_EQ(make_service({false, 1s})->action(iphone_, "pointer"s, "on"s).status_code, 404);
  {
    std::lock_guard lock {desktop_->mutex};
    desktop_->supported = false;
  }
  EXPECT_EQ(service->action(iphone_, "pointer"s, "on"s).status_code, 503);
}

TEST_F(GameLinkActionsTest, PointerIsEveryClientsWithoutBeingWrittenToTheFile) {
  write_permissions(standard_permissions);
  auto service = make_service();
  EXPECT_EQ(service->permissions(other_), 0u);
  EXPECT_EQ(service->permissions(iphone_) & actions::granted_to_all, 0u);
  EXPECT_EQ(actions::granted_to_all, actions::bit(actions::action_e::pointer));
  EXPECT_EQ(actions::permission_list(service->permissions(other_) | actions::granted_to_all), "pointer");
}

TEST_F(GameLinkActionsTest, StatusCountsTheRequestersOwnStreamApart) {
  write_permissions(standard_permissions);
  auto service = make_service();
  EXPECT_NE(service->status(iphone_, {}).body.find("<own_stream>0</own_stream>"), std::string::npos);

  const auto answer = service->status(iphone_, {"GameLink - Apple TV"}, 1);
  EXPECT_NE(answer.body.find("<clients><client>GameLink - Apple TV</client></clients>"), std::string::npos);
  EXPECT_EQ(answer.body.find("<client>iPhone - GameLink</client>"), std::string::npos);
  EXPECT_NE(answer.body.find("<own_stream>1</own_stream>"), std::string::npos);
}

TEST_F(GameLinkActionsTest, StatusReportsGameSleepQuitAndClients) {
  write_permissions(standard_permissions);
  auto service = make_service();

  auto idle = service->status(iphone_, {});
  EXPECT_EQ(idle.status_code, 200);
  EXPECT_NE(idle.body.find("<game_running>0</game_running>"), std::string::npos);
  EXPECT_NE(idle.body.find("<steam_app_id>0</steam_app_id>"), std::string::npos);
  EXPECT_NE(idle.body.find("<sleep_pending>0</sleep_pending>"), std::string::npos);
  EXPECT_EQ(idle.body.find("<sleep_in>"), std::string::npos);
  EXPECT_NE(idle.body.find("<quit_state>idle</quit_state>"), std::string::npos);
  EXPECT_NE(idle.body.find("<clients"), std::string::npos);
  EXPECT_NE(idle.body.find("<steam_running>0</steam_running>"), std::string::npos);
  EXPECT_NE(idle.body.find("<big_picture>0</big_picture>"), std::string::npos);

  desktop_->app = {3240220, "Grand Theft Auto V Enhanced"};
  desktop_->foreground = {77, true, false, false, "GTA V", "GTA5_Enhanced.exe"};
  desktop_->steam_running = true;
  desktop_->big_picture_in_front = true;
  sleep_->pending = 27s;
  auto busy = service->status(iphone_, {"GameLink - Apple TV", "iPhone - GameLink"});
  EXPECT_NE(busy.body.find("<steam_running>1</steam_running>"), std::string::npos);
  EXPECT_NE(busy.body.find("<big_picture>1</big_picture>"), std::string::npos);
  EXPECT_NE(busy.body.find("<game_running>1</game_running>"), std::string::npos);
  EXPECT_NE(busy.body.find("<steam_app_id>3240220</steam_app_id>"), std::string::npos);
  EXPECT_NE(busy.body.find("<game_name>Grand Theft Auto V Enhanced</game_name>"), std::string::npos);
  EXPECT_NE(busy.body.find("<foreground>GTA V</foreground>"), std::string::npos);
  EXPECT_NE(busy.body.find("<foreground_process>GTA5_Enhanced.exe</foreground_process>"), std::string::npos);
  EXPECT_NE(busy.body.find("<sleep_pending>1</sleep_pending>"), std::string::npos);
  EXPECT_NE(busy.body.find("<sleep_in>27</sleep_in>"), std::string::npos);
  EXPECT_NE(busy.body.find("<client>GameLink - Apple TV</client><client>iPhone - GameLink</client>"), std::string::npos);

  // Without Steam's app, a fullscreen non-Steam window counts as the game and names it.
  desktop_->app = {};
  auto windowed = service->status(iphone_, {});
  EXPECT_NE(windowed.body.find("<game_running>1</game_running>"), std::string::npos);
  EXPECT_NE(windowed.body.find("<game_name>GTA V</game_name>"), std::string::npos);

  desktop_->foreground.steam = true;
  auto steam = service->status(iphone_, {});
  EXPECT_NE(steam.body.find("<game_running>0</game_running>"), std::string::npos);
  EXPECT_NE(steam.body.find("<game_name/>"), std::string::npos);
}

TEST(GameLinkActionsResponseTest, ErrorsCarryTheStatusCodeAndMessage) {
  const auto answer = actions::error_response(403, "nope");
  EXPECT_EQ(answer.status_code, 403);
  EXPECT_NE(answer.body.find("status_code=\"403\""), std::string::npos);
  EXPECT_NE(answer.body.find("status_message=\"nope\""), std::string::npos);
}

TEST_F(GameLinkActionsTest, GlobalPermissionsPathAndReloadFollowInit) {
  const auto original = actions::config;
  EXPECT_EQ(actions::permissions_path(), platf::appdata() / actions::permissions_file_name);
  actions::reload_permissions();  // No service yet: nothing to do.

  actions::config = {true, 10s};
  {
    auto guard = actions::init(permissions_file_);
    EXPECT_EQ(actions::permissions_path(), permissions_file_);
    write_permissions(R"({"clients": {"GameLink - Apple TV": ["close_window"]}})");
    const auto before = actions::allowed_actions(apple_tv_);
    const auto time = std::filesystem::last_write_time(permissions_file_);
    write_permissions(R"({"clients": {"GameLink - Apple TV": ["steam_launch"]}})");
    std::filesystem::last_write_time(permissions_file_, time);
    actions::reload_permissions();
#ifdef _WIN32
    EXPECT_EQ(before, "close_window,pointer");
    EXPECT_EQ(actions::allowed_actions(apple_tv_), "steam_launch,pointer");
#else
    EXPECT_EQ(before, "");
    EXPECT_EQ(actions::allowed_actions(apple_tv_), "");
#endif
  }
  EXPECT_EQ(actions::permissions_path(), platf::appdata() / actions::permissions_file_name);
  actions::config = original;
}

TEST_F(GameLinkActionsTest, GlobalFunctionsNeedInitAndFollowTheConfig) {
  const auto original = actions::config;
  EXPECT_FALSE(actions::enabled());
  EXPECT_EQ(actions::allowed_actions(apple_tv_), "");
  EXPECT_EQ(actions::handle_status(apple_tv_, {}).status_code, 404);
  EXPECT_EQ(actions::handle_action(apple_tv_, "sleep"s).status_code, 404);
  EXPECT_EQ(actions::handle_steam_library(apple_tv_).status_code, 404);
  EXPECT_EQ(actions::handle_steam_art(apple_tv_, "1"s, "icon"s).status_code, 404);
  EXPECT_EQ(actions::handle_steam_launch(apple_tv_, "1"s, false).status_code, 404);
  EXPECT_EQ(actions::handle_steam_open(apple_tv_, "1"s).status_code, 404);

  write_permissions(R"({"clients": {"GameLink - Apple TV": ["status", "close_window"]}})");
  actions::config = {false, 10s};
  {
    auto guard = actions::init(permissions_file_);
    ASSERT_NE(guard, nullptr);
    EXPECT_FALSE(actions::enabled());
    EXPECT_EQ(actions::allowed_actions(apple_tv_), "");
    EXPECT_EQ(actions::handle_action(apple_tv_, "close_window"s).status_code, 404);
  }

  actions::config = {true, 10s};
  {
    auto guard = actions::init(permissions_file_);
#ifdef _WIN32
    EXPECT_TRUE(actions::enabled());
    EXPECT_EQ(actions::allowed_actions(apple_tv_), "status,close_window,pointer");
    EXPECT_EQ(actions::allowed_actions(other_), "pointer");
    // pointer reaches the service; without a stream of its own the client gets "none".
    EXPECT_NE(actions::handle_action(other_, "pointer"s, "on"s).body.find("<result>none</result>"), std::string::npos);
    // Only the status and a refused action: nothing here touches the desktop.
    EXPECT_EQ(actions::handle_action(other_, "close_window"s).status_code, 403);
    EXPECT_EQ(actions::handle_steam_library(other_).status_code, 403);
    EXPECT_EQ(actions::handle_steam_art(other_, "1"s, "icon"s).status_code, 403);
    EXPECT_EQ(actions::handle_steam_launch(other_, "1"s, false).status_code, 403);
    EXPECT_EQ(actions::handle_steam_open(other_, "1"s).status_code, 403);
#else
    EXPECT_EQ(actions::handle_steam_library(apple_tv_).status_code, 503);
    EXPECT_FALSE(actions::enabled());
    EXPECT_EQ(actions::handle_status(apple_tv_, {}).status_code, 503);
#endif
  }
  EXPECT_FALSE(actions::enabled());
  actions::config = original;
}

TEST_F(GameLinkActionsTest, SwitchingLaunchesTheNextGameOnceSteamLetsGoOfTheOld) {
  start_game();
  desktop_->app = {3240220, "Grand Theft Auto V Enhanced"};
  desktop_->app_pid = 2001;
  fake_backend_t backend {desktop_};
  actions::quit_machine_t machine {backend, 10s, 3s, 15s};
  const auto t0 = actions::quit_machine_t::clock_t::now();

  ASSERT_TRUE(machine.start(t0, 367520));
  EXPECT_EQ(machine.launch_app(), 367520u);
  EXPECT_EQ(machine.state(), actions::quit_state_e::closing);
  // The game closed; Steam still reports it for a moment.
  desktop_->app_pid = 0;
  EXPECT_TRUE(machine.tick(t0 + 250ms));
  EXPECT_EQ(machine.state(), actions::quit_state_e::launching);
  EXPECT_EQ(machine.result(), actions::quit_result_e::closed);
  EXPECT_TRUE(machine.tick(t0 + 500ms));
  EXPECT_TRUE(desktop_->launched.empty());

  desktop_->app = {};
  EXPECT_FALSE(machine.tick(t0 + 750ms));
  EXPECT_EQ(machine.state(), actions::quit_state_e::idle);
  EXPECT_EQ(desktop_->launched, (std::vector<std::uint32_t> {367520}));
  EXPECT_EQ(desktop_->big_picture, 0);
  EXPECT_EQ(machine.launch_app(), 0u);
}

TEST_F(GameLinkActionsTest, SwitchingLaunchesAnywayWhenSteamNeverLetsGo) {
  start_game();
  desktop_->app = {3240220, "Grand Theft Auto V Enhanced"};
  fake_backend_t backend {desktop_};
  actions::quit_machine_t machine {backend, 10s, 3s, 15s};
  const auto t0 = actions::quit_machine_t::clock_t::now();

  ASSERT_TRUE(machine.start(t0, 367520));
  EXPECT_TRUE(machine.tick(t0 + 250ms));
  EXPECT_EQ(machine.state(), actions::quit_state_e::launching);
  EXPECT_TRUE(machine.tick(t0 + 10s));
  EXPECT_FALSE(machine.tick(t0 + 16s));
  EXPECT_EQ(desktop_->launched, (std::vector<std::uint32_t> {367520}));

  // A failed launch brings Big Picture back instead.
  start_game();
  desktop_->launch_result = false;
  ASSERT_TRUE(machine.start(t0 + 20s, 367520));
  EXPECT_TRUE(machine.tick(t0 + 40s));
  EXPECT_FALSE(machine.tick(t0 + 60s));
  EXPECT_EQ(machine.state(), actions::quit_state_e::idle);
  EXPECT_EQ(desktop_->big_picture, 1);
}

TEST_F(GameLinkActionsTest, SwitchingWithNoGameLaunchesAtOnceAndAFailedQuitLaunchesNothing) {
  fake_backend_t backend {desktop_};
  actions::quit_machine_t machine {backend, 1s, 1s, 15s};
  const auto t0 = actions::quit_machine_t::clock_t::now();

  ASSERT_TRUE(machine.start(t0, 367520));
  EXPECT_EQ(machine.result(), actions::quit_result_e::no_game);
  EXPECT_EQ(machine.state(), actions::quit_state_e::launching);
  EXPECT_FALSE(machine.tick(t0));
  EXPECT_EQ(desktop_->launched, (std::vector<std::uint32_t> {367520}));

  start_game();
  desktop_->ignore_close = {2001};
  desktop_->ignore_kill = {2001};
  ASSERT_TRUE(machine.start(t0 + 1s, 1817070));
  EXPECT_TRUE(machine.tick(t0 + 2s));
  EXPECT_FALSE(machine.tick(t0 + 4s));
  EXPECT_EQ(machine.result(), actions::quit_result_e::failed);
  EXPECT_EQ(machine.state(), actions::quit_state_e::idle);
  EXPECT_EQ(machine.launch_app(), 0u);
  EXPECT_EQ(desktop_->launched, (std::vector<std::uint32_t> {367520}));
  EXPECT_EQ(desktop_->big_picture, 1);
}

TEST_F(GameLinkActionsTest, SteamLibraryListsInstalledGamesForAllowedClients) {
  write_permissions(standard_permissions);
  auto service = make_service();
  EXPECT_EQ(service->steam_library(iphone_).status_code, 403);
  EXPECT_EQ(service->steam_library(apple_tv_).status_code, 503);  // no Steam folder

  make_steam();
  desktop_->app = {3240220, "Grand Theft Auto V Enhanced"};
  const auto library = service->steam_library(apple_tv_);
  EXPECT_EQ(library.status_code, 200);
  EXPECT_EQ(library.content_type, "application/xml");
  EXPECT_NE(library.body.find("<root status_code=\"200\"><app><id>367520</id><name>Hollow Knight</name><last_played>1795853465</last_played><state>ready</state><running>0</running><art>portrait</art></app>"), std::string::npos) << library.body;
  EXPECT_NE(library.body.find("<app><id>3240220</id><name>Grand Theft Auto V Enhanced</name><last_played>1795846793</last_played><state>update</state><running>1</running><art/></app>"), std::string::npos) << library.body;

  // With Steam's app info cache, games carry the logo position Steam stores for them.
  std::filesystem::copy_file(std::filesystem::path {SUNSHINE_SOURCE_DIR} / "tests" / "fixtures" / "gamelink" / "steam" / "appinfo.vdf", steam_root_ / "appcache" / "appinfo.vdf");
  std::filesystem::create_directories(steam_root_ / "steamapps" / "common" / "RetroArch");
  std::ofstream {steam_root_ / "steamapps" / "appmanifest_1118310.acf"} << R"("AppState" { "appid" "1118310" "name" "RetroArch" "StateFlags" "4" "installdir" "RetroArch" })";
  const auto logos = service->steam_library(apple_tv_);
  EXPECT_NE(logos.body.find("<art>portrait</art><logo_pinned>BottomLeft</logo_pinned><logo_width_pct>50.16704805491991</logo_width_pct><logo_height_pct>95.44072969473842</logo_height_pct></app>"), std::string::npos) << logos.body;
  EXPECT_NE(logos.body.find("<art/><logo_pinned>UpperLeft</logo_pinned><logo_width_pct>36.4</logo_width_pct><logo_height_pct>100</logo_height_pct></app>"), std::string::npos) << logos.body;
  EXPECT_NE(logos.body.find("<name>RetroArch</name><last_played>0</last_played><state>ready</state><running>0</running><art/><logo_pinned>BottomLeft</logo_pinned></app>"), std::string::npos) << logos.body;
}

TEST_F(GameLinkActionsTest, SteamArtServesCachedImages) {
  write_permissions(standard_permissions);
  auto service = make_service();
  EXPECT_EQ(service->steam_art(iphone_, "367520"s, "portrait"s).status_code, 403);
  EXPECT_EQ(service->steam_art(apple_tv_, "367520"s, "portrait"s).status_code, 404);  // no Steam folder
  make_steam();

  const auto image = service->steam_art(apple_tv_, "367520"s, "portrait"s);
  EXPECT_EQ(image.status_code, 200);
  EXPECT_EQ(image.content_type, "image/jpeg");
  EXPECT_EQ(image.body, "JPEGDATA");

  EXPECT_EQ(service->steam_art(apple_tv_, "367520"s, "hero"s).status_code, 404);
  EXPECT_EQ(service->steam_art(apple_tv_, std::nullopt, "hero"s).status_code, 400);
  EXPECT_EQ(service->steam_art(apple_tv_, "..\\367520"s, "hero"s).status_code, 400);
  EXPECT_EQ(service->steam_art(apple_tv_, "367520"s, std::nullopt).status_code, 400);
  EXPECT_EQ(service->steam_art(apple_tv_, "367520"s, "../../steam.exe"s).status_code, 400);
}

TEST_F(GameLinkActionsTest, SteamLaunchStartsInstalledGamesOnly) {
  write_permissions(standard_permissions);
  auto service = make_service();
  EXPECT_EQ(service->steam_launch(iphone_, "367520"s, false).status_code, 403);
  EXPECT_EQ(service->steam_launch(apple_tv_, std::nullopt, false).status_code, 400);
  EXPECT_EQ(service->steam_launch(apple_tv_, "0"s, false).status_code, 400);
  EXPECT_EQ(service->steam_launch(apple_tv_, "367520"s, false).status_code, 503);  // no Steam folder
  make_steam();
  EXPECT_EQ(service->steam_launch(apple_tv_, "1817070"s, false).status_code, 404);

  const auto started = service->steam_launch(apple_tv_, "367520"s, false);
  EXPECT_EQ(started.status_code, 200);
  EXPECT_NE(started.body.find("<action>steam_launch</action><result>started</result><steam_app_id>367520</steam_app_id><game_name>Hollow Knight</game_name>"), std::string::npos) << started.body;
  EXPECT_EQ(desktop_->launched, (std::vector<std::uint32_t> {367520}));

  desktop_->app = {367520, "Hollow Knight"};
  EXPECT_NE(service->steam_launch(apple_tv_, "367520"s, false).body.find("<result>already_running</result>"), std::string::npos);
  EXPECT_EQ(desktop_->launched.size(), 1u);

  desktop_->app = {};
  desktop_->launch_result = false;
  EXPECT_EQ(service->steam_launch(apple_tv_, "367520"s, false).status_code, 500);
}

TEST_F(GameLinkActionsTest, SteamLaunchOverAnotherGameNeedsReplaceAndQuitGame) {
  write_permissions(R"({"clients": {"GameLink - Apple TV": ["all"], "iPhone - GameLink": ["steam_launch"]}})");
  make_steam();
  start_game();
  desktop_->app = {3240220, "Grand Theft Auto V Enhanced"};
  desktop_->app_pid = 2001;
  auto service = make_service({true, 1s});

  const auto refused = service->steam_launch(apple_tv_, "367520"s, false);
  EXPECT_EQ(refused.status_code, 409);
  EXPECT_NE(refused.body.find("status_message=\"Another game is running\""), std::string::npos) << refused.body;
  EXPECT_NE(refused.body.find("<steam_app_id>3240220</steam_app_id><game_name>Grand Theft Auto V Enhanced</game_name>"), std::string::npos);
  EXPECT_EQ(service->steam_launch(iphone_, "367520"s, true).status_code, 403);
  EXPECT_TRUE(desktop_->closed.empty());

  const auto switching = service->steam_launch(apple_tv_, "367520"s, true);
  EXPECT_EQ(switching.status_code, 200);
  EXPECT_NE(switching.body.find("<result>switching</result>"), std::string::npos) << switching.body;
  EXPECT_EQ(service->steam_launch(apple_tv_, "367520"s, true).status_code, 409);
  EXPECT_EQ(service->action(apple_tv_, "quit_game"s).status_code, 409);

  ASSERT_TRUE(service->wait_quit_idle(10s));
  EXPECT_EQ(desktop_->closed, (std::vector<std::uint32_t> {2000, 2001}));
  EXPECT_EQ(desktop_->launched, (std::vector<std::uint32_t> {367520}));
  EXPECT_EQ(desktop_->big_picture, 0);
  EXPECT_NE(service->status(apple_tv_, {}).body.find("<quit_result>closed</quit_result>"), std::string::npos);
}

TEST_F(GameLinkActionsTest, SteamOpenShowsInstalledGamesWhileSteamRuns) {
  write_permissions(R"({"clients": {"GameLink - Apple TV": ["steam_library"], "iPhone - GameLink": ["steam_launch"]}})");
  auto service = make_service();
  EXPECT_EQ(service->steam_open(iphone_, "367520"s).status_code, 403);
  EXPECT_EQ(service->steam_open(other_, "367520"s).status_code, 403);
  EXPECT_EQ(service->steam_open(apple_tv_, std::nullopt).status_code, 400);
  EXPECT_EQ(service->steam_open(apple_tv_, "0"s).status_code, 400);
  EXPECT_EQ(service->steam_open(apple_tv_, "abc"s).status_code, 400);
  EXPECT_EQ(service->steam_open(apple_tv_, "367520"s).status_code, 503);  // no Steam folder
  make_steam();
  EXPECT_EQ(service->steam_open(apple_tv_, "1817070"s).status_code, 404);
  const auto not_running = service->steam_open(apple_tv_, "367520"s);
  EXPECT_EQ(not_running.status_code, 503);
  EXPECT_NE(not_running.body.find("Steam is not running"), std::string::npos) << not_running.body;
  EXPECT_TRUE(desktop_->opened.empty());

  desktop_->steam_running = true;
  desktop_->app = {3240220, "Grand Theft Auto V Enhanced"};  // also over a running game
  const auto opened = service->steam_open(apple_tv_, "367520"s);
  EXPECT_EQ(opened.status_code, 200);
  EXPECT_EQ(opened.content_type, "application/xml");
  EXPECT_NE(opened.body.find("<root status_code=\"200\"><action>steam_open</action><result>opened</result><steam_app_id>367520</steam_app_id></root>"), std::string::npos) << opened.body;
  EXPECT_EQ(desktop_->opened, (std::vector<std::uint32_t> {367520}));
  EXPECT_TRUE(desktop_->launched.empty());

  desktop_->open_result = false;
  EXPECT_EQ(service->steam_open(apple_tv_, "367520"s).status_code, 500);

  auto disabled = make_service({false, 1s});
  EXPECT_EQ(disabled->steam_open(apple_tv_, "367520"s).status_code, 404);
  desktop_->supported = false;
  EXPECT_EQ(service->steam_open(apple_tv_, "367520"s).status_code, 503);
}
