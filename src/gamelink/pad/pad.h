/**
 * @file src/gamelink/pad/pad.h
 * @brief GameLink pad: what every emulated controller shares, compiled by the driver and the host.
 *
 * @details The GameLink pad driver presents each virtual pad as a real controller connected over
 * Bluetooth, because Steam shows a controller's battery only for Bluetooth pads. A pad has a kind
 * (Switch Pro, DualSense or Xbox) fixed by its device node: nodes 0-3 are Switch Pro pads, 4-7
 * DualSense and 8-11 Xbox. The host drives every kind the same way, with the vendor feature reports
 * 0xA0 (state in), 0xA1 (feedback out) and 0xA2 (unplug) defined here; each kind turns that state into its own
 * console protocol (see `switch_pro.h`, `dualsense.h`, `xbox.h`).
 */
#pragma once

// standard includes
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

/**
 * @brief The GameLink virtual pad: protocol, driver interface and host backend.
 */
namespace gamelink::pad {
  /**
   * @brief The controller a pad emulates.
   */
  enum class kind_e : std::uint8_t {
    switch_pro = 0,  ///< Nintendo Switch Pro Controller.
    dualsense = 1,  ///< Sony DualSense.
    xbox = 2,  ///< Microsoft Xbox Wireless Controller.
  };

  using address_t = std::array<std::uint8_t, 6>;  ///< A Bluetooth address, most significant byte first.

  inline constexpr unsigned kind_count = 3;  ///< Pad kinds.
  inline constexpr unsigned slots_per_kind = 4;  ///< Device nodes, and so pads at once, per kind.
  inline constexpr unsigned node_count = kind_count * slots_per_kind;  ///< Device nodes in all.

  /**
   * @brief The kind of pad a device node presents.
   * @param node The node number, 0 to `node_count - 1`.
   * @return Its kind.
   */
  constexpr kind_e kind_of_node(unsigned node) {
    return static_cast<kind_e>((node / slots_per_kind) % kind_count);
  }

  /**
   * @brief The first device node of a kind.
   * @param kind The kind.
   * @return Its first node number.
   */
  constexpr unsigned first_node(kind_e kind) {
    return static_cast<unsigned>(kind) * slots_per_kind;
  }

  /**
   * @brief A kind's name for logs.
   * @param kind The kind.
   * @return The name.
   */
  const char *kind_name(kind_e kind);

  inline constexpr std::uint8_t feature_host_state = 0xA0;  ///< Feature (set): GameLink host state for the pad.
  inline constexpr std::uint8_t feature_feedback = 0xA1;  ///< Feature (get): rumble and lights for the GameLink host.
  inline constexpr std::uint8_t feature_unplug = 0xA2;  ///< Feature (set): the GameLink host unplugs the pad.
  inline constexpr std::size_t feature_report_size = 64;  ///< Bytes in a GameLink feature report, report ID included.

