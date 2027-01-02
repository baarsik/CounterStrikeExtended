// Runs the csextended module and the production client against each other: the client's report goes into the module, and
// what the module sends goes into the client. Checks a player who joins while much is kept, an older client, and a map
// change in the middle of a message.
#include "joined_client.h"
#include "module_stand_in.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <map>
#include <string>
#include <vector>

using namespace stand_in;
using cse::messages::KeptKey;
using joined_client::Bytes;
using KeptContent = std::map<KeptKey, Bytes>;

namespace {
constexpr char kSmoke[] = "example_smoke";
constexpr char kFog[] = "example_fog";
constexpr std::uint8_t kSmokeNumber = 1;
constexpr std::uint8_t kFogNumber = 2;
constexpr char kFeatures[] = R"({"features": {"example_smoke": "allow", "example_fog": "allow"}})";

constexpr int kEarly = 1;
constexpr int kLate = 2;
constexpr int kOld = 3;

constexpr float kFrameSeconds = 0.01f;
constexpr int kMaxReliableBytes = 1000;

// There is one client in this program. Each player's parts are stored, and ClientOf plays them to it.
struct Seat {
    std::string serverCommand;
    int smokeVersion = joined_client::kNewestSmoke;
    std::vector<Bytes> parts;
};
std::array<Seat, kMaxPlayers + 1> seats;

// Returns what the client sends, which is the same each time.
std::vector<joined_client::Arguments> StartClient(const Seat& seat) {
    return joined_client::Join(seat.serverCommand, seat.smokeVersion);
}

void Join(int player, int smokeVersion = joined_client::kNewestSmoke) {
    assert(Accepts(player, kOurClient));
    Seat& seat = seats[player];
    seat = {joinCommand(player), smokeVersion, {}};
    const auto commands = StartClient(seat);
    assert(commands.size() == 1 && Command(player, commands[0]));
    PutInServer(player);
}

// Runs the server for some frames. The network takes everything at once.
void RunFrames(int count) {
    for (int frame = 0; frame < count; ++frame) {
        std::fill(std::begin(reliableBytes), std::end(reliableBytes), 0);
        globals.time += kFrameSeconds;
        userMessages.clear();
        CseStartFrame();
        for (const UserMessage& message : userMessages) {
            const auto player = static_cast<std::size_t>(message.player - entities);
            assert(message.type == kMessagesId && reliableBytes[player] <= kMaxReliableBytes);
            seats[player].parts.emplace_back(message.bytes.begin(), message.bytes.end());
        }
    }
    userMessages.clear();
}

void RunSeconds(int seconds) {
    RunFrames(static_cast<int>(static_cast<float>(seconds) / kFrameSeconds));
}

struct ClientState {
    KeptContent kept;
    std::vector<cse::messages::Message> ordinary;
};

ClientState ClientOf(int player) {
    const Seat& seat = seats[player];
    StartClient(seat);
    for (const Bytes& part : seat.parts) {
        joined_client::ReceivePart(part);
    }
    // The features must know exactly what is kept.
    assert(joined_client::KnownToFeatures() == joined_client::Kept());
    return {joined_client::Kept(), joined_client::TakeOrdinary()};
}

Bytes Pattern(std::size_t size, int seed) {
    constexpr std::size_t kPrime = 251;
    Bytes data(size);
    for (std::size_t index = 0; index < size; ++index) {
        data[index] = static_cast<std::uint8_t>((index + static_cast<std::size_t>(seed)) % kPrime);
    }
    return data;
}

// Plugins.

bool Keep(const char* name, int version, int slot, const Bytes& data) {
    pluginTexts = {name};
    pluginArray.assign(data.begin(), data.end());
    return Call("cse_keep", {0, version, slot, 0, static_cast<cell>(data.size())}) != 0;
}

bool Send(int player, const char* name, int version, const Bytes& data) {
    pluginTexts = {name};
    pluginArray.assign(data.begin(), data.end());
    return Call("cse_send", {player, 0, version, 0, static_cast<cell>(data.size())}) != 0;
}

int Used(int player, const char* name) {
    pluginTexts = {name};
    return Call("cse_client_feature", {player, 0});
}

KeptKey SmokeSlot(int version, int slot) {
    return {kSmokeNumber, static_cast<std::uint8_t>(version), static_cast<std::uint8_t>(slot)};
}

// Tests.

void TestLatePlayer() {
    constexpr int kSlots = 8;
    constexpr std::size_t kSlotBytes = cse::messages::kMaxKeptSentBytes / kSlots - cse::messages::kEntryCost;
    // With the 30000 bytes a second of kOurClient, a quarter of which is for these messages.
    constexpr int kSecondsForAll = 3;

    PlayMap(kFeatures);
    Join(kEarly);
    assert(Used(kEarly, kSmoke) == 2 && Used(kEarly, kFog) == 1);
    KeptContent expected;
    for (int slot = 0; slot < kSlots; ++slot) {
        const Bytes data = Pattern(kSlotBytes, slot);
        assert(Keep(kSmoke, 2, slot, data));
        expected[SmokeSlot(2, slot)] = data;
    }
    assert(!Keep(kFog, 1, 0, {1})); // The store is full.
    RunSeconds(kSecondsForAll);
    assert(ClientOf(kEarly).kept == expected);

    Join(kLate);
    assert(Send(kLate, kFog, 1, {7}));
    RunSeconds(kSecondsForAll);
    const ClientState late = ClientOf(kLate);
    assert(late.kept == expected);
    assert(late.ordinary.size() == 1 && late.ordinary[0].feature == kFogNumber && late.ordinary[0].data == Bytes{7});
    // The early player gets nothing again.
    assert(ClientOf(kEarly).ordinary.empty() && seats[kEarly].parts.size() < seats[kLate].parts.size());

    // Plugins go on while another player receives everything.
    Join(kLate);
    RunFrames(20);
    assert(!seats[kLate].parts.empty() && ClientOf(kLate).kept.size() < kSlots);
    for (const int slot : {0, 1, kSlots - 1}) {
        expected[SmokeSlot(2, slot)] = Pattern(kSlotBytes / 2, slot + kSlots);
        assert(Keep(kSmoke, 2, slot, expected[SmokeSlot(2, slot)]));
    }
    for (const int slot : {2, kSlots - 2}) {
        expected.erase(SmokeSlot(2, slot));
        assert(Keep(kSmoke, 2, slot, {}));
    }
    RunSeconds(kSecondsForAll);
    assert(ClientOf(kLate).kept == expected && ClientOf(kEarly).kept == expected);
    assert(pluginErrors == 0);
}

void TestOlderClient() {
    PlayMap(kFeatures);
    const Bytes older = Pattern(500, 1);
    const Bytes newer = Pattern(700, 2);
    const Bytes fog = Pattern(10, 3);
    assert(Keep(kSmoke, 1, 0, older) && Keep(kSmoke, 2, 0, newer) && Keep(kFog, 1, 0, fog));
    Join(kOld, 1);
    Join(kLate);
    assert(Used(kOld, kSmoke) == 1 && Used(kOld, kFog) == 1 && Used(kLate, kSmoke) == 2);
    assert(Send(0, kSmoke, 2, {2}) && Send(0, kSmoke, 1, {1}) && !Send(kOld, kSmoke, 2, {3}));
    RunSeconds(1);

    const KeptKey fogSlot{kFogNumber, 1, 0};
    const ClientState oldState = ClientOf(kOld);
    assert((oldState.kept == KeptContent{{SmokeSlot(1, 0), older}, {fogSlot, fog}}));
    assert(oldState.ordinary.size() == 1 && oldState.ordinary[0].version == 1);
    const ClientState newState = ClientOf(kLate);
    assert((newState.kept == KeptContent{{SmokeSlot(2, 0), newer}, {fogSlot, fog}}));
    assert(newState.ordinary.size() == 1 && newState.ordinary[0].version == 2);

    // It learns about changes of its own version only.
    assert(Keep(kSmoke, 2, 0, {}) && Keep(kSmoke, 1, 0, fog));
    RunSeconds(1);
    assert((ClientOf(kOld).kept == KeptContent{{SmokeSlot(1, 0), fog}, {fogSlot, fog}}));
    assert((ClientOf(kLate).kept == KeptContent{{fogSlot, fog}}));
}

void TestMapChange() {
    PlayMap(kFeatures);
    Join(kEarly);
    assert(Keep(kSmoke, 2, 0, Pattern(5000, 1)));
    RunFrames(10);
    assert(!seats[kEarly].parts.empty() && ClientOf(kEarly).kept.empty()); // Half sent.

    PlayMap(kFeatures, {}, "de_next");
    Join(kEarly);
    const Bytes data = Pattern(5000, 2);
    assert(Keep(kSmoke, 2, 1, data));
    RunSeconds(1);
    assert((ClientOf(kEarly).kept == KeptContent{{SmokeSlot(2, 1), data}}));
}

// The client then does not report anything.
void TestNothingAllowed() {
    PlayMap(R"({"features": {"example_smoke": "off", "example_fog": "off"}})");
    assert(Accepts(kEarly, kOurClient));
    seats[kEarly] = {joinCommand(kEarly), joined_client::kNewestSmoke, {}};
    assert(seats[kEarly].serverCommand.empty() && StartClient(seats[kEarly]).empty());
    PutInServer(kEarly);
    assert(Used(kEarly, kSmoke) == 0 && !Keep(kSmoke, 2, 0, {1}));
    RunSeconds(1);
    assert(seats[kEarly].parts.empty());
}
} // namespace

int main() {
    Open();
    joined_client::Start();
    TestLatePlayer();
    TestOlderClient();
    TestMapChange();
    TestNothingAllowed();
    Close();
    return 0;
}
