/**
 * @file src/platform/windows/gamelink_vdisplay_driver.h
 * @brief Declarations for the SudoVDA control client shared by the GameLink host and `gamelinkvddctl.exe`.
 */
#pragma once

// standard includes
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

// platform includes
#include <windows.h>

/**
 * @brief Control client for the SudoVDA indirect display driver.
 *
 * The IOCTL codes and structures mirror `Common/Include/sudovda-ioctl.h` from SudoMaker/SudoVDA (MIT/CC0),
 * protocol version 0.2.
 */
namespace gamelink::vdisplay::sudovda {
  /**
   * @brief Monitor GUID of the GameLink display. Fixed, so Windows and the display layer see the same monitor each time.
   */
  constexpr GUID gamelink_monitor_guid = {0x5a2f6c1e, 0x7d4b, 0x4e8a, {0x9c, 0x3f, 0x1b, 0x6d, 0x0e, 0x9a, 0x4c, 0x72}};

  /**
   * @brief Hardware ID of the driver's root device node.
   */
  constexpr std::wstring_view hardware_id = L"Root\\SudoMaker\\SudoVDA";

  /**
   * @brief Protocol version reported by the driver.
   */
  struct protocol_version_t {
    std::uint8_t major;  ///< Major version.
    std::uint8_t minor;  ///< Minor version.
    std::uint8_t incremental;  ///< Patch version.
    bool test_build;  ///< Whether the driver is a test build.
  };

  /**
   * @brief Where Windows put an added display.
   */
  struct added_display_t {
    LUID adapter_luid;  ///< Adapter of the virtual display.
    std::uint32_t target_id;  ///< Target ID on that adapter.
  };

  /**
   * @brief An open handle to the driver's control interface.
   */
  class device_t {
  public:
    /**
     * @brief Open the first present SudoVDA control interface.
     *
     * @param error Receives the Win32 error when no device could be opened; may be null.
     * @return The device, or empty if the driver is not installed, not started or not accessible.
     */
    static std::optional<device_t> open(DWORD *error = nullptr);

    /**
     * @brief Take ownership of a handle.
     *
     * @param handle Open handle to the control interface.
     */
    explicit device_t(HANDLE handle);

    /**
     * @brief Close the handle.
     */
    ~device_t();

    /**
     * @brief Move the handle out of another device.
     *
     * @param other Device to move from; it no longer owns a handle.
     */
    device_t(device_t &&other) noexcept;

    /**
     * @brief Move the handle out of another device.
     *
     * @param other Device to move from; it no longer owns a handle.
     * @return This device.
     */
    device_t &operator=(device_t &&other) noexcept;

    /**
     * @brief Devices own a handle and are not copyable.
     */
    device_t(const device_t &) = delete;

    /**
     * @brief Devices own a handle and are not copyable.
     *
     * @return Never returns.
     */
    device_t &operator=(const device_t &) = delete;

    /**
     * @brief Read the driver's protocol version.
     *
     * @return The version, or empty if the request failed.
     */
    std::optional<protocol_version_t> protocol_version() const;

    /**
     * @brief Read the driver's watchdog timeout.
     *
     * @return Seconds without a request after which the driver removes every display (0 when off), or empty on error.
     */
    std::optional<std::uint32_t> watchdog_timeout() const;

    /**
     * @brief Ping the driver, which resets its watchdog.
     *
     * @return `true` if the driver answered.
     */
    bool ping() const;

    /**
     * @brief Add a virtual display. Adding a GUID that already exists returns the existing display unchanged.
     *
     * @param guid Monitor GUID.
     * @param width Preferred width.
     * @param height Preferred height.
     * @param refresh_millihz Preferred refresh rate in millihertz.
     * @param name Monitor name for the EDID, at most 13 characters.
     * @param serial Serial number string for the EDID, at most 13 characters.
     * @param error Receives the Win32 error on failure; may be null.
     * @return Where the display was added, or empty on failure.
     */
    std::optional<added_display_t> add(const GUID &guid, std::uint32_t width, std::uint32_t height, std::uint32_t refresh_millihz, std::string_view name, std::string_view serial, DWORD *error = nullptr) const;

    /**
     * @brief Remove a virtual display.
     *
     * @param guid Monitor GUID.
     * @return `true` if the display was removed or did not exist.
     */
    bool remove(const GUID &guid) const;

  private:
    HANDLE handle_;  ///< Control interface handle.
  };

  /**
   * @brief GDI name (`\\.\DISPLAYn`) of an active display target.
   *
   * @param display Adapter and target of the display.
   * @return The name, or an empty string if the target is not active.
   */
  std::wstring gdi_name(const added_display_t &display);
}  // namespace gamelink::vdisplay::sudovda
