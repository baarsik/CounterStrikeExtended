#include "hud_state.h"

#include <cassert>
#include <limits>
#include <string>
#include <vector>

using namespace cse::hud;
using namespace cse::hud::server;

namespace {

constexpr int kFirst = 1;
constexpr int kSecond = 2;
constexpr int kThird = 3;
// Far enough apart that every Tick in these tests is its own batch.
constexpr double kStep = 1.0;

std::vector<Message> Decoded(const std::vector<Bytes>& batch) {
    std::vector<Message> messages;
    for (const auto& bytes : batch) {
        assert(bytes.size() <= kMaxMessageBytes);
        Message message;
        assert(Decode(bytes.data(), bytes.size(), message));
        messages.push_back(message);
    }
    return messages;
}

// Ticks until the player's queue is empty and returns every message in order.
std::vector<Message> Drain(State& state, int player, double& now, Viewer viewer = Viewer::Spectator) {
    std::vector<Message> all;
    for (;;) {
        now += kStep;
        const auto batch = Decoded(state.Tick(player, now, viewer));
        if (batch.empty()) {
            return all;
        }
        all.insert(all.end(), batch.begin(), batch.end());
    }
}

Element Text(std::uint8_t id, const std::string& text) {
    Element element;
    element.id = id;
    element.type = ElementType::Text;
    element.anchor = Anchor::TopLeft;
    element.x = 10;
    element.y = 20;
    element.color = {255, 255, 255, 255};
    element.text = text;
    return element;
}

Element Timer(std::uint8_t id) {
    Element element;
    element.id = id;
    element.type = ElementType::Timer;
    element.anchor = Anchor::Center;
    element.flags = flag::TimerBar;
    element.width = 200;
    element.height = 8;
    element.color = {255, 255, 255, 255};
    element.color2 = {0, 0, 0, 128};
    return element;
}

void LayersAndIds() {
    State state;
    double now = 0.0;
    assert(state.SetCapable(kFirst, true));
    assert(!state.SetCapable(kFirst, true));
    assert(state.SetCapable(kSecond, true));
    Drain(state, kFirst, now);
    Drain(state, kSecond, now);

    assert(state.SetElement(kAllPlayers, Text(5, "everyone")));
    assert(state.SetElement(kFirst, Text(5, "first only")));
    assert(!state.SetElement(kFirst, Text(64, "bad id")));
    assert(!state.SetElement(kAllPlayers, Text(6, "")));
    assert(state.FindElement(kAllPlayers, 5)->id == 5);
    assert(state.FindElement(kFirst, 5)->id == 5 + kElementsPerLayer);

    auto first = Drain(state, kFirst, now);
    assert(first.size() == 2);
    assert(first[0].op == Op::Element && first[0].element.id == 5 && first[0].element.text == "everyone");
    assert(first[1].op == Op::Element && first[1].element.id == 69 && first[1].element.text == "first only");
    auto second = Drain(state, kSecond, now);
    assert(second.size() == 1 && second[0].element.id == 5);

    // A player who is not capable keeps nothing queued but keeps their layer for a later replay.
    assert(state.SetElement(kThird, Text(1, "later")));
    assert(state.Tick(kThird, now, Viewer::Spectator).empty());
    assert(state.SetCapable(kThird, true));
    auto third = Drain(state, kThird, now);
    assert(third.size() == 3 && third[0].op == Op::Clear);
    assert(third[1].element.id == 5 && third[2].element.id == 1 + kElementsPerLayer);
}

void Coalescing() {
    State state;
    double now = 0.0;
    state.SetCapable(kFirst, true);
    Drain(state, kFirst, now);

    assert(state.SetElement(kAllPlayers, Text(3, "same")));
    assert(Drain(state, kFirst, now).size() == 1);
    assert(state.SetElement(kAllPlayers, Text(3, "same")));
    assert(Drain(state, kFirst, now).empty());

    // Several changes before a tick send only the latest content.
    assert(state.SetElement(kAllPlayers, Text(3, "one")));
    assert(state.SetElement(kAllPlayers, Text(3, "two")));
    auto latest = Drain(state, kFirst, now);
    assert(latest.size() == 1 && latest[0].element.text == "two");

    // Control characters are rejected by validation; the glue cleans text first.
    assert(!state.SetElement(kAllPlayers, Text(4, "line\nbreak")));
    assert(state.SetElement(kAllPlayers, Text(4, CleanText("line\nbreak", kMaxTextBytes))));
    assert(Drain(state, kFirst, now)[0].element.text == "line break");
}

void Removal() {
    State state;
    double now = 0.0;
    state.SetCapable(kFirst, true);
    Drain(state, kFirst, now);

    assert(state.SetElement(kFirst, Text(7, "x")));
    Drain(state, kFirst, now);
    assert(state.RemoveElement(kFirst, 7));
    assert(!state.RemoveElement(kFirst, 7));
    auto removed = Drain(state, kFirst, now);
    assert(removed.size() == 1 && removed[0].op == Op::Remove && removed[0].id == 7 + kElementsPerLayer);

    // Added and removed before any send: the client never had it, so nothing goes out.
    assert(state.SetElement(kAllPlayers, Text(8, "brief")));
    assert(state.RemoveElement(kAllPlayers, 8));
    assert(Drain(state, kFirst, now).empty());

    // Clearing the broadcast layer leaves the player's own layer alone.
    assert(state.SetElement(kAllPlayers, Text(1, "a")));
    assert(state.SetElement(kAllPlayers, Text(2, "b")));
    assert(state.SetElement(kFirst, Text(1, "own")));
    Drain(state, kFirst, now);
    state.ClearLayer(kAllPlayers);
    auto cleared = Drain(state, kFirst, now);
    assert(cleared.size() == 2 && cleared[0].op == Op::Remove && cleared[0].id == 1 && cleared[1].id == 2);
    assert(state.FindElement(kFirst, 1));
}

void RateLimit() {
    State state;
    state.SetCapable(kFirst, true);
    for (std::uint8_t id = 0; id < 10; ++id) {
        assert(state.SetElement(kAllPlayers, Text(id, "e" + std::to_string(id))));
    }
    double now = 10.0;
    // Clear plus the first two elements.
    auto batch = Decoded(state.Tick(kFirst, now, Viewer::Spectator));
    assert(batch.size() == kMaxMessagesPerBatch && batch[0].op == Op::Clear);
    assert(batch[1].element.id == 0 && batch[2].element.id == 1);
    // Inside the interval nothing is sent.
    assert(state.Tick(kFirst, now + kBatchInterval / 2, Viewer::Spectator).empty());
    now += kBatchInterval;
    batch = Decoded(state.Tick(kFirst, now, Viewer::Spectator));
    assert(batch.size() == kMaxMessagesPerBatch && batch[0].element.id == 2);
    // A smaller limit is honored, and a larger one is capped.
    now += kBatchInterval;
    assert(state.Tick(kFirst, now, Viewer::Spectator, 1).size() == 1);
    now += kBatchInterval;
    assert(state.Tick(kFirst, now, Viewer::Spectator, 100).size() == kMaxMessagesPerBatch);
    // Server time restarting does not stall the queue.
    assert(state.Tick(kFirst, 0.0, Viewer::Spectator).size() == 1);
}

void ReplayOrder() {
    State state;
    double now = 0.0;
    assert(state.SetElement(kAllPlayers, Text(9, "broadcast")));
    assert(state.SetElement(kFirst, Text(0, "own")));
    BarState bar;
    bar.mode = BarMode::Show;
    bar.timer = TimerMode::Text;
    bar.timerText = "MATCH POINT";
    assert(state.SetBar(kAllPlayers, bar));
    SideState right;
    right.side = Side::Right;
    right.fields = field::Label;
    right.label = "ZOMBIES";
    assert(state.SetSide(kAllPlayers, right));
    state.Plant(now, 40.0);

    assert(state.SetCapable(kFirst, true));
    auto replay = Drain(state, kFirst, now);
    assert(replay.size() == 6);
    assert(replay[0].op == Op::Clear);
    assert(replay[1].op == Op::Bar && replay[1].bar.timerText == "MATCH POINT");
    assert(replay[2].op == Op::BarSide && replay[2].side.side == Side::Right && replay[2].side.label == "ZOMBIES");
    assert(replay[3].op == Op::Bomb && replay[3].bomb.planted);
    assert(replay[4].op == Op::Element && replay[4].element.id == 9);
    assert(replay[5].op == Op::Element && replay[5].element.id == 64);

    // Disabling drops the queue; enabling again replays from a Clear.
    assert(state.SetElement(kAllPlayers, Text(10, "pending")));
    state.SetCapable(kFirst, false);
    assert(state.Tick(kFirst, now + kStep, Viewer::Spectator).empty());
    assert(state.SetCapable(kFirst, true));
    auto again = Drain(state, kFirst, now);
    assert(again.front().op == Op::Clear && again.size() == 7);

    // A disconnect forgets the player's layer and overrides.
    state.Disconnect(kFirst);
    assert(!state.Capable(kFirst) && !state.FindElement(kFirst, 0));
}

void ScoreBarOverrides() {
    State state;
    double now = 0.0;
    state.SetCapable(kFirst, true);
    state.SetCapable(kSecond, true);
    Drain(state, kFirst, now);
    Drain(state, kSecond, now);

    SideState left;
    left.side = Side::Left;
    left.team = Team::CounterTerrorist;
    left.fields = field::Label | field::Color;
    left.label = "HUMANS";
    left.color = {80, 160, 255, 255};
    assert(state.SetSide(kAllPlayers, left));
    // A later call with only a score keeps the label and color.
    SideState score;
    score.side = Side::Left;
    score.fields = field::Score;
    score.score = 7;
    assert(state.SetSide(kAllPlayers, score));
    auto merged = state.EffectiveSide(kFirst, Side::Left);
    assert(merged.team == Team::CounterTerrorist && merged.label == "HUMANS" && merged.score == 7);
    assert(merged.fields == (field::Label | field::Color | field::Score));

    // A per-player field wins for that player only.
    SideState own;
    own.side = Side::Left;
    own.fields = field::Label;
    own.label = "YOU";
    assert(state.SetSide(kFirst, own));
    assert(state.EffectiveSide(kFirst, Side::Left).label == "YOU");
    assert(state.EffectiveSide(kFirst, Side::Left).score == 7);
    assert(state.EffectiveSide(kSecond, Side::Left).label == "HUMANS");
    auto first = Drain(state, kFirst, now);
    assert(first.size() == 1 && first[0].side.label == "YOU" && first[0].side.score == 7);
    auto second = Drain(state, kSecond, now);
    assert(second.size() == 1 && second[0].side.label == "HUMANS");

    // A player's own bar replaces the broadcast bar for them.
    BarState hidden;
    hidden.mode = BarMode::Hide;
    assert(state.SetBar(kFirst, hidden));
    BarState countdown;
    countdown.timer = TimerMode::Countdown;
    assert(state.SetBar(kAllPlayers, countdown, now + 15.0));
    assert(state.EffectiveBar(kFirst, now).mode == BarMode::Hide);
    assert(state.EffectiveBar(kSecond, now).timerValue == 15 * kCentiseconds);
    // The countdown is encoded as the time left when it is sent.
    auto secondBar = Decoded(state.Tick(kSecond, now + 1.0, Viewer::Spectator));
    assert(secondBar.size() == 1 && secondBar[0].bar.timer == TimerMode::Countdown);
    assert(secondBar[0].bar.timerValue == 14 * kCentiseconds);
    auto firstBar = Drain(state, kFirst, now);
    assert(firstBar.size() == 1 && firstBar[0].bar.mode == BarMode::Hide);

    // Resetting a player drops their overrides and sends the composed broadcast values.
    state.ResetBar(kFirst);
    auto reset = Drain(state, kFirst, now);
    assert(reset.size() == 3 && reset[0].op == Op::Bar && reset[0].bar.timer == TimerMode::Countdown);
    assert(reset[1].side.label == "HUMANS" && reset[2].side.side == Side::Right && reset[2].side.fields == 0);

    // Invalid icons fail.
    SideState icon;
    icon.side = Side::Right;
    icon.fields = field::Icon;
    icon.icon = "../evil.webp";
    assert(!state.SetSide(kAllPlayers, icon));
    icon.icon = "cse/skull";
    assert(state.SetSide(kAllPlayers, icon));
}

void BombDefuserHiddenFromTerrorists() {
    State state;
    double now = 100.0;
    state.SetCapable(kFirst, true);
    state.SetCapable(kSecond, true);
    state.SetCapable(kThird, true);
    Drain(state, kFirst, now);
    Drain(state, kSecond, now);
    Drain(state, kThird, now);

    const double plant = now;
    state.Plant(plant, 35.0);
    state.SetBlowTime(plant + 40.0);
    state.StartDefuse(kFirst, plant + 10.0, 5.0);

    auto ct = state.EncodedBomb(Viewer::CounterTerrorist, plant + 12.0);
    assert(ct.planted && ct.left == 28 * kCentiseconds);
    assert(ct.defuser == kFirst && ct.defuseLeft == 3 * kCentiseconds && ct.defuseLength == 5);
    auto spectator = state.EncodedBomb(Viewer::Spectator, plant + 12.0);
    assert(spectator.defuser == kFirst);
    auto terrorist = state.EncodedBomb(Viewer::Terrorist, plant + 12.0);
    assert(terrorist.planted && terrorist.left == 28 * kCentiseconds);
    assert(terrorist.defuser == 0 && terrorist.defuseLeft == 0 && terrorist.defuseLength == 0);

    double tickTime = plant + 12.0 - kStep;
    auto sentToT = Drain(state, kSecond, tickTime, Viewer::Terrorist);
    assert(sentToT.size() == 1 && sentToT[0].op == Op::Bomb && sentToT[0].bomb.defuser == 0);
    tickTime = plant + 12.0 - kStep;
    auto sentToCt = Drain(state, kThird, tickTime, Viewer::CounterTerrorist);
    assert(sentToCt.size() == 1 && sentToCt[0].bomb.defuser == kFirst && sentToCt[0].bomb.left == 2800);
    // A viewer who joins the Terrorists gets the bomb again, without the defuser.
    auto switched = Drain(state, kThird, tickTime, Viewer::Terrorist);
    assert(switched.size() == 1 && switched[0].op == Op::Bomb && switched[0].bomb.defuser == 0);
    assert(Drain(state, kThird, tickTime, Viewer::Terrorist).empty());

    // Stopping someone else's defuse changes nothing; the defuser's own stop clears it.
    state.StopDefuse(kSecond);
    assert(state.Bomb().defuser == kFirst);
    state.StopDefuse(kFirst);
    assert(state.Bomb().defuser == 0);

    // Unknown length: planted with no time left until the blow time is resolved.
    state.Plant(plant, 0.0);
    assert(state.Bomb().blowTime < 0.0 && state.EncodedBomb(Viewer::Spectator, plant).left == 0);
    state.Advance(plant + 1000.0);
    assert(state.Bomb().planted);
    state.SetBlowTime(plant + 45.0);
    assert(state.EncodedBomb(Viewer::Spectator, plant + 5.0).left == 40 * kCentiseconds);

    // The bomb ends kBombGrace past its blow time, and the end is sent once to players that had it.
    state.Advance(plant + 45.0 + kBombGrace / 2);
    assert(state.Bomb().planted);
    state.Advance(plant + 45.0 + kBombGrace * 2);
    assert(!state.Bomb().planted);
    tickTime = plant + 50.0;
    auto ended = Drain(state, kThird, tickTime, Viewer::CounterTerrorist);
    assert(ended.size() == 1 && ended[0].op == Op::Bomb && !ended[0].bomb.planted);

    // A round start with nothing planted sends nothing; disabling stops sending without ending the client's bomb.
    state.RoundStart();
    assert(Drain(state, kThird, tickTime).empty());
    state.Plant(tickTime, 35.0);
    Drain(state, kThird, tickTime);
    state.SetBombEnabled(false);
    assert(Drain(state, kThird, tickTime).empty());
    state.SetBombEnabled(true);
    auto enabled = Drain(state, kThird, tickTime);
    assert(enabled.size() == 1 && enabled[0].bomb.planted);
    state.BombEnded();
    assert(!state.Bomb().planted);
    // No defuse starts without a planted bomb.
    state.StartDefuse(kFirst, tickTime, 10.0);
    assert(state.Bomb().defuser == 0);
}

void TimerRemaining() {
    State state;
    double now = 50.0;
    state.SetCapable(kFirst, true);
    Drain(state, kFirst, now);

    const double end = now + 12.5;
    assert(state.SetElement(kFirst, Timer(2), end));
    // Setting the same end again does not resend; a new end does.
    assert(state.SetElement(kFirst, Timer(2), end));
    auto first = Decoded(state.Tick(kFirst, now + 2.0, Viewer::Spectator));
    assert(first.size() == 1 && first[0].element.type == ElementType::Timer);
    assert(first[0].element.value == 1050 && first[0].element.width == 200);
    assert(first[0].element.color2 == (Color{0, 0, 0, 128}));
    assert(state.SetElement(kFirst, Timer(2), end));
    assert(state.Tick(kFirst, now + 3.0, Viewer::Spectator).empty());

    // A late replay encodes the time left when it is sent, never below zero.
    state.SetCapable(kFirst, false);
    state.SetCapable(kFirst, true);
    auto replay = Decoded(state.Tick(kFirst, end + 5.0, Viewer::Spectator));
    assert(replay.size() == 2 && replay[0].op == Op::Clear && replay[1].element.value == 0);

    assert(!state.SetElement(kFirst, Timer(3), std::numeric_limits<double>::infinity()));
}

void Validation() {
    State state;
    Element image;
    image.id = 1;
    image.type = ElementType::Image;
    image.width = 32;
    image.height = 32;
    image.text = "gfx/../x.webp";
    assert(!state.SetElement(kAllPlayers, image));
    image.text = "cse/c4";
    assert(state.SetElement(kAllPlayers, image));
    image.text = "gfx/custom/icon.webp";
    assert(state.SetElement(kAllPlayers, image));

    Element avatar;
    avatar.id = 2;
    avatar.type = ElementType::Avatar;
    avatar.width = 48;
    avatar.height = 48;
    avatar.value = 0;
    assert(!state.SetElement(kAllPlayers, avatar));
    avatar.value = static_cast<std::int32_t>(kMaxPlayers);
    assert(state.SetElement(kAllPlayers, avatar));

    Element roster;
    roster.id = 3;
    roster.type = ElementType::Roster;
    roster.width = 40;
    roster.height = 5;
    roster.value = static_cast<std::int32_t>(Team::Auto);
    assert(!state.SetElement(kAllPlayers, roster));
    roster.value = static_cast<std::int32_t>(Team::Terrorist);
    assert(state.SetElement(kAllPlayers, roster));

    auto far = Text(4, "far");
    far.x = kMaxCoordinate + 1;
    assert(!state.SetElement(kAllPlayers, far));
    assert(!state.SetElement(kMaxPlayers + 1, Text(4, "nobody")));
    assert(!state.SetElement(-1, Text(4, "nobody")));
}

} // namespace

int main() {
    LayersAndIds();
    Coalescing();
    Removal();
    RateLimit();
    ReplayOrder();
    ScoreBarOverrides();
    BombDefuserHiddenFromTerrorists();
    TimerRemaining();
    Validation();
    return 0;
}
