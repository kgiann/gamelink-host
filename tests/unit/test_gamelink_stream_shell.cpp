/**
 * @file tests/unit/test_gamelink_stream_shell.cpp
 * @brief Tests for the GameLink stream shell options, controller state machine and sleep grace timer.
 */

// test includes
#include "../tests_common.h"

// standard includes
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <thread>

// local includes
#include <src/config.h>
#include <src/gamelink/actions.h>
#include <src/gamelink/stream_shell.h>
#include <src/gamelink/virtual_display.h>
#include <src/globals.h>

using namespace std::literals;

namespace {
  /**
   * @brief Counters shared between a test and the fake backend it hands to a controller.
   */
  struct calls_t {
    std::atomic<int> hide {0};  ///< hide_taskbar() calls.
    std::atomic<int> show {0};  ///< show_taskbar() calls.
    std::atomic<int> hide_cursor {0};  ///< hide_system_cursor() calls.
    std::atomic<int> show_cursor {0};  ///< show_system_cursor(false) calls.
    std::atomic<int> show_cursor_after_crash {0};  ///< show_system_cursor(true) calls.
    std::atomic<int> focus {0};  ///< focus_steam() calls.
    std::atomic<int> focus_without_restart {0};  ///< focus_steam(false) calls, for direct launches.
    std::atomic<int> stop_focus {0};  ///< stop_focus() calls.
    std::atomic<int> start_watchdog {0};  ///< start_focus_watchdog() calls.
    std::atomic<int> stop_watchdog {0};  ///< stop_focus_watchdog() calls.
    std::atomic<int> sleep {0};  ///< sleep() calls.
    bool hide_result = true;  ///< Value returned by hide_taskbar().
    bool hide_cursor_result = true;  ///< Value returned by hide_system_cursor().
    bool sleep_result = true;  ///< Value returned by sleep().
  };

  /**
   * @brief Backend that records calls instead of touching the desktop.
   */
  class fake_backend_t: public gamelink::shell::backend_t {
  public:
    /**
     * @brief Create a backend that records into @p calls.
     *
     * @param calls Shared counters.
     */
    explicit fake_backend_t(std::shared_ptr<calls_t> calls):
        calls_ {std::move(calls)} {
    }

    bool hide_taskbar() override {
      ++calls_->hide;
      return calls_->hide_result;
    }

    void show_taskbar() override {
      ++calls_->show;
    }

    bool hide_system_cursor() override {
      ++calls_->hide_cursor;
      return calls_->hide_cursor_result;
    }

    void show_system_cursor(bool after_crash) override {
      ++(after_crash ? calls_->show_cursor_after_crash : calls_->show_cursor);
    }

    void focus_steam(bool restart_big_picture) override {
      ++calls_->focus;
      if (!restart_big_picture) {
        ++calls_->focus_without_restart;
      }
    }

    void stop_focus() override {
      ++calls_->stop_focus;
    }

    void start_focus_watchdog() override {
      ++calls_->start_watchdog;
    }

    void stop_focus_watchdog() override {
      ++calls_->stop_watchdog;
    }

    bool sleep() override {
      ++calls_->sleep;
      return calls_->sleep_result;
    }

  private:
    std::shared_ptr<calls_t> calls_;  ///< Shared counters.
  };

  /**
   * @brief Fixture with a temporary state file, fake backend counters and a restored cursor flag.
   */
  class GameLinkShellTest: public testing::Test {
  protected:
    /**
     * @brief Prepare an empty state file path and remember the cursor flag.
     */
    void SetUp() override {
      state_file_ = std::filesystem::temp_directory_path() / "sunshine_test_gamelink_shell.state";  // NOSONAR(cpp:S5443): safe for tests
      std::filesystem::remove(state_file_);
      saved_cursor_ = display_cursor;
      calls_ = std::make_shared<calls_t>();
    }

    /**
     * @brief Remove the state file and restore the cursor flag.
     */
    void TearDown() override {
      std::filesystem::remove(state_file_);
      display_cursor = saved_cursor_;
    }

    /**
     * @brief Create a controller backed by the fake backend.
     *
     * @return New controller.
     */
    std::unique_ptr<gamelink::shell::controller_t> make_controller() {
      return std::make_unique<gamelink::shell::controller_t>(std::make_unique<fake_backend_t>(calls_), state_file_);
    }

