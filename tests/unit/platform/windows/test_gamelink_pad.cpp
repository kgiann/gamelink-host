/**
 * @file tests/unit/platform/windows/test_gamelink_pad.cpp
 * @brief Tests for the GameLink pad backend, with fake slot operations instead of the driver.
 */

// test includes
#include "../../../tests_common.h"

#ifdef _WIN32
  // standard includes
  #include <array>
  #include <atomic>
  #include <chrono>
  #include <functional>
  #include <memory>
  #include <optional>
  #include <string>
  #include <thread>
  #include <tuple>
  #include <vector>

  // local includes
  #include "src/platform/windows/gamelink_pad.h"
  #include "src/platform/windows/gamelink_pad_device.h"
  #include "src/thread_safe.h"

using namespace std::literals;
namespace pad = gamelink::pad;

namespace {
  /**
   * @brief What the fake slot operations saw and how they behave.
   */
  struct fake_world_t {
    std::array<bool, pad::node_count> exists {true, true, true, true};  ///< Node exists per slot; by default only the Switch Pro nodes.
    std::array<bool, pad::node_count> enabled {};  ///< Node enabled per slot.
    std::array<bool, pad::node_count> open {};  ///< HID handle open per slot.
    std::array<int, pad::node_count> open_attempts_before_success {};  ///< Opens that fail before one succeeds.
    std::array<int, pad::node_count> enable_calls {};  ///< set_enabled(true) calls.
    std::array<int, pad::node_count> disable_calls {};  ///< set_enabled(false) calls.
    std::array<int, pad::node_count> close_calls {};  ///< close() calls.
    std::array<int, pad::node_count> unplug_calls {};  ///< unplug() calls.
    std::array<bool, pad::node_count> unplugged {};  ///< Pad unplugged (node failed) per slot.
    std::array<bool, pad::node_count> veto_disable {};  ///< Make set_enabled(false) fail, as when an application vetoes it.
    bool unplug_works = true;  ///< Whether the driver takes unplug requests.
    std::array<std::vector<pad::host_state_t>, pad::node_count> sent;  ///< States sent per slot.
    std::array<std::optional<pad::feedback_t>, pad::node_count> feedback;  ///< Feedback returned per slot.
    bool fail_send = false;  ///< Make send_state fail.
    std::atomic<int> sends {0};  ///< Successful send_state calls, readable from other threads.
    std::function<void(unsigned)> on_open;  ///< Called inside open(), without the backend lock held.
    std::function<void(unsigned)> on_disable;  ///< Called inside set_enabled(false), without the backend lock held.
    std::array<std::optional<pad::address_t>, pad::node_count> address;  ///< Address value per node, as set_address() left it.
    std::array<std::optional<pad::address_t>, pad::node_count> started_with;  ///< Address value when the node was last enabled.
    std::array<int, pad::node_count> address_calls {};  ///< set_address() calls.
    std::vector<std::tuple<pad::kind_e, pad::address_t, std::string>> steam_names;  ///< set_steam_name() calls.
    std::array<std::string, pad::node_count> windows_name;  ///< Windows name per node, as set_windows_name() left it.
  };

  /**
   * @brief Slot operations backed by a `fake_world_t`.
   */
  class fake_ops_t: public pad::slot_ops_t {
  public:
    /**
     * @brief Bind to a world.
     * @param world The world.
     */
    explicit fake_ops_t(std::shared_ptr<fake_world_t> world):
        world_ {std::move(world)} {
    }

    bool node_exists(unsigned slot) override {
      return world_->exists[slot];
    }

    bool node_enabled(unsigned slot) override {
      return world_->enabled[slot];
    }

    bool set_enabled(unsigned slot, bool enabled) override {
      (enabled ? world_->enable_calls : world_->disable_calls)[slot]++;
      if (!enabled && world_->on_disable) {
        world_->on_disable(slot);
      }
      if (!enabled && world_->veto_disable[slot]) {
        return false;
      }
      if (enabled && world_->enabled[slot]) {
        // As on Windows: enabling a node that is already up does nothing, so an unplugged pad stays gone.
        return true;
      }
      world_->enabled[slot] = enabled;
      world_->unplugged[slot] = false;
      if (enabled) {
        world_->started_with[slot] = world_->address[slot];
      }
      return true;
    }

    bool unplug(unsigned slot) override {
      world_->unplug_calls[slot]++;
      if (!world_->unplug_works || !world_->enabled[slot] || world_->unplugged[slot]) {
        return false;
      }
      world_->unplugged[slot] = true;
      world_->open[slot] = false;
      return true;
    }

    bool open(unsigned slot) override {
      if (world_->on_open) {
        world_->on_open(slot);
      }
      if (!world_->enabled[slot] || world_->unplugged[slot] || world_->open_attempts_before_success[slot]-- > 0) {
        return false;
      }
      world_->open[slot] = true;
      return true;
    }

    void close(unsigned slot) override {
      world_->close_calls[slot]++;
      world_->open[slot] = false;
    }

    bool send_state(unsigned slot, const pad::host_state_t &state) override {
      if (world_->fail_send) {
        return false;
      }
      world_->sent[slot].push_back(state);
      ++world_->sends;
      return true;
    }

    std::optional<pad::feedback_t> read_feedback(unsigned slot) override {
      return world_->feedback[slot];
    }

    bool set_address(unsigned slot, const std::optional<pad::address_t> &address) override {
      world_->address_calls[slot]++;
      world_->address[slot] = address;
      return true;
    }

    void set_windows_name(unsigned slot, const std::string &name) override {
      world_->windows_name[slot] = name;
    }

