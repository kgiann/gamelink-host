/**
 * @file src/gamelink/pad_identity.h
 * @brief GameLink pad identity: which physical controller each client controller is, so Steam keeps one identity per
 *        controller.
 *
 * @details The GameLink client sends `GET /gamelink/pads` with a table of its controllers before it reports them:
 * for each controller number a stable id, the user's name for it, its type and, when the Apple TV knows it, the
 * controller's real Bluetooth address. The host gives each GameLink pad that address (or one derived from the id),
 * so Steam, which keys a controller's settings and name on the address (`NSP<address>` for a Switch Pro), sees the
 * same physical controller it already knows, whichever device node it lands on. Without a table entry a pad keeps
 * its node's address.
 */
#pragma once

// standard includes
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// local includes
#include "src/gamelink/pad/pad.h"

namespace gamelink::pad {
  inline constexpr std::size_t max_name_length = 40;  ///< Characters (code points) of a controller name the host keeps.
  inline constexpr std::size_t max_table_size = 16;  ///< Entries a pad table may have.
  inline constexpr std::size_t max_encoded_table_size = 16 * 1024;  ///< Longest `pads` argument the host reads.

  /**
   * @brief What the client says about one of its controllers.
   */
  struct identity_t {
    std::string id;  ///< Stable per physical controller, made by the client.
    std::string name;  ///< The user's name for it, trimmed, at most `max_name_length` characters; may be empty.
    std::uint8_t type = 0;  ///< `LI_CTYPE_*`, informational.
    std::optional<address_t> address;  ///< The controller's real Bluetooth address, when the client knows it.

    /**
     * @brief Compare two identities field by field.
     * @param other The identity to compare with.
     * @return `true` when every field matches.
     */
    bool operator==(const identity_t &other) const = default;
  };

  using identity_table_t = std::map<std::uint8_t, identity_t>;  ///< Controller number (0-15) to identity.

  /**
   * @brief Parse a Bluetooth address written as six colon-separated hex bytes.
   * @param text Text such as `02:1A:2B:3C:4D:5E` (either case).
   * @return The address, most significant byte first, or nothing if the text is not one.
   */
  std::optional<address_t> parse_address(std::string_view text);

  /**
   * @brief Write an address as six colon-separated upper-case hex bytes.
   * @param address The address.
   * @return Text such as `02:1A:2B:3C:4D:5E`.
   */
  std::string format_address(const address_t &address);

  /**
   * @brief Decode base64url (RFC 4648 section 5), with or without padding.
   * @param text The encoded text.
   * @return The bytes, or nothing if the text is not valid base64url.
   */
  std::optional<std::string> base64url_decode(std::string_view text);

  /**
   * @brief Clean up a controller name for display and for Steam's files.
   * @details Trims white space, drops control characters, turns `"` into `'` and drops `\` (Steam's controller files
   * hold the name in a quoted string), and keeps at most `max_name_length` characters. Invalid UTF-8 gives an empty
   * name.
   * @param name The name as the client sent it.
   * @return The cleaned name.
   */
  std::string clean_name(std::string_view name);

  /**
   * @brief Parse the `pads` argument of `/gamelink/pads`: base64url (no padding) of a JSON array.
   *
   * @details Each element is an object with `index` (0-15), `id` (non-empty string), and optionally `name`, `type`
   * and `address`. Unknown fields are ignored. An element with a missing or bad `index` or `id`, or an index that
   * came before, is skipped; a bad `address` is dropped and the rest of the entry kept.
   * @param encoded The argument.
   * @param error Receives why the table was refused, if it was.
   * @return The table, or nothing if the argument is not base64url of a JSON array.
   */
  std::optional<identity_table_t> parse_identity_table(std::string_view encoded, std::string *error = nullptr);

  /**
   * @brief A stable address for a controller id: `0x02` (locally administered, unicast), then the first five bytes
   *        of SHA-256("gamelink-pad:" + id).
   * @param id The controller id.
   * @return The address.
   */
  address_t address_from_id(std::string_view id);

  /**
   * @brief Where a pad's address came from.
   */
  enum class address_source_e {
    client,  ///< The controller's real address, from the client.
    id,  ///< Derived from the client's controller id.
    node,  ///< The device node's default address.
  };

  /**
   * @brief Name of an address source for logs.
   * @param source The source.
   * @return The name.
   */
  const char *address_source_name(address_source_e source);

