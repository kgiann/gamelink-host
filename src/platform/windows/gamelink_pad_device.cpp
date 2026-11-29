/**
 * @file src/platform/windows/gamelink_pad_device.cpp
 * @brief Device nodes and HID handles for GameLink pads, shared by the host and `gamelinkpadctl`.
 */
// local includes
#include "gamelink_pad_device.h"

// standard includes
#include <cwchar>
#include <cwctype>
#include <vector>

// platform includes
#include <cfgmgr32.h>
#include <newdev.h>
#include <setupapi.h>

extern "C" {
#include <hidsdi.h>
}

namespace gamelink::pad::win {
  namespace {
    /// HIDClass device setup class.
    constexpr GUID hid_class_guid = {0x745a17a0, 0x74d3, 0x11d0, {0xb6, 0xfe, 0x00, 0xa0, 0xc9, 0x0f, 0x57, 0xda}};
    constexpr wchar_t node_prefix[] = L"ROOT\\GAMELINKPAD\\";  ///< Instance ID prefix of every pad node.

    /**
     * @brief Owns an HDEVINFO set.
     */
    struct device_info_set_t {
      HDEVINFO set;  ///< The set.

      /**
       * @brief Take ownership of a set.
       * @param value The set, possibly INVALID_HANDLE_VALUE.
       */
      explicit device_info_set_t(HDEVINFO value):
          set {value} {
      }

      ~device_info_set_t() {
        if (set != INVALID_HANDLE_VALUE) {
          SetupDiDestroyDeviceInfoList(set);
        }
      }

      device_info_set_t(const device_info_set_t &) = delete;
      device_info_set_t &operator=(const device_info_set_t &) = delete;
    };

    /**
     * @brief Install the best driver from the driver store on a device.
     * @details MinGW's import library lacks some newdev exports, so it is resolved at run time.
     * @param set The device information set.
     * @param data The device.
     * @return ERROR_SUCCESS or a Win32 error.
     */
    DWORD install_best_driver(HDEVINFO set, SP_DEVINFO_DATA &data) {
      HMODULE newdev = LoadLibraryExW(L"newdev.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
      if (newdev == nullptr) {
        return GetLastError();
      }
      using di_install_device_t = BOOL(WINAPI *)(HWND, HDEVINFO, PSP_DEVINFO_DATA, PSP_DRVINFO_DATA_W, DWORD, PBOOL);
      auto install = reinterpret_cast<di_install_device_t>(reinterpret_cast<void *>(GetProcAddress(newdev, "DiInstallDevice")));
      DWORD result = ERROR_PROC_NOT_FOUND;
      if (install != nullptr) {
        BOOL reboot = FALSE;
        result = install(nullptr, set, &data, nullptr, 0, &reboot) ? ERROR_SUCCESS : GetLastError();
      }
      FreeLibrary(newdev);
      return result;
    }

    /**
     * @brief Locate a slot's node.
     * @param slot The slot.
     * @param node Receives the node.
     * @return The Configuration Manager result.
     */
    CONFIGRET locate(unsigned slot, DEVINST &node) {
      auto id = instance_id(slot);
      return CM_Locate_DevNodeW(&node, id.data(), CM_LOCATE_DEVNODE_NORMAL);
    }

    /**
     * @brief Case-insensitive comparison of two instance IDs.
     * @param a First ID.
     * @param b Second ID.
     * @return `true` when equal ignoring case.
     */
    bool same_id(const std::wstring &a, const std::wstring &b) {
      if (a.size() != b.size()) {
        return false;
      }
      for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::towupper(a[i]) != std::towupper(b[i])) {
          return false;
        }
      }
      return true;
    }

