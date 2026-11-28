/**
 * @file tests/unit/test_gamelink_pad_kinds.cpp
 * @brief Tests for the GameLink pad kinds: the node layout, and the DualSense and Xbox protocols.
 */

// test includes
#include "../tests_common.h"

// standard includes
#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <utility>
#include <vector>

// local includes
#include <src/gamelink/pad/dualsense.h>
#include <src/gamelink/pad/pad.h>
#include <src/gamelink/pad/xbox.h>

namespace pad = gamelink::pad;
namespace ds = gamelink::pad::dualsense;

namespace {
  /**
   * @brief Take the newest report a pad has queued, dropping older ones.
   * @param device The pad.
   * @return The report.
   */
  std::vector<std::uint8_t> newest(pad::device_t &device) {
    std::vector<std::uint8_t> report;
    while (auto next = device.next_report()) {
      report = *next;
    }
    return report;
  }

  /**
   * @brief An output report as SDL writes it to a Bluetooth DualSense: rumble and player LEDs, CRC sealed.
   * @param low Low-frequency motor byte.
   * @param high High-frequency motor byte.
   * @param leds Player LED bits.
   * @return The report.
   */
  std::vector<std::uint8_t> dualsense_effects(std::uint8_t low, std::uint8_t high, std::uint8_t leds) {
    std::vector<std::uint8_t> report(ds::report_size, 0);
    report[0] = ds::report_state;
    report[2] = 0x10;
    report[3] = 0x02;  // Rumble replaces the audio haptics.
    report[4] = 0x10;  // Player LEDs valid.
    report[5] = high;
    report[6] = low;
    report[41] = 0x04;  // Full-strength rumble bytes.
    report[46] = leds;
    ds::seal(ds::crc_seed_output, report.data(), report.size());
    return report;
  }
}  // namespace

/**
 * @brief Nodes 0-3 are Switch Pro pads, 4-7 DualSense, 8-11 Xbox, and the factory follows that.
 */
TEST(GameLinkPadKinds, NodeLayout) {
  EXPECT_EQ(pad::node_count, 12u);
  EXPECT_EQ(pad::kind_of_node(0), pad::kind_e::switch_pro);
  EXPECT_EQ(pad::kind_of_node(3), pad::kind_e::switch_pro);
  EXPECT_EQ(pad::kind_of_node(4), pad::kind_e::dualsense);
  EXPECT_EQ(pad::kind_of_node(7), pad::kind_e::dualsense);
  EXPECT_EQ(pad::kind_of_node(8), pad::kind_e::xbox);
  EXPECT_EQ(pad::kind_of_node(11), pad::kind_e::xbox);
  for (unsigned node = 0; node < pad::node_count; ++node) {
    const auto device = pad::make_device(node);
    ASSERT_TRUE(device);
    EXPECT_EQ(device->kind(), pad::kind_of_node(node));
    EXPECT_EQ(device->serial(), pad::serial_number(node));
  }
  EXPECT_EQ(pad::make_device(4)->vendor_id(), 0x054C);
  EXPECT_EQ(pad::make_device(4)->product_id(), 0x0CE6);
  EXPECT_EQ(pad::make_device(8)->vendor_id(), 0x045E);
  EXPECT_EQ(pad::make_device(8)->product_id(), 0x0B13);
}

/**
 * @brief The CRC is zlib's CRC-32 over the seed byte and the data.
 */
TEST(GameLinkPadKinds, DualSenseCrc) {
  // The standard check value: CRC-32 of "123456789" is 0xCBF43926 (the seed byte is just the first byte).
  const std::uint8_t digits[] = {'2', '3', '4', '5', '6', '7', '8', '9'};
  EXPECT_EQ(ds::crc32('1', digits, sizeof(digits)), 0xCBF43926u);
  std::array<std::uint8_t, 10> report {0x31, 1, 2, 3, 4, 5};
  ds::seal(ds::crc_seed_input, report.data(), report.size());
  EXPECT_TRUE(ds::sealed(ds::crc_seed_input, report.data(), report.size()));
  EXPECT_FALSE(ds::sealed(ds::crc_seed_output, report.data(), report.size()));
  report[2] ^= 0x01;
  EXPECT_FALSE(ds::sealed(ds::crc_seed_input, report.data(), report.size()));
}

