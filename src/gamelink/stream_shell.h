/**
 * @file src/gamelink/stream_shell.h
 * @brief Declarations for the GameLink stream shell: cursor, taskbar, Steam focus and sleep handling around streams.
 */
#pragma once

// standard includes
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>

// local includes
#include "src/config.h"
#include "src/platform/common.h"

/**
 * @brief GameLink additions that are not part of upstream Sunshine.
 */
namespace gamelink::shell {
  /**
   * @brief Version of the GameLink host protocol advertised in `/serverinfo`.
   */
  constexpr int protocol_version = 1;

  /**
   * @brief Stream shell options read from `gamelink.conf`.
   *
   * A value-initialised `config_t` turns every feature off; the host starts from `defaults`.
   */
  struct config_t {
    bool hide_cursor = false;  ///< Stop drawing the cursor into the stream while streaming.
    bool hide_taskbar = false;  ///< Hide the Windows taskbars while streaming.
    bool focus_steam = false;  ///< Close shell overlays and bring Steam Big Picture to the foreground when streaming starts.
    bool sleep_on_disconnect = false;  ///< Put the host to sleep after the last client disconnects.
    std::chrono::seconds sleep_delay {30};  ///< Grace period before sleeping, cancelled if a client reconnects.
    bool keep_focus = false;  ///< Bring the game or Big Picture back when the desktop ends up in front while streaming.
  };

  /**
   * @brief The host's defaults for a config without stream shell options: every feature on, 30 s sleep delay.
   */
  inline constexpr config_t defaults {
    .hide_cursor = true,
    .hide_taskbar = true,
    .focus_steam = true,
    .sleep_on_disconnect = true,
    .sleep_delay = std::chrono::seconds {30},
    .keep_focus = true,
  };

  /**
   * @brief Active stream shell options, starting from `defaults`.
   */
  extern config_t config;

  /**
   * @brief Consume one conf-only boolean option, parsed the same way Sunshine does.
   *
   * GameLink options are read this way rather than with `bool_f` so they stay out of the web UI.
   *
   * @param vars Parsed configuration entries; the key is erased.
   * @param name Key to read.
   * @param destination Updated when the key is present.
   */
  void take_bool(::config::config_map_t &vars, std::string_view name, bool &destination);

  /**
   * @brief Consume the GameLink stream shell options from parsed configuration entries.
   *
   * Recognised keys are erased from @p vars and stored in @p destination. Missing keys keep their current value.
   *
   * @param vars Parsed configuration entries; consumed keys are erased.
   * @param destination Options updated from the entries.
   */
  void apply_config(::config::config_map_t &vars, config_t &destination);

  /**
   * @brief Comma-separated list of the stream shell features that are enabled and supported on this platform.
   *
   * Used for the `GameLinkFeatures` element of `/serverinfo`.
   *
   * @param options Options to describe.
   * @param platform_supported Whether the platform implements the taskbar, Steam focus and sleep features.
   * @return Feature names such as `cursor,taskbar,steam_focus,keep_focus,sleep`, or an empty string.
   */
  std::string features(const config_t &options, bool platform_supported);

  /**
   * @brief Comma-separated list of the stream shell features enabled in the active configuration on this platform.
   *
   * Followed by `virtual_display` when the GameLink virtual display is enabled and `actions` when the host actions
   * API is.
   *
   * @return Feature names for `/serverinfo`.
   */
  std::string features();

  /**
   * @brief Desktop operations used by the stream shell. The Windows implementation talks to Explorer and Steam.
   */
  class backend_t {
  public:
    /**
     * @brief Destroy the backend and stop any helper threads it owns.
     */
    virtual ~backend_t() = default;

    /**
     * @brief Hide the taskbars and keep them hidden until show_taskbar() is called.
     *
     * @return `true` if the taskbar keeper started.
     */
    virtual bool hide_taskbar() = 0;

    /**
     * @brief Stop keeping the taskbars hidden and show them again.
     */
    virtual void show_taskbar() = 0;

    /**
     * @brief Replace the system cursors with blank ones, for games whose cursor ends up in the captured frame.
     *
     * @return `true` if the cursors were replaced.
     */
    virtual bool hide_system_cursor() = 0;

    /**
     * @brief Put the system cursors back.
     *
     * @param after_crash `true` at startup after a crash, when the saved cursors are gone and the cursor scheme has to
     *                    be reloaded instead.
     */
    virtual void show_system_cursor(bool after_crash) = 0;

    /**
     * @brief Start closing any open Start menu, Search or flyout and bringing Steam Big Picture to the foreground on
     *        the streamed display.
     *
     * @param restart_big_picture Restart Big Picture so it opens on the streamed display, playing Steam's startup
     *                            movie. `false` for a direct launch, where the game follows at once: then Big Picture
     *                            is only resized to the streamed display and not brought to the front.
     */
    virtual void focus_steam(bool restart_big_picture) = 0;