  /**
   * @brief A pad's address and where it came from.
   */
  struct address_choice_t {
    address_t address;  ///< The address.
    address_source_e source = address_source_e::node;  ///< Where it came from.
  };

  /**
   * @brief Pick a pad's address: the client's address, else one derived from the id, else the node's.
   * @details A choice that another active pad already has falls back to the next one, so two pads never share an
   * address.
   * @param identity The controller's identity, if the client sent one.
   * @param node The pad's device node.
   * @param in_use Addresses of the other active pads.
   * @return The address.
   */
  address_choice_t choose_address(const std::optional<identity_t> &identity, unsigned node, const std::vector<address_t> &in_use);

  /**
   * @brief The id Steam files a controller's settings under: `NSP` plus the address for a Switch Pro, `DS` plus the
   *        address for a DualSense, lower-case hex.
   * @param kind The pad kind.
   * @param address The pad's address.
   * @return The id, or an empty string for an Xbox pad, which Steam files by model rather than by address.
   */
  std::string steam_controller_id(kind_e kind, const address_t &address);

  /**
   * @brief Result of `set_steam_controller_name`.
   */
  struct name_edit_t {
    /**
     * @brief What the edit did.
     */
    enum class result_e {
      unchanged,  ///< The file already has the name.
      changed,  ///< `text` is the new file.
      invalid,  ///< The file is not a controller preferences file; leave it alone.
    };

    result_e result = result_e::unchanged;  ///< What the edit did.
    std::string text;  ///< The new file when `result` is `changed`.
  };

  /**
   * @brief Set `"name"` in a Steam controller preferences file (`preferences_<id>.vdf`), keeping everything else.
   * @details The file holds one section (`"ControllerPersonalization"`); only its top-level `"name"` value changes,
   * or is added after the opening brace if missing. An empty file becomes a new one with only the name.
   * @param text The file, possibly empty.
   * @param name The name, already cleaned with `clean_name`.
   * @return The edit.
   */
  name_edit_t set_steam_controller_name(std::string_view text, std::string_view name);

  /**
   * @brief Steam's controller settings folder for an account,
   *        `<Steam>/steamapps/common/Steam Controller Configs/<account>/config`.
   * @param steam_root The Steam folder.
   * @param active_user The account logged in to Steam, 0 if not known.
   * @return The active user's folder if it exists, else the only account folder there is, else an empty path.
   */
  std::filesystem::path steam_controller_config_folder(const std::filesystem::path &steam_root, std::uint32_t active_user);

  /**
   * @brief What `write_steam_controller_name` did.
   */
  enum class steam_name_result_e {
    written,  ///< The file now has the name.
    unchanged,  ///< The file already had it.
    no_id,  ///< The pad kind is filed by model (Xbox); nothing to write.
    invalid,  ///< The file is not a controller preferences file; left alone.
    failed,  ///< The file could not be read or written.
  };

  /**
   * @brief Set Steam's name for a controller: `"name"` in `<folder>/preferences_<id>.vdf`, keeping every other key.
   * @details Creates the file if it does not exist. Writes a temporary file and renames it over the old one, so Steam
   * never reads half a file.
   * @param folder Steam's controller settings folder (see `steam_controller_config_folder`).
   * @param kind The pad kind.
   * @param address The pad's address.
   * @param name The name, already cleaned with `clean_name`; not empty.
   * @return What it did.
   */
  steam_name_result_e write_steam_controller_name(const std::filesystem::path &folder, kind_e kind, const address_t &address, std::string_view name);

  /**
   * @brief The pad tables of the streaming sessions, keyed by the session's input id (the client's certificate).
   */
  class identity_store_t {
  public:
    /**
     * @brief Replace a session's table.
     * @param session The session's input id.
     * @param table The table.
     */
    void set(const std::string &session, identity_table_t table);

    /**
     * @brief Look up a controller.
     * @param session The session's input id.
     * @param index The controller number.
     * @return Its identity, or nothing if the session has no entry for it.
     */
    std::optional<identity_t> find(std::string_view session, std::uint8_t index) const;

    /**
     * @brief Forget a session's table.
     * @param session The session's input id.
     */
    void clear(std::string_view session);

  private:
    mutable std::mutex mutex_;
    std::map<std::string, identity_table_t, std::less<>> tables_;
  };

  /**
   * @brief The host's pad tables.
   * @return The store.
   */
  identity_store_t &identities();
}  // namespace gamelink::pad
