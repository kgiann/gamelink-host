/**
 * @file src/gamelink/pad/switch_pro.cpp
 * @brief Switch Pro Controller protocol shared by the GameLink pad driver and the host.
 *
 * @details Calibration data, the rumble amplitude table, motion scaling and the positional button
 * mapping are adapted from Nonary/libvirtualgamepad (driver/src/switch_pro.cpp),
 * Copyright (c) 2026 Chase Payne, MIT licence:
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy of this software and
 * associated documentation files (the "Software"), to deal in the Software without restriction,
 * including without limitation the rights to use, copy, modify, merge, publish, distribute,
 * sublicense, and/or sell copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions: The above copyright notice and this
 * permission notice shall be included in all copies or substantial portions of the Software.
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND.
 */
// local includes
#include "switch_pro.h"

// standard includes
#include <algorithm>
#include <cmath>
#include <cstring>

namespace gamelink::pad {
  namespace {
    constexpr std::uint8_t feature_version = 1;  ///< Layout version of the GameLink feature reports.
    constexpr std::size_t max_queued_reports = 16;  ///< Reports kept for a reader that has fallen behind.

    // Right status byte of the 0x30 report.
    constexpr std::uint8_t switch_y = 0x01;
    constexpr std::uint8_t switch_x = 0x02;
    constexpr std::uint8_t switch_b = 0x04;
    constexpr std::uint8_t switch_a = 0x08;
    constexpr std::uint8_t switch_r = 0x40;
    constexpr std::uint8_t switch_zr = 0x80;
    // Shared status byte.
    constexpr std::uint8_t switch_minus = 0x01;
    constexpr std::uint8_t switch_plus = 0x02;
    constexpr std::uint8_t switch_rs = 0x04;
    constexpr std::uint8_t switch_ls = 0x08;
    constexpr std::uint8_t switch_home = 0x10;
    constexpr std::uint8_t switch_capture = 0x20;
    // Left status byte.
    constexpr std::uint8_t switch_down = 0x01;
    constexpr std::uint8_t switch_up = 0x02;
    constexpr std::uint8_t switch_right = 0x04;
    constexpr std::uint8_t switch_left = 0x08;
    constexpr std::uint8_t switch_l = 0x40;
    constexpr std::uint8_t switch_zl = 0x80;

    constexpr std::uint8_t amplitude_max = 0x64;  ///< Highest amplitude row in the Switch rumble encoding.

    /**
     * @brief SDL and Steam's rumble amplitude thresholds, indexed by the row carried in the report.
     */
    constexpr std::uint16_t amplitude_by_index[amplitude_max + 1] = {
      0,
      514,
      775,
      921,
      1096,
      1303,
      1550,
      1843,
      2192,
      2606,
      3100,
      3686,
      4383,
      5213,
      6199,
      7372,
      7698,
      8039,
      8395,
      8767,
      9155,
      9560,
      9984,
      10426,
      10887,
      11369,
      11873,
      12398,
      12947,
      13520,
      14119,
      14744,
      15067,
      15397,
      15734,
      16079,
      16431,
      16790,
      17158,
      17534,
      17918,
      18310,
      18711,
      19121,
      19540,
      19967,
      20405,
      20851,
      21308,
      21775,
      22251,
      22739,
      23236,
      23745,
      24265,
      24797,
      25340,
      25894,
      26462,
      27041,
      27633,
      28238,
      28856,
      29488,
      30134,
      30794,
      31468,
      32157,
      32861,
      33581,
      34316,
      35068,
      35836,
      36620,
      37422,
      38242,
      39079,
      39935,
      40809,
      41703,
      42616,
      43549,
      44503,
      45477,
      46473,
      47491,
      48531,
      49593,
      50679,
      51789,
      52923,
      54082,
      55266,
      56476,
      57713,
      58977,
      60268,
      61588,
      62936,
      64315,
      65535
    };

