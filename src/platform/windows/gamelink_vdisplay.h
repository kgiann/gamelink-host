/**
 * @file src/platform/windows/gamelink_vdisplay.h
 * @brief Declarations for the Windows GameLink virtual display backend, which drives the SudoVDA driver.
 */
#pragma once

// standard includes
#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

// lib includes
#include <display_device/types.h>

/**
 * @brief Helpers of the SudoVDA backend that do not need the driver.
 */
namespace gamelink::vdisplay::windows {
  /**
   * @brief Monitor name written into the virtual display's EDID; Windows shows it as the monitor's friendly name.
   */
  constexpr std::string_view monitor_name = "GameLink";

  /**
   * @brief Whether the host speaks the driver's IOCTL protocol version.
   *
   * @param major Driver protocol major version.
   * @param minor Driver protocol minor version.
   * @return `true` for 0.2 and later 0.x versions, the layout this backend was written against.
   */
  bool protocol_compatible(std::uint8_t major, std::uint8_t minor);

  /**
   * @brief How often to ping the driver so its watchdog keeps the display.
   *
   * @param watchdog_seconds Driver watchdog timeout; 0 means the watchdog is off.
   * @return A third of the timeout (at least 100 ms), or empty when no pings are needed.
   */
  std::optional<std::chrono::milliseconds> ping_interval(std::uint32_t watchdog_seconds);

  /**
   * @brief Find the GameLink virtual display among the enumerated displays.
   *
   * @param devices Displays from the display device layer.
   * @return The device ID of the display whose friendly name is monitor_name, or empty if it is not there yet.
   */
  std::optional<std::string> find_device_id(const display_device::EnumeratedDeviceList &devices);
}  // namespace gamelink::vdisplay::windows
