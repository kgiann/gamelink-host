/**
 * @file src/gamelink/pad/xbox.cpp
 * @brief GameLink pad: an Xbox Wireless Controller (Series X|S) connected over Bluetooth.
 *
 * @details The report descriptor is the real controller's Bluetooth descriptor, which Windows'
 * xinputhid filter reads. Report layouts match it and SDL's HIDAPI Xbox One driver
 * (SDL_hidapi_xboxone.c): the Bluetooth state report from
 * HIDAPI_DriverXboxOneBluetooth_HandleStatePacket, the battery report from
 * HIDAPI_DriverXboxOne_HandleBatteryPacket and rumble from HIDAPI_DriverXboxOne_UpdateRumble.
 */
// local includes
#include "xbox.h"

// standard includes
#include <algorithm>

namespace gamelink::pad {
  namespace xbox {
    namespace {
      constexpr std::size_t max_queued_reports = 8;  ///< Reports kept for a reader that has fallen behind.

      // Byte 14.
      constexpr std::uint8_t a = 0x01;
      constexpr std::uint8_t b = 0x02;
      constexpr std::uint8_t x = 0x08;
      constexpr std::uint8_t y = 0x10;
      constexpr std::uint8_t lb = 0x40;
      constexpr std::uint8_t rb = 0x80;
      // Byte 15.
      constexpr std::uint8_t view = 0x04;
      constexpr std::uint8_t menu = 0x08;
      constexpr std::uint8_t guide = 0x10;
      constexpr std::uint8_t ls = 0x20;
      constexpr std::uint8_t rs = 0x40;
      // Byte 16.
      constexpr std::uint8_t share = 0x01;

      /**
       * @brief Map a signed axis onto the report's unsigned 16-bit axis, centre 0x8000.
       * @param value Axis value.
       * @param invert Invert (the pad's vertical axes grow downward).
       * @return The axis value.
       */
      std::uint16_t axis(std::int16_t value, bool invert) {
        // Negating keeps the centre at 0x8000, as on a real pad; full up lands on 1 rather than 0.
        const std::int32_t signed_value = invert ? -static_cast<std::int32_t>(value) : value;
        return static_cast<std::uint16_t>(std::clamp<std::int32_t>(signed_value + 32768, 0, 0xFFFF));
      }

      /**
       * @brief The hat value for the D-pad buttons: 0 released, 1 north, clockwise to 8 north-west.
       * @param buttons Moonlight button flags.
       * @return The hat value.
       */
      std::uint8_t hat(std::uint32_t buttons) {
        const bool up = buttons & button_dpad_up;
        const bool down = buttons & button_dpad_down;
        const bool left = buttons & button_dpad_left;
        const bool right = buttons & button_dpad_right;
        if (up && right) {
          return 2;
        }
        if (down && right) {
          return 4;
        }
        if (down && left) {
          return 6;
        }
        if (up && left) {
          return 8;
        }
        if (up) {
          return 1;
        }
        if (right) {
          return 3;
        }
        if (down) {
          return 5;
        }
        if (left) {
          return 7;
        }
        return 0;
      }
    }  // namespace

    std::uint8_t battery_byte(const host_state_t &state) {
      // SDL shows the four levels as 10, 40, 70 and 100 %.
      std::uint8_t level = 0;
      if (state.battery_percent >= 85) {
        level = 3;
      } else if (state.battery_percent >= 55) {
        level = 2;
      } else if (state.battery_percent >= 25) {
        level = 1;
      }
      const bool on_battery = state.battery_state == battery_discharging || state.battery_state == battery_unknown;
      return static_cast<std::uint8_t>(level | (on_battery ? 0x04 : 0x00));
    }

