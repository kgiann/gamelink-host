/**
 * @file tests/unit/test_gamelink_steam.cpp
 * @brief Tests for reading the local Steam library: VDF parsing, manifests, library scan and artwork.
 */

// test includes
#include "../tests_common.h"

// standard includes
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

// local includes
#include <src/gamelink/steam.h>

using namespace std::literals;
namespace steam = gamelink::steam;

namespace {
  /**
   * @brief Read a fixture file from `tests/fixtures/gamelink/steam`.
   *
   * @param name File name.
   * @return Its contents.
   */
  std::string fixture(const std::string &name) {
    std::ifstream in {std::filesystem::path {SUNSHINE_SOURCE_DIR} / "tests" / "fixtures" / "gamelink" / "steam" / name, std::ios::binary};
    return {std::istreambuf_iterator<char> {in}, std::istreambuf_iterator<char> {}};
  }

  /**
   * @brief Write a file, creating its folder.
   *
   * @param file File.
   * @param contents Contents.
   */
  void write_file(const std::filesystem::path &file, const std::string &contents) {
    std::filesystem::create_directories(file.parent_path());
    std::ofstream {file, std::ios::binary | std::ios::trunc} << contents;
  }

  /**
   * @brief A path as UTF-8 text with `\` and `"` escaped for a VDF file.
   *
   * @param path Path.
   * @return Escaped text.
   */
  std::string vdf_escape(const std::filesystem::path &path) {
    const auto text = path.u8string();
    std::string result;
    for (const auto ch : text) {
      if (ch == u8'\\' || ch == u8'"') {
        result += '\\';
      }
      result += static_cast<char>(ch);
    }
    return result;
  }

  /**
   * @brief Fixture with a Steam installation and a second library in a temporary folder.
   */
  class GameLinkSteamLibraryTest: public testing::Test {
  protected:
    /**
     * @brief Create an empty temporary folder.
     */
    void SetUp() override {
      base_ = std::filesystem::temp_directory_path() / "sunshine_test_gamelink_steam";  // NOSONAR(cpp:S5443): safe for tests
      std::filesystem::remove_all(base_);
      root_ = base_ / "Steam";
      library_ = base_ / "SteamLibrary";
      std::filesystem::create_directories(root_ / "steamapps");
    }

    /**
     * @brief Remove the temporary folder.
     */
    void TearDown() override {
      std::error_code ec;
      std::filesystem::remove_all(base_, ec);
    }

    /**
     * @brief Install a fixture manifest into a library, with its game folder.
     *
     * @param library Library folder.
     * @param manifest Fixture manifest file name.
     * @param install_dir Game folder to create under `steamapps/common`, or empty for none.
     */
    void install(const std::filesystem::path &library, const std::string &manifest, const std::u8string &install_dir) const {
      write_file(library / "steamapps" / manifest, fixture(manifest));
      if (!install_dir.empty()) {
        std::filesystem::create_directories(library / "steamapps" / "common" / std::filesystem::path {install_dir});
      }
    }

    /**
     * @brief Write `libraryfolders.vdf` listing the Steam folder (spelled differently) and the second library.
     */
    void write_library_folders() const {
      write_file(
        root_ / "steamapps" / "libraryfolders.vdf",
        "\"libraryfolders\"\n{\n"
        "\t\"0\"\n\t{\n\t\t\"path\"\t\t\"" +
          vdf_escape(root_ / "") +
          "\"\n\t}\n"
          "\t\"1\"\n\t{\n\t\t\"path\"\t\t\"" +
          vdf_escape(library_) + "\"\n\t}\n}\n"
      );
    }

    /**
     * @brief Create an empty artwork file in Steam's library cache.
     *
     * @param relative Path under `appcache/librarycache`.
     */
    void art(const std::string &relative) const {
      write_file(root_ / "appcache" / "librarycache" / relative, "img");
    }

    std::filesystem::path base_;  ///< Temporary folder.
    std::filesystem::path root_;  ///< Steam installation.
    std::filesystem::path library_;  ///< Second library.
  };
}  // namespace

