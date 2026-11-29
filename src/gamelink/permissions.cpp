/**
 * @file src/gamelink/permissions.cpp
 * @brief Definitions for reading and changing `gamelink_permissions.json` from the web UI.
 */
// standard includes
#include <algorithm>
#include <cctype>
#include <fstream>
#include <iterator>
#include <mutex>
#include <system_error>

// local includes
#include "src/gamelink/actions.h"
#include "src/gamelink/permissions.h"
#include "src/logging.h"

using namespace std::literals;

namespace gamelink::actions {
  namespace {
    /**
     * @brief Serialises read-modify-write cycles on permissions files.
     */
    std::mutex file_mutex;

    /**
     * @brief Whether file contents hold nothing but white space, as a new or emptied file does.
     *
     * @param contents File contents.
     * @return `true` for blank contents.
     */
    bool blank(std::string_view contents) {
      return std::ranges::all_of(contents, [](unsigned char c) {
        return std::isspace(c) != 0;
      });
    }

    /**
     * @brief Canonical form of a list of permission names: `["all"]`, or the known names once each in action order.
     *
     * @param names Names; unknown ones are dropped.
     * @return JSON array of names.
     */
    nlohmann::ordered_json canonical(const std::vector<std::string> &names) {
      if (std::ranges::find(names, "all"s) != names.end()) {
        return nlohmann::ordered_json::array({"all"});
      }
      mask_t mask = 0;
      for (const auto &name : names) {
        if (const auto action = parse_action(name)) {
          mask |= bit(*action);
        }
      }
      auto list = nlohmann::ordered_json::array();
      for (unsigned i = 0; i < static_cast<unsigned>(action_e::count); ++i) {
        if (mask & bit(static_cast<action_e>(i))) {
          list.push_back(std::string {action_name(static_cast<action_e>(i))});
        }
      }
      return list;
    }

    /**
     * @brief The string entries of a JSON value that should be a list of permission names.
     *
     * @param list JSON value.
     * @return Its strings; empty when it is not a list.
     */
    std::vector<std::string> strings_of(const nlohmann::ordered_json &list) {
      std::vector<std::string> names;
      if (list.is_array()) {
        for (const auto &entry : list) {
          if (entry.is_string()) {
            names.push_back(entry.get<std::string>());
          }
        }
      }
      return names;
    }

    /**
     * @brief Read a whole file.
     *
     * @param file File.
     * @return Its contents; empty when it is missing or unreadable.
     */
    std::string read_all(const std::filesystem::path &file) {
      std::ifstream in {file, std::ios::binary};
      return {std::istreambuf_iterator<char> {in}, std::istreambuf_iterator<char> {}};
    }
  }  // namespace

  std::optional<permission_change_t> parse_permission_change(std::string_view body, std::string &error) {
    const auto document = nlohmann::json::parse(body, nullptr, false);
    if (document.is_discarded() || !document.is_object()) {
      error = "The request is not a JSON object";
      return std::nullopt;
    }

    permission_change_t change;
    if (const auto client = document.find("client"); client != document.end() && !client->is_null()) {
      if (!client->is_string() || client->get<std::string>().empty()) {
        error = "client must be a non-empty string";
        return std::nullopt;
      }
      change.client = client->get<std::string>();
    }

    const auto remove = document.find("remove");
    if (remove != document.end() && !remove->is_boolean()) {
      error = "remove must be true or false";
      return std::nullopt;
    }
    if (remove != document.end() && remove->get<bool>()) {
      if (!change.client) {
        error = "Only a client's entry can be removed; the default list can only be emptied";
        return std::nullopt;
      }
      if (document.contains("permissions")) {
        error = "Send either permissions or remove, not both";
        return std::nullopt;
      }
      return change;
    }

    const auto permissions = document.find("permissions");
    if (permissions == document.end() || !permissions->is_array()) {
      error = "permissions must be a list of permission names";
      return std::nullopt;
    }
    std::vector<std::string> names;
    for (const auto &entry : *permissions) {
      if (!entry.is_string()) {
        error = "permissions must be a list of permission names";
        return std::nullopt;
      }
      auto name = entry.get<std::string>();
      if (name != "all"sv && !parse_action(name)) {
        error = "Unknown permission: "s + name;
        return std::nullopt;
      }
      names.push_back(std::move(name));
    }
    change.permissions = std::move(names);
    return change;
  }

