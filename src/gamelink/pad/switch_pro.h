/**
 * @file src/gamelink/pad/switch_pro.h
 * @brief Switch Pro Controller protocol shared by the GameLink pad driver and the host.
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

/**
 * @brief The GameLink virtual pad: protocol, driver interface and host backend.
 */
namespace gamelink::pad {
  inline constexpr std::uint16_t vendor_id = 0x057E;  ///< Nintendo.
  inline constexpr std::uint16_t product_id = 0x2009;  ///< Switch Pro Controller.
  inline constexpr std::uint16_t version_number = 0x0001;  ///< HID version number a Bluetooth Pro Controller reports.

  inline constexpr std::uint8_t report_subcommand_reply = 0x21;  ///< Input: subcommand reply with controller state.
  inline constexpr std::uint8_t report_full = 0x30;  ///< Input: full controller state with motion.
  inline constexpr std::uint8_t report_simple = 0x3F;  ///< Input: simple HID state, the Bluetooth default mode.
  inline constexpr std::uint8_t output_rumble_subcommand = 0x01;  ///< Output: rumble plus a subcommand.
  inline constexpr std::uint8_t output_rumble = 0x10;  ///< Output: rumble only.
  inline constexpr std::uint8_t feature_host_state = 0xA0;  ///< Feature (set): GameLink host state for the pad.
  inline constexpr std::uint8_t feature_feedback = 0xA1;  ///< Feature (get): rumble and lights for the GameLink host.
  inline constexpr std::uint8_t feature_unplug = 0xA2;  ///< Feature (set): the GameLink host unplugs the pad.

  inline constexpr std::size_t input_report_size = 49;  ///< Bytes in a 0x21 or 0x30 input report, report ID included.
  inline constexpr std::size_t simple_report_size = 12;  ///< Bytes in a 0x3F input report, report ID included.
  inline constexpr std::size_t output_report_size = 49;  ///< Bytes in a 0x01 or 0x10 output report, report ID included.
  inline constexpr std::size_t feature_report_size = 64;  ///< Bytes in a GameLink feature report, report ID included.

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
   * @brief Moonlight button flags, as the host receives them in `gamepad_state_t::buttonFlags`.
   */
  enum button_e : std::uint32_t {
    button_dpad_up = 0x0001,  ///< D-pad up.
    button_dpad_down = 0x0002,  ///< D-pad down.
    button_dpad_left = 0x0004,  ///< D-pad left.
    button_dpad_right = 0x0008,  ///< D-pad right.
    button_start = 0x0010,  ///< Start, the Switch plus button.
    button_back = 0x0020,  ///< Back, the Switch minus button.
    button_left_stick = 0x0040,  ///< Left stick click.
    button_right_stick = 0x0080,  ///< Right stick click.
    button_left_shoulder = 0x0100,  ///< Left shoulder, the Switch L button.
    button_right_shoulder = 0x0200,  ///< Right shoulder, the Switch R button.
    button_home = 0x0400,  ///< Home.
    button_a = 0x1000,  ///< Bottom face button (Nintendo B position).
    button_b = 0x2000,  ///< Right face button (Nintendo A position).
    button_x = 0x4000,  ///< Left face button (Nintendo Y position).
    button_y = 0x8000,  ///< Top face button (Nintendo X position).
    button_touchpad = 0x100000,  ///< Touchpad click, sent as Capture.
    button_misc = 0x200000,  ///< Misc button (Share, Capture).
  };

  /**
   * @brief Battery states as the Moonlight protocol defines them (`LI_BATTERY_STATE_*`).
   */
  enum battery_state_e : std::uint8_t {
    battery_unknown = 0x00,  ///< State not known.
    battery_not_present = 0x01,  ///< No battery.
    battery_discharging = 0x02,  ///< Running on battery.
    battery_charging = 0x03,  ///< Charging.
    battery_not_charging = 0x04,  ///< Plugged in but not charging.
    battery_full = 0x05,  ///< Plugged in and full.
  };