    /**
     * @brief Wait until the fake backend saw a sleep request.
     *
     * @param timeout Longest time to wait.
     * @return `true` if sleep() was called in time.
     */
    bool wait_for_sleep(std::chrono::milliseconds timeout) const {
      const auto deadline = std::chrono::steady_clock::now() + timeout;
      while (calls_->sleep == 0 && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(5ms);
      }
      return calls_->sleep > 0;
    }

    /**
     * @brief Read the state file.
     *
     * @return Its content, or an empty string if it does not exist.
     */
    std::string state() const {
      std::ifstream file {state_file_};
      return {std::istreambuf_iterator<char> {file}, std::istreambuf_iterator<char> {}};
    }

    std::filesystem::path state_file_;  ///< Temporary taskbar state file.
    std::shared_ptr<calls_t> calls_;  ///< Fake backend counters.

  private:
    bool saved_cursor_ = true;  ///< Cursor flag restored after each test.
  };
}  // namespace

TEST(GameLinkShellConfigTest, ValueInitialisedOptionsTurnEveryFeatureOff) {
  const gamelink::shell::config_t options;
  EXPECT_FALSE(options.hide_cursor);
  EXPECT_FALSE(options.hide_taskbar);
  EXPECT_FALSE(options.focus_steam);
  EXPECT_FALSE(options.sleep_on_disconnect);
  EXPECT_EQ(options.sleep_delay, 30s);
  EXPECT_FALSE(options.keep_focus);
}

TEST(GameLinkShellConfigTest, HostDefaultsTurnEveryFeatureOn) {
  constexpr auto &options = gamelink::shell::defaults;
  EXPECT_TRUE(options.hide_cursor);
  EXPECT_TRUE(options.hide_taskbar);
  EXPECT_TRUE(options.focus_steam);
  EXPECT_TRUE(options.sleep_on_disconnect);
  EXPECT_EQ(options.sleep_delay, 30s);
  EXPECT_TRUE(options.keep_focus);
}

TEST(GameLinkShellConfigTest, MissingOptionsKeepTheDefaultsAndDisabledOnesTurnThemOff) {
  auto missing = config::parse_config("encoder = nvenc\n");
  auto options = gamelink::shell::defaults;
  gamelink::shell::apply_config(missing, options);
  EXPECT_TRUE(options.hide_cursor);
  EXPECT_TRUE(options.hide_taskbar);
  EXPECT_TRUE(options.focus_steam);
  EXPECT_TRUE(options.sleep_on_disconnect);
  EXPECT_TRUE(options.keep_focus);

  auto disabled = config::parse_config(
    "gamelink_hide_cursor = disabled\n"
    "gamelink_hide_taskbar = disabled\n"
    "gamelink_focus_steam = disabled\n"
    "gamelink_sleep_on_disconnect = disabled\n"
    "gamelink_keep_focus = disabled\n"
  );
  gamelink::shell::apply_config(disabled, options);
  EXPECT_FALSE(options.hide_cursor);
  EXPECT_FALSE(options.hide_taskbar);
  EXPECT_FALSE(options.focus_steam);
  EXPECT_FALSE(options.sleep_on_disconnect);
  EXPECT_FALSE(options.keep_focus);
  EXPECT_TRUE(disabled.empty());
}

TEST(GameLinkShellConfigTest, ParsesAndConsumesEveryOption) {
  auto vars = config::parse_config(
    "gamelink_hide_cursor = enabled\n"
    "gamelink_hide_taskbar = true\n"
    "gamelink_focus_steam = on\n"
    "gamelink_sleep_on_disconnect = YES\n"
    "gamelink_sleep_delay = 45\n"
    "gamelink_keep_focus = enabled\n"
    "encoder = nvenc\n"
  );
  gamelink::shell::config_t options;
  gamelink::shell::apply_config(vars, options);

  EXPECT_TRUE(options.hide_cursor);
  EXPECT_TRUE(options.hide_taskbar);
  EXPECT_TRUE(options.focus_steam);
  EXPECT_TRUE(options.sleep_on_disconnect);
  EXPECT_EQ(options.sleep_delay, 45s);
  EXPECT_TRUE(options.keep_focus);
  ASSERT_EQ(vars.size(), 1);
  EXPECT_TRUE(vars.contains("encoder"sv));
}

