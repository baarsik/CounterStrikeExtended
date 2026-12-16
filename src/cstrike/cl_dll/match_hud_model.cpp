#include "match_hud_model.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace cse::matchhud {
namespace {

constexpr float kSecondsPerMinute = 60.0f;
constexpr float kTenthsBelow = 10.0f;
// A defuse that the server stopped reporting expires shortly after its end time.
constexpr float kDefuseGraceSeconds = 0.5f;
constexpr int kClockBytes = 16;
// Counter-Strike's scoreboard and chat team colors.
constexpr hud::Color kTerroristColor{255, 63, 63, 255};
constexpr hud::Color kCounterTerroristColor{153, 204, 255, 255};
constexpr hud::Color kNeutralColor{255, 160, 0, 255};

// Connectionless packet headers and A2S message types.
constexpr std::int32_t kSinglePacket = -1;
constexpr std::int32_t kSplitPacket = -2;
constexpr std::uint8_t kRulesRequestType = 'V';
constexpr std::uint8_t kRulesReplyType = 'E';
constexpr std::uint8_t kChallengeType = 'A';
constexpr std::size_t kHeaderBytes = 4;
// A split packet's header: the marker, the reply id, and one byte with the part index above the part count.
constexpr std::size_t kSplitHeaderBytes = 9;
constexpr int kSplitIndexShift = 4;
constexpr std::uint8_t kSplitCountMask = 0x0f;
constexpr std::size_t kChallengeBytes = 4;
constexpr std::size_t kRuleCountBytes = 2;

std::int32_t ReadLong(const std::uint8_t* data) {
    return static_cast<std::int32_t>(static_cast<std::uint32_t>(data[0]) | (static_cast<std::uint32_t>(data[1]) << 8) |
        (static_cast<std::uint32_t>(data[2]) << 16) | (static_cast<std::uint32_t>(data[3]) << 24));
}

float Centiseconds(std::uint16_t value) {
    return static_cast<float>(value) / static_cast<float>(hud::kCentiseconds);
}

} // namespace

void BombClock::Reset() {
    const float rules = ruleLength_;
    *this = BombClock{};
    ruleLength_ = rules;
}

void BombClock::SetRuleLength(float seconds) {
    ruleLength_ = seconds > 0.0f ? seconds : 0.0f;
    if (planted_ && plantTimeKnown_ && ruleLength_ > 0.0f) {
        SetBlow(Source::Rules, plantTime_ + ruleLength_, ruleLength_);
    }
}

void BombClock::Plant(float now, bool plantTimeKnown) {
    if (planted_) {
        return;
    }
    planted_ = true;
    plantTimeKnown_ = plantTimeKnown;
    plantTime_ = now;
    if (plantTimeKnown_ && ruleLength_ > 0.0f) {
        SetBlow(Source::Rules, now + ruleLength_, ruleLength_);
    }
}

float BombClock::FuseLength(float blowTime, float left) const {
    if (plantTimeKnown_) {
        return (std::max)(blowTime - plantTime_, left);
    }
    return (std::max)(ruleLength_, left);
}

void BombClock::RoundTime(float now, float seconds) {
    if (!planted_ || !(seconds > 0.0f)) {
        return;
    }
    const bool withPlant = plantTimeKnown_ && now - plantTime_ <= kPlantRoundTimeSeconds;
    const bool joinedFuse = !plantTimeKnown_ && ruleLength_ > 0.0f && seconds <= ruleLength_;
    if (source_ != Source::RoundTime && !withPlant && !joinedFuse) {
        return;
    }
    SetBlow(Source::RoundTime, now + seconds, FuseLength(now + seconds, seconds));
}

void BombClock::Server(const hud::BombState& bomb, float now) {
    if (!bomb.planted) {
        End();
        return;
    }
    Plant(now);
    if (bomb.left > 0) {
        const float blow = now + Centiseconds(bomb.left);
        SetBlow(Source::Server, blow, FuseLength(blow, Centiseconds(bomb.left)));
    }
    defuser_ = bomb.defuser;
    defuseEnd_ = bomb.defuser ? now + Centiseconds(bomb.defuseLeft) : 0.0f;
    defuseLength_ = bomb.defuser ? static_cast<float>(bomb.defuseLength) : 0.0f;
    serverDefuser_ = bomb.defuser != 0;
}

