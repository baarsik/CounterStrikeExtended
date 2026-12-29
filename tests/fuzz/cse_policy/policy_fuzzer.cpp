// Reads any bytes as a server's policy, as its fog line, as serverinfo and as a player's settings.
#include "cse_features.h"
#include "cse_fog.h"

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

namespace {
// What a serverinfo and a userinfo of the engine can hold.
constexpr std::size_t ServerinfoBytes = 511;
constexpr std::size_t UserinfoCapacity = 256;

void Require(bool condition) {
    if (!condition) {
        std::abort();
    }
}
}

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const std::string_view input(reinterpret_cast<const char*>(data), size);
    // Only the text that our server writes is valid.
    cse::features::Policy policy;
    if (cse::features::ParsePolicy(input, policy)) {
        Require(cse::features::WritePolicy(policy) == input);
    } else {
        Require(policy.level == 0 && policy.choices.empty());
    }
    cse::fog::Fog fog;
    if (cse::fog::ParseFogLine(input, fog)) {
        Require(cse::fog::WriteFogLine(fog) == input);
        const cse::fog::FlatFog flat = cse::fog::ToFlatFog(fog);
        Require(flat.density >= 0.0f && flat.density <= 0.01f);
    }
    const std::string fogLine = cse::fog::WriteFogLine(fog);
    cse::features::PolicyCommand(policy, fogLine);

    const std::string_view info = input.substr(0, ServerinfoBytes);
    const std::string command = cse::features::HltvServerinfoCommand(info, policy, fogLine).text;
    constexpr std::size_t CommandBytes = sizeof("fullserverinfo \"\"\n") - 1;
    Require(command.size() <= cse::features::kMaxHltvServerinfoBytes + CommandBytes);

    std::string userinfo(input);
    std::vector<std::string> removed;
    if (cse::features::FitClientMarker(userinfo, UserinfoCapacity, removed)) {
        constexpr std::string_view Marker = "\\*cse\\1";
        Require(userinfo.size() < UserinfoCapacity && userinfo.size() >= Marker.size());
        Require(std::string_view(userinfo).substr(userinfo.size() - Marker.size()) == Marker);
    } else {
        Require(userinfo == input && removed.empty());
    }
    return 0;
}