/**
 * @brief A DualSense streams a sealed 0x31 report from the start, so SDL takes the enhanced path.
 */
TEST(GameLinkPadKinds, DualSenseStreamsFromStart) {
  pad::dualsense_t device {4};
  const auto report = newest(device);
  ASSERT_EQ(report.size(), ds::report_size);
  EXPECT_EQ(report[0], ds::report_state);
  EXPECT_TRUE(ds::sealed(ds::crc_seed_input, report.data(), report.size()));
  EXPECT_EQ(report[2], 0x80);  // Sticks centred.
  EXPECT_EQ(report[5], 0x80);
  EXPECT_EQ(report[9] & 0x0F, 8);  // Hat released.
  EXPECT_EQ(report[34], 0x80);  // No touch.
  EXPECT_EQ(report[38], 0x80);
  // At rest the accelerometer reads one g on Y.
  EXPECT_EQ(static_cast<std::int16_t>(pad::get_u16(&report[25])), 8192);
  // The timer keeps a report waiting for every read.
  device.tick();
  EXPECT_EQ(device.queued(), 1u);
}

/**
 * @brief Buttons, sticks, triggers and the hat land where SDL reads them.
 */
TEST(GameLinkPadKinds, DualSenseControls) {
  pad::dualsense_t device {4};
  pad::host_state_t state = pad::resting_state(pad::kind_e::dualsense);
  state.buttons = pad::button_a | pad::button_y | pad::button_dpad_up | pad::button_dpad_right | pad::button_left_shoulder |
                  pad::button_start | pad::button_home | pad::button_touchpad | pad::button_misc;
  state.left_x = 32767;
  state.left_y = 32767;  // Up.
  state.right_trigger = 200;
  device.set_host_state(state);
  const auto r = newest(device);
  EXPECT_EQ(r[2], 0xFF);
  EXPECT_EQ(r[3], 0x00);  // The pad's Y grows downward.
  EXPECT_EQ(r[7], 200);
  EXPECT_EQ(r[9], 0x20 | 0x80 | 1);  // Cross, Triangle, north-east.
  EXPECT_EQ(r[10], 0x01 | 0x08 | 0x20);  // L1, R2 digital, Options.
  EXPECT_EQ(r[11], 0x01 | 0x02 | 0x04);  // PS, touchpad click, mute.
  EXPECT_TRUE(ds::sealed(ds::crc_seed_input, r.data(), r.size()));
}

/**
 * @brief Battery byte: level 0-10 in the low nibble, 0 on battery, 1 charging, 2 full.
 */
TEST(GameLinkPadKinds, DualSenseBattery) {
  pad::dualsense_t device {4};
  pad::host_state_t state = pad::resting_state(pad::kind_e::dualsense);
  state.battery_percent = 47;
  state.battery_state = pad::battery_discharging;
  device.set_host_state(state);
  EXPECT_EQ(newest(device)[54], 0x04);
  state.battery_state = pad::battery_charging;
  device.set_host_state(state);
  EXPECT_EQ(newest(device)[54], 0x14);
  state.battery_percent = 100;
  state.battery_state = pad::battery_full;
  device.set_host_state(state);
  EXPECT_EQ(newest(device)[54], 0x2A);
}

/**
 * @brief The sensor timestamp only moves forward, by real time across ticks.
 */
TEST(GameLinkPadKinds, DualSenseTimestamp) {
  pad::dualsense_t device {4};
  const auto timestamp = [](const std::vector<std::uint8_t> &r) {
    return static_cast<std::uint32_t>(r[29] | (r[30] << 8) | (r[31] << 16) | (r[32] << 24));
  };
  const auto first = timestamp(newest(device));
  device.set_host_state(pad::resting_state(pad::kind_e::dualsense));
  const auto second = timestamp(newest(device));
  device.tick();
  const auto third = timestamp(newest(device));
  EXPECT_GT(second, first);
  EXPECT_GE(third, first + pad::dualsense_t::report_period_ms * ds::timestamp_units_per_ms);
}

