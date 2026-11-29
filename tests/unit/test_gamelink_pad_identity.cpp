/**
 * @file tests/unit/test_gamelink_pad_identity.cpp
 * @brief Tests for GameLink pad identity: the client's controller table, pad addresses and Steam's controller names.
 */

// test includes
#include "../tests_common.h"

// standard includes
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

// local includes
#include <src/gamelink/pad/dualsense.h>
#include <src/gamelink/pad/pad.h>
#include <src/gamelink/pad/switch_pro.h>
#include <src/gamelink/pad/xbox.h>
#include <src/gamelink/pad_identity.h>

using namespace std::literals;
namespace pad = gamelink::pad;

namespace {
  /**
   * @brief Encode bytes as base64url without padding, as the client does.
   * @param bytes The bytes.
   * @return The encoded text.
   */
  std::string base64url(std::string_view bytes) {
    static constexpr char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    std::string out;
    std::size_t i = 0;
    for (; i + 2 < bytes.size(); i += 3) {
      const unsigned value = static_cast<unsigned char>(bytes[i]) << 16 | static_cast<unsigned char>(bytes[i + 1]) << 8 | static_cast<unsigned char>(bytes[i + 2]);
      out += alphabet[value >> 18 & 63];
      out += alphabet[value >> 12 & 63];
      out += alphabet[value >> 6 & 63];
      out += alphabet[value & 63];
    }
    if (bytes.size() - i == 1) {
      const unsigned value = static_cast<unsigned char>(bytes[i]) << 16;
      out += alphabet[value >> 18 & 63];
      out += alphabet[value >> 12 & 63];
    } else if (bytes.size() - i == 2) {
      const unsigned value = static_cast<unsigned char>(bytes[i]) << 16 | static_cast<unsigned char>(bytes[i + 1]) << 8;
      out += alphabet[value >> 18 & 63];
      out += alphabet[value >> 12 & 63];
      out += alphabet[value >> 6 & 63];
    }
    return out;
  }

  constexpr pad::address_t eightbitdo {0x02, 0x1A, 0x2B, 0x3C, 0x4D, 0x5E};  ///< An 8BitDo.
  constexpr pad::address_t gamesir {0x02, 0x6F, 0x7A, 0x8B, 0x9C, 0xAD};  ///< A GameSir.

  /// A Steam controller preferences file as Steam writes it (shortened).
  constexpr std::string_view steam_preferences =
    "\"ControllerPersonalization\"\n"
    "{\n"
    "\t\"name\"\t\t\"Nintendo Switch Pro Controller\"\n"
    "\t\"guide_brightness\"\t\t\"1\"\n"
    "\t\"color_red\"\t\t\"0\"\n"
    "}\n";
}  // namespace

/**
 * @brief Addresses parse in either case and print in upper case; anything else is refused.
 */
TEST(GameLinkPadIdentity, ParsesAndFormatsAddresses) {
  EXPECT_EQ(pad::parse_address("02:1A:2B:3C:4D:5E"), eightbitdo);
  EXPECT_EQ(pad::parse_address("02:1a:2b:3c:4d:5e"), eightbitdo);
  EXPECT_EQ(pad::format_address(gamesir), "02:6F:7A:8B:9C:AD");
  EXPECT_FALSE(pad::parse_address(""));
  EXPECT_FALSE(pad::parse_address("E4:17:D8:57:54"));
  EXPECT_FALSE(pad::parse_address("02-1A-2B-3C-4D-5E"));
  EXPECT_FALSE(pad::parse_address("E4:17:D8:57:54:CG"));
  EXPECT_FALSE(pad::parse_address("02:1A:2B:3C:4D:5E:"));
}

/**
 * @brief base64url decodes with and without padding and refuses other alphabets and impossible lengths.
 */
