/**
 * @file src/gamelink/appinfo.cpp
 * @brief Definitions for reading logo positions from Steam's binary app info cache, `appcache/appinfo.vdf`.
 */
// standard includes
#include <array>
#include <charconv>
#include <cstring>
#include <fstream>
#include <iterator>
#include <mutex>
#include <system_error>

// local includes
#include "src/gamelink/appinfo.h"
#include "src/logging.h"

using namespace std::literals;

namespace gamelink::steam {
  namespace {
    /**
     * @brief Largest `appinfo.vdf` that is read; a large library makes a file of tens of megabytes.
     */
    constexpr std::uintmax_t max_appinfo_size = 256 * 1024 * 1024;

    /**
     * @brief Deepest nesting of binary sections that is read.
     */
    constexpr int max_depth = 32;

    /**
     * @brief Bytes of each app's header after its size field: info state, last update, access token, SHA-1 of the
     * text data, change number and SHA-1 of the binary data.
     */
    constexpr std::size_t app_header_size = 4 + 4 + 8 + 20 + 4 + 20;

    /**
     * @brief Entry types of binary KeyValues.
     */
    enum binary_type_e : unsigned char {
      type_section = 0x00,  ///< Nested section.
      type_string = 0x01,  ///< Null-terminated UTF-8 text.
      type_int32 = 0x02,  ///< 32-bit signed integer.
      type_float = 0x03,  ///< 32-bit float.
      type_pointer = 0x04,  ///< 32-bit pointer value.
      type_color = 0x06,  ///< 32-bit colour.
      type_uint64 = 0x07,  ///< 64-bit unsigned integer.
      type_end = 0x08,  ///< End of the current section.
      type_int64 = 0x0A,  ///< 64-bit signed integer.
      type_end_alt = 0x0B,  ///< Alternative end of section marker.
    };

    /**
     * @brief Bounds-checked little-endian reader over a byte buffer.
     */
    class reader_t {
    public:
      /**
       * @brief Read from a buffer.
       *
       * @param data Bytes.
       */
      explicit reader_t(std::string_view data):
          data_ {data} {
      }

      /**
       * @brief Read a little-endian unsigned integer.
       *
       * @tparam T Unsigned integer type.
       * @return The value, or nothing if the buffer ends first.
       */
      template<class T>
      std::optional<T> read() {
        if (data_.size() - pos_ < sizeof(T)) {
          return std::nullopt;
        }
        T value = 0;
        for (std::size_t i = 0; i < sizeof(T); ++i) {
          value |= static_cast<T>(static_cast<unsigned char>(data_[pos_ + i])) << (8 * i);
        }
        pos_ += sizeof(T);
        return value;
      }

      /**
       * @brief Read null-terminated text.
       *
       * @return The text without its terminator, or nothing if there is no terminator.
       */
      std::optional<std::string_view> read_cstring() {
        const auto end = data_.find('\0', pos_);
        if (end == std::string_view::npos) {
          return std::nullopt;
        }
        const auto text = data_.substr(pos_, end - pos_);
        pos_ = end + 1;
        return text;
      }

      /**
       * @brief Skip bytes.
       *
       * @param count Number of bytes.
       * @return `false` if the buffer ends first.
       */
      bool skip(std::size_t count) {
        if (data_.size() - pos_ < count) {
          return false;
        }
        pos_ += count;
        return true;
      }

      /**
       * @brief Current offset.
       *
       * @return Bytes read so far.
       */
      std::size_t pos() const {
        return pos_;
      }

    private:
      std::string_view data_;  ///< Buffer.
      std::size_t pos_ = 0;  ///< Read offset.
    };

    /**
     * @brief Format a float as the shortest decimal text that reads back to it.
     *
     * @param value Value.
     * @return Text such as `36.4`.
     */
    std::string format_float(float value) {
      std::array<char, 64> buffer {};
      const auto [end, ec] = std::to_chars(buffer.data(), buffer.data() + buffer.size(), value);
      return ec == std::errc {} ? std::string {buffer.data(), end} : std::string {};
    }