    /**
     * @brief Stop any focus attempt that is still running.
     */
    virtual void stop_focus() = 0;

    /**
     * @brief Start watching the foreground window while streaming and bring the game or Big Picture back when the
     *        desktop has been in front for a while.
     */
    virtual void start_focus_watchdog() = 0;

    /**
     * @brief Stop the focus watchdog.
     */
    virtual void stop_focus_watchdog() = 0;

    /**
     * @brief Put the host to sleep.
     *
     * @return `true` if the sleep request was accepted.
     */
    virtual bool sleep() = 0;
  };

  /**
   * @brief Backend that does nothing, used on platforms without a stream shell implementation.
   */
  class null_backend_t: public backend_t {
  public:
    bool hide_taskbar() override;
    void show_taskbar() override;
    bool hide_system_cursor() override;
    void show_system_cursor(bool after_crash) override;
    void focus_steam(bool restart_big_picture) override;
    void stop_focus() override;
    void start_focus_watchdog() override;
    void stop_focus_watchdog() override;
    bool sleep() override;
  };

  /**
   * @brief Create the backend for the current platform.
   *
   * @return The Windows backend on Windows, a null backend elsewhere.
   */
  std::unique_ptr<backend_t> make_platform_backend();

  /**
   * @brief Whether the current platform implements the taskbar, Steam focus and sleep features.
   *
   * @return `true` on Windows.
   */
  bool platform_supported();

  /**
   * @brief How long a client's direct launch request stays valid while its stream starts.
   */
  inline constexpr std::chrono::seconds direct_launch_max_age {60};

  /**
   * @brief Applies and reverts the stream shell around streaming sessions.
   *
   * Taskbar and system cursor hiding are crash-safe: a state file lists what is hidden, and startup() restores what it
   * lists. The taskbar is also restored at startup whenever taskbar hiding is enabled.
   */
  class controller_t {
  public:
    /**
     * @brief Create a controller.
     *
     * @param backend Desktop operations to use.
     * @param state_file File that records whether the taskbar and system cursors are hidden.
     */
    controller_t(std::unique_ptr<backend_t> backend, std::filesystem::path state_file);

    /**
     * @brief Cancel a pending sleep and revert anything still applied.
     */
    ~controller_t();

    /**
     * @brief Controllers own threads and are not copyable.
     */
    controller_t(const controller_t &) = delete;

    /**
     * @brief Controllers own threads and are not copyable.
     *
     * @return Never returns.
     */
    controller_t &operator=(const controller_t &) = delete;

    /**
     * @brief Restore state left behind by a previous run.
     *
     * @param options Active options.
     */
    void startup(const config_t &options);

    /**
     * @brief Apply the shell when the first client connects.
     *
     * Cancels a pending sleep, hides the cursor and taskbar and focuses Steam as configured.
     *
     * @param options Active options.
     */
    void stream_started(const config_t &options);

    /**
     * @brief Cancel a pending sleep because a client asked to launch or resume, before its stream starts.
     *
     * @param direct_launch Whether the client said it will launch a game as soon as the stream starts
     *                      (`gamelinkDirectLaunch=1`); the stream that follows then does not restart Big Picture.
     */
    void client_connecting(bool direct_launch = false);

    /**
     * @brief Whether the next stream start skips the Big Picture restart because a client asked for a direct launch.
     *
     * @return `true` while a direct launch request is pending and not older than direct_launch_max_age.
     */
    bool direct_launch_pending();

    /**
     * @brief Stop the Steam focus started with the stream, because a client asked to launch a game or to show a game's
     *        page.
     *
     * Otherwise the Steam focus would keep pulling Big Picture over the game while the game starts, or restart Big
     * Picture after the page opened.
     */
    void game_launching();

    /**
     * @brief Revert the shell when the last client disconnects and schedule sleep if configured.
     *
     * @param options Active options.
     */
    void stream_stopped(const config_t &options);

    /**
     * @brief Whether a sleep is scheduled and has not fired or been cancelled yet.
     *
     * @return `true` while the grace period is running.
     */
    bool sleep_pending();

    /**
     * @brief Put the host to sleep after @p delay, as a client asked; a reconnect or cancel_pending_sleep() cancels it.
     *
     * Replaces a sleep that is already pending.
     *
     * @param delay Time to wait before sleeping.
     */
    void request_sleep(std::chrono::milliseconds delay);

    /**
     * @brief Cancel a pending sleep, whether it was scheduled by a disconnect or requested.
     *
     * @return `true` if a sleep was pending.
     */
    bool cancel_pending_sleep();

    /**
     * @brief Time left before a pending sleep fires.
     *
     * @return Whole seconds left, rounded up, or nothing when no sleep is pending.
     */
    std::optional<std::chrono::seconds> sleep_remaining();

    /**
     * @brief Whether the taskbar is currently hidden by this controller.
     *
     * @return `true` between a successful hide and the next restore.
     */
    bool taskbar_hidden();