TEST(GameLinkPadIdentity, DecodesBase64Url) {
  EXPECT_EQ(pad::base64url_decode(""), ""s);
  EXPECT_EQ(pad::base64url_decode("TQ"), "M"s);
  EXPECT_EQ(pad::base64url_decode("TWE"), "Ma"s);
  EXPECT_EQ(pad::base64url_decode("TWFu"), "Man"s);
  EXPECT_EQ(pad::base64url_decode("TWE="), "Ma"s);
  EXPECT_EQ(pad::base64url_decode("-_8"), "\xFB\xFF"s);
  EXPECT_FALSE(pad::base64url_decode("+/8"));
  EXPECT_FALSE(pad::base64url_decode("TWFuT"));
  EXPECT_FALSE(pad::base64url_decode("TW u"));
}

/**
 * @brief Names are trimmed, cut to 40 characters (not bytes), and made safe for Steam's quoted strings.
 */
TEST(GameLinkPadIdentity, CleansNames) {
  EXPECT_EQ(pad::clean_name("  8BitDo \t"), "8BitDo");
  EXPECT_EQ(pad::clean_name("Say \"hi\"\\"), "Say 'hi'");
  EXPECT_EQ(pad::clean_name("a\nb\x7F"
                            "c"),
            "abc");
  EXPECT_EQ(pad::clean_name(std::string(50, 'x')), std::string(40, 'x'));
  std::string accents;
  for (int i = 0; i < 45; ++i) {
    accents += "\xC3\xA9";  // é, two bytes.
  }
  const auto cut = pad::clean_name(accents);
  EXPECT_EQ(cut.size(), 80u);
  EXPECT_EQ(pad::clean_name(std::string(39, 'x') + "  y"), std::string(39, 'x'));
  EXPECT_EQ(pad::clean_name("\xFF"), "");
  EXPECT_EQ(pad::clean_name("ok\xC3"), "");
  EXPECT_EQ(pad::clean_name("ok\xC3("), "");
  EXPECT_EQ(pad::clean_name("\xF0\x9F\x8E\xAE pad"), "\xF0\x9F\x8E\xAE pad");
}

/**
 * @brief The client's table: every field, unknown fields ignored, optional address.
 */
TEST(GameLinkPadIdentity, ParsesTable) {
  const auto json = R"([{"index":0,"id":"F131DA1F","name":"8BitDo","type":3,"address":"02:1A:2B:3C:4D:5E","color":"red"},
                       {"index":1,"id":"7F62DB95","name":" GameSir ","type":3}])"s;
  std::string error;
  const auto table = pad::parse_identity_table(base64url(json), &error);
  ASSERT_TRUE(table) << error;
  ASSERT_EQ(table->size(), 2u);
  const auto &first = table->at(0);
  EXPECT_EQ(first.id, "F131DA1F");
  EXPECT_EQ(first.name, "8BitDo");
  EXPECT_EQ(first.type, 3);
  EXPECT_EQ(first.address, eightbitdo);
  const auto &second = table->at(1);
  EXPECT_EQ(second.name, "GameSir");
  EXPECT_FALSE(second.address);
}

/**
 * @brief Bad entries are skipped and a bad address dropped; the rest of the table stays.
 */
TEST(GameLinkPadIdentity, SkipsBadEntries) {
  const auto json = R"([1, "x", {"id":"no-index"}, {"index":-1,"id":"a"}, {"index":16,"id":"b"}, {"index":2},
                       {"index":2,"id":""}, {"index":2,"id":7}, {"index":"2","id":"c"},
                       {"index":3,"id":"d","name":5,"type":300,"address":"bad"},
                       {"index":3,"id":"duplicate"}])"s;
  const auto table = pad::parse_identity_table(base64url(json));
  ASSERT_TRUE(table);
  ASSERT_EQ(table->size(), 1u);
  const auto &entry = table->at(3);
  EXPECT_EQ(entry.id, "d");
  EXPECT_EQ(entry.name, "");
  EXPECT_EQ(entry.type, 0);
  EXPECT_FALSE(entry.address);
}

/**
 * @brief A table that is not base64url of a JSON array is refused with a reason; an empty array is a table.
 */
