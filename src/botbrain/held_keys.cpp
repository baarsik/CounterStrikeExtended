#include "held_keys.h"

#include <cmath>
#include <cstddef>

namespace cse::botbrain {

bool IsPlayersTurn(const Action &done) {
    return std::fabs(done.yawRate) <= MaxLabelRate && std::fabs(done.pitchRate) <= MaxLabelRate;
}

void HeldKeys::Start(const bb_command &command, float time) {
    m_commands.clear();
    m_held = command;
    m_told = ActionButtonsOf(command);
    m_lastTime = time;
}

void HeldKeys::Add(const bb_command &command, float time) {
    if (time <= m_lastTime) {
        return;
    }

    // What changed since the command before changed halfway, for all we know.
    m_commands.push_back({ 0.5f * (m_lastTime + time), command });
    m_lastTime = time;
}

std::uint8_t HeldKeys::EndWindow(float start, float end, bb_command &moves) {
    const float middle = 0.5f * (start + end) + ClockSlackSeconds;
    std::uint8_t changed = static_cast<std::uint8_t>(ActionButtonsOf(m_held) ^ m_told);
    std::size_t passed = 0;
    for (; passed < m_commands.size() && m_commands[passed].changed <= middle; passed++) {
        m_held = m_commands[passed].command;
        changed = static_cast<std::uint8_t>(changed | (ActionButtonsOf(m_held) ^ m_told));
    }

    m_commands.erase(m_commands.begin(), m_commands.begin() + static_cast<std::ptrdiff_t>(passed));
    moves.forward_move = m_held.forward_move;
    moves.side_move = m_held.side_move;
    m_told = static_cast<std::uint8_t>(m_told ^ changed);
    return m_told;
}

} // namespace cse::botbrain
