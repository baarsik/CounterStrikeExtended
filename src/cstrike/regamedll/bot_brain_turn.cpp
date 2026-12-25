#include "bot_brain_turn.h"

#include <cmath>

namespace cse::botbrain_turn {

namespace {

constexpr float StretchesPerSecond = 32.0f;
// A turn round to what lies behind the bot, and what its target moves on meanwhile.
constexpr float MostDegrees = 200.0f;
// Too little to see, and what a rule needs to settle on its target.
constexpr float FreeDegrees = 5.0f;

long StretchOf(float time) {
    return static_cast<long>(std::floor(time * StretchesPerSecond));
}

} // namespace

void TurnLimit::Reset() {
    m_turned.fill(0.0f);
    m_last = 0;
}

void TurnLimit::Turned(float time, float degrees) {
    const long stretch = StretchOf(time);
    if (stretch < m_last || stretch - m_last >= Stretches) {
        m_turned.fill(0.0f);
    } else {
        for (long passed = m_last + 1; passed <= stretch; passed++) {
            m_turned[static_cast<std::size_t>(passed % Stretches)] = 0.0f;
        }
    }

    m_last = stretch;
    m_turned[static_cast<std::size_t>(stretch % Stretches)] += degrees;
}

bool TurnLimit::Allows(float time, float degrees) const {
    if (std::fabs(degrees) <= FreeDegrees) {
        return true;
    }

    const long now = StretchOf(time);
    float turned = 0.0f;
    if (now >= m_last) {
        for (long stretch = now - Stretches + 1; stretch <= m_last; stretch++) {
            if (stretch >= 0) {
                turned += m_turned[static_cast<std::size_t>(stretch % Stretches)];
            }
        }
    }

    const float thatWay = degrees > 0.0f ? turned : -turned;
    return thatWay <= 0.0f || thatWay + std::fabs(degrees) <= MostDegrees;
}

} // namespace cse::botbrain_turn
