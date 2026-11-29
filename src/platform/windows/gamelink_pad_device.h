/**
 * @file src/platform/windows/gamelink_pad_device.h
 * @brief Device nodes and HID handles for GameLink pads, shared by the host and `gamelinkpadctl`.
 *
 * @details Each pad slot is a root-enumerated device node `ROOT\GAMELINKPAD\000N` driven by the
 * GameLink pad driver. The node carries the compatible ID `GAMELINKPAD\BTHENUM`: SDL (and so
 * Steam) decides a HID device is Bluetooth when its parent node has a compatible ID containing
 * "BTHENUM", and no Windows INF matches this one, so driver ranking cannot pick another driver.
 * Nodes are created once and then enabled while a client's controller is connected and disabled
 * otherwise, which keeps idle pads out of Steam's controller list.
 */
#pragma once

// standard includes
#include <cstdint>
#include <optional>
#include <string>

// platform includes
#include <windows.h>

// local includes
#include "src/gamelink/pad/pad.h"

namespace gamelink::pad::win {
  inline constexpr unsigned max_slots = node_count;  ///< Pad device nodes: four per kind (Switch Pro, DualSense, Xbox).
  inline constexpr wchar_t hardware_id[] = L"ROOT\\GAMELINKPAD";  ///< Hardware ID the driver INF matches.
  /// First hardware ID of the Xbox nodes; HIDClass names their HID collection `HID\VID_045E&PID_0B13&IG_00` after it.
  inline constexpr wchar_t xbox_hardware_id[] = L"GAMELINKPAD\\VID_045E&PID_0B13&IG_00";
  inline constexpr wchar_t compatible_id[] = L"GAMELINKPAD\\BTHENUM";  ///< Marks the pads as Bluetooth for SDL.

  /**
   * @brief Device instance ID of a pad slot.
   * @param slot The slot.
   * @return `ROOT\GAMELINKPAD\000N`.
   */
  std::wstring instance_id(unsigned slot);

  /**
   * @brief Build a REG_MULTI_SZ value from one string.
   * @param value The string.
   * @return The string followed by two NUL characters.
   */
  std::wstring multi_sz(const std::wstring &value);

  /**
   * @brief Hardware IDs of a slot's node.
   *
   * @details Every node has `ROOT\GAMELINKPAD`, which the driver INF matches. Xbox nodes have
   * `xbox_hardware_id` in front of it. HIDClass derives the pad's HID collection IDs from its parent's
   * hardware IDs, so an Xbox pad's collection becomes `HID\VID_045E&PID_0B13&IG_00`, which Windows'
   * own xinputhid.inf matches: it puts the xinputhid filter on the collection, as on a real Xbox pad,
   * and XInput lists the pad. Without it SDL, and so Steam, ignores the pad: SDL leaves Xbox pads on
   * Windows to XInput and skips them in its HID and DirectInput backends.
   * @param slot The slot.
   * @return The IDs as a REG_MULTI_SZ value.
   */
  std::wstring hardware_ids(unsigned slot);

  /**
   * @brief Check that an instance ID belongs to a GameLink pad and get its slot.
   * @param id A device instance ID.
   * @return The slot, or nothing if `id` is not a GameLink pad node.
   */
  std::optional<unsigned> slot_from_instance_id(const std::wstring &id);

  /**
   * @brief State of a pad's device node.
   */
  enum class node_state_e {
    missing,  ///< No node for the slot.
    disabled,  ///< Node exists and is disabled.
    enabled,  ///< Node exists and is enabled (started or starting).
    failed,  ///< Node exists but has a problem other than being disabled, such as no driver.
  };

  /**
   * @brief Query a slot's node.
   * @param slot The slot.
   * @return The node state.
   */
  node_state_e query_node(unsigned slot);

  /**
   * @brief Create a slot's node and install the GameLink pad driver from the driver store on it.
   * @details Does nothing if the node exists with the right hardware IDs; a node with other IDs, such as
   * an Xbox node from an older install, is removed and created again. Needs administrator rights and the
   * driver package in the driver store (`pnputil /add-driver gamelinkpad.inf`).
   * @param slot The slot.
   * @return ERROR_SUCCESS or a Win32 error.
   */
  DWORD create_node(unsigned slot);

