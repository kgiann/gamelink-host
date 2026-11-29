/**
 * @file src/gamelink/actions.h
 * @brief Declarations for the GameLink host actions API: per-client permissions, actions and their HTTP answers.
 */
#pragma once

// standard includes
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

// local includes
#include "src/config.h"
#include "src/platform/common.h"

/**
 * @brief The GameLink host actions API: things a paired client may ask the host to do outside a stream.
 */
namespace gamelink::actions {
  /**
   * @brief Host actions options read from `gamelink.conf`.
   *
   * A value-initialised `config_t` turns the API off; the host starts from `defaults`.
   */
  struct config_t {
    bool enabled = false;  ///< Serve the actions API and advertise it.
    std::chrono::seconds quit_timeout {10};  ///< How long quit_game waits for the game to close before killing it.
  };

  /**
   * @brief The host's defaults for a config without host actions options.
   *
   * On Windows the API is on. That alone allows nothing: each client needs permissions in `gamelink_permissions.json`,
   * and a missing file or an empty `default` list leaves every client with none. Other platforms have no actions
   * backend, so it is off there.
   */
  inline constexpr config_t defaults {
#ifdef _WIN32
    .enabled = true,
#else
    .enabled = false,
#endif
    .quit_timeout = std::chrono::seconds {10},
  };

  /**
   * @brief Name of the per-client permissions file in the config folder.
   */
  inline constexpr std::string_view permissions_file_name = "gamelink_permissions.json";

  /**
   * @brief Active host actions options, starting from `defaults`.
   */
  extern config_t config;

  /**
   * @brief Consume the host actions options from parsed configuration entries.
   *
   * @param vars Parsed configuration entries; consumed keys are erased.
   * @param destination Options updated from the entries. Missing keys keep their current value.
   */
  void apply_config(::config::config_map_t &vars, config_t &destination);

  /**
   * @brief Actions a client can be allowed. Each action is also the name of the permission that allows it.
   */
  enum class action_e : unsigned {
    status,  ///< Read the status report.
    sleep,  ///< Put the host to sleep shortly.
    cancel_sleep,  ///< Cancel a pending sleep.
    quit_game,  ///< Close the running game, killing it after a timeout.
    focus_steam,  ///< Bring Steam Big Picture to the front.
    close_window,  ///< Close the window in front, as Alt+F4 does.
    steam_library,  ///< Read the installed Steam library and its artwork.
    steam_launch,  ///< Start an installed Steam game.
    take_over,  ///< End every running stream, so this client's stream gets the host to itself.
    pointer,  ///< Turn mouse mode on or off for this client's streams: its mouse input is used and the cursor shown.
    count  ///< Number of actions; not an action.
  };

  /**
   * @brief Set of permissions, one bit per action_e.
   */
  using mask_t = std::uint32_t;

  /**
   * @brief Permission bit of one action.
   *
   * @param action Action.
   * @return The bit.
   */
  constexpr mask_t bit(action_e action) {
    return mask_t {1} << static_cast<unsigned>(action);
  }

  /**
   * @brief Every permission.
   */
  constexpr mask_t all_permissions = (mask_t {1} << static_cast<unsigned>(action_e::count)) - 1;

  /**
   * @brief Permissions every paired client has, whatever the permissions file says, and that the web UI does not list.
   *
   * `pointer` only affects the asking client's own streams, so it needs no grant.
   */
  constexpr mask_t granted_to_all = mask_t {1} << static_cast<unsigned>(action_e::pointer);

  /**
   * @brief Name of an action, as used in requests, permission files and `/serverinfo`.
   *
   * @param action Action.
   * @return Name such as `quit_game`.
   */
  std::string_view action_name(action_e action);

  /**
   * @brief Parse an action name.
   *
   * @param name Name, case-sensitive.
   * @return The action, or nothing for an unknown name.
   */
  std::optional<action_e> parse_action(std::string_view name);

  /**
   * @brief Comma-separated names of the permissions in a mask, in action_e order.
   *
   * @param permissions Permissions.
   * @return Names such as `status,sleep`, or an empty string.
   */
  std::string permission_list(mask_t permissions);

