#pragma once

#include "../../public/cse_server_hud.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Engine-free decisions for the match bar and the bomb timer, shared by the HUD and its tests.
namespace cse::matchhud {

// Counter-Strike team numbers as the client stores them from TeamInfo.
inline constexpr int kTerrorist = 1;
inline constexpr int kCounterTerrorist = 2;
// The bomb timer keeps showing zero briefly after the explosion time in case the end message is late.
inline constexpr float kBombGraceSeconds = 2.0f;
// mp_show_bomb_timer sends the fuse as a RoundTime in the plant's own frame; one this soon after it counts.
inline constexpr float kPlantRoundTimeSeconds = 1.0f;

struct TeamCounts {
    int alive{};
    int total{};
};

// The planted bomb, from the best source available: the server HUD module, a RoundTime message sent after the
// plant (ReGameDLL mp_show_bomb_timer), or mp_c4timer from the server's rules counted from the plant.
class BombClock {
public:
    // A new round or a new map: forget the bomb.
    void Reset();
    // mp_c4timer from the server's rules; zero or less means unknown.
    void SetRuleLength(float seconds);
    // A player who joins while the bomb is planted learns of it at once, but not when it was planted; then only the
    // round time or the server can tell when it blows.
    void Plant(float now, bool plantTimeKnown = true);
    // A RoundTime while planted. ReGameDLL's mp_show_bomb_timer sends the fuse with the plant and again on later
    // syncs; other RoundTimes, such as a respawn's, carry the round's time and are ignored. For a player who joined
    // mid-plant, a time no longer than the rules' fuse is taken as the fuse.
    void RoundTime(float now, float seconds);
    void Server(const hud::BombState& bomb, float now);
    // Forgets what the server HUD module sent, keeping the client's own estimate.
    void DropServer();
    // The local player's own defuse progress bar while the bomb is planted.
    void LocalDefuse(int player, float now, float seconds);
    void End();

    bool Planted(float now) const;
    // Seconds to the explosion, when a source knows it.
    std::optional<float> Left(float now) const;
    // The full fuse, for the draining line; zero when unknown.
    float Length() const;
    // The defusing player, or zero.
    int Defuser(float now) const;
    std::optional<float> DefuseLeft(float now) const;
    float DefuseLength() const;

private:
    enum class Source { None, Rules, RoundTime, Server };

    void SetBlow(Source source, float blowTime, float length);
    // The whole fuse for the draining line, from the plant time when known.
    float FuseLength(float blowTime, float left) const;

    bool planted_{};
    bool plantTimeKnown_{};
    float plantTime_{};
    float blowTime_{};
    float length_{};
    Source source_{};
    float ruleLength_{};
    int defuser_{};
    float defuseEnd_{};
    float defuseLength_{};
    bool serverDefuser_{};
};

struct BarInputs {
    bool enabled{};
    bool hudHidden{};
    bool intermission{};
    TeamCounts terrorists;
    TeamCounts counterTerrorists;
    int terroristScore{};
    int counterTerroristScore{};
    hud::BarMode serverMode{};
};

// The bar shows when it is on and either both teams have players or a team has scored, so it stays away on
// single-team servers such as kreedz or surf. A server can force it either way.
bool ShowBar(const BarInputs& inputs);

// What one side of the bar shows after the server's overrides.
struct SideView {
    int team{};
    int score{};
    int alive{};
    int total{};
    hud::Color color{};
    std::string label;
    std::string icon;
};

struct TeamInputs {
    int score{};
    TeamCounts counts;
};

hud::Color TeamColor(int team);
std::string TeamIcon(int team);

// CT stays on the left and T on the right unless the server picks a team for a side.
SideView ResolveSide(hud::Side side, const std::optional<hud::SideState>& override, const TeamInputs& terrorists,
    const TeamInputs& counterTerrorists);

// "m:ss", or "s.t" under ten seconds when tenths are asked for. Negative times show as zero.
std::string FormatClock(float seconds, bool tenthsUnderTen);

// The A2S_RULES request that asks a server for its rules, with a challenge from the server's last reply.
std::vector<std::uint8_t> RulesRequest(std::int32_t challenge);

// Assembles a server's reply to A2S_RULES: a challenge to repeat the request with, or the rules in one packet
// or split into GoldSrc packets.
class RulesReply {
public:
    enum class Result { Pending, Challenge, Complete, Invalid };

    Result Add(const std::uint8_t* data, std::size_t size);
    std::int32_t Challenge() const {
        return challenge_;
    }
    // A rule's value once the reply is complete.
    std::optional<std::string> Find(std::string_view name) const;

private:
    // GoldSrc numbers split packets with four bits each for the index and the count.
    static constexpr std::size_t kMaxParts = 15;

    Result Parse(const std::uint8_t* data, std::size_t size);

    std::int32_t challenge_{-1};
    std::int32_t splitId_{};
    std::size_t parts_{};
    std::array<std::optional<std::vector<std::uint8_t>>, kMaxParts> received_;
    std::vector<std::pair<std::string, std::string>> rules_;
};

} // namespace cse::matchhud
