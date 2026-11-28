/**
 * @file tests/unit/test_gamelink_appinfo.cpp
 * @brief Tests for reading logo positions from Steam's binary app info cache.
 */

// test includes
#include "../tests_common.h"

// standard includes
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

// local includes
#include <src/gamelink/appinfo.h>

using namespace std::literals;
namespace steam = gamelink::steam;

namespace {
  /**
   * @brief The synthetic version 29 `appinfo.vdf` in `tests/fixtures/gamelink/steam`.
   *
   * It holds Hollow Knight (string percentages), Hogwarts Legacy (integer width, float height), GTA V (UpperLeft),
   * RetroArch (a pin without sizes), Terraria (no logo position), an app whose logo position has no pin, and an app with a wide string, which is not
   * read.
   *
   * @return Its contents.
   */
  std::string fixture() {
    std::ifstream in {std::filesystem::path {SUNSHINE_SOURCE_DIR} / "tests" / "fixtures" / "gamelink" / "steam" / "appinfo.vdf", std::ios::binary};
    return {std::istreambuf_iterator<char> {in}, std::istreambuf_iterator<char> {}};
  }

  /**
   * @brief Little-endian bytes of an integer.
   *
   * @tparam T Integer type.
   * @param value Value.
   * @return Bytes.
   */
  template<class T>
  std::string le(T value) {
    std::string bytes(sizeof(T), '\0');
    for (std::size_t i = 0; i < sizeof(T); ++i) {
      bytes[i] = static_cast<char>((static_cast<std::uint64_t>(value) >> (8 * i)) & 0xFF);
    }
    return bytes;
  }

  /**
   * @brief A binary KeyValues entry with its key inline, as in version 28.
   *
   * @param type Entry type.
   * @param key Key.
   * @param payload Value bytes, or the entries of a section with its end marker.
   * @return Bytes.
   */
  std::string entry(char type, const std::string &key, const std::string &payload) {
    return std::string(1, type) + key + '\0' + payload;
  }

  /**
   * @brief A binary KeyValues section with its key inline.
   *
   * @param key Key.
   * @param entries Entries.
   * @return Bytes, with the end marker.
   */
  std::string section(const std::string &key, const std::string &entries) {
    return entry('\x00', key, entries + '\x08');
  }

  /**
   * @brief A binary KeyValues string entry with its key inline.
   *
   * @param key Key.
   * @param value Value.
   * @return Bytes.
   */
  std::string text(const std::string &key, const std::string &value) {
    return entry('\x01', key, value + '\0');
  }

  /**
   * @brief One app of a version 28 or 29 file: ID, size, a zeroed header and its data.
   *
   * @param app_id App ID.
   * @param data Binary KeyValues data, with the top-level end marker.
   * @return Bytes.
   */
  std::string app(std::uint32_t app_id, const std::string &data) {
    const std::string header(4 + 4 + 8 + 20 + 4 + 20, '\0');
    return le(app_id) + le(static_cast<std::uint32_t>(header.size() + data.size())) + header + data;
  }

  /**
   * @brief Data of an app with a logo position, keys inline.
   *
   * @param pinned `pinned_position`.
   * @return Bytes, with the top-level end marker.
   */
  std::string logo_app(const std::string &pinned) {
    return section("appinfo", section("common", section("library_assets", section("logo_position", text("pinned_position", pinned) + text("width_pct", "40") + text("height_pct", "60"))))) + '\x08';
  }

  /**
   * @brief A version 28 file.
   *
   * @param apps Apps, from app().
   * @param terminate Whether to end the list with app ID 0.
   * @return Bytes.
   */
  std::string v28(const std::string &apps, bool terminate = true) {
    return le(steam::appinfo_magic_v28) + le(1u) + apps + (terminate ? le(0u) : ""s);
  }

