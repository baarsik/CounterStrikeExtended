#pragma once

#include <cstdint>
#include <vector>

#include "botbrain/botbrain.h"
#include "features.h"

namespace cse::botbrain {

// Times of commands are 32-bit seconds: after an hour they are a quarter of a millisecond apart.
constexpr float ClockSlackSeconds = 0.0005f;
// View rates beyond this are server-set view changes, not a player turning.
constexpr float MaxLabelRate = 5000.0f;

// Whether a player can have turned the view like this. Nobody learns from another turn, and no later decision
// is told of it.
bool IsPlayersTurn(const Action &done);

// Tells each decision the keys to hold. A key goes down or up somewhere between
// two decisions; the change belongs to the nearer of them. Told by the decision
// before, as it was once, shots came .0225 s before the turn that aimed them.
class HeldKeys {
public:
    // The command an episode begins with.
    void Start(const bb_command &command, float time);
    // Every later command, in order; one passed again is left out.
    void Add(const bb_command &command, float time);
    // Ends the window from start to end. Changes after its middle wait for the
    // next one. A window that is a single command long shows a change at its
    // very middle, and that goes to its start: told at the end, the decision to
    // fire could follow the shot. moves takes the movement keys held at the
    // middle; returns the buttons. A press or a pause that is over before the
    // middle still counts, for a jump or a second shot may be one command long.
    std::uint8_t EndWindow(float start, float end, bb_command &moves);

private:
    struct Command {
        float changed = 0.0f;   // when it began to differ from the one before
        bb_command command {};
    };

    std::vector<Command> m_commands;
    bb_command m_held {};       // the last command before those waiting
    std::uint8_t m_told = 0;    // buttons of the last decision
    float m_lastTime = 0.0f;
};

} // namespace cse::botbrain
