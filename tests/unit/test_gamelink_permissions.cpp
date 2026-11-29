/**
 * @file tests/unit/test_gamelink_permissions.cpp
 * @brief Tests for changing `gamelink_permissions.json` from the web UI: request parsing, edits and the file round-trip.
 */

// test includes
#include "../tests_common.h"

// standard includes
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

// lib includes
#include <nlohmann/json.hpp>

// local includes
#include <src/gamelink/actions.h>
#include <src/gamelink/permissions.h>

using namespace std::literals;
namespace actions = gamelink::actions;

namespace {
  /**
   * @brief A file shaped like the one on the host, edited by hand: a future permission, an unknown key, odd order.
   */
  constexpr auto hand_edited = R"({
  "note": "kept as is",
  "default": [],
  "clients": {
    "iPhone - GameLink": ["status", "sleep", "teleport"],
    "GameLink - Apple TV": ["all"],
    "Old iPad": ["status"]
  }
})";

  /**
   * @brief Apply a change and parse the result, failing the test when it is refused.
   *
   * @param contents Current contents.
   * @param change Change.
   * @return The new document, in file order.
   */
  nlohmann::ordered_json edited(std::string_view contents, const actions::permission_change_t &change) {
    std::string error;
    const auto result = actions::edit_permissions(contents, change, error);
    EXPECT_TRUE(result) << error;
    return result ? nlohmann::ordered_json::parse(*result) : nlohmann::ordered_json {};
  }

  /**
   * @brief Parse a request body, failing the test when it is refused.
   *
   * @param body Request body.
   * @return The change.
   */
  actions::permission_change_t parsed(std::string_view body) {
    std::string error;
    const auto change = actions::parse_permission_change(body, error);
    EXPECT_TRUE(change) << error;
    return change.value_or(actions::permission_change_t {});
  }

  /**
   * @brief Error message for a refused request body.
   *
   * @param body Request body.
   * @return The error; empty when the body was accepted.
   */
  std::string refused(std::string_view body) {
    std::string error;
    return actions::parse_permission_change(body, error) ? std::string {} : error;
  }

  /**
   * @brief Fixture with a temporary permissions file.
   */
  class GameLinkPermissionsFileTest: public testing::Test {
  protected:
    /**
     * @brief Start without a file.
     */
    void SetUp() override {
      dir_ = std::filesystem::temp_directory_path() / "sunshine_test_gamelink_permissions_dir";  // NOSONAR(cpp:S5443): safe for tests
      std::filesystem::remove_all(dir_);
      file_ = dir_ / actions::permissions_file_name;
    }

    /**
     * @brief Remove the folder.
     */
    void TearDown() override {
      std::error_code ec;
      std::filesystem::remove_all(dir_, ec);
    }

    /**
     * @brief Contents of the file.
     *
     * @return Contents; empty when missing.
     */
    std::string contents() const {
      std::ifstream in {file_, std::ios::binary};
      return {std::istreambuf_iterator<char> {in}, std::istreambuf_iterator<char> {}};
    }

    /**
     * @brief Write the file.
     *
     * @param json Contents.
     */
    void write(std::string_view json) const {
      std::filesystem::create_directories(dir_);
      std::ofstream {file_, std::ios::binary | std::ios::trunc} << json;
    }

    std::filesystem::path dir_;  ///< Temporary config folder.
    std::filesystem::path file_;  ///< Permissions file in it.
  };
}  // namespace

TEST(GameLinkPermissionsRequestTest, ParsesSetRemoveAndDefaultChanges) {
  const auto set = parsed(R"({"client": "GameLink - Apple TV", "permissions": ["status", "sleep"]})");
  EXPECT_EQ(set.client, "GameLink - Apple TV");
  EXPECT_EQ(set.permissions, (std::vector<std::string> {"status", "sleep"}));

  const auto remove = parsed(R"({"client": "Old iPad", "remove": true})");
  EXPECT_EQ(remove.client, "Old iPad");
  EXPECT_FALSE(remove.permissions);

  const auto fallback = parsed(R"({"permissions": []})");
  EXPECT_FALSE(fallback.client);
  EXPECT_EQ(fallback.permissions, std::vector<std::string> {});

  const auto null_client = parsed(R"({"client": null, "remove": false, "permissions": ["all"]})");
  EXPECT_FALSE(null_client.client);
  EXPECT_EQ(null_client.permissions, std::vector<std::string> {"all"});
}

