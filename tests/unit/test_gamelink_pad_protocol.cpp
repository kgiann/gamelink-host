/**
 * @file tests/unit/test_gamelink_pad_protocol.cpp
 * @brief Tests for the GameLink pad's Switch Pro Controller protocol.
 */

// test includes
#include "../tests_common.h"

// standard includes
#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>

// local includes
#include <src/gamelink/pad/switch_pro.h>

namespace pad = gamelink::pad;

namespace {
  /**
   * @brief Build an output report carrying a subcommand, with neutral rumble.
   * @param subcommand The subcommand.
   * @param args Subcommand arguments.
   * @return The 49-byte output report.
   */
  std::vector<std::uint8_t> subcommand(std::uint8_t subcommand, std::vector<std::uint8_t> args = {}) {
    std::vector<std::uint8_t> report(pad::output_report_size, 0);
    report[0] = pad::output_rumble_subcommand;
    const std::uint8_t neutral[8] = {0x00, 0x01, 0x40, 0x40, 0x00, 0x01, 0x40, 0x40};
    std::copy(std::begin(neutral), std::end(neutral), report.begin() + 2);
    report[10] = subcommand;
    std::copy(args.begin(), args.end(), report.begin() + 11);
    return report;
  }

  /**
   * @brief Send a subcommand and take its reply.
   * @param device The pad.
   * @param id The subcommand.
   * @param args Subcommand arguments.
   * @return The reply report.
   */
  std::vector<std::uint8_t> reply_to(pad::switch_pro_t &device, std::uint8_t id, std::vector<std::uint8_t> args = {}) {
    const auto report = subcommand(id, std::move(args));
    EXPECT_TRUE(device.handle_output(report.data(), report.size()));
    auto reply = device.next_report();
    EXPECT_TRUE(reply.has_value());
    return reply.value_or(std::vector<std::uint8_t>(pad::input_report_size, 0));
  }

  /**
   * @brief Drain every queued report.
   * @param device The pad.
   */
  void drain(pad::switch_pro_t &device) {
    while (device.next_report()) {
    }
  }

  /**
   * @brief Put a pad into full report mode and drain the replies.
   * @param device The pad.
   */
  void enter_full_mode(pad::switch_pro_t &device) {
    const auto report = subcommand(pad::sub_set_input_mode, {pad::report_full});
    device.handle_output(report.data(), report.size());
    drain(device);
  }
}  // namespace

/**
 * @brief The host state survives a round trip through feature report 0xA0.
 */
TEST(GameLinkPadProtocol, HostStateRoundTrips) {
  pad::host_state_t state;
  state.buttons = pad::button_a | pad::button_home | pad::button_misc;
  state.left_trigger = 12;
  state.right_trigger = 255;
  state.left_x = -32768;
  state.left_y = 32767;
  state.right_x = 1234;
  state.right_y = -4321;
  state.accel = {-1, 2, -3};
  state.gyro = {400, -500, 600};
  state.battery_percent = 37;
  state.battery_state = pad::battery_charging;

  const auto report = pad::encode_host_state(state);
  EXPECT_EQ(report.size(), pad::feature_report_size);
  EXPECT_EQ(report[0], pad::feature_host_state);
  const auto decoded = pad::decode_host_state(report.data(), report.size());
  ASSERT_TRUE(decoded.has_value());
  EXPECT_EQ(*decoded, state);
}

/**
 * @brief Malformed or foreign 0xA0 reports are rejected.
 */
TEST(GameLinkPadProtocol, HostStateRejectsBadReports) {
  auto report = pad::encode_host_state({});
  EXPECT_FALSE(pad::decode_host_state(nullptr, report.size()));
  EXPECT_FALSE(pad::decode_host_state(report.data(), 29));
  report[1] = 2;
  EXPECT_FALSE(pad::decode_host_state(report.data(), report.size()));
  report[1] = 1;
  report[0] = pad::feature_feedback;
  EXPECT_FALSE(pad::decode_host_state(report.data(), report.size()));
}

