// Reads any bytes as cse_features.json and decides with the result, as a server does at a map start.
#include "cse_feature_file.h"

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace {
using namespace cse::features;

void Require(bool condition) {
    if (!condition) {
        std::abort();
    }
}

// Each message is one line of a log, and names a place in the file.
void CheckMessages(const std::vector<Message>& messages, bool readable, std::string_view text) {
    constexpr std::size_t MostMessages = 100;
    constexpr std::size_t LongestMessage = 400;
    Require(messages.size() <= MostMessages);
    bool mistake = false;
    for (const Message& message : messages) {
        mistake = mistake || message.mistake;
        Require(!message.text.empty() && message.text.size() <= LongestMessage);
        for (const char letter : message.text) {
            Require(letter >= ' ' && letter <= '~');
        }
        Require(message.line >= (message.mistake ? 1 : 0) && static_cast<std::size_t>(message.line) <= text.size() + 1);
        Require(message.column >= 0 && static_cast<std::size_t>(message.column) <= text.size() + 1);
    }
    Require(mistake != readable);
}

// Whatever the file contains, our clients must be able to read what the server sends.
void CheckDecision(const Decision& decision) {
    Policy policy;
    Require(ParsePolicy(WritePolicy(decision.policy), policy));
    Require(decision.show != FogShow::On || decision.fog);
    Require(decision.show != FogShow::Off || !decision.fog);
    if (decision.fog) {
        cse::fog::Fog fog;
        Require(cse::fog::ParseFogLine(cse::fog::WriteFogLine(*decision.fog), fog) && fog.density > 0);
    }
    DescribeDecision(Features(), decision);
}
}

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const std::string_view text(reinterpret_cast<const char*>(data), size);
    std::vector<Message> messages;
    const std::shared_ptr<const FeatureFile> file = ReadFeatureFile(text, Features(), messages);
    CheckMessages(messages, file != nullptr, text);

    PluginChoices plugin;
    plugin.fog = FogChoice{FogShow::On, cse::fog::Kind::Free, {1, 2, 3}, 0};
    const cse::fog::FlatFog mapFog{{10, 20, 30}, 0.002f};
    for (const std::string_view map : {std::string_view("de_dust2"), std::string_view("AIM_map"), text.substr(0, 64)}) {
        CheckDecision(Decide(file.get(), Features(), true, {}, {map, mapFog, -100}));
        CheckDecision(Decide(file.get(), Features(), false, plugin, {map, std::nullopt, 9000}));
    }
    return 0;
}
