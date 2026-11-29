/**
 * @file src/gamelink/pad/switch_pro.h
 * @brief GameLink pad: the Switch Pro Controller's Bluetooth protocol.
 *
 * @details The GameLink pad driver presents each virtual pad as a Nintendo Switch Pro Controller
 * connected over Bluetooth. This header holds everything about that protocol that does not depend
 * on Windows: the HID report descriptor, the input reports, the replies to the subcommands a host
 * sends while it initialises the pad, rumble decoding, and the two vendor feature reports the
 * GameLink host uses to drive the pad. The driver and the host compile the same file.
 *
 * Parts of the protocol model (calibration data, rumble amplitude table, motion scaling, button
 * mapping) are adapted from Nonary/libvirtualgamepad, Copyright (c) 2026 Chase Payne, MIT licence.
 */
#pragma once

// standard includes
#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <vector>

// local includes
#include "pad.h"

namespace gamelink::pad {
  inline constexpr std::uint16_t vendor_id = 0x057E;  ///< Nintendo.
  inline constexpr std::uint16_t product_id = 0x2009;  ///< Switch Pro Controller.
  inline constexpr std::uint16_t version_number = 0x0001;  ///< HID version number a Bluetooth Pro Controller reports.

  inline constexpr std::uint8_t report_subcommand_reply = 0x21;  ///< Input: subcommand reply with controller state.
  inline constexpr std::uint8_t report_full = 0x30;  ///< Input: full controller state with motion.
  inline constexpr std::uint8_t report_simple = 0x3F;  ///< Input: simple HID state, the Bluetooth default mode.
  inline constexpr std::uint8_t output_rumble_subcommand = 0x01;  ///< Output: rumble plus a subcommand.
  inline constexpr std::uint8_t output_rumble = 0x10;  ///< Output: rumble only.

  inline constexpr std::size_t input_report_size = 49;  ///< Bytes in a 0x21 or 0x30 input report, report ID included.
  inline constexpr std::size_t simple_report_size = 12;  ///< Bytes in a 0x3F input report, report ID included.
  inline constexpr std::size_t output_report_size = 49;  ///< Bytes in a 0x01 or 0x10 output report, report ID included.

  inline constexpr std::uint8_t sub_request_device_info = 0x02;  ///< Subcommand: device type, firmware and address.
  inline constexpr std::uint8_t sub_set_input_mode = 0x03;  ///< Subcommand: choose simple (0x3F) or full (0x30) reports.
  inline constexpr std::uint8_t sub_trigger_elapsed = 0x04;  ///< Subcommand: trigger button elapsed time.
  inline constexpr std::uint8_t sub_shipment_state = 0x08;  ///< Subcommand: set shipment low power state.
  inline constexpr std::uint8_t sub_spi_read = 0x10;  ///< Subcommand: read SPI flash.
  inline constexpr std::uint8_t sub_set_player_lights = 0x30;  ///< Subcommand: set the four player lights.
  inline constexpr std::uint8_t sub_get_player_lights = 0x31;  ///< Subcommand: read the player lights.
  inline constexpr std::uint8_t sub_set_home_light = 0x38;  ///< Subcommand: set the home button light.
  inline constexpr std::uint8_t sub_enable_imu = 0x40;  ///< Subcommand: enable or disable the motion sensors.
  inline constexpr std::uint8_t sub_enable_vibration = 0x48;  ///< Subcommand: enable or disable vibration.

  inline constexpr unsigned simple_repeat_ticks = 64;  ///< Ticks between repeated 0x3F reports in simple mode (~1 s).
  inline constexpr std::uint16_t stick_center = 2048;  ///< Centre of the 12-bit stick range.
  inline constexpr std::uint16_t stick_range = 1400;  ///< Deflection from centre to the calibrated edge.
  inline constexpr std::int64_t accel_sensitivity = 16384;  ///< Served factory accelerometer coefficient (4096 counts per g).
  inline constexpr std::int64_t gyro_sensitivity = 13371;  ///< Served factory gyroscope coefficient (936/13371 deg/s per count).

  /**
   * @brief Convert one Moonlight motion sample into Switch Pro device counts in the pad's own axis frame.
   *
   * @details Moonlight carries SDL's PlayStation-style frame; SDL's Switch driver maps device axes
   * into it as host x = -device Y, host y = device Z, host z = -device X. This applies the inverse,
   * scaled to the calibration the pad serves, so SDL and Steam read back the rate the client sent.
   *
   * @param type `motion_accel` (m/s^2) or `motion_gyro` (deg/s).
   * @param x Moonlight X.
   * @param y Moonlight Y.
   * @param z Moonlight Z.
   * @return Device X, Y, Z counts, or nothing for an unknown type.
   */
  std::optional<std::array<std::int16_t, 3>> switch_pro_motion_to_device(std::uint8_t type, float x, float y, float z);