    void set_steam_name(pad::kind_e kind, const pad::address_t &address, const std::string &name) override {
      world_->steam_names.emplace_back(kind, address, name);
    }

  private:
    std::shared_ptr<fake_world_t> world_;
  };

  /**
   * @brief A backend over a fake world, plus a client feedback queue.
   */
  struct fixture_t {
    std::shared_ptr<fake_world_t> world = std::make_shared<fake_world_t>();  ///< The fake world.
    std::shared_ptr<safe::mail_raw_t> mail = std::make_shared<safe::mail_raw_t>();  ///< Mailbox owning the queues.
    platf::feedback_queue_t queue = mail->queue<platf::gamepad_feedback_msg_t>("gamelink_pad_test");  ///< Client feedback queue.
    std::unique_ptr<pad::backend_t> backend;  ///< The backend under test.

    /**
     * @brief Create the backend without its worker thread.
     */
    void start() {
      backend = std::make_unique<pad::backend_t>(std::make_unique<fake_ops_t>(world), false);
    }

    /**
     * @brief Allocate a gamepad.
     * @param global Global index.
     * @param client Client-relative index.
     * @return The backend's result.
     */
    int alloc(int global, std::uint8_t client = 0) {
      return backend->alloc({global, client}, {LI_CTYPE_NINTENDO, 0, 0}, queue);
    }

    /**
     * @brief Allocate a gamepad the client reports as a given type.
     * @param global Global index.
     * @param type `LI_CTYPE_*`.
     * @return The backend's result.
     */
    int alloc_type(int global, std::uint8_t type) {
      return backend->alloc({global, 0}, {type, 0, 0}, queue);
    }

    /**
     * @brief Allocate a gamepad the client named in its pad table.
     * @param global Global index.
     * @param identity What the client said about the controller.
     * @param type `LI_CTYPE_*`.
     * @return The backend's result.
     */
    int alloc_identified(int global, const pad::identity_t &identity, std::uint8_t type = LI_CTYPE_NINTENDO) {
      return backend->alloc({global, 0}, {type, 0, 0, identity}, queue);
    }

    /**
     * @brief Give every pad kind its nodes, as a current driver install does.
     */
    void all_kinds() {
      world->exists.fill(true);
    }

    /**
     * @brief Pop every queued feedback message.
     * @return The messages.
     */
    std::vector<platf::gamepad_feedback_msg_t> messages() {
      std::vector<platf::gamepad_feedback_msg_t> result;
      while (queue->peek()) {
        if (auto message = queue->pop(0ms)) {
          result.push_back(*message);
        }
      }
      return result;
    }
  };
}  // namespace

/**
 * @brief Slot instance IDs, REG_MULTI_SZ values and instance ID parsing.
 */
TEST(GameLinkPad, DeviceNames) {
  EXPECT_EQ(pad::win::instance_id(2), L"ROOT\\GAMELINKPAD\\0002");
  const auto value = pad::win::multi_sz(L"AB");
  ASSERT_EQ(value.size(), 4u);
  EXPECT_EQ(value[2], L'\0');
  EXPECT_EQ(value[3], L'\0');
  EXPECT_EQ(pad::win::slot_from_instance_id(L"ROOT\\GAMELINKPAD\\0003"), 3u);
  EXPECT_EQ(pad::win::slot_from_instance_id(L"root\\gamelinkpad\\0001"), 1u);
  EXPECT_EQ(pad::win::slot_from_instance_id(L"ROOT\\GAMELINKPAD\\0011"), 11u);
  EXPECT_EQ(pad::win::instance_id(11), L"ROOT\\GAMELINKPAD\\0011");
  EXPECT_FALSE(pad::win::slot_from_instance_id(L"ROOT\\GAMELINKPAD\\0012"));
  EXPECT_FALSE(pad::win::slot_from_instance_id(L"ROOT\\GAMELINKPAD\\00A1"));
  EXPECT_FALSE(pad::win::slot_from_instance_id(L"ROOT\\GAMELINKPAD\\001"));
  EXPECT_FALSE(pad::win::slot_from_instance_id(L"ROOT\\LIBVIRTUALHID\\0000"));
}

/**
 * @brief Xbox nodes carry the ID their HID collection needs for xinputhid; the others only the driver's.
 */
TEST(GameLinkPad, HardwareIdsPerKind) {
  const std::wstring root {L"ROOT\\GAMELINKPAD\0\0", 18};
  EXPECT_EQ(pad::win::hardware_ids(0), root);
  EXPECT_EQ(pad::win::hardware_ids(7), root);
  const std::wstring xbox = std::wstring {L"GAMELINKPAD\\VID_045E&PID_0B13&IG_00"} + L'\0' + root;
  for (unsigned slot = 8; slot < 12; ++slot) {
    EXPECT_EQ(pad::win::hardware_ids(slot), xbox);
  }
}

/**
 * @brief Without pad nodes the backend reports unavailable and refuses gamepads so others take them.
 */
TEST(GameLinkPad, UnavailableWithoutDriver) {
  fixture_t f;
  f.world->exists = {false, false, false, false};
  f.start();
  EXPECT_FALSE(f.backend->available());
  EXPECT_EQ(f.alloc(0), -1);
  EXPECT_FALSE(f.backend->has(0));
}

/**
 * @brief Pads left enabled by a previous run are unplugged and disabled by the worker, not during startup.
 */