void BombClock::DropServer() {
    if (source_ == Source::Server) {
        source_ = Source::None;
        blowTime_ = 0.0f;
        length_ = 0.0f;
        if (planted_ && plantTimeKnown_ && ruleLength_ > 0.0f) {
            SetBlow(Source::Rules, plantTime_ + ruleLength_, ruleLength_);
        }
    }
    if (serverDefuser_) {
        defuser_ = 0;
        defuseEnd_ = 0.0f;
        defuseLength_ = 0.0f;
        serverDefuser_ = false;
    }
}

void BombClock::LocalDefuse(int player, float now, float seconds) {
    if (!planted_) {
        return;
    }
    if (seconds <= 0.0f) {
        if (defuser_ == player) {
            defuser_ = 0;
        }
        return;
    }
    defuser_ = player;
    defuseEnd_ = now + seconds;
    defuseLength_ = seconds;
    serverDefuser_ = false;
}

void BombClock::End() {
    Reset();
}

void BombClock::SetBlow(Source source, float blowTime, float length) {
    if (source < source_) {
        return;
    }
    source_ = source;
    blowTime_ = blowTime;
    length_ = (std::max)(0.0f, length);
}

bool BombClock::Planted(float now) const {
    return planted_ && (source_ == Source::None || now <= blowTime_ + kBombGraceSeconds);
}

std::optional<float> BombClock::Left(float now) const {
    if (!planted_ || source_ == Source::None) {
        return std::nullopt;
    }
    return (std::max)(0.0f, blowTime_ - now);
}

float BombClock::Length() const {
    return source_ == Source::None ? 0.0f : length_;
}

int BombClock::Defuser(float now) const {
    return planted_ && defuser_ && now <= defuseEnd_ + kDefuseGraceSeconds ? defuser_ : 0;
}

std::optional<float> BombClock::DefuseLeft(float now) const {
    if (!Defuser(now)) {
        return std::nullopt;
    }
    return (std::max)(0.0f, defuseEnd_ - now);
}

float BombClock::DefuseLength() const {
    return defuseLength_;
}

bool ShowBar(const BarInputs& inputs) {
    if (!inputs.enabled || inputs.hudHidden || inputs.intermission) {
        return false;
    }
    switch (inputs.serverMode) {
        case hud::BarMode::Show:
            return true;
        case hud::BarMode::Hide:
            return false;
        case hud::BarMode::Auto:
        case hud::BarMode::Count:
            break;
    }
    const bool bothTeams = inputs.terrorists.total > 0 && inputs.counterTerrorists.total > 0;
    return bothTeams || inputs.terroristScore != 0 || inputs.counterTerroristScore != 0;
}

hud::Color TeamColor(int team) {
    if (team == kTerrorist) {
        return kTerroristColor;
    }
    return team == kCounterTerrorist ? kCounterTerroristColor : kNeutralColor;
}

std::string TeamIcon(int team) {
    return team == kTerrorist ? "cse/t" : "cse/ct";
}

SideView ResolveSide(hud::Side side, const std::optional<hud::SideState>& override, const TeamInputs& terrorists,
    const TeamInputs& counterTerrorists) {
    SideView view;
    view.team = side == hud::Side::Left ? kCounterTerrorist : kTerrorist;
    if (override && override->team == hud::Team::Terrorist) {
        view.team = kTerrorist;
    } else if (override && override->team == hud::Team::CounterTerrorist) {
        view.team = kCounterTerrorist;
    }
    const TeamInputs& team = view.team == kTerrorist ? terrorists : counterTerrorists;
    view.score = team.score;
    view.alive = team.counts.alive;
    view.total = team.counts.total;
    view.color = TeamColor(view.team);
    view.icon = TeamIcon(view.team);
    if (!override) {
        return view;
    }
    if (override->fields & hud::field::Label) {
        view.label = override->label;
    }
    if (override->fields & hud::field::Color) {
        view.color = override->color;
    }
    if (override->fields & hud::field::Score) {
        view.score = override->score;
    }
    if (override->fields & hud::field::Alive) {
        view.alive = override->alive;
    }
    if (override->fields & hud::field::Total) {
        view.total = override->total;
    }
    if ((override->fields & hud::field::Icon) && !override->icon.empty()) {
        view.icon = override->icon;
    }
    if (view.total > 0) {
        view.alive = (std::min)(view.alive, view.total);
    }
    // Both styles show scores from zero up.
    view.score = (std::max)(0, view.score);
    return view;
}

