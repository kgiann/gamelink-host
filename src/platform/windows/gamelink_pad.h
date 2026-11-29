/**
 * @file src/platform/windows/gamelink_pad.h
 * @brief GameLink pad gamepad backend: controllers that Steam sees as Bluetooth pads.
 *
 * @details Selected with `gamepad_driver = gamelink`. Each client controller takes one of the pad
 * device nodes driven by the GameLink pad driver (see `gamelink/driver`): a Switch Pro, DualSense or
 * Xbox node, picked from the `gamepad` setting and the controller type the client reports (see
 * `kind_for`). Allocation never blocks the
 * input thread: a worker enables the slot's device node, opens its HID collection and from then on
 * polls rumble. Input, motion and battery go to the driver straight away once the pad is open, and
 * the latest state is sent as soon as it opens.
 */
#pragma once

// standard includes
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>

// local includes
#include "src/gamelink/pad/pad.h"
#include "src/gamelink/pad_identity.h"
#include "src/platform/common.h"

namespace gamelink::pad {
  /**
   * @brief Operations on pad slots, so the backend's logic can be tested without the driver.
   */
  class slot_ops_t {
  public:
    virtual ~slot_ops_t() = default;

    /**
     * @brief Whether a slot's device node exists (the driver is installed).
     * @param slot The slot.
     * @return `true` if the node exists.
     */
    virtual bool node_exists(unsigned slot) = 0;

    /**
     * @brief Whether a slot's device node is enabled.
     * @param slot The slot.
     * @return `true` if enabled.
     */
    virtual bool node_enabled(unsigned slot) = 0;

    /**
     * @brief Enable or disable a slot's device node.
     * @param slot The slot.
     * @param enabled `true` to enable.
     * @return `true` on success.
     */
    virtual bool set_enabled(unsigned slot, bool enabled) = 0;

    /**
     * @brief Unplug a slot's pad: its driver fails the device, so Windows surprise-removes it.
     * @details Unlike a disable, applications holding the pad open cannot veto this.
     * @param slot The slot.
     * @return `true` if the driver took the request.
     */
    virtual bool unplug(unsigned slot) = 0;

    /**
     * @brief Open the slot's HID collection if it is present.
     * @param slot The slot.
     * @return `true` once open.
     */
    virtual bool open(unsigned slot) = 0;

    /**
     * @brief Close the slot's HID collection.
     * @param slot The slot.
     */
    virtual void close(unsigned slot) = 0;

    /**
     * @brief Send the host state to an open slot.
     * @param slot The slot.
     * @param state The state.
     * @return `true` on success.
     */
    virtual bool send_state(unsigned slot, const host_state_t &state) = 0;

    /**
     * @brief Read feedback from an open slot.
     * @param slot The slot.
     * @return The feedback, or nothing on failure.
     */
    virtual std::optional<feedback_t> read_feedback(unsigned slot) = 0;

    /**
     * @brief Give a slot's pad its Bluetooth address, which the driver reads when the node is next enabled.
     * @param slot The slot.
     * @param address The address, or nothing for the node's default address.
     * @return `true` on success.
     */
    virtual bool set_address(unsigned slot, const std::optional<address_t> &address) = 0;

    /**
     * @brief Set the name Windows shows for a slot's node (Device Manager).
     * @param slot The slot.
     * @param name The controller's name; empty for the default name.
     */
    virtual void set_windows_name(unsigned slot, const std::string &name) = 0;

    /**
     * @brief Set the name Steam shows for a controller (`"name"` in its Steam preferences file).
     * @param kind The pad's kind; Steam files Switch Pro and DualSense pads by address, Xbox pads by model.
     * @param address The pad's address.
     * @param name The name; not empty.
     */
    virtual void set_steam_name(kind_e kind, const address_t &address, const std::string &name) = 0;
  };

  /**
   * @brief Slot operations backed by the real device nodes and HID handles.
   * @return The operations.
   */
  std::unique_ptr<slot_ops_t> make_device_slot_ops();