TEST(GameLinkSteamVdfTest, ParsesNestedSectionsEscapesAndComments) {
  const auto document = steam::parse_vdf("// a comment\n\"Root\"\n{\n  \"key\" \"va\\\"lue\\\\\" // trailing\n  bare value\n  \"tab\" \"a\\tb\\nc\"\n  \"Inner\" { \"x\" \"1\" }\n}\n");
  ASSERT_TRUE(document);
  ASSERT_EQ(document->children.size(), 1u);
  const auto *root = document->find("root");
  ASSERT_NE(root, nullptr);
  EXPECT_TRUE(root->section);
  EXPECT_EQ(root->get("KEY"), "va\"lue\\");
  EXPECT_EQ(root->get("bare"), "value");
  EXPECT_EQ(root->get("tab"), "a\tb\nc");
  const auto *inner = root->find("inner");
  ASSERT_NE(inner, nullptr);
  EXPECT_EQ(inner->get("x"), "1");
  EXPECT_EQ(root->get("inner"), "");
  EXPECT_EQ(root->get("missing"), "");
  EXPECT_EQ(root->find("missing"), nullptr);
}

TEST(GameLinkSteamVdfTest, SkipsConditionsAndAByteOrderMark) {
  const auto document = steam::parse_vdf("\xEF\xBB\xBF\"a\" \"1\" [$WIN32]\n\"b\" [$OSX] { \"c\" \"2\" }\n");
  ASSERT_TRUE(document);
  EXPECT_EQ(document->get("a"), "1");
  ASSERT_NE(document->find("b"), nullptr);
  EXPECT_EQ(document->find("b")->get("c"), "2");
}

TEST(GameLinkSteamVdfTest, RejectsMalformedText) {
  for (const auto *text : {"\"a\" {", "\"a\" \"1\" }", "\"a\"", "{ \"a\" \"1\" }", "\"a\" \"unterminated", "\"a\" { \"b\" }"}) {
    EXPECT_FALSE(steam::parse_vdf(text)) << text;
  }
  EXPECT_TRUE(steam::parse_vdf(""));
  std::string deep;
  for (int i = 0; i < 100; ++i) {
    deep += "\"k\" { ";
  }
  for (int i = 0; i < 100; ++i) {
    deep += "} ";
  }
  EXPECT_FALSE(steam::parse_vdf(deep));
}

TEST(GameLinkSteamVdfTest, ParsesNumbersAndAppIds) {
  EXPECT_EQ(steam::parse_number("1795853465"), 1795853465u);
  EXPECT_EQ(steam::parse_number("0"), 0u);
  EXPECT_FALSE(steam::parse_number(""));
  EXPECT_FALSE(steam::parse_number("-1"));
  EXPECT_FALSE(steam::parse_number("12a"));
  EXPECT_FALSE(steam::parse_number(" 1"));
  EXPECT_EQ(steam::parse_app_id("367520"), 367520u);
  EXPECT_EQ(steam::parse_app_id("4294967295"), 4294967295u);
  EXPECT_FALSE(steam::parse_app_id("0"));
  EXPECT_FALSE(steam::parse_app_id("4294967296"));
  EXPECT_FALSE(steam::parse_app_id("../1"));
}

TEST(GameLinkSteamVdfTest, ReadsLibraryFoldersInBothLayouts) {
  const auto current = steam::parse_library_folders(fixture("libraryfolders.vdf"));
  ASSERT_EQ(current.size(), 2u);
  EXPECT_EQ(current[0], std::filesystem::path {u8"C:\\Program Files (x86)\\Steam"});
  EXPECT_EQ(current[1], std::filesystem::path {u8"D:\\SteamLibrary"});

  const auto old = steam::parse_library_folders(fixture("libraryfolders_old.vdf"));
  ASSERT_EQ(old.size(), 2u);
  EXPECT_EQ(old[0], std::filesystem::path {u8"D:\\SteamLibrary"});
  EXPECT_EQ(old[1], std::filesystem::path {u8"E:\\Games\\Steam"});

  EXPECT_TRUE(steam::parse_library_folders("\"libraryfolders\" {").empty());
  EXPECT_TRUE(steam::parse_library_folders("\"other\" { \"0\" \"C:\\\\x\" }").empty());
  EXPECT_TRUE(steam::parse_library_folders("\"libraryfolders\" \"value\"").empty());
  EXPECT_TRUE(steam::parse_library_folders("\"libraryfolders\" { \"0\" { \"label\" \"x\" } }").empty());
}

