/**
 * @file tests/unit/test_gamelink_pointer.cpp
 * @brief Tests for GameLink mouse mode: which streams get mouse input and when the cursor is shown.
 */

// test includes
#include "../tests_common.h"

// standard includes
#include <string>
#include <vector>

// local includes
#include <src/gamelink/pointer.h>

using namespace std::literals;
namespace pointer = gamelink::pointer;

namespace {
  /**
   * @brief Fixture with a registry whose listener records every visibility change.
   */
  class GameLinkPointerTest: public testing::Test {
  protected:
    /**
     * @brief Record the listener's calls.
     */
    void SetUp() override {
      registry_.set_listener([this](bool visible) {
        changes_.push_back(visible);
      });
    }

    pointer::registry_t registry_;  ///< Registry under test.
    std::vector<bool> changes_;  ///< Visibility changes heard by the listener, in order.
    const std::string mac_ = "MAC CERT";  ///< Certificate of a client that turns mouse mode on.
    const std::string apple_tv_ = "APPLE TV CERT";  ///< Certificate of a client that never does.
  };
}  // namespace

TEST(GameLinkPointerNamesTest, ResultsHaveTheirProtocolNames) {
  EXPECT_EQ(pointer::result_name(pointer::result_e::on), "on");
  EXPECT_EQ(pointer::result_name(pointer::result_e::off), "off");
  EXPECT_EQ(pointer::result_name(pointer::result_e::none), "none");
}

TEST_F(GameLinkPointerTest, NoMouseInputOrCursorWithoutTheRequest) {
  registry_.stream_started(apple_tv_);
  EXPECT_FALSE(registry_.accepts(apple_tv_));
  EXPECT_FALSE(registry_.visible());
  EXPECT_TRUE(changes_.empty());
}

TEST_F(GameLinkPointerTest, RequestWithoutAStreamChangesNothing) {
  EXPECT_EQ(registry_.request(mac_, true), pointer::result_e::none);
  EXPECT_FALSE(registry_.accepts(mac_));
  EXPECT_FALSE(registry_.visible());
  EXPECT_TRUE(changes_.empty());

  // Another client's stream does not count as the asking client's.
  registry_.stream_started(apple_tv_);
  EXPECT_EQ(registry_.request(mac_, true), pointer::result_e::none);
  EXPECT_FALSE(registry_.visible());
}

TEST_F(GameLinkPointerTest, OnAcceptsThatClientsMouseAndShowsTheCursor) {
  registry_.stream_started(mac_);
  registry_.stream_started(apple_tv_);
  EXPECT_EQ(registry_.request(mac_, true), pointer::result_e::on);
  EXPECT_TRUE(registry_.accepts(mac_));
  EXPECT_FALSE(registry_.accepts(apple_tv_));
  EXPECT_TRUE(registry_.visible());
  EXPECT_EQ(changes_, std::vector<bool> {true});

  // Asking again is not another change.
  EXPECT_EQ(registry_.request(mac_, true), pointer::result_e::on);
  EXPECT_EQ(changes_, std::vector<bool> {true});
}

TEST_F(GameLinkPointerTest, OffDropsTheMouseAndHidesTheCursor) {
  registry_.stream_started(mac_);
  registry_.request(mac_, true);
  EXPECT_EQ(registry_.request(mac_, false), pointer::result_e::off);
  EXPECT_FALSE(registry_.accepts(mac_));
  EXPECT_FALSE(registry_.visible());
  EXPECT_EQ(changes_, (std::vector<bool> {true, false}));
}

TEST_F(GameLinkPointerTest, StreamEndEndsMouseModeAndLeavesTheCursorToTheShell) {
  registry_.stream_started(mac_);
  registry_.request(mac_, true);
  registry_.stream_stopped(mac_);
  EXPECT_FALSE(registry_.accepts(mac_));
  EXPECT_FALSE(registry_.visible());
  // The last stream ended: the stream shell restores the cursor, so no hide is asked for first.
  EXPECT_EQ(changes_, std::vector<bool> {true});

  // A new stream starts with mouse mode off.
  registry_.stream_started(mac_);
  EXPECT_FALSE(registry_.accepts(mac_));
}

