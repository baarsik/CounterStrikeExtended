#include "client.h"
#include "client_clock_policy.h"
#include "cmd.h"
#include "common.h"
#include "conprint.h"
#include "cvar.h"
#include "host.h"

#include <cmath>

// Moves cl.time in multiplayer with an even clock (client_clock_policy.h) instead of the steps of CL_Parse_Time and
// CL_AdjustClock. Servers cannot change it, as a server could otherwise bring the steps back.
cvar_t cl_smoothclock = { const_cast<char*>( "cl_smoothclock" ), const_cast<char*>( "1" ),
    FCVAR_ARCHIVE | FCVAR_FILTERSTUFFTEXT, 0, nullptr };

namespace {

cse::clientclock::Clock g_clock;
cse::clientclock::Statistics g_clockStatistics;
// Decided once per frame, so that a frame never mixes both ways of moving the clock.
bool g_smoothClockActive = false;

// Single player follows the server exactly, and demos keep the timing they were always played with.
bool CL_WantsSmoothClock() {
    return cl_smoothclock.value != 0.0f && cl.maxclients > 1 && !cls.demoplayback;
}

void CL_ClockStats_f() {
    constexpr double MillisecondsPerSecond = 1000.0;
    constexpr double PercentPerShare = 100.0;

    if ( g_clockStatistics.Frames() == 0 ) {
        Con_Printf( "cl_clockstats: no frames yet\n" );
        return;
    }

    Con_Printf( "%s clock, %llu frames in %.1f s\n", g_smoothClockActive ? "Smooth" : "Classic",
        static_cast<unsigned long long>( g_clockStatistics.Frames() ), g_clockStatistics.Seconds() );
    Con_Printf( "steps: RMS %.3f ms, largest %.3f ms, %llu over 1 ms, %llu frames backward, %llu resyncs\n",
        g_clockStatistics.StepRms() * MillisecondsPerSecond, g_clockStatistics.LargestStep() * MillisecondsPerSecond,
        static_cast<unsigned long long>( g_clockStatistics.LargeSteps() ),
        static_cast<unsigned long long>( g_clockStatistics.BackwardFrames() ),
        static_cast<unsigned long long>( g_clockStatistics.Resyncs() ) );
    Con_Printf( "ahead of the newest server time: average %.3f ms, deviation %.3f ms\n",
        g_clockStatistics.OffsetMean() * MillisecondsPerSecond,
        g_clockStatistics.OffsetDeviation() * MillisecondsPerSecond );
    if ( g_smoothClockActive ) {
        Con_Printf( "now: median offset %.3f ms, speed %+.2f%%\n", g_clock.Offset() * MillisecondsPerSecond,
            g_clock.Speed() * PercentPerShare );
    }
    g_clockStatistics.Clear();
}

} // namespace

void CL_InitClock() {
    Cvar_RegisterVariable( &cl_smoothclock );
    Cmd_AddCommand( const_cast<char*>( "cl_clockstats" ), CL_ClockStats_f );
}

// A new connection or level: the next packet sets the clock.
void CL_ResetClock() {
    g_clock.Reset();
    g_clockStatistics.Restart();
}

// Moves the clock by one frame, before the frame's packets are read.
void CL_AdvanceClock() {
    const bool active = CL_WantsSmoothClock();
    if ( active != g_smoothClockActive ) {
        g_smoothClockActive = active;
        g_clock.Reset();
        g_clockStatistics.Clear();
        CL_ClearClockDelta();
    }

    cl.oldtime = cl.time;
    cl.time += g_smoothClockActive ? g_clock.Advance( host_frametime ) : host_frametime;
}

bool CL_SmoothClockActive() {
    return g_smoothClockActive;
}

// A packet has just stored its server time in cl.mtime[0].
void CL_SmoothClockPacket() {
    if ( !g_clock.Packet( cl.time, cl.mtime[0] ) ) {
        return;
    }
    cl.time = g_clock.ServerTime();
    if ( cl.oldtime > cl.time ) {
        cl.oldtime = cl.time;
    }
}

// All packets of the frame are read, and nothing is predicted or drawn yet. Effects that these packets started have
// their times from before a resync here.
void CL_FinishClockFrame() {
    if ( g_smoothClockActive && g_clock.Finish() ) {
        cl.time = g_clock.ServerTime();
        if ( cl.oldtime > cl.time ) {
            cl.oldtime = cl.time;
        }
        CL_NoteClockResync();
    }

    // A paused server repeats the same time, and CL_LerpPoint holds the clock there.
    const bool paused = cl.mtime[0] == cl.mtime[1];
    if ( cls.state == ca_active && !paused && std::isfinite( cl.mtime[0] ) ) {
        g_clockStatistics.AddFrame( cl.time, host_frametime, cl.mtime[0] );
    } else {
        g_clockStatistics.Restart();
    }
}

// Something else has set the clock to the server time, so the offsets measured before are wrong now.
void CL_DropClockHistory() {
    g_clock.DropHistory();
}

// Setting the clock while connecting is no resync.
void CL_NoteClockResync() {
    if ( cls.state == ca_active ) {
        g_clockStatistics.AddResync();
    }
}