/**
 * @brief Feedback survives a round trip through feature report 0xA1, and bad reports are rejected.
 */
TEST(GameLinkPadProtocol, FeedbackRoundTrips) {
  pad::feedback_t feedback;
  feedback.low_frequency = 65535;
  feedback.high_frequency = 513;
  feedback.player_lights = 0x0F;
  feedback.imu_enabled = true;
  feedback.full_mode = true;

  auto report = pad::encode_feedback(feedback);
  EXPECT_EQ(report[0], pad::feature_feedback);
  const auto decoded = pad::decode_feedback(report.data(), report.size());
  ASSERT_TRUE(decoded.has_value());
  EXPECT_EQ(*decoded, feedback);

  EXPECT_FALSE(pad::decode_feedback(nullptr, report.size()));
  EXPECT_FALSE(pad::decode_feedback(report.data(), 7));
  report[1] = 9;
  EXPECT_FALSE(pad::decode_feedback(report.data(), report.size()));
}

/**
 * @brief The unplug request is feature report 0xA2 of the current version, and other reports are not taken for it.
 */
TEST(GameLinkPadProtocol, UnplugRequest) {
  auto report = pad::encode_unplug();
  EXPECT_EQ(report[0], pad::feature_unplug);
  EXPECT_TRUE(pad::is_unplug(report.data(), report.size()));
  EXPECT_TRUE(pad::is_unplug(report.data(), 2));

  EXPECT_FALSE(pad::is_unplug(nullptr, report.size()));
  EXPECT_FALSE(pad::is_unplug(report.data(), 1));
  const auto state = pad::encode_host_state({});
  EXPECT_FALSE(pad::is_unplug(state.data(), state.size()));
  report[1] = 9;
  EXPECT_FALSE(pad::is_unplug(report.data(), report.size()));
}

/**
 * @brief Motion converts into the pad's axis frame at the served calibration, saturating at the int16 range.
 */
TEST(GameLinkPadProtocol, MotionUsesPadFrameAndCalibration) {
  // One g along Moonlight Y (device Z) is 4096 counts.
  const auto accel = pad::motion_to_device(pad::kind_e::switch_pro, pad::motion_accel, 0.0f, 9.807f, 0.0f);
  ASSERT_TRUE(accel.has_value());
  EXPECT_EQ((*accel)[0], 0);
  EXPECT_EQ((*accel)[1], 0);
  EXPECT_EQ((*accel)[2], 4096);

  // 936 deg/s about Moonlight X is -13371 counts about device Y.
  const auto gyro = pad::motion_to_device(pad::kind_e::switch_pro, pad::motion_gyro, 936.0f, 0.0f, -93.6f);
  ASSERT_TRUE(gyro.has_value());
  EXPECT_EQ((*gyro)[0], 1337);
  EXPECT_EQ((*gyro)[1], -13371);
  EXPECT_EQ((*gyro)[2], 0);

  const auto saturated = pad::motion_to_device(pad::kind_e::switch_pro, pad::motion_gyro, -1e9f, 1e9f, 0.0f);
  ASSERT_TRUE(saturated.has_value());
  EXPECT_EQ((*saturated)[1], 32767);
  EXPECT_EQ((*saturated)[2], 32767);

  EXPECT_FALSE(pad::motion_to_device(pad::kind_e::switch_pro, 0x7F, 1.0f, 1.0f, 1.0f));
}

/**
 * @brief Swapping exchanges A with B and X with Y and leaves other buttons alone.
 */
