/**
 * @file src/gamelink/steam.cpp
 * @brief Definitions for reading the local Steam library: VDF files, app manifests, artwork.
 */
// standard includes
#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <fstream>
#include <iterator>
#include <limits>
#include <set>
#include <system_error>

// local includes
#include "src/gamelink/steam.h"

using namespace std::literals;

namespace gamelink::steam {
  namespace {
    /**
     * @brief Largest file the library reads (manifests and `libraryfolders.vdf` are a few kilobytes).
     */
    constexpr std::uintmax_t max_vdf_size = 4 * 1024 * 1024;

    /**
     * @brief Names of the artwork kinds, in art_e order.
     */
    constexpr std::array<std::string_view, static_cast<std::size_t>(art_e::count)> art_names {
      "portrait"sv,
      "header"sv,
      "hero"sv,
      "logo"sv,
      "icon"sv,
    };

    /**
     * @brief Image extensions Steam uses in its library cache, in the order they are tried.
     */
    constexpr std::array image_extensions {".jpg"sv, ".png"sv, ".webp"sv};

    /**
     * @brief Steam's tools that are not games: redistributables and runtimes.
     */
    constexpr std::array tool_ids {
      228980u,  // Steamworks Common Redistributables
      1070560u,  // Steam Linux Runtime 1.0 (scout)
      1391110u,  // Steam Linux Runtime 2.0 (soldier)
      1628350u,  // Steam Linux Runtime 3.0 (sniper)
      1493710u,  // Proton Experimental
      1826330u,  // Proton EasyAntiCheat Runtime
      1161040u,  // Proton BattlEye Runtime
    };

    /**
     * @brief Lower-case a string (ASCII only).
     *
     * @param text Text.
     * @return Lower-case copy.
     */
    std::string lower(std::string_view text) {
      std::string result {text};
      std::ranges::transform(result, result.begin(), [](unsigned char ch) {
        return (char) std::tolower(ch);
      });
      return result;
    }

    /**
     * @brief Compare two strings without regard to ASCII case.
     *
     * @param a First string.
     * @param b Second string.
     * @return `true` if they are equal apart from case.
     */
    bool equal_nocase(std::string_view a, std::string_view b) {
      return a.size() == b.size() && std::ranges::equal(a, b, [](unsigned char x, unsigned char y) {
               return std::tolower(x) == std::tolower(y);
             });
    }

    /**
     * @brief A path from UTF-8 text, as Steam writes its files.
     *
     * @param text UTF-8 path.
     * @return The path.
     */
    std::filesystem::path utf8_path(std::string_view text) {
      return std::filesystem::path {std::u8string {text.begin(), text.end()}};
    }

    /**
     * @brief Read a small text file.
     *
     * @param file File.
     * @return Its contents, or nothing if it is missing, unreadable or too large.
     */
    std::optional<std::string> read_text(const std::filesystem::path &file) {
      std::error_code ec;
      const auto size = std::filesystem::file_size(file, ec);
      if (ec || size > max_vdf_size) {
        return std::nullopt;
      }
      std::ifstream in {file, std::ios::binary};
      if (!in) {
        return std::nullopt;
      }
      return std::string {std::istreambuf_iterator<char> {in}, std::istreambuf_iterator<char> {}};
    }

    /**
     * @brief Tokenizer and recursive-descent parser for VDF text.
     */
    class vdf_parser_t {
    public:
      /**
       * @brief Create a parser over some text.
       *
       * @param text Text to parse; must outlive the parser.
       */
      explicit vdf_parser_t(std::string_view text):
          text_ {text} {
      }

      /**
       * @brief Parse the whole text.
       *
       * @return The top-level entries, or nothing on a syntax error.
       */
      std::optional<vdf_node_t> parse() {
        vdf_node_t root;
        root.section = true;
        if (!entries(root, false)) {
          return std::nullopt;
        }
        return root;
      }

    private:
      /**
       * @brief Kinds of token.
       */
      enum class token_e {
        end,  ///< End of the text.
        string,  ///< A quoted or bare string.
        open,  ///< `{`.
        close,  ///< `}`.
        error,  ///< An unterminated string.
      };

      /**
       * @brief Skip whitespace and `//` comments.
       */
      void skip_space() {
        while (pos_ < text_.size()) {
          const auto ch = (unsigned char) text_[pos_];
          if (std::isspace(ch)) {
            ++pos_;
          } else if (text_.substr(pos_, 2) == "//"sv) {
            const auto newline = text_.find('\n', pos_);
            pos_ = newline == std::string_view::npos ? text_.size() : newline + 1;
          } else {
            break;
          }
        }
      }