TEST(GameLinkSteamManifestTest, ReadsTheFieldsTheLibraryNeeds) {
  const auto manifest = steam::parse_manifest(fixture("appmanifest_367520.acf"));
  ASSERT_TRUE(manifest);
  EXPECT_EQ(manifest->id, 367520u);
  EXPECT_EQ(manifest->name, "Hollow Knight");
  EXPECT_EQ(manifest->install_dir, "Hollow Knight");
  EXPECT_EQ(manifest->state_flags, steam::state_fully_installed);
  EXPECT_EQ(manifest->last_played, 1795853465u);

  const auto utf8 = steam::parse_manifest(fixture("appmanifest_1817070.acf"));
  ASSERT_TRUE(utf8);
  EXPECT_EQ(utf8->name, "Marvel\xE2\x80\x99s Spider-Man Remastered");
  EXPECT_EQ(utf8->last_played, 0u);

  const auto update = steam::parse_manifest(fixture("appmanifest_105600.acf"));
  ASSERT_TRUE(update);
  EXPECT_EQ(update->state_flags, 6u);
  EXPECT_NE(update->state_flags & steam::state_needs_update, 0u);
  EXPECT_EQ(manifest->state_flags & steam::state_needs_update, 0u);
}

TEST(GameLinkSteamManifestTest, RejectsManifestsWithoutAnAppId) {
  EXPECT_FALSE(steam::parse_manifest("\"AppState\" { \"name\" \"x\" }"));
  EXPECT_FALSE(steam::parse_manifest("\"AppState\" { \"appid\" \"0\" }"));
  EXPECT_FALSE(steam::parse_manifest("\"AppState\" \"1\""));
  EXPECT_FALSE(steam::parse_manifest("\"Other\" { \"appid\" \"1\" }"));
  EXPECT_FALSE(steam::parse_manifest("\"AppState\" {"));
  const auto bare = steam::parse_manifest("\"AppState\" { \"appid\" \"7\" \"StateFlags\" \"x\" }");
  ASSERT_TRUE(bare);
  EXPECT_EQ(bare->state_flags, 0u);
  EXPECT_EQ(bare->name, "");
}

TEST(GameLinkSteamManifestTest, RecognisesSteamsTools) {
  EXPECT_TRUE(steam::is_tool(*steam::parse_manifest(fixture("appmanifest_228980.acf"))));
  EXPECT_FALSE(steam::is_tool(*steam::parse_manifest(fixture("appmanifest_367520.acf"))));
  EXPECT_TRUE(steam::is_tool({1628350, "Steam Linux Runtime 3.0 (sniper)"}));
  EXPECT_TRUE(steam::is_tool({2348590, "Proton 8.0"}));
  EXPECT_TRUE(steam::is_tool({1, "Steam Linux Runtime - Soldier"}));
  EXPECT_TRUE(steam::is_tool({250820, "SteamVR"}));
  EXPECT_FALSE(steam::is_tool({1118310, "RetroArch"}));
  EXPECT_FALSE(steam::is_tool({2, "Protonaut"}));
}

TEST(GameLinkSteamArtTest, KindsHaveNamesThatParseBack) {
  for (unsigned i = 0; i < static_cast<unsigned>(steam::art_e::count); ++i) {
    const auto kind = static_cast<steam::art_e>(i);
    EXPECT_FALSE(steam::art_name(kind).empty());
    EXPECT_EQ(steam::parse_art(steam::art_name(kind)), kind);
  }
  EXPECT_EQ(steam::art_name(steam::art_e::count), "");
  EXPECT_FALSE(steam::parse_art("Portrait"));
  EXPECT_FALSE(steam::parse_art("../header"));
  EXPECT_EQ(steam::art_list({}), "");
  EXPECT_EQ(steam::art_list({steam::art_e::portrait, steam::art_e::icon}), "portrait,icon");
}

TEST(GameLinkSteamArtTest, ContentTypesFollowTheExtension) {
  EXPECT_EQ(steam::image_content_type("a/library_600x900.jpg"), "image/jpeg");
  EXPECT_EQ(steam::image_content_type("a/x.JPEG"), "image/jpeg");
  EXPECT_EQ(steam::image_content_type("a/logo.png"), "image/png");
  EXPECT_EQ(steam::image_content_type("a/x.webp"), "image/webp");
  EXPECT_EQ(steam::image_content_type("a/x.gif"), "application/octet-stream");
}

