/**
 * @file src/gamelink/pad/dualsense.h
 * @brief GameLink pad: a DualSense connected over Bluetooth.
 *
 * @details Follows what SDL's HIDAPI PS5 driver (src/joystick/hidapi/SDL_hidapi_ps5.c) reads and
 * writes over Bluetooth: the pad streams enhanced 0x31 input reports from the start, each ending in
 * a CRC-32 that SDL checks, and answers the pairing (0x09), firmware (0x20) and IMU calibration
 * (0x05) feature reports. SDL adds a Bluetooth DualSense straight away, without waiting for input,
 * and reads its battery from every 0x31 report.
 */
#pragma once

// standard includes
#include <array>
#include <deque>

// local includes
#include "pad.h"

namespace gamelink::pad {
  /**
   * @brief DualSense Bluetooth protocol constants and helpers.
   */
  namespace dualsense {
    inline constexpr std::uint16_t vendor_id = 0x054C;  ///< Sony.
    inline constexpr std::uint16_t product_id = 0x0CE6;  ///< DualSense Wireless Controller.
    inline constexpr std::uint16_t version_number = 0x0100;  ///< HID version number; SDL only puts it in the GUID.

    inline constexpr std::uint8_t report_state = 0x31;  ///< Input and output: Bluetooth enhanced report.
    inline constexpr std::size_t report_size = 78;  ///< Bytes in a 0x31 report, report ID and CRC included.
    inline constexpr std::uint8_t feature_calibration = 0x05;  ///< Feature: IMU calibration.
    inline constexpr std::size_t calibration_size = 41;  ///< Bytes in feature 0x05, CRC included.
    inline constexpr std::uint8_t feature_pairing = 0x09;  ///< Feature: pairing info (Bluetooth address).
    inline constexpr std::size_t pairing_size = 20;  ///< Bytes in feature 0x09, CRC included.
    inline constexpr std::uint8_t feature_firmware = 0x20;  ///< Feature: firmware information.
    inline constexpr std::size_t firmware_size = 64;  ///< Bytes in feature 0x20, CRC included.
    inline constexpr std::uint16_t firmware_version = 0x0224;  ///< 2.24, the first with full-strength rumble bytes.

    inline constexpr std::uint8_t crc_seed_input = 0xA1;  ///< CRC prefix byte of input reports.
    inline constexpr std::uint8_t crc_seed_output = 0xA2;  ///< CRC prefix byte of output reports.
    inline constexpr std::uint8_t crc_seed_feature = 0xA3;  ///< CRC prefix byte of feature reports.

    inline constexpr std::int64_t gyro_counts_per_dps = 16;  ///< Gyro counts per deg/s with the served calibration.
    inline constexpr std::int64_t accel_counts_per_g = 8192;  ///< Accelerometer counts per g with the served calibration.
    inline constexpr unsigned timestamp_units_per_ms = 3000;  ///< Sensor timestamp units (1/3 us) per millisecond.

    /**
     * @brief CRC-32 (IEEE, as zlib) of a seed byte followed by data, as the DualSense uses over Bluetooth.
     * @param seed The prefix byte: 0xA1 input, 0xA2 output, 0xA3 feature.
     * @param data The report bytes covered, report ID first.
     * @param size Bytes covered.
     * @return The CRC.
     */
    std::uint32_t crc32(std::uint8_t seed, const std::uint8_t *data, std::size_t size);

    /**
     * @brief Fill in a report's CRC trailer: CRC of seed + all bytes but the last four, stored little-endian in them.
     * @param seed The prefix byte.
     * @param report The report.
     * @param size Its size, trailer included.
     */
    void seal(std::uint8_t seed, std::uint8_t *report, std::size_t size);

    /**
     * @brief Check a report's CRC trailer.
     * @param seed The prefix byte.
     * @param report The report.
     * @param size Its size, trailer included.
     * @return `true` if the trailer matches.
     */
    bool sealed(std::uint8_t seed, const std::uint8_t *report, std::size_t size);

    /**
     * @brief Convert one Moonlight motion sample into DualSense counts.
     * @details The DualSense's axes are SDL's frame, so there is no remapping: gyro deg/s x 16,
     * accelerometer g x 8192, matching the calibration the pad serves.
     * @param type `motion_accel` (m/s^2) or `motion_gyro` (deg/s).
     * @param x Moonlight X.
     * @param y Moonlight Y.
     * @param z Moonlight Z.
     * @return Device X, Y, Z counts, or nothing for an unknown type.
     */
    std::optional<std::array<std::int16_t, 3>> motion_to_device(std::uint8_t type, float x, float y, float z);

    /**
     * @brief The DualSense pad's HID report descriptor.
     * @return The descriptor bytes.
     */
    const std::vector<std::uint8_t> &report_descriptor();
  }  // namespace dualsense

  /**
   * @brief One DualSense as the driver presents it.
   */
  class dualsense_t: public device_t {
  public:
    static constexpr unsigned report_period_ms = 4;  ///< Report cadence; SDL drops a silent Bluetooth pad after 500 ms.

    /**
     * @brief Create a pad with a Bluetooth address.
     * @param address The pad's Bluetooth address, also its serial number.
     */
    explicit dualsense_t(const address_t &address);

    /**
     * @brief Create a pad for a node with the node's default address.
     * @param node The node number.
     */
    explicit dualsense_t(unsigned node):
        dualsense_t {device_address(node)} {
    }

    kind_e kind() const override {
      return kind_e::dualsense;
    }

    const std::vector<std::uint8_t> &report_descriptor() const override {
      return dualsense::report_descriptor();
    }

    std::uint16_t vendor_id() const override {
      return dualsense::vendor_id;
    }

    std::uint16_t product_id() const override {
      return dualsense::product_id;
    }

    std::uint16_t version_number() const override {
      return dualsense::version_number;
    }

    std::wstring manufacturer() const override {
      return L"Sony Interactive Entertainment";
    }

    std::wstring product() const override {
      return L"DualSense Wireless Controller";
    }

    std::wstring serial() const override {
      return serial_number(address_);
    }

    unsigned tick_period_ms() const override {
      return report_period_ms;
    }

    void set_host_state(const host_state_t &state) override;
    bool handle_output(const std::uint8_t *data, std::size_t size) override;
    std::optional<std::vector<std::uint8_t>> get_feature(std::uint8_t id) override;
    void tick() override;
    std::optional<std::vector<std::uint8_t>> next_report() override;
    std::size_t queued() const override;
    feedback_t feedback() const override;
    const host_state_t &host_state() const override;

    /**
     * @brief Build the current 0x31 input report without queueing it.
     * @return The report.
     */
    std::array<std::uint8_t, dualsense::report_size> input_report();

  private:
    void queue_state();

    address_t address_;
    host_state_t state_;
    std::uint8_t sequence_ = 0;
    std::uint32_t packets_ = 0;
    std::uint32_t timestamp_ = 0;
    unsigned since_tick_ = 0;
    bool imu_enabled_ = false;
    std::uint8_t player_lights_ = 0;
    std::uint16_t low_frequency_ = 0;
    std::uint16_t high_frequency_ = 0;
    std::deque<std::vector<std::uint8_t>> queue_;
  };
}  // namespace gamelink::pad