  /**
   * @brief Temporary Steam folder for the cache tests.
   */
  class GameLinkSteamAppinfoCacheTest: public ::testing::Test {
  protected:
    /**
     * @brief Create an empty temporary folder.
     */
    void SetUp() override {
      root_ = std::filesystem::temp_directory_path() / "sunshine_test_gamelink_appinfo";  // NOSONAR(cpp:S5443): safe for tests
      std::filesystem::remove_all(root_);
      std::filesystem::create_directories(root_ / "appcache");
    }

    /**
     * @brief Remove the temporary folder.
     */
    void TearDown() override {
      std::error_code ec;
      std::filesystem::remove_all(root_, ec);
    }

    /**
     * @brief Write `appcache/appinfo.vdf`.
     *
     * @param data Contents.
     */
    void write(const std::string &data) const {
      std::ofstream {root_ / "appcache" / "appinfo.vdf", std::ios::binary | std::ios::trunc} << data;
    }

    std::filesystem::path root_;  ///< Temporary Steam folder.
  };
}  // namespace

TEST(GameLinkSteamAppinfoTest, ReadsLogoPositionsFromAVersion29File) {
  const auto positions = steam::parse_appinfo_logo_positions(fixture());
  ASSERT_TRUE(positions);
  ASSERT_EQ(positions->size(), 4u);

  const auto &hollow = positions->at(367520);
  EXPECT_EQ(hollow.pinned, "BottomLeft");
  EXPECT_EQ(hollow.width_pct, "50.16704805491991");
  EXPECT_EQ(hollow.height_pct, "95.44072969473842");

  const auto &hogwarts = positions->at(990080);
  EXPECT_EQ(hogwarts.pinned, "CenterCenter");
  EXPECT_EQ(hogwarts.width_pct, "30");
  EXPECT_EQ(hogwarts.height_pct, "75.5");

  const auto &gta = positions->at(3240220);
  EXPECT_EQ(gta.pinned, "UpperLeft");
  EXPECT_EQ(gta.width_pct, "36.4");
  EXPECT_EQ(gta.height_pct, "100");

  const auto &retroarch = positions->at(1118310);
  EXPECT_EQ(retroarch.pinned, "BottomLeft");
  EXPECT_TRUE(retroarch.width_pct.empty());
  EXPECT_TRUE(retroarch.height_pct.empty());

  EXPECT_FALSE(positions->contains(105600));  // no logo position
  EXPECT_FALSE(positions->contains(1817070));  // no pinned_position
  EXPECT_FALSE(positions->contains(400));  // data with a wide string
}

TEST(GameLinkSteamAppinfoTest, ReadsAVersion28FileWithInlineKeys) {
  const auto positions = steam::parse_appinfo_logo_positions(v28(app(1118310, logo_app("BottomLeft")) + app(70, logo_app("BottomCenter"))));
  ASSERT_TRUE(positions);
  ASSERT_EQ(positions->size(), 2u);
  EXPECT_EQ(positions->at(1118310).pinned, "BottomLeft");
  EXPECT_EQ(positions->at(1118310).width_pct, "40");
  EXPECT_EQ(positions->at(1118310).height_pct, "60");
  EXPECT_EQ(positions->at(70).pinned, "BottomCenter");

  EXPECT_EQ(steam::parse_appinfo_logo_positions(v28(""))->size(), 0u);
}

TEST(GameLinkSteamAppinfoTest, RejectsUnknownVersions) {
  auto data = fixture();
  data[0] = 0x27;  // version 27, which has no binary checksum
  EXPECT_FALSE(steam::parse_appinfo_logo_positions(data));
  data[0] = 0x2A;  // a version newer than 29
  EXPECT_FALSE(steam::parse_appinfo_logo_positions(data));
  EXPECT_FALSE(steam::parse_appinfo_logo_positions(""));
  EXPECT_FALSE(steam::parse_appinfo_logo_positions("\x29\x44\x56\x07"sv));  // no universe
  EXPECT_FALSE(steam::parse_appinfo_logo_positions("not a vdf file at all"sv));
}