TEST(GameLinkPad, DisablesLeftoverPads) {
  fixture_t f;
  f.world->enabled = {true, false, true, false};
  f.world->exists[3] = false;
  f.start();
  EXPECT_TRUE(f.backend->available());
  EXPECT_EQ(f.world->disable_calls[0], 0);  // A vetoed disable takes seconds: startup must not wait for it.
  f.backend->poll_once();
  EXPECT_EQ(f.world->unplug_calls[0], 1);
  EXPECT_EQ(f.world->disable_calls[0], 1);
  EXPECT_EQ(f.world->unplug_calls[1], 0);
  EXPECT_EQ(f.world->disable_calls[1], 0);
  EXPECT_EQ(f.world->disable_calls[2], 1);
  EXPECT_FALSE(f.world->enabled[0]);
  EXPECT_FALSE(f.world->enabled[2]);
  f.backend->poll_once();
  EXPECT_EQ(f.world->disable_calls[0], 1);
}

/**
 * @brief A leftover pad whose disable is vetoed is still turned off at start, by unplugging it.
 */
TEST(GameLinkPad, UnplugsLeftoverPadWhenDisableIsVetoed) {
  fixture_t f;
  f.world->enabled[1] = true;
  f.world->veto_disable[1] = true;
  f.start();
  f.backend->poll_once();
  EXPECT_TRUE(f.world->unplugged[1]);
  f.backend->poll_once();
  EXPECT_EQ(f.world->disable_calls[1], 1);  // Gone from Steam already: no further attempts.
}

/**
 * @brief Allocation asks the client for motion, then the worker enables, opens and sends the latest state.
 */
TEST(GameLinkPad, AllocEnablesOpensAndSendsLatestState) {
  fixture_t f;
  f.start();
  ASSERT_EQ(f.alloc(5, 2), 0);
  EXPECT_TRUE(f.backend->has(5));
  EXPECT_EQ(f.backend->slot_of(5), 0u);

  const auto requests = f.messages();
  ASSERT_EQ(requests.size(), 2u);
  for (const auto &message : requests) {
    EXPECT_EQ(message.type, platf::gamepad_feedback_e::set_motion_event_state);
    EXPECT_EQ(message.id, 2);
  }

  // Input before the pad is open is kept and sent once it opens.
  f.backend->update(5, {pad::button_a, 0, 255, 100, -100, 0, 0});
  EXPECT_TRUE(f.world->sent[0].empty());

  f.world->open_attempts_before_success[0] = 1;
  f.backend->poll_once();
  EXPECT_EQ(f.world->enable_calls[0], 1);
  f.backend->poll_once();  // First open attempt fails.
  EXPECT_FALSE(f.world->open[0]);
  f.backend->poll_once();
  ASSERT_TRUE(f.world->open[0]);
  ASSERT_EQ(f.world->sent[0].size(), 1u);
  EXPECT_EQ(f.world->sent[0][0].buttons, pad::button_a);
  EXPECT_EQ(f.world->sent[0][0].right_trigger, 255);
  EXPECT_EQ(f.world->sent[0][0].left_y, -100);
}

/**
 * @brief Input, motion and battery reach the open pad, mapped onto the host state.
 */
TEST(GameLinkPad, ForwardsInputMotionAndBattery) {
  fixture_t f;
  f.start();
  ASSERT_EQ(f.alloc(1), 0);
  f.backend->poll_once();
  f.backend->poll_once();
  ASSERT_TRUE(f.world->open[0]);
  f.world->sent[0].clear();

  f.backend->update(1, {pad::button_home, 7, 8, 1, 2, 3, 4});
  f.backend->motion({{1, 0}, LI_MOTION_TYPE_ACCEL, 0.0f, 9.807f, 0.0f});
  f.backend->motion({{1, 0}, LI_MOTION_TYPE_GYRO, 936.0f, 0.0f, 0.0f});
  f.backend->motion({{1, 0}, 0x7F, 1.0f, 1.0f, 1.0f});  // Unknown sensor: ignored.
  f.backend->battery({{1, 0}, LI_BATTERY_STATE_CHARGING, 150});
  f.backend->battery({{1, 0}, LI_BATTERY_STATE_UNKNOWN, LI_BATTERY_PERCENTAGE_UNKNOWN});

  ASSERT_EQ(f.world->sent[0].size(), 5u);
  const auto &state = f.world->sent[0].back();
  EXPECT_EQ(state.buttons, pad::button_home);
  EXPECT_EQ(state.left_trigger, 7);
  EXPECT_EQ(state.right_y, 4);
  EXPECT_EQ(state.accel[2], 4096);
  EXPECT_EQ(state.gyro[1], -13371);
  EXPECT_EQ(state.battery_percent, 100);
  EXPECT_EQ(state.battery_state, pad::battery_charging);
  EXPECT_EQ(f.backend->state_of(1)->battery_percent, 100);

  // Events for other gamepads do not touch this one.
  f.backend->update(9, {pad::button_a, 0, 0, 0, 0, 0, 0});
  f.backend->motion({{9, 0}, LI_MOTION_TYPE_ACCEL, 1.0f, 1.0f, 1.0f});
  f.backend->battery({{9, 0}, LI_BATTERY_STATE_DISCHARGING, 5});
  EXPECT_EQ(f.world->sent[0].size(), 5u);
  EXPECT_FALSE(f.backend->state_of(9));
}

/**
 * @brief With the swap on, the client's A and X reach the pad as B and Y.
 */