      /**
       * @brief Read the next token.
       *
       * @param value Receives the string of a string token.
       * @return The token's kind.
       */
      token_e next(std::string &value) {
        skip_space();
        if (pos_ >= text_.size()) {
          return token_e::end;
        }
        const char ch = text_[pos_];
        if (ch == '{') {
          ++pos_;
          return token_e::open;
        }
        if (ch == '}') {
          ++pos_;
          return token_e::close;
        }
        value.clear();
        if (ch == '"') {
          ++pos_;
          while (pos_ < text_.size() && text_[pos_] != '"') {
            char c = text_[pos_++];
            if (c == '\\' && pos_ < text_.size()) {
              const char escaped = text_[pos_++];
              c = escaped == 'n' ? '\n' : escaped == 't' ? '\t' :
                                                           escaped;
            }
            value += c;
          }
          if (pos_ >= text_.size()) {
            return token_e::error;
          }
          ++pos_;
          return token_e::string;
        }
        while (pos_ < text_.size()) {
          const char c = text_[pos_];
          if (std::isspace((unsigned char) c) || c == '{' || c == '}' || c == '"') {
            break;
          }
          value += c;
          ++pos_;
        }
        return token_e::string;
      }

      /**
       * @brief Skip a `[$CONDITION]` after a value, if there is one.
       */
      void skip_condition() {
        skip_space();
        if (pos_ < text_.size() && text_[pos_] == '[') {
          const auto end = text_.find(']', pos_);
          pos_ = end == std::string_view::npos ? text_.size() : end + 1;
        }
      }

      /**
       * @brief Parse entries into a section until its closing brace or the end of the text.
       *
       * @param parent Section receiving the entries.
       * @param nested Whether a closing brace ends it (else the end of the text does).
       * @return `false` on a syntax error.
       */
      bool entries(vdf_node_t &parent, bool nested) {
        if (++depth_ > max_depth) {
          return false;
        }
        std::string key;
        for (;;) {
          switch (next(key)) {
            case token_e::end:
              --depth_;
              return !nested;
            case token_e::close:
              --depth_;
              return nested;
            case token_e::open:
            case token_e::error:
              return false;
            case token_e::string:
              break;
          }
          skip_condition();
          vdf_node_t node;
          node.key = key;
          std::string value;
          switch (next(value)) {
            case token_e::string:
              node.value = std::move(value);
              skip_condition();
              break;
            case token_e::open:
              node.section = true;
              if (!entries(node, true)) {
                return false;
              }
              break;
            case token_e::end:
            case token_e::close:
            case token_e::error:
              return false;
          }
          parent.children.push_back(std::move(node));
        }
      }

      static constexpr int max_depth = 64;  ///< Deepest nesting accepted.
      std::string_view text_;  ///< Text being parsed.
      std::size_t pos_ = 0;  ///< Read position.
      int depth_ = 0;  ///< Current nesting.
    };

    /**
     * @brief Whether a file name is the hashed icon Steam keeps in an app's cache folder: 40 hex digits and `.jpg`.
     *
     * @param name File name.
     * @return `true` for the icon.
     */
    bool is_icon_name(std::string_view name) {
      if (name.size() != 44 || !name.ends_with(".jpg"sv)) {
        return false;
      }
      return std::ranges::all_of(name.substr(0, 40), [](unsigned char ch) {
        return std::isxdigit(ch) != 0;
      });
    }

    /**
     * @brief File stems Steam uses for an artwork kind, best first.
     *
     * @param kind Kind.
     * @return Stems without extension.
     */
    std::vector<std::string_view> art_stems(art_e kind) {
      switch (kind) {
        case art_e::portrait:
          return {"library_600x900_2x"sv, "library_600x900"sv, "library_capsule"sv};
        case art_e::header:
          return {"header"sv, "library_header"sv};
        case art_e::hero:
          return {"library_hero"sv};
        case art_e::logo:
          return {"logo"sv};
        case art_e::icon:
        case art_e::count:
          break;
      }
      return {};
    }

    /**
     * @brief Whether a regular file exists.
     *
     * @param file File.
     * @return `true` if it does.
     */
    bool is_file(const std::filesystem::path &file) {
      std::error_code ec;
      return std::filesystem::is_regular_file(file, ec);
    }
  }  // namespace

  const vdf_node_t *vdf_node_t::find(std::string_view name) const {
    for (const auto &child : children) {
      if (equal_nocase(child.key, name)) {
        return &child;
      }
    }
    return nullptr;
  }