/**
 * @brief SDL's three feature reads: pairing address, firmware version and an IMU calibration it accepts.
 */
TEST(GameLinkPadKinds, DualSenseFeatures) {
  pad::dualsense_t device {5};
  const auto pairing = device.get_feature(ds::feature_pairing);
  ASSERT_TRUE(pairing);
  ASSERT_EQ(pairing->size(), ds::pairing_size);
  const auto address = pad::device_address(5);
  EXPECT_EQ((*pairing)[1], address[5]);  // Least significant byte first.
  EXPECT_EQ((*pairing)[6], address[0]);
  EXPECT_TRUE(ds::sealed(ds::crc_seed_feature, pairing->data(), pairing->size()));

  const auto firmware = device.get_feature(ds::feature_firmware);
  ASSERT_TRUE(firmware);
  EXPECT_EQ(pad::get_u16(&(*firmware)[44]), ds::firmware_version);

  EXPECT_FALSE(device.feedback().imu_enabled);
  const auto calibration = device.get_feature(ds::feature_calibration);
  ASSERT_TRUE(calibration);
  ASSERT_EQ(calibration->size(), ds::calibration_size);
  const auto s16 = [&](int offset) {
    return static_cast<std::int16_t>(pad::get_u16(&(*calibration)[offset]));
  };
  // SDL: gyro sensitivity = (speed+ + speed-) * 1024 / (plus - minus) must be 64; accel = 16384 / (plus - minus) must be 1.
  EXPECT_EQ((s16(19) + s16(21)) * 1024 / (s16(7) - s16(9)), 64);
  EXPECT_EQ(16384 / (s16(23) - s16(25)), 1);
  EXPECT_EQ(s16(1), 0);
  EXPECT_TRUE(device.feedback().imu_enabled);

  EXPECT_FALSE(device.get_feature(0x03));
}

/**
 * @brief Rumble and player LEDs come from SDL's sealed 0x31 output; a report without a valid CRC is ignored.
 */
TEST(GameLinkPadKinds, DualSenseRumble) {
  pad::dualsense_t device {4};
  auto effects = dualsense_effects(0x80, 0x40, 0x04);
  EXPECT_TRUE(device.handle_output(effects.data(), effects.size()));
  EXPECT_EQ(device.feedback().low_frequency, 0x80 * 257);
  EXPECT_EQ(device.feedback().high_frequency, 0x40 * 257);
  EXPECT_EQ(device.feedback().player_lights, 0x04);

  // SDL's keepalive tickle: 31 02 00..., no valid CRC.
  std::vector<std::uint8_t> tickle(ds::report_size, 0);
  tickle[0] = ds::report_state;
  tickle[1] = 0x02;
  EXPECT_FALSE(device.handle_output(tickle.data(), tickle.size()));
  EXPECT_EQ(device.feedback().low_frequency, 0x80 * 257);

  // An LED-only update leaves the motors alone.
  effects = dualsense_effects(0, 0, 0x01);
  effects[3] = 0;
  effects[41] = 0;
  ds::seal(ds::crc_seed_output, effects.data(), effects.size());
  EXPECT_TRUE(device.handle_output(effects.data(), effects.size()));
  EXPECT_EQ(device.feedback().low_frequency, 0x80 * 257);
  EXPECT_EQ(device.feedback().player_lights, 0x01);
}

/**
 * @brief DualSense motion is SDL's frame scaled: gyro x16 per deg/s, accel 8192 per g.
 */
TEST(GameLinkPadKinds, DualSenseMotion) {
  const auto gyro = pad::motion_to_device(pad::kind_e::dualsense, pad::motion_gyro, 1.0f, -2.5f, 100.0f);
  ASSERT_TRUE(gyro);
  EXPECT_EQ((*gyro)[0], 16);
  EXPECT_EQ((*gyro)[1], -40);
  EXPECT_EQ((*gyro)[2], 1600);
  const auto accel = pad::motion_to_device(pad::kind_e::dualsense, pad::motion_accel, 0.0f, 9.80665f, -4.903325f);
  ASSERT_TRUE(accel);
  EXPECT_EQ((*accel)[1], 8192);
  EXPECT_EQ((*accel)[2], -4096);
  EXPECT_FALSE(pad::motion_to_device(pad::kind_e::xbox, pad::motion_gyro, 1.0f, 1.0f, 1.0f));
}