std::string FormatClock(float seconds, bool tenthsUnderTen) {
    seconds = (std::max)(0.0f, seconds);
    char text[kClockBytes];
    if (tenthsUnderTen && seconds < kTenthsBelow) {
        // Round down so the display never shows more time than is left.
        constexpr int kTenthsPerSecond = 10;
        const int tenths = static_cast<int>(std::floor(seconds * kTenthsPerSecond));
        std::snprintf(text, sizeof(text), "%d.%d", tenths / kTenthsPerSecond, tenths % kTenthsPerSecond);
        return text;
    }
    // Whole seconds round down, as the stock round timer does.
    const int whole = static_cast<int>(seconds);
    const int minutes = whole / static_cast<int>(kSecondsPerMinute);
    std::snprintf(text, sizeof(text), "%d:%02d", minutes, whole % static_cast<int>(kSecondsPerMinute));
    return text;
}

std::vector<std::uint8_t> RulesRequest(std::int32_t challenge) {
    std::vector<std::uint8_t> request(kHeaderBytes, 0xff);
    request.push_back(kRulesRequestType);
    const auto value = static_cast<std::uint32_t>(challenge);
    for (std::size_t byte = 0; byte < kChallengeBytes; ++byte) {
        request.push_back(static_cast<std::uint8_t>(value >> (8 * byte)));
    }
    return request;
}

RulesReply::Result RulesReply::Add(const std::uint8_t* data, std::size_t size) {
    if (!data || size < kHeaderBytes) {
        return Result::Invalid;
    }
    const std::int32_t marker = ReadLong(data);
    if (marker == kSinglePacket) {
        return Parse(data, size);
    }
    if (marker != kSplitPacket || size <= kSplitHeaderBytes) {
        return Result::Invalid;
    }
    const std::int32_t id = ReadLong(data + kHeaderBytes);
    const std::uint8_t numbering = data[kSplitHeaderBytes - 1];
    const std::size_t index = numbering >> kSplitIndexShift;
    const std::size_t count = numbering & kSplitCountMask;
    if (count == 0 || index >= count || count > kMaxParts) {
        return Result::Invalid;
    }
    if (parts_ == 0 || id != splitId_ || count != parts_) {
        // A new reply replaces parts of an earlier one.
        received_ = {};
        splitId_ = id;
        parts_ = count;
    }
    received_[index] = std::vector<std::uint8_t>(data + kSplitHeaderBytes, data + size);
    std::vector<std::uint8_t> whole;
    for (std::size_t part = 0; part < parts_; ++part) {
        if (!received_[part]) {
            return Result::Pending;
        }
        whole.insert(whole.end(), received_[part]->begin(), received_[part]->end());
    }
    // The parts are used up, so a later reply that reuses the id cannot complete from them.
    received_ = {};
    parts_ = 0;
    return Parse(whole.data(), whole.size());
}

RulesReply::Result RulesReply::Parse(const std::uint8_t* data, std::size_t size) {
    if (size <= kHeaderBytes || ReadLong(data) != kSinglePacket) {
        return Result::Invalid;
    }
    const std::uint8_t type = data[kHeaderBytes];
    std::size_t offset = kHeaderBytes + 1;
    if (type == kChallengeType) {
        if (size < offset + kChallengeBytes) {
            return Result::Invalid;
        }
        challenge_ = ReadLong(data + offset);
        return Result::Challenge;
    }
    if (type != kRulesReplyType || size < offset + kRuleCountBytes) {
        return Result::Invalid;
    }
    offset += kRuleCountBytes;
    // The count is not trusted: GoldSrc servers count rules that they then leave out.
    rules_.clear();
    const auto readString = [&](std::string& out) {
        const auto* start = data + offset;
        const auto* end = static_cast<const std::uint8_t*>(std::memchr(start, 0, size - offset));
        if (!end) {
            return false;
        }
        out.assign(reinterpret_cast<const char*>(start), static_cast<std::size_t>(end - start));
        offset += static_cast<std::size_t>(end - start) + 1;
        return true;
    };
    while (offset < size) {
        std::string name;
        std::string value;
        if (!readString(name) || !readString(value)) {
            // Keep the rules read so far when a reply ends early.
            break;
        }
        rules_.emplace_back(std::move(name), std::move(value));
    }
    return Result::Complete;
}

std::optional<std::string> RulesReply::Find(std::string_view name) const {
    for (const auto& [rule, value] : rules_) {
        if (rule == name) {
            return value;
        }
    }
    return std::nullopt;
}

} // namespace cse::matchhud