    /**
     * @brief Store a 16-bit value little-endian.
     * @param out Destination.
     * @param value The value.
     */
    void put_u16(std::uint8_t *out, std::uint16_t value) {
      out[0] = static_cast<std::uint8_t>(value & 0xFF);
      out[1] = static_cast<std::uint8_t>(value >> 8);
    }

    /**
     * @brief Load a little-endian 16-bit value.
     * @param in Source.
     * @return The value.
     */
    std::uint16_t get_u16(const std::uint8_t *in) {
      return static_cast<std::uint16_t>(in[0] | (in[1] << 8));
    }

    /**
     * @brief Saturate a 64-bit value to the int16 range.
     * @param value The value.
     * @return The saturated value.
     */
    std::int16_t clamp_i16(std::int64_t value) {
      return static_cast<std::int16_t>(std::clamp<std::int64_t>(value, INT16_MIN, INT16_MAX));
    }

    /**
     * @brief Map a signed normalised axis onto the 12-bit stick range around centre.
     * @param value Axis value, positive right or up.
     * @return The 12-bit stick value.
     */
    std::uint16_t to_stick(std::int16_t value) {
      const std::int32_t scaled = stick_center + (static_cast<std::int32_t>(value) * stick_range) / 32767;
      return static_cast<std::uint16_t>(std::clamp<std::int32_t>(scaled, 0, 4095));
    }

    /**
     * @brief Pack two 12-bit values into the three-byte layout the pad uses for sticks and calibration.
     * @param out Destination, three bytes.
     * @param first First value.
     * @param second Second value.
     */
    void pack_12(std::uint8_t *out, std::uint16_t first, std::uint16_t second) {
      out[0] = static_cast<std::uint8_t>(first & 0xFF);
      out[1] = static_cast<std::uint8_t>(((first >> 8) & 0x0F) | ((second & 0x0F) << 4));
      out[2] = static_cast<std::uint8_t>((second >> 4) & 0xFF);
    }

    /**
     * @brief Serve the emulated SPI flash a host reads calibration and colours from.
     * @details Anything not modelled reads as erased flash (0xFF), which hosts treat as unset.
     * @param address SPI address.
     * @param length Bytes to read.
     * @param out Destination, `length` bytes.
     */
    void read_spi(std::uint32_t address, std::uint8_t length, std::uint8_t *out) {
      std::memset(out, 0xFF, length);
      switch (address) {
        case 0x603D:
          // Factory stick calibration: left is max-above, centre, min-below; right is centre, min-below, max-above.
          if (length >= 18) {
            pack_12(out + 0, stick_range, stick_range);
            pack_12(out + 3, stick_center, stick_center);
            pack_12(out + 6, stick_range, stick_range);
            pack_12(out + 9, stick_center, stick_center);
            pack_12(out + 12, stick_range, stick_range);
            pack_12(out + 15, stick_range, stick_range);
          }
          break;
        case 0x6020:
          // Factory motion calibration: zero offsets, nominal sensitivity.
          if (length >= 24) {
            std::memset(out, 0, length);
            for (int axis = 0; axis < 3; ++axis) {
              put_u16(out + 6 + axis * 2, static_cast<std::uint16_t>(accel_sensitivity));
              put_u16(out + 18 + axis * 2, static_cast<std::uint16_t>(gyro_sensitivity));
            }
          }
          break;
        case 0x6050:
          // Body, button, left grip and right grip colours.
          if (length >= 6) {
            const std::uint8_t colours[12] = {0x32, 0x32, 0x32, 0xE6, 0xE6, 0xE6, 0x32, 0x32, 0x32, 0x32, 0x32, 0x32};
            std::memcpy(out, colours, std::min<std::size_t>(length, sizeof(colours)));
          }
          break;
        default:
          break;
      }
    }