  /**
   * @brief The Switch Pro pad's HID report descriptor.
   * @return The descriptor bytes.
   */
  const std::vector<std::uint8_t> &switch_pro_report_descriptor();

  /**
   * @brief One Switch Pro Controller as the driver presents it: state, reports and subcommand handling.
   *
   * @details Not thread safe; the driver serialises calls. Reports the pad must send go into an
   * ordered queue that the driver drains into pending HID read requests.
   */
  class switch_pro_t: public device_t {
  public:
    static constexpr unsigned report_period_ms = 15;  ///< Full-mode report cadence of a Bluetooth Pro Controller.

    /**
     * @brief Create a pad with a Bluetooth address.
     * @param address The pad's Bluetooth address, also its serial number.
     */
    explicit switch_pro_t(const address_t &address);

    /**
     * @brief Create a pad for a node with the node's default address.
     * @param slot The node number, 0-15.
     */
    explicit switch_pro_t(unsigned slot):
        switch_pro_t {device_address(slot)} {
    }

    kind_e kind() const override {
      return kind_e::switch_pro;
    }

    const std::vector<std::uint8_t> &report_descriptor() const override;

    std::uint16_t vendor_id() const override {
      return pad::vendor_id;
    }

    std::uint16_t product_id() const override {
      return pad::product_id;
    }

    std::uint16_t version_number() const override {
      return pad::version_number;
    }

    std::wstring manufacturer() const override {
      return L"Nintendo";
    }

    std::wstring product() const override {
      return L"Wireless Gamepad";
    }

    std::wstring serial() const override;

    unsigned tick_period_ms() const override {
      return report_period_ms;
    }

    /**
     * @brief Apply a new host state (feature report 0xA0).
     * @details In full mode this queues a fresh 0x30 report; in simple mode it queues a 0x3F report
     * if the buttons or sticks changed.
     * @param state The new state.
     */
    void set_host_state(const host_state_t &state) override;

    /**
     * @brief Handle an output report written by a HID client (Steam, SDL, a game).
     * @param data The report, report ID first.
     * @param size Bytes in `data`.
     * @return `true` if the report was understood.
     */
    bool handle_output(const std::uint8_t *data, std::size_t size) override;

    /**
     * @brief Periodic tick from the driver's report timer.
     * @details A Bluetooth Pro Controller in full mode streams reports about every 15 ms, and SDL
     * treats three seconds of silence as a disconnect. In full mode this queues a 0x30 report when
     * nothing is waiting to be read. In simple mode it repeats the 0x3F report every
     * `simple_repeat_ticks`: SDL adds a Bluetooth Switch pad only once it has read an input report, and
     * reports sent before Steam opened the pad are lost, so without this the pad would stay hidden
     * until the first button press.
     */
    void tick() override;

    /**
     * @brief Take the next report waiting to be read.
     * @return The report, or nothing if none is waiting.
     */
    std::optional<std::vector<std::uint8_t>> next_report() override;

    /**
     * @brief Current feedback for the host.
     * @return The feedback.
     */
    feedback_t feedback() const override;

    /**
     * @brief The current host state.
     * @return The state.
     */
    const host_state_t &host_state() const override;

    /**
     * @brief Build the current full (0x30) report without queueing it.
     * @return The report.
     */
    std::array<std::uint8_t, input_report_size> full_report();

    /**
     * @brief Build the current simple (0x3F) report.
     * @return The report.
     */
    std::array<std::uint8_t, simple_report_size> simple_report() const;

    /**
     * @brief Number of reports waiting to be read.
     * @return The queue length.
     */
    std::size_t queued() const override;

  private:
    void queue(const std::uint8_t *data, std::size_t size);
    void queue_full_report();
    void write_state(std::uint8_t *report);
    void handle_subcommand(const std::uint8_t *data, std::size_t size);
    void decode_rumble(const std::uint8_t *data);

    address_t address_;
    host_state_t state_;
    std::uint8_t timer_ = 0;
    unsigned simple_idle_ticks_ = 0;
    bool full_mode_ = false;
    bool imu_enabled_ = false;
    std::uint8_t player_lights_ = 0;
    std::uint16_t low_frequency_ = 0;
    std::uint16_t high_frequency_ = 0;
    std::deque<std::vector<std::uint8_t>> queue_;
  };
}  // namespace gamelink::pad
