#include "server_status_probe.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace {

using cse::ServerStatusPlayer;
using cse::ServerStatusProbe;

void Require(bool condition, const char* message) {
    if (!condition) {
        std::fprintf(stderr, "%s\n", message);
        std::exit(EXIT_FAILURE);
    }
}

struct Row {
    int slot;
    const char* name;
    int userId;
    const char* uniqueId;
};

// The pieces Host_Status_f prints for a client that asked; each becomes its own svc_print.
std::vector<std::string> StatusReply(const std::vector<Row>& rows) {
    std::vector<std::string> pieces = {
        "hostname:  Test server\n",
        "version :  48/1.1.2.7/Stdio 10211 secure  (10)\n",
        "tcp/ip  :  192.0.2.1:27015\n",
        "map     :  de_dust2 at: 0 x, 0 y, 0 z\n",
        "players :  3 active (32 max)\n\n",
        "#      name userid uniqueid frag time ping loss adr\n",
    };
    char buffer[256];
    for (const Row& row : rows) {
        const std::string quoted = std::string("\"") + row.name + "\"";
        std::snprintf(buffer, sizeof(buffer), "#%2i %8s %i %s", row.slot, quoted.c_str(), row.userId, row.uniqueId);
        pieces.push_back(buffer);
        pieces.push_back("   0");
        pieces.push_back(" 18:04:35");
        pieces.push_back("    0    0");
        pieces.push_back("\n");
    }
    std::snprintf(buffer, sizeof(buffer), "%i users\n", static_cast<int>(rows.size()));
    pieces.push_back(buffer);
    return pieces;
}

const std::vector<Row> ServerRows = {
    { 1, "baarsik", 1313, "STEAM_0:0:25859104" },
    { 2, "sanek_snow", 1295, "BOT" },
    { 17, "\xc3\x97 Nacisnij [N] by przejac Boty", 1310, "BOT" },
    { 19, "Pyjter", 1292, "STEAM_1:0:1335524576" },
};

// Feeds a reply and returns how many pieces were hidden.
std::size_t Feed(ServerStatusProbe& probe, const std::vector<std::string>& pieces, double now) {
    std::size_t hidden = 0;
    for (const std::string& piece : pieces) {
        hidden += probe.ConsumePrint(piece, now) ? 1 : 0;
    }
    return hidden;
}

void TestParsesRows() {
    ServerStatusPlayer player;
    Require(cse::ParseServerStatusPlayer("# 1 \"baarsik\" 1313 STEAM_0:0:25859104   0 00:15   12    0", player),
        "a Steam row should parse");
    Require(player.userId == 1313 && player.kind == ServerStatusPlayer::Kind::Steam, "the row's userid and kind");
    Require(player.steamId == 76561198011983936ULL, "STEAM_0:0:25859104 should match the player's SteamID64");

    Require(cse::ParseServerStatusPlayer("#17 \"\xc3\x97 /sklepcs \xc3\x97 /zglos\" 1311 BOT   0 18:04:35    0    0",
                player),
        "a bot name with spaces should parse");
    Require(player.userId == 1311 && player.kind == ServerStatusPlayer::Kind::Bot && player.steamId == 0,
        "a BOT row is a bot without a SteamID");

    Require(cse::ParseServerStatusPlayer("# 3 \"odd \"quoted\" name\" 7 STEAM_1:1:5 0 00:01 5 0", player),
        "the last quote should close a name");
    Require(player.userId == 7 && player.steamId == 76561197960265739ULL, "a quoted name keeps the row's fields");

    Require(cse::ParseServerStatusPlayer("# 4 \"proxy\" 9 HLTV hltv:1/32 delay:30 00:10", player) &&
                player.kind == ServerStatusPlayer::Kind::NoSteam,
        "an HLTV proxy has no Steam account");
    Require(cse::ParseServerStatusPlayer("# 5 \"lan\" 10 STEAM_ID_LAN 0 00:10 5 0", player) &&
                player.kind == ServerStatusPlayer::Kind::NoSteam,
        "a LAN player has no Steam account");
    Require(cse::ParseServerStatusPlayer("# 6 \"nosteam\" 11 VALVE_0:1:2 0 00:10 5 0", player) &&
                player.kind == ServerStatusPlayer::Kind::NoSteam,
        "a non-Steam player has no Steam account");
    Require(cse::ParseServerStatusPlayer("# 7 \"new\" 12 STEAM_ID_PENDING 0 00:10 5 0", player) &&
                player.kind == ServerStatusPlayer::Kind::Unknown,
        "a pending ID says nothing yet");
    Require(cse::ParseServerStatusPlayer("# 8 \"bad\" 13 STEAM_0:2:5 0 00:10 5 0", player) &&
                player.kind == ServerStatusPlayer::Kind::Unknown,
        "an account bit above 1 is not a SteamID");

    Require(!cse::ParseServerStatusPlayer("#      name userid uniqueid frag time ping loss adr", player),
        "the header is not a player");
    Require(!cse::ParseServerStatusPlayer("# 1 \"unterminated 5 BOT", player), "an unterminated name is rejected");
    Require(!cse::ParseServerStatusPlayer("# 1 \"x\" -4 BOT", player), "a negative userid is rejected");
    Require(!cse::ParseServerStatusPlayer("# 1 \"x\" 4", player), "a row needs a unique ID");
}