  std::optional<std::string> edit_permissions(std::string_view contents, const permission_change_t &change, std::string &error) {
    if (change.client && change.client->empty()) {
      error = "client must be a non-empty string";
      return std::nullopt;
    }
    if (!change.client && !change.permissions) {
      error = "Only a client's entry can be removed; the default list can only be emptied";
      return std::nullopt;
    }
    if (change.permissions) {
      for (const auto &name : *change.permissions) {
        if (name != "all"sv && !parse_action(name)) {
          error = "Unknown permission: "s + name;
          return std::nullopt;
        }
      }
    }

    nlohmann::ordered_json document;
    if (blank(contents)) {
      document = {{"clients", nlohmann::ordered_json::object()}, {"default", nlohmann::ordered_json::array()}};
    } else {
      document = nlohmann::ordered_json::parse(contents, nullptr, false);
      const auto clients = document.is_object() ? document.find("clients") : document.end();
      if (document.is_discarded() || !document.is_object() || (clients != document.end() && !clients->is_object())) {
        error = std::string {permissions_file_name} + " is not valid; fix or delete it by hand first";
        return std::nullopt;
      }
    }

    if (!change.client) {
      document["default"] = canonical(*change.permissions);
    } else if (change.permissions) {
      document["clients"][*change.client] = canonical(*change.permissions);
    } else if (const auto clients = document.find("clients"); clients != document.end()) {
      clients->erase(*change.client);
    }
    return document.dump(2) + "\n";
  }

  nlohmann::json describe_permissions(std::string_view contents) {
    nlohmann::json available = nlohmann::json::array();
    for (unsigned i = 0; i < static_cast<unsigned>(action_e::count); ++i) {
      // Permissions every client has need no checkbox.
      if (!(granted_to_all & bit(static_cast<action_e>(i)))) {
        available.push_back(std::string {action_name(static_cast<action_e>(i))});
      }
    }
    nlohmann::json result {
      {"valid", true},
      {"available", std::move(available)},
      {"clients", nlohmann::json::object()},
      {"default", nlohmann::json::array()},
      {"warnings", nlohmann::json::array()},
    };
    if (blank(contents)) {
      return result;
    }

    std::vector<std::string> warnings;
    if (!parse_permissions(contents, warnings)) {
      result["valid"] = false;
      result["warnings"].push_back(std::string {permissions_file_name} + " is not valid JSON of the expected shape");
      return result;
    }
    for (const auto &message : warnings) {
      result["warnings"].push_back(message);
    }

    const auto document = nlohmann::ordered_json::parse(contents);
    if (const auto clients = document.find("clients"); clients != document.end()) {
      for (const auto &[key, list] : clients->items()) {
        result["clients"][key] = canonical(strings_of(list));
      }
    }
    if (const auto fallback = document.find("default"); fallback != document.end()) {
      result["default"] = canonical(strings_of(*fallback));
    }
    return result;
  }

  nlohmann::json read_permissions_file(const std::filesystem::path &file) {
    std::lock_guard lock {file_mutex};
    return describe_permissions(read_all(file));
  }

  bool change_permissions_file(const std::filesystem::path &file, const permission_change_t &change, std::string &error) {
    std::lock_guard lock {file_mutex};
    const auto contents = edit_permissions(read_all(file), change, error);
    if (!contents) {
      return false;
    }

    std::error_code ec;
    if (file.has_parent_path()) {
      std::filesystem::create_directories(file.parent_path(), ec);
    }
    auto temporary = file;
    temporary += ".tmp";
    {
      std::ofstream out {temporary, std::ios::binary | std::ios::trunc};
      out << *contents;
      out.close();
      if (!out) {
        error = "Could not write "s + temporary.string();
        std::filesystem::remove(temporary, ec);
        return false;
      }
    }
    std::filesystem::rename(temporary, file, ec);
    if (ec) {
      error = "Could not replace "s + file.string() + ": "s + ec.message();
      std::filesystem::remove(temporary, ec);
      return false;
    }

    const auto who = change.client ? "\""s + *change.client + "\""s : "the default"s;
    if (change.permissions) {
      BOOST_LOG(info) << "GameLink: web UI set the action permissions of "sv << who << " to "sv << canonical(*change.permissions).dump();
    } else {
      BOOST_LOG(info) << "GameLink: web UI removed the action permissions of "sv << who;
    }
    reload_permissions();
    return true;
  }
}  // namespace gamelink::actions