TEST(GameLinkPadProtocol, SwapFaceButtons) {
  EXPECT_EQ(pad::swap_face_buttons(pad::button_a), static_cast<std::uint32_t>(pad::button_b));
  EXPECT_EQ(pad::swap_face_buttons(pad::button_b), static_cast<std::uint32_t>(pad::button_a));
  EXPECT_EQ(pad::swap_face_buttons(pad::button_x), static_cast<std::uint32_t>(pad::button_y));
  EXPECT_EQ(pad::swap_face_buttons(pad::button_y), static_cast<std::uint32_t>(pad::button_x));
  const std::uint32_t both = pad::button_a | pad::button_b | pad::button_home;
  EXPECT_EQ(pad::swap_face_buttons(both), both);
  EXPECT_EQ(pad::swap_face_buttons(pad::button_home), static_cast<std::uint32_t>(pad::button_home));
  EXPECT_EQ(pad::swap_face_buttons(0), 0u);
}

/**
 * @brief The descriptor is one application collection declaring every report the pad uses.
 */
TEST(GameLinkPadProtocol, DescriptorDeclaresAllReports) {
  const auto &descriptor = pad::switch_pro_report_descriptor();
  ASSERT_GE(descriptor.size(), 8u);
  EXPECT_EQ(descriptor[0], 0x05);
  EXPECT_EQ(descriptor[1], 0x01);
  EXPECT_EQ(descriptor[3], 0x04);  // Joystick.
  EXPECT_EQ(descriptor.back(), 0xC0);
  for (const std::uint8_t id : {pad::report_simple, pad::report_subcommand_reply, pad::report_full, pad::output_rumble_subcommand, pad::output_rumble, pad::feature_host_state, pad::feature_feedback, pad::feature_unplug}) {
    bool found = false;
    for (std::size_t i = 0; i + 1 < descriptor.size(); ++i) {
      found = found || (descriptor[i] == 0x85 && descriptor[i + 1] == id);
    }
    EXPECT_TRUE(found) << "report " << static_cast<int>(id);
  }
}

/**
 * @brief Each slot has its own locally administered address and matching serial number.
 */
TEST(GameLinkPadProtocol, AddressAndSerialPerSlot) {
  const auto first = pad::device_address(0);
  const auto second = pad::device_address(3);
  EXPECT_EQ(first[0] & 0x02, 0x02);
  EXPECT_NE(first, second);
  EXPECT_EQ(pad::serial_number(0), L"02474c504100");
  EXPECT_EQ(pad::serial_number(3), L"02474c504103");
}

/**
 * @brief A new pad is in simple mode: it sends 0x3F when the controls change, not on every tick.
 */
TEST(GameLinkPadProtocol, SimpleModeReportsChangesOnly) {
  pad::switch_pro_t device {0};
  device.tick();
  EXPECT_EQ(device.queued(), 0u);

  pad::host_state_t state;
  state.buttons = pad::button_a | pad::button_dpad_up | pad::button_dpad_right;
  state.left_y = 32767;
  state.right_trigger = 1;
  device.set_host_state(state);
  auto report = device.next_report();
  ASSERT_TRUE(report.has_value());
  ASSERT_EQ(report->size(), pad::simple_report_size);
  EXPECT_EQ((*report)[0], pad::report_simple);
  EXPECT_EQ((*report)[1], 0x01 | 0x80);  // B position and ZR.
  EXPECT_EQ((*report)[3], 1);  // Up-right.
  EXPECT_EQ((*report)[6] | ((*report)[7] << 8), 0x0001);  // Up is low in simple reports.

  // Battery-only changes do not resend controls.
  state.battery_percent = 10;
  device.set_host_state(state);
  EXPECT_EQ(device.queued(), 0u);
}

/**
 * @brief In simple mode the 0x3F report repeats about once a second, so SDL sees the pad without a button press.
 */
TEST(GameLinkPadProtocol, SimpleModeRepeatsIdleReport) {
  pad::switch_pro_t device {0};
  for (unsigned i = 1; i < pad::simple_repeat_ticks; ++i) {
    device.tick();
  }
  EXPECT_EQ(device.queued(), 0u);
  device.tick();
  ASSERT_EQ(device.queued(), 1u);
  const auto report = device.next_report();
  ASSERT_TRUE(report.has_value());
  EXPECT_EQ((*report)[0], pad::report_simple);

  // A change restarts the count, and a report already waiting is not doubled.
  pad::host_state_t state;
  state.buttons = pad::button_a;
  device.set_host_state(state);
  for (unsigned i = 0; i < pad::simple_repeat_ticks; ++i) {
    device.tick();
  }
  EXPECT_EQ(device.queued(), 1u);
}