TEST(GameLinkPad, SwapsFaceButtonsWhenEnabled) {
  fixture_t f;
  f.start();
  ASSERT_EQ(f.alloc(1), 0);
  f.backend->poll_once();
  f.backend->poll_once();
  ASSERT_TRUE(f.world->open[0]);

  f.backend->update(1, {pad::button_a, 0, 0, 0, 0, 0, 0});
  EXPECT_EQ(f.world->sent[0].back().buttons, static_cast<std::uint32_t>(pad::button_a));

  f.backend->set_swap_face_buttons(true);
  f.backend->update(1, {pad::button_a | pad::button_x, 0, 0, 0, 0, 0, 0});
  EXPECT_EQ(f.world->sent[0].back().buttons, static_cast<std::uint32_t>(pad::button_b | pad::button_y));
}

/**
 * @brief Rumble changes from the driver go to the client once; light-only changes do not.
 */
TEST(GameLinkPad, ForwardsRumbleChanges) {
  fixture_t f;
  f.start();
  ASSERT_EQ(f.alloc(0, 3), 0);
  f.backend->poll_once();
  f.backend->poll_once();
  f.messages();

  pad::feedback_t feedback;
  feedback.low_frequency = 1000;
  feedback.high_frequency = 2000;
  f.world->feedback[0] = feedback;
  f.backend->poll_once();
  f.backend->poll_once();
  auto sent = f.messages();
  ASSERT_EQ(sent.size(), 1u);
  EXPECT_EQ(sent[0].type, platf::gamepad_feedback_e::rumble);
  EXPECT_EQ(sent[0].id, 3);
  EXPECT_EQ(sent[0].data.rumble.lowfreq, 1000);
  EXPECT_EQ(sent[0].data.rumble.highfreq, 2000);

  feedback.player_lights = 0x0F;
  f.world->feedback[0] = feedback;
  f.backend->poll_once();
  EXPECT_TRUE(f.messages().empty());

  f.world->feedback[0].reset();  // A failed read changes nothing.
  f.backend->poll_once();
  EXPECT_TRUE(f.messages().empty());
}

/**
 * @brief Freeing neutralises and closes the pad; the worker then disables its node.
 */
TEST(GameLinkPad, FreeReleasesSlot) {
  fixture_t f;
  f.start();
  ASSERT_EQ(f.alloc(4), 0);
  f.backend->poll_once();
  f.backend->poll_once();
  f.backend->update(4, {pad::button_a, 0, 0, 0, 0, 0, 0});

  f.backend->free(4);
  EXPECT_FALSE(f.backend->has(4));
  EXPECT_EQ(f.world->close_calls[0], 1);
  EXPECT_EQ(f.world->sent[0].back(), pad::host_state_t {});
  EXPECT_TRUE(f.world->enabled[0]);
  f.backend->poll_once();
  EXPECT_EQ(f.world->unplug_calls[0], 1);
  EXPECT_FALSE(f.world->enabled[0]);
  f.backend->poll_once();
  EXPECT_EQ(f.world->disable_calls[0], 1);

  f.backend->free(4);  // Already free: nothing happens.
  EXPECT_EQ(f.world->close_calls[0], 1);
}

/**
 * @brief While Steam vetoes the disable, the freed pad is unplugged, never retried, and restarted on the next alloc.
 */
TEST(GameLinkPad, FreeUnplugsWhenDisableIsVetoed) {
  fixture_t f;
  f.start();
  ASSERT_EQ(f.alloc(0), 0);
  f.backend->poll_once();
  f.backend->poll_once();
  f.world->veto_disable[0] = true;

  f.backend->free(0);
  f.backend->poll_once();
  EXPECT_TRUE(f.world->unplugged[0]);
  EXPECT_FALSE(f.world->open[0]);
  for (int i = 0; i < 5; ++i) {
    f.backend->poll_once();
  }
  // Every vetoed attempt made Steam drop and re-add the pad, so it must not repeat.
  EXPECT_EQ(f.world->disable_calls[0], 1);

  // The client reconnects: the node is still up with its pad gone, so it has to be turned off before it is enabled.
  f.world->veto_disable[0] = false;
  ASSERT_EQ(f.alloc(1), 0);
  EXPECT_EQ(f.backend->slot_of(1), 0u);
  f.backend->poll_once();
  EXPECT_EQ(f.world->disable_calls[0], 2);
  EXPECT_EQ(f.world->enable_calls[0], 2);
  EXPECT_FALSE(f.world->unplugged[0]);
  f.backend->poll_once();
  EXPECT_TRUE(f.world->open[0]);
  EXPECT_FALSE(f.world->sent[0].empty());
}

/**
 * @brief A pad that does not appear within the open timeout gets its node restarted, once per timeout.
 */
TEST(GameLinkPad, RestartsPadThatDoesNotAppear) {
  fixture_t f;
  f.start();
  f.backend->set_open_timeout(20ms);
  ASSERT_EQ(f.alloc(0), 0);
  f.backend->poll_once();
  ASSERT_TRUE(f.world->enabled[0]);
  // The pad went missing behind the backend's back, as when Windows dropped it.
  f.world->unplugged[0] = true;
  f.backend->poll_once();
  EXPECT_FALSE(f.world->open[0]);
  EXPECT_EQ(f.world->disable_calls[0], 0);  // Still inside the timeout.

  std::this_thread::sleep_for(30ms);
  f.backend->poll_once();
  EXPECT_EQ(f.world->disable_calls[0], 1);
  EXPECT_EQ(f.world->enable_calls[0], 2);
  f.backend->poll_once();
  EXPECT_TRUE(f.world->open[0]);
}

/**
 * @brief A restart whose disable is vetoed keeps the node up, and is tried again after the next timeout.
 */
