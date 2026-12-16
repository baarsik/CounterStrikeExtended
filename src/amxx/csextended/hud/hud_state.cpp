#include "hud_state.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace cse::hud::server {
namespace {

constexpr std::size_t kLeftSide = static_cast<std::size_t>(Side::Left);
constexpr std::size_t kRightSide = static_cast<std::size_t>(Side::Right);
constexpr int kMaxDefuseLength = std::numeric_limits<std::uint8_t>::max();

bool Decodes(const Bytes& bytes) {
    Message message;
    return Decode(bytes.data(), bytes.size(), message);
}

// Seconds to wire centiseconds, rounded and clamped to [0, limit].
std::int64_t Centiseconds(double seconds, std::int64_t limit) {
    if (!(seconds > 0.0)) {
        return 0;
    }
    const double scaled = std::round(seconds * kCentiseconds);
    return scaled >= static_cast<double>(limit) ? limit : static_cast<std::int64_t>(scaled);
}

std::int32_t TimerValue(double seconds) {
    return static_cast<std::int32_t>(Centiseconds(seconds, std::numeric_limits<std::int32_t>::max()));
}

std::uint16_t ShortTime(double seconds) {
    return static_cast<std::uint16_t>(Centiseconds(seconds, std::numeric_limits<std::uint16_t>::max()));
}

bool SameElement(const Element& left, const Element& right) {
    return left.id == right.id && left.type == right.type && left.anchor == right.anchor &&
        left.flags == right.flags && left.x == right.x && left.y == right.y && left.width == right.width &&
        left.height == right.height && left.color == right.color && left.color2 == right.color2 &&
        left.value == right.value && left.text == right.text;
}

bool SameBar(const BarState& left, const BarState& right) {
    return left.mode == right.mode && left.timer == right.timer && left.timerText == right.timerText;
}

bool SameSide(const SideState& left, const SideState& right) {
    return left.side == right.side && left.team == right.team && left.fields == right.fields &&
        left.color == right.color && left.score == right.score && left.alive == right.alive &&
        left.total == right.total && left.label == right.label && left.icon == right.icon;
}

bool DefaultBar(const BarState& bar) {
    return bar.mode == BarMode::Auto && bar.timer == TimerMode::Auto && bar.timerText.empty();
}

bool DefaultSide(const SideState& side) {
    return side.team == Team::Auto && side.fields == 0;
}

template <std::size_t Count>
std::array<SideState, Count> DefaultSides() {
    std::array<SideState, Count> sides{};
    for (std::size_t index = 0; index < Count; ++index) {
        sides[index].side = static_cast<Side>(index);
    }
    return sides;
}

// Copies the fields set in `patch` over `target`; Auto keeps the target's team.
void MergeSide(SideState& target, const SideState& patch) {
    if (patch.team != Team::Auto) {
        target.team = patch.team;
    }
    if ((patch.fields & field::Label) != 0) {
        target.label = patch.label;
    }
    if ((patch.fields & field::Color) != 0) {
        target.color = patch.color;
    }
    if ((patch.fields & field::Score) != 0) {
        target.score = patch.score;
    }
    if ((patch.fields & field::Alive) != 0) {
        target.alive = patch.alive;
    }
    if ((patch.fields & field::Total) != 0) {
        target.total = patch.total;
    }
    if ((patch.fields & field::Icon) != 0) {
        target.icon = patch.icon;
    }
    target.fields = static_cast<std::uint8_t>(target.fields | patch.fields);
}

} // namespace

State::State() {
    Reset();
}

void State::Reset() {
    broadcast_ = {};
    bar_ = {};
    sides_ = DefaultSides<kSides>();
    bomb_ = {};
    bombEnabled_ = true;
    for (int player = 1; player <= static_cast<int>(kMaxPlayers); ++player) {
        slots_[player] = {};
        slots_[player].sides = DefaultSides<kSides>();
    }
}

void State::Disconnect(int player) {
    if (Slot* slot = SlotOf(player)) {
        StopDefuse(player);
        *slot = {};
        slot->sides = DefaultSides<kSides>();
    }
}

bool State::SetCapable(int player, bool capable) {
    Slot* slot = SlotOf(player);
    if (!slot) {
        return false;
    }
    if (capable) {
        if (slot->capable) {
            return false;
        }
        slot->capable = true;
        Resync(player);
        return true;
    }
    slot->capable = false;
    slot->clear = false;
    slot->barDirty = false;
    slot->sideDirty = {};
    slot->bombDirty = false;
    slot->bombSent = false;
    slot->dirty.reset();
    slot->sent.reset();
    return false;
}