  inline constexpr std::uint8_t battery_percentage_unknown = 0xFF;  ///< `LI_BATTERY_PERCENTAGE_UNKNOWN`.

  /**
   * @brief Motion sensor kinds as the Moonlight protocol defines them (`LI_MOTION_TYPE_*`).
   */
  enum motion_type_e : std::uint8_t {
    motion_accel = 0x01,  ///< Accelerometer, m/s^2.
    motion_gyro = 0x02,  ///< Gyroscope, deg/s.
  };

  /**
   * @brief Everything the host knows about one pad, sent to the driver in feature report 0xA0.
   *
   * @details Motion is already converted to device counts (see `motion_to_device`), so the driver
   * only copies it into reports.
   */
  struct host_state_t {
    std::uint32_t buttons = 0;  ///< Moonlight button flags.
    std::uint8_t left_trigger = 0;  ///< Left trigger, 0-255; the Switch ZL button is pressed above zero.
    std::uint8_t right_trigger = 0;  ///< Right trigger, 0-255; the Switch ZR button is pressed above zero.
    std::int16_t left_x = 0;  ///< Left stick X, positive right.
    std::int16_t left_y = 0;  ///< Left stick Y, positive up.
    std::int16_t right_x = 0;  ///< Right stick X, positive right.
    std::int16_t right_y = 0;  ///< Right stick Y, positive up.
    std::array<std::int16_t, 3> accel {0, 0, 4096};  ///< Accelerometer in device counts; rest is one g on Z.
    std::array<std::int16_t, 3> gyro {0, 0, 0};  ///< Gyroscope in device counts.
    std::uint8_t battery_percent = 100;  ///< Battery charge, 0-100.
    std::uint8_t battery_state = battery_discharging;  ///< `battery_state_e`.

    /**
     * @brief Compare two states field by field.
     * @param other The state to compare with.
     * @return `true` when every field matches.
     */
    bool operator==(const host_state_t &other) const = default;
  };

  /**
   * @brief Feedback the driver reports to the host in feature report 0xA1.
   */
  struct feedback_t {
    std::uint16_t low_frequency = 0;  ///< Low-frequency (large) motor, 0-65535.
    std::uint16_t high_frequency = 0;  ///< High-frequency (small) motor, 0-65535.
    std::uint8_t player_lights = 0;  ///< Player lights as the host last set them.
    bool imu_enabled = false;  ///< The host turned the motion sensors on.
    bool full_mode = false;  ///< The host asked for full (0x30) reports.

    /**
     * @brief Compare two feedback values field by field.
     * @param other The feedback to compare with.
     * @return `true` when every field matches.
     */
    bool operator==(const feedback_t &other) const = default;
  };

  /**
   * @brief Serialise a host state into feature report 0xA0.
   * @param state The state to send.
   * @return The feature report, report ID first, `feature_report_size` bytes.
   */
  std::array<std::uint8_t, feature_report_size> encode_host_state(const host_state_t &state);

  /**
   * @brief Parse feature report 0xA0.
   * @param data The report, report ID first.
   * @param size Bytes in `data`.
   * @return The state, or nothing if the report is not a valid 0xA0 report of a known version.
   */
  std::optional<host_state_t> decode_host_state(const std::uint8_t *data, std::size_t size);

  /**
   * @brief Serialise driver feedback into feature report 0xA1.
   * @param feedback The feedback to report.
   * @return The feature report, report ID first, `feature_report_size` bytes.
   */
  std::array<std::uint8_t, feature_report_size> encode_feedback(const feedback_t &feedback);

  /**
   * @brief Parse feature report 0xA1.
   * @param data The report, report ID first.
   * @param size Bytes in `data`.
   * @return The feedback, or nothing if the report is not a valid 0xA1 report of a known version.
   */
  std::optional<feedback_t> decode_feedback(const std::uint8_t *data, std::size_t size);

  /**
   * @brief Serialise an unplug request into feature report 0xA2.
   *
   * @details The driver answers it by failing its device, which Windows handles like a Bluetooth pad going out of
   * range: a surprise removal that applications cannot veto. A polite disable is vetoed for as long as any
   * application (Steam's web helper, for one) keeps the pad open.
   * @return The feature report, report ID first, `feature_report_size` bytes.
   */
  std::array<std::uint8_t, feature_report_size> encode_unplug();