TEST(GameLinkPermissionsRequestTest, RefusesMalformedRequestsAndUnknownPermissions) {
  EXPECT_EQ(refused("not json"), "The request is not a JSON object");
  EXPECT_EQ(refused("[]"), "The request is not a JSON object");
  EXPECT_EQ(refused(R"({"client": "", "permissions": []})"), "client must be a non-empty string");
  EXPECT_EQ(refused(R"({"client": 5, "permissions": []})"), "client must be a non-empty string");
  EXPECT_EQ(refused(R"({"client": "a", "remove": "yes"})"), "remove must be true or false");
  EXPECT_EQ(refused(R"({"remove": true})"), "Only a client's entry can be removed; the default list can only be emptied");
  EXPECT_EQ(refused(R"({"client": "a", "remove": true, "permissions": []})"), "Send either permissions or remove, not both");
  EXPECT_EQ(refused(R"({"client": "a"})"), "permissions must be a list of permission names");
  EXPECT_EQ(refused(R"({"client": "a", "permissions": "all"})"), "permissions must be a list of permission names");
  EXPECT_EQ(refused(R"({"client": "a", "permissions": ["status", 1]})"), "permissions must be a list of permission names");
  EXPECT_EQ(refused(R"({"client": "a", "permissions": ["status", "reboot"]})"), "Unknown permission: reboot");
}

TEST(GameLinkPermissionsEditTest, AFreshFileHasAnEmptyDefault) {
  const auto document = edited("", {"GameLink - Apple TV", std::vector<std::string> {"sleep", "status", "sleep"}});
  EXPECT_EQ(document.dump(), R"({"clients":{"GameLink - Apple TV":["status","sleep"]},"default":[]})");

  const auto blank = edited(" \n\t", {std::nullopt, std::vector<std::string> {}});
  EXPECT_EQ(blank.dump(), R"({"clients":{},"default":[]})");
}

TEST(GameLinkPermissionsEditTest, ChangesOnlyTheGivenEntryAndKeepsTheRestOfTheFile) {
  const auto document = edited(hand_edited, {"iPhone - GameLink", std::vector<std::string> {"steam_launch", "steam_library", "quit_game"}});
  EXPECT_EQ(
    document.dump(),
    R"({"note":"kept as is","default":[],"clients":{"iPhone - GameLink":["quit_game","steam_library","steam_launch"],"GameLink - Apple TV":["all"],"Old iPad":["status"]}})"
  );

  const auto all = edited(hand_edited, {"Old iPad", std::vector<std::string> {"status", "all"}});
  EXPECT_EQ(all["clients"]["Old iPad"].dump(), R"(["all"])");

  const auto fallback = edited(hand_edited, {std::nullopt, std::vector<std::string> {"status"}});
  EXPECT_EQ(fallback["default"].dump(), R"(["status"])");
  EXPECT_EQ(fallback["clients"].size(), 3u);

  const auto added = edited(R"({"default": ["status"]})", {"New client", std::vector<std::string> {}});
  EXPECT_EQ(added.dump(), R"({"default":["status"],"clients":{"New client":[]}})");
}

TEST(GameLinkPermissionsEditTest, RemovingAnEntryLeavesTheClientWithTheDefault) {
  const auto document = edited(hand_edited, {"Old iPad", std::nullopt});
  EXPECT_FALSE(document["clients"].contains("Old iPad"));
  EXPECT_EQ(document["clients"].size(), 2u);

  const auto missing = edited(hand_edited, {"Never listed", std::nullopt});
  EXPECT_EQ(missing["clients"].size(), 3u);

  const auto no_clients = edited(R"({"default": []})", {"Old iPad", std::nullopt});
  EXPECT_EQ(no_clients.dump(), R"({"default":[]})");
}

