/**
 * @file src/platform/windows/gamelink_vdisplay_driver.cpp
 * @brief Definitions for the SudoVDA control client shared by the GameLink host and `gamelinkvddctl.exe`.
 */
// local includes
#include "gamelink_vdisplay_driver.h"

// standard includes
#include <algorithm>
#include <cstring>
#include <utility>
#include <vector>

// platform includes
#include <setupapi.h>
#include <winioctl.h>

namespace gamelink::vdisplay::sudovda {
  namespace {
    /// SudoVDA control interface class.
    constexpr GUID interface_guid = {0xe5bcc234, 0x1e0c, 0x418a, {0xa0, 0xd4, 0xef, 0x8b, 0x75, 0x01, 0x41, 0x4d}};

    constexpr DWORD ioctl_add = CTL_CODE(FILE_DEVICE_UNKNOWN, 0x800, METHOD_BUFFERED, FILE_ANY_ACCESS);  ///< Add a display.
    constexpr DWORD ioctl_remove = CTL_CODE(FILE_DEVICE_UNKNOWN, 0x801, METHOD_BUFFERED, FILE_ANY_ACCESS);  ///< Remove a display.
    constexpr DWORD ioctl_get_watchdog = CTL_CODE(FILE_DEVICE_UNKNOWN, 0x803, METHOD_BUFFERED, FILE_ANY_ACCESS);  ///< Read the watchdog.
    constexpr DWORD ioctl_ping = CTL_CODE(FILE_DEVICE_UNKNOWN, 0x888, METHOD_BUFFERED, FILE_ANY_ACCESS);  ///< Reset the watchdog.
    constexpr DWORD ioctl_get_version = CTL_CODE(FILE_DEVICE_UNKNOWN, 0x8FF, METHOD_BUFFERED, FILE_ANY_ACCESS);  ///< Read the protocol version.

    /**
     * @brief Input of the add request (`VIRTUAL_DISPLAY_ADD_PARAMS`).
     */
    struct add_params_t {
      UINT width;  ///< Preferred width.
      UINT height;  ///< Preferred height.
      UINT refresh_rate;  ///< Preferred refresh rate, in hertz below 1000 and millihertz otherwise.
      GUID monitor_guid;  ///< Monitor GUID.
      CHAR device_name[14];  ///< EDID monitor name.
      CHAR serial_number[14];  ///< EDID serial string.
    };

    /**
     * @brief Output of the add request (`VIRTUAL_DISPLAY_ADD_OUT`).
     */
    struct add_out_t {
      LUID adapter_luid;  ///< Adapter of the new display.
      UINT target_id;  ///< Target ID on that adapter.
    };

    /**
     * @brief Input of the remove request (`VIRTUAL_DISPLAY_REMOVE_PARAMS`).
     */
    struct remove_params_t {
      GUID monitor_guid;  ///< Monitor GUID.
    };

    /**
     * @brief Output of the watchdog request (`VIRTUAL_DISPLAY_GET_WATCHDOG_OUT`).
     */
    struct watchdog_out_t {
      UINT timeout;  ///< Watchdog timeout in seconds.
      UINT countdown;  ///< Seconds left.
    };

    /**
     * @brief Output of the version request (`VIRTUAL_DISPLAY_GET_PROTOCOL_VERSION_OUT`).
     */
    struct version_out_t {
      std::uint8_t major;  ///< Major version.
      std::uint8_t minor;  ///< Minor version.
      std::uint8_t incremental;  ///< Patch version.
      bool test_build;  ///< Test build flag.
    };

    /**
     * @brief Send one buffered IOCTL.
     *
     * @param handle Control interface handle.
     * @param code IOCTL code.
     * @param in Input buffer or null.
     * @param in_size Input size.
     * @param out Output buffer or null.
     * @param out_size Output size.
     * @return `true` on success; GetLastError() has the error otherwise.
     */
    bool control(HANDLE handle, DWORD code, const void *in, DWORD in_size, void *out, DWORD out_size) {
      DWORD returned = 0;
      return DeviceIoControl(handle, code, const_cast<void *>(in), in_size, out, out_size, &returned, nullptr) != FALSE;
    }

    /**
     * @brief Copy a string into a fixed EDID field, truncated and zero-terminated.
     *
     * @param destination Field to fill.
     * @param value Text to copy.
     */
    template<std::size_t N>
    void copy_field(CHAR (&destination)[N], std::string_view value) {
      const auto count = (std::min) (value.size(), N - 1);
      std::memcpy(destination, value.data(), count);
      destination[count] = '\0';
    }
  }  // namespace