/**
 * @brief Every D-pad combination maps to its hat value.
 */
TEST(GameLinkPadProtocol, SimpleReportHat) {
  const std::pair<std::uint32_t, std::uint8_t> cases[] = {
    {0, 8},
    {pad::button_dpad_up, 0},
    {pad::button_dpad_right, 2},
    {pad::button_dpad_down, 4},
    {pad::button_dpad_left, 6},
    {pad::button_dpad_down | pad::button_dpad_right, 3},
    {pad::button_dpad_down | pad::button_dpad_left, 5},
    {pad::button_dpad_up | pad::button_dpad_left, 7},
  };
  for (const auto &[buttons, hat] : cases) {
    pad::switch_pro_t device {0};
    pad::host_state_t state;
    state.buttons = buttons;
    device.set_host_state(state);
    EXPECT_EQ(device.simple_report()[3], hat) << buttons;
  }
}

/**
 * @brief Simple reports carry every button bit.
 */
TEST(GameLinkPadProtocol, SimpleReportButtons) {
  pad::switch_pro_t device {0};
  pad::host_state_t state;
  state.buttons = pad::button_b | pad::button_x | pad::button_y | pad::button_left_shoulder | pad::button_right_shoulder |
                  pad::button_back | pad::button_start | pad::button_left_stick | pad::button_right_stick | pad::button_home | pad::button_touchpad;
  state.left_trigger = 1;
  device.set_host_state(state);
  const auto report = device.simple_report();
  EXPECT_EQ(report[1], 0x02 | 0x04 | 0x08 | 0x10 | 0x20 | 0x40);
  EXPECT_EQ(report[2], 0x3F);
}

/**
 * @brief Switching to full mode acknowledges, then streams 0x30 reports on input and on every idle tick.
 */
TEST(GameLinkPadProtocol, FullModeStreamsReports) {
  pad::switch_pro_t device {1};
  const auto ack = reply_to(device, pad::sub_set_input_mode, {pad::report_full});
  EXPECT_EQ(ack[0], pad::report_subcommand_reply);
  EXPECT_EQ(ack[13], 0x80);
  EXPECT_EQ(ack[14], pad::sub_set_input_mode);
  auto follow = device.next_report();
  ASSERT_TRUE(follow.has_value());
  EXPECT_EQ((*follow)[0], pad::report_full);
  EXPECT_TRUE(device.feedback().full_mode);

  device.tick();
  ASSERT_EQ(device.queued(), 1u);
  device.tick();
  EXPECT_EQ(device.queued(), 1u);  // Nothing new while one is waiting.
  drain(device);

  pad::host_state_t state;
  state.buttons = pad::button_y;
  device.set_host_state(state);
  const auto report = device.next_report();
  ASSERT_TRUE(report.has_value());
  EXPECT_EQ((*report)[0], pad::report_full);
  EXPECT_EQ((*report)[3], 0x02);  // X position.

  // Back to simple mode stops the stream.
  reply_to(device, pad::sub_set_input_mode, {pad::report_simple});
  EXPECT_FALSE(device.feedback().full_mode);
  device.tick();
  EXPECT_EQ(device.queued(), 0u);
}

/**
 * @brief Full reports map buttons positionally, keep sticks positive-up and count the timer.
 */
