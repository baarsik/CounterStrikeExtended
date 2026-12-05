#include "mathlib.h"
#include "const.h"
#include "pm_defs.h"
#include "pm_movevars.h"
#include "pm_shared.h"
#include "movement_timing.h"
#include "player_restrictions.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern playermove_t* pmove;
void PM_WalkMove(void);
int PM_FlyMove(void);
void PM_SpectatorMove(void);
void PM_CatagorizePosition(void);
void PM_Duck(void);
void PM_Jump(void);

static playermove_t movement;
static movevars_t fixtureMovevars;
static const float rampNormal[3] = {0.8f, 0.36f, 0.48f};

static void Require(int condition, const char* message) {
    if (!condition) {
        fprintf(stderr, "%s\n", message);
        exit(EXIT_FAILURE);
    }
}

static const char staminaRatePrefix[] = "srr:";

static const char* PhysicsInfo(const char* info, const char* key) {
    if (strcmp(key, CSE_STAMINA_RESTORE_RATE_KEY) == 0) {
        const size_t prefixLength = sizeof(staminaRatePrefix) - 1;
        return strncmp(info, staminaRatePrefix, prefixLength) == 0 ? info + prefixLength : "";
    }
    // An older CSE server may still send its private movement flag.
    if (strcmp(key, "_cse_pmove") == 0) {
        return info;
    }
    if (strcmp(key, CSE_REGAMEDLL_MOVEMENT_KEY) == 0 && strcmp(info, "ReGameDLL") == 0) {
        return CSE_REGAMEDLL_MOVEMENT_VERSION;
    }
    return "";
}

static pmtrace_t ClearTrace(float* start, float* end, int flags, int ignore) {
    (void)start;
    (void)flags;
    (void)ignore;
    pmtrace_t trace = {0};
    trace.fraction = 1.0f;
    VectorCopy(end, trace.endpos);
    return trace;
}

static pmtrace_t RampTrace(float* start, float* end, int flags, int ignore) {
    // A trace starting at the plane cannot advance while its requested
    // endpoint is still on or within the precision margin of the plane.
    vec3_t displacement;
    VectorSubtract(end, start, displacement);
    if (DotProduct(displacement, rampNormal) > 0.0005f) {
        return ClearTrace(start, end, flags, ignore);
    }
    pmtrace_t trace = {0};
    VectorCopy(start, trace.endpos);
    VectorCopy(rampNormal, trace.plane.normal);
    return trace;
}

static void ResetMovement(unsigned char milliseconds, int oldCseFlag) {
    memset(&movement, 0, sizeof(movement));
    memset(&fixtureMovevars, 0, sizeof(fixtureMovevars));
    movement.movetype = MOVETYPE_WALK;
    movement.friction = 1.0f;
    movement.cmd.msec = milliseconds;
    movement.frametime = milliseconds * 0.001f;
    movement.movevars = &fixtureMovevars;
    movement.PM_Info_ValueForKey = PhysicsInfo;
    movement.PM_PlayerTrace = ClearTrace;
    if (oldCseFlag) {
        strcpy(movement.physinfo, "1");
    }
    pmove = &movement;
}

static float RunStamina(unsigned char milliseconds, int steps, int oldCseFlag) {
    ResetMovement(milliseconds, oldCseFlag);
    movement.velocity[0] = 250.0f;
    movement.fuser2 = 650.0f;
    for (int step = 0; step < steps; ++step) {
        PM_WalkMove();
    }
    return movement.velocity[0];
}

static float RunScaledStamina(unsigned char milliseconds, int steps, const char* staminaRestoreRate) {
    ResetMovement(milliseconds, 0);
    snprintf(movement.physinfo, sizeof(movement.physinfo), "%s%s", staminaRatePrefix, staminaRestoreRate);
    movement.velocity[0] = 250.0f;
    movement.fuser2 = 650.0f;
    for (int step = 0; step < steps; ++step) {
        PM_WalkMove();
    }
    return movement.velocity[0];
}

static float RunRamp(unsigned char milliseconds, int oldCseFlag) {
    ResetMovement(milliseconds, oldCseFlag);
    movement.onground = -1;
    movement.velocity[0] = 250.0f;
    movement.velocity[2] = -500.0f;
    movement.PM_PlayerTrace = RampTrace;
    PM_FlyMove();
    return Length(movement.velocity);
}

static int EmptyContents(float* point, int* contents) {
    (void)point;
    if (contents) {
        *contents = CONTENTS_EMPTY;
    }
    return CONTENTS_EMPTY;
}

static pmtrace_t FloorTrace(float* start, float* end, int flags, int ignore) {
    pmtrace_t trace = ClearTrace(start, end, flags, ignore);
    trace.fraction = 0.5f;
    trace.plane.normal[2] = 1.0f;
    trace.endpos[2] = (start[2] + end[2]) * 0.5f;
    return trace;
}

static void CheckGroundSnapping(int movetype, int server, int negotiated, float expectedZ, int expectedGround) {
    ResetMovement(10, 0);
    movement.movetype = movetype;
    movement.server = server;
    movement.origin[2] = 16.0f;
    movement.PM_PointContents = EmptyContents;
    movement.PM_PlayerTrace = FloorTrace;
    if (negotiated) {
        strcpy(movement.physinfo, "ReGameDLL");
    }
    PM_CatagorizePosition();
    Require(movement.origin[2] == expectedZ && movement.onground == expectedGround,
            "ground categorization should match the selected movement version");
}