  std::optional<device_t> device_t::open(DWORD *error) {
    auto fail = [error](DWORD code) -> std::optional<device_t> {
      if (error) {
        *error = code;
      }
      return std::nullopt;
    };

    HDEVINFO set = SetupDiGetClassDevsW(&interface_guid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (set == INVALID_HANDLE_VALUE) {
      return fail(GetLastError());
    }

    DWORD last_error = ERROR_NOT_FOUND;
    SP_DEVICE_INTERFACE_DATA data {};
    data.cbSize = sizeof(data);
    for (DWORD index = 0; SetupDiEnumDeviceInterfaces(set, nullptr, &interface_guid, index, &data); ++index) {
      DWORD size = 0;
      SetupDiGetDeviceInterfaceDetailW(set, &data, nullptr, 0, &size, nullptr);
      if (size == 0) {
        continue;
      }
      std::vector<std::byte> buffer(size);
      auto *detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W *>(buffer.data());
      detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
      if (!SetupDiGetDeviceInterfaceDetailW(set, &data, detail, size, nullptr, nullptr)) {
        last_error = GetLastError();
        continue;
      }
      HANDLE handle = CreateFileW(detail->DevicePath, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
      if (handle != INVALID_HANDLE_VALUE) {
        SetupDiDestroyDeviceInfoList(set);
        return device_t {handle};
      }
      last_error = GetLastError();
    }
    SetupDiDestroyDeviceInfoList(set);
    return fail(last_error);
  }

  device_t::device_t(HANDLE handle):
      handle_ {handle} {
  }

  device_t::~device_t() {
    if (handle_ != INVALID_HANDLE_VALUE) {
      CloseHandle(handle_);
    }
  }

  device_t::device_t(device_t &&other) noexcept:
      handle_ {std::exchange(other.handle_, INVALID_HANDLE_VALUE)} {
  }

  device_t &device_t::operator=(device_t &&other) noexcept {
    if (this != &other) {
      if (handle_ != INVALID_HANDLE_VALUE) {
        CloseHandle(handle_);
      }
      handle_ = std::exchange(other.handle_, INVALID_HANDLE_VALUE);
    }
    return *this;
  }

  std::optional<protocol_version_t> device_t::protocol_version() const {
    version_out_t out {};
    if (!control(handle_, ioctl_get_version, nullptr, 0, &out, sizeof(out))) {
      return std::nullopt;
    }
    return protocol_version_t {out.major, out.minor, out.incremental, out.test_build};
  }

  std::optional<std::uint32_t> device_t::watchdog_timeout() const {
    watchdog_out_t out {};
    if (!control(handle_, ioctl_get_watchdog, nullptr, 0, &out, sizeof(out))) {
      return std::nullopt;
    }
    return out.timeout;
  }

  bool device_t::ping() const {
    return control(handle_, ioctl_ping, nullptr, 0, nullptr, 0);
  }

  std::optional<added_display_t> device_t::add(const GUID &guid, std::uint32_t width, std::uint32_t height, std::uint32_t refresh_millihz, std::string_view name, std::string_view serial, DWORD *error) const {
    add_params_t params {};
    params.width = width;
    params.height = height;
    params.refresh_rate = refresh_millihz;
    params.monitor_guid = guid;
    copy_field(params.device_name, name);
    copy_field(params.serial_number, serial);

    add_out_t out {};
    if (!control(handle_, ioctl_add, &params, sizeof(params), &out, sizeof(out))) {
      if (error) {
        *error = GetLastError();
      }
      return std::nullopt;
    }
    return added_display_t {out.adapter_luid, out.target_id};
  }

  bool device_t::remove(const GUID &guid) const {
    remove_params_t params {guid};
    if (control(handle_, ioctl_remove, &params, sizeof(params), nullptr, 0)) {
      return true;
    }
    // STATUS_NOT_FOUND from the driver: the display is already gone.
    const DWORD error = GetLastError();
    return error == ERROR_NOT_FOUND || error == ERROR_FILE_NOT_FOUND;
  }

  std::wstring gdi_name(const added_display_t &display) {
    UINT32 path_count = 0;
    UINT32 mode_count = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &path_count, &mode_count) != ERROR_SUCCESS) {
      return {};
    }
    std::vector<DISPLAYCONFIG_PATH_INFO> paths(path_count);
    std::vector<DISPLAYCONFIG_MODE_INFO> modes(mode_count);
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &path_count, paths.data(), &mode_count, modes.data(), nullptr) != ERROR_SUCCESS) {
      return {};
    }
    paths.resize(path_count);

    for (const auto &path : paths) {
      if (path.targetInfo.adapterId.LowPart != display.adapter_luid.LowPart || path.targetInfo.adapterId.HighPart != display.adapter_luid.HighPart || path.targetInfo.id != display.target_id) {
        continue;
      }
      DISPLAYCONFIG_SOURCE_DEVICE_NAME source {};
      source.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
      source.header.size = sizeof(source);
      source.header.adapterId = path.sourceInfo.adapterId;
      source.header.id = path.sourceInfo.id;
      if (DisplayConfigGetDeviceInfo(&source.header) == ERROR_SUCCESS) {
        return source.viewGdiDeviceName;
      }
    }
    return {};
  }
}  // namespace gamelink::vdisplay::sudovda