  /**
   * @brief A paired client, as identified by its certificate.
   */
  struct client_t {
    std::string name;  ///< Name given at pairing, as in the web UI.
    std::string uuid;  ///< UUID from the paired-client list.
    std::string cert;  ///< Certificate the request came with; finds the client's own streams.
  };

  /**
   * @brief Per-client permissions parsed from `gamelink_permissions.json`.
   */
  struct permission_table_t {
    std::map<std::string, mask_t, std::less<>> clients;  ///< Permissions by client name or UUID.
    mask_t fallback = 0;  ///< Permissions of clients that are not listed.
  };

  /**
   * @brief Parse a permissions file.
   *
   * The file is a JSON object with a `clients` object mapping client names or UUIDs to arrays of permission names,
   * and an optional `default` array for clients not listed. `all` stands for every permission.
   *
   * @param json File contents.
   * @param warnings Receives a message for each unknown permission or ignored entry.
   * @return The table, or nothing if the file is not valid JSON of that shape.
   */
  std::optional<permission_table_t> parse_permissions(std::string_view json, std::vector<std::string> &warnings);

  /**
   * @brief Permissions of a client: its entry by UUID, else by name, else the default.
   *
   * @param table Permission table.
   * @param client Client to look up.
   * @return The client's permissions.
   */
  mask_t lookup(const permission_table_t &table, const client_t &client);

  /**
   * @brief Reads the permissions file and re-reads it when it changes.
   */
  class permission_store_t {
  public:
    /**
     * @brief Create a store for a file, which need not exist yet.
     *
     * @param file Permissions file.
     */
    explicit permission_store_t(std::filesystem::path file);

    /**
     * @brief Permissions of a client, reloading the file first if it changed.
     *
     * A missing or invalid file gives every client no permissions.
     *
     * @param client Client to look up.
     * @return The client's permissions.
     */
    mask_t permissions(const client_t &client);

    /**
     * @brief Make the next lookup re-read the file even if its time and size look unchanged.
     */
    void invalidate();

    /**
     * @brief The permissions file.
     *
     * @return Its path.
     */
    const std::filesystem::path &file() const;

  private:
    /**
     * @brief Reload the file if its modification time or size changed.
     */
    void reload_if_changed();

    std::filesystem::path file_;  ///< Permissions file.
    std::mutex mutex_;  ///< Guards the cached table.
    std::optional<std::filesystem::file_time_type> loaded_time_;  ///< Modification time of the loaded file.
    std::uintmax_t loaded_size_ = 0;  ///< Size of the loaded file.
    permission_table_t table_;  ///< Loaded table; empty when the file is missing or invalid.
  };

  /**
   * @brief Remembers which certificate each TLS connection verified with, keyed by the peer's address and port.
   *
   * The paired-client server is single-threaded, but another client's handshake can run between a connection's
   * handshake and its request, so the last verified certificate alone does not identify a request's client.
   */
  class peer_map_t {
  public:
    /**
     * @brief Create a map that keeps at most @p capacity connections, dropping the oldest.
     *
     * @param capacity Largest number of entries.
     */
    explicit peer_map_t(std::size_t capacity = 64);

    /**
     * @brief Record the certificate a connection verified with, replacing an older entry for the same key.
     *
     * @param key Peer address and port.
     * @param cert PEM certificate.
     */
    void remember(const std::string &key, const std::string &cert);

    /**
     * @brief Certificate a connection verified with.
     *
     * @param key Peer address and port.
     * @return PEM certificate, or an empty string if the connection is unknown.
     */
    std::string find(const std::string &key);

  private:
    std::size_t capacity_;  ///< Largest number of entries.
    std::mutex mutex_;  ///< Guards the entries.
    std::vector<std::pair<std::string, std::string>> entries_;  ///< Key and certificate, oldest first.
  };

  /**
   * @brief Record the certificate of a TLS connection that passed verification.
   *
   * @param key Peer address and port, from peer_key().
   * @param cert PEM certificate.
   */
  void peer_verified(const std::string &key, const std::string &cert);

  /**
   * @brief Certificate a TLS connection verified with.
   *
   * @param key Peer address and port, from peer_key().
   * @return PEM certificate, or an empty string if the connection is unknown.
   */
  std::string peer_cert(const std::string &key);

