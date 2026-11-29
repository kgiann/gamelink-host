/**
 * @file src/gamelink/pad/xbox.h
 * @brief GameLink pad: an Xbox Wireless Controller (Series X|S) connected over Bluetooth.
 *
 * @details Presents the real controller's Bluetooth report descriptor and reports: the 17-byte 0x01
 * state report and the 0x03 rumble output report, which SDL's HIDAPI Xbox One driver
 * (src/joystick/hidapi/SDL_hidapi_xboxone.c) also reads, plus a vendor 0x04 battery report. On
 * Windows, SDL (and so Steam) leaves HID Xbox pads to XInput, so the pad is only usable with
 * Microsoft's xinputhid filter on its HID collection. The host's node IDs get it there; see
 * `gamelink::pad::win::hardware_ids`.
 */
#pragma once

// standard includes
#include <array>
#include <deque>

// local includes
#include "pad.h"

namespace gamelink::pad {
  /**
   * @brief Xbox Wireless Controller Bluetooth protocol constants.
   */
  namespace xbox {
    inline constexpr std::uint16_t vendor_id = 0x045E;  ///< Microsoft.
    inline constexpr std::uint16_t product_id = 0x0B13;  ///< Xbox Wireless Controller (Series X|S), Bluetooth.
    inline constexpr std::uint16_t version_number = 0x0509;  ///< HID version number; SDL only logs it.

    inline constexpr std::uint8_t report_state = 0x01;  ///< Input: sticks, triggers, hat and buttons.
    inline constexpr std::size_t state_size = 17;  ///< Bytes in a 0x01 report; SDL picks the layout by this size.
    inline constexpr std::uint8_t report_battery = 0x04;  ///< Input: battery level and power source.
    inline constexpr std::size_t battery_size = 2;  ///< Bytes in a 0x04 report.
    inline constexpr std::uint8_t output_rumble = 0x03;  ///< Output: four motors.
    inline constexpr std::size_t rumble_size = 9;  ///< Bytes in a 0x03 report.

    inline constexpr unsigned battery_repeat_ms = 5000;  ///< SDL never asks for the battery, so resend it this often.

    /**
     * @brief The Xbox pad's HID report descriptor.
     * @return The descriptor bytes.
     */
    const std::vector<std::uint8_t> &report_descriptor();

    /**
     * @brief The 0x04 battery byte: level in bits 0-1, power source in bits 2-3 (0 means plugged in).
     * @param state The host state.
     * @return The byte.
     */
    std::uint8_t battery_byte(const host_state_t &state);
  }  // namespace xbox

  /**
   * @brief One Xbox Wireless Controller as the driver presents it.
   */
  class xbox_t: public device_t {
  public:
    static constexpr unsigned report_period_ms = 16;  ///< Keepalive report cadence; state changes go out at once.

    /**
     * @brief Create a pad with a Bluetooth address.
     * @param address The pad's Bluetooth address, also its serial number.
     */
    explicit xbox_t(const address_t &address);

    /**
     * @brief Create a pad for a node with the node's default address.
     * @param node The node number.
     */
    explicit xbox_t(unsigned node):
        xbox_t {device_address(node)} {
    }

    kind_e kind() const override {
      return kind_e::xbox;
    }

    const std::vector<std::uint8_t> &report_descriptor() const override {
      return xbox::report_descriptor();
    }

    std::uint16_t vendor_id() const override {
      return xbox::vendor_id;
    }

    std::uint16_t product_id() const override {
      return xbox::product_id;
    }

    std::uint16_t version_number() const override {
      return xbox::version_number;
    }

    std::wstring manufacturer() const override {
      return L"Microsoft";
    }

    std::wstring product() const override {
      return L"Xbox Wireless Controller";
    }

    std::wstring serial() const override {
      return serial_number(address_);
    }

    unsigned tick_period_ms() const override {
      return report_period_ms;
    }

    void set_host_state(const host_state_t &state) override;
    bool handle_output(const std::uint8_t *data, std::size_t size) override;
    void tick() override;
    std::optional<std::vector<std::uint8_t>> next_report() override;
    std::size_t queued() const override;
    feedback_t feedback() const override;
    const host_state_t &host_state() const override;

    /**
     * @brief Build the current 0x01 state report.
     * @return The report.
     */
    std::array<std::uint8_t, xbox::state_size> state_report() const;

  private:
    void queue(std::vector<std::uint8_t> report);
    void queue_battery();

    address_t address_;
    host_state_t state_;
    unsigned battery_ticks_ = 0;
    std::uint16_t low_frequency_ = 0;
    std::uint16_t high_frequency_ = 0;
    std::deque<std::vector<std::uint8_t>> queue_;
  };
}  // namespace gamelink::pad