TEST(GameLinkPermissionsEditTest, RefusesInvalidChangesAndInvalidFiles) {
  std::string error;
  EXPECT_FALSE(actions::edit_permissions("", {"", std::vector<std::string> {}}, error));
  EXPECT_EQ(error, "client must be a non-empty string");
  EXPECT_FALSE(actions::edit_permissions("", {std::nullopt, std::nullopt}, error));
  EXPECT_EQ(error, "Only a client's entry can be removed; the default list can only be emptied");
  EXPECT_FALSE(actions::edit_permissions("", {"a", std::vector<std::string> {"reboot"}}, error));
  EXPECT_EQ(error, "Unknown permission: reboot");

  for (const auto *contents : {"{", "[]", R"({"clients": []})"}) {
    error.clear();
    EXPECT_FALSE(actions::edit_permissions(contents, {"a", std::vector<std::string> {"status"}}, error)) << contents;
    EXPECT_EQ(error, "gamelink_permissions.json is not valid; fix or delete it by hand first") << contents;
  }
}

TEST(GameLinkPermissionsDescribeTest, DescribesAMissingFileAsAllowingNothing) {
  const auto description = actions::describe_permissions("");
  EXPECT_TRUE(description["valid"].get<bool>());
  EXPECT_EQ(description["clients"], nlohmann::json::object());
  EXPECT_EQ(description["default"], nlohmann::json::array());
  EXPECT_EQ(description["warnings"], nlohmann::json::array());
  // pointer is every client's, so it gets no checkbox.
  ASSERT_EQ(description["available"].size(), static_cast<std::size_t>(actions::action_e::count) - 1);
  EXPECT_EQ(description["available"][0], "status");
  EXPECT_EQ(description["available"].back(), "take_over");
  EXPECT_FALSE(description["available"].contains("pointer"));
}

TEST(GameLinkPermissionsDescribeTest, DescribesEntriesWithTheirKnownPermissionsAndWarnings) {
  const auto description = actions::describe_permissions(hand_edited);
  EXPECT_TRUE(description["valid"].get<bool>());
  EXPECT_EQ(description["clients"]["iPhone - GameLink"].dump(), R"(["status","sleep"])");
  EXPECT_EQ(description["clients"]["GameLink - Apple TV"].dump(), R"(["all"])");
  EXPECT_EQ(description["clients"]["Old iPad"].dump(), R"(["status"])");
  EXPECT_EQ(description["default"], nlohmann::json::array());
  EXPECT_EQ(description["warnings"].dump(), R"(["unknown permission \"teleport\" for \"iPhone - GameLink\"","ignoring unknown key \"note\""])");

  const auto malformed = actions::describe_permissions(R"({"clients": {"a": "all", "b": [1, "status"]}, "default": {}})");
  EXPECT_EQ(malformed["clients"]["a"], nlohmann::json::array());
  EXPECT_EQ(malformed["clients"]["b"].dump(), R"(["status"])");
  EXPECT_EQ(malformed["default"], nlohmann::json::array());
  EXPECT_EQ(malformed["warnings"].size(), 3u);
}

TEST(GameLinkPermissionsDescribeTest, MarksAnInvalidFile) {
  const auto description = actions::describe_permissions("{ not json");
  EXPECT_FALSE(description["valid"].get<bool>());
  EXPECT_EQ(description["clients"], nlohmann::json::object());
  EXPECT_EQ(description["warnings"].dump(), R"(["gamelink_permissions.json is not valid JSON of the expected shape"])");
}