    const std::vector<std::uint8_t> &report_descriptor() {
      static const std::vector<std::uint8_t> descriptor = [] {
        // The descriptor a real Xbox Wireless Controller (045E:0B13) sends over Bluetooth, byte for byte up to the
        // rumble collection. Windows' xinputhid filter (and so XInput, and SDL and Steam through it) reads the pad
        // by these usages, so the layout must stay as the controller declares it: 0x01 is the 17-byte state
        // report `state_report` builds, 0x03 the 9-byte rumble report `handle_output` reads.
        // clang-format off
        std::vector<std::uint8_t> d = {
          0x05, 0x01,  // Usage Page (Generic Desktop)
          0x09, 0x05,  // Usage (Gamepad)
          0xA1, 0x01,  // Collection (Application)
          0x85, 0x01,  //   Report ID (1)
          0x09, 0x01,  //   Usage (Pointer)
          0xA1, 0x00,  //   Collection (Physical)
          0x09, 0x30,  //     Usage (X)
          0x09, 0x31,  //     Usage (Y)
          0x15, 0x00,  //     Logical Minimum (0)
          0x27, 0xFF, 0xFF, 0x00, 0x00,  //     Logical Maximum (65535)
          0x95, 0x02,  //     Report Count (2)
          0x75, 0x10,  //     Report Size (16)
          0x81, 0x02,  //     Input (Data, Variable, Absolute)
          0xC0,  //   End Collection
          0x09, 0x01,  //   Usage (Pointer)
          0xA1, 0x00,  //   Collection (Physical)
          0x09, 0x32,  //     Usage (Z)
          0x09, 0x35,  //     Usage (Rz)
          0x15, 0x00,  //     Logical Minimum (0)
          0x27, 0xFF, 0xFF, 0x00, 0x00,  //     Logical Maximum (65535)
          0x95, 0x02,  //     Report Count (2)
          0x75, 0x10,  //     Report Size (16)
          0x81, 0x02,  //     Input (Data, Variable, Absolute)
          0xC0,  //   End Collection
          0x05, 0x02,  //   Usage Page (Simulation Controls)
          0x09, 0xC5,  //   Usage (Brake)
          0x15, 0x00,  //   Logical Minimum (0)
          0x26, 0xFF, 0x03,  //   Logical Maximum (1023)
          0x95, 0x01,  //   Report Count (1)
          0x75, 0x0A,  //   Report Size (10)
          0x81, 0x02,  //   Input (Data, Variable, Absolute)
          0x15, 0x00,  //   Logical Minimum (0)
          0x25, 0x00,  //   Logical Maximum (0)
          0x75, 0x06,  //   Report Size (6)
          0x95, 0x01,  //   Report Count (1)
          0x81, 0x03,  //   Input (Constant, Variable, Absolute)
          0x05, 0x02,  //   Usage Page (Simulation Controls)
          0x09, 0xC4,  //   Usage (Accelerator)
          0x15, 0x00,  //   Logical Minimum (0)
          0x26, 0xFF, 0x03,  //   Logical Maximum (1023)
          0x95, 0x01,  //   Report Count (1)
          0x75, 0x0A,  //   Report Size (10)
          0x81, 0x02,  //   Input (Data, Variable, Absolute)
          0x15, 0x00,  //   Logical Minimum (0)
          0x25, 0x00,  //   Logical Maximum (0)
          0x75, 0x06,  //   Report Size (6)
          0x95, 0x01,  //   Report Count (1)
          0x81, 0x03,  //   Input (Constant, Variable, Absolute)
          0x05, 0x01,  //   Usage Page (Generic Desktop)
          0x09, 0x39,  //   Usage (Hat Switch)
          0x15, 0x01,  //   Logical Minimum (1)
          0x25, 0x08,  //   Logical Maximum (8)
          0x35, 0x00,  //   Physical Minimum (0)
          0x46, 0x3B, 0x01,  //   Physical Maximum (315)
          0x66, 0x14, 0x00,  //   Unit (Degrees)
          0x75, 0x04,  //   Report Size (4)
          0x95, 0x01,  //   Report Count (1)
          0x81, 0x42,  //   Input (Data, Variable, Absolute, Null State)
          0x75, 0x04,  //   Report Size (4)
          0x95, 0x01,  //   Report Count (1)
          0x15, 0x00,  //   Logical Minimum (0)
          0x25, 0x00,  //   Logical Maximum (0)
          0x35, 0x00,  //   Physical Minimum (0)
          0x45, 0x00,  //   Physical Maximum (0)
          0x65, 0x00,  //   Unit (None)
          0x81, 0x03,  //   Input (Constant, Variable, Absolute)
          0x05, 0x09,  //   Usage Page (Button)
          0x19, 0x01,  //   Usage Minimum (1)
          0x29, 0x0F,  //   Usage Maximum (15)
          0x15, 0x00,  //   Logical Minimum (0)
          0x25, 0x01,  //   Logical Maximum (1)
          0x75, 0x01,  //   Report Size (1)
          0x95, 0x0F,  //   Report Count (15)
          0x81, 0x02,  //   Input (Data, Variable, Absolute)
          0x15, 0x00,  //   Logical Minimum (0)
          0x25, 0x00,  //   Logical Maximum (0)
          0x75, 0x01,  //   Report Size (1)
          0x95, 0x01,  //   Report Count (1)
          0x81, 0x03,  //   Input (Constant, Variable, Absolute)
          0x05, 0x0C,  //   Usage Page (Consumer)
          0x0A, 0xB2, 0x00,  //   Usage (Record): the Share button
          0x15, 0x00,  //   Logical Minimum (0)
          0x25, 0x01,  //   Logical Maximum (1)
          0x95, 0x01,  //   Report Count (1)
          0x75, 0x01,  //   Report Size (1)
          0x81, 0x02,  //   Input (Data, Variable, Absolute)
          0x15, 0x00,  //   Logical Minimum (0)
          0x25, 0x00,  //   Logical Maximum (0)
          0x75, 0x07,  //   Report Size (7)
          0x95, 0x01,  //   Report Count (1)
          0x81, 0x03,  //   Input (Constant, Variable, Absolute)
          0x05, 0x0F,  //   Usage Page (Physical Interface Device)
          0x09, 0x21,  //   Usage (Set Effect Report)
          0x85, 0x03,  //   Report ID (3)
          0xA1, 0x02,  //   Collection (Logical)
          0x09, 0x97,  //     Usage (DC Enable Actuators)
          0x15, 0x00,  //     Logical Minimum (0)
          0x25, 0x01,  //     Logical Maximum (1)
          0x75, 0x04,  //     Report Size (4)
          0x95, 0x01,  //     Report Count (1)
          0x91, 0x02,  //     Output (Data, Variable, Absolute)
          0x15, 0x00,  //     Logical Minimum (0)
          0x25, 0x00,  //     Logical Maximum (0)
          0x75, 0x04,  //     Report Size (4)
          0x95, 0x01,  //     Report Count (1)
          0x91, 0x03,  //     Output (Constant, Variable, Absolute)
          0x09, 0x70,  //     Usage (Magnitude)
          0x15, 0x00,  //     Logical Minimum (0)
          0x25, 0x64,  //     Logical Maximum (100)
          0x75, 0x08,  //     Report Size (8)
          0x95, 0x04,  //     Report Count (4)
          0x91, 0x02,  //     Output (Data, Variable, Absolute)
          0x09, 0x50,  //     Usage (Duration)
          0x66, 0x01, 0x10,  //     Unit (Seconds)
          0x55, 0x0E,  //     Unit Exponent (-2)
          0x15, 0x00,  //     Logical Minimum (0)
          0x26, 0xFF, 0x00,  //     Logical Maximum (255)
          0x75, 0x08,  //     Report Size (8)
          0x95, 0x01,  //     Report Count (1)
          0x91, 0x02,  //     Output (Data, Variable, Absolute)
          0x09, 0xA7,  //     Usage (Start Delay)
          0x15, 0x00,  //     Logical Minimum (0)
          0x26, 0xFF, 0x00,  //     Logical Maximum (255)
          0x75, 0x08,  //     Report Size (8)
          0x95, 0x01,  //     Report Count (1)
          0x91, 0x02,  //     Output (Data, Variable, Absolute)
          0x65, 0x00,  //     Unit (None)
          0x55, 0x00,  //     Unit Exponent (0)
          0x09, 0x7C,  //     Usage (Loop Count)
          0x15, 0x00,  //     Logical Minimum (0)
          0x26, 0xFF, 0x00,  //     Logical Maximum (255)
          0x75, 0x08,  //     Report Size (8)
          0x95, 0x01,  //     Report Count (1)
          0x91, 0x02,  //     Output (Data, Variable, Absolute)
          0xC0,  //   End Collection
          // GameLink's own reports, vendor-defined so XInput ignores them: the battery (a real pad reports it
          // through the Bluetooth battery service instead) and the host's feature reports.
          0x06, 0x00, 0xFF,  //   Usage Page (Vendor 0xFF00)
          0x15, 0x00,  //   Logical Minimum (0)
          0x26, 0xFF, 0x00,  //   Logical Maximum (255)
          0x75, 0x08,  //   Report Size (8)
        };
        // clang-format on
        const auto vendor_report = [&d](std::uint8_t id, std::size_t count, std::uint8_t main_item) {
          d.insert(d.end(), {0x85, id, 0x09, id, 0x95, static_cast<std::uint8_t>(count), main_item, 0x02});
        };
        vendor_report(report_battery, battery_size - 1, 0x81);
        vendor_report(feature_host_state, feature_report_size - 1, 0xB1);
        vendor_report(feature_feedback, feature_report_size - 1, 0xB1);
        vendor_report(feature_unplug, feature_report_size - 1, 0xB1);
        d.push_back(0xC0);  // End Collection
        return d;
      }();
      return descriptor;
    }
  }  // namespace xbox