TEST(GameLinkPadIdentity, RefusesBadTables) {
  std::string error;
  EXPECT_FALSE(pad::parse_identity_table("not base64!", &error));
  EXPECT_EQ(error, "not base64url");
  EXPECT_FALSE(pad::parse_identity_table(base64url("{\"index\":0}"), &error));
  EXPECT_EQ(error, "not a JSON array");
  EXPECT_FALSE(pad::parse_identity_table(base64url("[{"), &error));
  EXPECT_EQ(error, "not a JSON array");
  EXPECT_FALSE(pad::parse_identity_table(std::string(pad::max_encoded_table_size + 1, 'A'), &error));
  EXPECT_EQ(error, "table too long");
  std::string many = "[";
  for (std::size_t i = 0; i <= pad::max_table_size; ++i) {
    many += (i ? ",{}" : "{}");
  }
  many += "]";
  EXPECT_FALSE(pad::parse_identity_table(base64url(many), &error));
  EXPECT_EQ(error, "too many entries");
  EXPECT_FALSE(pad::parse_identity_table("@@"));

  const auto empty = pad::parse_identity_table(base64url("[]"));
  ASSERT_TRUE(empty);
  EXPECT_TRUE(empty->empty());
}

/**
 * @brief An id's address is stable, locally administered and unicast, and differs between ids.
 */
TEST(GameLinkPadIdentity, AddressFromIdIsStable) {
  const auto first = pad::address_from_id("F131DA1F-0000");
  EXPECT_EQ(first, pad::address_from_id("F131DA1F-0000"));
  EXPECT_EQ(first[0], 0x02);
  EXPECT_NE(first, pad::address_from_id("7F62DB95-0000"));
  // SHA-256("gamelink-pad:abc") starts d4 f6 b0 4f 7b.
  EXPECT_EQ(pad::address_from_id("abc"), (pad::address_t {0x02, 0xd4, 0xf6, 0xb0, 0x4f, 0x7b}));
}

/**
 * @brief The client's address wins, then the id's, then the node's; an address in use falls back to the next.
 */
TEST(GameLinkPadIdentity, ChoosesAddress) {
  pad::identity_t identity {"F131DA1F", "8BitDo", 3, eightbitdo};
  auto choice = pad::choose_address(identity, 1, {});
  EXPECT_EQ(choice.address, eightbitdo);
  EXPECT_EQ(choice.source, pad::address_source_e::client);

  choice = pad::choose_address(identity, 1, {eightbitdo});
  EXPECT_EQ(choice.address, pad::address_from_id("F131DA1F"));
  EXPECT_EQ(choice.source, pad::address_source_e::id);

  choice = pad::choose_address(identity, 1, {eightbitdo, pad::address_from_id("F131DA1F")});
  EXPECT_EQ(choice.address, pad::device_address(1));
  EXPECT_EQ(choice.source, pad::address_source_e::node);

  identity.address.reset();
  choice = pad::choose_address(identity, 1, {gamesir});
  EXPECT_EQ(choice.source, pad::address_source_e::id);

  choice = pad::choose_address(std::nullopt, 2, {});
  EXPECT_EQ(choice.address, pad::device_address(2));
  EXPECT_EQ(choice.source, pad::address_source_e::node);

  EXPECT_STREQ(pad::address_source_name(pad::address_source_e::client), "controller");
  EXPECT_STREQ(pad::address_source_name(pad::address_source_e::id), "controller id");
  EXPECT_STREQ(pad::address_source_name(pad::address_source_e::node), "node");
  EXPECT_STREQ(pad::address_source_name(static_cast<pad::address_source_e>(9)), "unknown");
}

/**
 * @brief Steam's controller ids: `NSP` or `DS` and the address, as the files on the host are named; none for Xbox.
 */
TEST(GameLinkPadIdentity, SteamControllerIds) {
  EXPECT_EQ(pad::steam_controller_id(pad::kind_e::switch_pro, eightbitdo), "NSP021a2b3c4d5e");
  EXPECT_EQ(pad::steam_controller_id(pad::kind_e::switch_pro, pad::device_address(0)), "NSP02474c504100");
  EXPECT_EQ(pad::steam_controller_id(pad::kind_e::dualsense, pad::device_address(4)), "DS02474c504104");
  EXPECT_EQ(pad::steam_controller_id(pad::kind_e::xbox, gamesir), "");
}