bool State::Capable(int player) const {
    const Slot* slot = SlotOf(player);
    return slot && slot->capable;
}

bool State::SetElement(int player, Element element, double end) {
    if (!ValidPlayer(player) || element.id >= kElementsPerLayer) {
        return false;
    }
    const unsigned id = element.id;
    const unsigned wireId = player == kAllPlayers ? id : id + kElementsPerLayer;
    element.id = static_cast<std::uint8_t>(wireId);
    if (element.type == ElementType::Timer) {
        if (!std::isfinite(end)) {
            return false;
        }
        element.value = 0;
    } else {
        end = 0.0;
    }
    if (!Decodes(EncodeElement(element))) {
        return false;
    }
    auto& stored = LayerOf(player)[id];
    if (stored && stored->end == end && SameElement(stored->element, element)) {
        return true;
    }
    stored = Placed{std::move(element), end};
    MarkElement(player, wireId);
    return true;
}

bool State::RemoveElement(int player, unsigned id) {
    if (!ValidPlayer(player) || id >= kElementsPerLayer) {
        return false;
    }
    auto& stored = LayerOf(player)[id];
    if (!stored) {
        return false;
    }
    stored.reset();
    MarkElement(player, player == kAllPlayers ? id : id + kElementsPerLayer);
    return true;
}

void State::ClearLayer(int player) {
    if (!ValidPlayer(player)) {
        return;
    }
    for (unsigned id = 0; id < kElementsPerLayer; ++id) {
        RemoveElement(player, id);
    }
}

const Element* State::FindElement(int player, unsigned id) const {
    if (!ValidPlayer(player) || id >= kElementsPerLayer) {
        return nullptr;
    }
    const auto& stored = LayerOf(player)[id];
    return stored ? &stored->element : nullptr;
}

bool State::SetBar(int player, BarState bar, double end) {
    if (!ValidPlayer(player) || bar.mode >= BarMode::Count || bar.timer >= TimerMode::Count) {
        return false;
    }
    if (bar.timer == TimerMode::Countdown) {
        if (!std::isfinite(end)) {
            return false;
        }
    } else {
        end = 0.0;
    }
    bar.timerValue = 0;
    if (!Decodes(EncodeBar(bar))) {
        return false;
    }
    const StoredBar next{std::move(bar), end};
    if (player == kAllPlayers) {
        if (bar_.end == next.end && SameBar(bar_.bar, next.bar)) {
            return true;
        }
        bar_ = next;
    } else {
        auto& own = SlotOf(player)->bar;
        if (own && own->end == next.end && SameBar(own->bar, next.bar)) {
            return true;
        }
        own = next;
    }
    MarkBar(player);
    return true;
}

bool State::SetSide(int player, const SideState& side) {
    if (!ValidPlayer(player) || side.side >= Side::Count || !Decodes(EncodeSide(side))) {
        return false;
    }
    const auto index = static_cast<std::size_t>(side.side);
    SideState& stored = player == kAllPlayers ? sides_[index] : SlotOf(player)->sides[index];
    SideState merged = stored;
    MergeSide(merged, side);
    if (SameSide(merged, stored)) {
        return true;
    }
    stored = std::move(merged);
    MarkSide(player, index);
    return true;
}

void State::ResetBar(int player) {
    if (!ValidPlayer(player)) {
        return;
    }
    if (player == kAllPlayers) {
        bar_ = {};
        sides_ = DefaultSides<kSides>();
    } else {
        Slot* slot = SlotOf(player);
        slot->bar.reset();
        slot->sides = DefaultSides<kSides>();
    }
    MarkBar(player);
    MarkSide(player, kLeftSide);
    MarkSide(player, kRightSide);
}

BarState State::EffectiveBar(int player, double now) const {
    const Slot* slot = SlotOf(player);
    const StoredBar& stored = slot && slot->bar ? *slot->bar : bar_;
    BarState bar = stored.bar;
    bar.timerValue = bar.timer == TimerMode::Countdown ? TimerValue(stored.end - now) : 0;
    return bar;
}