    /**
     * @brief Status byte: battery level in the high nibble, connection info in the low nibble.
     * @details Level is 0-8 in even steps with bit 4 meaning charging. The low nibble 0xE is a Pro
     * Controller on Bluetooth; bit 0 says it is powered from a cable.
     * @param state The host state.
     * @return The status byte.
     */
    std::uint8_t battery_byte(const host_state_t &state) {
      const unsigned percent = state.battery_percent > 100 ? 100u : state.battery_percent;
      std::uint8_t level = percent == 0 ? 0 : static_cast<std::uint8_t>(2u * ((percent + 24u) / 25u));
      bool charging = false;
      bool cable = false;
      switch (state.battery_state) {
        case battery_charging:
          charging = true;
          cable = true;
          break;
        case battery_full:
        case battery_not_present:
          charging = true;
          cable = true;
          level = 8;
          break;
        case battery_not_charging:
          cable = true;
          break;
        default:
          break;
      }
      return static_cast<std::uint8_t>((level << 4) | (charging ? 0x10 : 0x00) | 0x0E | (cable ? 0x01 : 0x00));
    }

    /**
     * @brief Hat value for the simple report's D-pad.
     * @param buttons Moonlight button flags.
     * @return 0 up, clockwise to 7 up-left, 8 centred.
     */
    std::uint8_t hat(std::uint32_t buttons) {
      const bool up = buttons & button_dpad_up;
      const bool down = buttons & button_dpad_down;
      const bool left = buttons & button_dpad_left;
      const bool right = buttons & button_dpad_right;
      if (up && right) {
        return 1;
      }
      if (down && right) {
        return 3;
      }
      if (down && left) {
        return 5;
      }
      if (up && left) {
        return 7;
      }
      if (up) {
        return 0;
      }
      if (right) {
        return 2;
      }
      if (down) {
        return 4;
      }
      if (left) {
        return 6;
      }
      return 8;
    }

    /**
     * @brief Map a signed axis to the simple report's unsigned 16-bit axis, centre 0x8000.
     * @param value Axis value.
     * @param invert Invert the axis (simple reports are positive-down vertically).
     * @return The unsigned axis value.
     */
    std::uint16_t simple_axis(std::int16_t value, bool invert) {
      const std::int32_t signed_value = invert ? -static_cast<std::int32_t>(value) : value;
      return static_cast<std::uint16_t>(std::clamp<std::int32_t>(0x8000 + signed_value, 0, 0xFFFF));
    }
  }  // namespace

  std::array<std::uint8_t, feature_report_size> encode_host_state(const host_state_t &state) {
    std::array<std::uint8_t, feature_report_size> out {};
    out[0] = feature_host_state;
    out[1] = feature_version;
    out[2] = static_cast<std::uint8_t>(state.buttons & 0xFF);
    out[3] = static_cast<std::uint8_t>((state.buttons >> 8) & 0xFF);
    out[4] = static_cast<std::uint8_t>((state.buttons >> 16) & 0xFF);
    out[5] = static_cast<std::uint8_t>((state.buttons >> 24) & 0xFF);
    out[6] = state.left_trigger;
    out[7] = state.right_trigger;
    put_u16(&out[8], static_cast<std::uint16_t>(state.left_x));
    put_u16(&out[10], static_cast<std::uint16_t>(state.left_y));
    put_u16(&out[12], static_cast<std::uint16_t>(state.right_x));
    put_u16(&out[14], static_cast<std::uint16_t>(state.right_y));
    for (int axis = 0; axis < 3; ++axis) {
      put_u16(&out[16 + axis * 2], static_cast<std::uint16_t>(state.accel[axis]));
      put_u16(&out[22 + axis * 2], static_cast<std::uint16_t>(state.gyro[axis]));
    }
    out[28] = state.battery_percent;
    out[29] = state.battery_state;
    return out;
  }