/**
 * @brief The name replaces Steam's, and every other line stays as it was.
 */
TEST(GameLinkPadIdentity, SetsSteamNameKeepingTheRest) {
  const auto edit = pad::set_steam_controller_name(steam_preferences, "8BitDo");
  ASSERT_EQ(edit.result, pad::name_edit_t::result_e::changed);
  EXPECT_EQ(edit.text,
            "\"ControllerPersonalization\"\n"
            "{\n"
            "\t\"name\"\t\t\"8BitDo\"\n"
            "\t\"guide_brightness\"\t\t\"1\"\n"
            "\t\"color_red\"\t\t\"0\"\n"
            "}\n");
  EXPECT_EQ(pad::set_steam_controller_name(edit.text, "8BitDo").result, pad::name_edit_t::result_e::unchanged);
}

/**
 * @brief A file without a name gets one after the opening brace; an empty or missing file a new one.
 */
TEST(GameLinkPadIdentity, AddsSteamName) {
  const auto edit = pad::set_steam_controller_name("\"ControllerPersonalization\"\n{\n\t\"rumble\"\t\t\"1\"\n}\n", "GameSir");
  ASSERT_EQ(edit.result, pad::name_edit_t::result_e::changed);
  EXPECT_EQ(edit.text, "\"ControllerPersonalization\"\n{\n\t\"name\"\t\t\"GameSir\"\n\t\"rumble\"\t\t\"1\"\n}\n");

  const auto created = pad::set_steam_controller_name(" \n", "GameSir");
  ASSERT_EQ(created.result, pad::name_edit_t::result_e::changed);
  EXPECT_EQ(created.text, "\"ControllerPersonalization\"\n{\n\t\"name\"\t\t\"GameSir\"\n}\n");
  const auto parsed = pad::set_steam_controller_name(created.text, "GameSir");
  EXPECT_EQ(parsed.result, pad::name_edit_t::result_e::unchanged);
}

/**
 * @brief Only the top-level name changes: not one inside a nested section, not a key that only contains "name";
 *        comments, conditions, escapes and bare words are read as Steam reads them.
 */
TEST(GameLinkPadIdentity, SteamNameOnlyAtTopLevel) {
  const auto text =
    "// written by Steam\n"
    "ControllerPersonalization\n"
    "{\n"
    "\t\"nested\" { \"name\" \"inner\" { \"deeper\" \"1\" } }\n"
    "\t\"username\"\t\"x\" [$WIN32]\n"
    "\t\"NAME\"\t\t\"Old \\\"quoted\\\" \\\\ \\n name\"\n"
    "}\n"s;
  const auto edit = pad::set_steam_controller_name(text, "New");
  ASSERT_EQ(edit.result, pad::name_edit_t::result_e::changed);
  EXPECT_NE(edit.text.find("\"name\" \"inner\""), std::string::npos);
  EXPECT_NE(edit.text.find("\"username\"\t\"x\""), std::string::npos);
  EXPECT_NE(edit.text.find("\"NAME\"\t\t\"New\"\n}"), std::string::npos);

  const auto bare = pad::set_steam_controller_name("Root\n{\n\tname Old\n}\n", "New");
  ASSERT_EQ(bare.result, pad::name_edit_t::result_e::changed);
  EXPECT_EQ(bare.text, "Root\n{\n\tname \"New\"\n}\n");
}

/**
 * @brief A file that is not one section of key-value pairs is left alone.
 */
