#pragma once

#include "botbrain/botbrain.h"

namespace cse::botbrain::demo {

// When the rounds of a recording start, as the game's own round clock has it:
// when the freeze period ends, or, for spectators, whose recordings carry
// none, when the round timer is set back. TeamMemory goes by the same.
class RoundClock {
public:
    // Every snapshot's round and time, in order.
    void Update(const bb_round_state &round, float time) {
        // A freeze period's own timer runs out before the round's is set.
        constexpr float TimerJump = 30.0f;
        if (m_hasTime && time < m_lastTime) {
            *this = RoundClock();
        }

        const bool freeze = (round.flags & BB_ROUND_FREEZE_PERIOD) != 0;
        if (freeze) {
            m_started = false;
        } else if (m_hasTime && (m_freeze || round.time_remaining > m_lastRemaining + TimerJump)) {
            m_started = true;
            m_start = time;
        }

        m_hasTime = true;
        m_freeze = freeze;
        m_lastTime = time;
        m_lastRemaining = round.time_remaining;
    }

    // Whether a round is under way whose start the recording shows.
    bool Started() const {
        return m_started;
    }

    float Start() const {
        return m_start;
    }

private:
    bool m_hasTime = false;
    bool m_freeze = false;
    bool m_started = false;
    float m_lastTime = 0.0f;
    float m_lastRemaining = 0.0f;
    float m_start = 0.0f;
};

} // namespace cse::botbrain::demo
