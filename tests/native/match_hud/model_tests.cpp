#include "match_hud_model.h"

#include <cassert>
#include <cmath>
#include <initializer_list>
#include <string>
#include <vector>

using namespace cse::matchhud;
namespace hud = cse::hud;

namespace {

bool Near(std::optional<float> value, float expected) {
    return value && std::fabs(*value - expected) < 0.001f;
}

void BombSources() {
    BombClock clock;
    assert(!clock.Planted(0.0f) && !clock.Left(0.0f));

    // Without any source the bomb is planted but has no number.
    clock.Plant(10.0f);
    assert(clock.Planted(100.0f) && !clock.Left(11.0f) && clock.Length() == 0.0f);

    // The server's rules arrive later and count from the plant.
    clock.SetRuleLength(35.0f);
    assert(Near(clock.Left(20.0f), 25.0f) && clock.Length() == 35.0f);

    // A RoundTime with the plant (mp_show_bomb_timer) beats the rules.
    clock.RoundTime(10.0f, 32.0f);
    assert(Near(clock.Left(12.0f), 30.0f) && Near(std::optional<float>(clock.Length()), 32.0f));

    // The module's exact time beats both, and a later rules value does not undo it.
    hud::BombState exact;
    exact.planted = true;
    exact.left = 2000;
    clock.Server(exact, 15.0f);
    assert(Near(clock.Left(15.0f), 20.0f));
    clock.SetRuleLength(45.0f);
    clock.RoundTime(16.0f, 99.0f);
    assert(Near(clock.Left(15.0f), 20.0f));

    // The bomb stays planted until the grace period after zero.
    assert(clock.Planted(35.0f + kBombGraceSeconds));
    assert(!clock.Planted(35.1f + kBombGraceSeconds));

    // Reset keeps the server's rules for the next round.
    clock.Reset();
    assert(!clock.Planted(0.0f));
    clock.Plant(50.0f);
    assert(Near(clock.Left(50.0f), 45.0f));

    hud::BombState over;
    clock.Server(over, 60.0f);
    assert(!clock.Planted(60.0f));
}

void RoundTimeAfterPlant() {
    // Without mp_show_bomb_timer a respawn's RoundTime carries the round's time, not the fuse.
    BombClock clock;
    clock.SetRuleLength(35.0f);
    clock.Plant(10.0f);
    clock.RoundTime(20.0f, 80.0f);
    assert(Near(clock.Left(20.0f), 25.0f));

    // With it, the fuse arrives with the plant and later syncs keep counting it.
    BombClock shown;
    shown.SetRuleLength(35.0f);
    shown.Plant(10.0f);
    shown.RoundTime(10.0f, 40.0f);
    assert(Near(shown.Left(20.0f), 30.0f));
    shown.RoundTime(20.0f, 29.0f);
    assert(Near(shown.Left(20.0f), 29.0f));
}

void DropServer() {
    BombClock clock;
    clock.SetRuleLength(35.0f);
    clock.Plant(10.0f);
    hud::BombState bomb;
    bomb.planted = true;
    bomb.left = 2000;
    bomb.defuser = 4;
    bomb.defuseLeft = 300;
    bomb.defuseLength = 5;
    clock.Server(bomb, 15.0f);
    assert(Near(clock.Left(15.0f), 20.0f) && clock.Defuser(15.0f) == 4);

    // Without the module, the bar falls back to the rules and forgets the module's defuser.
    clock.DropServer();
    assert(clock.Planted(15.0f) && Near(clock.Left(15.0f), 30.0f) && !clock.Defuser(15.0f));

    // The local player's own defuse is the client's and stays.
    clock.LocalDefuse(2, 16.0f, 10.0f);
    clock.DropServer();
    assert(clock.Defuser(17.0f) == 2);
}

void LateJoin() {
    // Joining mid-plant: the rules alone cannot say how much fuse is left.
    BombClock clock;
    clock.SetRuleLength(45.0f);
    clock.Plant(100.0f, false);
    assert(clock.Planted(100.0f) && !clock.Left(100.0f));
    clock.SetRuleLength(45.0f);
    assert(!clock.Left(101.0f));

    // A source that knows the time left still counts, and the line drains over the rules' full fuse.
    clock.RoundTime(102.0f, 15.0f);
    assert(Near(clock.Left(102.0f), 15.0f) && clock.Length() == 45.0f);

    // The next round's plant is seen live again.
    clock.Reset();
    clock.Plant(200.0f);
    assert(Near(clock.Left(200.0f), 45.0f));
}

void Defuse() {
    BombClock clock;
    clock.LocalDefuse(3, 1.0f, 10.0f);
    assert(!clock.Defuser(1.0f));
    clock.Plant(0.0f);
    clock.LocalDefuse(3, 1.0f, 10.0f);
    assert(clock.Defuser(5.0f) == 3 && Near(clock.DefuseLeft(5.0f), 6.0f) && clock.DefuseLength() == 10.0f);
    clock.LocalDefuse(4, 2.0f, 0.0f);
    assert(clock.Defuser(5.0f) == 3);
    clock.LocalDefuse(3, 2.0f, 0.0f);
    assert(!clock.Defuser(5.0f) && !clock.DefuseLeft(5.0f));

    hud::BombState bomb;
    bomb.planted = true;
    bomb.defuser = 9;
    bomb.defuseLeft = 450;
    bomb.defuseLength = 5;
    clock.Server(bomb, 20.0f);
    assert(clock.Defuser(20.0f) == 9 && Near(clock.DefuseLeft(21.0f), 3.5f) && clock.DefuseLength() == 5.0f);
    assert(!clock.Defuser(25.1f));
}

void Visibility() {
    BarInputs inputs;
    inputs.enabled = true;
    assert(!ShowBar(inputs));
    inputs.counterTerrorists.total = 3;
    assert(!ShowBar(inputs));
    inputs.terrorists.total = 1;
    assert(ShowBar(inputs));
    inputs.terrorists.total = 0;
    inputs.counterTerroristScore = 2;
    assert(ShowBar(inputs));
    inputs.serverMode = hud::BarMode::Hide;
    assert(!ShowBar(inputs));
    inputs.counterTerroristScore = 0;
    inputs.serverMode = hud::BarMode::Show;
    assert(ShowBar(inputs));
    inputs.enabled = false;
    assert(!ShowBar(inputs));
    inputs.enabled = true;
    inputs.intermission = true;
    assert(!ShowBar(inputs));
}

void Sides() {
    TeamInputs terrorists{4, {2, 5}};
    TeamInputs counterTerrorists{7, {5, 5}};
    auto left = ResolveSide(hud::Side::Left, std::nullopt, terrorists, counterTerrorists);
    assert(left.team == kCounterTerrorist && left.score == 7 && left.alive == 5 && left.icon == "cse/ct");
    auto right = ResolveSide(hud::Side::Right, std::nullopt, terrorists, counterTerrorists);
    assert(right.team == kTerrorist && right.score == 4 && right.alive == 2 && right.icon == "cse/t");

    hud::SideState zombies;
    zombies.side = hud::Side::Left;
    zombies.team = hud::Team::Terrorist;
    zombies.fields = hud::field::Label | hud::field::Icon | hud::field::Alive;
    zombies.label = "ZOMBIES";
    zombies.icon = "cse/skull";
    zombies.alive = 9;
    left = ResolveSide(hud::Side::Left, zombies, terrorists, counterTerrorists);
    assert(left.team == kTerrorist && left.label == "ZOMBIES" && left.icon == "cse/skull");
    // An alive override never exceeds the team's size.
    assert(left.score == 4 && left.alive == 5 && left.total == 5);
    zombies.fields |= hud::field::Total | hud::field::Score | hud::field::Color;
    zombies.total = 12;
    zombies.score = -1;
    zombies.color = {10, 200, 10, 255};
    left = ResolveSide(hud::Side::Left, zombies, terrorists, counterTerrorists);
    // Scores never show below zero.
    assert(left.alive == 9 && left.total == 12 && left.score == 0 && left.color == zombies.color);
}

void Clock() {
    assert(FormatClock(125.9f, false) == "2:05");
    assert(FormatClock(0.0f, false) == "0:00");
    assert(FormatClock(-3.0f, true) == "0.0");
    assert(FormatClock(9.97f, true) == "9.9");
    assert(FormatClock(10.0f, true) == "0:10");
    assert(FormatClock(35.0f, true) == "0:35");
}

std::vector<std::uint8_t> Bytes(std::initializer_list<int> values) {
    std::vector<std::uint8_t> bytes;
    for (const int value : values) {
        bytes.push_back(static_cast<std::uint8_t>(value));
    }
    return bytes;
}

void Append(std::vector<std::uint8_t>& bytes, const std::string& text) {
    bytes.insert(bytes.end(), text.begin(), text.end());
    bytes.push_back(0);
}

void Rules() {
    assert((RulesRequest(-1) == Bytes({0xff, 0xff, 0xff, 0xff, 'V', 0xff, 0xff, 0xff, 0xff})));
    assert((RulesRequest(0x12345678) == Bytes({0xff, 0xff, 0xff, 0xff, 'V', 0x78, 0x56, 0x34, 0x12})));

    RulesReply challenge;
    const auto challengeReply = Bytes({0xff, 0xff, 0xff, 0xff, 'A', 0x78, 0x56, 0x34, 0x12});
    assert(challenge.Add(challengeReply.data(), challengeReply.size()) == RulesReply::Result::Challenge);
    assert(challenge.Challenge() == 0x12345678);

    // One packet; the count disagrees with the rules that follow, as GoldSrc servers send it.
    auto single = Bytes({0xff, 0xff, 0xff, 0xff, 'E', 9, 0});
    Append(single, "mp_friendlyfire");
    Append(single, "0");
    Append(single, "mp_c4timer");
    Append(single, "35");
    RulesReply one;
    assert(one.Add(single.data(), single.size()) == RulesReply::Result::Complete);
    assert(one.Find("mp_c4timer") == std::optional<std::string>("35"));
    assert(!one.Find("mp_roundtime"));

    // The same reply split into GoldSrc packets that arrive out of order.
    const std::size_t cut = 20;
    auto first = Bytes({0xfe, 0xff, 0xff, 0xff, 5, 0, 0, 0, 0x02});
    first.insert(first.end(), single.begin(), single.begin() + cut);
    auto second = Bytes({0xfe, 0xff, 0xff, 0xff, 5, 0, 0, 0, 0x12});
    second.insert(second.end(), single.begin() + cut, single.end());
    RulesReply split;
    assert(split.Add(second.data(), second.size()) == RulesReply::Result::Pending);
    assert(split.Add(first.data(), first.size()) == RulesReply::Result::Complete);
    assert(split.Find("mp_c4timer") == std::optional<std::string>("35"));
    // A later reply that reuses the id does not complete from the earlier reply's parts.
    assert(split.Add(first.data(), first.size()) == RulesReply::Result::Pending);
    assert(split.Add(second.data(), second.size()) == RulesReply::Result::Complete);

    // Malformed packets.
    RulesReply bad;
    const auto shortPacket = Bytes({0xff, 0xff});
    assert(bad.Add(shortPacket.data(), shortPacket.size()) == RulesReply::Result::Invalid);
    const auto badIndex = Bytes({0xfe, 0xff, 0xff, 0xff, 5, 0, 0, 0, 0x22, 1});
    assert(bad.Add(badIndex.data(), badIndex.size()) == RulesReply::Result::Invalid);
    const auto info = Bytes({0xff, 0xff, 0xff, 0xff, 'I', 0});
    assert(bad.Add(info.data(), info.size()) == RulesReply::Result::Invalid);
}

} // namespace

int main() {
    BombSources();
    RoundTimeAfterPlant();
    DropServer();
    LateJoin();
    Defuse();
    Visibility();
    Sides();
    Clock();
    Rules();
    return 0;
}