TEST(GameLinkSteamAppinfoTest, RejectsTruncatedFiles) {
  const auto data = fixture();
  // Cut inside the string table, at the end of the app list, inside an app, and inside the header.
  for (const auto size : {data.size() - 1, data.size() - 40, std::size_t {300}, std::size_t {20}, std::size_t {12}}) {
    EXPECT_FALSE(steam::parse_appinfo_logo_positions(data.substr(0, size))) << size;
  }

  const auto apps = app(1118310, logo_app("BottomLeft"));
  EXPECT_FALSE(steam::parse_appinfo_logo_positions(v28(apps, false)));  // no app ID 0 at the end
  EXPECT_FALSE(steam::parse_appinfo_logo_positions(v28(apps.substr(0, apps.size() - 1), false)));  // app ends early
  EXPECT_FALSE(steam::parse_appinfo_logo_positions(v28(le(5u) + le(10u) + std::string(10, '\0'))));  // size below the header
  EXPECT_FALSE(steam::parse_appinfo_logo_positions(v28(le(5u))));  // no size
}

TEST(GameLinkSteamAppinfoTest, RejectsBrokenStringTables) {
  auto data = fixture();
  const auto offset = data.size() + 1;
  std::memcpy(data.data() + 8, le(static_cast<std::uint64_t>(offset)).data(), 8);  // table beyond the end
  EXPECT_FALSE(steam::parse_appinfo_logo_positions(data));
  std::memcpy(data.data() + 8, le(std::uint64_t {4}).data(), 8);  // table inside the header
  EXPECT_FALSE(steam::parse_appinfo_logo_positions(data));

  const auto header = le(steam::appinfo_magic_v29) + le(1u) + le(std::uint64_t {20}) + le(0u);
  EXPECT_FALSE(steam::parse_appinfo_logo_positions(header + le(1000u)));  // more strings than bytes
  EXPECT_FALSE(steam::parse_appinfo_logo_positions(header + le(1u) + "key"));  // unterminated string
  EXPECT_FALSE(steam::parse_appinfo_logo_positions(header));  // no count
  EXPECT_EQ(steam::parse_appinfo_logo_positions(header + le(1u) + "key"s + '\0')->size(), 0u);
}

TEST(GameLinkSteamAppinfoTest, SkipsAnAppWhoseDataIsBroken) {
  const auto broken = app(1, "\x01key"s);  // unterminated string, no end marker
  const auto positions = steam::parse_appinfo_logo_positions(v28(broken + app(2, logo_app("UpperCenter"))));
  ASSERT_TRUE(positions);
  ASSERT_EQ(positions->size(), 1u);
  EXPECT_EQ(positions->at(2).pinned, "UpperCenter");

  const auto not_sections = section("appinfo", text("common", "flat")) + '\x08';
  EXPECT_EQ(steam::parse_appinfo_logo_positions(v28(app(3, not_sections)))->size(), 0u);
}

TEST(GameLinkSteamBinaryVdfTest, ReadsEveryNumericTypeAsText) {
  float value = 1.25f;
  std::uint32_t bits;
  std::memcpy(&bits, &value, sizeof(bits));
  const auto data = entry('\x02', "int", le(static_cast<std::uint32_t>(-7))) + entry('\x03', "float", le(bits)) + entry('\x04', "ptr", le(9u)) +
                    entry('\x06', "color", le(0xFF00FF00u)) + entry('\x07', "u64", le(std::uint64_t {12345678901234ull})) +
                    entry('\x0A', "i64", le(static_cast<std::uint64_t>(-5))) + entry('\x00', "alt", text("x", "y") + '\x0B') + '\x08';
  const auto root = steam::parse_binary_vdf(data, nullptr);
  ASSERT_TRUE(root);
  EXPECT_TRUE(root->section);
  EXPECT_EQ(root->get("int"), "-7");
  EXPECT_EQ(root->get("float"), "1.25");
  EXPECT_EQ(root->get("ptr"), "9");
  EXPECT_EQ(root->get("color"), "4278255360");
  EXPECT_EQ(root->get("u64"), "12345678901234");
  EXPECT_EQ(root->get("i64"), "-5");
  ASSERT_NE(root->find("alt"), nullptr);
  EXPECT_EQ(root->find("alt")->get("x"), "y");
}