TEST(GameLinkSteamArtTest, LaunchUrlUsesRunGameId) {
  EXPECT_EQ(steam::launch_url(367520), "steam://rungameid/367520");
}

TEST(GameLinkSteamArtTest, DetailsUrlNavigatesToTheLibraryPage) {
  EXPECT_EQ(steam::details_url(367520), "steam://nav/games/details/367520");
}

TEST_F(GameLinkSteamLibraryTest, FindsArtInFlatHashedAndLegacyLayouts) {
  const auto cache = root_ / "appcache" / "librarycache";
  // Flat layout, as for Terraria on g1.
  art("105600/library_600x900.jpg");
  art("105600/header.jpg");
  art("105600/library_hero.jpg");
  art("105600/logo.png");
  art("105600/858961e95fbf869f136e1770d586e0caefd4cfac.jpg");
  EXPECT_EQ(steam::find_art(root_, 105600, steam::art_e::portrait), cache / "105600" / "library_600x900.jpg");
  EXPECT_EQ(steam::find_art(root_, 105600, steam::art_e::header), cache / "105600" / "header.jpg");
  EXPECT_EQ(steam::find_art(root_, 105600, steam::art_e::hero), cache / "105600" / "library_hero.jpg");
  EXPECT_EQ(steam::find_art(root_, 105600, steam::art_e::logo), cache / "105600" / "logo.png");
  EXPECT_EQ(steam::find_art(root_, 105600, steam::art_e::icon), cache / "105600" / "858961e95fbf869f136e1770d586e0caefd4cfac.jpg");

  // Hash folders, as for Hollow Knight on g1: a capsule instead of library_600x900.
  art("367520/f6ab055c2366237200b1a31cccbd6cf81e436d72.jpg");
  art("367520/1eebc7e077ee345f126df35cd99c124273c4e4e3/library_capsule.jpg");
  art("367520/3c3489495136b26b34f8a9543c7f5645b99d388c/header.jpg");
  art("367520/0daf3933d392d7bb7c5a890917e20c917fcc458e/library_hero.jpg");
  EXPECT_EQ(steam::find_art(root_, 367520, steam::art_e::portrait), cache / "367520" / "1eebc7e077ee345f126df35cd99c124273c4e4e3" / "library_capsule.jpg");
  EXPECT_EQ(steam::find_art(root_, 367520, steam::art_e::header), cache / "367520" / "3c3489495136b26b34f8a9543c7f5645b99d388c" / "header.jpg");
  EXPECT_FALSE(steam::find_art(root_, 367520, steam::art_e::logo));

  // A 2x portrait wins over the others; a file that is not a hashed icon is not the icon.
  art("367520/aa/library_600x900_2x.jpg");
  EXPECT_EQ(steam::find_art(root_, 367520, steam::art_e::portrait), cache / "367520" / "aa" / "library_600x900_2x.jpg");
  art("990080/notanicon.jpg");
  EXPECT_FALSE(steam::find_art(root_, 990080, steam::art_e::icon));

  // Old clients kept everything flat in the cache folder.
  art("440_library_600x900.jpg");
  art("440_icon.jpg");
  EXPECT_EQ(steam::find_art(root_, 440, steam::art_e::portrait), cache / "440_library_600x900.jpg");
  EXPECT_EQ(steam::find_art(root_, 440, steam::art_e::icon), cache / "440_icon.jpg");

  EXPECT_FALSE(steam::find_art(root_, 12345, steam::art_e::portrait));
  EXPECT_FALSE(steam::find_art(root_, 12345, steam::art_e::icon));
  EXPECT_FALSE(steam::find_art(root_, 0, steam::art_e::portrait));
  EXPECT_FALSE(steam::find_art(root_, 105600, steam::art_e::count));
}

