/**
 * @file gamelink/driver/gamelinkpadctl.cpp
 * @brief `gamelinkpadctl`: create, remove and test GameLink pad device nodes.
 *
 * @details Run elevated. Commands:
 *   - `install`: create the pad nodes (0-3 Switch Pro, 4-7 DualSense, 8-11 Xbox), install the driver on them and disable them.
 *   - `remove`: remove the pad nodes.
 *   - `status`: show each slot's node state and HID path.
 *   - `enable N` / `disable N`: enable or disable one slot.
 *   - `unplug N`: ask slot N's driver to unplug the pad (feature report 0xA2), as the host does before disabling.
 *   - `test N [percent] [seconds]`: enable slot N, report a discharging battery at `percent`, press
 *     the bottom face button once a second, print rumble feedback, then disable the slot.
 */
#define NOMINMAX

// standard includes
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>

// local includes
#include "src/platform/windows/gamelink_pad_device.h"

using namespace std::chrono_literals;
namespace pad = gamelink::pad;
namespace win = gamelink::pad::win;

namespace {
  /**
   * @brief Name of a node state.
   * @param state The state.
   * @return A short name.
   */
  const char *state_name(win::node_state_e state) {
    switch (state) {
      case win::node_state_e::missing:
        return "missing";
      case win::node_state_e::disabled:
        return "disabled";
      case win::node_state_e::enabled:
        return "enabled";
      case win::node_state_e::failed:
        return "failed";
    }
    return "?";
  }

  /**
   * @brief Print a Win32 result and turn it into an exit code.
   * @param what What was attempted.
   * @param result The Win32 result.
   * @return 0 on success, 1 otherwise.
   */
  int report(const char *what, DWORD result) {
    if (result != ERROR_SUCCESS) {
      std::printf("%s failed: error %lu\n", what, result);
      return 1;
    }
    std::printf("%s ok\n", what);
    return 0;
  }

  /**
   * @brief Wait for a slot's HID collection to appear.
   * @param slot The slot.
   * @param timeout How long to wait.
   * @return The HID path, or an empty string on timeout.
   */
  std::wstring wait_for_hid(unsigned slot, std::chrono::milliseconds timeout) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
      if (auto path = win::hid_path(slot)) {
        return *path;
      }
      std::this_thread::sleep_for(10ms);
    }
    return {};
  }

  /**
   * @brief The `test` command.
   * @param slot The slot.
   * @param percent Battery percentage to report.
   * @param seconds How long to run.
   * @return Exit code.
   */
  int run_test(unsigned slot, unsigned percent, unsigned seconds) {
    const auto started = std::chrono::steady_clock::now();
    if (report("enable", win::set_node_enabled(slot, true))) {
      return 1;
    }
    const auto path = wait_for_hid(slot, 5s);
    if (path.empty()) {
      std::printf("HID collection did not appear\n");
      return 1;
    }
    const auto ready = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started);
    std::printf("HID collection ready after %lld ms: %ls\n", static_cast<long long>(ready.count()), path.c_str());

    win::hid_handle_t handle;
    if (report("open", handle.open(path))) {
      return 1;
    }
    pad::host_state_t state;
    state.battery_percent = static_cast<std::uint8_t>(percent);
    state.battery_state = pad::battery_discharging;

    pad::feedback_t last {};
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds {seconds};
    unsigned tick = 0;
    while (std::chrono::steady_clock::now() < end) {
      state.buttons = (tick / 50) % 2 == 1 && (tick % 50) < 5 ? pad::button_a : 0;
      if (const auto result = handle.send_state(state); result != ERROR_SUCCESS) {
        std::printf("send_state failed: error %lu\n", result);
      }
      if (const auto feedback = handle.read_feedback(); feedback && !(*feedback == last)) {
        std::printf("feedback: low %u high %u lights 0x%02x imu %d full %d\n", feedback->low_frequency, feedback->high_frequency, feedback->player_lights, feedback->imu_enabled, feedback->full_mode);
        last = *feedback;
      }
      std::this_thread::sleep_for(20ms);
      ++tick;
    }
    handle.close();
    return report("disable", win::set_node_enabled(slot, false));
  }
}  // namespace

/**
 * @brief Entry point.
 * @param argc Argument count.
 * @param argv Arguments.
 * @return Exit code.
 */
int main(int argc, char **argv) {
  if (argc < 2) {
    std::printf("usage: gamelinkpadctl install|remove|status|enable N|disable N|unplug N|test N [percent] [seconds]\n");
    return 2;
  }
  const std::string command = argv[1];
  const unsigned slot = argc > 2 ? static_cast<unsigned>(std::strtoul(argv[2], nullptr, 10)) : 0;
  if (slot >= win::max_slots) {
    std::printf("slot must be 0-%u\n", win::max_slots - 1);
    return 2;
  }

  if (command == "install") {
    int failures = 0;
    for (unsigned s = 0; s < win::max_slots; ++s) {
      std::printf("slot %u: ", s);
      failures += report("create", win::create_node(s));
      std::printf("slot %u: ", s);
      failures += report("disable", win::set_node_enabled(s, false));
    }
    return failures == 0 ? 0 : 1;
  }
  if (command == "remove") {
    int failures = 0;
    for (unsigned s = 0; s < win::max_slots; ++s) {
      std::printf("slot %u: ", s);
      failures += report("remove", win::remove_node(s));
    }
    return failures == 0 ? 0 : 1;
  }
  if (command == "status") {
    for (unsigned s = 0; s < win::max_slots; ++s) {
      const auto path = win::hid_path(s);
      std::printf("slot %u: %s %ls\n", s, state_name(win::query_node(s)), path ? path->c_str() : L"");
    }
    return 0;
  }
  if (command == "enable" || command == "disable") {
    return report(command.c_str(), win::set_node_enabled(slot, command == "enable"));
  }
  if (command == "unplug") {
    return report("unplug", win::unplug_node(slot));
  }
  if (command == "test") {
    const unsigned percent = argc > 3 ? static_cast<unsigned>(std::strtoul(argv[3], nullptr, 10)) : 40;
    const unsigned seconds = argc > 4 ? static_cast<unsigned>(std::strtoul(argv[4], nullptr, 10)) : 60;
    return run_test(slot, percent > 100 ? 100 : percent, seconds);
  }
  std::printf("unknown command %s\n", command.c_str());
  return 2;
}