  std::optional<host_state_t> decode_host_state(const std::uint8_t *data, std::size_t size) {
    if (data == nullptr || size < 30 || data[0] != feature_host_state || data[1] != feature_version) {
      return std::nullopt;
    }
    host_state_t state;
    state.buttons = static_cast<std::uint32_t>(data[2]) | (static_cast<std::uint32_t>(data[3]) << 8) |
                    (static_cast<std::uint32_t>(data[4]) << 16) | (static_cast<std::uint32_t>(data[5]) << 24);
    state.left_trigger = data[6];
    state.right_trigger = data[7];
    state.left_x = static_cast<std::int16_t>(get_u16(&data[8]));
    state.left_y = static_cast<std::int16_t>(get_u16(&data[10]));
    state.right_x = static_cast<std::int16_t>(get_u16(&data[12]));
    state.right_y = static_cast<std::int16_t>(get_u16(&data[14]));
    for (int axis = 0; axis < 3; ++axis) {
      state.accel[axis] = static_cast<std::int16_t>(get_u16(&data[16 + axis * 2]));
      state.gyro[axis] = static_cast<std::int16_t>(get_u16(&data[22 + axis * 2]));
    }
    state.battery_percent = data[28];
    state.battery_state = data[29];
    return state;
  }

  std::array<std::uint8_t, feature_report_size> encode_feedback(const feedback_t &feedback) {
    std::array<std::uint8_t, feature_report_size> out {};
    out[0] = feature_feedback;
    out[1] = feature_version;
    put_u16(&out[2], feedback.low_frequency);
    put_u16(&out[4], feedback.high_frequency);
    out[6] = feedback.player_lights;
    out[7] = static_cast<std::uint8_t>((feedback.imu_enabled ? 0x01 : 0x00) | (feedback.full_mode ? 0x02 : 0x00));
    return out;
  }

  std::optional<feedback_t> decode_feedback(const std::uint8_t *data, std::size_t size) {
    if (data == nullptr || size < 8 || data[0] != feature_feedback || data[1] != feature_version) {
      return std::nullopt;
    }
    feedback_t feedback;
    feedback.low_frequency = get_u16(&data[2]);
    feedback.high_frequency = get_u16(&data[4]);
    feedback.player_lights = data[6];
    feedback.imu_enabled = data[7] & 0x01;
    feedback.full_mode = data[7] & 0x02;
    return feedback;
  }

  std::array<std::uint8_t, feature_report_size> encode_unplug() {
    std::array<std::uint8_t, feature_report_size> out {};
    out[0] = feature_unplug;
    out[1] = feature_version;
    return out;
  }

  bool is_unplug(const std::uint8_t *data, std::size_t size) {
    return data != nullptr && size >= 2 && data[0] == feature_unplug && data[1] == feature_version;
  }

  std::uint32_t swap_face_buttons(std::uint32_t buttons) {
    constexpr std::uint32_t face = button_a | button_b | button_x | button_y;
    std::uint32_t result = buttons & ~face;
    result |= (buttons & button_a) ? button_b : 0;
    result |= (buttons & button_b) ? button_a : 0;
    result |= (buttons & button_x) ? button_y : 0;
    result |= (buttons & button_y) ? button_x : 0;
    return result;
  }

  std::optional<std::array<std::int16_t, 3>> motion_to_device(std::uint8_t type, float x, float y, float z) {
    // Moonlight sends m/s^2 and deg/s; work in thousandths so the integer scaling below matches the calibration.
    const auto milli = [](float value) {
      return std::llround(static_cast<double>(value) * 1000.0);
    };
    std::int64_t scale_num;
    std::int64_t scale_den;
    if (type == motion_accel) {
      scale_num = 4096;  // Counts per g.
      scale_den = 9807;  // Milli-m/s^2 per g.
    } else if (type == motion_gyro) {
      scale_num = gyro_sensitivity;  // Counts per deg/s is sensitivity / 936.
      scale_den = 936 * 1000;
    } else {
      return std::nullopt;
    }
    const auto convert = [&](std::int64_t value) {
      return clamp_i16(value * scale_num / scale_den);
    };
    return std::array<std::int16_t, 3> {convert(-milli(z)), convert(-milli(x)), convert(milli(y))};
  }