TEST(GameLinkPad, MovesControllerOffANodeThatDoesNotComeBack) {
  fixture_t f;
  f.start();
  f.backend->set_open_timeout(20ms);
  ASSERT_EQ(f.alloc(0), 0);
  f.backend->poll_once();
  f.world->unplugged[0] = true;
  f.world->veto_disable[0] = true;
  std::this_thread::sleep_for(30ms);
  f.backend->poll_once();
  EXPECT_EQ(f.world->disable_calls[0], 1);
  EXPECT_TRUE(f.world->unplugged[0]);
  f.backend->poll_once();
  EXPECT_EQ(f.world->disable_calls[0], 1);  // Waits for the next timeout.

  // Restarted once and still gone, as g1's Xbox node 8 that Windows neither starts nor stops: next free node.
  std::this_thread::sleep_for(30ms);
  f.backend->poll_once();
  EXPECT_EQ(f.backend->slot_of(0), 1u);

  // The stuck node is skipped by new controllers until it can be turned off.
  ASSERT_EQ(f.alloc(1), 0);
  EXPECT_EQ(f.backend->slot_of(1), 2u);
  f.world->veto_disable[0] = false;
  f.backend->poll_once();
  EXPECT_FALSE(f.world->enabled[0]);
  EXPECT_TRUE(f.world->open[1]);
  f.backend->update(0, {});
  EXPECT_FALSE(f.world->sent[1].empty());
  ASSERT_EQ(f.alloc(2), 0);
  EXPECT_EQ(f.backend->slot_of(2), 0u);
}

/**
 * @brief With no other node free, a controller stays on a node that does not come back, which keeps restarting.
 */
TEST(GameLinkPad, StaysOnAStuckNodeWhenNoOtherIsFree) {
  fixture_t f;
  f.world->exists = {true};
  f.start();
  f.backend->set_open_timeout(20ms);
  ASSERT_EQ(f.alloc(0), 0);
  f.backend->poll_once();
  f.world->unplugged[0] = true;
  f.world->veto_disable[0] = true;
  for (int i = 0; i < 3; ++i) {
    std::this_thread::sleep_for(30ms);
    f.backend->poll_once();
  }
  EXPECT_EQ(f.backend->slot_of(0), 0u);
  EXPECT_EQ(f.world->disable_calls[0], 3);
}

/**
 * @brief A freed, unplugged pad whose node stays up is turned off at shutdown.
 */
TEST(GameLinkPad, DestructorDisablesUnpluggedPad) {
  fixture_t f;
  f.start();
  ASSERT_EQ(f.alloc(0), 0);
  f.backend->poll_once();
  f.backend->poll_once();
  f.world->veto_disable[0] = true;
  f.backend->free(0);
  f.backend->poll_once();
  ASSERT_TRUE(f.world->unplugged[0]);
  f.world->veto_disable[0] = false;
  f.backend.reset();
  EXPECT_FALSE(f.world->enabled[0]);
}

/**
 * @brief When neither unplug nor disable works, the worker waits before trying again instead of every pass.
 */
TEST(GameLinkPad, BacksOffWhenPadCannotBeTurnedOff) {
  fixture_t f;
  f.world->unplug_works = false;
  f.start();
  ASSERT_EQ(f.alloc(0), 0);
  f.backend->poll_once();
  f.backend->poll_once();
  f.world->veto_disable[0] = true;

  f.backend->free(0);
  for (int i = 0; i < 5; ++i) {
    f.backend->poll_once();
  }
  EXPECT_EQ(f.world->disable_calls[0], 1);
  EXPECT_EQ(f.world->unplug_calls[0], 1);
  EXPECT_TRUE(f.world->enabled[0]);

  // The pad is still up, so a new controller can take it straight away.
  ASSERT_EQ(f.alloc(1), 0);
  f.backend->poll_once();
  EXPECT_EQ(f.world->enable_calls[0], 1);
  EXPECT_TRUE(f.world->open[0]);
}

/**
 * @brief A controller that takes the slot while its node is being disabled gets the node enabled again.
 */
TEST(GameLinkPad, AllocDuringDisableReenables) {
  fixture_t f;
  f.world->unplug_works = false;
  f.start();
  ASSERT_EQ(f.alloc(0), 0);
  f.backend->poll_once();
  f.backend->poll_once();
  f.backend->free(0);
  f.world->on_disable = [&f](unsigned) {
    f.world->on_disable = nullptr;
    ASSERT_EQ(f.alloc(1), 0);
  };
  f.backend->poll_once();
  EXPECT_FALSE(f.world->enabled[0]);
  f.backend->poll_once();
  EXPECT_EQ(f.world->enable_calls[0], 2);
  f.backend->poll_once();
  EXPECT_TRUE(f.world->open[0]);
}

/**
 * @brief Four pads at once; a fifth goes to another driver; a repeated arrival keeps its slot.
 */
TEST(GameLinkPad, SlotLimit) {
  fixture_t f;
  f.world->exists[1] = false;
  f.start();
  EXPECT_EQ(f.alloc(0), 0);
  EXPECT_EQ(f.alloc(1), 0);
  EXPECT_EQ(f.alloc(2), 0);
  EXPECT_EQ(f.alloc(3), -1);  // Slot 1 has no node.
  EXPECT_EQ(f.alloc(0), 0);
  EXPECT_EQ(f.backend->slot_of(0), 0u);
  EXPECT_EQ(f.backend->slot_of(1), 2u);
  EXPECT_EQ(f.backend->slot_of(2), 3u);
}

/**
 * @brief A reconnecting client gets motion requests and rumble on its own queue.
 */
