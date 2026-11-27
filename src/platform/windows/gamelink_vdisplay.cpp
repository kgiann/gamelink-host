/**
 * @file src/platform/windows/gamelink_vdisplay.cpp
 * @brief Definitions for the Windows GameLink virtual display backend, which drives the SudoVDA driver.
 */
// local includes
#include "gamelink_vdisplay.h"

// standard includes
#include <algorithm>
#include <condition_variable>
#include <mutex>
#include <thread>

// local includes
#include "gamelink_vdisplay_driver.h"
#include "src/display_device.h"
#include "src/gamelink/virtual_display.h"
#include "src/logging.h"
#include "src/platform/windows/utf_utils.h"

using namespace std::literals;

namespace gamelink::vdisplay::windows {
  bool protocol_compatible(std::uint8_t major, std::uint8_t minor) {
    return major == 0 && minor >= 2;
  }

  std::optional<std::chrono::milliseconds> ping_interval(std::uint32_t watchdog_seconds) {
    if (watchdog_seconds == 0) {
      return std::nullopt;
    }
    return (std::max) (std::chrono::milliseconds {watchdog_seconds * 1000 / 3}, 100ms);
  }

  std::optional<std::string> find_device_id(const display_device::EnumeratedDeviceList &devices) {
    for (const auto &device : devices) {
      if (device.m_friendly_name == monitor_name && !device.m_device_id.empty()) {
        return device.m_device_id;
      }
    }
    return std::nullopt;
  }

  namespace {
    /**
     * @brief How long to wait for a new display to show up in the display layer.
     */
    constexpr auto arrival_timeout = 10s;

    /**
     * @brief Backend that adds and removes the GameLink display through SudoVDA and keeps its watchdog fed.
     */
    class sudovda_backend_t: public backend_t {
    public:
      ~sudovda_backend_t() override {
        stop_pinging();
      }

      std::optional<std::string> create(const mode_t &mode) override {
        if (!open_device()) {
          return std::nullopt;
        }

        // Adding an existing GUID would return the old display at its old mode, so drop any left-over one first.
        device_->remove(sudovda::gamelink_monitor_guid);

        DWORD win32_error = 0;
        auto added = device_->add(sudovda::gamelink_monitor_guid, mode.width, mode.height, mode.refresh_millihz, monitor_name, "GL0001"sv, &win32_error);
        if (!added) {
          BOOST_LOG(error) << "GameLink: SudoVDA could not add the virtual display (error "sv << win32_error << ')';
          return std::nullopt;
        }
        start_pinging();

        const auto deadline = std::chrono::steady_clock::now() + arrival_timeout;
        while (std::chrono::steady_clock::now() < deadline) {
          if (auto device_id = find_device_id(display_device::enumerate_devices())) {
            const auto name = sudovda::gdi_name(*added);
            BOOST_LOG(info) << "GameLink: virtual display arrived as "sv << (name.empty() ? "an inactive display"s : utf_utils::to_utf8(name));
            return device_id;
          }
          std::this_thread::sleep_for(100ms);
        }

        BOOST_LOG(error) << "GameLink: the virtual display did not show up within "sv << arrival_timeout.count() << " s"sv;
        remove();
        return std::nullopt;
      }

      bool remove() override {
        stop_pinging();
        if (!device_) {
          // Startup after a crash: the display may still exist from the previous run.
          DWORD win32_error = 0;
          auto device = sudovda::device_t::open(&win32_error);
          if (!device) {
            // No driver means no display to remove.
            return true;
          }
          return device->remove(sudovda::gamelink_monitor_guid);
        }
        const bool removed = device_->remove(sudovda::gamelink_monitor_guid);
        device_.reset();
        return removed;
      }

    private:
      /**
       * @brief Open the driver and check its protocol version, unless it is open already.
       *
       * @return `true` if the driver can be used.
       */
      bool open_device() {
        if (device_) {
          return true;
        }
        DWORD win32_error = 0;
        auto device = sudovda::device_t::open(&win32_error);
        if (!device) {
          BOOST_LOG(error) << "GameLink: the SudoVDA virtual display driver is not available (error "sv << win32_error << "); run gamelink\\vdd\\install-vdd.ps1"sv;
          return false;
        }
        const auto version = device->protocol_version();
        if (!version || !protocol_compatible(version->major, version->minor)) {
          BOOST_LOG(error) << "GameLink: unsupported SudoVDA protocol version "sv << (version ? std::to_string(version->major) + '.' + std::to_string(version->minor) : "unknown"s);
          return false;
        }
        device_ = std::move(device);
        return true;
      }

      /**
       * @brief Start the thread that pings the driver often enough for its watchdog.
       */
      void start_pinging() {
        stop_pinging();
        const auto timeout = device_->watchdog_timeout();
        const auto interval = timeout ? ping_interval(*timeout) : std::nullopt;
        if (!interval) {
          BOOST_LOG(warning) << "GameLink: SudoVDA's watchdog is off; a crashed host leaves the display until the next start"sv;
          return;
        }
        BOOST_LOG(debug) << "GameLink: pinging SudoVDA every "sv << interval->count() << " ms (watchdog "sv << *timeout << " s)"sv;

        std::lock_guard lock {ping_mutex_};
        pinging_ = true;
        ping_thread_ = std::thread {[this, interval = *interval]() {
          int failures = 0;
          std::unique_lock lock {ping_mutex_};
          while (!ping_cv_.wait_for(lock, interval, [this]() {
            return !pinging_;
          })) {
            if (device_->ping()) {
              failures = 0;
            } else if (++failures == 3) {
              BOOST_LOG(error) << "GameLink: SudoVDA stopped answering pings; the virtual display may be gone"sv;
            }
          }
        }};
      }

      /**
       * @brief Stop the ping thread and wait for it.
       */
      void stop_pinging() {
        {
          std::lock_guard lock {ping_mutex_};
          pinging_ = false;
        }
        ping_cv_.notify_all();
        if (ping_thread_.joinable()) {
          ping_thread_.join();
        }
      }

      std::optional<sudovda::device_t> device_;  ///< Open driver while a display exists.
      std::mutex ping_mutex_;  ///< Guards pinging_.
      std::condition_variable ping_cv_;  ///< Wakes the ping thread to stop.
      bool pinging_ = false;  ///< Whether the ping thread should keep running.
      std::thread ping_thread_;  ///< Ping thread.
    };
  }  // namespace
}  // namespace gamelink::vdisplay::windows

namespace gamelink::vdisplay {
  std::unique_ptr<backend_t> make_platform_backend() {
    return std::make_unique<windows::sudovda_backend_t>();
  }
}  // namespace gamelink::vdisplay
