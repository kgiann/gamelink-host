/**
 * @file src/gamelink/pad/dualsense.cpp
 * @brief GameLink pad: a DualSense connected over Bluetooth.
 *
 * @details Report layouts follow SDL's HIDAPI PS5 driver (SDL_hidapi_ps5.c): input 0x31 from its
 * PS5StatePacket_t, output 0x31 from its effects packet, calibration from its LoadCalibrationData.
 */
// local includes
#include "dualsense.h"

// standard includes
#include <algorithm>
#include <cmath>

namespace gamelink::pad {
  namespace dualsense {
    namespace {
      constexpr std::size_t max_queued_reports = 8;  ///< Reports kept for a reader that has fallen behind.
      constexpr std::size_t crc_size = 4;  ///< CRC trailer bytes.

      // Byte 9: face buttons in the high nibble, hat in the low one.
      constexpr std::uint8_t square = 0x10;
      constexpr std::uint8_t cross = 0x20;
      constexpr std::uint8_t circle = 0x40;
      constexpr std::uint8_t triangle = 0x80;
      constexpr std::uint8_t hat_released = 0x08;
      // Byte 10.
      constexpr std::uint8_t l1 = 0x01;
      constexpr std::uint8_t r1 = 0x02;
      constexpr std::uint8_t l2 = 0x04;
      constexpr std::uint8_t r2 = 0x08;
      constexpr std::uint8_t create = 0x10;
      constexpr std::uint8_t options = 0x20;
      constexpr std::uint8_t l3 = 0x40;
      constexpr std::uint8_t r3 = 0x80;
      // Byte 11.
      constexpr std::uint8_t ps = 0x01;
      constexpr std::uint8_t touchpad = 0x02;
      constexpr std::uint8_t mute = 0x04;
      constexpr std::uint8_t no_touch = 0x80;  ///< Touch point counter bit: finger not down.

      // Output 0x31 effects block.
      constexpr std::uint8_t flags1_rumble_compat = 0x01;  ///< Rumble emulation: firmware before 2.24 halves the motors.
      constexpr std::uint8_t flags1_haptics = 0x02;  ///< Rumble replaces the audio haptics.
      constexpr std::uint8_t flags2_player_leds = 0x10;  ///< The player LED byte is valid.
      constexpr std::uint8_t flags3_improved_rumble = 0x04;  ///< Rumble bytes are full strength (2.24 and later).

      /**
       * @brief Map a signed axis onto the report's unsigned byte, centre 0x80.
       * @param value Axis value.
       * @param invert Invert (the pad's vertical axes grow downward).
       * @return The byte.
       */
      std::uint8_t axis_byte(std::int16_t value, bool invert) {
        const std::int32_t signed_value = invert ? -static_cast<std::int32_t>(value) : value;
        return static_cast<std::uint8_t>(std::clamp<std::int32_t>(signed_value + 32768, 0, 0xFFFF) >> 8);
      }

      /**
       * @brief The hat value for the D-pad buttons: 0 north, clockwise to 7 north-west, 8 released.
       * @param buttons Moonlight button flags.
       * @return The hat value.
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
        return hat_released;
      }

      /**
       * @brief The battery byte: level 0-10 in the low nibble, status in the high one.
       * @details SDL shows level x 10 + 5 percent (capped at 100) for status 0 (on battery) and 1
       * (charging), and 100 % for 2 (full).
       * @param state The host state.
       * @return The byte.
       */
      std::uint8_t battery_byte(const host_state_t &state) {
        std::uint8_t status;
        switch (state.battery_state) {
          case battery_charging:
            status = 1;
            break;
          case battery_full:
          case battery_not_charging:
          case battery_not_present:
            status = 2;
            break;
          default:
            status = 0;
            break;
        }
        const std::uint8_t level = static_cast<std::uint8_t>(std::min<unsigned>(state.battery_percent / 10, 10));
        return static_cast<std::uint8_t>((status << 4) | level);
      }
    }  // namespace

    std::uint32_t crc32(std::uint8_t seed, const std::uint8_t *data, std::size_t size) {
      std::uint32_t crc = 0xFFFFFFFF;
      const auto feed = [&crc](std::uint8_t byte) {
        crc ^= byte;
        for (int bit = 0; bit < 8; ++bit) {
          crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
        }
      };
      feed(seed);
      for (std::size_t i = 0; i < size; ++i) {
        feed(data[i]);
      }
      return ~crc;
    }

    void seal(std::uint8_t seed, std::uint8_t *report, std::size_t size) {
      const std::uint32_t crc = crc32(seed, report, size - crc_size);
      for (std::size_t i = 0; i < crc_size; ++i) {
        report[size - crc_size + i] = static_cast<std::uint8_t>(crc >> (8 * i));
      }
    }

    bool sealed(std::uint8_t seed, const std::uint8_t *report, std::size_t size) {
      if (size < crc_size + 1) {
        return false;
      }
      std::uint32_t stored = 0;
      for (std::size_t i = 0; i < crc_size; ++i) {
        stored |= static_cast<std::uint32_t>(report[size - crc_size + i]) << (8 * i);
      }
      return stored == crc32(seed, report, size - crc_size);
    }