TEST(GameLinkPad, RebindRoutesFeedback) {
  fixture_t f;
  f.start();
  ASSERT_EQ(f.alloc(0, 0), 0);
  f.backend->poll_once();
  f.backend->poll_once();
  f.messages();

  auto other = f.mail->queue<platf::gamepad_feedback_msg_t>("gamelink_pad_test_other");
  EXPECT_EQ(f.backend->rebind({7, 1}, other), -1);
  EXPECT_EQ(f.backend->rebind({0, 1}, other), 0);
  int motion_requests = 0;
  while (other->peek()) {
    motion_requests += other->pop(0ms)->id == 1 ? 1 : 0;
  }
  EXPECT_EQ(motion_requests, 2);

  pad::feedback_t feedback;
  feedback.low_frequency = 5;
  f.world->feedback[0] = feedback;
  f.backend->poll_once();
  ASSERT_TRUE(other->peek());
  EXPECT_EQ(other->pop(0ms)->data.rumble.lowfreq, 5);
  EXPECT_TRUE(f.messages().empty());
}

/**
 * @brief A failed send closes the pad and the worker reopens it.
 */
TEST(GameLinkPad, ReopensAfterSendFailure) {
  fixture_t f;
  f.start();
  ASSERT_EQ(f.alloc(0), 0);
  f.backend->poll_once();
  f.backend->poll_once();
  ASSERT_TRUE(f.world->open[0]);

  f.world->fail_send = true;
  f.backend->update(0, {pad::button_b, 0, 0, 0, 0, 0, 0});
  EXPECT_FALSE(f.world->open[0]);
  f.world->fail_send = false;
  f.backend->poll_once();
  EXPECT_TRUE(f.world->open[0]);
  EXPECT_EQ(f.world->sent[0].back().buttons, pad::button_b);
}

/**
 * @brief A pad freed while the worker was opening it is closed, not kept.
 */
TEST(GameLinkPad, StaleOpenIsClosed) {
  fixture_t f;
  f.start();
  ASSERT_EQ(f.alloc(0), 0);
  f.backend->poll_once();
  f.world->on_open = [&f](unsigned) {
    f.world->on_open = nullptr;
    f.backend->free(0);
  };
  f.backend->poll_once();
  EXPECT_FALSE(f.backend->has(0));
  EXPECT_FALSE(f.world->open[0]);
  EXPECT_EQ(f.world->close_calls[0], 1);
}

/**
 * @brief A pad that never appears is retried until it does.
 */
TEST(GameLinkPad, KeepsTryingToOpen) {
  fixture_t f;
  f.start();
  ASSERT_EQ(f.alloc(0), 0);
  f.world->open_attempts_before_success[0] = 3;
  for (int i = 0; i < 4; ++i) {
    f.backend->poll_once();
  }
  EXPECT_FALSE(f.world->open[0]);
  f.backend->poll_once();
  EXPECT_TRUE(f.world->open[0]);
}

/**
 * @brief Destroying the backend closes and disables the pads it holds.
 */
TEST(GameLinkPad, DestructorCleansUp) {
  fixture_t f;
  f.start();
  ASSERT_EQ(f.alloc(0), 0);
  ASSERT_EQ(f.alloc(1), 0);
  f.backend->poll_once();
  f.backend->poll_once();
  f.backend.reset();
  EXPECT_EQ(f.world->close_calls[0], 1);
  EXPECT_EQ(f.world->unplug_calls[0], 1);
  EXPECT_FALSE(f.world->enabled[0]);
  EXPECT_FALSE(f.world->enabled[1]);
}

/**
 * @brief With its worker thread running, the backend opens a pad on its own.
 */
TEST(GameLinkPad, WorkerOpensPads) {
  fixture_t f;
  f.backend = std::make_unique<pad::backend_t>(std::make_unique<fake_ops_t>(f.world));
  ASSERT_EQ(f.alloc(0), 0);
  const auto deadline = std::chrono::steady_clock::now() + 2s;
  while (f.world->sends == 0) {
    ASSERT_LT(std::chrono::steady_clock::now(), deadline);
    std::this_thread::sleep_for(5ms);
  }
  f.backend.reset();
  EXPECT_FALSE(f.world->enabled[0]);
}

/**
 * @brief The `gamepad` setting forces a kind; `auto` follows the client's controller type.
 */
TEST(GameLinkPad, KindFor) {
  const platf::gamepad_arrival_t nintendo {LI_CTYPE_NINTENDO, 0, 0};
  const platf::gamepad_arrival_t playstation {LI_CTYPE_PS, 0, 0};
  const platf::gamepad_arrival_t xbox {LI_CTYPE_XBOX, 0, 0};
  const platf::gamepad_arrival_t unknown {LI_CTYPE_UNKNOWN, 0, 0};
  EXPECT_EQ(pad::kind_for("auto", nintendo), pad::kind_e::switch_pro);
  EXPECT_EQ(pad::kind_for("auto", playstation), pad::kind_e::dualsense);
  EXPECT_EQ(pad::kind_for("auto", xbox), pad::kind_e::xbox);
  EXPECT_EQ(pad::kind_for("auto", unknown), pad::kind_e::dualsense);
  EXPECT_EQ(pad::kind_for("switch", xbox), pad::kind_e::switch_pro);
  EXPECT_EQ(pad::kind_for("ds5", nintendo), pad::kind_e::dualsense);
  EXPECT_EQ(pad::kind_for("ds4", nintendo), pad::kind_e::dualsense);
  EXPECT_EQ(pad::kind_for("xseries", playstation), pad::kind_e::xbox);
  EXPECT_EQ(pad::kind_for("x360", playstation), pad::kind_e::xbox);
}

