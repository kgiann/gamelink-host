/**
 * @file tests/unit/test_gamelink_virtual_display.cpp
 * @brief Tests for the GameLink virtual display options, mode selection, controller and display device hooks.
 */

// test includes
#include "../tests_common.h"

// standard includes
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// lib includes
#include <display_device/settings_manager_interface.h>
#include <display_device/settings_persistence_interface.h>

// local includes
#include <src/config.h>
#include <src/display_device.h>
#include <src/gamelink/actions.h>
#include <src/gamelink/stream_shell.h>
#include <src/gamelink/virtual_display.h>
#include <src/rtsp.h>

using namespace std::literals;
namespace vd = gamelink::vdisplay;

namespace {
  /**
   * @brief Calls recorded by the fake backend, shared with the test.
   */
  struct calls_t {
    std::atomic<int> create {0};  ///< create() calls.
    std::atomic<int> remove {0};  ///< remove() calls.
    std::mutex mutex;  ///< Guards modes.
    std::vector<vd::mode_t> modes;  ///< Modes passed to create().
    bool create_result = true;  ///< Whether create() succeeds.
    bool remove_result = true;  ///< Value returned by remove().
  };

  /**
   * @brief Device ID the fake backend reports for its display.
   */
  constexpr auto fake_device_id = "{00000000-0000-0000-0000-00000000beef}"sv;

  /**
   * @brief Backend that records calls instead of talking to a driver.
   */
  class fake_backend_t: public vd::backend_t {
  public:
    /**
     * @brief Create a backend that records into @p calls.
     *
     * @param calls Shared call record.
     */
    explicit fake_backend_t(std::shared_ptr<calls_t> calls):
        calls_ {std::move(calls)} {
    }

    std::optional<std::string> create(const vd::mode_t &mode) override {
      ++calls_->create;
      {
        std::lock_guard lock {calls_->mutex};
        calls_->modes.push_back(mode);
      }
      if (!calls_->create_result) {
        return std::nullopt;
      }
      return std::string {fake_device_id};
    }

    bool remove() override {
      ++calls_->remove;
      return calls_->remove_result;
    }

  private:
    std::shared_ptr<calls_t> calls_;  ///< Shared call record.
  };

  /**
   * @brief Fixture with a state file in a temporary folder and a fake backend.
   */
  class GameLinkVirtualDisplayTest: public BaseTest {
  protected:
    void SetUp() override {
      BaseTest::SetUp();
      dir_ = std::filesystem::temp_directory_path() / ("gamelink_vdisplay_test_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
      std::filesystem::create_directories(dir_);
      state_file_ = dir_ / "gamelink_vdisplay.state";
      calls_ = std::make_shared<calls_t>();
      enabled_.enabled = true;
    }

    void TearDown() override {
      std::error_code ec;
      std::filesystem::remove_all(dir_, ec);
      BaseTest::TearDown();
    }

    /**
     * @brief Create a controller on the fake backend.
     *
     * @return The controller.
     */
    std::unique_ptr<vd::controller_t> make_controller() {
      return std::make_unique<vd::controller_t>(std::make_unique<fake_backend_t>(calls_), state_file_);
    }

    std::filesystem::path dir_;  ///< Temporary folder.
    std::filesystem::path state_file_;  ///< State file in that folder.
    std::shared_ptr<calls_t> calls_;  ///< Calls recorded by the fake backend.
    vd::config_t enabled_;  ///< Options with the virtual display on.
  };

  /**
   * @brief A 4K 120 Hz mode, as the Apple TV asks for.
   */
  constexpr vd::mode_t uhd_120 {3840, 2160, 120000};

  /**
   * @brief An iPhone-sized mode.
   */
  constexpr vd::mode_t phone_60 {2556, 1179, 60000};

  /**
   * @brief Wait until a condition holds or a timeout passes.
   *
   * @param condition Condition to poll.
   * @param timeout Longest wait.
   * @return `true` if the condition held in time.
   */
  template<class F>
  bool eventually(F condition, std::chrono::milliseconds timeout = 2s) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
      if (condition()) {
        return true;
      }
      std::this_thread::sleep_for(5ms);
    }
    return condition();
  }
}  // namespace

