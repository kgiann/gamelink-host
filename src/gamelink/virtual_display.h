/**
 * @file src/gamelink/virtual_display.h
 * @brief Declarations for the GameLink virtual display: a display created at the client's mode while streaming.
 */
#pragma once

// standard includes
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

// local includes
#include "src/config.h"
#include "src/platform/common.h"

namespace rtsp_stream {
  struct launch_session_t;
}  // namespace rtsp_stream

/**
 * @brief GameLink virtual display, created by the host for the first client and removed after the last one.
 */
namespace gamelink::vdisplay {
  /**
   * @brief Virtual display options read from `gamelink.conf`.
   *
   * A value-initialised `config_t` turns the virtual display off; the host starts from `defaults`.
   */
  struct config_t {
    bool enabled = false;  ///< Create a virtual display at the client's mode and stream it.
  };

  /**
   * @brief The host's defaults for a config without virtual display options.
   *
   * On Windows the virtual display is on; without the driver the host streams the configured or primary display.
   * Other platforms have no virtual display backend, so it is off there.
   */
  inline constexpr config_t defaults {
#ifdef _WIN32
    .enabled = true,
#else
    .enabled = false,
#endif
  };

  /**
   * @brief Active virtual display options, starting from `defaults`.
   */
  extern config_t config;

  /**
   * @brief Consume the virtual display options from parsed configuration entries.
   *
   * @param vars Parsed configuration entries; consumed keys are erased.
   * @param destination Options updated from the entries.
   */
  void apply_config(::config::config_map_t &vars, config_t &destination);

  /**
   * @brief Display mode for the virtual display.
   */
  struct mode_t {
    std::uint32_t width = 0;  ///< Width in pixels.
    std::uint32_t height = 0;  ///< Height in pixels.
    std::uint32_t refresh_millihz = 0;  ///< Refresh rate in millihertz (60 Hz is 60000).

    /**
     * @brief Compare two modes.
     *
     * @param other Mode to compare with.
     * @return `true` if every field is equal.
     */
    bool operator==(const mode_t &other) const = default;
  };

  constexpr std::uint32_t min_width = 640;  ///< Smallest width the driver accepts.
  constexpr std::uint32_t min_height = 480;  ///< Smallest height the driver accepts.
  constexpr std::uint32_t max_width = 7680;  ///< Largest width the driver's EDID allows.
  constexpr std::uint32_t max_height = 4320;  ///< Largest height the driver's EDID allows.
  constexpr std::uint32_t default_refresh_millihz = 60000;  ///< Refresh rate used when the client sends none.
  constexpr mode_t fallback_mode {1920, 1080, default_refresh_millihz};  ///< Mode used when the client sends no size.

  /**
   * @brief Choose the virtual display mode for a client's requested stream mode.
   *
   * A missing size gives the fallback mode. Sizes are clamped to what the driver supports. A frame rate of 1000 or
   * less is taken as hertz, a larger one as millihertz, and a missing one as 60 Hz.
   *
   * @param width Requested width.
   * @param height Requested height.
   * @param fps Requested frame rate.
   * @return The mode to create.
   */
  mode_t select_mode(int width, int height, int fps);

  /**
   * @brief Text form of a mode for logs, such as `3840x2160@120`.
   *
   * @param mode Mode to describe.
   * @return Width, height and refresh rate in hertz (with decimals only when needed).
   */
  std::string to_string(const mode_t &mode);

  /**
   * @brief Driver operations used by the controller. The Windows implementation talks to SudoVDA.
   */
  class backend_t {
  public:
    /**
     * @brief Destroy the backend and stop any helper threads it owns.
     */
    virtual ~backend_t() = default;

    /**
     * @brief Create the GameLink virtual display at a mode and wait until it is available.
     *
     * @param mode Mode to create.
     * @return The display's device ID as used for `output_name`, or empty if it could not be created.
     */
    virtual std::optional<std::string> create(const mode_t &mode) = 0;

    /**
     * @brief Remove the GameLink virtual display. Removing a display that does not exist succeeds.
     *
     * @return `true` if the display is gone.
     */
    virtual bool remove() = 0;
  };

  /**
   * @brief Backend that cannot create displays, used on platforms without a driver.
   */
  class null_backend_t: public backend_t {
  public:
    std::optional<std::string> create(const mode_t &mode) override;
    bool remove() override;
  };

  /**
   * @brief Create the backend for the current platform.
   *
   * @return The SudoVDA backend on Windows, a null backend elsewhere.
   */
  std::unique_ptr<backend_t> make_platform_backend();

  /**
   * @brief Creates and removes the virtual display around streaming sessions.
   *
   * The display is created before the display layout is applied for the first client, and removed after the layout
   * has been reverted, so the reverted layout is the one Windows had before. If the revert does not finish within a
   * deadline, the display is removed anyway, which makes Windows fall back to the physical displays.
   *
   * Crash safety: a state file exists while the display may exist. At startup a left-over display is removed after
   * the startup revert (or by the deadline). The driver also removes the display by itself when the host stops
   * pinging it.
   */
  class controller_t {
  public:
    /**
     * @brief Create a controller.
     *
     * @param backend Driver operations.
     * @param state_file File that exists while a virtual display may exist.
     */
    controller_t(std::unique_ptr<backend_t> backend, std::filesystem::path state_file);

