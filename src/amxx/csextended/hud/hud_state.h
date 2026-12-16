#ifndef CSE_HUD_SERVER_STATE_H
#define CSE_HUD_SERVER_STATE_H

#include "cse_server_hud.h"

#include <array>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

// Engine-free server HUD state: the plugin's elements and score bar overrides, the tracked bomb, and the queue of
// CseHud messages each capable player still needs.
namespace cse::hud::server {

// Player zero addresses the broadcast layer and the broadcast score bar values.
inline constexpr int kAllPlayers = 0;
// Each player receives at most this many messages per batch and at most one batch per kBatchInterval seconds of
// server time, so a full replay of both layers spreads over about half a second instead of one burst.
inline constexpr std::size_t kMaxMessagesPerBatch = 3;
inline constexpr double kBatchInterval = 0.02;
// A planted bomb whose end was not reported is dropped this long after its blow time, as the client does.
inline constexpr double kBombGrace = 2.0;
// Plugin timers and countdowns are limited to a day so their centiseconds stay far inside the wire's int32.
inline constexpr double kMaxTimerSeconds = 24.0 * 60.0 * 60.0;

// Whose view a message is encoded for: Terrorists never learn who is defusing.
enum class Viewer : std::uint8_t { Spectator, Terrorist, CounterTerrorist };

// The bomb as tracked from game messages, in absolute server time.
struct BombTrack {
    bool planted{};
    // Absolute explosion time, or negative when neither gamedata nor mp_c4timer gave it.
    double blowTime{-1.0};
    int defuser{};
    double defuseEnd{};
    double defuseLength{};
};

class State {
public:
    State();

    // Forgets everything, as on a map change.
    void Reset();
    // Forgets a player who left the server: their layer, overrides, capability and any defuse.
    void Disconnect(int player);

    // Returns true when the player was not capable before; a newly capable player is queued a Clear and a replay
    // of everything that is set for them. Disabling drops the player's pending messages but keeps their layer.
    bool SetCapable(int player, bool capable);
    bool Capable(int player) const;

    // Sets an element on the broadcast layer (player zero) or a player's own layer. element.id is the plugin id,
    // 0-63, on both layers. For a Timer, `end` is the absolute time it reaches zero and element.value is ignored.
    // Fails when the element would not decode on the client. Setting identical content again queues nothing.
    bool SetElement(int player, Element element, double end = 0.0);
    bool RemoveElement(int player, unsigned id);
    // Removes every element of the broadcast layer (player zero) or of the player's own layer.
    void ClearLayer(int player);
    const Element* FindElement(int player, unsigned id) const;

    // Score bar overrides. For a Countdown timer, `end` is the absolute time it reaches zero. A player's bar
    // replaces the broadcast bar for them.
    bool SetBar(int player, BarState bar, double end = 0.0);
    // Merges the fields set in `side` into the stored side; a team other than Auto replaces the stored team. A
    // player's fields win over the broadcast fields for them.
    bool SetSide(int player, const SideState& side);
    // Player zero restores the broadcast bar and sides to the client's own; a player drops their overrides.
    void ResetBar(int player);
    BarState EffectiveBar(int player, double now) const;
    SideState EffectiveSide(int player, Side side) const;

    // Bomb tracking. A length of zero or less leaves the blow time unknown until SetBlowTime.
    void RoundStart();
    void Plant(double now, double length);
    void SetBlowTime(double blowTime);
    void StartDefuse(int player, double now, double length);
    void StopDefuse(int player);
    void BombEnded();
    // Ends a bomb that passed its blow time by kBombGrace without an end message.
    void Advance(double now);
    // With bomb state disabled, players are told no bomb is planted.
    void SetBombEnabled(bool enabled);
    const BombTrack& Bomb() const;
    BombState EncodedBomb(Viewer viewer, double now) const;

    // The player's next batch: at most `limit` (capped at kMaxMessagesPerBatch) messages, none before
    // kBatchInterval has passed since the last batch. Order: Clear, bar, sides, bomb, elements by wire id.
    std::vector<Bytes> Tick(int player, double now, Viewer viewer, std::size_t limit = kMaxMessagesPerBatch);

private:
    struct Placed {
        Element element;
        double end{};
    };

    struct StoredBar {
        BarState bar;
        double end{};
    };

    using Layer = std::array<std::optional<Placed>, kElementsPerLayer>;
    static constexpr std::size_t kSides = static_cast<std::size_t>(Side::Count);

    struct Slot {
        bool capable{};
        bool clear{};
        bool barDirty{};
        std::array<bool, kSides> sideDirty{};
        bool bombDirty{};
        bool bombSent{};
        // Whom the last bomb update was encoded for; a change of team changes who may see the defuser.
        Viewer bombViewer{};
        std::bitset<kMaxElements> dirty;
        std::bitset<kMaxElements> sent;
        double nextBatch{};
        Layer layer;
        std::optional<StoredBar> bar;
        std::array<SideState, kSides> sides{};
    };

    bool ValidPlayer(int player) const;
    Slot* SlotOf(int player);
    const Slot* SlotOf(int player) const;
    Layer& LayerOf(int player);
    const Layer& LayerOf(int player) const;
    void MarkElement(int player, unsigned wireId);
    void MarkBar(int player);
    void MarkSide(int player, std::size_t side);
    void MarkBomb();
    void Resync(int player);
    const Placed* FindWire(const Slot& slot, unsigned wireId) const;

    Layer broadcast_;
    StoredBar bar_;
    std::array<SideState, kSides> sides_{};
    BombTrack bomb_;
    bool bombEnabled_{true};
    std::array<Slot, kMaxPlayers + 1> slots_;
};

} // namespace cse::hud::server

#endif