TEST(GameLinkVirtualDisplayConfigTest, ValueInitialisedOptionsTurnTheDisplayOff) {
  vd::config_t options;
  EXPECT_FALSE(options.enabled);
}

TEST(GameLinkVirtualDisplayConfigTest, HostDefaultIsOnWhereThereIsABackend) {
#ifdef _WIN32
  EXPECT_TRUE(vd::defaults.enabled);
#else
  EXPECT_FALSE(vd::defaults.enabled);
#endif
}

TEST(GameLinkVirtualDisplayConfigTest, ParsesAndConsumesTheOption) {
  config::config_map_t vars {{"gamelink_virtual_display", "enabled"}, {"other", "x"}};
  vd::config_t options;
  vd::apply_config(vars, options);
  EXPECT_TRUE(options.enabled);
  EXPECT_FALSE(vars.contains("gamelink_virtual_display"));
  EXPECT_TRUE(vars.contains("other"));

  config::config_map_t off {{"gamelink_virtual_display", "disabled"}};
  vd::apply_config(off, options);
  EXPECT_FALSE(options.enabled);

  config::config_map_t missing;
  options.enabled = true;
  vd::apply_config(missing, options);
  EXPECT_TRUE(options.enabled);
}

TEST(GameLinkVirtualDisplayConfigTest, SunshineConfigParsingFillsTheGlobalOption) {
  const auto original_apps_file = config::stream.file_apps;
  const auto saved = vd::config;
  const auto apps_file = std::filesystem::temp_directory_path() / "sunshine_test_gamelink_vdisplay_apps.json";  // NOSONAR(cpp:S5443): safe for tests
  {
    std::ofstream {apps_file} << "{}";
  }
  config::stream.file_apps = apps_file.string();

  config::apply_config_for_test("gamelink_virtual_display = on\n");
  EXPECT_TRUE(vd::config.enabled);

  vd::config = saved;
  config::stream.file_apps = original_apps_file;
  std::filesystem::remove(apps_file);
}

TEST(GameLinkVirtualDisplayModeTest, UsesTheClientsRequestedMode) {
  EXPECT_EQ(vd::select_mode(3840, 2160, 120), uhd_120);
  EXPECT_EQ(vd::select_mode(2556, 1179, 60), phone_60);
  EXPECT_EQ(vd::select_mode(1280, 720, 30), (vd::mode_t {1280, 720, 30000}));
}

TEST(GameLinkVirtualDisplayModeTest, TakesLargeFrameRatesAsMillihertz) {
  EXPECT_EQ(vd::select_mode(1920, 1080, 59940).refresh_millihz, 59940u);
  EXPECT_EQ(vd::select_mode(1920, 1080, 1000).refresh_millihz, 1000000u);
  EXPECT_EQ(vd::select_mode(1920, 1080, 1001).refresh_millihz, 1001u);
}

TEST(GameLinkVirtualDisplayModeTest, MissingValuesFallBack) {
  EXPECT_EQ(vd::select_mode(0, 0, 0), vd::fallback_mode);
  EXPECT_EQ(vd::select_mode(1920, 0, 60), vd::fallback_mode);
  EXPECT_EQ(vd::select_mode(-1, 1080, 60), vd::fallback_mode);
  EXPECT_EQ(vd::select_mode(1920, 1080, 0).refresh_millihz, vd::default_refresh_millihz);
  EXPECT_EQ(vd::select_mode(1920, 1080, -5).refresh_millihz, vd::default_refresh_millihz);
}

TEST(GameLinkVirtualDisplayModeTest, ClampsSizesToTheDriverRange) {
  EXPECT_EQ(vd::select_mode(320, 200, 60), (vd::mode_t {vd::min_width, vd::min_height, 60000}));
  EXPECT_EQ(vd::select_mode(10000, 5000, 60), (vd::mode_t {vd::max_width, vd::max_height, 60000}));
}

TEST(GameLinkVirtualDisplayModeTest, DescribesModes) {
  EXPECT_EQ(vd::to_string(uhd_120), "3840x2160@120");
  EXPECT_EQ(vd::to_string({1920, 1080, 59940}), "1920x1080@59.940");
  EXPECT_EQ(vd::to_string({1920, 1080, 60005}), "1920x1080@60.005");
  EXPECT_EQ(vd::to_string({1920, 1080, 60050}), "1920x1080@60.050");
}

