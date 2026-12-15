#include <cstddef>
#include <cstring>
#include <string>
#include <vector>

#include "../test_util.h"
#include "server_cli.h"

namespace {

std::vector<std::string>& Warnings() {
    static std::vector<std::string> warnings;
    return warnings;
}

void CaptureWarning(const char* arg) { Warnings().push_back(arg); }

bool Parse(ServerCli& cli, std::initializer_list<const char*> extra) {
    std::vector<const char*> args;
    args.push_back("game_server");
    for (const char* arg : extra) {
        args.push_back(arg);
    }
    Warnings().clear();
    return ParseServerArgs(static_cast<int>(args.size()), args.data(), cli,
                           CaptureWarning);
}

} // namespace

TEST(server_cli_defaults) {
    ServerCli cli;
    CHECK(Parse(cli, {}));
    CHECK_EQ(cli.port, 7777);
    CHECK(std::strcmp(cli.mapPath, "yard.map") == 0);
    CHECK(!cli.lagCompLog);
    CHECK_EQ(cli.minPlayers, MatchConfig::MIN_PLAYERS);
    CHECK(Warnings().empty());
}

TEST(server_cli_port_accepts_valid_range) {
    const char* values[] = {"--port=7777", "--port=1", "--port=65535"};
    const std::uint16_t expected[] = {7777, 1, 65535};
    for (int i = 0; i < 3; ++i) {
        ServerCli cli;
        CHECK(Parse(cli, {values[i]}));
        CHECK_EQ(cli.port, expected[i]);
        CHECK(Warnings().empty());
    }
}

TEST(server_cli_port_rejects_bad_values) {
    const char* values[] = {"--port=0", "--port=65536", "--port=-1",
                            "--port=77a7", "--port="};
    for (const char* value : values) {
        ServerCli cli;
        CHECK(!Parse(cli, {value}));
    }
}

TEST(server_cli_min_players) {
    ServerCli cli;
    CHECK(Parse(cli, {"--min-players=1"}));
    CHECK_EQ(cli.minPlayers, 1u);
    CHECK(Parse(cli, {"--min-players=99"}));
    CHECK_EQ(cli.minPlayers, 99u);
    CHECK(!Parse(cli, {"--min-players=0"}));
    CHECK(!Parse(cli, {"--min-players=100"}));
    CHECK(!Parse(cli, {"--min-players="}));
}

TEST(server_cli_map) {
    ServerCli cli;
    CHECK(Parse(cli, {"--map=default.map"}));
    CHECK(std::strcmp(cli.mapPath, "default.map") == 0);
    CHECK(!Parse(cli, {"--map="}));
}

TEST(server_cli_lagcomp_and_unknown_arguments) {
    ServerCli cli;
    CHECK(Parse(cli, {"--lagcomp-log"}));
    CHECK(cli.lagCompLog);
    CHECK(Warnings().empty());

    // A malformed spelling is not the known flag: it is warned about and the
    // server still starts with the default.
    ServerCli malformed;
    CHECK(Parse(malformed, {"--lagcomp-log=1"}));
    CHECK(!malformed.lagCompLog);
    CHECK_EQ(Warnings().size(), static_cast<std::size_t>(1));
    CHECK(Warnings()[0] == "--lagcomp-log=1");

    ServerCli unknown;
    CHECK(Parse(unknown, {"--bogus=x"}));
    CHECK_EQ(Warnings().size(), static_cast<std::size_t>(1));
    CHECK(Warnings()[0] == "--bogus=x");
}