  const std::vector<std::uint8_t> &report_descriptor() {
    static const std::vector<std::uint8_t> descriptor = [] {
      std::vector<std::uint8_t> d = {
        0x05,
        0x01,  // Usage Page (Generic Desktop)
        0x09,
        0x04,  // Usage (Joystick)
        0xA1,
        0x01,  // Collection (Application)

        // 0x3F simple state: 16 buttons, a hat and four 16-bit axes, so plain HID clients see a joystick.
        0x85,
        report_simple,  //   Report ID
        0x05,
        0x09,  //   Usage Page (Button)
        0x19,
        0x01,  //   Usage Minimum (1)
        0x29,
        0x10,  //   Usage Maximum (16)
        0x15,
        0x00,  //   Logical Minimum (0)
        0x25,
        0x01,  //   Logical Maximum (1)
        0x75,
        0x01,  //   Report Size (1)
        0x95,
        0x10,  //   Report Count (16)
        0x81,
        0x02,  //   Input (Data, Variable, Absolute)
        0x05,
        0x01,  //   Usage Page (Generic Desktop)
        0x09,
        0x39,  //   Usage (Hat Switch)
        0x15,
        0x00,  //   Logical Minimum (0)
        0x25,
        0x07,  //   Logical Maximum (7)
        0x35,
        0x00,  //   Physical Minimum (0)
        0x46,
        0x3B,
        0x01,  //   Physical Maximum (315)
        0x65,
        0x14,  //   Unit (Degrees)
        0x75,
        0x04,  //   Report Size (4)
        0x95,
        0x01,  //   Report Count (1)
        0x81,
        0x42,  //   Input (Data, Variable, Absolute, Null State)
        0x65,
        0x00,  //   Unit (None)
        0x75,
        0x04,  //   Report Size (4)
        0x95,
        0x01,  //   Report Count (1)
        0x81,
        0x01,  //   Input (Constant)
        0x09,
        0x30,  //   Usage (X)
        0x09,
        0x31,  //   Usage (Y)
        0x09,
        0x33,  //   Usage (Rx)
        0x09,
        0x34,  //   Usage (Ry)
        0x15,
        0x00,  //   Logical Minimum (0)
        0x27,
        0xFF,
        0xFF,
        0x00,
        0x00,  //   Logical Maximum (65535)
        0x35,
        0x00,  //   Physical Minimum (0)
        0x47,
        0xFF,
        0xFF,
        0x00,
        0x00,  //   Physical Maximum (65535)
        0x75,
        0x10,  //   Report Size (16)
        0x95,
        0x04,  //   Report Count (4)
        0x81,
        0x02,  //   Input (Data, Variable, Absolute)

        // The console protocol: vendor reports addressed by ID and byte offset.
        0x06,
        0x00,
        0xFF,  //   Usage Page (Vendor 0xFF00)
        0x15,
        0x00,  //   Logical Minimum (0)
        0x26,
        0xFF,
        0x00,  //   Logical Maximum (255)
        0x75,
        0x08,  //   Report Size (8)
      };
      const auto vendor_report = [&d](std::uint8_t id, std::uint8_t count, std::uint8_t main_item) {
        d.insert(d.end(), {0x85, id, 0x09, id, 0x95, count, main_item, 0x02});
      };
      vendor_report(report_subcommand_reply, input_report_size - 1, 0x81);
      vendor_report(report_full, input_report_size - 1, 0x81);
      vendor_report(output_rumble_subcommand, output_report_size - 1, 0x91);
      vendor_report(output_rumble, output_report_size - 1, 0x91);
      vendor_report(feature_host_state, feature_report_size - 1, 0xB1);
      vendor_report(feature_feedback, feature_report_size - 1, 0xB1);
      vendor_report(feature_unplug, feature_report_size - 1, 0xB1);
      d.push_back(0xC0);  // End Collection
      return d;
    }();
    return descriptor;
  }