TEST(GameLinkVirtualDisplayModeTest, NullBackendCannotCreateDisplays) {
  vd::null_backend_t backend;
  EXPECT_FALSE(backend.create(uhd_120));
  EXPECT_TRUE(backend.remove());
}

TEST_F(GameLinkVirtualDisplayTest, DisabledOptionLeavesEverythingAlone) {
  auto controller = make_controller();
  EXPECT_FALSE(controller->prepare(vd::config_t {}, uhd_120));
  EXPECT_EQ(calls_->create, 0);
  EXPECT_FALSE(controller->active());
  EXPECT_FALSE(std::filesystem::exists(state_file_));
}

TEST_F(GameLinkVirtualDisplayTest, CreatesTheDisplayAtTheRequestedModeWithStateFile) {
  auto controller = make_controller();
  const auto id = controller->prepare(enabled_, uhd_120);
  ASSERT_TRUE(id);
  EXPECT_EQ(*id, fake_device_id);
  EXPECT_EQ(calls_->create, 1);
  EXPECT_EQ(calls_->modes.at(0), uhd_120);
  EXPECT_TRUE(controller->active());
  EXPECT_EQ(controller->mode(), uhd_120);
  EXPECT_TRUE(std::filesystem::exists(state_file_));
}

TEST_F(GameLinkVirtualDisplayTest, KeepsTheDisplayWhenTheModeIsUnchanged) {
  auto controller = make_controller();
  ASSERT_TRUE(controller->prepare(enabled_, uhd_120));
  ASSERT_TRUE(controller->prepare(enabled_, uhd_120));
  EXPECT_EQ(calls_->create, 1);
  EXPECT_EQ(calls_->remove, 0);
}

TEST_F(GameLinkVirtualDisplayTest, RecreatesTheDisplayForAnotherMode) {
  auto controller = make_controller();
  ASSERT_TRUE(controller->prepare(enabled_, uhd_120));
  ASSERT_TRUE(controller->prepare(enabled_, phone_60));
  EXPECT_EQ(calls_->create, 2);
  EXPECT_EQ(calls_->remove, 1);
  EXPECT_EQ(controller->mode(), phone_60);
}

TEST_F(GameLinkVirtualDisplayTest, FailedCreationLeavesNoStateFile) {
  calls_->create_result = false;
  auto controller = make_controller();
  EXPECT_FALSE(controller->prepare(enabled_, uhd_120));
  EXPECT_EQ(calls_->create, 1);
  EXPECT_EQ(calls_->remove, 1);
  EXPECT_FALSE(controller->active());
  EXPECT_FALSE(controller->mode());
  EXPECT_FALSE(std::filesystem::exists(state_file_));
}

TEST_F(GameLinkVirtualDisplayTest, RevertRemovesTheDisplayAndTheStateFile) {
  auto controller = make_controller();
  ASSERT_TRUE(controller->prepare(enabled_, uhd_120));
  controller->revert_requested(1h);
  EXPECT_TRUE(controller->removal_pending());
  EXPECT_TRUE(controller->reverted());
  EXPECT_EQ(calls_->remove, 1);
  EXPECT_FALSE(controller->active());
  EXPECT_FALSE(controller->removal_pending());
  EXPECT_FALSE(std::filesystem::exists(state_file_));
}

TEST_F(GameLinkVirtualDisplayTest, RevertWithoutARequestKeepsTheDisplay) {
  auto controller = make_controller();
  ASSERT_TRUE(controller->prepare(enabled_, uhd_120));
  EXPECT_FALSE(controller->reverted());
  EXPECT_EQ(calls_->remove, 0);
  EXPECT_TRUE(controller->active());
}

TEST_F(GameLinkVirtualDisplayTest, ReconnectBeforeTheRevertKeepsTheDisplay) {
  auto controller = make_controller();
  ASSERT_TRUE(controller->prepare(enabled_, uhd_120));
  controller->revert_requested(1h);
  ASSERT_TRUE(controller->prepare(enabled_, uhd_120));
  EXPECT_FALSE(controller->removal_pending());
  EXPECT_FALSE(controller->reverted());
  EXPECT_EQ(calls_->remove, 0);
  EXPECT_EQ(calls_->create, 1);
}

