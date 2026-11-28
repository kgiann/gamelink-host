/**
 * @file src/gamelink/steam.h
 * @brief Declarations for reading the local Steam library: VDF files, app manifests, artwork.
 */
#pragma once

// standard includes
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

/**
 * @brief The installed Steam library as Steam keeps it on disk, read without Steam credentials or the Web API.
 */
namespace gamelink::steam {
  /**
   * @brief One entry of a Valve KeyValues (VDF) text file: a key with a value or with child entries.
   */
  struct vdf_node_t {
    std::string key;  ///< Key, unescaped.
    std::string value;  ///< Value, unescaped; empty for a section.
    std::vector<vdf_node_t> children;  ///< Entries of a section, in file order.
    bool section = false;  ///< Whether this entry is a `{ ... }` section rather than a value.

    /**
     * @brief First child with a key, compared without regard to ASCII case as Steam does.
     *
     * @param name Key to look for.
     * @return The child, or null if there is none.
     */
    const vdf_node_t *find(std::string_view name) const;

    /**
     * @brief Value of a child that holds a value.
     *
     * @param name Key to look for.
     * @return The value, or an empty string if the child is missing or is a section.
     */
    std::string get(std::string_view name) const;
  };

  /**
   * @brief Parse a VDF text file such as `libraryfolders.vdf` or `appmanifest_<id>.acf`.
   *
   * Keys and values may be quoted (with `\\`, `\"`, `\n` and `\t` escapes) or bare; `//` starts a comment; bracketed
   * conditions after a value (`[$WIN32]`) are skipped.
   *
   * @param text File contents.
   * @return A section holding the top-level entries, or nothing if the text is not well formed.
   */
  std::optional<vdf_node_t> parse_vdf(std::string_view text);

  /**
   * @brief Parse an unsigned decimal number that fits 64 bits, with nothing else around it.
   *
   * @param text Text such as `1795853465`.
   * @return The number, or nothing.
   */
  std::optional<std::uint64_t> parse_number(std::string_view text);

  /**
   * @brief Parse a Steam app ID from a request argument.
   *
   * @param text Decimal text.
   * @return The app ID, or nothing if it is not a number from 1 to 4294967295.
   */
  std::optional<std::uint32_t> parse_app_id(std::string_view text);

  /**
   * @brief Library folders listed in `steamapps/libraryfolders.vdf`.
   *
   * Reads both the current layout (numbered sections with a `path`) and the old one (numbered keys whose value is
   * the path).
   *
   * @param vdf File contents.
   * @return Library paths, in file order; empty if the file is not valid.
   */
  std::vector<std::filesystem::path> parse_library_folders(std::string_view vdf);

  /**
   * @brief `StateFlags` bit: the app is fully installed.
   */
  constexpr std::uint32_t state_fully_installed = 4;

  /**
   * @brief `StateFlags` bits other than fully installed that mean Steam has work to do before the app runs.
   *
   * Update required (2), files missing (32) or corrupt (128), and the update, download, staging and validation bits
   * Steam sets while it works (256 upwards).
   */
  constexpr std::uint32_t state_needs_update = 2u | 32u | 128u | 0xFFFFFF00u;

  /**
   * @brief What an app manifest (`appmanifest_<id>.acf`) says about an app.
   */
  struct manifest_t {
    std::uint32_t id = 0;  ///< Steam app ID.
    std::string name;  ///< Name shown in Steam.
    std::string install_dir;  ///< Folder under `steamapps/common`.
    std::uint32_t state_flags = 0;  ///< `StateFlags`.
    std::uint64_t last_played = 0;  ///< `LastPlayed`, Unix seconds, 0 if never.
  };

  /**
   * @brief Parse an app manifest.
   *
   * @param acf File contents.
   * @return The manifest, or nothing if the file is not valid or has no app ID.
   */
  std::optional<manifest_t> parse_manifest(std::string_view acf);