TEST(GameLinkPadIdentity, LeavesOtherFilesAlone) {
  using result_e = pad::name_edit_t::result_e;
  EXPECT_EQ(pad::set_steam_controller_name("{ }", "x").result, result_e::invalid);
  EXPECT_EQ(pad::set_steam_controller_name("\"Root\" \"value\"", "x").result, result_e::invalid);
  EXPECT_EQ(pad::set_steam_controller_name("\"Root\" {", "x").result, result_e::invalid);
  EXPECT_EQ(pad::set_steam_controller_name("\"Root\" { \"name\"", "x").result, result_e::invalid);
  EXPECT_EQ(pad::set_steam_controller_name("\"Root\" { \"name\" \"open", "x").result, result_e::invalid);
  EXPECT_EQ(pad::set_steam_controller_name("\"Root\" { { } }", "x").result, result_e::invalid);
  EXPECT_EQ(pad::set_steam_controller_name("\"Root\" { \"a\" { \"b\" ", "x").result, result_e::invalid);
}

/**
 * @brief The store keeps one table per session, replaces it, and forgets it on clear.
 */
TEST(GameLinkPadIdentity, StoreKeepsTablesPerSession) {
  pad::identity_store_t store;
  store.set("client-a", {{0, {"a0", "8BitDo", 3, eightbitdo}}});
  store.set("client-b", {{0, {"b0", "Other", 1, std::nullopt}}});
  ASSERT_TRUE(store.find("client-a", 0));
  EXPECT_EQ(store.find("client-a", 0)->name, "8BitDo");
  EXPECT_EQ(store.find("client-b", 0)->id, "b0");
  EXPECT_FALSE(store.find("client-a", 1));
  EXPECT_FALSE(store.find("client-c", 0));

  store.set("client-a", {{1, {"a1", "GameSir", 3, gamesir}}});
  EXPECT_FALSE(store.find("client-a", 0));
  EXPECT_EQ(store.find("client-a", 1)->address, gamesir);

  store.clear("client-a");
  store.clear("client-c");
  EXPECT_FALSE(store.find("client-a", 1));
  EXPECT_TRUE(store.find("client-b", 0));
  EXPECT_EQ(&pad::identities(), &pad::identities());
}

/**
 * @brief A pad given an address reports it everywhere: serial string, Switch Pro device info, DualSense pairing info.
 */
TEST(GameLinkPadIdentity, PadsReportTheirAddress) {
  EXPECT_EQ(pad::serial_number(eightbitdo), L"021a2b3c4d5e");
  for (const unsigned node : {0u, 4u, 8u}) {
    EXPECT_EQ(pad::make_device(node, eightbitdo)->serial(), L"021a2b3c4d5e");
    EXPECT_EQ(pad::make_device(node)->serial(), pad::serial_number(node));
  }

  pad::switch_pro_t switch_pro {gamesir};
  std::vector<std::uint8_t> request(pad::output_report_size, 0);
  request[0] = pad::output_rumble_subcommand;
  request[10] = pad::sub_request_device_info;
  ASSERT_TRUE(switch_pro.handle_output(request.data(), request.size()));
  bool found = false;
  while (const auto report = switch_pro.next_report()) {
    if ((*report)[0] == pad::report_subcommand_reply && (*report)[14] == pad::sub_request_device_info) {
      EXPECT_TRUE(std::equal(gamesir.begin(), gamesir.end(), report->begin() + 15 + 4));
      found = true;
    }
  }
  EXPECT_TRUE(found);

  pad::dualsense_t dualsense {gamesir};
  const auto pairing = dualsense.get_feature(pad::dualsense::feature_pairing);
  ASSERT_TRUE(pairing);
  EXPECT_EQ((*pairing)[1], gamesir[5]);
  EXPECT_EQ((*pairing)[6], gamesir[0]);
}

namespace {
  /**
   * @brief A temporary folder, removed with everything in it at the end of the test.
   */
  struct temp_folder_t {
    std::filesystem::path path = std::filesystem::temp_directory_path() / ("gamelink-pad-identity-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));  ///< The folder.

    temp_folder_t() {
      std::filesystem::create_directories(path);
    }

    ~temp_folder_t() {
      std::error_code ec;
      std::filesystem::remove_all(path, ec);
    }

    temp_folder_t(const temp_folder_t &) = delete;
    temp_folder_t &operator=(const temp_folder_t &) = delete;
  };

  /**
   * @brief Read a whole file.
   * @param file The file.
   * @return Its contents.
   */
  std::string read_file(const std::filesystem::path &file) {
    std::ifstream in {file, std::ios::binary};
    std::ostringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
  }