TEST(GameLinkPadProtocol, FullReportLayout) {
  pad::switch_pro_t device {0};
  pad::host_state_t state;
  state.buttons = pad::button_a | pad::button_b | pad::button_x | pad::button_right_shoulder | pad::button_back | pad::button_start |
                  pad::button_left_stick | pad::button_right_stick | pad::button_home | pad::button_misc | pad::button_dpad_down |
                  pad::button_dpad_up | pad::button_dpad_left | pad::button_dpad_right | pad::button_left_shoulder;
  state.left_trigger = 200;
  state.right_trigger = 1;
  state.left_x = 32767;
  state.left_y = -32767;
  device.set_host_state(state);
  drain(device);

  const auto first = device.full_report();
  const auto second = device.full_report();
  EXPECT_EQ(static_cast<std::uint8_t>(second[1] - first[1]), 1);
  EXPECT_EQ(first[3], 0x04 | 0x08 | 0x01 | 0x40 | 0x80);  // B, A, Y, R, ZR.
  EXPECT_EQ(first[4], 0x3F);
  EXPECT_EQ(first[5], 0x0F | 0x40 | 0x80);
  const unsigned left_x = first[6] | ((first[7] & 0x0F) << 8);
  const unsigned left_y = (first[7] >> 4) | (first[8] << 4);
  EXPECT_EQ(left_x, pad::stick_center + pad::stick_range);
  EXPECT_EQ(left_y, pad::stick_center - pad::stick_range);
  EXPECT_EQ(first[12], 0x0C);
}

/**
 * @brief Motion appears in full reports only while the host has the IMU enabled.
 */
TEST(GameLinkPadProtocol, ImuGatesMotion) {
  pad::switch_pro_t device {0};
  pad::host_state_t state;
  state.gyro = {100, -200, 300};
  device.set_host_state(state);
  drain(device);
  auto report = device.full_report();
  EXPECT_EQ(report[13 + 6], 0);

  reply_to(device, pad::sub_enable_imu, {0x01});
  EXPECT_TRUE(device.feedback().imu_enabled);
  report = device.full_report();
  for (int sample = 0; sample < 3; ++sample) {
    const auto base = 13 + sample * 12;
    EXPECT_EQ(static_cast<std::int16_t>(report[base + 6] | (report[base + 7] << 8)), 100);
    EXPECT_EQ(static_cast<std::int16_t>(report[base + 8] | (report[base + 9] << 8)), -200);
    EXPECT_EQ(static_cast<std::int16_t>(report[base + 4] | (report[base + 5] << 8)), 4096);  // Accel Z at rest.
  }
}

/**
 * @brief The battery byte carries level, charging and the Bluetooth Pro Controller connection nibble.
 */
TEST(GameLinkPadProtocol, BatteryByte) {
  struct case_t {
    std::uint8_t percent;
    std::uint8_t state;
    std::uint8_t expected;
  };

  const case_t cases[] = {
    {100, pad::battery_discharging, 0x8E},
    {40, pad::battery_discharging, 0x4E},
    {1, pad::battery_discharging, 0x2E},
    {0, pad::battery_discharging, 0x0E},
    {200, pad::battery_discharging, 0x8E},
    {60, pad::battery_charging, 0x7F},
    {10, pad::battery_full, 0x9F},
    {10, pad::battery_not_present, 0x9F},
    {50, pad::battery_not_charging, 0x4F},
    {50, pad::battery_unknown, 0x4E},
  };
  for (const auto &c : cases) {
    pad::switch_pro_t device {0};
    pad::host_state_t state;
    state.battery_percent = c.percent;
    state.battery_state = c.state;
    device.set_host_state(state);
    EXPECT_EQ(device.full_report()[2], c.expected) << static_cast<int>(c.percent) << '/' << static_cast<int>(c.state);
  }
}

/**
 * @brief Device info reports a Pro Controller with the slot's address.
 */
TEST(GameLinkPadProtocol, DeviceInfoReply) {
  pad::switch_pro_t device {2};
  const auto reply = reply_to(device, pad::sub_request_device_info);
  EXPECT_EQ(reply[13], 0x82);
  EXPECT_EQ(reply[14], pad::sub_request_device_info);
  EXPECT_EQ(reply[15 + 2], 0x03);
  const auto address = pad::device_address(2);
  EXPECT_TRUE(std::equal(address.begin(), address.end(), reply.begin() + 15 + 4));
}