TEST(GameLinkSteamBinaryVdfTest, ReadsKeysFromAStringTable) {
  const std::vector<std::string> strings {"name", "Hollow Knight", "id"};
  const auto data = "\x01"s + le(0u) + "Hollow Knight"s + '\0' + "\x02"s + le(2u) + le(367520u) + '\x08';
  const auto root = steam::parse_binary_vdf(data, &strings);
  ASSERT_TRUE(root);
  EXPECT_EQ(root->get("name"), "Hollow Knight");
  EXPECT_EQ(root->get("id"), "367520");

  EXPECT_FALSE(steam::parse_binary_vdf("\x01"s + le(3u) + "x"s + '\0' + '\x08', &strings));  // index out of range
  EXPECT_FALSE(steam::parse_binary_vdf("\x01\x00"s, &strings));  // index cut short
}

TEST(GameLinkSteamBinaryVdfTest, RejectsMalformedData) {
  EXPECT_FALSE(steam::parse_binary_vdf("", nullptr));  // no end marker
  EXPECT_FALSE(steam::parse_binary_vdf(text("a", "b"), nullptr));  // no end marker
  EXPECT_FALSE(steam::parse_binary_vdf("\x01key"s, nullptr));  // unterminated key
  EXPECT_FALSE(steam::parse_binary_vdf(entry('\x05', "wide", "a\0\0\0"s) + '\x08', nullptr));  // wide string
  EXPECT_FALSE(steam::parse_binary_vdf(entry('\x09', "odd", "") + '\x08', nullptr));  // unknown type
  for (const char type : {'\x01', '\x02', '\x03', '\x04', '\x07', '\x0A'}) {
    EXPECT_FALSE(steam::parse_binary_vdf(entry(type, "cut", "\x01"), nullptr)) << static_cast<int>(type);  // value cut short
  }
  EXPECT_FALSE(steam::parse_binary_vdf(entry('\x00', "open", text("a", "b")), nullptr));  // unclosed section

  std::string deep = "\x08"s;
  for (int i = 0; i < 40; ++i) {
    deep = section("s", deep.substr(0, deep.size() - 1)) + '\x08';
  }
  EXPECT_FALSE(steam::parse_binary_vdf(deep, nullptr));  // nested too deep
  std::string shallow = "\x08"s;
  for (int i = 0; i < 8; ++i) {
    shallow = section("s", shallow.substr(0, shallow.size() - 1)) + '\x08';
  }
  EXPECT_TRUE(steam::parse_binary_vdf(shallow, nullptr));
}

TEST_F(GameLinkSteamAppinfoCacheTest, ReadsTheFileOnceAndAgainWhenItChanges) {
  EXPECT_TRUE(steam::cached_logo_positions(root_)->empty());  // no file

  write(fixture());
  const auto first = steam::cached_logo_positions(root_);
  ASSERT_EQ(first->size(), 4u);
  EXPECT_EQ(first->at(990080).pinned, "CenterCenter");
  EXPECT_EQ(steam::cached_logo_positions(root_), first);  // unchanged file: same result

  write(v28(app(1118310, logo_app("BottomLeft"))));
  const auto second = steam::cached_logo_positions(root_);
  EXPECT_NE(second, first);
  ASSERT_EQ(second->size(), 1u);
  EXPECT_EQ(second->at(1118310).pinned, "BottomLeft");

  write(fixture().substr(0, 100));  // broken: no positions, kept until the file changes
  const auto broken = steam::cached_logo_positions(root_);
  EXPECT_TRUE(broken->empty());
  EXPECT_EQ(steam::cached_logo_positions(root_), broken);

  EXPECT_TRUE(steam::cached_logo_positions(root_ / "elsewhere")->empty());
}