TEST(GameLinkShellConfigTest, DisabledValuesTurnOptionsOff) {
  auto vars = config::parse_config(
    "gamelink_hide_cursor = disabled\n"
    "gamelink_hide_taskbar = false\n"
    "gamelink_focus_steam = off\n"
    "gamelink_sleep_on_disconnect = 0\n"
  );
  gamelink::shell::config_t options {true, true, true, true, 10s};
  gamelink::shell::apply_config(vars, options);

  EXPECT_FALSE(options.hide_cursor);
  EXPECT_FALSE(options.hide_taskbar);
  EXPECT_FALSE(options.focus_steam);
  EXPECT_FALSE(options.sleep_on_disconnect);
  EXPECT_EQ(options.sleep_delay, 10s);
  EXPECT_TRUE(vars.empty());
}

TEST(GameLinkShellConfigTest, RejectsInvalidSleepDelays) {
  for (const auto *value : {"-1", "3601", "abc", "12s"}) {
    auto vars = config::parse_config(std::string {"gamelink_sleep_delay = "} + value + "\n");
    gamelink::shell::config_t options;
    gamelink::shell::apply_config(vars, options);
    EXPECT_EQ(options.sleep_delay, 30s) << value;
    EXPECT_TRUE(vars.empty()) << value;
  }

  auto vars = config::parse_config("gamelink_sleep_delay = 0\n");
  gamelink::shell::config_t options;
  gamelink::shell::apply_config(vars, options);
  EXPECT_EQ(options.sleep_delay, 0s);
}

TEST(GameLinkShellConfigTest, SunshineConfigParsingFillsTheGlobalOptions) {
  const auto original_apps_file = config::stream.file_apps;
  const auto original_options = gamelink::shell::config;
  const auto apps_file = std::filesystem::temp_directory_path() / "sunshine_test_gamelink_apps.json";  // NOSONAR(cpp:S5443): safe for tests
  {
    std::ofstream {apps_file} << "{}";
  }
  config::stream.file_apps = apps_file.string();

  config::apply_config_for_test("gamelink_hide_cursor = enabled\ngamelink_sleep_delay = 5\n");
  EXPECT_TRUE(gamelink::shell::config.hide_cursor);
  EXPECT_EQ(gamelink::shell::config.sleep_delay, 5s);

  gamelink::shell::config = original_options;
  config::stream.file_apps = original_apps_file;
  std::filesystem::remove(apps_file);
}

TEST(GameLinkShellFeaturesTest, ListsEnabledFeaturesSupportedByThePlatform) {
  const gamelink::shell::config_t none;
  EXPECT_EQ(gamelink::shell::features(none, true), "");

  const gamelink::shell::config_t all {true, true, true, true, 30s};
  EXPECT_EQ(gamelink::shell::features(all, true), "cursor,taskbar,steam_focus,sleep");
  EXPECT_EQ(gamelink::shell::features(all, false), "cursor");

  const gamelink::shell::config_t some {false, true, false, true, 30s};
  EXPECT_EQ(gamelink::shell::features(some, true), "taskbar,sleep");

  const gamelink::shell::config_t focus {false, false, true, false, 30s, true};
  EXPECT_EQ(gamelink::shell::features(focus, true), "steam_focus,keep_focus");
  EXPECT_EQ(gamelink::shell::features(focus, false), "");
}

TEST(GameLinkShellFeaturesTest, GlobalFeaturesFollowTheActiveConfig) {
  const auto original_options = gamelink::shell::config;
  const auto original_vdisplay = gamelink::vdisplay::config;
  const auto original_actions = gamelink::actions::config;
  gamelink::shell::config = {true, false, false, false, 30s};
  gamelink::vdisplay::config = {};
  gamelink::actions::config = {};
  EXPECT_EQ(gamelink::shell::features(), "cursor");
  gamelink::shell::config = original_options;
  gamelink::vdisplay::config = original_vdisplay;
  gamelink::actions::config = original_actions;
}

TEST(GameLinkShellFeaturesTest, GlobalFeaturesListTheActionsApiAndSteamWhenEnabled) {
  const auto original_options = gamelink::shell::config;
  const auto original_actions = gamelink::actions::config;
  const auto original_vdisplay = gamelink::vdisplay::config;
  gamelink::shell::config = {true, false, false, false, 30s};
  gamelink::actions::config.enabled = true;
  gamelink::vdisplay::config = {};
#ifdef _WIN32
  EXPECT_EQ(gamelink::shell::features(), "cursor,actions,steam");
  gamelink::shell::config = {};
  EXPECT_EQ(gamelink::shell::features(), "actions,steam");
#else
  EXPECT_EQ(gamelink::shell::features(), "cursor");
#endif
  gamelink::actions::config = original_actions;
  gamelink::vdisplay::config = original_vdisplay;
  gamelink::shell::config = original_options;
}