  /**
   * @brief Moonlight button flags, as the host receives them in `gamepad_state_t::buttonFlags`.
   */
  enum button_e : std::uint32_t {
    button_dpad_up = 0x0001,  ///< D-pad up.
    button_dpad_down = 0x0002,  ///< D-pad down.
    button_dpad_left = 0x0004,  ///< D-pad left.
    button_dpad_right = 0x0008,  ///< D-pad right.
    button_start = 0x0010,  ///< Start (Switch plus, DualSense Options, Xbox Menu).
    button_back = 0x0020,  ///< Back (Switch minus, DualSense Create, Xbox View).
    button_left_stick = 0x0040,  ///< Left stick click.
    button_right_stick = 0x0080,  ///< Right stick click.
    button_left_shoulder = 0x0100,  ///< Left shoulder.
    button_right_shoulder = 0x0200,  ///< Right shoulder.
    button_home = 0x0400,  ///< Home (Switch Home, PS, Xbox).
    button_a = 0x1000,  ///< Bottom face button.
    button_b = 0x2000,  ///< Right face button.
    button_x = 0x4000,  ///< Left face button.
    button_y = 0x8000,  ///< Top face button.
    button_paddle1 = 0x010000,  ///< Paddle 1 (upper right).
    button_paddle2 = 0x020000,  ///< Paddle 2 (upper left).
    button_paddle3 = 0x040000,  ///< Paddle 3 (lower right).
    button_paddle4 = 0x080000,  ///< Paddle 4 (lower left).
    button_touchpad = 0x100000,  ///< Touchpad click.
    button_misc = 0x200000,  ///< Misc button (Switch Capture, DualSense mute, Xbox Share).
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
   * @details Motion is already converted to the pad kind's device counts (see `motion_to_device`),
   * so the driver only copies it into reports.
   */
  struct host_state_t {
    std::uint32_t buttons = 0;  ///< Moonlight button flags.
    std::uint8_t left_trigger = 0;  ///< Left trigger, 0-255.
    std::uint8_t right_trigger = 0;  ///< Right trigger, 0-255.
    std::int16_t left_x = 0;  ///< Left stick X, positive right.
    std::int16_t left_y = 0;  ///< Left stick Y, positive up.
    std::int16_t right_x = 0;  ///< Right stick X, positive right.
    std::int16_t right_y = 0;  ///< Right stick Y, positive up.
    std::array<std::int16_t, 3> accel {0, 0, 4096};  ///< Accelerometer in device counts; the Switch Pro's rest value.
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
   * @brief The host state a new pad of a kind starts from: neutral, with the motion values of a pad at rest.
   * @param kind The kind.
   * @return The state.
   */
  host_state_t resting_state(kind_e kind);

  /**
   * @brief Feedback the driver reports to the host in feature report 0xA1.
   */
  struct feedback_t {
    std::uint16_t low_frequency = 0;  ///< Low-frequency (large) motor, 0-65535.
    std::uint16_t high_frequency = 0;  ///< High-frequency (small) motor, 0-65535.
    std::uint8_t player_lights = 0;  ///< Player lights as the host last set them.
    bool imu_enabled = false;  ///< The host turned the motion sensors on.
    bool full_mode = false;  ///< The host switched the pad to its full report mode.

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
   * Swapping maps them by label instead: the bottom button becomes the Switch A button. Only
   * meaningful for Switch Pro pads.
   *
   * @param buttons Moonlight button flags (`button_e`).
   * @return The flags with A/B and X/Y exchanged; other buttons are unchanged.
   */
  std::uint32_t swap_face_buttons(std::uint32_t buttons);

  /**
   * @brief Convert one Moonlight motion sample into a pad kind's device counts and axis frame.
   *
   * @details Moonlight carries SDL's frame: m/s^2 and deg/s, PlayStation-style axes. Each kind
   * applies the inverse of what SDL does when it reads that kind, so SDL and Steam read back the
   * values the client sent.
   *
   * @param kind The pad kind.
   * @param type `motion_accel` (m/s^2) or `motion_gyro` (deg/s).
   * @param x Moonlight X.
   * @param y Moonlight Y.
   * @param z Moonlight Z.
   * @return Device X, Y, Z counts, or nothing for an unknown type or a kind without motion sensors.
   */
  std::optional<std::array<std::int16_t, 3>> motion_to_device(kind_e kind, std::uint8_t type, float x, float y, float z);

  /**
   * @brief A pad's locally administered Bluetooth address for a node, most significant byte first.
   * @details The address a pad has when the host gives it none of its own (see `make_device`).
   * @param node The node number, 0-15.
   * @return The address.
   */
  address_t device_address(unsigned node);

  /**
   * @brief The HID serial number string for an address: twelve lowercase hex digits, most significant byte first.
   * @param address The address.
   * @return The serial number.
   */
  std::wstring serial_number(const address_t &address);

  /**
   * @brief The HID serial number string for a node: its default address as twelve lowercase hex digits.
   * @param node The node number, 0-15.
   * @return The serial number.
   */
  std::wstring serial_number(unsigned node);