  /**
   * @brief Key of a connection for peer_verified() and peer_cert().
   *
   * @param address Peer address.
   * @param port Peer port.
   * @return `address:port`.
   */
  std::string peer_key(std::string_view address, unsigned short port);

  /**
   * @brief Note that a stream of a client started, for the status report.
   *
   * @param cert PEM certificate of the stream's client; empty for unpaired streams.
   */
  void stream_client_started(const std::string &cert);

  /**
   * @brief Note that a stream of a client ended.
   *
   * @param cert PEM certificate of the stream's client.
   */
  void stream_client_stopped(const std::string &cert);

  /**
   * @brief Certificates of the clients with a running stream, one per stream.
   *
   * @return PEM certificates.
   */
  std::vector<std::string> stream_clients();

  /**
   * @brief Running streams split into the requesting client's own and other clients'.
   */
  struct stream_split_t {
    std::vector<std::string> others;  ///< Certificates of other clients' streams, one per stream.
    std::size_t own = 0;  ///< Streams of the requesting client: a stale stream the client has not yet timed out.
  };

  /**
   * @brief Split stream certificates into the requester's own streams and other clients' streams.
   *
   * @param certs Certificates of running streams, from stream_clients().
   * @param own_cert Certificate of the requesting client.
   * @return The split; with an empty own_cert every stream counts as another client's.
   */
  stream_split_t split_stream_clients(const std::vector<std::string> &certs, std::string_view own_cert);

  /**
   * @brief Certificate to file a new stream under.
   *
   * The certificate of the connection that sent /launch or /resume names the client. The last certificate verified
   * on any connection can be another client's, when its handshake landed between that connection's handshake and
   * its request; then the second device's stream was filed under the first one's name and shared its controllers.
   *
   * @param connection_cert Certificate the request's own connection verified with; empty if unknown.
   * @param last_verified Last certificate verified on any connection.
   * @return connection_cert, or last_verified when it is unknown.
   */
  std::string stream_cert(std::string_view connection_cert, std::string_view last_verified);

  /**
   * @brief Termination code a stream's client gets when another device takes the stream over.
   *
   * An HRESULT the client's moonlight-common-c passes through unchanged (as a negative int) to its
   * connectionTerminated callback: "GL" in the code field.
   */
  constexpr std::uint32_t take_over_termination_code = 0x80474C01;

  /**
   * @brief Ends running streams for take_over; by default every RTSP session.
   */
  class stream_control_t {
  public:
    /**
     * @brief Destroy the stream control.
     */
    virtual ~stream_control_t() = default;

    /**
     * @brief End every running stream, keeping the app running, and wait until they have ended.
     *
     * @param reason Termination code sent to each stream's client.
     * @return Number of streams ended.
     */
    virtual std::size_t end_all(std::uint32_t reason) = 0;
  };

  /**
   * @brief Stream control that ends the host's RTSP sessions.
   */
  class rtsp_stream_control_t: public stream_control_t {
  public:
    std::size_t end_all(std::uint32_t reason) override;
  };

  /**
   * @brief Identity of a process, safe against PID reuse.
   */
  struct process_id_t {
    std::uint32_t pid = 0;  ///< Process ID.
    std::uint64_t created = 0;  ///< Creation time, in the platform's units.

    /**
     * @brief Compare two process identities.
     *
     * @param other Other identity.
     * @return `true` when both name the same process.
     */
    bool operator==(const process_id_t &other) const = default;
  };

  /**
   * @brief One process in a snapshot of the running processes.
   */
  struct process_t {
    process_id_t id;  ///< Identity.
    std::uint32_t parent = 0;  ///< Parent process ID, possibly of a process that has exited.
    std::string image;  ///< Executable path, or only its file name (`steam.exe`) when the path cannot be read.
    std::uint32_t session = 0;  ///< Terminal services session.
  };

  /**
   * @brief Whether an executable belongs to Steam itself.
   *
   * @param image Executable file name, any case.
   * @return `true` for Steam's client, web helper, service, overlay and crash reporter.
   */
  bool is_steam_image(std::string_view image);