    /**
     * @brief Read the entries of a binary section until its end marker.
     *
     * @param in Reader positioned at the first entry.
     * @param strings Key names for version 29, or null for inline keys.
     * @param depth Current nesting depth.
     * @param section Section to fill.
     * @return `false` if the data is not well formed.
     */
    bool parse_section(reader_t &in, const std::vector<std::string> *strings, int depth, vdf_node_t &section) {
      if (depth > max_depth) {
        return false;
      }
      while (true) {
        const auto type = in.read<std::uint8_t>();
        if (!type) {
          return false;
        }
        if (*type == type_end || *type == type_end_alt) {
          return true;
        }

        vdf_node_t node;
        if (strings) {
          const auto index = in.read<std::uint32_t>();
          if (!index || *index >= strings->size()) {
            return false;
          }
          node.key = (*strings)[*index];
        } else {
          const auto key = in.read_cstring();
          if (!key) {
            return false;
          }
          node.key = std::string {*key};
        }

        switch (*type) {
          case type_section:
            node.section = true;
            if (!parse_section(in, strings, depth + 1, node)) {
              return false;
            }
            break;
          case type_string:
            {
              const auto text = in.read_cstring();
              if (!text) {
                return false;
              }
              node.value = std::string {*text};
              break;
            }
          case type_int32:
            {
              const auto value = in.read<std::uint32_t>();
              if (!value) {
                return false;
              }
              node.value = std::to_string(static_cast<std::int32_t>(*value));
              break;
            }
          case type_float:
            {
              const auto bits = in.read<std::uint32_t>();
              if (!bits) {
                return false;
              }
              float value;
              std::memcpy(&value, &*bits, sizeof(value));
              node.value = format_float(value);
              break;
            }
          case type_pointer:
          case type_color:
            {
              const auto value = in.read<std::uint32_t>();
              if (!value) {
                return false;
              }
              node.value = std::to_string(*value);
              break;
            }
          case type_uint64:
            {
              const auto value = in.read<std::uint64_t>();
              if (!value) {
                return false;
              }
              node.value = std::to_string(*value);
              break;
            }
          case type_int64:
            {
              const auto value = in.read<std::uint64_t>();
              if (!value) {
                return false;
              }
              node.value = std::to_string(static_cast<std::int64_t>(*value));
              break;
            }
          default:
            return false;
        }
        section.children.push_back(std::move(node));
      }
    }

    /**
     * @brief Read the string table of a version 29 file.
     *
     * @param data File contents.
     * @param offset Offset of the table, from the header.
     * @return The strings, or nothing if the table is broken.
     */
    std::optional<std::vector<std::string>> parse_string_table(std::string_view data, std::uint64_t offset) {
      if (offset > data.size()) {
        return std::nullopt;
      }
      reader_t in {data.substr(offset)};
      const auto count = in.read<std::uint32_t>();
      // Every string takes at least its terminator.
      if (!count || *count > data.size() - offset) {
        return std::nullopt;
      }
      std::vector<std::string> strings;
      strings.reserve(*count);
      for (std::uint32_t i = 0; i < *count; ++i) {
        const auto text = in.read_cstring();
        if (!text) {
          return std::nullopt;
        }
        strings.emplace_back(*text);
      }
      return strings;
    }

    /**
     * @brief Logo position of an app from its parsed data.
     *
     * @param app Top-level section of the app's data.
     * @return The position, or nothing if the app has no `pinned_position`.
     */
    std::optional<logo_position_t> logo_position(const vdf_node_t &app) {
      const vdf_node_t *node = &app;
      for (const auto name : {"appinfo"sv, "common"sv, "library_assets"sv, "logo_position"sv}) {
        node = node->find(name);
        if (!node || !node->section) {
          return std::nullopt;
        }
      }
      logo_position_t position;
      position.pinned = node->get("pinned_position"sv);
      if (position.pinned.empty()) {
        return std::nullopt;
      }
      position.width_pct = node->get("width_pct"sv);
      position.height_pct = node->get("height_pct"sv);
      return position;
    }