TEST_F(GameLinkSteamLibraryTest, ScansInstalledGamesOfEveryLibrary) {
  install(root_, "appmanifest_367520.acf", u8"Hollow Knight");
  install(root_, "appmanifest_105600.acf", u8"Terraria");
  install(root_, "appmanifest_228980.acf", u8"Steamworks Shared");
  install(library_, "appmanifest_1817070.acf", u8"Marvel's Spider-Man Remastered");
  write_library_folders();
  art("367520/1eebc7e077ee345f126df35cd99c124273c4e4e3/library_capsule.jpg");
  art("367520/f6ab055c2366237200b1a31cccbd6cf81e436d72.jpg");

  const auto games = steam::scan_library(root_);
  ASSERT_EQ(games.size(), 3u);
  // Newest first; never played last.
  EXPECT_EQ(games[0].id, 367520u);
  EXPECT_EQ(games[0].name, "Hollow Knight");
  EXPECT_EQ(games[0].last_played, 1795853465u);
  EXPECT_FALSE(games[0].needs_update);
  EXPECT_EQ(steam::art_list(games[0].art), "portrait,icon");
  EXPECT_EQ(games[1].id, 105600u);
  EXPECT_TRUE(games[1].needs_update);
  EXPECT_TRUE(games[1].art.empty());
  EXPECT_EQ(games[2].id, 1817070u);
  EXPECT_EQ(games[2].name, "Marvel\xE2\x80\x99s Spider-Man Remastered");

  EXPECT_NE(steam::find_game(games, 1817070), nullptr);
  EXPECT_EQ(steam::find_game(games, 228980), nullptr);
  EXPECT_EQ(steam::find_game(games, 1), nullptr);
}

TEST_F(GameLinkSteamLibraryTest, SkipsManifestsThatAreNotReadyToPlay) {
  install(root_, "appmanifest_367520.acf", u8"");  // install folder missing: uninstalled or moved
  write_file(root_ / "steamapps" / "appmanifest_1.acf", "\"AppState\" { \"appid\" \"1\" \"name\" \"Downloading\" \"StateFlags\" \"1026\" \"installdir\" \"One\" }");
  std::filesystem::create_directories(root_ / "steamapps" / "common" / "One");
  write_file(root_ / "steamapps" / "appmanifest_2.acf", "\"AppState\" { \"appid\" \"2\" \"StateFlags\" \"4\" }");
  write_file(root_ / "steamapps" / "appmanifest_3.acf", "broken {");
  write_file(root_ / "steamapps" / "appmanifest_4.acf", "\"AppState\" { \"appid\" \"4\" \"StateFlags\" \"4\" \"installdir\" \"Four\" }");
  std::filesystem::create_directories(root_ / "steamapps" / "common" / "Four");
  write_file(root_ / "steamapps" / "notes.txt", "x");

  const auto games = steam::scan_library(root_);
  ASSERT_EQ(games.size(), 1u);
  EXPECT_EQ(games[0].id, 4u);
  EXPECT_EQ(games[0].name, "4");  // a manifest without a name falls back to the app ID
}

TEST_F(GameLinkSteamLibraryTest, ListsAGameInTwoLibrariesOnceAndSortsTiesByName) {
  write_file(root_ / "steamapps" / "appmanifest_10.acf", "\"AppState\" { \"appid\" \"10\" \"name\" \"Beta\" \"StateFlags\" \"4\" \"installdir\" \"B\" }");
  write_file(root_ / "steamapps" / "appmanifest_11.acf", "\"AppState\" { \"appid\" \"11\" \"name\" \"Alpha\" \"StateFlags\" \"4\" \"installdir\" \"A\" }");
  write_file(library_ / "steamapps" / "appmanifest_10.acf", "\"AppState\" { \"appid\" \"10\" \"name\" \"Beta copy\" \"StateFlags\" \"4\" \"installdir\" \"B\" }");
  for (const auto &folder : {root_ / "steamapps" / "common" / "A", root_ / "steamapps" / "common" / "B", library_ / "steamapps" / "common" / "B"}) {
    std::filesystem::create_directories(folder);
  }
  write_library_folders();

  const auto games = steam::scan_library(root_);
  ASSERT_EQ(games.size(), 2u);
  EXPECT_EQ(games[0].name, "Alpha");
  EXPECT_EQ(games[1].name, "Beta");
}

TEST_F(GameLinkSteamLibraryTest, MissingSteamFolderGivesAnEmptyLibrary) {
  EXPECT_TRUE(steam::scan_library(base_ / "nowhere").empty());
}