  std::string vdf_node_t::get(std::string_view name) const {
    const auto *child = find(name);
    return child && !child->section ? child->value : std::string {};
  }

  std::optional<vdf_node_t> parse_vdf(std::string_view text) {
    // A UTF-8 byte order mark is not part of the first key.
    if (text.starts_with("\xEF\xBB\xBF"sv)) {
      text.remove_prefix(3);
    }
    return vdf_parser_t {text}.parse();
  }

  std::optional<std::uint64_t> parse_number(std::string_view text) {
    std::uint64_t value = 0;
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (text.empty() || ec != std::errc {} || end != text.data() + text.size()) {
      return std::nullopt;
    }
    return value;
  }

  std::optional<std::uint32_t> parse_app_id(std::string_view text) {
    const auto value = parse_number(text);
    if (!value || *value == 0 || *value > std::numeric_limits<std::uint32_t>::max()) {
      return std::nullopt;
    }
    return static_cast<std::uint32_t>(*value);
  }

  std::vector<std::filesystem::path> parse_library_folders(std::string_view vdf) {
    std::vector<std::filesystem::path> result;
    const auto document = parse_vdf(vdf);
    if (!document) {
      return result;
    }
    const auto *folders = document->find("libraryfolders"sv);
    if (!folders) {
      folders = document->find("LibraryFolders"sv);
    }
    if (!folders || !folders->section) {
      return result;
    }
    for (const auto &entry : folders->children) {
      if (!parse_number(entry.key)) {
        continue;  // contentstatsid and similar
      }
      const auto path = entry.section ? entry.get("path"sv) : entry.value;
      if (!path.empty()) {
        result.push_back(utf8_path(path));
      }
    }
    return result;
  }

  std::optional<manifest_t> parse_manifest(std::string_view acf) {
    const auto document = parse_vdf(acf);
    if (!document) {
      return std::nullopt;
    }
    const auto *state = document->find("AppState"sv);
    if (!state || !state->section) {
      return std::nullopt;
    }
    const auto id = parse_app_id(state->get("appid"sv));
    if (!id) {
      return std::nullopt;
    }
    manifest_t manifest;
    manifest.id = *id;
    manifest.name = state->get("name"sv);
    manifest.install_dir = state->get("installdir"sv);
    manifest.state_flags = static_cast<std::uint32_t>(parse_number(state->get("StateFlags"sv)).value_or(0));
    manifest.last_played = parse_number(state->get("LastPlayed"sv)).value_or(0);
    return manifest;
  }

  bool is_tool(const manifest_t &manifest) {
    if (std::ranges::find(tool_ids, manifest.id) != tool_ids.end()) {
      return true;
    }
    const auto name = lower(manifest.name);
    return name.starts_with("proton "sv) || name == "proton experimental"sv || name.starts_with("steam linux runtime"sv) ||
           name.starts_with("steamworks common redistributables"sv) || name.starts_with("steamvr"sv);
  }

  std::string_view art_name(art_e kind) {
    const auto index = static_cast<std::size_t>(kind);
    return index < art_names.size() ? art_names[index] : ""sv;
  }

  std::optional<art_e> parse_art(std::string_view name) {
    for (std::size_t i = 0; i < art_names.size(); ++i) {
      if (art_names[i] == name) {
        return static_cast<art_e>(i);
      }
    }
    return std::nullopt;
  }

  std::optional<std::filesystem::path> find_art(const std::filesystem::path &steam_root, std::uint32_t app_id, art_e kind) {
    if (app_id == 0 || kind == art_e::count) {
      return std::nullopt;
    }
    const auto cache = steam_root / "appcache" / "librarycache";
    const auto id = std::to_string(app_id);
    const auto folder = cache / id;
    std::error_code ec;

    std::vector<std::filesystem::path> subfolders;
    if (std::filesystem::is_directory(folder, ec)) {
      for (const auto &entry : std::filesystem::directory_iterator {folder, ec}) {
        if (entry.is_directory(ec)) {
          subfolders.push_back(entry.path());
        }
      }
      // Hash folder names are arbitrary; sort for a stable choice.
      std::ranges::sort(subfolders);
    }

    if (kind == art_e::icon) {
      std::vector<std::filesystem::path> icons;
      if (std::filesystem::is_directory(folder, ec)) {
        for (const auto &entry : std::filesystem::directory_iterator {folder, ec}) {
          if (entry.is_regular_file(ec) && is_icon_name(entry.path().filename().string())) {
            icons.push_back(entry.path());
          }
        }
      }
      if (!icons.empty()) {
        return *std::ranges::min_element(icons);
      }
      if (const auto legacy = cache / (id + "_icon.jpg"); is_file(legacy)) {
        return legacy;
      }
      return std::nullopt;
    }

    for (const auto stem : art_stems(kind)) {
      for (const auto extension : image_extensions) {
        const auto name = std::string {stem} + std::string {extension};
        if (const auto flat = folder / name; is_file(flat)) {
          return flat;
        }
        for (const auto &subfolder : subfolders) {
          if (const auto hashed = subfolder / name; is_file(hashed)) {
            return hashed;
          }
        }
        if (const auto legacy = cache / (id + '_' + name); is_file(legacy)) {
          return legacy;
        }
      }
    }
    return std::nullopt;
  }

