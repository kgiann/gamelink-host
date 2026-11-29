/**
 * @file src/gamelink/pointer.h
 * @brief Declarations for GameLink mouse mode: a client asks for its stream's mouse input and a visible cursor.
 */
#pragma once

// standard includes
#include <atomic>
#include <cstddef>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <string_view>

namespace gamelink::pointer {
  /**
   * @brief Outcome of a mouse mode request.
   */
  enum class result_e {
    on,  ///< Mouse mode is on for the client's streams.
    off,  ///< Mouse mode is off for the client's streams.
    none,  ///< The client has no running stream; nothing changed.
  };

  /**
   * @brief Name of a result as sent to the client (`on`, `off`, `none`).
   *
   * @param result Result.
   * @return Its name.
   */
  std::string_view result_name(result_e result);

  /**
   * @brief Which streams have mouse mode on, by client certificate.
   *
   * Mouse mode belongs to a client's streams: a request applies only while the client streams, a new stream of the
   * client starts with it off, and it ends when the client's last stream ends (including streams ended by take_over).
   * The cursor is shown while any streaming client has it on. The listener hears every change of that, except the one
   * when the last stream of all ends: the stream shell then restores the cursor by itself.
   */
  class registry_t {
  public:
    /**
     * @brief Called with the new cursor visibility, under the registry's lock so calls arrive in order.
     */
    using listener_t = std::function<void(bool visible)>;

    /**
     * @brief Set the listener; replaces the previous one.
     *
     * @param listener Listener, or an empty function for none.
     */
    void set_listener(listener_t listener);

    /**
     * @brief A stream of a client started. Mouse mode starts off for the client.
     *
     * @param cert Client certificate (the stream's input session key).
     */
    void stream_started(const std::string &cert);

    /**
     * @brief A stream of a client ended. Mouse mode ends with the client's last stream.
     *
     * @param cert Client certificate.
     */
    void stream_stopped(const std::string &cert);

    /**
     * @brief Turn mouse mode on or off for a client's streams.
     *
     * @param cert Client certificate the request came with.
     * @param on Whether to turn it on.
     * @return The new state, or `none` if the client has no running stream.
     */
    result_e request(const std::string &cert, bool on);

    /**
     * @brief Whether a stream's mouse input is accepted although mouse input is disabled in the configuration.
     *
     * @param cert Client certificate (the stream's input session key).
     * @return `true` while mouse mode is on for that client.
     */
    bool accepts(std::string_view cert);

    /**
     * @brief Whether the cursor should be visible: some streaming client has mouse mode on.
     *
     * @return `true` if the cursor is shown.
     */
    bool visible();

    /**
     * @brief Forget every stream and turn mouse mode off, without telling the listener.
     */
    void reset();

  private:
    /**
     * @brief State of one client.
     */
    struct entry_t {
      std::size_t streams = 0;  ///< Running streams of the client.
      bool on = false;  ///< Whether mouse mode is on.
    };

    /**
     * @brief Count clients with mouse mode on and tell the listener if the cursor visibility changed.
     *
     * @param was_visible Visibility before the change.
     */
    void changed(bool was_visible);

    std::mutex mutex_;  ///< Guards everything below.
    std::map<std::string, entry_t, std::less<>> clients_;  ///< State by client certificate.
    std::size_t streams_ = 0;  ///< Running streams of all clients.
    std::atomic<std::size_t> on_count_ {0};  ///< Clients with mouse mode on; lets accepts() skip the lock when 0.
    listener_t listener_;  ///< Visibility listener.
  };

  /**
   * @brief The host's registry. Its listener shows or hides the cursor through the stream shell.
   *
   * @return Registry.
   */
  registry_t &registry();

  /**
   * @brief Whether a stream's mouse input is accepted although `mouse = disabled`: mouse mode is on for its client.
   *
   * @param cert Client certificate (the stream's input session key).
   * @return `true` while the client has mouse mode on.
   */
  bool accepts(std::string_view cert);
}  // namespace gamelink::pointer