  std::array<std::uint8_t, 6> device_address(unsigned slot) {
    // Locally administered, so it cannot collide with a real controller.
    return {0x02, 0x47, 0x4C, 0x50, 0x41, static_cast<std::uint8_t>(slot & 0x0F)};
  }

  std::wstring serial_number(unsigned slot) {
    static constexpr wchar_t digits[] = L"0123456789abcdef";
    std::wstring serial;
    for (const auto byte : device_address(slot)) {
      serial.push_back(digits[byte >> 4]);
      serial.push_back(digits[byte & 0x0F]);
    }
    return serial;
  }

  device_t::device_t(unsigned slot):
      slot_ {slot & 0x0F} {
  }

  void device_t::set_host_state(const host_state_t &state) {
    const bool controls_changed = state.buttons != state_.buttons || state.left_trigger != state_.left_trigger ||
                                  state.right_trigger != state_.right_trigger || state.left_x != state_.left_x ||
                                  state.left_y != state_.left_y || state.right_x != state_.right_x ||
                                  state.right_y != state_.right_y;
    state_ = state;
    if (full_mode_) {
      queue_full_report();
    } else if (controls_changed) {
      const auto report = simple_report();
      queue(report.data(), report.size());
      simple_idle_ticks_ = 0;
    }
  }

  bool device_t::handle_output(const std::uint8_t *data, std::size_t size) {
    if (data == nullptr || size < 10) {
      return false;
    }
    if (data[0] == output_rumble) {
      decode_rumble(data);
      return true;
    }
    if (data[0] == output_rumble_subcommand) {
      decode_rumble(data);
      if (size >= 11) {
        handle_subcommand(data, size);
      }
      return true;
    }
    return false;
  }

  void device_t::tick() {
    if (full_mode_) {
      if (queue_.empty()) {
        queue_full_report();
      }
      return;
    }
    if (++simple_idle_ticks_ >= simple_repeat_ticks) {
      simple_idle_ticks_ = 0;
      if (queue_.empty()) {
        const auto report = simple_report();
        queue(report.data(), report.size());
      }
    }
  }

  std::optional<std::vector<std::uint8_t>> device_t::next_report() {
    if (queue_.empty()) {
      return std::nullopt;
    }
    auto report = std::move(queue_.front());
    queue_.pop_front();
    return report;
  }

  feedback_t device_t::feedback() const {
    feedback_t feedback;
    feedback.low_frequency = low_frequency_;
    feedback.high_frequency = high_frequency_;
    feedback.player_lights = player_lights_;
    feedback.imu_enabled = imu_enabled_;
    feedback.full_mode = full_mode_;
    return feedback;
  }

  const host_state_t &device_t::host_state() const {
    return state_;
  }

  std::size_t device_t::queued() const {
    return queue_.size();
  }

  void device_t::write_state(std::uint8_t *report) {
    timer_ = static_cast<std::uint8_t>(timer_ + 1);
    report[1] = timer_;
    report[2] = battery_byte(state_);

    const auto b = state_.buttons;
    std::uint8_t right = 0;
    // Positional face buttons: Moonlight's bottom button is where Nintendo prints B.
    right |= (b & button_a) ? switch_b : 0;
    right |= (b & button_b) ? switch_a : 0;
    right |= (b & button_x) ? switch_y : 0;
    right |= (b & button_y) ? switch_x : 0;
    right |= (b & button_right_shoulder) ? switch_r : 0;
    right |= state_.right_trigger > 0 ? switch_zr : 0;

    std::uint8_t shared = 0;
    shared |= (b & button_back) ? switch_minus : 0;
    shared |= (b & button_start) ? switch_plus : 0;
    shared |= (b & button_right_stick) ? switch_rs : 0;
    shared |= (b & button_left_stick) ? switch_ls : 0;
    shared |= (b & button_home) ? switch_home : 0;
    shared |= (b & (button_misc | button_touchpad)) ? switch_capture : 0;

    std::uint8_t left = 0;
    left |= (b & button_dpad_down) ? switch_down : 0;
    left |= (b & button_dpad_up) ? switch_up : 0;
    left |= (b & button_dpad_right) ? switch_right : 0;
    left |= (b & button_dpad_left) ? switch_left : 0;
    left |= (b & button_left_shoulder) ? switch_l : 0;
    left |= state_.left_trigger > 0 ? switch_zl : 0;

    report[3] = right;
    report[4] = shared;
    report[5] = left;
    // Vertical axes stay positive-up: the pad reports them that way.
    pack_12(report + 6, to_stick(state_.left_x), to_stick(state_.left_y));
    pack_12(report + 9, to_stick(state_.right_x), to_stick(state_.right_y));
    report[12] = 0x0C;  // Vibrator input report.
  }