/**
 * @brief The Xbox state report is 17 bytes with the Bluetooth layout SDL parses.
 */
TEST(GameLinkPadKinds, XboxState) {
  pad::xbox_t device {8};
  pad::host_state_t state = pad::resting_state(pad::kind_e::xbox);
  state.buttons = pad::button_a | pad::button_y | pad::button_right_shoulder | pad::button_back | pad::button_home |
                  pad::button_right_stick | pad::button_misc | pad::button_dpad_down;
  state.left_x = -32768;
  state.left_y = 32767;  // Up.
  state.left_trigger = 255;
  device.set_host_state(state);
  const auto r = device.state_report();
  EXPECT_EQ(r.size(), 17u);
  EXPECT_EQ(r[0], 0x01);
  EXPECT_EQ(pad::get_u16(&r[1]), 0);
  EXPECT_EQ(pad::get_u16(&r[3]), 1);  // The pad's Y grows downward; negating 32767 lands one short of 0.
  EXPECT_EQ(pad::get_u16(&r[5]), 0x8000);
  EXPECT_EQ(pad::get_u16(&r[9]), 1023);  // 10-bit trigger.
  EXPECT_EQ(r[13], 5);  // Hat south.
  EXPECT_EQ(r[14], 0x01 | 0x10 | 0x80);  // A, Y, RB.
  EXPECT_EQ(r[15], 0x04 | 0x10 | 0x40);  // View, Guide, RS.
  EXPECT_EQ(r[16], 0x01);  // Share.
}

/**
 * @brief Xbox battery: four levels and the power source, sent at open, on change and every few seconds.
 */
TEST(GameLinkPadKinds, XboxBattery) {
  pad::host_state_t state;
  state.battery_percent = 100;
  state.battery_state = pad::battery_discharging;
  EXPECT_EQ(pad::xbox::battery_byte(state), 0x07);
  state.battery_state = pad::battery_charging;
  EXPECT_EQ(pad::xbox::battery_byte(state), 0x03);
  state.battery_percent = 30;
  state.battery_state = pad::battery_discharging;
  EXPECT_EQ(pad::xbox::battery_byte(state), 0x05);

  pad::xbox_t device {8};
  auto first = device.next_report();
  ASSERT_TRUE(first);
  EXPECT_EQ((*first)[0], 0x04);  // Battery first, then state.
  while (device.next_report()) {}
  for (unsigned tick = 0; tick < pad::xbox::battery_repeat_ms / pad::xbox_t::report_period_ms; ++tick) {
    device.tick();
  }
  bool battery_seen = false;
  while (auto report = device.next_report()) {
    battery_seen |= (*report)[0] == 0x04;
  }
  EXPECT_TRUE(battery_seen);
}

/**
 * @brief Xbox rumble: magnitudes 0-100 in bytes 4 and 5 of output 0x03.
 */
TEST(GameLinkPadKinds, XboxRumble) {
  pad::xbox_t device {8};
  const std::vector<std::uint8_t> rumble {0x03, 0x0F, 0, 0, 100, 50, 0xFF, 0x00, 0xEB};
  EXPECT_TRUE(device.handle_output(rumble.data(), rumble.size()));
  EXPECT_EQ(device.feedback().low_frequency, 65500);
  EXPECT_EQ(device.feedback().high_frequency, 32750);
}