  /**
   * @brief Remove a slot's node.
   * @param slot The slot.
   * @return ERROR_SUCCESS (also when the node does not exist) or a Win32 error.
   */
  DWORD remove_node(unsigned slot);

  /**
   * @brief Enable or disable a slot's node. Disabling persists across reboots.
   * @details Enabling a node that is up but failed, as an unplugged pad leaves it, turns it off and on again.
   * @param slot The slot.
   * @param enabled `true` to enable.
   * @return ERROR_SUCCESS or a Win32 error.
   */
  DWORD set_node_enabled(unsigned slot, bool enabled);

  inline constexpr wchar_t address_value[] = L"GameLinkAddress";  ///< REG_BINARY in a node's `Device Parameters` key: its pad's address.

  /**
   * @brief Give a slot's pad its Bluetooth address: `GameLinkAddress` (6 bytes, REG_BINARY) in the node's
   *        `Device Parameters` key, which the driver reads when the node starts.
   * @param slot The slot.
   * @param address The address, most significant byte first, or nothing to remove the value (the pad then has its
   *        node's default address).
   * @return ERROR_SUCCESS (also when there is nothing to remove) or a Win32 error.
   */
  DWORD set_node_address(unsigned slot, const std::optional<address_t> &address);

  /**
   * @brief Set the name Windows shows for a slot's node (its friendly name), as in Device Manager.
   * @param slot The slot.
   * @param name The name, or an empty string to remove it (Windows then shows "GameLink virtual pad").
   * @return ERROR_SUCCESS or a Win32 error.
   */
  DWORD set_node_friendly_name(unsigned slot, const std::wstring &name);

  /**
   * @brief Find the HID interface path of a slot's pad.
   * @param slot The slot.
   * @return The device interface path, or nothing while the pad's HID collection is not present.
   */
  std::optional<std::wstring> hid_path(unsigned slot);

  /**
   * @brief Unplug a pad: ask its driver to fail the device (feature report 0xA2).
   *
   * @details Windows then surprise-removes the pad's HID collection, which no application can veto, and the node
   * shows a problem until it is disabled or restarted. Opens its own handle to the collection.
   * @param slot The slot.
   * @return ERROR_SUCCESS, ERROR_NOT_FOUND when the pad's HID collection is not present, or another Win32 error.
   */
  DWORD unplug_node(unsigned slot);

  /**
   * @brief An open handle to a pad's HID collection, used for the GameLink feature reports.
   */
  class hid_handle_t {
  public:
    hid_handle_t() = default;
    ~hid_handle_t();
    hid_handle_t(const hid_handle_t &) = delete;
    hid_handle_t &operator=(const hid_handle_t &) = delete;

    /**
     * @brief Move constructor.
     * @param other The handle to take over.
     */
    hid_handle_t(hid_handle_t &&other) noexcept;

    /**
     * @brief Move assignment.
     * @param other The handle to take over.
     * @return This handle.
     */
    hid_handle_t &operator=(hid_handle_t &&other) noexcept;

    /**
     * @brief Open a HID interface path.
     * @param path The path.
     * @return ERROR_SUCCESS or a Win32 error.
     */
    DWORD open(const std::wstring &path);

    /**
     * @brief Close the handle.
     */
    void close();

    /**
     * @brief Whether the handle is open.
     * @return `true` when open.
     */
    bool is_open() const;

    /**
     * @brief Send the host state (feature report 0xA0).
     * @param state The state.
     * @return ERROR_SUCCESS or a Win32 error.
     */
    DWORD send_state(const host_state_t &state);

    /**
     * @brief Read the driver's feedback (feature report 0xA1).
     * @return The feedback, or nothing on failure.
     */
    std::optional<feedback_t> read_feedback();

    /**
     * @brief Ask the driver to unplug the pad (feature report 0xA2).
     * @return ERROR_SUCCESS or a Win32 error.
     */
    DWORD send_unplug();

  private:
    HANDLE handle_ = INVALID_HANDLE_VALUE;
  };
}  // namespace gamelink::pad::win