  std::array<std::uint8_t, input_report_size> device_t::full_report() {
    std::array<std::uint8_t, input_report_size> report {};
    report[0] = report_full;
    write_state(report.data());
    if (imu_enabled_) {
      // Three samples per report; the client delivers one sample at a time, so repeat the newest.
      for (int sample = 0; sample < 3; ++sample) {
        std::uint8_t *slot = report.data() + 13 + sample * 12;
        for (int axis = 0; axis < 3; ++axis) {
          put_u16(slot + axis * 2, static_cast<std::uint16_t>(state_.accel[axis]));
          put_u16(slot + 6 + axis * 2, static_cast<std::uint16_t>(state_.gyro[axis]));
        }
      }
    }
    return report;
  }

  std::array<std::uint8_t, simple_report_size> device_t::simple_report() const {
    std::array<std::uint8_t, simple_report_size> report {};
    const auto b = state_.buttons;
    report[0] = report_simple;
    std::uint8_t first = 0;
    first |= (b & button_a) ? 0x01 : 0;  // B position.
    first |= (b & button_b) ? 0x02 : 0;  // A position.
    first |= (b & button_x) ? 0x04 : 0;  // Y position.
    first |= (b & button_y) ? 0x08 : 0;  // X position.
    first |= (b & button_left_shoulder) ? 0x10 : 0;
    first |= (b & button_right_shoulder) ? 0x20 : 0;
    first |= state_.left_trigger > 0 ? 0x40 : 0;
    first |= state_.right_trigger > 0 ? 0x80 : 0;
    std::uint8_t second = 0;
    second |= (b & button_back) ? 0x01 : 0;
    second |= (b & button_start) ? 0x02 : 0;
    second |= (b & button_left_stick) ? 0x04 : 0;
    second |= (b & button_right_stick) ? 0x08 : 0;
    second |= (b & button_home) ? 0x10 : 0;
    second |= (b & (button_misc | button_touchpad)) ? 0x20 : 0;
    report[1] = first;
    report[2] = second;
    report[3] = hat(b);
    put_u16(&report[4], simple_axis(state_.left_x, false));
    put_u16(&report[6], simple_axis(state_.left_y, true));
    put_u16(&report[8], simple_axis(state_.right_x, false));
    put_u16(&report[10], simple_axis(state_.right_y, true));
    return report;
  }

  void device_t::queue(const std::uint8_t *data, std::size_t size) {
    // Coalesce controller state the reader has not collected yet; replies always keep their place.
    const bool is_state = data[0] == report_full || data[0] == report_simple;
    if (is_state && !queue_.empty() && queue_.back().front() == data[0]) {
      queue_.back().assign(data, data + size);
      return;
    }
    if (queue_.size() >= max_queued_reports) {
      const auto stale = std::find_if(queue_.begin(), queue_.end(), [](const auto &report) {
        return report.front() != report_subcommand_reply;
      });
      queue_.erase(stale == queue_.end() ? queue_.begin() : stale);
    }
    queue_.emplace_back(data, data + size);
  }