TEST(GameLinkShellFeaturesTest, NullBackendDoesNothing) {
  gamelink::shell::null_backend_t backend;
  EXPECT_FALSE(backend.hide_taskbar());
  EXPECT_FALSE(backend.hide_system_cursor());
  backend.show_system_cursor(false);
  EXPECT_FALSE(backend.sleep());
  backend.show_taskbar();
  backend.focus_steam(true);
  backend.stop_focus();
  backend.start_focus_watchdog();
  backend.stop_focus_watchdog();
}

TEST(GameLinkShellFeaturesTest, PlatformBackendMatchesPlatformSupport) {
  const auto backend = gamelink::shell::make_platform_backend();
  ASSERT_NE(backend, nullptr);
#ifdef _WIN32
  EXPECT_TRUE(gamelink::shell::platform_supported());
#else
  EXPECT_FALSE(gamelink::shell::platform_supported());
#endif
}

TEST_F(GameLinkShellTest, DisabledOptionsLeaveEverythingAlone) {
  auto controller = make_controller();
  display_cursor = true;
  const gamelink::shell::config_t options;

  controller->startup(options);
  controller->stream_started(options);
  EXPECT_TRUE(display_cursor);
  controller->stream_stopped(options);
  controller.reset();

  EXPECT_EQ(calls_->hide, 0);
  EXPECT_EQ(calls_->show, 0);
  EXPECT_EQ(calls_->focus, 0);
  EXPECT_EQ(calls_->sleep, 0);
  EXPECT_FALSE(std::filesystem::exists(state_file_));
}

TEST_F(GameLinkShellTest, CursorIsHiddenWhileStreamingAndRestoredAfterwards) {
  auto controller = make_controller();
  const gamelink::shell::config_t options {.hide_cursor = true};

  display_cursor = true;
  controller->stream_started(options);
  EXPECT_FALSE(display_cursor);
  controller->stream_stopped(options);
  EXPECT_TRUE(display_cursor);

  // A cursor that was already off stays off.
  display_cursor = false;
  controller->stream_started(options);
  controller->stream_stopped(options);
  EXPECT_FALSE(display_cursor);
}

TEST_F(GameLinkShellTest, CursorOptionBlanksTheSystemCursorsWithStateFile) {
  auto controller = make_controller();
  const gamelink::shell::config_t options {.hide_cursor = true};

  controller->stream_started(options);
  EXPECT_EQ(calls_->hide_cursor, 1);
  EXPECT_TRUE(controller->system_cursor_hidden());
  EXPECT_EQ(state(), "system_cursor\n");

  controller->stream_stopped(options);
  EXPECT_EQ(calls_->show_cursor, 1);
  EXPECT_EQ(calls_->show_cursor_after_crash, 0);
  EXPECT_FALSE(controller->system_cursor_hidden());
  EXPECT_FALSE(std::filesystem::exists(state_file_));
}

TEST_F(GameLinkShellTest, FailedSystemCursorHideStillHidesTheCursorFromTheStream) {
  calls_->hide_cursor_result = false;
  auto controller = make_controller();
  display_cursor = true;
  controller->stream_started({.hide_cursor = true});
  EXPECT_FALSE(display_cursor);
  EXPECT_FALSE(controller->system_cursor_hidden());
  EXPECT_FALSE(std::filesystem::exists(state_file_));
  controller->stream_stopped({.hide_cursor = true});
  EXPECT_EQ(calls_->show_cursor, 0);
  EXPECT_TRUE(display_cursor);
}

TEST_F(GameLinkShellTest, StateFileListsEverythingHiddenUntilItIsRestored) {
  auto controller = make_controller();
  const gamelink::shell::config_t options {.hide_cursor = true, .hide_taskbar = true};
  controller->stream_started(options);
  EXPECT_EQ(state(), "taskbar\nsystem_cursor\n");
  controller.reset();
  EXPECT_EQ(calls_->show, 1);
  EXPECT_EQ(calls_->show_cursor, 1);
  EXPECT_FALSE(std::filesystem::exists(state_file_));
}

TEST_F(GameLinkShellTest, StartupRestoresSystemCursorsLeftHiddenByACrash) {
  {
    std::ofstream {state_file_} << "system_cursor\n";
  }
  auto controller = make_controller();
  controller->startup({});
  EXPECT_EQ(calls_->show_cursor_after_crash, 1);
  EXPECT_EQ(calls_->show, 0);
  EXPECT_FALSE(std::filesystem::exists(state_file_));
}