  /**
   * @brief Whether an app is one of Steam's tools rather than a game: redistributables, runtimes, Proton.
   *
   * @param manifest App manifest.
   * @return `true` for apps the library leaves out.
   */
  bool is_tool(const manifest_t &manifest);

  /**
   * @brief Kinds of artwork Steam caches for an app.
   */
  enum class art_e : unsigned {
    portrait,  ///< 600x900 capsule, the cover shown in Steam's library grid.
    header,  ///< 460x215 header.
    hero,  ///< Wide background image of the app's page.
    logo,  ///< Transparent logo for the hero image.
    icon,  ///< 32x32 icon.
    count  ///< Number of kinds; not a kind.
  };

  /**
   * @brief Name of an artwork kind, as used in requests and in the library's `art` list.
   *
   * @param kind Kind.
   * @return Name such as `portrait`, or an empty string for art_e::count.
   */
  std::string_view art_name(art_e kind);

  /**
   * @brief Parse an artwork kind name.
   *
   * @param name Name, case-sensitive.
   * @return The kind, or nothing for an unknown name.
   */
  std::optional<art_e> parse_art(std::string_view name);

  /**
   * @brief Find an app's cached artwork of a kind under `appcache/librarycache`.
   *
   * Looks in the app's own folder (`<id>/<file>`), then in its hash subfolders (`<id>/<hash>/<file>`), then at the
   * old flat names (`<id>_<file>`). Only fixed file names are tried, so nothing from a request becomes a path.
   *
   * @param steam_root Steam installation folder.
   * @param app_id App ID.
   * @param kind Kind.
   * @return The image file, or nothing if Steam has none.
   */
  std::optional<std::filesystem::path> find_art(const std::filesystem::path &steam_root, std::uint32_t app_id, art_e kind);

  /**
   * @brief Media type of an image file from its extension.
   *
   * @param file Image file.
   * @return `image/jpeg`, `image/png` or `image/webp`; `application/octet-stream` for anything else.
   */
  std::string_view image_content_type(const std::filesystem::path &file);

  /**
   * @brief An installed game in the library.
   */
  struct game_t {
    std::uint32_t id = 0;  ///< Steam app ID.
    std::string name;  ///< Name shown in Steam.
    std::uint64_t last_played = 0;  ///< Unix seconds, 0 if never.
    bool needs_update = false;  ///< Whether Steam will update it before it starts.
    std::vector<art_e> art;  ///< Artwork kinds Steam has cached for it.
  };

  /**
   * @brief Read the installed games of every library of a Steam installation.
   *
   * A game counts when its manifest is valid, it is fully installed, its install folder exists and it is not a tool.
   * An app found in two libraries is listed once. Sorted by last played, newest first, then by name and app ID.
   *
   * @param steam_root Steam installation folder; its own `steamapps` is always read.
   * @return Games.
   */
  std::vector<game_t> scan_library(const std::filesystem::path &steam_root);

  /**
   * @brief Find one installed game.
   *
   * @param games Library, from scan_library().
   * @param app_id App ID.
   * @return The game, or null if it is not in the library.
   */
  const game_t *find_game(const std::vector<game_t> &games, std::uint32_t app_id);

  /**
   * @brief Comma-separated names of artwork kinds.
   *
   * @param kinds Kinds.
   * @return Names such as `portrait,header`, or an empty string.
   */
  std::string art_list(const std::vector<art_e> &kinds);

  /**
   * @brief Steam URL that starts an app.
   *
   * @param app_id App ID.
   * @return `steam://rungameid/<id>`.
   */
  std::string launch_url(std::uint32_t app_id);

  /**
   * @brief Steam URL that shows an app's page in the Steam library.
   *
   * @param app_id App ID.
   * @return `steam://nav/games/details/<id>`.
   */
  std::string details_url(std::uint32_t app_id);
}  // namespace gamelink::steam