TEST_F(GameLinkVirtualDisplayTest, RevertRequestWithoutADisplayDoesNothing) {
  auto controller = make_controller();
  controller->revert_requested(1h);
  EXPECT_FALSE(controller->removal_pending());
  EXPECT_FALSE(controller->reverted());
  EXPECT_EQ(calls_->remove, 0);
}

TEST_F(GameLinkVirtualDisplayTest, DeadlineRemovesTheDisplayWhenTheRevertNeverFinishes) {
  auto controller = make_controller();
  ASSERT_TRUE(controller->prepare(enabled_, uhd_120));
  controller->revert_requested(20ms);
  ASSERT_TRUE(eventually([&]() {
    return !controller->active();
  }));
  EXPECT_EQ(calls_->remove, 1);
  EXPECT_FALSE(controller->removal_pending());
  EXPECT_FALSE(std::filesystem::exists(state_file_));
  EXPECT_FALSE(controller->reverted());
}

TEST_F(GameLinkVirtualDisplayTest, FailedRemovalStillReleasesTheDisplay) {
  calls_->remove_result = false;
  auto controller = make_controller();
  ASSERT_TRUE(controller->prepare(enabled_, uhd_120));
  controller->revert_requested(1h);
  EXPECT_TRUE(controller->reverted());
  EXPECT_FALSE(controller->active());
  EXPECT_FALSE(std::filesystem::exists(state_file_));
}

TEST_F(GameLinkVirtualDisplayTest, DestroyingTheControllerRemovesTheDisplay) {
  auto controller = make_controller();
  ASSERT_TRUE(controller->prepare(enabled_, uhd_120));
  controller->revert_requested(1h);
  controller.reset();
  EXPECT_EQ(calls_->remove, 1);
  EXPECT_FALSE(std::filesystem::exists(state_file_));
}

TEST_F(GameLinkVirtualDisplayTest, StartupWithoutAStateFileDoesNothing) {
  auto controller = make_controller();
  controller->startup(1h);
  EXPECT_FALSE(controller->active());
  EXPECT_FALSE(controller->removal_pending());
  controller.reset();
  EXPECT_EQ(calls_->remove, 0);
}

TEST_F(GameLinkVirtualDisplayTest, StartupRemovesADisplayLeftByACrashAfterTheRevert) {
  std::ofstream {state_file_} << "virtual_display\n";
  auto controller = make_controller();
  controller->startup(1h);
  EXPECT_TRUE(controller->active());
  EXPECT_TRUE(controller->removal_pending());
  EXPECT_EQ(calls_->remove, 0);

  EXPECT_TRUE(controller->reverted());
  EXPECT_EQ(calls_->remove, 1);
  EXPECT_FALSE(std::filesystem::exists(state_file_));
}

TEST_F(GameLinkVirtualDisplayTest, StartupRemovesADisplayLeftByACrashAfterTheDeadline) {
  std::ofstream {state_file_} << "virtual_display\n";
  auto controller = make_controller();
  controller->startup(20ms);
  ASSERT_TRUE(eventually([&]() {
    return !controller->active();
  }));
  EXPECT_EQ(calls_->remove, 1);
  EXPECT_FALSE(std::filesystem::exists(state_file_));
}

TEST(GameLinkVirtualDisplayFeaturesTest, AdvertisedWhenEnabledOnASupportedPlatform) {
  const auto saved_shell = gamelink::shell::config;
  const auto saved = vd::config;
  const auto saved_actions = gamelink::actions::config;
  gamelink::shell::config = {};
  gamelink::actions::config = {};
  vd::config.enabled = true;
  EXPECT_EQ(gamelink::shell::features(), gamelink::shell::platform_supported() ? "virtual_display"s : ""s);
  gamelink::shell::config.hide_cursor = true;
  EXPECT_EQ(gamelink::shell::features(), gamelink::shell::platform_supported() ? "cursor,virtual_display"s : "cursor"s);
  vd::config.enabled = false;
  EXPECT_EQ(gamelink::shell::features(), "cursor"s);
  gamelink::shell::config = saved_shell;
  vd::config = saved;
  gamelink::actions::config = saved_actions;
}