  /**
   * @brief Whether an executable must never be closed by quit_game: Steam's and the Windows shell's.
   *
   * @param image Executable file name, any case.
   * @return `true` for Steam's processes and shell or system processes such as `explorer.exe`.
   */
  bool is_protected_image(std::string_view image);

  /**
   * @brief Choose the processes quit_game closes.
   *
   * The game is every process started (directly or not) by `steam.exe` that is not Steam's, every process whose
   * executable lies in a Steam library (a `steamapps/common` folder), and the process that owns the foreground fullscreen
   * window, each with its descendants. Protected processes, the host itself and processes
   * outside the console session are never chosen. A parent link counts only when the parent was created before the
   * child, so a reused PID is not followed.
   *
   * @param snapshot Running processes.
   * @param foreground_pid Owner of a fullscreen non-Steam window in front, or 0.
   * @param self_pid The host's own process ID.
   * @param console_session Session of the console user.
   * @return Processes to close, parents before children.
   */
  std::vector<process_id_t> select_game(const std::vector<process_t> &snapshot, std::uint32_t foreground_pid, std::uint32_t self_pid, std::uint32_t console_session);

  /**
   * @brief The window in front.
   */
  struct foreground_t {
    std::uint32_t pid = 0;  ///< Owning process, 0 if none.
    bool fullscreen = false;  ///< Whether it covers its monitor.
    bool steam = false;  ///< Whether it belongs to Steam.
    bool shell = false;  ///< Whether it is the desktop, the taskbar or a shell overlay.
    std::string title;  ///< Window title, UTF-8.
    std::string image;  ///< Executable file name of the owner.
  };

  /**
   * @brief The game Steam reports as running.
   */
  struct steam_app_t {
    std::uint32_t id = 0;  ///< Steam app ID, 0 when none is running.
    std::string name;  ///< Steam's name for the app, if known.
  };

  /**
   * @brief Desktop operations used by the actions. The Windows implementation talks to Windows and Steam.
   */
  class backend_t {
  public:
    /**
     * @brief Destroy the backend.
     */
    virtual ~backend_t() = default;

    /**
     * @brief Whether the platform implements the actions.
     *
     * @return `true` on Windows.
     */
    virtual bool supported() = 0;

    /**
     * @brief Snapshot of the running processes.
     *
     * @return Processes.
     */
    virtual std::vector<process_t> processes() = 0;

    /**
     * @brief The window in front.
     *
     * @return Its description; `pid` is 0 when there is none.
     */
    virtual foreground_t foreground() = 0;

    /**
     * @brief The game Steam reports as running for the console user.
     *
     * @return The app; `id` is 0 when none.
     */
    virtual steam_app_t steam_app() = 0;

    /**
     * @brief Session of the console user.
     *
     * @return Session ID.
     */
    virtual std::uint32_t console_session() = 0;

    /**
     * @brief The host's own process ID.
     *
     * @return Process ID.
     */
    virtual std::uint32_t self_pid() = 0;

    /**
     * @brief Ask the processes to close, by sending their top-level windows `WM_CLOSE`.
     *
     * @param processes Processes to close.
     */
    virtual void close(const std::vector<process_id_t> &processes) = 0;

    /**
     * @brief Whether a process is still running.
     *
     * @param process Process.
     * @return `true` if it has not exited.
     */
    virtual bool running(const process_id_t &process) = 0;

    /**
     * @brief Kill a process.
     *
     * @param process Process.
     */
    virtual void terminate(const process_id_t &process) = 0;

    /**
     * @brief Bring Steam Big Picture to the front, opening it if it is not running. Never closes it.
     *
     * @return `true` if Big Picture is in front or was asked to open.
     */
    virtual bool show_big_picture() = 0;

    /**
     * @brief Close the window in front, as Alt+F4 does, unless it is Steam's or the shell's.
     *
     * @return `true` if a window was asked to close.
     */
    virtual bool close_foreground_window() = 0;

    /**
     * @brief The console user's Steam installation folder.
     *
     * @return The folder, or an empty path if Steam is not installed for that user.
     */
    virtual std::filesystem::path steam_root() = 0;

    /**
     * @brief Whether the console user's Steam client is running.
     *
     * @return `true` if `steam.exe` is running for that user.
     */
    virtual bool steam_running() = 0;