  std::string_view image_content_type(const std::filesystem::path &file) {
    const auto extension = lower(file.extension().string());
    if (extension == ".jpg"sv || extension == ".jpeg"sv) {
      return "image/jpeg"sv;
    }
    if (extension == ".png"sv) {
      return "image/png"sv;
    }
    if (extension == ".webp"sv) {
      return "image/webp"sv;
    }
    return "application/octet-stream"sv;
  }

  std::vector<game_t> scan_library(const std::filesystem::path &steam_root) {
    std::vector<std::filesystem::path> libraries {steam_root};
    if (const auto folders = read_text(steam_root / "steamapps" / "libraryfolders.vdf")) {
      for (auto &path : parse_library_folders(*folders)) {
        libraries.push_back(std::move(path));
      }
    }

    std::vector<game_t> games;
    std::set<std::string> seen_libraries;
    std::set<std::uint32_t> seen_apps;
    for (const auto &library : libraries) {
      // The Steam folder is usually listed again in libraryfolders.vdf, with other slashes or case.
      auto key = lower(library.lexically_normal().generic_string());
      while (key.size() > 1 && key.ends_with('/')) {
        key.pop_back();
      }
      if (!seen_libraries.insert(key).second) {
        continue;
      }

      const auto apps = library / "steamapps";
      std::error_code ec;
      std::vector<std::filesystem::path> manifests;
      for (const auto &entry : std::filesystem::directory_iterator {apps, ec}) {
        const auto name = entry.path().filename().string();
        if (name.starts_with("appmanifest_"sv) && name.ends_with(".acf"sv) && entry.is_regular_file(ec)) {
          manifests.push_back(entry.path());
        }
      }
      std::ranges::sort(manifests);

      for (const auto &file : manifests) {
        const auto text = read_text(file);
        const auto manifest = text ? parse_manifest(*text) : std::nullopt;
        if (!manifest || !(manifest->state_flags & state_fully_installed) || manifest->install_dir.empty() || is_tool(*manifest)) {
          continue;
        }
        if (!std::filesystem::is_directory(apps / "common" / utf8_path(manifest->install_dir), ec) || !seen_apps.insert(manifest->id).second) {
          continue;
        }
        game_t game;
        game.id = manifest->id;
        game.name = manifest->name.empty() ? std::to_string(manifest->id) : manifest->name;
        game.last_played = manifest->last_played;
        game.needs_update = (manifest->state_flags & state_needs_update) != 0;
        for (std::size_t i = 0; i < static_cast<std::size_t>(art_e::count); ++i) {
          if (find_art(steam_root, game.id, static_cast<art_e>(i))) {
            game.art.push_back(static_cast<art_e>(i));
          }
        }
        games.push_back(std::move(game));
      }
    }

    std::ranges::sort(games, [](const game_t &a, const game_t &b) {
      if (a.last_played != b.last_played) {
        return a.last_played > b.last_played;
      }
      if (a.name != b.name) {
        return a.name < b.name;
      }
      return a.id < b.id;
    });
    return games;
  }

  const game_t *find_game(const std::vector<game_t> &games, std::uint32_t app_id) {
    const auto it = std::ranges::find(games, app_id, &game_t::id);
    return it == games.end() ? nullptr : &*it;
  }

  std::string art_list(const std::vector<art_e> &kinds) {
    std::string result;
    for (const auto kind : kinds) {
      if (!result.empty()) {
        result += ',';
      }
      result += art_name(kind);
    }
    return result;
  }

  std::string launch_url(std::uint32_t app_id) {
    return "steam://rungameid/"s + std::to_string(app_id);
  }

  std::string details_url(std::uint32_t app_id) {
    return "steam://nav/games/details/"s + std::to_string(app_id);
  }
}  // namespace gamelink::steam