/**
 * @brief SPI reads serve stick and motion calibration and colours, and erased flash elsewhere.
 */
TEST(GameLinkPadProtocol, SpiReads) {
  pad::switch_pro_t device {0};
  auto reply = reply_to(device, pad::sub_spi_read, {0x3D, 0x60, 0x00, 0x00, 18});
  EXPECT_EQ(reply[13], 0x90);
  EXPECT_EQ(reply[15], 0x3D);
  EXPECT_EQ(reply[19], 18);
  // Left stick centre (bytes 3-5 of the block) is 2048, 2048.
  EXPECT_EQ(reply[20 + 3], 0x00);
  EXPECT_EQ(reply[20 + 4], 0x08);
  EXPECT_EQ(reply[20 + 5], 0x80);

  reply = reply_to(device, pad::sub_spi_read, {0x20, 0x60, 0x00, 0x00, 24});
  EXPECT_EQ(reply[20 + 0], 0x00);
  EXPECT_EQ(reply[20 + 6] | (reply[20 + 7] << 8), pad::accel_sensitivity);
  EXPECT_EQ(reply[20 + 18] | (reply[20 + 19] << 8), pad::gyro_sensitivity);

  reply = reply_to(device, pad::sub_spi_read, {0x50, 0x60, 0x00, 0x00, 13});
  EXPECT_EQ(reply[20 + 3], 0xE6);

  reply = reply_to(device, pad::sub_spi_read, {0x10, 0x80, 0x00, 0x00, 22});
  EXPECT_EQ(reply[20], 0xFF);

  // Short blocks and oversized lengths stay inside the reply.
  reply = reply_to(device, pad::sub_spi_read, {0x3D, 0x60, 0x00, 0x00, 4});
  EXPECT_EQ(reply[20], 0xFF);
  reply = reply_to(device, pad::sub_spi_read, {0x20, 0x60, 0x00, 0x00, 4});
  EXPECT_EQ(reply[20], 0xFF);
  reply = reply_to(device, pad::sub_spi_read, {0x50, 0x60, 0x00, 0x00, 4});
  EXPECT_EQ(reply[20], 0xFF);
  reply = reply_to(device, pad::sub_spi_read, {0x00, 0x00, 0x00, 0x00, 0xFF});
  EXPECT_EQ(reply[19], pad::input_report_size - 20);

  // A read without its address is acknowledged without data.
  std::vector<std::uint8_t> short_read = subcommand(pad::sub_spi_read);
  short_read.resize(12);
  ASSERT_TRUE(device.handle_output(short_read.data(), short_read.size()));
  EXPECT_EQ(device.next_report().value()[13], 0x80);
}

/**
 * @brief Player lights are stored and read back, and unknown subcommands are acknowledged.
 */
TEST(GameLinkPadProtocol, LightsAndOtherSubcommands) {
  pad::switch_pro_t device {0};
  reply_to(device, pad::sub_set_player_lights, {0x05});
  EXPECT_EQ(device.feedback().player_lights, 0x05);
  auto reply = reply_to(device, pad::sub_get_player_lights);
  EXPECT_EQ(reply[13], 0xB1);
  EXPECT_EQ(reply[15], 0x05);
  reply = reply_to(device, pad::sub_trigger_elapsed);
  EXPECT_EQ(reply[13], 0x83);
  for (const std::uint8_t id : {pad::sub_enable_vibration, pad::sub_set_home_light, pad::sub_shipment_state, std::uint8_t {0x7E}}) {
    reply = reply_to(device, id, {0x01});
    EXPECT_EQ(reply[13], 0x80);
    EXPECT_EQ(reply[14], id);
  }
  // Subcommands that need an argument ignore a report without one.
  for (const std::uint8_t id : {pad::sub_set_input_mode, pad::sub_enable_imu, pad::sub_set_player_lights}) {
    auto report = subcommand(id);
    report.resize(11);
    ASSERT_TRUE(device.handle_output(report.data(), report.size()));
    EXPECT_EQ(device.next_report().value()[14], id);
  }
  EXPECT_EQ(device.feedback().player_lights, 0x05);
}