/**
 * @brief With every kind installed, each controller gets a node of its own kind.
 */
TEST(GameLinkPad, AutoPicksNodeByClientType) {
  fixture_t f;
  f.all_kinds();
  f.start();
  ASSERT_EQ(f.alloc_type(0, LI_CTYPE_PS), 0);
  ASSERT_EQ(f.alloc_type(1, LI_CTYPE_XBOX), 0);
  ASSERT_EQ(f.alloc_type(2, LI_CTYPE_NINTENDO), 0);
  ASSERT_EQ(f.alloc_type(3, LI_CTYPE_PS), 0);
  EXPECT_EQ(f.backend->slot_of(0), pad::first_node(pad::kind_e::dualsense));
  EXPECT_EQ(f.backend->slot_of(1), pad::first_node(pad::kind_e::xbox));
  EXPECT_EQ(f.backend->slot_of(2), pad::first_node(pad::kind_e::switch_pro));
  EXPECT_EQ(f.backend->slot_of(3), pad::first_node(pad::kind_e::dualsense) + 1);
  // A DualSense starts from its own rest pose: one g on Y.
  EXPECT_EQ(f.backend->state_of(0)->accel[1], 8192);
}

/**
 * @brief A fixed `gamepad` setting puts every controller on that kind.
 */
TEST(GameLinkPad, FixedProfileOverridesClientType) {
  fixture_t f;
  f.all_kinds();
  f.start();
  f.backend->set_gamepad_profile("ds5");
  ASSERT_EQ(f.alloc_type(0, LI_CTYPE_NINTENDO), 0);
  EXPECT_EQ(f.backend->slot_of(0), pad::first_node(pad::kind_e::dualsense));
}

/**
 * @brief Without nodes of the wanted kind (an older driver), the controller still gets a GameLink pad.
 */
TEST(GameLinkPad, FallsBackToAnotherKind) {
  fixture_t f;
  f.start();
  ASSERT_EQ(f.alloc_type(0, LI_CTYPE_PS), 0);
  EXPECT_EQ(f.backend->slot_of(0), pad::first_node(pad::kind_e::switch_pro));
}

/**
 * @brief The face button swap applies to Switch Pro pads only; a DualSense keeps positions.
 */
TEST(GameLinkPad, SwapOnlyOnSwitchPro) {
  fixture_t f;
  f.all_kinds();
  f.start();
  f.backend->set_swap_face_buttons(true);
  ASSERT_EQ(f.alloc_type(0, LI_CTYPE_PS), 0);
  ASSERT_EQ(f.alloc_type(1, LI_CTYPE_NINTENDO), 0);
  platf::gamepad_state_t state {};
  state.buttonFlags = pad::button_a;
  f.backend->update(0, state);
  f.backend->update(1, state);
  EXPECT_EQ(f.backend->state_of(0)->buttons, pad::button_a);
  EXPECT_EQ(f.backend->state_of(1)->buttons, pad::button_b);
}

/**
 * @brief Motion is converted for each pad's own kind; an Xbox pad has no motion sensors.
 */
TEST(GameLinkPad, MotionPerKind) {
  fixture_t f;
  f.all_kinds();
  f.start();
  ASSERT_EQ(f.alloc_type(0, LI_CTYPE_PS), 0);
  ASSERT_EQ(f.alloc_type(1, LI_CTYPE_XBOX), 0);
  f.messages();
  f.backend->motion({{0, 0}, LI_MOTION_TYPE_GYRO, 10.0f, -20.0f, 30.0f});
  f.backend->motion({{1, 0}, LI_MOTION_TYPE_GYRO, 10.0f, -20.0f, 30.0f});
  const std::array<std::int16_t, 3> dualsense_gyro {160, -320, 480};
  EXPECT_EQ(f.backend->state_of(0)->gyro, dualsense_gyro);
  const std::array<std::int16_t, 3> still {0, 0, 0};
  EXPECT_EQ(f.backend->state_of(1)->gyro, still);
}

/**
 * @brief The real slot operations report no node for a slot that was never created.
 */
TEST(GameLinkPad, DeviceOpsOnMissingSlot) {
  auto ops = pad::make_device_slot_ops();
  // Slot 3 is never created by these tests; on a host with the driver installed it is disabled.
  if (!ops->node_exists(3)) {
    EXPECT_FALSE(ops->node_enabled(3));
    EXPECT_FALSE(ops->set_enabled(3, true));
  }
  if (!ops->node_enabled(3)) {
    EXPECT_FALSE(ops->unplug(3));  // No HID collection to send the request to.
  }
  EXPECT_FALSE(ops->send_state(3, {}));
  EXPECT_FALSE(ops->read_feedback(3));
  ops->close(3);
  if (!ops->node_exists(3)) {
    EXPECT_FALSE(ops->set_address(3, std::nullopt));
    ops->set_windows_name(3, {});  // Logs a warning; nothing to name.
  }
  // Steam files Xbox pads by model, so this returns before looking for Steam's files.
  ops->set_steam_name(pad::kind_e::xbox, pad::device_address(8), "Xbox");
}

/**
 * @brief A named controller's pad gets its own address and Steam name before its node is enabled.
 */