  /**
   * @brief Write a whole file.
   * @param file The file.
   * @param text Its contents.
   */
  void write_file(const std::filesystem::path &file, std::string_view text) {
    std::ofstream out {file, std::ios::binary | std::ios::trunc};
    out << text;
  }
}  // namespace

/**
 * @brief Steam's controller folder: the active user's, else the only account's, else none.
 */
TEST(GameLinkPadIdentity, FindsSteamControllerFolder) {
  temp_folder_t steam;
  const auto configs = steam.path / "steamapps" / "common" / "Steam Controller Configs";
  EXPECT_EQ(pad::steam_controller_config_folder({}, 0), std::filesystem::path {});
  EXPECT_EQ(pad::steam_controller_config_folder(steam.path, 0), std::filesystem::path {});

  std::filesystem::create_directories(configs / "1927200940" / "config");
  std::filesystem::create_directories(configs / "notanaccount" / "config");
  std::filesystem::create_directories(configs / "42");  // No config folder.
  EXPECT_EQ(pad::steam_controller_config_folder(steam.path, 0), configs / "1927200940" / "config");
  EXPECT_EQ(pad::steam_controller_config_folder(steam.path, 7), configs / "1927200940" / "config");

  std::filesystem::create_directories(configs / "555" / "config");
  EXPECT_EQ(pad::steam_controller_config_folder(steam.path, 0), std::filesystem::path {});
  EXPECT_EQ(pad::steam_controller_config_folder(steam.path, 555), configs / "555" / "config");
}

/**
 * @brief The name goes into the controller's file, keeping the rest; a missing file is created; Xbox pads and
 *        foreign files are left alone.
 */
TEST(GameLinkPadIdentity, WritesSteamControllerName) {
  temp_folder_t folder;
  const auto file = folder.path / "preferences_NSP021a2b3c4d5e.vdf";
  write_file(file, steam_preferences);
  using result_e = pad::steam_name_result_e;
  EXPECT_EQ(pad::write_steam_controller_name(folder.path, pad::kind_e::switch_pro, eightbitdo, "8BitDo"), result_e::written);
  EXPECT_NE(read_file(file).find("\t\"name\"\t\t\"8BitDo\"\n\t\"guide_brightness\""), std::string::npos);
  EXPECT_FALSE(std::filesystem::exists(folder.path / "preferences_NSP021a2b3c4d5e.vdf.gamelink"));
  EXPECT_EQ(pad::write_steam_controller_name(folder.path, pad::kind_e::switch_pro, eightbitdo, "8BitDo"), result_e::unchanged);

  EXPECT_EQ(pad::write_steam_controller_name(folder.path, pad::kind_e::dualsense, gamesir, "GameSir"), result_e::written);
  EXPECT_EQ(read_file(folder.path / "preferences_DS026f7a8b9cad.vdf"), "\"ControllerPersonalization\"\n{\n\t\"name\"\t\t\"GameSir\"\n}\n");

  EXPECT_EQ(pad::write_steam_controller_name(folder.path, pad::kind_e::xbox, gamesir, "GameSir"), result_e::no_id);

  write_file(folder.path / "preferences_NSP026f7a8b9cad.vdf", "{ }");
  EXPECT_EQ(pad::write_steam_controller_name(folder.path, pad::kind_e::switch_pro, gamesir, "GameSir"), result_e::invalid);
  EXPECT_EQ(read_file(folder.path / "preferences_NSP026f7a8b9cad.vdf"), "{ }");

  EXPECT_EQ(pad::write_steam_controller_name(folder.path / "missing", pad::kind_e::switch_pro, gamesir, "GameSir"), result_e::failed);
  // A folder where the file should be cannot be read.
  std::filesystem::create_directories(folder.path / "preferences_DS020000000001.vdf");
  EXPECT_EQ(pad::write_steam_controller_name(folder.path, pad::kind_e::dualsense, pad::address_t {0x02, 0, 0, 0, 0, 0x01}, "x"), result_e::failed);
}