/**
 * @brief Rumble decodes per band with SDL's amplitude table, from both output report kinds.
 */
TEST(GameLinkPadProtocol, RumbleDecoding) {
  pad::switch_pro_t device {0};
  std::vector<std::uint8_t> report(pad::output_report_size, 0);
  report[0] = pad::output_rumble;
  // High band row 0x64 (max) on the left, low band row 68 (32861) on the right.
  const std::uint8_t left[4] = {0x00, 0xC8, 0x00, 0x40};
  const std::uint8_t right[4] = {0x00, 0x00, 0x00, 0x40 + 34};
  std::copy(std::begin(left), std::end(left), report.begin() + 2);
  std::copy(std::begin(right), std::end(right), report.begin() + 6);
  ASSERT_TRUE(device.handle_output(report.data(), report.size()));
  EXPECT_EQ(device.feedback().high_frequency, 65535);
  EXPECT_EQ(device.feedback().low_frequency, 32861);
  EXPECT_EQ(device.queued(), 0u);

  const auto neutral = subcommand(pad::sub_enable_vibration, {0x01});
  ASSERT_TRUE(device.handle_output(neutral.data(), neutral.size()));
  EXPECT_EQ(device.feedback().high_frequency, 0);
  EXPECT_EQ(device.feedback().low_frequency, 0);

  // Rows beyond the table saturate.
  report[3] = 0xFE;
  ASSERT_TRUE(device.handle_output(report.data(), report.size()));
  EXPECT_EQ(device.feedback().high_frequency, 65535);
}

/**
 * @brief Short, empty and unknown output reports are refused.
 */
TEST(GameLinkPadProtocol, RejectsUnknownOutput) {
  pad::switch_pro_t device {0};
  std::vector<std::uint8_t> report(pad::output_report_size, 0);
  EXPECT_FALSE(device.handle_output(nullptr, report.size()));
  EXPECT_FALSE(device.handle_output(report.data(), 9));
  report[0] = 0x80;  // USB handshake, not used over Bluetooth.
  EXPECT_FALSE(device.handle_output(report.data(), report.size()));
  report[0] = pad::output_rumble_subcommand;
  EXPECT_TRUE(device.handle_output(report.data(), 10));  // Rumble only, no subcommand byte.
  EXPECT_EQ(device.queued(), 0u);
}

/**
 * @brief Queued state coalesces, replies keep their order, and a stalled reader cannot grow the queue.
 */
TEST(GameLinkPadProtocol, QueueBounds) {
  pad::switch_pro_t device {0};
  enter_full_mode(device);
  pad::host_state_t state;
  for (int i = 0; i < 5; ++i) {
    state.left_x = static_cast<std::int16_t>(i * 1000);
    device.set_host_state(state);
  }
  EXPECT_EQ(device.queued(), 1u);
  EXPECT_EQ(device.host_state().left_x, 4000);
  drain(device);

  for (int i = 0; i < 20; ++i) {
    const auto report = subcommand(pad::sub_set_home_light, {static_cast<std::uint8_t>(i)});
    device.handle_output(report.data(), report.size());
    device.set_host_state(state);
  }
  EXPECT_EQ(device.queued(), 16u);
  int replies = 0;
  while (auto report = device.next_report()) {
    replies += (*report)[0] == pad::report_subcommand_reply ? 1 : 0;
  }
  EXPECT_GE(replies, 8);

  // A queue full of replies drops the oldest reply.
  for (int i = 0; i < 17; ++i) {
    const auto report = subcommand(pad::sub_set_home_light);
    device.handle_output(report.data(), report.size());
  }
  EXPECT_EQ(device.queued(), 16u);
}