namespace {
  /**
   * @brief Settings manager that records what the display device layer applies and reverts.
   */
  class recording_settings_manager_t: public display_device::SettingsManagerInterface {
  public:
    /**
     * @brief Remember the persistence object, cleared on a successful revert.
     *
     * @param persistence Persistence object watched by the revert loop.
     * @param revert_ok Whether reverts succeed.
     */
    recording_settings_manager_t(std::shared_ptr<display_device::SettingsPersistenceInterface> persistence, bool revert_ok):
        persistence_ {std::move(persistence)},
        revert_ok_ {revert_ok} {
    }

    [[nodiscard]] display_device::EnumeratedDeviceList enumAvailableDevices() const override {
      // The revert loop skips while the device list equals its first (empty) snapshot, so report one display.
      return {{.m_device_id = "panel", .m_friendly_name = "Panel"}};
    }

    [[nodiscard]] std::string getDisplayName(const std::string &device_id) const override {
      return device_id;
    }

    [[nodiscard]] ApplyResult applySettings(const display_device::SingleDisplayConfiguration &config) override {
      std::lock_guard lock {mutex_};
      applied_device_ids_.push_back(config.m_device_id);
      return ApplyResult::Ok;
    }

    [[nodiscard]] RevertResult revertSettings() override {
      std::lock_guard lock {mutex_};
      ++reverts_;
      if (!revert_ok_) {
        return RevertResult::ApiTemporarilyUnavailable;
      }
      std::ignore = persistence_->clear();
      return RevertResult::Ok;
    }

    [[nodiscard]] bool resetPersistence() override {
      return persistence_->clear();
    }

    /**
     * @brief Device IDs passed to applySettings().
     *
     * @return The IDs in call order.
     */
    std::vector<std::string> applied_device_ids() const {
      std::lock_guard lock {mutex_};
      return applied_device_ids_;
    }

    /**
     * @brief Number of revertSettings() calls.
     *
     * @return The count.
     */
    int reverts() const {
      std::lock_guard lock {mutex_};
      return reverts_;
    }

  private:
    std::shared_ptr<display_device::SettingsPersistenceInterface> persistence_;  ///< Watched persistence.
    bool revert_ok_;  ///< Whether reverts succeed.
    mutable std::mutex mutex_;  ///< Guards the records.
    std::vector<std::string> applied_device_ids_;  ///< Device IDs applied.
    int reverts_ = 0;  ///< Reverts attempted.
  };

  /**
   * @brief Fixture that installs a recording settings manager and the global virtual display controller.
   */
  class GameLinkVirtualDisplayHookTest: public GameLinkVirtualDisplayTest {
  protected:
    void SetUp() override {
      GameLinkVirtualDisplayTest::SetUp();
      saved_video_ = config::video;
      saved_config_ = vd::config;
      config::video.output_name = "{configured-display}";
      config::video.dd.configuration_option = config::video_t::dd_t::config_option_e::ensure_only_display;
      vd::config.enabled = true;
      display_device::test_set_retry_interval(30ms);
    }

    void TearDown() override {
      guard_.reset();
      display_device::test_reset_display_device();
      config::video = saved_video_;
      vd::config = saved_config_;
      GameLinkVirtualDisplayTest::TearDown();
    }

    /**
     * @brief Install the recording settings manager and the global controller on the fake backend.
     *
     * @param revert_ok Whether reverts succeed.
     */
    void install(bool revert_ok = true) {
      const auto persistence = display_device::test_make_watched_persistence();
      auto manager = std::make_unique<recording_settings_manager_t>(persistence, revert_ok);
      manager_ = manager.get();
      display_device::test_install_settings_manager(std::move(manager), persistence);
      guard_ = vd::init(state_file_, std::make_unique<fake_backend_t>(calls_));
    }

    /**
     * @brief A launch session asking for @p mode.
     *
     * @param mode Requested mode.
     * @return The session.
     */
    static rtsp_stream::launch_session_t session(const vd::mode_t &mode) {
      rtsp_stream::launch_session_t result {};
      result.width = static_cast<int>(mode.width);
      result.height = static_cast<int>(mode.height);
      result.fps = static_cast<int>(mode.refresh_millihz / 1000);
      return result;
    }

