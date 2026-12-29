#include "cse_features.h"

#include <algorithm>
#include <iterator>
#include <utility>

namespace cse::features {
namespace {
constexpr int kDecimalBase = 10;
constexpr char kEntrySeparator = ',';
constexpr char kRequiredMark = '!';
constexpr char kOffDigit = '0';
constexpr char kInfoSeparator = '\\';

// The server forms version of each level, starting with level 0, a stock client.
constexpr int kFormsVersions[] = {0, 2};

// Settings that the server needs from every player. Keys that start with '*' are kept too.
constexpr std::string_view kNeededSettings[] = {
    "name", "model", "topcolor", "bottomcolor", "rate", "cl_updaterate", "cl_lw", "cl_lc", "cl_dlmax", "password",
    "_cl_autowepswitch"};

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

bool IsAllowed(const Choice& choice) {
    return choice.version >= 1 && choice.version <= kMaxVersion;
}

// Reads the entries after the comma, one digit for each feature.
bool ParseChoices(std::string_view text, std::vector<Choice>& choices) {
    bool required = false;
    for (const char letter : text) {
        if (letter == kRequiredMark && !required) {
            required = true;
            continue;
        }
        if (letter < kOffDigit || letter > kOffDigit + kMaxVersion || (required && letter == kOffDigit)) {
            return false;
        }
        choices.push_back({letter - kOffDigit, required});
        required = false;
    }
    // The last entry is never off, because the writer leaves such entries out.
    return !required && !choices.empty() && IsAllowed(choices.back());
}

struct InfoPair {
    std::string_view key;
    std::string_view value;
};

std::string PairText(std::string_view key, std::string_view value) {
    return std::string(1, kInfoSeparator).append(key).append(1, kInfoSeparator).append(value);
}

// Splits an info string, "\key\value" for each pair. Only the first pair can stand without its separator. A last key
// without a value goes to the rest, with its separator.
std::vector<InfoPair> SplitInfo(std::string_view info, std::string_view& rest) {
    std::vector<InfoPair> pairs;
    while (!info.empty()) {
        const std::size_t keyStart = info.front() == kInfoSeparator ? 1 : 0;
        const std::size_t keyEnd = info.find(kInfoSeparator, keyStart);
        if (keyEnd == std::string_view::npos) {
            break;
        }
        const std::size_t pairEnd = std::min(info.find(kInfoSeparator, keyEnd + 1), info.size());
        pairs.push_back({info.substr(keyStart, keyEnd - keyStart), info.substr(keyEnd + 1, pairEnd - keyEnd - 1)});
        info.remove_prefix(pairEnd);
    }
    rest = info;
    return pairs;
}

// Copies serverinfo without our keys, which an owner may have set by hand. Longer keys such as "cse_other" stay.
std::string WithoutOurKeys(std::string_view info) {
    std::string_view rest;
    std::string others;
    for (const InfoPair& pair : SplitInfo(info, rest)) {
        if (pair.key != kPolicyKey && pair.key != kFogKey) {
            others += PairText(pair.key, pair.value);
        }
    }
    return others;
}

bool IsNeeded(std::string_view key) {
    return (!key.empty() && key.front() == '*') ||
           std::find(std::begin(kNeededSettings), std::end(kNeededSettings), key) != std::end(kNeededSettings);
}

// Returns the end when every setting is needed.
std::vector<InfoPair>::iterator LargestOptional(std::vector<InfoPair>& pairs) {
    auto largest = pairs.end();
    for (auto pair = pairs.begin(); pair != pairs.end(); ++pair) {
        if (!IsNeeded(pair->key) && (largest == pairs.end() ||
            pair->key.size() + pair->value.size() > largest->key.size() + largest->value.size())) {
            largest = pair;
        }
    }
    return largest;
}
} // namespace

bool ParsePolicy(std::string_view text, Policy& policy) {
    policy = {};
    if (text.size() > kMaxPolicyBytes) {
        return false;
    }
    const std::size_t comma = text.find(kEntrySeparator);
    const std::string_view levelText = text.substr(0, comma);
    Policy parsed;
    if (!ParseNumber(levelText, kMaxLevel, parsed.level) || levelText.front() == kOffDigit ||
        parsed.level > kMaxLevel) {
        return false;
    }
    if (comma != std::string_view::npos && !ParseChoices(text.substr(comma + 1), parsed.choices)) {
        return false;
    }
    policy = std::move(parsed);
    return true;
}

std::string WritePolicy(const Policy& policy) {
    std::string entries;
    std::size_t lastAllowedEnd = 0;
    for (const Choice& choice : policy.choices) {
        if (!IsAllowed(choice)) {
            entries += kOffDigit;
            continue;
        }
        if (choice.required) {
            entries += kRequiredMark;
        }
        entries += static_cast<char>(kOffDigit + choice.version);
        lastAllowedEnd = entries.size();
    }
    entries.resize(lastAllowedEnd);
    const std::string level = std::to_string(std::clamp(policy.level, 1, kMaxLevel));
    return entries.empty() ? level : level + kEntrySeparator + entries;
}

bool AllowsAnything(const Policy& policy) {
    return std::any_of(policy.choices.begin(), policy.choices.end(), IsAllowed);
}

Choice ChoiceOf(const Policy& policy, int number) {
    if (number < 1 || static_cast<std::size_t>(number) > policy.choices.size()) {
        return {};
    }
    return policy.choices[static_cast<std::size_t>(number) - 1];
}

int AllowedVersion(const Feature& feature, const Policy& policy, bool throughHltv) {
    if (throughHltv && !feature.hltv) {
        return 0;
    }
    const int offered = ChoiceOf(policy, feature.number).version;
    return offered < feature.minVersion ? 0 : std::min(offered, feature.maxVersion);
}

std::string PolicyCommand(const Policy& policy, std::string_view fogLine) {
    if (!AllowsAnything(policy) && fogLine.empty()) {
        return {};
    }
    std::string command = std::string(kPolicyCommand).append(" \"").append(WritePolicy(policy)).append("\"");
    if (!fogLine.empty()) {
        command.append(" \"").append(fogLine).append("\"");
    }
    return command.append("\n");
}

HltvCommand HltvServerinfoCommand(std::string_view serverinfo, const Policy& policy, std::string_view fogLine) {
    HltvCommand command;
    const bool anythingAllowed = AllowsAnything(policy);
    if (!anythingAllowed && fogLine.empty()) {
        return command;
    }

    const std::string policyText = WritePolicy(policy);
    std::string info = WithoutOurKeys(serverinfo).append(PairText(kPolicyKey, policyText));
    const bool policyFits = policyText.size() <= kMaxHltvValueBytes && info.size() <= kMaxHltvServerinfoBytes;
    if (!fogLine.empty()) {
        const std::string fogText = PairText(kFogKey, fogLine);
        if (policyFits && fogLine.size() <= kMaxHltvValueBytes &&
            info.size() + fogText.size() <= kMaxHltvServerinfoBytes) {
            info += fogText;
        } else {
            command.withoutFog = true;
        }
    }
    command.withoutPolicy = anythingAllowed && !policyFits;
    // Without the fog line, a policy that allows nothing tells the viewers nothing.
    if (policyFits && (anythingAllowed || !command.withoutFog)) {
        command.text = "fullserverinfo \"" + info + "\"\n";
    }
    return command;
}

int ClientLevel(std::string_view marker) {
    int level = 0;
    return ParseNumber(marker, kLevel, level) ? std::min(level, kLevel) : 0;
}

int FormsVersion(int level) {
    constexpr int kLastLevel = static_cast<int>(std::size(kFormsVersions)) - 1;
    return kFormsVersions[std::clamp(level, 0, kLastLevel)];
}

const char* JoinRefusal(std::string_view marker, std::string_view formsMarker) {
    if (ClientLevel(marker) != 0) {
        return nullptr;
    }
    // Clients refuse texts with some words in them, such as "volume".
    return formsMarker.empty()
        ? "This server requires CounterStrikeExtended. Get it at github.com/baarsik/CounterStrikeExtended"
        : "This server requires a newer CounterStrikeExtended. Please update your game.";
}

bool FitClientMarker(std::string& userinfo, std::size_t capacity, std::vector<std::string>& removedKeys) {
    removedKeys.clear();
    std::string_view rest;
    std::vector<InfoPair> pairs = SplitInfo(userinfo, rest);
    if (!rest.empty()) {
        // The marker would become the value of the last key.
        return false;
    }
    pairs.erase(std::remove_if(pairs.begin(), pairs.end(), [](const InfoPair& pair) {
        return pair.key == kClientKey;
    }), pairs.end());
    pairs.push_back({kClientKey, kClientValue});

    std::vector<std::string> removed;
    while (true) {
        std::string text;
        for (const InfoPair& pair : pairs) {
            text += PairText(pair.key, pair.value);
        }
        if (text.size() < capacity) {
            userinfo = std::move(text);
            removedKeys = std::move(removed);
            return true;
        }
        const auto largest = LargestOptional(pairs);
        if (largest == pairs.end()) {
            return false;
        }
        removed.emplace_back(largest->key);
        pairs.erase(largest);
    }
}

} // namespace cse::features