  using namespace xbox;

  xbox_t::xbox_t(const address_t &address):
      address_ {address},
      state_ {resting_state(kind_e::xbox)} {
    queue_battery();
    const auto report = state_report();
    queue({report.begin(), report.end()});
  }

  void xbox_t::set_host_state(const host_state_t &state) {
    const bool battery_changed = battery_byte(state) != battery_byte(state_);
    state_ = state;
    if (battery_changed) {
      queue_battery();
    }
    const auto report = state_report();
    queue({report.begin(), report.end()});
  }

  bool xbox_t::handle_output(const std::uint8_t *data, std::size_t size) {
    if (data == nullptr || size < 6 || data[0] != output_rumble) {
      return false;
    }
    if (data[1] == 0) {
      return true;  // No motor enabled.
    }
    // Magnitudes are 0-100; SDL divides the 16-bit motor value by 655.
    low_frequency_ = static_cast<std::uint16_t>(std::min<unsigned>(data[4] * 655u, 0xFFFF));
    high_frequency_ = static_cast<std::uint16_t>(std::min<unsigned>(data[5] * 655u, 0xFFFF));
    return true;
  }

  void xbox_t::tick() {
    if (++battery_ticks_ >= battery_repeat_ms / report_period_ms) {
      battery_ticks_ = 0;
      queue_battery();
    }
    if (queue_.empty()) {
      const auto report = state_report();
      queue({report.begin(), report.end()});
    }
  }