SideState State::EffectiveSide(int player, Side side) const {
    const auto index = static_cast<std::size_t>(side);
    if (index >= kSides) {
        return {};
    }
    SideState effective = sides_[index];
    if (const Slot* slot = SlotOf(player)) {
        MergeSide(effective, slot->sides[index]);
    }
    return effective;
}

void State::RoundStart() {
    BombEnded();
}

void State::Plant(double now, double length) {
    bomb_ = {};
    bomb_.planted = true;
    bomb_.blowTime = length > 0.0 && std::isfinite(length) ? now + length : -1.0;
    MarkBomb();
}

void State::SetBlowTime(double blowTime) {
    if (!bomb_.planted || !std::isfinite(blowTime) || blowTime == bomb_.blowTime) {
        return;
    }
    bomb_.blowTime = blowTime;
    MarkBomb();
}

void State::StartDefuse(int player, double now, double length) {
    if (!bomb_.planted || !SlotOf(player) || !(length > 0.0) || !std::isfinite(length)) {
        return;
    }
    bomb_.defuser = player;
    bomb_.defuseEnd = now + length;
    bomb_.defuseLength = length;
    MarkBomb();
}

void State::StopDefuse(int player) {
    if (!bomb_.planted || player == 0 || bomb_.defuser != player) {
        return;
    }
    bomb_.defuser = 0;
    bomb_.defuseEnd = 0.0;
    bomb_.defuseLength = 0.0;
    MarkBomb();
}

void State::BombEnded() {
    if (!bomb_.planted) {
        return;
    }
    bomb_ = {};
    MarkBomb();
}

void State::Advance(double now) {
    if (bomb_.planted && bomb_.blowTime >= 0.0 && now > bomb_.blowTime + kBombGrace) {
        BombEnded();
    }
}

void State::SetBombEnabled(bool enabled) {
    if (bombEnabled_ == enabled) {
        return;
    }
    bombEnabled_ = enabled;
    MarkBomb();
}

const BombTrack& State::Bomb() const {
    return bomb_;
}

BombState State::EncodedBomb(Viewer viewer, double now) const {
    BombState bomb;
    if (!bombEnabled_ || !bomb_.planted) {
        return bomb;
    }
    bomb.planted = true;
    bomb.left = bomb_.blowTime >= 0.0 ? ShortTime(bomb_.blowTime - now) : 0;
    if (bomb_.defuser != 0 && viewer != Viewer::Terrorist) {
        bomb.defuser = static_cast<std::uint8_t>(bomb_.defuser);
        bomb.defuseLeft = ShortTime(bomb_.defuseEnd - now);
        const auto length = std::lround(bomb_.defuseLength);
        bomb.defuseLength = static_cast<std::uint8_t>(std::clamp<long>(length, 0, kMaxDefuseLength));
    }
    return bomb;
}

std::vector<Bytes> State::Tick(int player, double now, Viewer viewer, std::size_t limit) {
    std::vector<Bytes> batch;
    Slot* slot = SlotOf(player);
    if (!slot || !slot->capable) {
        return batch;
    }
    // A next batch further away than one interval means server time restarted; send now.
    if (now < slot->nextBatch && slot->nextBatch - now <= kBatchInterval) {
        return batch;
    }
    limit = std::min(limit, kMaxMessagesPerBatch);
    const auto room = [&]() {
        return batch.size() < limit;
    };

    if (slot->clear && room()) {
        batch.push_back(EncodeClear());
        slot->clear = false;
    }
    if (slot->clear) {
        return batch;
    }
    if (slot->barDirty && room()) {
        batch.push_back(EncodeBar(EffectiveBar(player, now)));
        slot->barDirty = false;
    }
    for (std::size_t side = 0; side < kSides; ++side) {
        if (slot->sideDirty[side] && room()) {
            batch.push_back(EncodeSide(EffectiveSide(player, static_cast<Side>(side))));
            slot->sideDirty[side] = false;
        }
    }
    if (slot->bombSent && slot->bombViewer != viewer) {
        slot->bombDirty = true;
    }
    if (slot->bombDirty && room()) {
        // While disabled nothing is sent, not even an end: a "not planted" would also stop the client's own estimate.
        if (bombEnabled_) {
            const auto bomb = EncodedBomb(viewer, now);
            if (bomb.planted || slot->bombSent) {
                batch.push_back(EncodeBomb(bomb));
            }
            slot->bombSent = bomb.planted;
            slot->bombViewer = viewer;
        }
        slot->bombDirty = false;
    }
    for (unsigned wireId = 0; wireId < kMaxElements && room(); ++wireId) {
        if (!slot->dirty.test(wireId)) {
            continue;
        }
        slot->dirty.reset(wireId);
        if (const Placed* placed = FindWire(*slot, wireId)) {
            Element element = placed->element;
            if (element.type == ElementType::Timer) {
                element.value = TimerValue(placed->end - now);
            }
            batch.push_back(EncodeElement(element));
            slot->sent.set(wireId);
        } else if (slot->sent.test(wireId)) {
            batch.push_back(EncodeRemove(static_cast<std::uint8_t>(wireId)));
            slot->sent.reset(wireId);
        }
    }
    if (!batch.empty()) {
        slot->nextBatch = now + kBatchInterval;
    }
    return batch;
}