    /**
     * @brief Whether Big Picture is the window in front.
     *
     * @return `true` if it is.
     */
    virtual bool big_picture_in_front() = 0;

    /**
     * @brief Ask Steam to start an app (`steam://rungameid/<id>`), starting Steam first if needed.
     *
     * @param app_id App ID.
     * @return `true` if Steam was asked.
     */
    virtual bool launch_steam_app(std::uint32_t app_id) = 0;

    /**
     * @brief Show an app's page in Big Picture (`steam://nav/games/details/<id>`), also over a running game.
     *
     * Stops a Big Picture restart still running from the stream's start and returns at once; in the background it
     * brings Big Picture to the front, waits up to 10 s for it, then asks Steam for the page.
     *
     * @param app_id App ID.
     * @return `true` if the request was taken.
     */
    virtual bool open_steam_page(std::uint32_t app_id) = 0;
  };

  /**
   * @brief Backend for platforms without an implementation: unsupported, does nothing.
   */
  class null_backend_t: public backend_t {
  public:
    bool supported() override;
    std::vector<process_t> processes() override;
    foreground_t foreground() override;
    steam_app_t steam_app() override;
    std::uint32_t console_session() override;
    std::uint32_t self_pid() override;
    void close(const std::vector<process_id_t> &processes) override;
    bool running(const process_id_t &process) override;
    void terminate(const process_id_t &process) override;
    bool show_big_picture() override;
    bool close_foreground_window() override;
    std::filesystem::path steam_root() override;
    bool steam_running() override;
    bool big_picture_in_front() override;
    bool launch_steam_app(std::uint32_t app_id) override;
    bool open_steam_page(std::uint32_t app_id) override;
  };

  /**
   * @brief Create the backend for the current platform.
   *
   * @return The Windows backend on Windows, a null backend elsewhere.
   */
  std::unique_ptr<backend_t> make_platform_backend();

  /**
   * @brief State of a quit_game run.
   */
  enum class quit_state_e {
    idle,  ///< Not running.
    closing,  ///< The game was asked to close; waiting for it to exit.
    killing,  ///< The game did not close in time and was killed; waiting for it to exit.
    launching,  ///< The game is gone; waiting for Steam to notice before starting the next one.
  };

  /**
   * @brief Outcome of the last quit_game run.
   */
  enum class quit_result_e {
    none,  ///< No run has finished yet.
    closed,  ///< The game closed when asked.
    killed,  ///< The game was killed after the timeout.
    no_game,  ///< Nothing to quit.
    failed,  ///< Some processes survived being killed.
  };

  /**
   * @brief Name of a quit state for the status report.
   *
   * @param state State.
   * @return Name such as `closing`.
   */
  std::string_view quit_state_name(quit_state_e state);

  /**
   * @brief Name of a quit result for the status report.
   *
   * @param result Result.
   * @return Name such as `killed`, or an empty string for none.
   */
  std::string_view quit_result_name(quit_result_e result);

  /**
   * @brief The quit_game state machine: close the game, wait, kill what is left, wait, bring Big Picture back.
   *
   * When started with a game to launch afterwards (switching games), it waits instead for Steam to stop reporting
   * the old game, then starts the new one rather than bringing Big Picture back.
   *
   * Driven by start() and tick() with explicit times, so it can be tested without threads or a desktop.
   */
  class quit_machine_t {
  public:
    /**
     * @brief Clock used by the state machine.
     */
    using clock_t = std::chrono::steady_clock;

    /**
     * @brief Create a state machine.
     *
     * @param backend Desktop operations.
     * @param close_timeout How long to wait for the game to close before killing it.
     * @param kill_timeout How long to wait for killed processes to exit.
     * @param launch_wait Longest wait for Steam to stop reporting the old game before launching the next one.
     */
    quit_machine_t(backend_t &backend, std::chrono::milliseconds close_timeout, std::chrono::milliseconds kill_timeout = std::chrono::seconds {3}, std::chrono::milliseconds launch_wait = std::chrono::seconds {15});