    /**
     * @brief Stop the removal deadline and remove the display if it still exists.
     */
    ~controller_t();

    /**
     * @brief Controllers own a thread and are not copyable.
     */
    controller_t(const controller_t &) = delete;

    /**
     * @brief Controllers own a thread and are not copyable.
     *
     * @return Never returns.
     */
    controller_t &operator=(const controller_t &) = delete;

    /**
     * @brief Check for a display left behind by a previous run.
     *
     * If the state file exists, the display is removed by the next reverted() call or after @p deadline.
     *
     * @param deadline Longest time to wait for the startup revert.
     */
    void startup(std::chrono::milliseconds deadline);

    /**
     * @brief Make sure the virtual display exists at a mode, before the display layout is applied.
     *
     * Keeps an existing display with the same mode, and recreates one with a different mode. Cancels a pending removal.
     *
     * @param options Active options.
     * @param mode Mode the client asked for.
     * @return The display's device ID, or empty when disabled or when creating it failed.
     */
    std::optional<std::string> prepare(const config_t &options, const mode_t &mode);

    /**
     * @brief The display layout revert was scheduled: remove the display after @p deadline unless reverted() comes first.
     *
     * @param deadline Longest time to wait for the revert.
     */
    void revert_requested(std::chrono::milliseconds deadline);

    /**
     * @brief The display layout was reverted: remove the display if a revert was requested since the last prepare().
     *
     * @return `true` if the display was released (even if the driver reported an error).
     */
    bool reverted();

    /**
     * @brief Whether the virtual display exists (or may exist after a crash) and has not been removed yet.
     *
     * @return `true` between creation and removal.
     */
    bool active();

    /**
     * @brief Mode of the current display.
     *
     * @return The mode, or empty if there is no display.
     */
    std::optional<mode_t> mode();

    /**
     * @brief Whether the removal deadline is running.
     *
     * @return `true` between revert_requested() or startup() and the removal.
     */
    bool removal_pending();

  private:
    /**
     * @brief Remove the display and the state file, and restore the configured `output_name`. Needs `mutex_`.
     *
     * @return `true` if the driver removed the display.
     */
    bool remove_locked();

    /**
     * @brief Start the removal deadline thread.
     *
     * @param deadline Time to wait before removing.
     */
    void schedule_removal(std::chrono::milliseconds deadline);

    /**
     * @brief Stop the removal deadline thread and wait for it.
     */
    void cancel_removal();

    std::unique_ptr<backend_t> backend_;  ///< Driver operations.
    std::filesystem::path state_file_;  ///< Exists while a display may exist.

    std::mutex mutex_;  ///< Guards the display state.
    bool active_ = false;  ///< Whether a display may exist.
    bool armed_ = false;  ///< Whether a revert was requested since the last prepare(), so reverted() may remove it.
    std::optional<mode_t> mode_;  ///< Mode of the display created by this run.
    std::string device_id_;  ///< Device ID of the display created by this run.

    std::mutex removal_mutex_;  ///< Guards the removal deadline.
    std::condition_variable removal_cv_;  ///< Wakes the deadline thread when it is cancelled.
    bool removal_pending_ = false;  ///< Whether the deadline thread is waiting.
    std::thread removal_thread_;  ///< Deadline thread.
  };

  /**
   * @brief Extra time after `dd_config_revert_delay` before the display is removed without a finished revert.
   */
  constexpr std::chrono::seconds removal_grace {15};

  /**
   * @brief Create the process-wide controller and look for a display left by a previous run.
   *
   * Call it before the display device layer is initialised, so its startup revert can remove a left-over display.
   *
   * @param state_file File that exists while a virtual display may exist.
   * @return Guard that destroys the controller, removing the display if it still exists.
   */
  [[nodiscard]] std::unique_ptr<platf::deinit_t> init(const std::filesystem::path &state_file);

  /**
   * @brief Create the process-wide controller with a given backend. Used by init() and by tests.
   *
   * @param state_file File that exists while a virtual display may exist.
   * @param backend Driver operations.
   * @return Guard that destroys the controller, removing the display if it still exists.
   */
  [[nodiscard]] std::unique_ptr<platf::deinit_t> init(const std::filesystem::path &state_file, std::unique_ptr<backend_t> backend);

  /**
   * @brief Create the display for a session and point `output_name` at it. Does nothing before init() or when disabled.
   *
   * When the display cannot be created, `output_name` goes back to its configured value so streaming falls back to it.
   * Until the returned guard is destroyed, revert requests leave the display alone: the display device layer reverts
   * the old layout while it applies a new one, and that revert is not the end of the session.
   *
   * @param session Launch session with the client's requested mode.
   * @return Guard to keep while the display layout for this session is applied.
   */
  [[nodiscard]] std::unique_ptr<platf::deinit_t> prepare(const rtsp_stream::launch_session_t &session);

  /**
   * @brief Hook for a scheduled display layout revert: start the removal deadline. Does nothing before init() or while
   *        a guard from prepare() is alive.
   */
  void revert_requested();

  /**
   * @brief Hook for a finished display layout revert: remove the display and restore the configured `output_name`.
   *        Does nothing before init().
   */
  void reverted();
}  // namespace gamelink::vdisplay