bool State::ValidPlayer(int player) const {
    return player >= kAllPlayers && player <= static_cast<int>(kMaxPlayers);
}

State::Slot* State::SlotOf(int player) {
    return player >= 1 && player <= static_cast<int>(kMaxPlayers) ? &slots_[player] : nullptr;
}

const State::Slot* State::SlotOf(int player) const {
    return player >= 1 && player <= static_cast<int>(kMaxPlayers) ? &slots_[player] : nullptr;
}

State::Layer& State::LayerOf(int player) {
    return player == kAllPlayers ? broadcast_ : slots_[player].layer;
}

const State::Layer& State::LayerOf(int player) const {
    return player == kAllPlayers ? broadcast_ : slots_[player].layer;
}

void State::MarkElement(int player, unsigned wireId) {
    if (player != kAllPlayers) {
        Slot* slot = SlotOf(player);
        if (slot && slot->capable) {
            slot->dirty.set(wireId);
        }
        return;
    }
    for (int index = 1; index <= static_cast<int>(kMaxPlayers); ++index) {
        if (slots_[index].capable) {
            slots_[index].dirty.set(wireId);
        }
    }
}

void State::MarkBar(int player) {
    if (player != kAllPlayers) {
        Slot* slot = SlotOf(player);
        if (slot && slot->capable) {
            slot->barDirty = true;
        }
        return;
    }
    for (int index = 1; index <= static_cast<int>(kMaxPlayers); ++index) {
        Slot& slot = slots_[index];
        // A player's own bar hides broadcast changes from them.
        if (slot.capable && !slot.bar) {
            slot.barDirty = true;
        }
    }
}

void State::MarkSide(int player, std::size_t side) {
    if (player != kAllPlayers) {
        Slot* slot = SlotOf(player);
        if (slot && slot->capable) {
            slot->sideDirty[side] = true;
        }
        return;
    }
    for (int index = 1; index <= static_cast<int>(kMaxPlayers); ++index) {
        if (slots_[index].capable) {
            slots_[index].sideDirty[side] = true;
        }
    }
}

void State::MarkBomb() {
    for (int index = 1; index <= static_cast<int>(kMaxPlayers); ++index) {
        if (slots_[index].capable) {
            slots_[index].bombDirty = true;
        }
    }
}

void State::Resync(int player) {
    Slot& slot = slots_[player];
    slot.clear = true;
    slot.sent.reset();
    slot.dirty.reset();
    slot.bombSent = false;
    for (unsigned id = 0; id < kElementsPerLayer; ++id) {
        if (broadcast_[id]) {
            slot.dirty.set(id);
        }
        if (slot.layer[id]) {
            slot.dirty.set(id + kElementsPerLayer);
        }
    }
    const StoredBar& bar = slot.bar ? *slot.bar : bar_;
    slot.barDirty = !DefaultBar(bar.bar);
    for (std::size_t side = 0; side < kSides; ++side) {
        slot.sideDirty[side] = !DefaultSide(EffectiveSide(player, static_cast<Side>(side)));
    }
    slot.bombDirty = bombEnabled_ && bomb_.planted;
}

const State::Placed* State::FindWire(const Slot& slot, unsigned wireId) const {
    if (wireId < kElementsPerLayer) {
        return broadcast_[wireId] ? &*broadcast_[wireId] : nullptr;
    }
    const auto& stored = slot.layer[wireId - kElementsPerLayer];
    return stored ? &*stored : nullptr;
}

} // namespace cse::hud::server
