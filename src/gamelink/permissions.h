/**
 * @file src/gamelink/permissions.h
 * @brief Declarations for reading and changing `gamelink_permissions.json` from the web UI.
 */
#pragma once

// standard includes
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// lib includes
#include <nlohmann/json.hpp>

namespace gamelink::actions {
  /**
   * @brief One change to the permissions file, as sent by the web UI.
   */
  struct permission_change_t {
    std::optional<std::string> client;  ///< Client entry (a name or UUID) to change; nothing for the `default` list.
    std::optional<std::vector<std::string>> permissions;  ///< New permission names; nothing removes the client's entry.
  };

  /**
   * @brief Parse a web UI request body into a change.
   *
   * The body is a JSON object: `{"client": "<name>", "permissions": [...]}` sets a client's entry,
   * `{"client": "<name>", "remove": true}` removes it (the client then gets the default), and
   * `{"permissions": [...]}` without `client` sets the default. Every name must be a known permission or `all`.
   *
   * @param body Request body.
   * @param error Receives the reason when the body is refused.
   * @return The change, or nothing when the body is refused.
   */
  std::optional<permission_change_t> parse_permission_change(std::string_view body, std::string &error);

  /**
   * @brief Apply a change to the contents of a permissions file.
   *
   * Only the changed entry is touched: other clients (paired or not), unknown keys and the order of the file are kept.
   * A list holding `all` is written as `["all"]`; other lists are written without duplicates, in permission order.
   * Empty contents start a new file with an empty `default`, so a fresh install allows nothing until granted.
   *
   * @param contents Current file contents; empty for a missing file.
   * @param change Change to apply.
   * @param error Receives the reason when the change is refused.
   * @return The new contents, or nothing when the change or the current contents are not valid.
   */
  std::optional<std::string> edit_permissions(std::string_view contents, const permission_change_t &change, std::string &error);

  /**
   * @brief Describe the contents of a permissions file for the web UI.
   *
   * @param contents File contents; empty for a missing file.
   * @return JSON with `valid`, `available` (every permission name, in order), `clients` (entry key to its known
   *         permission names, `["all"]` for all), `default` and `warnings`.
   */
  nlohmann::json describe_permissions(std::string_view contents);

  /**
   * @brief Describe a permissions file for the web UI.
   *
   * @param file Permissions file, which need not exist.
   * @return As describe_permissions().
   */
  nlohmann::json read_permissions_file(const std::filesystem::path &file);

  /**
   * @brief Apply a change to a permissions file, replace it atomically and make the host re-read it.
   *
   * @param file Permissions file, which need not exist.
   * @param change Change to apply.
   * @param error Receives the reason when nothing was written.
   * @return `true` when the file was written.
   */
  bool change_permissions_file(const std::filesystem::path &file, const permission_change_t &change, std::string &error);
}  // namespace gamelink::actions