    /**
     * @brief Read a slot's node hardware IDs.
     * @param slot The slot.
     * @return The IDs as a REG_MULTI_SZ value, or nothing if the node or the property cannot be read.
     */
    std::optional<std::wstring> node_hardware_ids(unsigned slot) {
      device_info_set_t set {SetupDiCreateDeviceInfoList(nullptr, nullptr)};
      if (set.set == INVALID_HANDLE_VALUE) {
        return std::nullopt;
      }
      SP_DEVINFO_DATA data {};
      data.cbSize = sizeof(data);
      if (!SetupDiOpenDeviceInfoW(set.set, instance_id(slot).c_str(), nullptr, 0, &data)) {
        return std::nullopt;
      }
      std::vector<wchar_t> buffer(512, L'\0');
      DWORD type = 0;
      if (!SetupDiGetDeviceRegistryPropertyW(set.set, &data, SPDRP_HARDWAREID, &type, reinterpret_cast<BYTE *>(buffer.data()), static_cast<DWORD>((buffer.size() - 2) * sizeof(wchar_t)), nullptr) || type != REG_MULTI_SZ) {
        return std::nullopt;
      }
      std::size_t end = 0;
      while (end + 1 < buffer.size() && (buffer[end] != L'\0' || buffer[end + 1] != L'\0')) {
        ++end;
      }
      return std::wstring(buffer.data(), end + 2);
    }
  }  // namespace

  std::wstring instance_id(unsigned slot) {
    wchar_t suffix[8];
    std::swprintf(suffix, sizeof(suffix) / sizeof(suffix[0]), L"%04u", slot);
    return std::wstring {node_prefix} + suffix;
  }

  std::wstring multi_sz(const std::wstring &value) {
    std::wstring result = value;
    result.push_back(L'\0');
    result.push_back(L'\0');
    return result;
  }

  std::wstring hardware_ids(unsigned slot) {
    if (kind_of_node(slot) != kind_e::xbox) {
      return multi_sz(hardware_id);
    }
    std::wstring ids {xbox_hardware_id};
    ids.push_back(L'\0');
    return ids + multi_sz(hardware_id);
  }

  std::optional<unsigned> slot_from_instance_id(const std::wstring &id) {
    const std::wstring prefix {node_prefix};
    if (id.size() != prefix.size() + 4 || !same_id(id.substr(0, prefix.size()), prefix)) {
      return std::nullopt;
    }
    unsigned slot = 0;
    for (std::size_t i = prefix.size(); i < id.size(); ++i) {
      if (id[i] < L'0' || id[i] > L'9') {
        return std::nullopt;
      }
      slot = slot * 10 + static_cast<unsigned>(id[i] - L'0');
    }
    if (slot >= max_slots) {
      return std::nullopt;
    }
    return slot;
  }

  node_state_e query_node(unsigned slot) {
    DEVINST node;
    if (locate(slot, node) != CR_SUCCESS) {
      return node_state_e::missing;
    }
    ULONG status = 0;
    ULONG problem = 0;
    if (CM_Get_DevNode_Status(&status, &problem, node, 0) != CR_SUCCESS) {
      return node_state_e::failed;
    }
    if (status & DN_HAS_PROBLEM) {
      return problem == CM_PROB_DISABLED ? node_state_e::disabled : node_state_e::failed;
    }
    return node_state_e::enabled;
  }

  DWORD create_node(unsigned slot) {
    const auto hardware = hardware_ids(slot);
    if (query_node(slot) != node_state_e::missing) {
      if (node_hardware_ids(slot) == hardware) {
        return ERROR_SUCCESS;
      }
      // Hardware IDs only reach a node's HID collection when the node is enumerated, so start over.
      if (const DWORD result = remove_node(slot); result != ERROR_SUCCESS) {
        return result;
      }
    }
    device_info_set_t set {SetupDiCreateDeviceInfoList(&hid_class_guid, nullptr)};
    if (set.set == INVALID_HANDLE_VALUE) {
      return GetLastError();
    }
    SP_DEVINFO_DATA data {};
    data.cbSize = sizeof(data);
    const auto id = instance_id(slot);
    if (!SetupDiCreateDeviceInfoW(set.set, id.c_str(), &hid_class_guid, L"GameLink virtual pad", nullptr, 0, &data)) {
      return GetLastError();
    }
    const auto compatible = multi_sz(compatible_id);
    if (!SetupDiSetDeviceRegistryPropertyW(set.set, &data, SPDRP_HARDWAREID, reinterpret_cast<const BYTE *>(hardware.c_str()), static_cast<DWORD>(hardware.size() * sizeof(wchar_t))) || !SetupDiSetDeviceRegistryPropertyW(set.set, &data, SPDRP_COMPATIBLEIDS, reinterpret_cast<const BYTE *>(compatible.c_str()), static_cast<DWORD>(compatible.size() * sizeof(wchar_t)))) {
      return GetLastError();
    }
    if (!SetupDiCallClassInstaller(DIF_REGISTERDEVICE, set.set, &data)) {
      return GetLastError();
    }
    const DWORD result = install_best_driver(set.set, data);
    if (result != ERROR_SUCCESS) {
      SetupDiCallClassInstaller(DIF_REMOVE, set.set, &data);
    }
    return result;
  }

  DWORD remove_node(unsigned slot) {
    device_info_set_t set {SetupDiCreateDeviceInfoList(nullptr, nullptr)};
    if (set.set == INVALID_HANDLE_VALUE) {
      return GetLastError();
    }
    SP_DEVINFO_DATA data {};
    data.cbSize = sizeof(data);
    const auto id = instance_id(slot);
    if (!SetupDiOpenDeviceInfoW(set.set, id.c_str(), nullptr, 0, &data)) {
      const DWORD error = GetLastError();
      return error == ERROR_NO_SUCH_DEVINST ? ERROR_SUCCESS : error;
    }
    return SetupDiCallClassInstaller(DIF_REMOVE, set.set, &data) ? ERROR_SUCCESS : GetLastError();
  }

  DWORD set_node_enabled(unsigned slot, bool enabled) {
    DEVINST node;
    CONFIGRET result = locate(slot, node);
    if (result == CR_SUCCESS && !enabled) {
      result = CM_Disable_DevNode(node, CM_DISABLE_UI_NOT_OK | CM_DISABLE_PERSIST);
    } else if (result == CR_SUCCESS) {
      // An unplugged pad's node is up but failed (code 43), and neither enabling it nor CM_Setup_DevNode brings the
      // pad back. Turning it off and on does: with its pad gone, nothing holds it open to veto the disable.
      if (query_node(slot) == node_state_e::failed && CM_Disable_DevNode(node, CM_DISABLE_UI_NOT_OK) != CR_SUCCESS) {
        result = CM_Setup_DevNode(node, CM_SETUP_DEVNODE_READY);
      } else {
        result = CM_Enable_DevNode(node, 0);
      }
    }
    return result == CR_SUCCESS ? ERROR_SUCCESS : CM_MapCrToWin32Err(result, ERROR_GEN_FAILURE);
  }

  DWORD set_node_address(unsigned slot, const std::optional<address_t> &address) {
    DEVINST node;
    if (const CONFIGRET result = locate(slot, node); result != CR_SUCCESS) {
      return CM_MapCrToWin32Err(result, ERROR_NOT_FOUND);
    }
    HKEY key = nullptr;
    if (const CONFIGRET result = CM_Open_DevNode_Key(node, KEY_SET_VALUE, 0, RegDisposition_OpenAlways, &key, CM_REGISTRY_HARDWARE); result != CR_SUCCESS) {
      return CM_MapCrToWin32Err(result, ERROR_GEN_FAILURE);
    }
    LSTATUS status;
    if (address) {
      status = RegSetValueExW(key, address_value, 0, REG_BINARY, address->data(), static_cast<DWORD>(address->size()));
    } else {
      status = RegDeleteValueW(key, address_value);
      if (status == ERROR_FILE_NOT_FOUND) {
        status = ERROR_SUCCESS;
      }
    }
    RegCloseKey(key);
    return static_cast<DWORD>(status);
  }

  DWORD set_node_friendly_name(unsigned slot, const std::wstring &name) {
    device_info_set_t set {SetupDiCreateDeviceInfoList(nullptr, nullptr)};
    if (set.set == INVALID_HANDLE_VALUE) {
      return GetLastError();
    }
    SP_DEVINFO_DATA data {};
    data.cbSize = sizeof(data);
    if (!SetupDiOpenDeviceInfoW(set.set, instance_id(slot).c_str(), nullptr, 0, &data)) {
      return GetLastError();
    }
    const auto *bytes = name.empty() ? nullptr : reinterpret_cast<const BYTE *>(name.c_str());
    const auto size = name.empty() ? 0 : static_cast<DWORD>((name.size() + 1) * sizeof(wchar_t));
    if (!SetupDiSetDeviceRegistryPropertyW(set.set, &data, SPDRP_FRIENDLYNAME, bytes, size)) {
      const DWORD error = GetLastError();
      // Removing a name that is not there.
      return name.empty() && error == ERROR_INVALID_DATA ? ERROR_SUCCESS : error;
    }
    return ERROR_SUCCESS;
  }

  std::optional<std::wstring> hid_path(unsigned slot) {
    GUID hid_guid;
    HidD_GetHidGuid(&hid_guid);
    device_info_set_t set {SetupDiGetClassDevsW(&hid_guid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE)};
    if (set.set == INVALID_HANDLE_VALUE) {
      return std::nullopt;
    }
    const auto wanted = instance_id(slot);
    SP_DEVICE_INTERFACE_DATA interface_data {};
    interface_data.cbSize = sizeof(interface_data);
    for (DWORD index = 0; SetupDiEnumDeviceInterfaces(set.set, nullptr, &hid_guid, index, &interface_data); ++index) {
      DWORD required = 0;
      SetupDiGetDeviceInterfaceDetailW(set.set, &interface_data, nullptr, 0, &required, nullptr);
      if (required == 0) {
        continue;
      }
      std::vector<std::uint8_t> buffer(required);
      auto *detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W *>(buffer.data());
      detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
      SP_DEVINFO_DATA data {};
      data.cbSize = sizeof(data);
      if (!SetupDiGetDeviceInterfaceDetailW(set.set, &interface_data, detail, required, nullptr, &data)) {
        continue;
      }
      // The HID collection's parent is the pad's root node.
      DEVINST parent;
      if (CM_Get_Parent(&parent, data.DevInst, 0) != CR_SUCCESS) {
        continue;
      }
      wchar_t parent_id[MAX_DEVICE_ID_LEN] {};
      if (CM_Get_Device_IDW(parent, parent_id, MAX_DEVICE_ID_LEN, 0) != CR_SUCCESS) {
        continue;
      }
      if (same_id(parent_id, wanted)) {
        return std::wstring {detail->DevicePath};
      }
    }
    return std::nullopt;
  }

  DWORD unplug_node(unsigned slot) {
    const auto path = hid_path(slot);
    if (!path) {
      return ERROR_NOT_FOUND;
    }
    hid_handle_t handle;
    const DWORD result = handle.open(*path);
    return result == ERROR_SUCCESS ? handle.send_unplug() : result;
  }

  hid_handle_t::~hid_handle_t() {
    close();
  }

  hid_handle_t::hid_handle_t(hid_handle_t &&other) noexcept:
      handle_ {other.handle_} {
    other.handle_ = INVALID_HANDLE_VALUE;
  }

  hid_handle_t &hid_handle_t::operator=(hid_handle_t &&other) noexcept {
    if (this != &other) {
      close();
      handle_ = other.handle_;
      other.handle_ = INVALID_HANDLE_VALUE;
    }
    return *this;
  }

  DWORD hid_handle_t::open(const std::wstring &path) {
    close();
    handle_ = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    return handle_ == INVALID_HANDLE_VALUE ? GetLastError() : ERROR_SUCCESS;
  }

  void hid_handle_t::close() {
    if (handle_ != INVALID_HANDLE_VALUE) {
      CloseHandle(handle_);
      handle_ = INVALID_HANDLE_VALUE;
    }
  }

  bool hid_handle_t::is_open() const {
    return handle_ != INVALID_HANDLE_VALUE;
  }

  DWORD hid_handle_t::send_state(const host_state_t &state) {
    if (!is_open()) {
      return ERROR_INVALID_HANDLE;
    }
    auto report = encode_host_state(state);
    return HidD_SetFeature(handle_, report.data(), static_cast<ULONG>(report.size())) ? ERROR_SUCCESS : GetLastError();
  }

  std::optional<feedback_t> hid_handle_t::read_feedback() {
    if (!is_open()) {
      return std::nullopt;
    }
    std::uint8_t report[feature_report_size] {};
    report[0] = feature_feedback;
    if (!HidD_GetFeature(handle_, report, sizeof(report))) {
      return std::nullopt;
    }
    return decode_feedback(report, sizeof(report));
  }

  DWORD hid_handle_t::send_unplug() {
    if (!is_open()) {
      return ERROR_INVALID_HANDLE;
    }
    auto report = encode_unplug();
    return HidD_SetFeature(handle_, report.data(), static_cast<ULONG>(report.size())) ? ERROR_SUCCESS : GetLastError();
  }
}  // namespace gamelink::pad::win
