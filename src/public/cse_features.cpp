#include "cse_features.h"

#include <algorithm>
#include <iterator>
#include <utility>

namespace cse::features {
namespace {
constexpr std::string_view kNothingAllowed = "none";
constexpr int kDecimalBase = 10;
constexpr char kEntrySeparator = ',';
constexpr char kVersionSeparator = ':';
constexpr char kInfoSeparator = '\\';

// The server forms version of each level, starting with level 0, a stock client.
constexpr int kFormsVersions[] = {0, 2};

// The words that ValidStuffText in the engine's cl_parsefn.cpp looks for. A client that finds one drops the whole
// fullserverinfo, with every key in it. Some matter only in certain places, but all are refused anywhere in a name.
// tests/native/client_messages fails when the filter has a word that is missing here.
constexpr std::string_view kBlockedWords[] = {
    "_restart", "_set", "alias", "bind", "cd", "cl_filterstuffcmd", "cl_redirect", "connect", "developer",
    "ex_interp", "exec", "exit", "fps_max", "kill", "motd_write", "motdfile", "mp3volume", "quit", "rate",
    "removedemo", "retry", "say", "sensitivity", "setdemoinfo", "setinfo", "speak_enabled", "swapdemo", "sys_ticrate",
    "timerefresh", "unbind", "unbindall", "voice_enable", "voice_inputfromfile", "volume", "writecfg"};
// The filter blocks these only at the start of a command.
constexpr std::string_view kBlockedPrefixes[] = {"cl_", "gl_", "hud_", "m_", "r_"};

// Info strings store "\key\value".
constexpr std::size_t InfoPairBytes(std::string_view key, std::size_t valueBytes) {
    return 1 + key.size() + 1 + valueBytes;
}

// Reads digits only. A number above the limit is read as limit + 1.
bool ParseNumber(std::string_view text, int limit, int& number) {
    if (text.empty()) {
        return false;
    }
    number = 0;
    for (const char digit : text) {
        if (digit < '0' || digit > '9') {
            return false;
        }
        number = std::min(number * kDecimalBase + (digit - '0'), limit + 1);
    }
    return true;
}

bool ParseBounded(std::string_view text, int& number) {
    return ParseNumber(text, kMaxVersion, number) && number >= 1 && number <= kMaxVersion;
}

bool IsName(std::string_view name) {
    return !name.empty() && name.size() <= kMaxNameBytes && std::all_of(name.begin(), name.end(), [](char letter) {
        return (letter >= 'a' && letter <= 'z') || (letter >= '0' && letter <= '9') || letter == '_';
    });
}

bool IsBlockedByClients(std::string_view name) {
    for (const std::string_view word : kBlockedWords) {
        if (name.find(word) != std::string_view::npos) {
            return true;
        }
    }
    for (const std::string_view prefix : kBlockedPrefixes) {
        if (name.substr(0, prefix.size()) == prefix) {
            return true;
        }
    }
    return false;
}

// Adds one "name:version" entry. A name may appear only once.
bool AddOffer(std::string_view entry, Policy& policy) {
    const std::size_t colon = entry.find(kVersionSeparator);
    if (colon == std::string_view::npos) {
        return false;
    }
    const std::string_view name = entry.substr(0, colon);
    int version = 0;
    if (!IsName(name) || OfferedVersion(policy, name) != 0 || !ParseBounded(entry.substr(colon + 1), version)) {
        return false;
    }
    policy.offers.push_back({std::string(name), version});
    return true;
}

// Returns the text up to the next comma and removes both from the list.
std::string_view TakeEntry(std::string_view& list, bool& more) {
    const std::size_t comma = list.find(kEntrySeparator);
    more = comma != std::string_view::npos;
    const std::string_view entry = list.substr(0, comma);
    list.remove_prefix(more ? comma + 1 : list.size());
    return entry;
}

std::string_view TrimSpaces(std::string_view text) {
    const std::size_t first = text.find_first_not_of(' ');
    if (first == std::string_view::npos) {
        return {};
    }
    return text.substr(first, text.find_last_not_of(' ') - first + 1);
}

bool ParseSetting(std::string_view setting, Policy& policy) {
    if (setting == kNothingAllowed) {
        return true;
    }
    bool more = true;
    while (more) {
        if (!AddOffer(TrimSpaces(TakeEntry(setting, more)), policy) || IsBlockedByClients(policy.offers.back().name)) {
            return false;
        }
    }
    return true;
}

std::string Command(std::string_view name, std::string_view argument) {
    return std::string(name).append(" \"").append(argument).append("\"\n");
}

// Copies serverinfo without the policy key. Longer keys such as "cse_other" stay.
std::string WithoutPolicy(std::string_view info) {
    std::string others;
    while (!info.empty()) {
        // Only the first pair can stand without its separator.
        const std::size_t keyStart = info.front() == kInfoSeparator ? 1 : 0;
        const std::size_t keyEnd = info.find(kInfoSeparator, keyStart);
        const std::size_t nextKey =
            keyEnd == std::string_view::npos ? keyEnd : info.find(kInfoSeparator, keyEnd + 1);
        const std::size_t pairEnd = std::min(nextKey, info.size());
        if (info.substr(0, keyEnd).substr(keyStart) != kPolicyKey) {
            others += info.substr(0, pairEnd);
        }
        info.remove_prefix(pairEnd);
    }
    return others;
}
} // namespace

bool ParsePolicy(std::string_view value, Policy& policy) {
    policy = {};
    if (value.size() > kMaxPolicyBytes) {
        return false;
    }
    Policy parsed;
    bool more = false;
    if (!ParseBounded(TakeEntry(value, more), parsed.level)) {
        return false;
    }
    while (more) {
        if (!AddOffer(TakeEntry(value, more), parsed)) {
            return false;
        }
    }
    policy = std::move(parsed);
    return true;
}

PolicyResult MakePolicy(std::string_view setting, std::string& policy) {
    policy.clear();
    setting = TrimSpaces(setting);
    if (setting.empty()) {
        return PolicyResult::Unset;
    }

    const std::string nothing = std::to_string(kLevel);
    Policy parsed;
    if (!ParseSetting(setting, parsed)) {
        policy = nothing;
        return PolicyResult::Invalid;
    }
    policy = nothing;
    for (const Offer& offer : parsed.offers) {
        policy += kEntrySeparator + offer.name + kVersionSeparator + std::to_string(offer.version);
    }
    if (policy.size() > kMaxPolicyBytes) {
        // Never part of a list.
        policy = nothing;
        return PolicyResult::TooLong;
    }
    return PolicyResult::Valid;
}

std::string PolicyCommand(std::string_view policy) {
    return Command(kPolicyCommand, policy);
}

std::string HltvServerinfoCommand(std::string_view serverinfo, std::string_view policy) {
    std::string info = WithoutPolicy(serverinfo);
    if (policy.size() > kMaxHltvPolicyBytes ||
        info.size() + InfoPairBytes(kPolicyKey, policy.size()) > kMaxHltvServerinfoBytes) {
        return {};
    }
    info.append(1, kInfoSeparator).append(kPolicyKey).append(1, kInfoSeparator).append(policy);
    return Command("fullserverinfo", info);
}

int OfferedVersion(const Policy& policy, std::string_view name) {
    for (const Offer& offer : policy.offers) {
        if (offer.name == name) {
            return offer.version;
        }
    }
    return 0;
}

int AllowedVersion(const Feature& feature, const Policy& policy, bool throughHltv) {
    if (throughHltv && !feature.hltv) {
        return 0;
    }
    const int offered = OfferedVersion(policy, feature.name);
    return offered < feature.minVersion ? 0 : std::min(offered, feature.maxVersion);
}

int ClientLevel(std::string_view marker) {
    int level = 0;
    return ParseNumber(marker, kLevel, level) ? std::min(level, kLevel) : 0;
}

int FormsVersion(int level) {
    constexpr int kLastLevel = static_cast<int>(std::size(kFormsVersions)) - 1;
    return kFormsVersions[std::clamp(level, 0, kLastLevel)];
}

bool CanAddClientMarker(std::size_t userinfoBytes, std::size_t capacity) {
    constexpr std::size_t kMarkerBytes = InfoPairBytes(kClientKey, std::string_view(kClientValue).size());
    return userinfoBytes < capacity && kMarkerBytes < capacity - userinfoBytes;
}

} // namespace cse::features