static void CheckSpectatorCoasting(int negotiated, float expectedDistance) {
    ResetMovement(10, 0);
    movement.iuser1 = OBS_ROAMING;
    movement.forward[0] = 1.0f;
    movement.cmd.forwardmove = 50.0f;
    movement.velocity[0] = 100.0f;
    fixtureMovevars.spectatormaxspeed = 500.0f;
    if (negotiated) {
        strcpy(movement.physinfo, "ReGameDLL");
    }
    PM_SpectatorMove();
    Require(fabsf(movement.origin[0] - expectedDistance) < 0.00001f,
            "spectator should coast only with ReGameDLL movement 1.0");
}

static const char* NoTexture(int ground, float* start, float* end) {
    (void)ground;
    (void)start;
    (void)end;
    return NULL;
}

static void ResetGroundedPlayer(int restrictions) {
    const float maxVelocity = 2000.0f;

    ResetMovement(10, 0);
    fixtureMovevars.maxvelocity = maxVelocity;
    movement.iuser3 = restrictions;
    movement.PM_PointContents = EmptyContents;
    movement.PM_TraceTexture = NoTexture;
}

static void CheckJumpRestriction(void) {
    ResetGroundedPlayer(0);
    movement.cmd.buttons = IN_JUMP;
    PM_Jump();
    Require(movement.velocity[2] > 0.0f && (movement.oldbuttons & IN_JUMP), "an unrestricted jump should launch");

    ResetGroundedPlayer(PLAYER_PREVENT_JUMP);
    movement.cmd.buttons = IN_JUMP;
    PM_Jump();
    Require(movement.velocity[2] == 0.0f && movement.onground == 0 && !(movement.oldbuttons & IN_JUMP),
            "a restricted jump should be ignored without latching the jump button");
}

static void CheckDuckRestriction(void) {
    const float forwardMove = 100.0f;

    ResetGroundedPlayer(0);
    movement.flags = FL_DUCKING;
    movement.usehull = 1;
    movement.cmd.buttons = IN_DUCK;
    movement.oldbuttons = IN_DUCK;
    movement.cmd.forwardmove = forwardMove;
    PM_Duck();
    Require((movement.flags & FL_DUCKING) && movement.cmd.forwardmove < forwardMove,
            "an unrestricted held duck should stay ducked and slow the player");

    ResetGroundedPlayer(PLAYER_PREVENT_DUCK);
    movement.flags = FL_DUCKING;
    movement.usehull = 1;
    movement.cmd.buttons = IN_DUCK;
    movement.oldbuttons = IN_DUCK;
    movement.cmd.forwardmove = forwardMove;
    PM_Duck();
    Require(!(movement.flags & FL_DUCKING) && movement.usehull == 0 && movement.cmd.forwardmove == forwardMove,
            "a restricted duck should stand the player up without the ducking penalty");
}

static void CheckDoubleDuckRestriction(int restrictions, float expectedZ) {
    const float standingViewHeight = 17.0f;

    ResetGroundedPlayer(restrictions);
    movement.bInDuck = true;
    movement.flDuckTime = 900;
    movement.oldbuttons = IN_DUCK;
    PM_Duck();
    Require(movement.origin[2] == expectedZ && !movement.bInDuck && movement.flDuckTime == 0 &&
            movement.view_ofs[2] == standingViewHeight,
            "releasing an unfinished duck should match the server's double-duck rule");
}

int main(void) {
    const float baseline = RunStamina(10, 1, 0);
    Require(fabsf(baseline - 219.125f) < 0.001f, "expected legacy 100 FPS stamina loss");
    const float stockShortSteps = RunStamina(1, 10, 0);
    Require(stockShortSteps < baseline, "stock stamina must apply its penalty per movement step");
    Require(RunStamina(1, 10, 1) == stockShortSteps, "the old server flag changed stock stamina prediction");

    // A server with mp_stamina_restore_rate 100 slows a landing by the same amount at any frame rate.
    const float scaledTolerance = 0.01f;
    Require(fabsf(RunScaledStamina(10, 1, "100") - baseline) < scaledTolerance,
            "a rate of 100 should match legacy stamina at 100 FPS");
    Require(fabsf(RunScaledStamina(1, 10, "100") - baseline) < scaledTolerance,
            "a rate of 100 should keep 1000 FPS stamina loss equal to 100 FPS over the same time");
    Require(fabsf(RunScaledStamina(4, 5, "100") - RunScaledStamina(5, 4, "100")) < scaledTolerance,
            "scaled stamina loss should depend on elapsed time, not on command count");
    Require(RunScaledStamina(1, 10, "0") == stockShortSteps, "a rate of 0 should keep stock stamina prediction");

    Require(RunRamp(1, 0) == 0.0f, "expected a legacy repeated-plane stall");
    Require(RunRamp(1, 1) == 0.0f, "the old server flag changed stock ramp prediction");

    CheckGroundSnapping(MOVETYPE_NOCLIP, 0, 0, 15.0f, 0);
    CheckGroundSnapping(MOVETYPE_NOCLIP, 0, 1, 16.0f, -1);
    CheckGroundSnapping(MOVETYPE_NONE, 0, 1, 16.0f, -1);
    CheckGroundSnapping(MOVETYPE_WALK, 0, 1, 15.0f, 0);
    CheckGroundSnapping(MOVETYPE_NOCLIP, 1, 1, 15.0f, 0);
    CheckSpectatorCoasting(0, 0.0f);
    CheckSpectatorCoasting(1, 1.0f);

    const float doubleDuckLift = 18.0f;
    CheckJumpRestriction();
    CheckDuckRestriction();
    CheckDoubleDuckRestriction(0, doubleDuckLift);
    CheckDoubleDuckRestriction(PLAYER_PREVENT_DDUCK, 0.0f);
}