    std::optional<std::array<std::int16_t, 3>> motion_to_device(std::uint8_t type, float x, float y, float z) {
      double scale;
      if (type == motion_accel) {
        scale = static_cast<double>(accel_counts_per_g) / 9.80665;
      } else if (type == motion_gyro) {
        scale = static_cast<double>(gyro_counts_per_dps);
      } else {
        return std::nullopt;
      }
      const auto convert = [scale](float value) {
        return clamp_i16(std::llround(static_cast<double>(value) * scale));
      };
      return std::array<std::int16_t, 3> {convert(x), convert(y), convert(z)};
    }

    const std::vector<std::uint8_t> &report_descriptor() {
      static const std::vector<std::uint8_t> descriptor = [] {
        std::vector<std::uint8_t> d = {
          0x05,
          0x01,  // Usage Page (Generic Desktop)
          0x09,
          0x05,  // Usage (Gamepad)
          0xA1,
          0x01,  // Collection (Application)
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
        // SDL never parses the descriptor; Windows only needs every report ID declared at its full size, and the
        // 0x31 input report must be the longest input report, because reads always return that many bytes.
        const auto vendor_report = [&d](std::uint8_t id, std::size_t count, std::uint8_t main_item) {
          d.insert(d.end(), {0x85, id, 0x09, id, 0x95, static_cast<std::uint8_t>(count), main_item, 0x02});
        };
        vendor_report(report_state, report_size - 1, 0x81);
        vendor_report(report_state, report_size - 1, 0x91);
        vendor_report(feature_calibration, calibration_size - 1, 0xB1);
        vendor_report(feature_pairing, pairing_size - 1, 0xB1);
        vendor_report(feature_firmware, firmware_size - 1, 0xB1);
        vendor_report(feature_host_state, feature_report_size - 1, 0xB1);
        vendor_report(feature_feedback, feature_report_size - 1, 0xB1);
        vendor_report(feature_unplug, feature_report_size - 1, 0xB1);
        d.push_back(0xC0);  // End Collection
        return d;
      }();
      return descriptor;
    }
  }  // namespace dualsense

  using namespace dualsense;

  dualsense_t::dualsense_t(unsigned node):
      node_ {node & 0x0F},
      state_ {resting_state(kind_e::dualsense)} {
    // A pad streams from the moment it opens; SDL decides enhanced mode from the first report it reads.
    queue_state();
  }

  void dualsense_t::set_host_state(const host_state_t &state) {
    state_ = state;
    queue_state();
  }

  bool dualsense_t::handle_output(const std::uint8_t *data, std::size_t size) {
    if (data == nullptr || size < report_size || data[0] != report_state) {
      return false;
    }
    // SDL tickles a silent pad with a 0x31 report that has no valid CRC; nothing in it applies.
    if (!sealed(crc_seed_output, data, report_size)) {
      return false;
    }
    const std::uint8_t *effects = data + 3;
    const std::uint8_t flags1 = effects[0];
    const std::uint8_t flags2 = effects[1];
    const std::uint8_t flags3 = effects[38];
    if ((flags1 & (flags1_rumble_compat | flags1_haptics)) || (flags3 & flags3_improved_rumble)) {
      unsigned high = effects[2];
      unsigned low = effects[3];
      if ((flags1 & flags1_rumble_compat) && !(flags3 & flags3_improved_rumble)) {
        // Firmware before 2.24 takes half-strength values, so SDL halved them.
        high = std::min(high * 2, 255u);
        low = std::min(low * 2, 255u);
      }
      high_frequency_ = static_cast<std::uint16_t>(high * 257);
      low_frequency_ = static_cast<std::uint16_t>(low * 257);
    }
    if (flags2 & flags2_player_leds) {
      player_lights_ = effects[43] & 0x1F;
    }
    return true;
  }

  std::optional<std::vector<std::uint8_t>> dualsense_t::get_feature(std::uint8_t id) {
    std::vector<std::uint8_t> report;
    switch (id) {
      case feature_calibration:
        {
          // Zero biases and symmetric ranges: SDL derives exactly 16 gyro counts per deg/s and 8192 accelerometer
          // counts per g, the same scaling it falls back to without calibration.
          report.assign(calibration_size, 0);
          constexpr std::int16_t gyro_range = 8640;
          constexpr std::uint16_t gyro_speed = 540;
          constexpr std::int16_t accel_range = 8192;
          for (int axis = 0; axis < 3; ++axis) {
            put_u16(&report[7 + axis * 4], static_cast<std::uint16_t>(gyro_range));
            put_u16(&report[9 + axis * 4], static_cast<std::uint16_t>(-gyro_range));
            put_u16(&report[23 + axis * 4], static_cast<std::uint16_t>(accel_range));
            put_u16(&report[25 + axis * 4], static_cast<std::uint16_t>(-accel_range));
          }
          put_u16(&report[19], gyro_speed);
          put_u16(&report[21], gyro_speed);
          // SDL reads the calibration when an app turns the sensors on.
          imu_enabled_ = true;
          break;
        }
      case feature_pairing:
        {
          report.assign(pairing_size, 0);
          const auto address = device_address(node_);
          for (int i = 0; i < 6; ++i) {
            report[1 + i] = address[5 - i];  // Least significant byte first.
          }
          break;
        }
      case feature_firmware:
        report.assign(firmware_size, 0);
        put_u16(&report[44], firmware_version);
        break;
      default:
        return std::nullopt;
    }
    report[0] = id;
    seal(crc_seed_feature, report.data(), report.size());
    return report;
  }

