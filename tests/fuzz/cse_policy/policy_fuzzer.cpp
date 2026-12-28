// Reads any bytes as a server's published policy, as an owner's setting and as serverinfo.
#include "cse_features.h"

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>

namespace {
// More than the longest policy needs.
constexpr std::size_t ServerinfoLimit = 255;
}

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const std::string_view input(reinterpret_cast<const char*>(data), size);
    cse::features::Policy policy;
    cse::features::ParsePolicy(input, policy);

    std::string value;
    cse::features::MakePolicy(input, 0, ServerinfoLimit, value);
    // Whatever the server publishes, a client must be able to read.
    if (!value.empty() &&
        (value.size() > cse::features::kMaxPolicyBytes || !cse::features::ParsePolicy(value, policy))) {
        std::abort();
    }

    std::string info(input);
    cse::features::RemovePolicyKey(info.data());
    const std::string cleared = info.c_str();
    cse::features::RemovePolicyKey(info.data());
    if (cleared != info.c_str()) {
        std::abort();
    }
    return 0;
}