    /**
     * @brief Start quitting the game.
     *
     * @param now Current time.
     * @param launch_after Steam app to start once the game is gone, or 0 to bring Big Picture back instead.
     * @return `false` if a run is already in progress; otherwise `true`, also when there is no game to quit (the
     *         result is then quit_result_e::no_game, and the machine stays idle unless it has a game to launch).
     */
    bool start(clock_t::time_point now, std::uint32_t launch_after = 0);

    /**
     * @brief Advance the state machine.
     *
     * @param now Current time.
     * @return `true` while a run is in progress.
     */
    bool tick(clock_t::time_point now);

    /**
     * @brief Current state.
     *
     * @return State.
     */
    quit_state_e state() const;

    /**
     * @brief Outcome of the last finished run.
     *
     * @return Result.
     */
    quit_result_e result() const;

    /**
     * @brief Steam app the current run starts once the game is gone.
     *
     * @return App ID, or 0 when none.
     */
    std::uint32_t launch_app() const;

  private:
    /**
     * @brief The processes quit_game would close now.
     *
     * @return Processes.
     */
    std::vector<process_id_t> select();

    /**
     * @brief Drop targets that have exited.
     */
    void prune();

    /**
     * @brief End the run with a result: wait to launch the next game if there is one and the quit worked, else bring
     *        Big Picture back unless there was no game.
     *
     * @param result Result.
     * @param now Current time.
     */
    void finish(quit_result_e result, clock_t::time_point now);

    /**
     * @brief Start the next game and go idle.
     */
    void launch();

    backend_t &backend_;  ///< Desktop operations.
    std::chrono::milliseconds close_timeout_;  ///< Wait before killing.
    std::chrono::milliseconds kill_timeout_;  ///< Wait after killing.
    std::chrono::milliseconds launch_wait_;  ///< Longest wait for Steam before launching.
    quit_state_e state_ = quit_state_e::idle;  ///< Current state.
    quit_result_e result_ = quit_result_e::none;  ///< Last result.
    clock_t::time_point deadline_;  ///< When the current wait ends.
    std::vector<process_id_t> targets_;  ///< Processes still to exit.
    std::uint32_t launch_app_ = 0;  ///< App to start after the quit, 0 for none.
    std::uint32_t quit_app_ = 0;  ///< App Steam reported as running when the run started.
  };

  /**
   * @brief Sleep operations used by the actions; by default the stream shell's sleep timer.
   */
  class sleep_control_t {
  public:
    /**
     * @brief Destroy the sleep control.
     */
    virtual ~sleep_control_t() = default;

    /**
     * @brief Sleep after a delay, cancellable.
     *
     * @param delay Delay.
     * @return `false` if sleep cannot be scheduled.
     */
    virtual bool request(std::chrono::seconds delay) = 0;

    /**
     * @brief Cancel a pending sleep.
     *
     * @return `true` if one was pending.
     */
    virtual bool cancel() = 0;

    /**
     * @brief Time left before a pending sleep.
     *
     * @return Seconds left, or nothing when none is pending.
     */
    virtual std::optional<std::chrono::seconds> remaining() = 0;
  };

  /**
   * @brief Sleep control that uses the stream shell's process-wide sleep timer.
   */
  class shell_sleep_control_t: public sleep_control_t {
  public:
    bool request(std::chrono::seconds delay) override;
    bool cancel() override;
    std::optional<std::chrono::seconds> remaining() override;
  };

  /**
   * @brief Answer to an actions API request: an XML document in the GameStream style.
   */
  struct response_t {
    int status_code = 200;  ///< Value of the root's `status_code` attribute, or the outcome of a binary answer.
    std::string body;  ///< XML document, or the bytes of an image.
    std::string content_type = "application/xml";  ///< Media type of the body.
  };

  /**
   * @brief Delay between a sleep request and the sleep, so the answer reaches the client first.
   */
  constexpr std::chrono::seconds sleep_request_delay {3};

  /**
   * @brief Serves the actions API: checks permissions, runs actions and builds the answers.
   */
  class service_t {
  public:
    /**
     * @brief Create a service.
     *
     * @param backend Desktop operations.
     * @param sleep Sleep operations.
     * @param permissions_file Per-client permissions file.
     * @param options Options; `enabled` decides whether requests are served.
     * @param streams Ends streams for take_over; null ends none.
     */
    service_t(std::unique_ptr<backend_t> backend, std::unique_ptr<sleep_control_t> sleep, std::filesystem::path permissions_file, config_t options, std::unique_ptr<stream_control_t> streams = nullptr);