    config::video_t saved_video_;  ///< Video options before the test.
    vd::config_t saved_config_;  ///< Virtual display options before the test.
    recording_settings_manager_t *manager_ = nullptr;  ///< Installed settings manager.
    std::unique_ptr<platf::deinit_t> guard_;  ///< Global controller guard.
  };
}  // namespace

TEST_F(GameLinkVirtualDisplayHookTest, HooksDoNothingBeforeInit) {
  EXPECT_TRUE(vd::prepare(session(uhd_120)));
  vd::revert_requested();
  vd::reverted();
  EXPECT_EQ(calls_->create, 0);
  EXPECT_EQ(config::video.output_name, "{configured-display}");
}

TEST_F(GameLinkVirtualDisplayHookTest, DisabledOptionKeepsTheConfiguredDisplay) {
  vd::config.enabled = false;
  install();
  display_device::configure_display(config::video, session(uhd_120));
  EXPECT_EQ(calls_->create, 0);
  EXPECT_EQ(manager_->applied_device_ids(), std::vector<std::string> {"{configured-display}"});
}

TEST_F(GameLinkVirtualDisplayHookTest, ConfigureCreatesTheDisplayAndAppliesTheLayoutToIt) {
  install();
  display_device::configure_display(config::video, session(uhd_120));
  EXPECT_EQ(calls_->create, 1);
  EXPECT_EQ(calls_->modes.at(0), uhd_120);
  EXPECT_EQ(config::video.output_name, fake_device_id);
  EXPECT_EQ(manager_->applied_device_ids(), std::vector<std::string> {std::string {fake_device_id}});
}

TEST_F(GameLinkVirtualDisplayHookTest, RevertRemovesTheDisplayAfterTheLayoutIsBack) {
  install();
  display_device::configure_display(config::video, session(uhd_120));
  display_device::revert_configuration();
  ASSERT_TRUE(eventually([&]() {
    return calls_->remove == 1;
  }));
  EXPECT_GE(manager_->reverts(), 1);
  EXPECT_EQ(config::video.output_name, "{configured-display}");
  EXPECT_FALSE(std::filesystem::exists(state_file_));
}

TEST_F(GameLinkVirtualDisplayHookTest, UnfinishedRevertKeepsTheDisplayUntilTheDeadline) {
  install(false);
  display_device::configure_display(config::video, session(uhd_120));
  display_device::revert_configuration();
  std::this_thread::sleep_for(100ms);
  EXPECT_GE(manager_->reverts(), 1);
  EXPECT_EQ(calls_->remove, 0);
  EXPECT_EQ(config::video.output_name, fake_device_id);
}

TEST_F(GameLinkVirtualDisplayHookTest, FailedCreationFallsBackToTheConfiguredDisplay) {
  calls_->create_result = false;
  install();
  display_device::configure_display(config::video, session(uhd_120));
  EXPECT_EQ(config::video.output_name, "{configured-display}");
  EXPECT_EQ(manager_->applied_device_ids(), std::vector<std::string> {"{configured-display}"});
}

TEST_F(GameLinkVirtualDisplayHookTest, DisplayDeviceConfigurationOffStillStreamsTheVirtualDisplay) {
  config::video.dd.configuration_option = config::video_t::dd_t::config_option_e::disabled;
  install();
  display_device::configure_display(config::video, session(uhd_120));
  std::this_thread::sleep_for(100ms);
  EXPECT_EQ(calls_->create, 1);
  EXPECT_EQ(calls_->remove, 0);
  EXPECT_EQ(config::video.output_name, fake_device_id);
  EXPECT_TRUE(manager_->applied_device_ids().empty());
}

TEST_F(GameLinkVirtualDisplayHookTest, ShutdownRemovesTheDisplayAndRestoresTheOutputName) {
  install();
  display_device::configure_display(config::video, session(uhd_120));
  guard_.reset();
  EXPECT_EQ(calls_->remove, 1);
  EXPECT_EQ(config::video.output_name, "{configured-display}");
}