TEST_F(GameLinkShellTest, StartupLeavesTheCursorSchemeAloneWithoutAStateFile) {
  auto controller = make_controller();
  controller->startup({.hide_cursor = true});
  EXPECT_EQ(calls_->show_cursor_after_crash, 0);
  EXPECT_EQ(calls_->show_cursor, 0);
}

TEST_F(GameLinkShellTest, CursorIsRestoredWhenTheControllerIsDestroyedMidStream) {
  auto controller = make_controller();
  display_cursor = true;
  controller->stream_started({.hide_cursor = true});
  controller.reset();
  EXPECT_TRUE(display_cursor);
}

TEST_F(GameLinkShellTest, MouseModeShowsTheCursorAndPutsTheSystemCursorsBack) {
  auto controller = make_controller();
  const gamelink::shell::config_t options {.hide_cursor = true};
  controller->stream_started(options);
  EXPECT_FALSE(display_cursor);
  EXPECT_FALSE(controller->pointer_shown());

  controller->set_pointer_visible(true);
  EXPECT_TRUE(display_cursor);
  EXPECT_TRUE(controller->pointer_shown());
  EXPECT_EQ(calls_->show_cursor, 1);
  EXPECT_FALSE(controller->system_cursor_hidden());
  EXPECT_FALSE(std::filesystem::exists(state_file_));

  // Asking again changes nothing.
  controller->set_pointer_visible(true);
  EXPECT_EQ(calls_->show_cursor, 1);
}

TEST_F(GameLinkShellTest, MouseModeOffHidesTheCursorAgainWithStateFile) {
  auto controller = make_controller();
  const gamelink::shell::config_t options {.hide_cursor = true};
  controller->stream_started(options);
  controller->set_pointer_visible(true);

  controller->set_pointer_visible(false);
  EXPECT_FALSE(display_cursor);
  EXPECT_FALSE(controller->pointer_shown());
  EXPECT_EQ(calls_->hide_cursor, 2);
  EXPECT_TRUE(controller->system_cursor_hidden());
  EXPECT_EQ(state(), "system_cursor\n");

  controller->set_pointer_visible(false);
  EXPECT_EQ(calls_->hide_cursor, 2);
}

TEST_F(GameLinkShellTest, FailedHideAfterMouseModeStillLeavesTheCursorOutOfTheStream) {
  auto controller = make_controller();
  controller->stream_started({.hide_cursor = true});
  controller->set_pointer_visible(true);
  calls_->hide_cursor_result = false;
  controller->set_pointer_visible(false);
  EXPECT_FALSE(display_cursor);
  EXPECT_FALSE(controller->system_cursor_hidden());
  EXPECT_FALSE(std::filesystem::exists(state_file_));
}

TEST_F(GameLinkShellTest, StreamEndWithMouseModeOnRestoresTheCursorOnce) {
  auto controller = make_controller();
  const gamelink::shell::config_t options {.hide_cursor = true};
  display_cursor = true;
  controller->stream_started(options);
  controller->set_pointer_visible(true);
  controller->stream_stopped(options);
  EXPECT_TRUE(display_cursor);
  EXPECT_FALSE(controller->pointer_shown());
  EXPECT_EQ(calls_->show_cursor, 1);

  // The next stream starts hidden again.
  controller->stream_started(options);
  EXPECT_FALSE(display_cursor);
  EXPECT_EQ(calls_->hide_cursor, 2);
}

TEST_F(GameLinkShellTest, MouseModeDoesNothingWhileTheShellDoesNotHideTheCursor) {
  auto controller = make_controller();
  display_cursor = true;
  controller->set_pointer_visible(true);
  EXPECT_FALSE(controller->pointer_shown());

  controller->stream_started({});
  controller->set_pointer_visible(true);
  controller->set_pointer_visible(false);
  EXPECT_TRUE(display_cursor);
  EXPECT_FALSE(controller->pointer_shown());
  EXPECT_EQ(calls_->hide_cursor, 0);
  EXPECT_EQ(calls_->show_cursor, 0);
}

TEST_F(GameLinkShellTest, GlobalMouseModeHookNeedsInit) {
  display_cursor = false;
  gamelink::shell::set_pointer_visible(true);
  EXPECT_FALSE(display_cursor);

  // With a controller but no stream the cursor is not the shell's to show.
  auto guard = gamelink::shell::init(state_file_);
  ASSERT_NE(guard, nullptr);
  gamelink::shell::set_pointer_visible(true);
  EXPECT_FALSE(display_cursor);
}