    /**
     * @brief Stop the quit worker, leaving a game that is being quit alone.
     */
    ~service_t();

    /**
     * @brief Services own a worker thread and are not copyable.
     */
    service_t(const service_t &) = delete;

    /**
     * @brief Services own a worker thread and are not copyable.
     *
     * @return Never returns.
     */
    service_t &operator=(const service_t &) = delete;

    /**
     * @brief Whether requests are served: the option is on and the platform implements the actions.
     *
     * @return `true` when enabled and supported.
     */
    bool enabled();

    /**
     * @brief The actions a client may run.
     *
     * @param client Client.
     * @return Permission mask; empty when the service is not enabled.
     */
    mask_t permissions(const client_t &client);

    /**
     * @brief The permissions file this service reads.
     *
     * @return Its path.
     */
    const std::filesystem::path &permissions_file() const;

    /**
     * @brief Re-read the permissions file on the next lookup, after it was written.
     */
    void reload_permissions();

    /**
     * @brief Answer `/gamelink/status`.
     *
     * @param client Requesting client.
     * @param stream_clients Names of the other clients with a running stream, one per stream.
     * @param own_streams Number of running streams of the requesting client itself.
     * @return The answer.
     */
    response_t status(const client_t &client, const std::vector<std::string> &stream_clients, std::size_t own_streams = 0);

    /**
     * @brief Answer `/gamelink/action?id=`.
     *
     * @param client Requesting client.
     * @param id Value of the `id` argument; nothing when it is missing.
     * @param state Value of the `state` argument (`on` or `off`, for `pointer`); nothing when it is missing.
     * @return The answer.
     */
    response_t action(const client_t &client, const std::optional<std::string> &id, const std::optional<std::string> &state = std::nullopt);

    /**
     * @brief Answer `/gamelink/steam/library`: the installed games.
     *
     * @param client Requesting client.
     * @return The answer.
     */
    response_t steam_library(const client_t &client);

    /**
     * @brief Answer `/gamelink/steam/art?appid=&kind=`: an image from Steam's library cache.
     *
     * @param client Requesting client.
     * @param app_id Value of the `appid` argument; nothing when it is missing.
     * @param kind Value of the `kind` argument; nothing when it is missing.
     * @return The image, or an XML error.
     */
    response_t steam_art(const client_t &client, const std::optional<std::string> &app_id, const std::optional<std::string> &kind);

    /**
     * @brief Answer `/gamelink/steam/launch?appid=&replace=`: start an installed game in the current session.
     *
     * @param client Requesting client.
     * @param app_id Value of the `appid` argument; nothing when it is missing.
     * @param replace Whether to quit another running game first (`replace=1`), which also needs `quit_game`.
     * @return The answer.
     */
    response_t steam_launch(const client_t &client, const std::optional<std::string> &app_id, bool replace);

    /**
     * @brief Answer `/gamelink/steam/open?appid=`: show an installed game's page in Big Picture.
     *
     * @param client Requesting client.
     * @param app_id Value of the `appid` argument; nothing when it is missing.
     * @return The answer.
     */
    response_t steam_open(const client_t &client, const std::optional<std::string> &app_id);

    /**
     * @brief Current quit state, for tests and the status report.
     *
     * @return State.
     */
    quit_state_e quit_state();

    /**
     * @brief Wait until no quit run is in progress.
     *
     * @param timeout Longest wait.
     * @return `true` if idle.
     */
    bool wait_quit_idle(std::chrono::milliseconds timeout);

  private:
    /**
     * @brief Check that the service is enabled and the client holds a permission.
     *
     * @param client Requesting client.
     * @param action Action needed.
     * @param error Receives the error answer when the check fails.
     * @return `true` if allowed.
     */
    bool allowed(const client_t &client, action_e action, response_t &error);

    /**
     * @brief Start a quit run and the worker that drives it.
     *
     * @param launch_after Steam app to start once the game is gone, or 0.
     * @return `false` if one is already running.
     */
    bool start_quit(std::uint32_t launch_after = 0);

