#pragma once

#include "mathlib.h"

#include "../common/in_buttons.h"
#include "../common/usercmd.h"

#include <algorithm>
#include <iterator>

namespace cse {

// Movement commands at a fixed 100 Hz, independent of the render frame rate. GoldSrc movement code applies
// several effects once per command (the jump stamina penalty, for example), so the server and prediction only
// behave as tuned when every command covers the 10 ms that a 100 FPS client sends.
inline constexpr int FixedMovementCommandMilliseconds = 10;
inline constexpr double FixedMovementCommandSeconds = FixedMovementCommandMilliseconds / 1000.0;

// Counts the commands that fall due as frame time accumulates. The remainder is kept in double precision and no
// fraction of a millisecond is ever sent, so the command stream cannot drift.
class FixedMovementClock {
public:
    // The engine clamps a frame to 0.25 s (Host_FilterTime); a longer backlog would only replay stale input.
    static constexpr double MaximumFrameSeconds = 0.25;
    static constexpr int MaximumCommandsPerFrame =
        static_cast<int>(MaximumFrameSeconds / FixedMovementCommandSeconds + 0.5);

    int Advance(double frameSeconds) {
        if (frameSeconds > 0.0) {
            accumulatedSeconds_ += frameSeconds;
        }

        int due = 0;
        while (accumulatedSeconds_ >= FixedMovementCommandSeconds && due < MaximumCommandsPerFrame) {
            accumulatedSeconds_ -= FixedMovementCommandSeconds;
            ++due;
        }
        if (due == MaximumCommandsPerFrame) {
            // Drop the backlog of a long stall instead of sending it over the following frames.
            accumulatedSeconds_ = 0.0;
        }
        return due;
    }

    // Time since the most recent due command; used to place commands and extrapolate the view.
    double Remainder() const {
        return accumulatedSeconds_;
    }

    void Reset() {
        accumulatedSeconds_ = 0.0;
    }

private:
    double accumulatedSeconds_ = 0.0;
};

// Merges the input sampled on every rendered frame into the next fixed-rate command, so presses that start and
// end between two commands (a scroll-wheel jump, a quick click) still reach the server.
class FixedMovementInput {
public:
    static constexpr unsigned short AttackButtons = IN_ATTACK | IN_ATTACK2;

    void Sample(const usercmd_t& frame) {
        const unsigned short pressedAttacks =
            static_cast<unsigned short>(frame.buttons & AttackButtons & ~previousFrameButtons_);
        const unsigned char impulse = frame.impulse != 0 ? frame.impulse : latest_.impulse;
        const unsigned char weaponSelect = frame.weaponselect != 0 ? frame.weaponselect : latest_.weaponselect;

        latest_ = frame;
        latest_.impulse = impulse;
        latest_.weaponselect = weaponSelect;
        sampledButtons_ = static_cast<unsigned short>(sampledButtons_ | frame.buttons);
        previousFrameButtons_ = frame.buttons;
        hasSample_ = true;

        // A shot fires where the crosshair was when the button went down, as it would at 100 FPS, not where a
        // flick has carried it by the time the command is emitted.
        if (pressedAttacks != 0 && !hasAttackAngles_) {
            std::copy(std::begin(frame.viewangles), std::end(frame.viewangles), std::begin(attackAngles_));
            hasAttackAngles_ = true;
        }
    }

    // Returns the command for the next fixed step: the latest frame's movement and angles with every button seen
    // since the previous command. A later command due in the same frame repeats only the buttons still held, as a
    // 100 FPS client would send them between two input samples.
    usercmd_t TakeCommand() {
        usercmd_t command = latest_;
        command.msec = static_cast<unsigned char>(FixedMovementCommandMilliseconds);
        command.buttons = hasSample_ ? sampledButtons_ : latest_.buttons;
        if (hasAttackAngles_) {
            std::copy(std::begin(attackAngles_), std::end(attackAngles_), std::begin(command.viewangles));
        }

        latest_.impulse = 0;
        latest_.weaponselect = 0;
        sampledButtons_ = 0;
        hasSample_ = false;
        hasAttackAngles_ = false;
        return command;
    }

    void Reset() {
        *this = FixedMovementInput{};
    }

private:
    usercmd_t latest_{};
    vec3_t attackAngles_ = {};
    unsigned short sampledButtons_ = 0;
    unsigned short previousFrameButtons_ = 0;
    bool hasSample_ = false;
    bool hasAttackAngles_ = false;
};

// Fraction of the way from the previous predicted command to the newest one at which to draw the view. Values
// past 1 extrapolate along the last predicted movement until the next command arrives.
inline float FixedMovementViewFraction(double previousCommandTime, double newestCommandTime, double viewTime) {
    constexpr double maximumFraction = 2.0;
    const double interval = newestCommandTime - previousCommandTime;
    if (interval <= 0.0) {
        return 1.0f;
    }
    // Written without std::clamp: engine headers define a clamp macro. Parenthesized calls survive min/max macros.
    const double fraction = (viewTime - previousCommandTime) / interval;
    return static_cast<float>((std::max)(0.0, (std::min)(fraction, maximumFraction)));
}

} // namespace cse