TEST_F(GameLinkShellTest, TaskbarHiddenWhileStreamingWithStateFile) {
  auto controller = make_controller();
  const gamelink::shell::config_t options {.hide_taskbar = true};

  controller->stream_started(options);
  EXPECT_EQ(calls_->hide, 1);
  EXPECT_TRUE(controller->taskbar_hidden());
  EXPECT_TRUE(std::filesystem::exists(state_file_));

  // A second start while already hidden does not hide again.
  controller->stream_started(options);
  EXPECT_EQ(calls_->hide, 1);

  controller->stream_stopped(options);
  EXPECT_EQ(calls_->show, 1);
  EXPECT_FALSE(controller->taskbar_hidden());
  EXPECT_FALSE(std::filesystem::exists(state_file_));

  // Stopping again does not show again.
  controller->stream_stopped(options);
  EXPECT_EQ(calls_->show, 1);
}

TEST_F(GameLinkShellTest, FailedTaskbarHideLeavesNoStateFile) {
  calls_->hide_result = false;
  auto controller = make_controller();
  controller->stream_started({.hide_taskbar = true});
  EXPECT_FALSE(controller->taskbar_hidden());
  EXPECT_FALSE(std::filesystem::exists(state_file_));
  controller->stream_stopped({.hide_taskbar = true});
  EXPECT_EQ(calls_->show, 0);
}

TEST_F(GameLinkShellTest, TaskbarRestoredWhenTheControllerIsDestroyedMidStream) {
  auto controller = make_controller();
  controller->stream_started({.hide_taskbar = true});
  controller.reset();
  EXPECT_EQ(calls_->show, 1);
  EXPECT_FALSE(std::filesystem::exists(state_file_));
}

TEST_F(GameLinkShellTest, StartupRestoresTaskbarLeftHiddenByACrash) {
  {
    std::ofstream {state_file_} << "taskbar_hidden\n";
  }
  auto controller = make_controller();
  controller->startup({});
  EXPECT_EQ(calls_->show, 1);
  EXPECT_FALSE(std::filesystem::exists(state_file_));
}

TEST_F(GameLinkShellTest, StartupAlwaysRestoresTaskbarWhenHidingIsEnabled) {
  auto controller = make_controller();
  controller->startup({.hide_taskbar = true});
  EXPECT_EQ(calls_->show, 1);

  auto other = make_controller();
  other->startup({});
  EXPECT_EQ(calls_->show, 1);
}

TEST_F(GameLinkShellTest, SteamFocusRequestedOnStartAndStoppedOnStop) {
  auto controller = make_controller();
  const gamelink::shell::config_t options {.focus_steam = true};
  controller->stream_started(options);
  EXPECT_EQ(calls_->focus, 1);
  const int stops_before = calls_->stop_focus;
  controller->stream_stopped(options);
  EXPECT_EQ(calls_->stop_focus, stops_before + 1);
}

TEST_F(GameLinkShellTest, DirectLaunchSkipsTheBigPictureRestartForTheNextStreamOnly) {
  auto controller = make_controller();
  const gamelink::shell::config_t options {.focus_steam = true};
  EXPECT_FALSE(controller->direct_launch_pending());

  controller->client_connecting(true);
  EXPECT_TRUE(controller->direct_launch_pending());
  controller->stream_started(options);
  EXPECT_EQ(calls_->focus, 1);
  EXPECT_EQ(calls_->focus_without_restart, 1);
  EXPECT_FALSE(controller->direct_launch_pending());
  controller->stream_stopped(options);

  // The next connect without the hint lands in Big Picture again, which is restarted.
  controller->client_connecting();
  controller->stream_started(options);
  EXPECT_EQ(calls_->focus, 2);
  EXPECT_EQ(calls_->focus_without_restart, 1);
  controller->stream_stopped(options);

  // A plain connect after a direct launch request replaces it.
  controller->client_connecting(true);
  controller->client_connecting(false);
  EXPECT_FALSE(controller->direct_launch_pending());
  controller->stream_started(options);
  EXPECT_EQ(calls_->focus_without_restart, 1);
}

TEST_F(GameLinkShellTest, DirectLaunchRequestIsDroppedWhenSteamFocusIsOff) {
  auto controller = make_controller();
  controller->client_connecting(true);
  controller->stream_started({});
  EXPECT_EQ(calls_->focus, 0);
  EXPECT_FALSE(controller->direct_launch_pending());
}

TEST_F(GameLinkShellTest, GlobalDirectLaunchHintReachesTheController) {
  gamelink::shell::client_connecting(true);
  auto guard = gamelink::shell::init(state_file_);
  ASSERT_NE(guard, nullptr);
  gamelink::shell::client_connecting(true);
  gamelink::shell::client_connecting();
}

