/**
 * @file src/gamelink/pad_identity.cpp
 * @brief GameLink pad identity: the client's controller table, pad addresses and Steam's controller names.
 */
// local includes
#include "pad_identity.h"

// standard includes
#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>

// lib includes
#include <nlohmann/json.hpp>

// local includes
#include "src/crypto.h"

using namespace std::literals;

namespace gamelink::pad {
  namespace {
    /**
     * @brief Value of one hex digit.
     * @param c The character.
     * @return 0-15, or -1 if `c` is not a hex digit.
     */
    int hex_value(char c) {
      if (c >= '0' && c <= '9') {
        return c - '0';
      }
      if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
      }
      if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
      }
      return -1;
    }

    /**
     * @brief Value of one base64url character.
     * @param c The character.
     * @return 0-63, or -1 if `c` is not in the base64url alphabet.
     */
    int base64url_value(char c) {
      if (c >= 'A' && c <= 'Z') {
        return c - 'A';
      }
      if (c >= 'a' && c <= 'z') {
        return c - 'a' + 26;
      }
      if (c >= '0' && c <= '9') {
        return c - '0' + 52;
      }
      if (c == '-') {
        return 62;
      }
      if (c == '_') {
        return 63;
      }
      return -1;
    }

    /**
     * @brief Length of the UTF-8 sequence a lead byte starts.
     * @param lead The lead byte.
     * @return 1-4, or 0 for a byte that cannot start a sequence.
     */
    std::size_t utf8_length(unsigned char lead) {
      if (lead < 0x80) {
        return 1;
      }
      if ((lead & 0xE0) == 0xC0) {
        return lead >= 0xC2 ? 2 : 0;
      }
      if ((lead & 0xF0) == 0xE0) {
        return 3;
      }
      if ((lead & 0xF8) == 0xF0) {
        return lead <= 0xF4 ? 4 : 0;
      }
      return 0;
    }

    /**
     * @brief Whether a character is white space for trimming (ASCII white space only).
     * @param c The character.
     * @return `true` for space, tab, CR, LF, VT and FF.
     */
    bool is_space(char c) {
      return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f';
    }

    /**
     * @brief One token of a VDF file, with its place in the text.
     */
    struct token_t {
      /**
       * @brief Token kinds.
       */
      enum class kind_e {
        end,  ///< End of the text.
        string,  ///< A quoted or bare string.
        open,  ///< `{`.
        close,  ///< `}`.
        error,  ///< An unterminated quoted string.
      };

      kind_e kind = kind_e::end;  ///< Kind.
      std::size_t begin = 0;  ///< Offset of the first character, quotes included.
      std::size_t end = 0;  ///< Offset after the last character, quotes included.
      std::string value;  ///< The string, unescaped.
      bool quoted = false;  ///< Whether the string was quoted.
    };

    /**
     * @brief Splits VDF text into tokens, skipping white space, `//` comments and `[$CONDITION]` brackets.
     */
    class vdf_scanner_t {
    public:
      /**
       * @brief Scan a text.
       * @param text The text; must outlive the scanner.
       */
      explicit vdf_scanner_t(std::string_view text):
          text_ {text} {
      }

      /**
       * @brief The next token.
       * @return The token.
       */
      token_t next() {
        skip();
        token_t token;
        token.begin = pos_;
        if (pos_ >= text_.size()) {
          token.end = pos_;
          return token;
        }
        const char c = text_[pos_];
        if (c == '{' || c == '}') {
          token.kind = c == '{' ? token_t::kind_e::open : token_t::kind_e::close;
          token.end = ++pos_;
          return token;
        }
        token.kind = token_t::kind_e::string;
        if (c == '"') {
          token.quoted = true;
          ++pos_;
          for (;;) {
            if (pos_ >= text_.size()) {
              token.kind = token_t::kind_e::error;
              break;
            }
            const char d = text_[pos_++];
            if (d == '"') {
              break;
            }
            if (d == '\\' && pos_ < text_.size()) {
              const char e = text_[pos_++];
              token.value.push_back(e == 'n' ? '\n' : e == 't' ? '\t' :
                                                                 e);
            } else {
              token.value.push_back(d);
            }
          }
        } else {
          while (pos_ < text_.size() && !is_space(text_[pos_]) && text_[pos_] != '"' && text_[pos_] != '{' && text_[pos_] != '}') {
            token.value.push_back(text_[pos_++]);
          }
        }
        token.end = pos_;
        return token;
      }

    private:
      void skip() {
        for (;;) {
          while (pos_ < text_.size() && is_space(text_[pos_])) {
            ++pos_;
          }
          if (text_.substr(pos_).starts_with("//"sv)) {
            while (pos_ < text_.size() && text_[pos_] != '\n') {
              ++pos_;
            }
          } else if (pos_ < text_.size() && text_[pos_] == '[') {
            while (pos_ < text_.size() && text_[pos_] != ']') {
              ++pos_;
            }
            pos_ = std::min(pos_ + 1, text_.size());
          } else {
            return;
          }
        }
      }

      std::string_view text_;
      std::size_t pos_ = 0;
    };

    /**
     * @brief Compare two strings without regard to ASCII case.
     * @param a First string.
     * @param b Second string.
     * @return `true` when equal ignoring case.
     */
    bool same_key(std::string_view a, std::string_view b) {
      return std::ranges::equal(a, b, [](char x, char y) {
        return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
      });
    }
  }  // namespace

  std::optional<address_t> parse_address(std::string_view text) {
    if (text.size() != 17) {
      return std::nullopt;
    }
    address_t address {};
    for (std::size_t i = 0; i < address.size(); ++i) {
      const int high = hex_value(text[i * 3]);
      const int low = hex_value(text[i * 3 + 1]);
      if (high < 0 || low < 0 || (i < 5 && text[i * 3 + 2] != ':')) {
        return std::nullopt;
      }
      address[i] = static_cast<std::uint8_t>(high << 4 | low);
    }
    return address;
  }

  std::string format_address(const address_t &address) {
    static constexpr char digits[] = "0123456789ABCDEF";
    std::string text;
    for (std::size_t i = 0; i < address.size(); ++i) {
      if (i > 0) {
        text.push_back(':');
      }
      text.push_back(digits[address[i] >> 4]);
      text.push_back(digits[address[i] & 0x0F]);
    }
    return text;
  }

  std::optional<std::string> base64url_decode(std::string_view text) {
    while (text.ends_with('=')) {
      text.remove_suffix(1);
    }
    if (text.size() % 4 == 1) {
      return std::nullopt;
    }
    std::string out;
    out.reserve(text.size() * 3 / 4);
    std::uint32_t bits = 0;
    int count = 0;
    for (const char c : text) {
      const int value = base64url_value(c);
      if (value < 0) {
        return std::nullopt;
      }
      bits = bits << 6 | static_cast<std::uint32_t>(value);
      count += 6;
      if (count >= 8) {
        count -= 8;
        out.push_back(static_cast<char>((bits >> count) & 0xFF));
      }
    }
    return out;
  }

  std::string clean_name(std::string_view name) {
    std::string out;
    std::size_t characters = 0;
    std::size_t pos = 0;
    while (pos < name.size() && is_space(name[pos])) {
      ++pos;
    }
    while (pos < name.size()) {
      const auto lead = static_cast<unsigned char>(name[pos]);
      const std::size_t length = utf8_length(lead);
      if (length == 0 || pos + length > name.size()) {
        return {};
      }
      for (std::size_t i = 1; i < length; ++i) {
        if ((static_cast<unsigned char>(name[pos + i]) & 0xC0) != 0x80) {
          return {};
        }
      }
      if (length == 1) {
        const char c = name[pos];
        if (c == '"') {
          out.push_back('\'');
          ++characters;
        } else if (c != '\\' && lead >= 0x20 && lead != 0x7F) {
          out.push_back(c);
          ++characters;
        }
      } else {
        out.append(name.substr(pos, length));
        ++characters;
      }
      pos += length;
      if (characters == max_name_length) {
        break;
      }
    }
    while (!out.empty() && is_space(out.back())) {
      out.pop_back();
    }
    return out;
  }

  std::optional<identity_table_t> parse_identity_table(std::string_view encoded, std::string *error) {
    const auto fail = [error](std::string_view why) -> std::optional<identity_table_t> {
      if (error != nullptr) {
        *error = why;
      }
      return std::nullopt;
    };
    if (encoded.size() > max_encoded_table_size) {
      return fail("table too long"sv);
    }
    const auto json = base64url_decode(encoded);
    if (!json) {
      return fail("not base64url"sv);
    }
    const auto document = nlohmann::json::parse(*json, nullptr, false);
    if (!document.is_array()) {
      return fail("not a JSON array"sv);
    }
    if (document.size() > max_table_size) {
      return fail("too many entries"sv);
    }
    identity_table_t table;
    for (const auto &entry : document) {
      if (!entry.is_object()) {
        continue;
      }
      const auto index = entry.find("index");
      const auto id = entry.find("id");
      if (index == entry.end() || !index->is_number_unsigned() || index->get<std::uint64_t>() > 15 || id == entry.end() || !id->is_string() || id->get_ref<const std::string &>().empty()) {
        continue;
      }
      identity_t identity;
      identity.id = id->get<std::string>();
      if (const auto name = entry.find("name"); name != entry.end() && name->is_string()) {
        identity.name = clean_name(name->get_ref<const std::string &>());
      }
      if (const auto type = entry.find("type"); type != entry.end() && type->is_number_unsigned() && type->get<std::uint64_t>() <= 0xFF) {
        identity.type = static_cast<std::uint8_t>(type->get<std::uint64_t>());
      }
      if (const auto address = entry.find("address"); address != entry.end() && address->is_string()) {
        identity.address = parse_address(address->get_ref<const std::string &>());
      }
      table.try_emplace(static_cast<std::uint8_t>(index->get<std::uint64_t>()), std::move(identity));
    }
    return table;
  }

  address_t address_from_id(std::string_view id) {
    const auto digest = crypto::hash("gamelink-pad:"s + std::string {id});
    address_t address {};
    address[0] = 0x02;
    std::copy_n(digest.begin(), address.size() - 1, address.begin() + 1);
    return address;
  }

  const char *address_source_name(address_source_e source) {
    switch (source) {
      case address_source_e::client:
        return "controller";
      case address_source_e::id:
        return "controller id";
      case address_source_e::node:
        return "node";
    }
    return "unknown";
  }

  address_choice_t choose_address(const std::optional<identity_t> &identity, unsigned node, const std::vector<address_t> &in_use) {
    const auto free = [&in_use](const address_t &address) {
      return std::ranges::find(in_use, address) == in_use.end();
    };
    if (identity) {
      if (identity->address && free(*identity->address)) {
        return {*identity->address, address_source_e::client};
      }
      if (const auto derived = address_from_id(identity->id); free(derived)) {
        return {derived, address_source_e::id};
      }
    }
    return {device_address(node), address_source_e::node};
  }

  std::string steam_controller_id(kind_e kind, const address_t &address) {
    std::string prefix;
    switch (kind) {
      case kind_e::switch_pro:
        prefix = "NSP";
        break;
      case kind_e::dualsense:
        prefix = "DS";
        break;
      case kind_e::xbox:
        return {};
    }
    static constexpr char digits[] = "0123456789abcdef";
    for (const auto byte : address) {
      prefix.push_back(digits[byte >> 4]);
      prefix.push_back(digits[byte & 0x0F]);
    }
    return prefix;
  }

  name_edit_t set_steam_controller_name(std::string_view text, std::string_view name) {
    const std::string quoted = "\""s + std::string {name} + '"';
    if (std::ranges::all_of(text, is_space)) {
      return {name_edit_t::result_e::changed, "\"ControllerPersonalization\"\n{\n\t\"name\"\t\t" + quoted + "\n}\n"};
    }

    vdf_scanner_t scanner {text};
    const auto root = scanner.next();
    const auto open = scanner.next();
    if (root.kind != token_t::kind_e::string || open.kind != token_t::kind_e::open) {
      return {name_edit_t::result_e::invalid, {}};
    }
    // Walk the root section: key, then a value or a nested section.
    std::optional<token_t> found;
    for (;;) {
      const auto key = scanner.next();
      if (key.kind == token_t::kind_e::close) {
        break;
      }
      if (key.kind != token_t::kind_e::string) {
        return {name_edit_t::result_e::invalid, {}};
      }
      auto value = scanner.next();
      if (value.kind == token_t::kind_e::open) {
        for (int depth = 1; depth > 0;) {
          const auto inner = scanner.next();
          if (inner.kind == token_t::kind_e::open) {
            ++depth;
          } else if (inner.kind == token_t::kind_e::close) {
            --depth;
          } else if (inner.kind != token_t::kind_e::string) {
            return {name_edit_t::result_e::invalid, {}};
          }
        }
      } else if (value.kind != token_t::kind_e::string) {
        return {name_edit_t::result_e::invalid, {}};
      } else if (!found && same_key(key.value, "name"sv)) {
        found = std::move(value);
      }
    }

    std::string out {text};
    if (found) {
      if (found->value == name) {
        return {name_edit_t::result_e::unchanged, {}};
      }
      out.replace(found->begin, found->end - found->begin, quoted);
    } else {
      out.insert(open.end, "\n\t\"name\"\t\t" + quoted);
    }
    return {name_edit_t::result_e::changed, std::move(out)};
  }

  std::filesystem::path steam_controller_config_folder(const std::filesystem::path &steam_root, std::uint32_t active_user) {
    if (steam_root.empty()) {
      return {};
    }
    const auto configs = steam_root / "steamapps" / "common" / "Steam Controller Configs";
    std::error_code ec;
    if (active_user != 0) {
      if (auto folder = configs / std::to_string(active_user) / "config"; std::filesystem::is_directory(folder, ec)) {
        return folder;
      }
    }
    std::vector<std::filesystem::path> accounts;
    for (const auto &entry : std::filesystem::directory_iterator {configs, ec}) {
      const auto name = entry.path().filename().string();
      if (!name.empty() && std::ranges::all_of(name, [](char c) {
            return c >= '0' && c <= '9';
          }) &&
          std::filesystem::is_directory(entry.path() / "config", ec)) {
        accounts.push_back(entry.path() / "config");
      }
    }
    return accounts.size() == 1 ? accounts.front() : std::filesystem::path {};
  }

  steam_name_result_e write_steam_controller_name(const std::filesystem::path &folder, kind_e kind, const address_t &address, std::string_view name) {
    const auto id = steam_controller_id(kind, address);
    if (id.empty()) {
      return steam_name_result_e::no_id;
    }
    const auto file = folder / ("preferences_" + id + ".vdf");
    std::string text;
    std::error_code ec;
    if (std::filesystem::exists(file, ec)) {
      std::ifstream in {file, std::ios::binary};
      std::ostringstream buffer;
      buffer << in.rdbuf();
      if (!in) {
        return steam_name_result_e::failed;
      }
      text = buffer.str();
    }
    const auto edit = set_steam_controller_name(text, name);
    if (edit.result == name_edit_t::result_e::invalid) {
      return steam_name_result_e::invalid;
    }
    if (edit.result == name_edit_t::result_e::unchanged) {
      return steam_name_result_e::unchanged;
    }
    auto temporary = file;
    temporary += ".gamelink";
    {
      std::ofstream out {temporary, std::ios::binary | std::ios::trunc};
      out << edit.text;
      if (!out) {
        return steam_name_result_e::failed;
      }
    }
    std::filesystem::rename(temporary, file, ec);
    if (ec) {
      std::filesystem::remove(temporary, ec);
      return steam_name_result_e::failed;
    }
    return steam_name_result_e::written;
  }

  void identity_store_t::set(const std::string &session, identity_table_t table) {
    std::lock_guard lock {mutex_};
    tables_[session] = std::move(table);
  }

  std::optional<identity_t> identity_store_t::find(std::string_view session, std::uint8_t index) const {
    std::lock_guard lock {mutex_};
    const auto table = tables_.find(session);
    if (table == tables_.end()) {
      return std::nullopt;
    }
    const auto entry = table->second.find(index);
    if (entry == table->second.end()) {
      return std::nullopt;
    }
    return entry->second;
  }

  void identity_store_t::clear(std::string_view session) {
    std::lock_guard lock {mutex_};
    if (const auto table = tables_.find(session); table != tables_.end()) {
      tables_.erase(table);
    }
  }

  identity_store_t &identities() {
    static identity_store_t store;
    return store;
  }
}  // namespace gamelink::pad