namespace {
  /**
   * @brief Report sizes a HID report descriptor declares.
   * @param d The descriptor.
   * @return Bits per (main item tag, report ID); main item tags are 0x80 input, 0x90 output, 0xB0 feature.
   */
  std::map<std::pair<std::uint8_t, std::uint8_t>, unsigned> report_bits(const std::vector<std::uint8_t> &d) {
    std::map<std::pair<std::uint8_t, std::uint8_t>, unsigned> bits;
    unsigned size = 0;
    unsigned count = 0;
    std::uint8_t id = 0;
    for (std::size_t i = 0; i < d.size();) {
      const std::uint8_t prefix = d[i];
      const std::size_t length = (prefix & 0x03) == 3 ? 4 : prefix & 0x03;
      unsigned value = 0;
      for (std::size_t b = 0; b < length && i + 1 + b < d.size(); ++b) {
        value |= static_cast<unsigned>(d[i + 1 + b]) << (8 * b);
      }
      switch (prefix & 0xFC) {
        case 0x74:  // Report Size.
          size = value;
          break;
        case 0x94:  // Report Count.
          count = value;
          break;
        case 0x84:  // Report ID.
          id = static_cast<std::uint8_t>(value);
          break;
        case 0x80:  // Input.
        case 0x90:  // Output.
        case 0xB0:  // Feature.
          bits[{static_cast<std::uint8_t>(prefix & 0xFC), id}] += size * count;
          break;
        default:
          break;
      }
      i += 1 + length;
    }
    return bits;
  }
}  // namespace

/**
 * @brief The Xbox descriptor is the real controller's Bluetooth one, whose reports match what the pad sends and reads.
 */
TEST(GameLinkPadKinds, XboxDescriptorMatchesReports) {
  const auto &d = pad::xbox::report_descriptor();
  // The usages xinputhid reads: X/Y and Z/Rz sticks, Brake and Accelerator triggers, the hat, 15 buttons and Record.
  const std::vector<std::uint8_t> sticks {0x09, 0x30, 0x09, 0x31};
  const std::vector<std::uint8_t> right_stick {0x09, 0x32, 0x09, 0x35};
  const std::vector<std::uint8_t> brake {0x05, 0x02, 0x09, 0xC5};
  const std::vector<std::uint8_t> share {0x05, 0x0C, 0x0A, 0xB2, 0x00};
  for (const auto *needle : {&sticks, &right_stick, &brake, &share}) {
    EXPECT_NE(std::search(d.begin(), d.end(), needle->begin(), needle->end()), d.end());
  }
  const auto bits = report_bits(d);
  EXPECT_EQ(bits.at({0x80, pad::xbox::report_state}), (pad::xbox::state_size - 1) * 8);
  EXPECT_EQ(bits.at({0x90, pad::xbox::output_rumble}), (pad::xbox::rumble_size - 1) * 8);
  EXPECT_EQ(bits.at({0x80, pad::xbox::report_battery}), (pad::xbox::battery_size - 1) * 8);
  for (const auto id : {pad::feature_host_state, pad::feature_feedback, pad::feature_unplug}) {
    EXPECT_EQ(bits.at({0xB0, id}), (pad::feature_report_size - 1) * 8);
  }
  // Reads always return the longest input report, so the state report must be it.
  for (const auto &[key, value] : bits) {
    if (key.first == 0x80) {
      EXPECT_LE(value, bits.at({0x80, pad::xbox::report_state}));
    }
  }
  EXPECT_EQ(d.back(), 0xC0);
}

/**
 * @brief Every kind's descriptor declares the GameLink feature reports and a gamepad collection.
 */
TEST(GameLinkPadKinds, Descriptors) {
  for (unsigned node : {0u, 4u, 8u}) {
    const auto device = pad::make_device(node);
    const auto &d = device->report_descriptor();
    ASSERT_GE(d.size(), 6u);
    EXPECT_EQ(d[0], 0x05);  // Usage Page (Generic Desktop).
    EXPECT_EQ(d[1], 0x01);
    EXPECT_TRUE(d[3] == 0x04 || d[3] == 0x05);  // Joystick or Gamepad.
    const auto declares = [&d](std::uint8_t id) {
      for (std::size_t i = 0; i + 1 < d.size(); ++i) {
        if (d[i] == 0x85 && d[i + 1] == id) {
          return true;
        }
      }
      return false;
    };
    EXPECT_TRUE(declares(pad::feature_host_state));
    EXPECT_TRUE(declares(pad::feature_feedback));
    EXPECT_TRUE(declares(pad::feature_unplug));
  }
}
