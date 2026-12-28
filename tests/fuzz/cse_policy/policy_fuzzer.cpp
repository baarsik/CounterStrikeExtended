// Reads any bytes as a server's published policy, as an owner's setting and as serverinfo.
#include "cse_features.h"

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>

namespace {
// What a serverinfo of the engine can hold.
constexpr std::size_t ServerinfoBytes = 511;
}

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const std::string_view input(reinterpret_cast<const char*>(data), size);
    cse::features::Policy policy;
    cse::features::ParsePolicy(input, policy);

    std::string text;
    cse::features::MakePolicy(input, text);
    // Whatever the server sends, a client must be able to read.
    if (!text.empty() &&
        (text.size() > cse::features::kMaxPolicyBytes || !cse::features::ParsePolicy(text, policy))) {
        std::abort();
    }

    const std::string_view info = input.substr(0, ServerinfoBytes);
    const std::string command = cse::features::HltvServerinfoCommand(info, "1");
    constexpr std::size_t CommandBytes = sizeof("fullserverinfo \"\"\n") - 1;
    if (!command.empty() && command.size() > cse::features::kMaxHltvServerinfoBytes + CommandBytes) {
        std::abort();
    }
    return 0;
}
