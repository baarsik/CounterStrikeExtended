// Checks how the csextended module sends extension messages: what a client has to report and when, which players get
// what a plugin sends or keeps, and how much goes out in each frame. Reads what was sent with the client's own code.
#include "module_stand_in.h"

#include "cse_server_forms.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

using namespace cse::messages;
using namespace stand_in;

namespace {
constexpr char kSmoke[] = "example_smoke";
constexpr char kFog[] = "example_fog";
constexpr char kRadar[] = "example_radar";
constexpr int kSmokeNumber = 1;
constexpr int kFogNumber = 2;

// The newest versions, 2 and 1. The radar is off.
constexpr char kSomeFeatures[] =
    R"({"features": {"example_smoke": "allow", "example_fog": "allow", "example_radar": "off"}})";
constexpr char kAllCaps[] = "1,21";

// The sending rules of the plan.
constexpr int kMaxReliableBytes = 1000;
constexpr int kMaxPartsInFrame = 32;
constexpr float kFrameSeconds = 0.01f;

using Bytes = std::vector<std::uint8_t>;

// What a player's client has received. It takes every version, so the tests see messages that it does not use.
struct Client {
    std::array<Assembler, cse::features::kMaxVersion + 1> assemblers;
    std::vector<Message> messages;
    int parts = 0;
};
std::array<Client, kMaxPlayers + 1> clients;

void ReadPart(Client& client, const Bytes& part) {
    ++client.parts;
    for (int version = 1; version <= cse::features::kMaxVersion; ++version) {
        cse::features::Policy used;
        used.choices.assign(3, {version, false});
        Message message;
        if (client.assemblers[version].Receive(part.data(), part.size(), used, message) == Received::Message) {
            client.messages.push_back(std::move(message));
        }
    }
}

// Runs one frame and returns the number of parts that were sent.
int RunFrame(float seconds = kFrameSeconds) {
    globals.time += seconds;
    userMessages.clear();
    CseStartFrame();
    for (const UserMessage& message : userMessages) {
        assert(message.type == kMessagesId && !message.throughMetamod);
        const auto player = static_cast<std::size_t>(message.player - entities);
        ReadPart(clients[player], Bytes(message.bytes.begin(), message.bytes.end()));
        assert(reliableBytes[player] <= kMaxReliableBytes);
    }
    const int parts = static_cast<int>(userMessages.size());
    assert(parts <= kMaxPartsInFrame);
    userMessages.clear();
    return parts;
}

// The network takes everything that waits.
void EmptyBuffers() {
    std::fill(std::begin(reliableBytes), std::end(reliableBytes), 0);
}

// Runs until nothing more comes.
void DeliverAll() {
    EmptyBuffers();
    while (RunFrame(1.0f) != 0) {
        EmptyBuffers();
    }
}

std::vector<Message> Take(int player) {
    std::vector<Message> messages;
    messages.swap(clients[player].messages);
    return messages;
}

std::vector<Message> Deliver(int player) {
    DeliverAll();
    return Take(player);
}

bool Is(const Message& message, int feature, int version, const Bytes& data) {
    return message.feature == feature && message.version == version && !message.kept && message.data == data;
}

bool IsKept(const Message& message, int feature, int version, int slot, const Bytes& data) {
    return message.feature == feature && message.version == version && message.kept && message.slot == slot &&
           message.data == data;
}

void Forget(int player) {
    clients[player] = Client();
}

// Plugins.

void SetData(const Bytes& data) {
    pluginArray.assign(data.begin(), data.end());
}

bool Send(int player, const char* name, int version, const Bytes& data) {
    pluginTexts = {name};
    SetData(data);
    return Call("cse_send", {player, 0, version, 0, static_cast<cell>(data.size())}) != 0;
}

bool Keep(const char* name, int version, int slot, const Bytes& data) {
    pluginTexts = {name};
    SetData(data);
    return Call("cse_keep", {0, version, slot, 0, static_cast<cell>(data.size())}) != 0;
}

int Used(int player, const char* name) {
    pluginTexts = {name};
    return Call("cse_client_feature", {player, 0});
}

// Players.

void ReportCaps(int player, const std::string& caps) {
    assert(Command(player, {kCapsCommand, caps}));
}

void Join(int player, const std::string& caps = kAllCaps, const char* info = kOurClient) {
    Forget(player);
    assert(Accepts(player, info));
    ReportCaps(player, caps);
    PutInServer(player);
}

void StartTest(const char* text = kSomeFeatures) {
    PlayMap(text);
    clients = {};
}

Bytes Pattern(std::size_t size) {
    constexpr std::size_t kPrime = 251;
    Bytes data(size);
    for (std::size_t index = 0; index < size; ++index) {
        data[index] = static_cast<std::uint8_t>(index % kPrime);
    }
    return data;
}

// Tests.

void TestCaps() {
    StartTest();
    assert(Accepts(1, kOurClient) && Used(1, kSmoke) == 0);
    ReportCaps(1, kAllCaps);
    bool seen = false;
    onPutInServer = [&seen](int player) {
        seen = true;
        assert(Used(player, kSmoke) == 2 && Used(player, kFog) == 1 && Used(player, kRadar) == 0);
        assert(Used(player, "unknown") == 0);
    };
    PutInServer(1);
    onPutInServer = nullptr;
    assert(seen && Used(1, kSmoke) == 2 && pluginErrors == 0);
    Disconnect(1);
    assert(Used(1, kSmoke) == 0);

    Join(1, "1,1");
    assert(Used(1, kSmoke) == 1 && Used(1, kFog) == 0);
    Join(1, "1");
    assert(Used(1, kSmoke) == 0);
    // The last slot, whose entity the engine does not tell before the player has entered.
    Join(kMaxPlayers);
    assert(Used(kMaxPlayers, kSmoke) == 2 && logged.empty());
}

void TestCapsAreAcceptedOnce() {
    StartTest();
    assert(Accepts(1, kOurClient));
    ReportCaps(1, "1,1");
    ReportCaps(1, kAllCaps);
    assert(Used(1, kSmoke) == 1 && Used(1, kFog) == 0);
    PutInServer(1);
    ReportCaps(1, kAllCaps);
    assert(Used(1, kSmoke) == 1);

    // Too late.
    assert(Accepts(2, kOurClient));
    PutInServer(2);
    ReportCaps(2, kAllCaps);
    assert(Used(2, kSmoke) == 0);

    // Nobody has connected in this slot.
    ReportCaps(3, kAllCaps);
    assert(Used(3, kSmoke) == 0);

    // Each connection starts again.
    assert(Accepts(1, kOurClient) && Used(1, kSmoke) == 0);
    ReportCaps(1, kAllCaps);
    assert(Used(1, kSmoke) == 2);
}

void TestMalformedCaps() {
    StartTest();
    assert(Accepts(1, kOurClient));
    const std::string tooLong = "1," + std::string(cse::features::kMaxPolicyBytes, '1');
    for (const std::string& caps : {std::string(), std::string("2 1"), std::string("1,"), std::string("1,20"),
                                    std::string("0,21"), std::string("1,!21"), std::string("1,2x"),
                                    std::string("1 ,21"), tooLong}) {
        ReportCaps(1, caps);
        assert(Used(1, kSmoke) == 0);
    }
    assert(Command(1, {kCapsCommand}) && Command(1, {kCapsCommand, "1", ",", "21"}));
    assert(Used(1, kSmoke) == 0);
    // None of them used up the one chance.
    ReportCaps(1, kAllCaps);
    assert(Used(1, kSmoke) == 2);

    // Other commands go on to the game.
    assert(!Command(1, {"csecapsx", kAllCaps}) && !Command(1, {"cse"}) && !Command(1, {"jointeam", "1"}));
}

void TestForbiddenFeatures() {
    StartTest();
    Join(1, "1,211111");
    assert(Used(1, kSmoke) == 2 && Used(1, kRadar) == 0);
    Join(1, "1,92");
    assert(Used(1, kSmoke) == 0 && Used(1, kFog) == 0);

    // A plugin has limited the version.
    LoadMap("de_test");
    pluginTexts = {kSmoke};
    assert(Call("cse_set_feature", {0, 2, 1}) != 0);
    StartMap();
    Join(1, "1,21");
    Join(2, "1,11");
    assert(Used(1, kSmoke) == 0 && Used(1, kFog) == 1 && Used(2, kSmoke) == 1);

    StartTest("{}");
    Join(1);
    assert(Used(1, kSmoke) == 0 && Used(1, kFog) == 0);
}

void TestOtherClients() {
    StartTest(R"({"features": {"example_smoke": "allow"}})");
    assert(Keep(kSmoke, 2, 0, {1}));
    for (const char* info : {"", kStockClient, kOldClient, "\\*cse\\0", kProxy, "\\*hltv\\1\\*cse\\1"}) {
        Join(1, "1,2", info);
        assert(Used(1, kSmoke) == 0 && !Send(1, kSmoke, 2, {1}) && !Send(0, kSmoke, 2, {1}));
    }
    // An older client of ours, which does not know the command, and a bot.
    assert(Accepts(2, kOurClient));
    PutInServer(2);
    fake[3] = true;
    assert(Accepts(3, ""));
    PutInServer(3);
    fake[3] = false;
    assert(Used(2, kSmoke) == 0 && Used(3, kSmoke) == 0);
    assert(Keep(kSmoke, 2, 1, {2}));
    DeliverAll();
    for (const Client& client : clients) {
        assert(client.parts == 0);
    }
}

void TestSend() {
    StartTest();
    Join(1);
    Join(2, "1,1");
    Join(3, "1");
    const Bytes large = Pattern(kMaxSentBytes);
    assert(Send(1, kSmoke, 2, {0, 127, 128, 255}) && Send(1, kFog, 1, {}) && Send(1, kSmoke, 2, large));
    auto messages = Deliver(1);
    assert(messages.size() == 3);
    assert(Is(messages[0], kSmokeNumber, 2, {0, 127, 128, 255}) && Is(messages[1], kFogNumber, 1, {}));
    assert(Is(messages[2], kSmokeNumber, 2, large));
    assert(Take(2).empty() && Take(3).empty());

    // Only the same version, and only who uses it.
    assert(!Send(1, kSmoke, 1, {1}) && !Send(2, kSmoke, 2, {1}) && !Send(2, kFog, 1, {1}) && !Send(3, kSmoke, 1, {1}));
    assert(!Send(4, kSmoke, 2, {1}) && !Send(1, kRadar, 1, {1}) && !Send(1, "unknown", 1, {1}));
    assert(!Send(1, kSmoke, 2, Pattern(kMaxSentBytes + 1)) && !Send(1, kSmoke, 3, {1}) && pluginErrors == 0);
    // Nothing of an array is read that is said to be too large.
    SetData({1});
    pluginTexts = {kSmoke};
    assert(Call("cse_send", {1, 0, 2, 0, INT32_MAX}) == 0 && Call("cse_keep", {0, 2, 0, 0, INT32_MAX}) == 0);

    // To everybody who uses the version.
    Join(4);
    assert(Send(0, kSmoke, 2, {5}) && Send(0, kSmoke, 1, {6}) && !Send(0, kRadar, 1, {7}));
    messages = Deliver(1);
    assert(messages.size() == 1 && Is(messages[0], kSmokeNumber, 2, {5}));
    messages = Take(2);
    assert(messages.size() == 1 && Is(messages[0], kSmokeNumber, 1, {6}));
    messages = Take(4);
    assert(messages.size() == 1 && Is(messages[0], kSmokeNumber, 2, {5}) && clients[3].parts == 0);
    Disconnect(2);
    assert(!Send(0, kSmoke, 1, {1})); // Nobody uses it any more.

    // Cells with a sign.
    pluginTexts = {kSmoke};
    pluginArray = {-1, -128};
    assert(Call("cse_send", {1, 0, 2, 0, 2}) != 0);
    messages = Deliver(1);
    assert(messages.size() == 1 && Is(messages[0], kSmokeNumber, 2, {255, 128}));
}

void TestMistakesOfPlugins() {
    StartTest();
    Join(1);
    assert(!Send(-1, kSmoke, 2, {1}) && !Send(kMaxPlayers + 1, kSmoke, 2, {1}) && pluginErrors == 2);
    assert(!Send(1, kSmoke, 0, {1}) && !Send(1, kSmoke, 10, {1}) && !Keep(kSmoke, 0, 0, {1}) && pluginErrors == 5);
    assert(!Keep(kSmoke, 2, -1, {1}) && !Keep(kSmoke, 2, 256, {1}) && pluginErrors == 7);
    pluginTexts = {kSmoke};
    assert(Call("cse_send", {1, 0, 2, 0, -1}) == 0 && Call("cse_keep", {0, 2, 0, 0, -1}) == 0 && pluginErrors == 9);
    assert(Call("cse_send", {1, 0, 2, 0}) == 0 && Call("cse_keep", {0, 2, 0, 0}) == 0 && pluginErrors == 11);
    assert(Used(0, kSmoke) == 0 && Used(kMaxPlayers + 1, kSmoke) == 0 && pluginErrors == 13);
    assert(Call("cse_client_feature", {1}) == 0 && pluginErrors == 14);
    assert(Deliver(1).empty());
}

void TestKept() {
    StartTest();
    Join(1);
    assert(Keep(kSmoke, 2, 0, {1}) && Keep(kSmoke, 2, 7, {2}) && Keep(kFog, 1, 255, {3}) && Keep(kSmoke, 1, 0, {4}));
    auto messages = Deliver(1);
    assert(messages.size() == 3 && IsKept(messages[0], kSmokeNumber, 2, 0, {1}) &&
           IsKept(messages[1], kSmokeNumber, 2, 7, {2}) && IsKept(messages[2], kFogNumber, 1, 255, {3}));

    // A late player gets the last state once, in the version that the player uses.
    assert(Keep(kSmoke, 2, 0, {5}) && Keep(kSmoke, 2, 7, {}));
    Join(2);
    Join(3, "1,1");
    DeliverAll();
    messages = Take(2);
    assert(messages.size() == 2 && IsKept(messages[0], kSmokeNumber, 2, 0, {5}) &&
           IsKept(messages[1], kFogNumber, 1, 255, {3}));
    messages = Take(3);
    assert(messages.size() == 1 && IsKept(messages[0], kSmokeNumber, 1, 0, {4}));
    messages = Take(1);
    assert(messages.size() == 2 && IsKept(messages[0], kSmokeNumber, 2, 0, {5}) &&
           IsKept(messages[1], kSmokeNumber, 2, 7, {}));
    ReportCaps(2, kAllCaps);
    assert(Deliver(2).empty());

    // Not allowed, unknown or too large. What the slot holds stays.
    assert(!Keep(kRadar, 1, 0, {1}) && !Keep("unknown", 1, 0, {1}) && !Keep(kSmoke, 3, 0, {1}));
    assert(!Keep(kSmoke, 2, 0, Pattern(kMaxSentBytes)) && pluginErrors == 0);
    Join(4);
    messages = Deliver(4);
    assert(messages.size() == 2 && IsKept(messages[0], kSmokeNumber, 2, 0, {5}) && Take(1).empty());
}

// AMXX tells plugins about a new player before it tells the module.
void TestSendingFromClientPutInServer() {
    StartTest();
    assert(Keep(kSmoke, 2, 0, {1}));
    onPutInServer = [](int player) {
        assert(Send(player, kSmoke, 2, {2}) && Keep(kFog, 1, 0, {3}));
    };
    Join(1);
    onPutInServer = nullptr;
    const auto messages = Deliver(1);
    assert(messages.size() == 3 && IsKept(messages[0], kSmokeNumber, 2, 0, {1}) &&
           Is(messages[1], kSmokeNumber, 2, {2}) && IsKept(messages[2], kFogNumber, 1, 0, {3}));

    // While a player still loads the map, only what is kept waits for the player.
    assert(Accepts(2, kOurClient));
    ReportCaps(2, kAllCaps);
    assert(!Send(2, kSmoke, 2, {4}) && Send(0, kSmoke, 2, {4}) && Keep(kSmoke, 2, 0, {5}));
    DeliverAll();
    assert(clients[2].parts == 0);
    PutInServer(2);
    const auto late = Deliver(2);
    assert(late.size() == 2 && IsKept(late[0], kSmokeNumber, 2, 0, {5}) && IsKept(late[1], kFogNumber, 1, 0, {3}));
}

void TestBeforeTheDecision() {
    LoadMap("de_test");
    clients = {};
    WriteFeatureFile(kSomeFeatures);
    // In plugin_precache, where CseExt has no number yet, and in plugin_init.
    assert(Keep(kSmoke, 2, 0, {1}) && Keep(kRadar, 1, 0, Pattern(10000)) && !Keep("unknown", 1, 0, {1}));
    assert(!Keep(kSmoke, 3, 0, {1}) && !Send(0, kSmoke, 2, {1}));
    ActivateMap();
    assert(Keep(kFog, 1, 0, {2}) && !Keep(kSmoke, 1, 0, Pattern(10000)));
    CseStartFrame();
    // What the map forbids takes no room any more.
    assert(!Keep(kRadar, 1, 0, {1}) && Keep(kSmoke, 1, 0, Pattern(10000)));
    Join(1);
    const auto messages = Deliver(1);
    assert(messages.size() == 2 && IsKept(messages[0], kSmokeNumber, 2, 0, {1}) &&
           IsKept(messages[1], kFogNumber, 1, 0, {2}));

    // The first player decides, before the first frame.
    LoadMap("de_test");
    assert(Keep(kRadar, 1, 0, {1}));
    ActivateMap();
    Join(1, "1,211");
    assert(Used(1, kSmoke) == 2 && Used(1, kRadar) == 0 && !Keep(kRadar, 1, 1, {1}) && Deliver(1).empty());
}

void TestMapChange() {
    StartTest();
    Join(1);
    assert(Keep(kSmoke, 2, 0, {1}) && Send(1, kSmoke, 2, Pattern(kMaxSentBytes)));
    assert(RunFrame() > 0);

    LoadMap("de_next");
    assert(Used(1, kSmoke) == 0);
    assert(Keep(kSmoke, 2, 1, {2}));
    StartMap();
    // The answer to the last map comes late.
    ReportCaps(1, "1,1");
    assert(Used(1, kSmoke) == 0);
    Join(1);
    const auto messages = Deliver(1);
    assert(messages.size() == 1 && IsKept(messages[0], kSmokeNumber, 2, 1, {2}));

    // Nothing is left from a map that kept something.
    StartTest();
    Join(1);
    assert(Deliver(1).empty() && clients[1].parts == 0);
}

void TestSlotReuse() {
    StartTest();
    Join(1);
    assert(Send(1, kSmoke, 2, Pattern(kMaxSentBytes)) && RunFrame() > 0);
    Disconnect(1);
    assert(!Send(1, kSmoke, 2, {1}) && RunFrame(1.0f) == 0);

    // The next player in the slot uses nothing.
    assert(Accepts(1, kStockClient));
    PutInServer(1);
    assert(RunFrame(1.0f) == 0 && Used(1, kSmoke) == 0);
    Disconnect(1);
    Join(1);
    assert(Send(1, kSmoke, 2, {1}));
    auto messages = Deliver(1);
    assert(messages.size() == 1 && Is(messages[0], kSmokeNumber, 2, {1}));

    // A player who connects again without having left.
    assert(Send(1, kSmoke, 2, Pattern(kMaxSentBytes)) && RunFrame() > 0);
    CseClientLeave(&entities[1]);
    assert(Used(1, kSmoke) == 0);
    Join(1, "1,1");
    assert(Deliver(1).empty() && Used(1, kSmoke) == 1);

    // One who leaves while loading. The game does not hear of it, and its bots come without asking to join.
    assert(Accepts(2, kOurClient));
    ReportCaps(2, kAllCaps);
    assert(Used(2, kSmoke) == 2);
    Disconnect(2);
    assert(Used(2, kSmoke) == 0);
    PutInServer(2);
    assert(!Send(2, kSmoke, 2, {1}));
}

void TestRefusedPlayer() {
    StartTest(R"({"features": {"example_smoke": "require"}})");
    Join(1);
    // Refused, in the slot of a player whose leaving nobody reported.
    assert(!Accepts(1, kStockClient) && Used(1, kSmoke) == 0);
}

void TestFullQueue() {
    StartTest();
    Join(1);
    Join(2);
    const Bytes large = Pattern(kMaxSentBytes - kEntryCost);
    assert(Send(1, kSmoke, 2, large) && Send(1, kSmoke, 2, large) && !Send(1, kSmoke, 2, {1}));
    // The others still get it.
    assert(!Send(0, kSmoke, 2, {2}) && Keep(kSmoke, 2, 0, {3}));
    DeliverAll();
    auto messages = Take(1);
    assert(messages.size() == 3 && IsKept(messages[2], kSmokeNumber, 2, 0, {3}));
    messages = Take(2);
    assert(messages.size() == 2 && Is(messages[0], kSmokeNumber, 2, {2}));
    assert(Send(1, kSmoke, 2, {4}) && Deliver(1).size() == 1);
}

void ExpectNoMessages() {
    Join(1);
    assert(Used(1, kSmoke) == 0 && !Send(1, kSmoke, 2, {1}) && !Keep(kSmoke, 2, 0, {1}));
    DeliverAll();
    assert(clients[1].parts == 0 && pluginErrors == 0);
}

void TestRegistration() {
    // ReHLDS keeps the number from map to map.
    StartTest();
    assert(registration.calls <= 1 && logged.empty());

    // Another plugin has registered it with a variable size.
    registration = {-1, false, 0, {}};
    StartTest();
    Join(1);
    assert(Used(1, kSmoke) == 2 && logged.empty() && registration.calls == 0);

    registration = {4, true, 0, {}};
    LoadMap("de_test");
    assert(Keep(kSmoke, 2, 0, {1}));
    StartMap();
    RunFrame();
    assert(Logged("fixed size") && logged.find("CseExt") == logged.rfind("CseExt") && registration.calls == 0);
    ExpectNoMessages();
    assert(joinCommand(1).find("cse_features") == 0); // The features work without messages.

    registration = {};
    LoadMap("de_test");
    assert(Keep(kSmoke, 2, 1, {2}));
    StartMap();
    Join(1);
    assert(Used(1, kSmoke) == 2 && logged.empty());
    const auto messages = Deliver(1);
    assert(messages.size() == 1 && IsKept(messages[0], kSmokeNumber, 2, 1, {2}));
}

// Runs first, because a number stays once it has been given.
void TestNoFreeNumber() {
    registration.numberFree = false;
    StartTest(R"({"features": {"example_smoke": "allow", "example_fog": "off", "example_radar": "off"}})");
    assert(Logged("message numbers are in use") && registration.calls == 1);
    // All other messages keep their numbers, and get them when few are left.
    assert((registration.names == std::vector<std::string>{kStatsMessage, cse::forms::kUserMessage, kHudMessage,
                                                           kGameMessage, kPluginMessage, kUserMessage}));
    ExpectNoMessages();
    registration = {};
}

// What the game gets when it registers a message and the engine answers with this number.
int RegisterInGame(const char* name, int engineResult, META_RES status = MRES_IGNORED) {
    metaStatus = status;
    metaEngineResult = engineResult;
    metaResult = MRES_UNSET;
    const int number = CseUserMessageRegistered(name, 1);
    assert(metaResult == MRES_IGNORED || metaResult == MRES_OVERRIDE);
    return metaResult == MRES_OVERRIDE ? number : engineResult;
}

// The game registers two messages again on every map. ReHLDS refuses that once all numbers are in use.
void TestKnownMessagesKeepTheirNumbers() {
    constexpr int kOtherNumber = 90;
    assert(RegisterInGame("InitHUD", 0) == kInitHudId);
    assert(RegisterInGame("Unknown", 0) == 0);
    assert(RegisterInGame("InitHUD", kOtherNumber) == kOtherNumber);
    // Another plugin has decided, and the engine's result may not exist.
    RegisterInGame("InitHUD", 0, MRES_SUPERCEDE);
    assert(metaResult == MRES_IGNORED);
    RegisterInGame("InitHUD", 0, MRES_OVERRIDE);
    assert(metaResult == MRES_IGNORED);
}

void TestReliableBuffer() {
    StartTest();
    Join(1);
    assert(Send(1, kSmoke, 2, Pattern(kMaxSentBytes)));
    // Nobody takes anything from the buffer, so it stops growing. Other data counts too.
    for (int frame = 0; frame < 100; ++frame) {
        RunFrame(1.0f);
    }
    constexpr int kPartBytes = static_cast<int>(kMaxPartBytesOnWire);
    assert(reliableBytes[1] > kMaxReliableBytes - kPartBytes);
    reliableBytes[1] = kMaxReliableBytes - kPartBytes;
    assert(RunFrame(1.0f) == 1);
    reliableBytes[1] = 60000;
    userMessages.clear();
    CseStartFrame();
    assert(userMessages.empty());
    assert(Deliver(1).size() == 1);
}

// Counts the bytes on the wire that a player gets in ten seconds.
int BytesInTenSeconds(const char* rate) {
    StartTest();
    Join(1, kAllCaps, (std::string("\\*cse\\1") + rate).c_str());
    const Bytes large = Pattern(kMaxSentBytes - kEntryCost);
    int bytes = 0;
    for (int frame = 0; frame < 1000; ++frame) {
        Send(1, kSmoke, 2, large);
        RunFrame();
        bytes += reliableBytes[1];
        EmptyBuffers();
    }
    return bytes;
}

bool IsAbout(int value, int expected) {
    constexpr int kBurst = 1200;
    return value > expected - kBurst && value < expected + kBurst;
}

void TestPace() {
    assert(IsAbout(BytesInTenSeconds("\\rate\\20000"), 50000));
    assert(IsAbout(BytesInTenSeconds("\\rate\\100000"), 81920));
    assert(IsAbout(BytesInTenSeconds(""), 2500) && IsAbout(BytesInTenSeconds("\\rate\\x"), 2500));
    // The limits of the server.
    highestRate.value = 10000.0f;
    assert(IsAbout(BytesInTenSeconds("\\rate\\30000"), 25000));
    highestRate.value = 0.0f;
    lowestRate.value = 20000.0f;
    assert(IsAbout(BytesInTenSeconds("\\rate\\5000"), 50000));
    lowestRate.value = 0.0f;

    // A new player does not pay for the last one in the slot, and the clock of a new map starts again.
    StartTest();
    Join(1);
    globals.time = 5000.0f;
    assert(Send(1, kSmoke, 2, Pattern(kMaxSentBytes)) && RunFrame() > 1);
    Disconnect(1);
    Join(1);
    assert(Send(1, kSmoke, 2, {1}) && RunFrame() == 1);
    StartTest();
    Join(1);
    assert(Send(1, kSmoke, 2, {1}) && RunFrame() == 1);
}

void TestFullServer() {
    StartTest();
    for (int player = 1; player <= kMaxPlayers; ++player) {
        Join(player);
    }
    const Bytes large = Pattern(kMaxKeptSentBytes - kEntryCost);
    assert(Keep(kSmoke, 2, 0, large));
    // The players take turns.
    for (int frame = 1; frame <= 3; ++frame) {
        EmptyBuffers();
        assert(RunFrame(1.0f) == kMaxPartsInFrame);
        for (int player = 1; player <= kMaxPlayers; ++player) {
            assert(clients[player].parts == frame);
        }
    }
    // One who cannot get more does not hold up the others.
    reliableBytes[5] = 5000;
    userMessages.clear();
    globals.time += 1.0f;
    CseStartFrame();
    assert(userMessages.size() == kMaxPartsInFrame);
    assert(std::none_of(userMessages.begin(), userMessages.end(),
                        [](const UserMessage& message) { return message.player == &entities[5]; }));
    for (const UserMessage& message : userMessages) {
        ReadPart(clients[message.player - entities], Bytes(message.bytes.begin(), message.bytes.end()));
    }
    DeliverAll();
    for (int player = 1; player <= kMaxPlayers; ++player) {
        const auto messages = Take(player);
        assert(messages.size() == 1 && IsKept(messages[0], kSmokeNumber, 2, 0, large));
    }
}

// The turns go on where the last frame ended, so nobody gets more than the others.
void TestTurns() {
    constexpr int kPlayers = 20;
    constexpr int kFrames = 5;
    StartTest();
    for (int player = 1; player <= kPlayers; ++player) {
        Join(player);
    }
    assert(Send(0, kSmoke, 2, Pattern(kMaxSentBytes)));
    for (int frame = 0; frame < kFrames; ++frame) {
        EmptyBuffers();
        assert(RunFrame(1.0f) == kMaxPartsInFrame);
    }
    for (int player = 1; player <= kPlayers; ++player) {
        assert(clients[player].parts == kMaxPartsInFrame * kFrames / kPlayers);
    }
}

// Only one slot, so there is no choice for the map and nobody is asked.
void TestSinglePlayer() {
    globals.maxClients = 1;
    StartTest();
    Join(1);
    assert(Used(1, kSmoke) == 0 && Keep(kSmoke, 2, 0, {1}) && !Send(1, kSmoke, 2, {1}));
    DeliverAll();
    assert(clients[1].parts == 0);
    pluginErrors = 0;
    assert(Used(2, kSmoke) == 0 && pluginErrors == 1);
    globals.maxClients = kMaxPlayers;
}
}

int main() {
    Open();
    TestNoFreeNumber();
    TestCaps();
    TestCapsAreAcceptedOnce();
    TestMalformedCaps();
    TestForbiddenFeatures();
    TestOtherClients();
    TestSend();
    TestMistakesOfPlugins();
    TestKept();
    TestSendingFromClientPutInServer();
    TestBeforeTheDecision();
    TestMapChange();
    TestSlotReuse();
    TestRefusedPlayer();
    TestFullQueue();
    TestRegistration();
    TestKnownMessagesKeepTheirNumbers();
    TestReliableBuffer();
    TestPace();
    TestFullServer();
    TestTurns();
    TestSinglePlayer();
    Close();
    return 0;
}