void TestRequestsHiddenReply() {
    ServerStatusProbe probe;
    double now = 100.0;
    probe.NotePlayer(1313, now);
    probe.NotePlayer(1295, now + 0.5);
    Require(!probe.TakeRequest(now + 1.0), "requests wait for players joining together");
    now += ServerStatusProbe::SettleSeconds;
    Require(probe.TakeRequest(now), "a request goes out once players settle");
    Require(!probe.TakeRequest(now), "one request at a time");

    Require(!probe.ConsumePrint("Unrelated server message\n", now), "prints before the reply stay visible");
    const auto reply = StatusReply(ServerRows);
    Require(Feed(probe, reply, now) == reply.size(), "every piece of the requested reply is hidden");
    Require(probe.TakeUpdate(), "a complete reply reports an update");
    Require(!probe.TakeUpdate(), "an update is reported once");
    Require(!probe.ConsumePrint("Unrelated server message\n", now), "prints after the reply stay visible");

    const ServerStatusPlayer* bot = probe.Find(1310);
    Require(bot && bot->kind == ServerStatusPlayer::Kind::Bot, "the reply marks bots");
    const ServerStatusPlayer* human = probe.Find(1313);
    Require(human && human->steamId == 76561198011983936ULL, "the reply gives the authenticated SteamID");
    Require(!probe.Find(4242), "players outside the reply are unknown");

    probe.NotePlayer(1313, now + 1.0);
    Require(!probe.TakeRequest(now + 60.0), "listed players do not trigger requests");
    probe.NotePlayer(4242, now + 1.0);
    Require(!probe.TakeRequest(now + ServerStatusProbe::MinRequestIntervalSeconds - 1.0),
        "requests keep a minimum interval");
    Require(probe.TakeRequest(now + ServerStatusProbe::MinRequestIntervalSeconds), "a new player gets a request");
}

void TestTypedStatusStaysVisible() {
    ServerStatusProbe probe;
    probe.NoteManualRequest(10.0);
    const auto reply = StatusReply(ServerRows);
    Require(Feed(probe, reply, 10.5) == 0, "a typed status prints normally");
    Require(probe.TakeUpdate() && probe.Find(1295), "a typed status is still read");

    probe.NotePlayer(1292, 11.0);
    Require(!probe.TakeRequest(100.0), "a typed status covers listed players");

    Require(Feed(probe, reply, 101.0) == 0, "a status nobody asked for prints normally");
}

