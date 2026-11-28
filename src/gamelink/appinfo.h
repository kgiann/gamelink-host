/**
 * @file src/gamelink/appinfo.h
 * @brief Declarations for reading logo positions from Steam's binary app info cache, `appcache/appinfo.vdf`.
 */
#pragma once

// standard includes
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// local includes
#include "src/gamelink/steam.h"

namespace gamelink::steam {
  /**
   * @brief `appinfo.vdf` version 28: per-app binary checksum, keys stored inline.
   */
  constexpr std::uint32_t appinfo_magic_v28 = 0x07564428;

  /**
   * @brief `appinfo.vdf` version 29: like version 28, with keys stored as indices into a string table at the end.
   */
  constexpr std::uint32_t appinfo_magic_v29 = 0x07564429;

  /**
   * @brief Where Steam places an app's logo on its hero image (`common > library_assets > logo_position`).
   *
   * Values are kept as Steam stores them, numbers as decimal text.
   */
  struct logo_position_t {
    std::string pinned;  ///< `pinned_position`, such as `BottomLeft`, `UpperLeft` or `CenterCenter`.
    std::string width_pct;  ///< `width_pct`, the logo box width in percent of the hero width; may be empty.
    std::string height_pct;  ///< `height_pct`, the logo box height in percent of the hero height; may be empty.
  };

  /**
   * @brief Logo positions by app ID.
   */
  using logo_positions_t = std::map<std::uint32_t, logo_position_t>;

  /**
   * @brief Parse one binary KeyValues section, the format of each app's data in `appinfo.vdf`.
   *
   * Strings, 32-bit integers, floats, pointers, colours and 64-bit integers become text values; nested sections are
   * read up to a fixed depth. Wide strings and unknown types fail.
   *
   * @param data Bytes of the section's entries, up to and including its end marker.
   * @param strings Key names for a version 29 file, indexed by the 32-bit key that each entry stores; null when keys are
   * stored inline as null-terminated text (version 28).
   * @return The entries, as a section, or nothing if the data is not well formed.
   */
  std::optional<vdf_node_t> parse_binary_vdf(std::string_view data, const std::vector<std::string> *strings);

  /**
   * @brief Read every app's logo position from the contents of `appinfo.vdf`.
   *
   * Only versions 28 and 29 are read. An app whose data cannot be read, or that has no `pinned_position`, is left out.
   *
   * @param data File contents.
   * @return Logo positions, or nothing if the file has another version or its layout is broken (such as a file that
   * ends early).
   */
  std::optional<logo_positions_t> parse_appinfo_logo_positions(std::string_view data);

  /**
   * @brief Logo positions from a Steam installation's `appcache/appinfo.vdf`, parsed once and kept until the file changes.
   *
   * The file is read again when its size or modification time changes, or when another Steam folder is asked for. A
   * file that cannot be read or parsed gives an empty result, which is also kept until the file changes.
   *
   * @param steam_root Steam installation folder.
   * @return Logo positions; never null.
   */
  std::shared_ptr<const logo_positions_t> cached_logo_positions(const std::filesystem::path &steam_root);
}  // namespace gamelink::steam