    /**
     * @brief Whether the system cursors are currently blanked by this controller.
     *
     * @return `true` between a successful hide and the next restore.
     */
    bool system_cursor_hidden();

    /**
     * @brief Show or hide the cursor for mouse mode while the stream shell hides it.
     *
     * Shown: the system cursors are put back and the cursor is drawn into the stream. Hidden: the cursor is blanked
     * and left out of the stream again, as at stream start. Does nothing while the shell is not hiding the cursor
     * (`gamelink_hide_cursor` off or no stream). The next stream_stopped() restores everything as usual.
     *
     * @param visible Whether mouse mode wants the cursor visible.
     */
    void set_pointer_visible(bool visible);

    /**
     * @brief Whether mouse mode currently has the cursor shown.
     *
     * @return `true` between set_pointer_visible(true) and the next hide or stream end.
     */
    bool pointer_shown();

    /**
     * @brief Whether the focus watchdog was started by this controller.
     *
     * @return `true` while streaming with focus keeping on.
     */
    bool focus_watchdog_running();

  private:
    /**
     * @brief Show the taskbar and update the state file.
     */
    void restore_taskbar();

    /**
     * @brief Restore cursor drawing and the system cursors, and update the state file.
     */
    void restore_cursor();

    /**
     * @brief Write what is hidden to the state file, or remove it when nothing is.
     */
    void write_state();

    /**
     * @brief Stop the focus watchdog if this controller started it.
     */
    void stop_watchdog();

    /**
     * @brief Start the sleep grace timer.
     *
     * @param delay Time to wait before sleeping.
     */
    void schedule_sleep(std::chrono::milliseconds delay);

    /**
     * @brief Cancel the sleep grace timer and wait for its thread.
     *
     * @return `true` if a sleep was pending.
     */
    bool cancel_sleep();

    std::unique_ptr<backend_t> backend_;  ///< Desktop operations.
    std::filesystem::path state_file_;  ///< Taskbar state file.

    std::mutex state_mutex_;  ///< Guards the cursor and taskbar state.
    bool cursor_hidden_ = false;  ///< Whether the cursor was turned off by this controller.
    bool saved_cursor_ = true;  ///< Cursor setting to restore.
    bool taskbar_hidden_ = false;  ///< Whether the taskbar is hidden by this controller.
    bool system_cursor_hidden_ = false;  ///< Whether the system cursors are blanked by this controller.
    bool pointer_shown_ = false;  ///< Whether mouse mode shows the cursor while it would otherwise be hidden.
    bool watchdog_running_ = false;  ///< Whether the focus watchdog is running.
    std::optional<std::chrono::steady_clock::time_point> direct_launch_;  ///< When a client asked for a direct launch.

    std::mutex sleep_mutex_;  ///< Guards the sleep timer.
    std::condition_variable sleep_cv_;  ///< Wakes the sleep timer when it is cancelled.
    bool sleep_pending_ = false;  ///< Whether the sleep timer is running.
    std::chrono::steady_clock::time_point sleep_deadline_;  ///< When the pending sleep fires.
    std::thread sleep_thread_;  ///< Sleep timer thread.
  };

  /**
   * @brief Create the process-wide controller and restore state left by a previous run.
   *
   * @param state_file File that records whether the taskbar and system cursors are hidden.
   * @return Guard that destroys the controller, reverting anything still applied.
   */
  [[nodiscard]] std::unique_ptr<platf::deinit_t> init(const std::filesystem::path &state_file);

  /**
   * @brief Notify the process-wide controller that the first client connected. Does nothing before init().
   */
  void stream_started();

  /**
   * @brief Notify the process-wide controller that the last client disconnected. Does nothing before init().
   */
  void stream_stopped();

  /**
   * @brief Notify the process-wide controller that a client asked to launch or resume. Does nothing before init().
   *
   * @param direct_launch Whether the client will launch a game as soon as the stream starts.
   */
  void client_connecting(bool direct_launch = false);

  /**
   * @brief Notify the process-wide controller that a client asked to launch a game. Does nothing before init().
   */
  void game_launching();

  /**
   * @brief Show or hide the cursor for mouse mode through the process-wide controller. Does nothing before init().
   *
   * @param visible Whether some streaming client has mouse mode on.
   */
  void set_pointer_visible(bool visible);

  /**
   * @brief Ask the process-wide controller to put the host to sleep after @p delay.
   *
   * @param delay Time to wait before sleeping.
   * @return `false` before init(), when there is no controller.
   */
  bool request_sleep(std::chrono::milliseconds delay);

  /**
   * @brief Cancel a pending sleep of the process-wide controller.
   *
   * @return `true` if a sleep was pending.
   */
  bool cancel_sleep();

  /**
   * @brief Time left before the process-wide controller's pending sleep fires.
   *
   * @return Whole seconds left, or nothing when no sleep is pending or before init().
   */
  std::optional<std::chrono::seconds> sleep_remaining();
}  // namespace gamelink::shell