TEST_F(GameLinkShellTest, GameLaunchStopsTheSteamFocusButNotTheWatchdog) {
  auto controller = make_controller();
  const gamelink::shell::config_t options {.focus_steam = true, .keep_focus = true};
  controller->stream_started(options);
  const int stops_before = calls_->stop_focus;
  controller->game_launching();
  EXPECT_EQ(calls_->stop_focus, stops_before + 1);
  EXPECT_EQ(calls_->stop_watchdog, 0);
  // A launch with no stream, or a second one, only stops the already stopped focus again.
  controller->game_launching();
  EXPECT_EQ(calls_->stop_focus, stops_before + 2);
  EXPECT_EQ(calls_->focus, 1);
}

TEST_F(GameLinkShellTest, GlobalGameLaunchHookNeedsInit) {
  gamelink::shell::game_launching();
  auto guard = gamelink::shell::init(state_file_);
  ASSERT_NE(guard, nullptr);
  gamelink::shell::game_launching();
}

TEST_F(GameLinkShellTest, FocusWatchdogRunsOnlyWhileStreaming) {
  auto controller = make_controller();
  const gamelink::shell::config_t options {.keep_focus = true};

  controller->stream_started(options);
  EXPECT_EQ(calls_->start_watchdog, 1);
  EXPECT_TRUE(controller->focus_watchdog_running());

  // A second start does not start a second watchdog.
  controller->stream_started(options);
  EXPECT_EQ(calls_->start_watchdog, 1);

  controller->stream_stopped(options);
  EXPECT_EQ(calls_->stop_watchdog, 1);
  EXPECT_FALSE(controller->focus_watchdog_running());

  controller->stream_stopped(options);
  EXPECT_EQ(calls_->stop_watchdog, 1);
}

TEST_F(GameLinkShellTest, FocusWatchdogIsOffByDefaultAndStoppedOnDestruction) {
  auto controller = make_controller();
  controller->stream_started({});
  EXPECT_EQ(calls_->start_watchdog, 0);
  controller->stream_started({.keep_focus = true});
  controller.reset();
  EXPECT_EQ(calls_->stop_watchdog, 1);
}

TEST_F(GameLinkShellTest, SleepsAfterTheGraceDelay) {
  auto controller = make_controller();
  controller->stream_started({.sleep_on_disconnect = true});
  controller->stream_stopped({.sleep_on_disconnect = true, .sleep_delay = 0s});
  EXPECT_TRUE(wait_for_sleep(5s));
  EXPECT_EQ(calls_->sleep, 1);
  EXPECT_FALSE(controller->sleep_pending());
}

TEST_F(GameLinkShellTest, FailedSleepIsReportedAndNotRetried) {
  calls_->sleep_result = false;
  auto controller = make_controller();
  controller->stream_stopped({.sleep_on_disconnect = true, .sleep_delay = 0s});
  EXPECT_TRUE(wait_for_sleep(5s));
  controller.reset();
  EXPECT_EQ(calls_->sleep, 1);
}

TEST_F(GameLinkShellTest, ReconnectCancelsThePendingSleep) {
  auto controller = make_controller();
  const gamelink::shell::config_t options {.sleep_on_disconnect = true, .sleep_delay = 60s};
  controller->stream_stopped(options);
  EXPECT_TRUE(controller->sleep_pending());

  controller->stream_started(options);
  EXPECT_FALSE(controller->sleep_pending());
  controller.reset();
  EXPECT_EQ(calls_->sleep, 0);
}

TEST_F(GameLinkShellTest, LaunchOrResumeRequestCancelsThePendingSleep) {
  auto controller = make_controller();
  controller->stream_stopped({.sleep_on_disconnect = true, .sleep_delay = 60s});
  EXPECT_TRUE(controller->sleep_pending());

  // The client's launch/resume request comes before its stream starts; sleep must not fire in between.
  controller->client_connecting();
  EXPECT_FALSE(controller->sleep_pending());
  controller.reset();
  EXPECT_EQ(calls_->sleep, 0);
}

TEST_F(GameLinkShellTest, GlobalLaunchHookCancelsSleepAfterInitOnly) {
  const auto original_options = gamelink::shell::config;
  gamelink::shell::config = {.sleep_on_disconnect = true, .sleep_delay = 60s};
  gamelink::shell::client_connecting();
  {
    auto guard = gamelink::shell::init(state_file_);
    gamelink::shell::stream_stopped();
    gamelink::shell::client_connecting();
    gamelink::shell::stream_stopped();
  }
  gamelink::shell::config = original_options;
}