  /**
   * @brief Whether a feature report is a valid 0xA2 unplug request.
   * @param data The report, report ID first.
   * @param size Bytes in `data`.
   * @return `true` for a 0xA2 report of a known version.
   */
  bool is_unplug(const std::uint8_t *data, std::size_t size);

  /**
   * @brief Swap the face buttons: A with B and X with Y.
   *
   * @details Pads map buttons by position, so the client's bottom button is where Nintendo prints B.
   * Swapping maps them by label instead: the bottom button becomes the Switch A button.
   *
   * @param buttons Moonlight button flags (`button_e`).
   * @return The flags with A/B and X/Y exchanged; other buttons are unchanged.
   */
  std::uint32_t swap_face_buttons(std::uint32_t buttons);

  /**
   * @brief Convert one Moonlight motion sample into device counts in the pad's own axis frame.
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
  std::optional<std::array<std::int16_t, 3>> motion_to_device(std::uint8_t type, float x, float y, float z);

  /**
   * @brief The pad's HID report descriptor.
   * @return The descriptor bytes.
   */
  const std::vector<std::uint8_t> &report_descriptor();

  /**
   * @brief The pad's locally administered Bluetooth address for a slot, most significant byte first.
   * @param slot The pad slot, 0-15.
   * @return The address.
   */
  std::array<std::uint8_t, 6> device_address(unsigned slot);

  /**
   * @brief The HID serial number string for a slot: its address as twelve lowercase hex digits.
   * @param slot The pad slot, 0-15.
   * @return The serial number.
   */
  std::wstring serial_number(unsigned slot);

  /**
   * @brief One Switch Pro Controller as the driver presents it: state, reports and subcommand handling.
   *
   * @details Not thread safe; the driver serialises calls. Reports the pad must send go into an
   * ordered queue that the driver drains into pending HID read requests.
   */
  class device_t {
  public:
    /**
     * @brief Create a pad for a slot.
     * @param slot The pad slot, 0-15; it picks the address and serial number.
     */
    explicit device_t(unsigned slot);

    /**
     * @brief Apply a new host state (feature report 0xA0).
     * @details In full mode this queues a fresh 0x30 report; in simple mode it queues a 0x3F report
     * if the buttons or sticks changed.
     * @param state The new state.
     */
    void set_host_state(const host_state_t &state);

    /**
     * @brief Handle an output report written by a HID client (Steam, SDL, a game).
     * @param data The report, report ID first.
     * @param size Bytes in `data`.
     * @return `true` if the report was understood.
     */
    bool handle_output(const std::uint8_t *data, std::size_t size);

    /**
     * @brief Periodic tick from the driver's report timer.
     * @details A Bluetooth Pro Controller in full mode streams reports about every 15 ms, and SDL
     * treats three seconds of silence as a disconnect. In full mode this queues a 0x30 report when
     * nothing is waiting to be read. In simple mode it repeats the 0x3F report every
     * `simple_repeat_ticks`: SDL adds a Bluetooth Switch pad only once it has read an input report, and
     * reports sent before Steam opened the pad are lost, so without this the pad would stay hidden
     * until the first button press.
     */
    void tick();

    /**
     * @brief Take the next report waiting to be read.
     * @return The report, or nothing if none is waiting.
     */
    std::optional<std::vector<std::uint8_t>> next_report();

    /**
     * @brief Current feedback for the host.
     * @return The feedback.
     */
    feedback_t feedback() const;

    /**
     * @brief The current host state.
     * @return The state.
     */
    const host_state_t &host_state() const;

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
    std::size_t queued() const;

  private:
    void queue(const std::uint8_t *data, std::size_t size);
    void queue_full_report();
    void write_state(std::uint8_t *report);
    void handle_subcommand(const std::uint8_t *data, std::size_t size);
    void decode_rumble(const std::uint8_t *data);

    unsigned slot_;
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