  /**
   * @brief The pad kind a client controller should get.
   *
   * @details `switch` forces Switch Pro pads, `ds4`/`ds5` DualSense, `x360`/`xone`/`xseries` Xbox.
   * `auto` follows the type the client reports: Nintendo -> Switch Pro, PlayStation -> DualSense,
   * Xbox -> Xbox. A controller the client could not identify gets a DualSense, which carries gyro,
   * touchpad and battery.
   *
   * @param gamepad The `gamepad` setting.
   * @param metadata The client's arrival metadata.
   * @return The kind.
   */
  kind_e kind_for(std::string_view gamepad, const platf::gamepad_arrival_t &metadata);

  /**
   * @brief The GameLink pad backend.
   */
  class backend_t {
  public:
    static constexpr unsigned slot_count = node_count;  ///< Pad slots, one per device node; `kind_of_node` gives each slot's kind.
    static constexpr std::chrono::milliseconds poll_interval {4};  ///< Worker cadence: opening pads and polling rumble.
    static constexpr std::chrono::seconds open_timeout {5};  ///< How long a pad may take to appear before its node is restarted.
    static constexpr std::chrono::seconds disable_retry_interval {30};  ///< Wait before retrying a pad that could not be turned off.

    /**
     * @brief Start the backend.
     * @details Pads left enabled by a previous run are turned off by the worker, so startup does not wait on them.
     * @param ops Slot operations.
     * @param start_worker Start the worker thread; tests pass `false` and call `poll_once()`.
     */
    explicit backend_t(std::unique_ptr<slot_ops_t> ops, bool start_worker = true);
    ~backend_t();
    backend_t(const backend_t &) = delete;
    backend_t &operator=(const backend_t &) = delete;

    /**
     * @brief Whether the driver is installed (at least one slot's node exists).
     * @return `true` when pads can be allocated.
     */
    bool available() const;

    /**
     * @brief Change how long a pad may take to appear before its node is restarted.
     * @details Tests shorten it; the host keeps `open_timeout`.
     * @param timeout The new timeout.
     */
    void set_open_timeout(std::chrono::milliseconds timeout);

    /**
     * @brief Take a slot for a client controller.
     * @details The pad gets the controller's own address when the client named it (`metadata.gamelink_identity`, see
     * `choose_address`), and Steam's name for it is set to the client's name before the pad appears.
     * @param id The gamepad IDs.
     * @param metadata The client's arrival metadata.
     * @param feedback_queue Queue for rumble and motion requests to the client.
     * @return 0 on success, -1 if the backend is unavailable or every slot is taken.
     */
    int alloc(const platf::gamepad_id_t &id, const platf::gamepad_arrival_t &metadata, platf::feedback_queue_t feedback_queue);

    /**
     * @brief Route a pad's feedback to a reconnected client.
     * @param id The gamepad IDs.
     * @param feedback_queue The new client's feedback queue.
     * @return 0 on success, -1 if the gamepad is not ours.
     */
    int rebind(const platf::gamepad_id_t &id, platf::feedback_queue_t feedback_queue);

    /**
     * @brief Map face buttons by label instead of by position.
     * @details When on, the client's A/B and X/Y are swapped before they reach the pad (see
     * `swap_face_buttons`). Applies to the next state update.
     * @param enabled `true` to swap.
     */
    void set_swap_face_buttons(bool enabled);

    /**
     * @brief Set the `gamepad` setting that picks each new controller's pad kind (see `kind_for`).
     * @param gamepad The setting; `auto` by default.
     */
    void set_gamepad_profile(std::string gamepad);

    /**
     * @brief Whether a global gamepad index belongs to this backend.
     * @param nr The global index.
     * @return `true` if it is ours.
     */
    bool has(int nr) const;

    /**
     * @brief Release a gamepad's slot; the worker unplugs the pad and disables its node.
     * @param nr The global index.
     */
    void free(int nr);

    /**
     * @brief Apply buttons, triggers and sticks.
     * @param nr The global index.
     * @param state The client state.
     */
    void update(int nr, const platf::gamepad_state_t &state);

    /**
     * @brief Apply a motion sample.
     * @param motion The sample.
     */
    void motion(const platf::gamepad_motion_t &motion);

    /**
     * @brief Apply a battery report.
     * @param battery The report.
     */
    void battery(const platf::gamepad_battery_t &battery);

    /**
     * @brief The slot a global index occupies.
     * @param nr The global index.
     * @return The slot, or nothing if the index is not ours.
     */
    std::optional<unsigned> slot_of(int nr) const;