TEST_F(GameLinkShellTest, AnotherDisconnectRestartsTheGraceTimer) {
  auto controller = make_controller();
  const gamelink::shell::config_t options {.sleep_on_disconnect = true, .sleep_delay = 60s};
  controller->stream_stopped(options);
  controller->stream_stopped(options);
  EXPECT_TRUE(controller->sleep_pending());
  controller.reset();
  EXPECT_EQ(calls_->sleep, 0);
}

TEST_F(GameLinkShellTest, NoSleepWhenTheOptionIsOff) {
  auto controller = make_controller();
  controller->stream_stopped({.sleep_on_disconnect = false, .sleep_delay = 0s});
  EXPECT_FALSE(controller->sleep_pending());
  std::this_thread::sleep_for(50ms);
  EXPECT_EQ(calls_->sleep, 0);
}

TEST_F(GameLinkShellTest, GlobalHooksDoNothingBeforeInitAndUseTheControllerAfterwards) {
  const auto original_options = gamelink::shell::config;
  display_cursor = true;
  gamelink::shell::config = {.hide_cursor = true};

  gamelink::shell::stream_started();
  EXPECT_TRUE(display_cursor);

  {
    auto guard = gamelink::shell::init(state_file_);
    ASSERT_NE(guard, nullptr);
    gamelink::shell::stream_started();
    EXPECT_FALSE(display_cursor);
    gamelink::shell::stream_stopped();
    EXPECT_TRUE(display_cursor);
    gamelink::shell::stream_started();
    EXPECT_FALSE(display_cursor);
  }
  // Destroying the guard reverts what is still applied and detaches the hooks.
  EXPECT_TRUE(display_cursor);
  gamelink::shell::stream_started();
  EXPECT_TRUE(display_cursor);

  gamelink::shell::config = original_options;
}

TEST_F(GameLinkShellTest, RequestedSleepFiresAfterItsDelay) {
  auto controller = make_controller();
  controller->request_sleep(0ms);
  EXPECT_TRUE(wait_for_sleep(5s));
  EXPECT_EQ(calls_->sleep, 1);
  EXPECT_FALSE(controller->sleep_remaining());
}

TEST_F(GameLinkShellTest, RequestedSleepReportsTheTimeLeftAndCanBeCancelled) {
  auto controller = make_controller();
  EXPECT_FALSE(controller->sleep_remaining());
  EXPECT_FALSE(controller->cancel_pending_sleep());

  controller->request_sleep(60s);
  const auto left = controller->sleep_remaining();
  ASSERT_TRUE(left);
  EXPECT_GE(*left, 59s);
  EXPECT_LE(*left, 60s);
  EXPECT_TRUE(controller->sleep_pending());

  EXPECT_TRUE(controller->cancel_pending_sleep());
  EXPECT_FALSE(controller->sleep_remaining());
  EXPECT_FALSE(controller->cancel_pending_sleep());
  controller.reset();
  EXPECT_EQ(calls_->sleep, 0);
}

TEST_F(GameLinkShellTest, RequestedSleepReplacesTheDisconnectGraceAndIsCancelledByAReconnect) {
  auto controller = make_controller();
  controller->stream_stopped({.sleep_on_disconnect = true, .sleep_delay = 600s});
  controller->request_sleep(60s);
  const auto left = controller->sleep_remaining();
  ASSERT_TRUE(left);
  EXPECT_LE(*left, 60s);

  controller->client_connecting();
  EXPECT_FALSE(controller->sleep_remaining());
  controller.reset();
  EXPECT_EQ(calls_->sleep, 0);
}

TEST_F(GameLinkShellTest, GlobalSleepRequestsNeedInit) {
  EXPECT_FALSE(gamelink::shell::request_sleep(60s));
  EXPECT_FALSE(gamelink::shell::cancel_sleep());
  EXPECT_FALSE(gamelink::shell::sleep_remaining());
  {
    auto guard = gamelink::shell::init(state_file_);
    EXPECT_TRUE(gamelink::shell::request_sleep(60s));
    EXPECT_TRUE(gamelink::shell::sleep_remaining());
    EXPECT_TRUE(gamelink::shell::cancel_sleep());
    EXPECT_FALSE(gamelink::shell::sleep_remaining());
  }
  EXPECT_FALSE(gamelink::shell::sleep_remaining());
}