  std::optional<std::vector<std::uint8_t>> xbox_t::next_report() {
    if (queue_.empty()) {
      return std::nullopt;
    }
    auto report = std::move(queue_.front());
    queue_.pop_front();
    return report;
  }

  std::size_t xbox_t::queued() const {
    return queue_.size();
  }

  feedback_t xbox_t::feedback() const {
    feedback_t feedback;
    feedback.low_frequency = low_frequency_;
    feedback.high_frequency = high_frequency_;
    feedback.full_mode = true;
    return feedback;
  }

  const host_state_t &xbox_t::host_state() const {
    return state_;
  }

  std::array<std::uint8_t, state_size> xbox_t::state_report() const {
    std::array<std::uint8_t, state_size> r {};
    const auto buttons = state_.buttons;
    r[0] = report_state;
    put_u16(&r[1], axis(state_.left_x, false));
    put_u16(&r[3], axis(state_.left_y, true));
    put_u16(&r[5], axis(state_.right_x, false));
    put_u16(&r[7], axis(state_.right_y, true));
    // Triggers are 10-bit.
    put_u16(&r[9], static_cast<std::uint16_t>(state_.left_trigger * 1023 / 255));
    put_u16(&r[11], static_cast<std::uint16_t>(state_.right_trigger * 1023 / 255));
    r[13] = hat(buttons);

    std::uint8_t face = 0;
    face |= (buttons & button_a) ? a : 0;
    face |= (buttons & button_b) ? b : 0;
    face |= (buttons & button_x) ? x : 0;
    face |= (buttons & button_y) ? y : 0;
    face |= (buttons & button_left_shoulder) ? lb : 0;
    face |= (buttons & button_right_shoulder) ? rb : 0;
    r[14] = face;

    std::uint8_t system = 0;
    system |= (buttons & button_back) ? view : 0;
    system |= (buttons & button_start) ? menu : 0;
    system |= (buttons & button_home) ? guide : 0;
    system |= (buttons & button_left_stick) ? ls : 0;
    system |= (buttons & button_right_stick) ? rs : 0;
    r[15] = system;

    r[16] = (buttons & (button_misc | button_touchpad)) ? share : 0;
    return r;
  }

  void xbox_t::queue(std::vector<std::uint8_t> report) {
    // Coalesce state the reader has not collected yet; battery reports keep their place.
    if (report[0] == report_state && !queue_.empty() && queue_.back()[0] == report_state) {
      queue_.back() = std::move(report);
      return;
    }
    if (queue_.size() >= max_queued_reports) {
      queue_.pop_front();
    }
    queue_.push_back(std::move(report));
  }

  void xbox_t::queue_battery() {
    queue({report_battery, battery_byte(state_)});
  }
}  // namespace gamelink::pad