TEST(GameLinkPad, NamedControllerGetsItsAddressBeforeEnable) {
  fixture_t f;
  f.start();
  const pad::address_t address {0x02, 0x1A, 0x2B, 0x3C, 0x4D, 0x5E};
  ASSERT_EQ(f.alloc_identified(0, {"F131DA1F", "8BitDo", LI_CTYPE_NINTENDO, address}), 0);
  EXPECT_EQ(f.backend->address_of(0), address);
  EXPECT_FALSE(f.backend->address_of(1));
  f.backend->poll_once();
  EXPECT_EQ(f.world->started_with[0], address);
  ASSERT_EQ(f.world->steam_names.size(), 1u);
  EXPECT_EQ(std::get<0>(f.world->steam_names[0]), pad::kind_e::switch_pro);
  EXPECT_EQ(std::get<1>(f.world->steam_names[0]), address);
  EXPECT_EQ(std::get<2>(f.world->steam_names[0]), "8BitDo");
  EXPECT_EQ(f.world->windows_name[0], "8BitDo");
  f.backend->poll_once();
  EXPECT_TRUE(f.world->open[0]);

  // Turning the pad off removes the address, so the node starts with its own next time.
  f.backend->free(0);
  f.backend->poll_once();
  EXPECT_FALSE(f.world->enabled[0]);
  EXPECT_FALSE(f.world->address[0]);
  EXPECT_EQ(f.world->windows_name[0], "");
}

/**
 * @brief Without a table entry the pad keeps its node's address and Steam's name is left alone.
 */
TEST(GameLinkPad, UnnamedControllerKeepsNodeAddress) {
  fixture_t f;
  f.start();
  ASSERT_EQ(f.alloc(0), 0);
  EXPECT_EQ(f.backend->address_of(0), pad::device_address(0));
  f.backend->poll_once();
  EXPECT_EQ(f.world->address_calls[0], 1);
  EXPECT_FALSE(f.world->started_with[0]);
  EXPECT_TRUE(f.world->steam_names.empty());
}

/**
 * @brief A controller without an address gets one from its id; an empty name leaves Steam's name alone.
 */
TEST(GameLinkPad, ControllerIdGivesAddress) {
  fixture_t f;
  f.start();
  ASSERT_EQ(f.alloc_identified(0, {"7F62DB95", "", LI_CTYPE_NINTENDO, std::nullopt}), 0);
  f.backend->poll_once();
  EXPECT_EQ(f.world->started_with[0], pad::address_from_id("7F62DB95"));
  EXPECT_TRUE(f.world->steam_names.empty());
}

/**
 * @brief Two pads never share an address: the second falls back to its id's address.
 */
TEST(GameLinkPad, SameAddressTwiceFallsBack) {
  fixture_t f;
  f.start();
  const pad::address_t address {0x02, 0x6F, 0x7A, 0x8B, 0x9C, 0xAD};
  ASSERT_EQ(f.alloc_identified(0, {"a", "GameSir", LI_CTYPE_NINTENDO, address}), 0);
  ASSERT_EQ(f.alloc_identified(1, {"b", "Copy", LI_CTYPE_NINTENDO, address}), 0);
  EXPECT_EQ(f.backend->address_of(0), address);
  EXPECT_EQ(f.backend->address_of(1), pad::address_from_id("b"));
}

/**
 * @brief A node still up with another controller's address is restarted, so the driver reads the new one.
 */
TEST(GameLinkPad, NodeUpWithAnotherAddressIsRestarted) {
  fixture_t f;
  f.world->unplug_works = false;
  f.start();
  const pad::address_t first {0x02, 0x1A, 0x2B, 0x3C, 0x4D, 0x5E};
  const pad::address_t second {0x02, 0x6F, 0x7A, 0x8B, 0x9C, 0xAD};
  ASSERT_EQ(f.alloc_identified(0, {"a", "8BitDo", LI_CTYPE_NINTENDO, first}), 0);
  f.backend->poll_once();
  f.backend->poll_once();
  ASSERT_TRUE(f.world->open[0]);

  // The disable is vetoed, so the node stays up with the first address when the next controller takes the slot.
  f.world->veto_disable[0] = true;
  f.backend->free(0);
  f.backend->poll_once();
  ASSERT_TRUE(f.world->enabled[0]);
  f.world->veto_disable[0] = false;

  ASSERT_EQ(f.alloc_identified(1, {"b", "GameSir", LI_CTYPE_NINTENDO, second}), 0);
  const int unplugs = f.world->unplug_calls[0];
  f.backend->poll_once();
  EXPECT_EQ(f.world->unplug_calls[0], unplugs + 1);
  EXPECT_EQ(f.world->disable_calls[0], 2);
  EXPECT_EQ(f.world->started_with[0], second);
  f.backend->poll_once();
  EXPECT_TRUE(f.world->open[0]);
}

/**
 * @brief A pad left enabled from before the host started has an unknown address, so a controller restarts it.
 */
TEST(GameLinkPad, LeftoverNodeIsRestartedForAController) {
  fixture_t f;
  f.world->enabled[0] = true;
  f.start();
  ASSERT_EQ(f.alloc(0), 0);
  f.backend->poll_once();
  EXPECT_EQ(f.world->disable_calls[0], 1);
  EXPECT_EQ(f.world->enable_calls[0], 1);
  f.backend->poll_once();
  EXPECT_TRUE(f.world->open[0]);
}

/**
 * @brief A leftover node that never appears and will not turn off is skipped by new controllers.
 */
TEST(GameLinkPad, SkipsLeftoverNodeThatWillNotTurnOff) {
  fixture_t f;
  f.world->enabled[0] = true;
  f.world->veto_disable[0] = true;
  f.world->unplug_works = false;
  f.start();
  f.backend->poll_once();
  ASSERT_TRUE(f.world->enabled[0]);
  ASSERT_EQ(f.alloc(0), 0);
  EXPECT_EQ(f.backend->slot_of(0), 1u);
}
#endif