TEST_F(GameLinkPermissionsFileTest, WritesAFileThatTheHostReadsBack) {
  std::string error;
  EXPECT_EQ(actions::read_permissions_file(file_)["clients"], nlohmann::json::object());

  ASSERT_TRUE(actions::change_permissions_file(file_, {"GameLink - Apple TV", std::vector<std::string> {"all"}}, error)) << error;
  ASSERT_TRUE(actions::change_permissions_file(file_, {"iPhone - GameLink", std::vector<std::string> {"status", "sleep"}}, error)) << error;
  EXPECT_FALSE(std::filesystem::exists(dir_ / "gamelink_permissions.json.tmp"));

  // The written file is the hand-editable format the host loads.
  std::vector<std::string> warnings;
  const auto table = actions::parse_permissions(contents(), warnings);
  ASSERT_TRUE(table);
  EXPECT_TRUE(warnings.empty());
  EXPECT_EQ(actions::lookup(*table, {"GameLink - Apple TV", "uuid-1"}), actions::all_permissions);
  EXPECT_EQ(actions::lookup(*table, {"iPhone - GameLink", "uuid-2"}), actions::bit(actions::action_e::status) | actions::bit(actions::action_e::sleep));
  EXPECT_EQ(actions::lookup(*table, {"Someone else", "uuid-3"}), 0u);
  EXPECT_EQ(contents(), "{\n  \"clients\": {\n    \"GameLink - Apple TV\": [\n      \"all\"\n    ],\n    \"iPhone - GameLink\": [\n      \"status\",\n      \"sleep\"\n    ]\n  },\n  \"default\": []\n}\n");

  const auto description = actions::read_permissions_file(file_);
  EXPECT_EQ(description["clients"]["iPhone - GameLink"].dump(), R"(["status","sleep"])");
}

TEST_F(GameLinkPermissionsFileTest, KeepsEntriesOfClientsThatAreNotPairedAndRefusesAnInvalidFile) {
  write(hand_edited);
  std::string error;
  ASSERT_TRUE(actions::change_permissions_file(file_, {"GameLink - Apple TV", std::vector<std::string> {"status"}}, error)) << error;
  const auto document = nlohmann::ordered_json::parse(contents());
  EXPECT_EQ(document["clients"]["Old iPad"].dump(), R"(["status"])");
  EXPECT_EQ(document["clients"]["iPhone - GameLink"].dump(), R"(["status","sleep","teleport"])");
  EXPECT_EQ(document["note"], "kept as is");

  write("{ broken");
  EXPECT_FALSE(actions::change_permissions_file(file_, {"a", std::vector<std::string> {"status"}}, error));
  EXPECT_EQ(error, "gamelink_permissions.json is not valid; fix or delete it by hand first");
  EXPECT_EQ(contents(), "{ broken");
}

TEST_F(GameLinkPermissionsFileTest, ReportsAFileThatCannotBeReplaced) {
  // A folder where the file should be: the temporary file is written but cannot replace it.
  std::filesystem::create_directories(file_ / "child");
  std::string error;
  EXPECT_FALSE(actions::change_permissions_file(file_, {"a", std::vector<std::string> {"status"}}, error));
  EXPECT_TRUE(error.starts_with("Could not replace ")) << error;
  EXPECT_FALSE(std::filesystem::exists(dir_ / "gamelink_permissions.json.tmp"));

  // A folder where the temporary file should be: nothing can be written.
  std::filesystem::remove_all(file_);
  std::filesystem::create_directories(dir_ / "gamelink_permissions.json.tmp" / "child");
  EXPECT_FALSE(actions::change_permissions_file(file_, {"a", std::vector<std::string> {"status"}}, error));
  EXPECT_TRUE(error.starts_with("Could not write ")) << error;
  EXPECT_FALSE(std::filesystem::exists(file_));
}

TEST_F(GameLinkPermissionsFileTest, TheRunningServiceUsesAChangeAtOnce) {
  const auto original = actions::config;
  actions::config = {true, 10s};
  {
    auto guard = actions::init(file_);
    std::string error;
    ASSERT_TRUE(actions::change_permissions_file(file_, {"GameLink - Apple TV", std::vector<std::string> {"close_window"}}, error)) << error;
    const auto first = actions::allowed_actions({"GameLink - Apple TV", "uuid-1"});
    // Same size: a change within the file system's time resolution is still seen.
    ASSERT_TRUE(actions::change_permissions_file(file_, {"GameLink - Apple TV", std::vector<std::string> {"steam_launch"}}, error)) << error;
    const auto second = actions::allowed_actions({"GameLink - Apple TV", "uuid-1"});
#ifdef _WIN32
    // pointer is every client's, so it is always listed.
    EXPECT_EQ(first, "close_window,pointer");
    EXPECT_EQ(second, "steam_launch,pointer");
#else
    EXPECT_EQ(first, "");
    EXPECT_EQ(second, "");
#endif
  }
  actions::config = original;
}