TEST_F(GameLinkPointerTest, StreamEndHidesTheCursorWhileAnotherStreamGoesOn) {
  registry_.stream_started(apple_tv_);
  registry_.stream_started(mac_);
  registry_.request(mac_, true);
  registry_.stream_stopped(mac_);
  EXPECT_FALSE(registry_.accepts(mac_));
  EXPECT_EQ(changes_, (std::vector<bool> {true, false}));
}

TEST_F(GameLinkPointerTest, TakeOverEndingEveryStreamEndsMouseMode) {
  registry_.stream_started(mac_);
  registry_.stream_started(apple_tv_);
  registry_.request(mac_, true);
  // take_over ends every stream; the order is up to the stream threads.
  registry_.stream_stopped(mac_);
  registry_.stream_stopped(apple_tv_);
  EXPECT_FALSE(registry_.accepts(mac_));
  EXPECT_FALSE(registry_.visible());
  registry_.stream_started(apple_tv_);
  EXPECT_FALSE(registry_.visible());
}

TEST_F(GameLinkPointerTest, AnotherClientStillOnKeepsTheCursorShown) {
  const std::string ipad = "IPAD CERT";
  registry_.stream_started(mac_);
  registry_.stream_started(ipad);
  registry_.request(mac_, true);
  registry_.request(ipad, true);
  EXPECT_EQ(registry_.request(mac_, false), pointer::result_e::off);
  EXPECT_TRUE(registry_.visible());
  EXPECT_FALSE(registry_.accepts(mac_));
  EXPECT_TRUE(registry_.accepts(ipad));
  EXPECT_EQ(changes_, std::vector<bool> {true});

  registry_.stream_stopped(ipad);
  EXPECT_FALSE(registry_.visible());
  EXPECT_EQ(changes_, (std::vector<bool> {true, false}));
}

TEST_F(GameLinkPointerTest, ReconnectStartsOffAndAStaleStreamEndingKeepsTheNewMode) {
  registry_.stream_started(mac_);
  registry_.request(mac_, true);

  // The client reconnects before its old stream timed out: the new stream starts with mouse mode off.
  registry_.stream_started(mac_);
  EXPECT_FALSE(registry_.accepts(mac_));
  EXPECT_EQ(changes_, (std::vector<bool> {true, false}));

  registry_.request(mac_, true);
  registry_.stream_stopped(mac_);
  EXPECT_TRUE(registry_.accepts(mac_));
  registry_.stream_stopped(mac_);
  EXPECT_FALSE(registry_.accepts(mac_));
}

TEST_F(GameLinkPointerTest, UnknownStreamEndAndResetAreQuiet) {
  registry_.stream_stopped(mac_);
  registry_.stream_started(mac_);
  registry_.request(mac_, true);
  registry_.reset();
  EXPECT_FALSE(registry_.accepts(mac_));
  EXPECT_FALSE(registry_.visible());
  EXPECT_EQ(registry_.request(mac_, true), pointer::result_e::none);
  EXPECT_EQ(changes_, std::vector<bool> {true});
}

TEST_F(GameLinkPointerTest, WorksWithoutAListener) {
  pointer::registry_t quiet;
  quiet.stream_started(mac_);
  quiet.stream_started(apple_tv_);
  EXPECT_EQ(quiet.request(mac_, true), pointer::result_e::on);
  EXPECT_TRUE(quiet.visible());
  EXPECT_EQ(quiet.request(mac_, false), pointer::result_e::off);
}

TEST(GameLinkPointerGlobalTest, TheHostRegistryDecidesWhichStreamsGetMouseInput) {
  auto &registry = pointer::registry();
  registry.reset();
  EXPECT_FALSE(pointer::accepts("MAC CERT"));
  registry.stream_started("MAC CERT");
  registry.stream_started("APPLE TV CERT");
  // Without a stream shell the listener only logs.
  EXPECT_EQ(registry.request("MAC CERT", true), pointer::result_e::on);
  EXPECT_TRUE(pointer::accepts("MAC CERT"));
  EXPECT_FALSE(pointer::accepts("APPLE TV CERT"));
  EXPECT_EQ(registry.request("MAC CERT", false), pointer::result_e::off);
  registry.reset();
}
