/**
 * @file src/gamelink/pad/pad.cpp
 * @brief GameLink pad: the host channel, motion conversion and the pad factory.
 */
// local includes
#include "pad.h"

// standard includes
#include <algorithm>
#include <cmath>
#include <new>

// local includes
#include "dualsense.h"
#include "switch_pro.h"
#include "xbox.h"

namespace gamelink::pad {
  namespace {
    constexpr std::uint8_t feature_version = 1;  ///< Layout version of the GameLink feature reports.
  }  // namespace

  const char *kind_name(kind_e kind) {
    switch (kind) {
      case kind_e::switch_pro:
        return "Switch Pro Controller";
      case kind_e::dualsense:
        return "DualSense";
      case kind_e::xbox:
        return "Xbox Wireless Controller";
    }
    return "unknown pad";
  }

  host_state_t resting_state(kind_e kind) {
    host_state_t state;
    if (const auto gravity = motion_to_device(kind, motion_accel, 0.0f, 9.807f, 0.0f)) {
      state.accel = *gravity;
    } else {
      state.accel = {0, 0, 0};
    }
    return state;
  }

  void put_u16(std::uint8_t *out, std::uint16_t value) {
    out[0] = static_cast<std::uint8_t>(value & 0xFF);
    out[1] = static_cast<std::uint8_t>(value >> 8);
  }

  std::uint16_t get_u16(const std::uint8_t *in) {
    return static_cast<std::uint16_t>(in[0] | (in[1] << 8));
  }

  std::int16_t clamp_i16(std::int64_t value) {
    return static_cast<std::int16_t>(std::clamp<std::int64_t>(value, INT16_MIN, INT16_MAX));
  }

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

  std::optional<std::array<std::int16_t, 3>> motion_to_device(kind_e kind, std::uint8_t type, float x, float y, float z) {
    switch (kind) {
      case kind_e::switch_pro:
        return switch_pro_motion_to_device(type, x, y, z);
      case kind_e::dualsense:
        return dualsense::motion_to_device(type, x, y, z);
      case kind_e::xbox:
        // The Xbox Wireless Controller has no motion sensors.
        return std::nullopt;
    }
    return std::nullopt;
  }

  address_t device_address(unsigned node) {
    // Locally administered, so it cannot collide with a real controller.
    return {0x02, 0x47, 0x4C, 0x50, 0x41, static_cast<std::uint8_t>(node & 0x0F)};
  }

  std::wstring serial_number(const address_t &address) {
    static constexpr wchar_t digits[] = L"0123456789abcdef";
    std::wstring serial;
    for (const auto byte : address) {
      serial.push_back(digits[byte >> 4]);
      serial.push_back(digits[byte & 0x0F]);
    }
    return serial;
  }

  std::wstring serial_number(unsigned node) {
    return serial_number(device_address(node));
  }

  std::unique_ptr<device_t> make_device(unsigned node, const std::optional<address_t> &address) {
    const auto pad_address = address.value_or(device_address(node));
    switch (kind_of_node(node)) {
      case kind_e::switch_pro:
        return std::unique_ptr<device_t> {new (std::nothrow) switch_pro_t {pad_address}};
      case kind_e::dualsense:
        return std::unique_ptr<device_t> {new (std::nothrow) dualsense_t {pad_address}};
      case kind_e::xbox:
        return std::unique_ptr<device_t> {new (std::nothrow) xbox_t {pad_address}};
    }
    return nullptr;
  }
}  // namespace gamelink::pad