  /**
   * @brief Clamp a 64-bit value into the signed 16-bit range.
   * @param value The value.
   * @return The clamped value.
   */
  std::int16_t clamp_i16(std::int64_t value);

  /**
   * @brief Store a 16-bit value little-endian.
   * @param out Destination, two bytes.
   * @param value The value.
   */
  void put_u16(std::uint8_t *out, std::uint16_t value);

  /**
   * @brief Read a little-endian 16-bit value.
   * @param in Source, two bytes.
   * @return The value.
   */
  std::uint16_t get_u16(const std::uint8_t *in);

  /**
   * @brief One emulated controller as the driver presents it.
   *
   * @details Not thread safe; the driver serialises calls. Reports the pad must send go into an
   * ordered queue that the driver drains into pending HID read requests.
   */
  class device_t {
  public:
    virtual ~device_t() = default;

    /**
     * @brief The kind of controller this pad emulates.
     * @return The kind.
     */
    virtual kind_e kind() const = 0;

    /**
     * @brief The HID report descriptor.
     * @return The descriptor bytes.
     */
    virtual const std::vector<std::uint8_t> &report_descriptor() const = 0;

    /**
     * @brief USB-style vendor ID reported to HIDClass.
     * @return The vendor ID.
     */
    virtual std::uint16_t vendor_id() const = 0;

    /**
     * @brief Product ID reported to HIDClass.
     * @return The product ID.
     */
    virtual std::uint16_t product_id() const = 0;

    /**
     * @brief HID version number reported to HIDClass.
     * @return The version number.
     */
    virtual std::uint16_t version_number() const = 0;

    /**
     * @brief HID manufacturer string.
     * @return The string.
     */
    virtual std::wstring manufacturer() const = 0;

    /**
     * @brief HID product string.
     * @return The string.
     */
    virtual std::wstring product() const = 0;

    /**
     * @brief HID serial number string.
     * @return The string.
     */
    virtual std::wstring serial() const = 0;

    /**
     * @brief Apply a new host state (feature report 0xA0).
     * @param state The new state.
     */
    virtual void set_host_state(const host_state_t &state) = 0;

    /**
     * @brief Handle an output report written by a HID client (Steam, SDL, a game).
     * @param data The report, report ID first.
     * @param size Bytes in `data`.
     * @return `true` if the report was understood.
     */
    virtual bool handle_output(const std::uint8_t *data, std::size_t size) = 0;

    /**
     * @brief Answer a feature report a HID client asks for, other than the GameLink 0xA1 report.
     * @param id The report ID.
     * @return The report, report ID first, or nothing if the kind has no such feature report.
     */
    virtual std::optional<std::vector<std::uint8_t>> get_feature([[maybe_unused]] std::uint8_t id) {
      return std::nullopt;
    }

    /**
     * @brief Periodic tick from the driver's report timer, every `tick_period_ms`.
     */
    virtual void tick() = 0;

    /**
     * @brief Milliseconds between ticks this kind wants.
     * @return The period.
     */
    virtual unsigned tick_period_ms() const = 0;

    /**
     * @brief Take the next report waiting to be read.
     * @return The report, or nothing if none is waiting.
     */
    virtual std::optional<std::vector<std::uint8_t>> next_report() = 0;

    /**
     * @brief Number of reports waiting to be read.
     * @return The queue length.
     */
    virtual std::size_t queued() const = 0;

    /**
     * @brief Current feedback for the host.
     * @return The feedback.
     */
    virtual feedback_t feedback() const = 0;

    /**
     * @brief The current host state.
     * @return The state.
     */
    virtual const host_state_t &host_state() const = 0;
  };

  /**
   * @brief Create the pad a device node presents.
   * @param node The node number; its kind follows from `kind_of_node`.
   * @param address The pad's Bluetooth address, which is also its serial number; `device_address(node)` if not given.
   * @return The pad, or nothing if out of memory.
   */
  std::unique_ptr<device_t> make_device(unsigned node, const std::optional<address_t> &address = std::nullopt);
}  // namespace gamelink::pad