  void dualsense_t::tick() {
    timestamp_ += report_period_ms * timestamp_units_per_ms;
    since_tick_ = 0;
    if (queue_.empty()) {
      queue_state();
    }
  }

  std::optional<std::vector<std::uint8_t>> dualsense_t::next_report() {
    if (queue_.empty()) {
      return std::nullopt;
    }
    auto report = std::move(queue_.front());
    queue_.pop_front();
    return report;
  }

  std::size_t dualsense_t::queued() const {
    return queue_.size();
  }

  feedback_t dualsense_t::feedback() const {
    feedback_t feedback;
    feedback.low_frequency = low_frequency_;
    feedback.high_frequency = high_frequency_;
    feedback.player_lights = player_lights_;
    feedback.imu_enabled = imu_enabled_;
    feedback.full_mode = true;  // Always enhanced 0x31 reports.
    return feedback;
  }

  const host_state_t &dualsense_t::host_state() const {
    return state_;
  }

  std::array<std::uint8_t, report_size> dualsense_t::input_report() {
    std::array<std::uint8_t, report_size> r {};
    const auto b = state_.buttons;
    r[0] = report_state;
    r[1] = static_cast<std::uint8_t>(sequence_ << 4);
    sequence_ = static_cast<std::uint8_t>((sequence_ + 1) & 0x0F);
    r[2] = axis_byte(state_.left_x, false);
    r[3] = axis_byte(state_.left_y, true);
    r[4] = axis_byte(state_.right_x, false);
    r[5] = axis_byte(state_.right_y, true);
    r[6] = state_.left_trigger;
    r[7] = state_.right_trigger;
    r[8] = static_cast<std::uint8_t>(packets_);

    std::uint8_t face = hat(b);
    face |= (b & button_x) ? square : 0;
    face |= (b & button_a) ? cross : 0;
    face |= (b & button_b) ? circle : 0;
    face |= (b & button_y) ? triangle : 0;
    r[9] = face;

    std::uint8_t middle = 0;
    middle |= (b & button_left_shoulder) ? l1 : 0;
    middle |= (b & button_right_shoulder) ? r1 : 0;
    middle |= state_.left_trigger > 0 ? l2 : 0;
    middle |= state_.right_trigger > 0 ? r2 : 0;
    middle |= (b & button_back) ? create : 0;
    middle |= (b & button_start) ? options : 0;
    middle |= (b & button_left_stick) ? l3 : 0;
    middle |= (b & button_right_stick) ? r3 : 0;
    r[10] = middle;

    std::uint8_t system = 0;
    system |= (b & button_home) ? ps : 0;
    system |= (b & button_touchpad) ? touchpad : 0;
    system |= (b & button_misc) ? mute : 0;
    r[11] = system;

    for (int i = 0; i < 4; ++i) {
      r[13 + i] = static_cast<std::uint8_t>(packets_ >> (8 * i));
    }
    for (int axis = 0; axis < 3; ++axis) {
      put_u16(&r[17 + axis * 2], static_cast<std::uint16_t>(state_.gyro[axis]));
      put_u16(&r[23 + axis * 2], static_cast<std::uint16_t>(state_.accel[axis]));
    }
    // Reports between ticks still need a later timestamp than the one before, so step 0.1 ms within a tick.
    const std::uint32_t timestamp = timestamp_ + std::min<unsigned>(since_tick_, report_period_ms * 10 - 1) * (timestamp_units_per_ms / 10);
    ++since_tick_;
    for (int i = 0; i < 4; ++i) {
      r[29 + i] = static_cast<std::uint8_t>(timestamp >> (8 * i));
    }
    r[34] = no_touch;
    r[38] = no_touch;
    r[54] = battery_byte(state_);
    ++packets_;
    seal(crc_seed_input, r.data(), r.size());
    return r;
  }

  void dualsense_t::queue_state() {
    const auto report = input_report();
    // Coalesce state the reader has not collected yet: only the newest matters.
    if (!queue_.empty()) {
      queue_.back().assign(report.begin(), report.end());
      return;
    }
    if (queue_.size() >= max_queued_reports) {
      queue_.pop_front();
    }
    queue_.emplace_back(report.begin(), report.end());
  }
}  // namespace gamelink::pad