void TestTypedAndHiddenRepliesKeepOrder() {
    ServerStatusProbe probe;
    probe.NotePlayer(1, 0.0);
    Require(probe.TakeRequest(ServerStatusProbe::SettleSeconds), "the probe asks");
    probe.NoteManualRequest(ServerStatusProbe::SettleSeconds + 0.1);
    const auto reply = StatusReply(ServerRows);
    const double repliedAt = ServerStatusProbe::SettleSeconds + 0.2;
    Require(Feed(probe, reply, repliedAt) == reply.size(), "the first reply answers the probe");
    Require(Feed(probe, reply, repliedAt) == 0, "the second reply answers the player");
}

void TestUnansweredServerIsLeftAlone() {
    ServerStatusProbe probe;
    probe.NotePlayer(1, 0.0);
    const double askedAt = ServerStatusProbe::SettleSeconds;
    Require(probe.TakeRequest(askedAt), "the probe asks");
    Require(!probe.ConsumePrint("Command blocked\n", askedAt + 0.1), "a refusal stays visible");
    probe.NotePlayer(2, askedAt + 1.0);
    const double expired = askedAt + ServerStatusProbe::ReplyTimeoutSeconds;
    Require(!probe.TakeRequest(expired + ServerStatusProbe::MinRequestIntervalSeconds),
        "a server that did not answer gets no more requests");

    const auto reply = StatusReply(ServerRows);
    Require(Feed(probe, reply, expired + 1.0) == 0, "a late reply prints normally");

    probe.Reset();
    probe.NotePlayer(3, 0.0);
    Require(probe.TakeRequest(ServerStatusProbe::SettleSeconds), "the next map asks again");
}

void TestRunawayReplyStops() {
    ServerStatusProbe probe;
    probe.NoteManualRequest(0.0);
    Require(!probe.ConsumePrint("hostname:  Broken\n", 0.0), "a typed reply starts");
    const std::string longLine(8192, 'x');
    probe.ConsumePrint(longLine, 0.0);
    Require(!probe.TakeUpdate(), "a reply without an end gives no update");

    probe.NotePlayer(1, 0.0);
    Require(probe.TakeRequest(ServerStatusProbe::SettleSeconds), "the probe asks");
    const auto reply = StatusReply(ServerRows);
    Require(Feed(probe, reply, ServerStatusProbe::SettleSeconds) == reply.size(), "reading restarts at the next reply");
    Require(probe.TakeUpdate(), "the next reply is read");
}

void TestCutShortReplyEnds() {
    ServerStatusProbe probe;
    probe.NotePlayer(1, 0.0);
    const double askedAt = ServerStatusProbe::SettleSeconds;
    Require(probe.TakeRequest(askedAt), "the probe asks");
    Require(probe.ConsumePrint("hostname:  Cut short\n", askedAt + 0.1), "the requested reply starts hidden");
    Require(probe.ConsumePrint("version :  48\n", askedAt + 0.1), "pieces arriving together stay hidden");

    const double later = askedAt + 0.1 + ServerStatusProbe::ReplyCompleteSeconds;
    Require(!probe.ConsumePrint("Unrelated server message\n", later), "prints after a cut-short reply stay visible");
    Require(!probe.TakeUpdate(), "a cut-short reply gives no update");

    probe.NoteManualRequest(later);
    const auto reply = StatusReply(ServerRows);
    Require(Feed(probe, reply, later + 0.1) == 0, "a typed status after a cut-short reply prints normally");
    Require(probe.TakeUpdate(), "a typed status after a cut-short reply is read");

    probe.NotePlayer(2, later);
    Require(!probe.TakeRequest(later + ServerStatusProbe::MinRequestIntervalSeconds + ServerStatusProbe::SettleSeconds),
        "a server that cut its reply short gets no more requests");
}

} // namespace

int main() {
    TestParsesRows();
    TestRequestsHiddenReply();
    TestTypedStatusStaysVisible();
    TestTypedAndHiddenRepliesKeepOrder();
    TestUnansweredServerIsLeftAlone();
    TestRunawayReplyStops();
    TestCutShortReplyEnds();
    std::puts("server status tests passed");
    return EXIT_SUCCESS;
}
