/**
 * @file gamelink/vdd/gamelinkvddctl.cpp
 * @brief `gamelinkvddctl`: check the SudoVDA virtual display driver without a stream.
 *
 * @details Run elevated (the driver's control interface is limited to SYSTEM and Administrators). Commands:
 *   - `status`: open the driver and print its protocol version and watchdog timeout.
 *   - `add W H HZ [seconds]`: add the GameLink display at that mode, keep it for `seconds` (default 30) while pinging
 *     the watchdog, print its GDI name, then remove it.
 *   - `remove`: remove the GameLink display if it exists.
 *
 * The host must not be streaming: it uses the same monitor GUID.
 */
#define NOMINMAX

// standard includes
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>

// local includes
#include "src/platform/windows/gamelink_vdisplay_driver.h"

using namespace std::chrono_literals;
namespace sudovda = gamelink::vdisplay::sudovda;

namespace {
  /**
   * @brief Open the driver or print why it failed.
   *
   * @return The device, or empty.
   */
  std::optional<sudovda::device_t> open_or_report() {
    DWORD error = 0;
    auto device = sudovda::device_t::open(&error);
    if (!device) {
      std::printf("driver not available (error %lu): run gamelink\\vdd\\install-vdd.ps1 elevated\n", error);
    }
    return device;
  }

  /**
   * @brief Print the usage text.
   *
   * @return Exit code 2.
   */
  int usage() {
    std::printf("usage: gamelinkvddctl status | add W H HZ [seconds] | remove\n");
    return 2;
  }
}  // namespace

/**
 * @brief Entry point.
 *
 * @param argc Argument count.
 * @param argv Arguments.
 * @return 0 on success.
 */
int main(int argc, char **argv) {
  if (argc < 2) {
    return usage();
  }
  const std::string command = argv[1];

  auto device = open_or_report();
  if (!device) {
    return 1;
  }

  if (command == "status") {
    const auto version = device->protocol_version();
    const auto watchdog = device->watchdog_timeout();
    if (version) {
      std::printf("protocol %u.%u.%u%s\n", version->major, version->minor, version->incremental, version->test_build ? " (test build)" : "");
    } else {
      std::printf("protocol version request failed (error %lu)\n", GetLastError());
    }
    if (watchdog) {
      std::printf("watchdog %u s%s\n", *watchdog, *watchdog == 0 ? " (off: displays stay after a host crash)" : "");
    }
    return version ? 0 : 1;
  }

  if (command == "remove") {
    const bool removed = device->remove(sudovda::gamelink_monitor_guid);
    std::printf(removed ? "removed\n" : "remove failed (error %lu)\n", GetLastError());
    return removed ? 0 : 1;
  }

  if (command == "add" && argc >= 5) {
    const auto width = static_cast<std::uint32_t>(std::strtoul(argv[2], nullptr, 10));
    const auto height = static_cast<std::uint32_t>(std::strtoul(argv[3], nullptr, 10));
    const auto hz = static_cast<std::uint32_t>(std::strtoul(argv[4], nullptr, 10));
    const auto seconds = argc >= 6 ? std::strtoul(argv[5], nullptr, 10) : 30ul;

    DWORD error = 0;
    device->remove(sudovda::gamelink_monitor_guid);
    const auto added = device->add(sudovda::gamelink_monitor_guid, width, height, hz * 1000, "GameLink", "GL0001", &error);
    if (!added) {
      std::printf("add failed (error %lu)\n", error);
      return 1;
    }
    std::printf("added %ux%u@%u: adapter %08lx:%08lx target %u\n", width, height, hz, static_cast<unsigned long>(added->adapter_luid.HighPart), added->adapter_luid.LowPart, added->target_id);

    std::wstring name;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds {seconds};
    while (std::chrono::steady_clock::now() < deadline) {
      if (name.empty()) {
        name = sudovda::gdi_name(*added);
        if (!name.empty()) {
          std::printf("active as %ls\n", name.c_str());
        }
      }
      if (!device->ping()) {
        std::printf("ping failed (error %lu)\n", GetLastError());
      }
      std::this_thread::sleep_for(500ms);
    }
    if (name.empty()) {
      std::printf("the display never became active\n");
    }
    std::printf(device->remove(sudovda::gamelink_monitor_guid) ? "removed\n" : "remove failed\n");
    return 0;
  }

  return usage();
}