    /**
     * @brief Read a whole binary file.
     *
     * @param file File.
     * @return Its contents, or nothing if it is missing, too large or cannot be read.
     */
    std::optional<std::string> read_binary(const std::filesystem::path &file) {
      std::error_code ec;
      const auto size = std::filesystem::file_size(file, ec);
      if (ec || size > max_appinfo_size) {
        return std::nullopt;
      }
      std::ifstream in {file, std::ios::binary};
      if (!in) {
        return std::nullopt;
      }
      std::string data {std::istreambuf_iterator<char> {in}, std::istreambuf_iterator<char> {}};
      if (in.bad()) {
        return std::nullopt;
      }
      return data;
    }
  }  // namespace

  std::optional<vdf_node_t> parse_binary_vdf(std::string_view data, const std::vector<std::string> *strings) {
    reader_t in {data};
    vdf_node_t root;
    root.section = true;
    if (!parse_section(in, strings, 0, root)) {
      return std::nullopt;
    }
    return root;
  }

  std::optional<logo_positions_t> parse_appinfo_logo_positions(std::string_view data) {
    reader_t in {data};
    const auto magic = in.read<std::uint32_t>();
    const auto universe = in.read<std::uint32_t>();
    if (!magic || !universe || (*magic != appinfo_magic_v28 && *magic != appinfo_magic_v29)) {
      return std::nullopt;
    }

    std::optional<std::vector<std::string>> strings;
    auto apps_end = data.size();
    if (*magic == appinfo_magic_v29) {
      const auto offset = in.read<std::uint64_t>();
      if (!offset || *offset < in.pos() || !(strings = parse_string_table(data, *offset))) {
        return std::nullopt;
      }
      apps_end = static_cast<std::size_t>(*offset);
    }

    reader_t apps {data.substr(0, apps_end)};
    apps.skip(in.pos());
    logo_positions_t positions;
    while (true) {
      const auto app_id = apps.read<std::uint32_t>();
      if (!app_id) {
        // No terminating app ID 0: the file ends early.
        return std::nullopt;
      }
      if (*app_id == 0) {
        return positions;
      }
      const auto size = apps.read<std::uint32_t>();
      const auto start = apps.pos();
      if (!size || *size < app_header_size || !apps.skip(*size)) {
        return std::nullopt;
      }
      // A problem inside one app's data only loses that app: its size says where the next one starts.
      const auto app = parse_binary_vdf(data.substr(start + app_header_size, *size - app_header_size), strings ? &*strings : nullptr);
      if (const auto position = app ? logo_position(*app) : std::nullopt) {
        positions[*app_id] = *position;
      }
    }
  }

  std::shared_ptr<const logo_positions_t> cached_logo_positions(const std::filesystem::path &steam_root) {
    static std::mutex mutex;
    static std::filesystem::path cached_file;
    static std::uintmax_t cached_size = 0;
    static std::filesystem::file_time_type cached_time {};
    static std::shared_ptr<const logo_positions_t> cached;

    const auto file = steam_root / "appcache" / "appinfo.vdf";
    std::error_code ec;
    const auto size = std::filesystem::file_size(file, ec);
    const auto time = ec ? std::filesystem::file_time_type {} : std::filesystem::last_write_time(file, ec);
    if (ec) {
      return std::make_shared<const logo_positions_t>();
    }

    std::scoped_lock lock {mutex};
    if (cached && cached_file == file && cached_size == size && cached_time == time) {
      return cached;
    }
    const auto data = read_binary(file);
    auto positions = data ? parse_appinfo_logo_positions(*data) : std::nullopt;
    if (!positions) {
      BOOST_LOG(warning) << "GameLink: could not read logo positions from "sv << file.string() << "; the library leaves them out"sv;
    }
    cached = std::make_shared<const logo_positions_t>(positions ? std::move(*positions) : logo_positions_t {});
    cached_file = file;
    cached_size = size;
    cached_time = time;
    return cached;
  }
}  // namespace gamelink::steam