    /**
     * @brief The host state held for a global index.
     * @param nr The global index.
     * @return The state, or nothing if the index is not ours.
     */
    std::optional<host_state_t> state_of(int nr) const;

    /**
     * @brief The Bluetooth address of a global index's pad.
     * @param nr The global index.
     * @return The address, or nothing if the index is not ours.
     */
    std::optional<address_t> address_of(int nr) const;

    /**
     * @brief Run one worker pass synchronously (tests use this instead of the worker thread).
     */
    void poll_once();

  private:
    /**
     * @brief One pad slot.
     */
    struct slot_t {
      bool active = false;  ///< Taken by a client controller.
      int global_index = -1;  ///< Owner's global gamepad index.
      std::uint8_t client_index = 0;  ///< Owner's client-relative index, for feedback.
      platf::feedback_queue_t feedback_queue;  ///< Owner's feedback queue.
      host_state_t state;  ///< Latest state from the client.
      bool enabled = false;  ///< Node enabled by us.
      bool open = false;  ///< HID collection open.
      bool restart = false;  ///< Node enabled but its pad is gone (unplugged, or it never appeared): turn it off and on before opening.
      std::chrono::steady_clock::time_point enabled_at;  ///< When the node was enabled or the slot taken; the open timeout runs from here.
      bool timeout_logged = false;  ///< Open timeout already logged.
      bool restart_logged = false;  ///< A restart for this owner already logged at info level.
      unsigned disable_failures = 0;  ///< Failed attempts to turn the pad off since it was last off.
      bool appeared = false;  ///< The pad opened since its node was last enabled.
      bool stuck = false;  ///< Windows neither starts nor stops the node; new controllers skip it until a disable works.
      std::optional<identity_t> identity;  ///< What the owner's client said about it, if anything.
      feedback_t last_feedback;  ///< Last feedback forwarded.
      std::uint32_t generation = 0;  ///< Bumped on every alloc and free, to spot stale worker results.
      std::chrono::steady_clock::time_point disable_retry_at;  ///< No new attempt to turn the pad off before this.
      address_choice_t address;  ///< The owner's pad address.
      std::string name;  ///< The owner's name from the client, for Steam; empty if none.
      std::optional<address_t> node_address;  ///< Address the node was last enabled with; nothing when not known.
    };

    /**
     * @brief The first free, working slot for a kind, else of the other kinds.
     * @param wanted The kind the controller should get.
     * @return The slot, or nothing if every node is taken, missing or stuck. The caller holds `mutex_`.
     */
    std::optional<unsigned> free_slot_locked(kind_e wanted);

    /**
     * @brief Give a slot to a controller.
     * @param slot The slot; the caller holds `mutex_`.
     * @param global_index The controller's global gamepad index.
     * @param client_index Its client-relative index.
     * @param feedback_queue Its client's feedback queue.
     * @param identity What its client said about it, if anything.
     */
    void take_slot_locked(unsigned slot, int global_index, std::uint8_t client_index, platf::feedback_queue_t feedback_queue, const std::optional<identity_t> &identity);

    /**
     * @brief Mark a slot whose pad does not come up even after a restart as stuck, and move its controller to another
     *        free slot.
     * @param slot The slot; the caller holds `mutex_`.
     * @return `true` if the controller moved; `false` if no other slot is free, and it stays.
     */
    bool move_stuck_locked(unsigned slot);

    /**
     * @brief Send a slot's state to its pad, reopening the pad if the send fails.
     * @param slot The slot; the caller holds `mutex_`.
     */
    void send_locked(unsigned slot);

    /**
     * @brief Run `poll_once()` every `poll_interval` until the backend stops.
     */
    void worker();

    std::unique_ptr<slot_ops_t> ops_;
    bool available_ = false;
    std::atomic<bool> swap_face_buttons_ {false};  ///< Swap A/B and X/Y on Switch Pro pads before sending state.
    std::string gamepad_profile_ {"auto"};  ///< The `gamepad` setting; guarded by `mutex_`.
    mutable std::mutex mutex_;
    std::chrono::milliseconds open_timeout_ {open_timeout};  ///< How long a pad may take to appear; guarded by `mutex_`.
    std::array<slot_t, slot_count> slots_ {};
    std::atomic<bool> stop_ {false};
    std::condition_variable wake_;
    std::thread thread_;
  };
}  // namespace gamelink::pad