  void device_t::queue_full_report() {
    const auto report = full_report();
    queue(report.data(), report.size());
  }

  void device_t::handle_subcommand(const std::uint8_t *data, std::size_t size) {
    const std::uint8_t subcommand = data[10];
    const std::uint8_t *args = data + 11;
    const std::size_t args_size = size - 11;

    std::array<std::uint8_t, input_report_size> reply {};
    reply[0] = report_subcommand_reply;
    write_state(reply.data());
    reply[14] = subcommand;
    std::uint8_t *payload = reply.data() + 15;
    constexpr std::size_t payload_size = input_report_size - 15;
    bool queue_full_after = false;

    switch (subcommand) {
      case sub_request_device_info:
        {
          reply[13] = 0x82;
          payload[0] = 0x04;  // Firmware major.
          payload[1] = 0x21;  // Firmware minor.
          payload[2] = 0x03;  // Pro Controller.
          payload[3] = 0x02;
          const auto address = device_address(slot_);
          std::memcpy(payload + 4, address.data(), address.size());
          payload[10] = 0x01;
          payload[11] = 0x01;  // Colours are in SPI.
          break;
        }
      case sub_spi_read:
        {
          reply[13] = 0x90;
          if (args_size < 5) {
            reply[13] = 0x80;
            break;
          }
          const std::uint32_t address = static_cast<std::uint32_t>(args[0]) | (static_cast<std::uint32_t>(args[1]) << 8) |
                                        (static_cast<std::uint32_t>(args[2]) << 16) |
                                        (static_cast<std::uint32_t>(args[3]) << 24);
          const auto length = static_cast<std::uint8_t>(std::min<std::size_t>(args[4], payload_size - 5));
          std::memcpy(payload, args, 4);
          payload[4] = length;
          read_spi(address, length, payload + 5);
          break;
        }
      case sub_set_input_mode:
        reply[13] = 0x80;
        if (args_size >= 1) {
          full_mode_ = args[0] == report_full;
          queue_full_after = full_mode_;
        }
        break;
      case sub_enable_imu:
        reply[13] = 0x80;
        if (args_size >= 1) {
          imu_enabled_ = args[0] != 0;
        }
        break;
      case sub_set_player_lights:
        reply[13] = 0x80;
        if (args_size >= 1) {
          player_lights_ = args[0];
        }
        break;
      case sub_get_player_lights:
        reply[13] = 0xB1;
        payload[0] = player_lights_;
        break;
      case sub_trigger_elapsed:
        reply[13] = 0x83;
        break;
      default:
        // Acknowledge anything not modelled rather than stall the host's initialisation.
        reply[13] = 0x80;
        break;
    }

    queue(reply.data(), reply.size());
    if (queue_full_after) {
      // Hosts wait for controller data after switching to full mode.
      queue_full_report();
    }
  }

  void device_t::decode_rumble(const std::uint8_t *data) {
    // Four bytes per side after the packet counter: a high band (bytes 0-1) and a low band (bytes
    // 2-3). The index is a row of SDL and Steam's amplitude table, not a linear scale.
    const auto scale = [](std::int32_t index) -> std::uint16_t {
      if (index <= 0) {
        return 0;
      }
      return amplitude_by_index[index > amplitude_max ? amplitude_max : index];
    };
    const auto high_band = [&](const std::uint8_t *side) {
      return scale((side[1] & 0xFE) >> 1);
    };
    const auto low_band = [&](const std::uint8_t *side) {
      return scale(((static_cast<std::int32_t>(side[3] & 0x7F) - 0x40) * 2) + ((side[2] & 0x80) >> 7));
    };
    const std::uint8_t *left = data + 2;
    const std::uint8_t *right = data + 6;
    high_frequency_ = std::max(high_band(left), high_band(right));
    low_frequency_ = std::max(low_band(left), low_band(right));
  }
}  // namespace gamelink::pad