    /**
     * @brief Body of the quit worker thread.
     */
    void quit_worker();

    std::unique_ptr<backend_t> backend_;  ///< Desktop operations.
    std::unique_ptr<sleep_control_t> sleep_;  ///< Sleep operations.
    std::unique_ptr<stream_control_t> streams_;  ///< Ends streams for take_over; may be null.
    permission_store_t permissions_;  ///< Per-client permissions.
    config_t options_;  ///< Options.

    std::mutex quit_mutex_;  ///< Guards the quit machine and worker state.
    std::condition_variable quit_cv_;  ///< Wakes the worker to stop, and waiters when it goes idle.
    quit_machine_t quit_;  ///< Quit state machine.
    bool quit_stop_ = false;  ///< Whether the worker should stop.
    std::thread quit_thread_;  ///< Quit worker.
  };

  /**
   * @brief Build an error answer.
   *
   * @param status_code Status code.
   * @param message Status message.
   * @return The answer.
   */
  response_t error_response(int status_code, std::string_view message);

  /**
   * @brief Create the process-wide service.
   *
   * @param permissions_file Per-client permissions file.
   * @return Guard that destroys the service.
   */
  [[nodiscard]] std::unique_ptr<platf::deinit_t> init(const std::filesystem::path &permissions_file);

  /**
   * @brief Whether the process-wide service serves requests.
   *
   * @return `false` before init(), when the option is off or the platform is not supported.
   */
  bool enabled();

  /**
   * @brief Comma-separated actions a client may run, for `/serverinfo`.
   *
   * @param client Client.
   * @return Names, or an empty string when none or before init().
   */
  std::string allowed_actions(const client_t &client);

  /**
   * @brief The permissions file of the process-wide service.
   *
   * @return The file given to init(), or `gamelink_permissions.json` in the config folder before init().
   */
  std::filesystem::path permissions_path();

  /**
   * @brief Make the process-wide service re-read its permissions file, after the web UI wrote it.
   */
  void reload_permissions();

  /**
   * @brief Answer `/gamelink/status` with the process-wide service.
   *
   * @param client Requesting client.
   * @param stream_clients Names of the other clients with a running stream, one per stream.
   * @param own_streams Number of running streams of the requesting client itself.
   * @return The answer; 404 before init().
   */
  response_t handle_status(const client_t &client, const std::vector<std::string> &stream_clients, std::size_t own_streams = 0);

  /**
   * @brief Answer `/gamelink/action?id=` with the process-wide service.
   *
   * @param client Requesting client.
   * @param id Value of the `id` argument; nothing when it is missing.
   * @param state Value of the `state` argument; nothing when it is missing.
   * @return The answer; 404 before init().
   */
  response_t handle_action(const client_t &client, const std::optional<std::string> &id, const std::optional<std::string> &state = std::nullopt);

  /**
   * @brief Answer `/gamelink/steam/library` with the process-wide service.
   *
   * @param client Requesting client.
   * @return The answer; 404 before init().
   */
  response_t handle_steam_library(const client_t &client);

  /**
   * @brief Answer `/gamelink/steam/art` with the process-wide service.
   *
   * @param client Requesting client.
   * @param app_id Value of the `appid` argument; nothing when it is missing.
   * @param kind Value of the `kind` argument; nothing when it is missing.
   * @return The answer; 404 before init().
   */
  response_t handle_steam_art(const client_t &client, const std::optional<std::string> &app_id, const std::optional<std::string> &kind);

  /**
   * @brief Answer `/gamelink/steam/launch` with the process-wide service.
   *
   * @param client Requesting client.
   * @param app_id Value of the `appid` argument; nothing when it is missing.
   * @param replace Whether to quit another running game first.
   * @return The answer; 404 before init().
   */
  response_t handle_steam_launch(const client_t &client, const std::optional<std::string> &app_id, bool replace);

  /**
   * @brief Answer `/gamelink/steam/open` with the process-wide service.
   *
   * @param client Requesting client.
   * @param app_id Value of the `appid` argument; nothing when it is missing.
   * @return The answer; 404 before init().
   */
  response_t handle_steam_open(const client_t &client, const std::optional<std::string> &app_id);
}  // namespace gamelink::actions
