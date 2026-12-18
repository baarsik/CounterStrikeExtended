#include "client.h"
#include "common.h"
#include "cvar.h"
#include "mathlib.h"
#include "entity_interpolation_policy.h"

#include <cstddef>

cvar_t ex_interp = { "ex_interp", "0.01", FCVAR_ARCHIVE | FCVAR_FILTERSTUFFTEXT };
// Smoothed interpolation of other players (entity_interpolation_policy.h). It keeps the ex_interp delay, so the
// lerp_msec sent to the server's lag compensation is unchanged.
cvar_t cl_smoothinterp = { const_cast<char*>( "cl_smoothinterp" ), const_cast<char*>( "1" ),
    FCVAR_ARCHIVE | FCVAR_FILTERSTUFFTEXT, 0, nullptr };

namespace {

cse::interpolation::Correction g_playerCorrections[MAX_CLIENTS];

// The correction slot of a player entity (cl_entities[1..MAX_CLIENTS]), or null for any other entity.
cse::interpolation::Correction* CL_PlayerCorrection( cl_entity_t* ent ) {
    if ( !cl_entities || ent <= cl_entities || ent > cl_entities + MAX_CLIENTS ) {
        return nullptr;
    }
    return &g_playerCorrections[ent - cl_entities - 1];
}

} // namespace

void CL_InitExtrap( void ) {
    Cvar_RegisterVariable( &ex_interp );
    Cvar_RegisterVariable( &cl_smoothinterp );
}

void CL_ResetInterpolationSmoothing() {
    for ( cse::interpolation::Correction& correction : g_playerCorrections ) {
        correction = cse::interpolation::Correction{};
    }
}

void CL_UpdatePositions( cl_entity_t* ent )
{
	position_history_t* ph;

	ent->current_position = ( ent->current_position + 1 ) & HISTORY_MASK;

	ph = &ent->ph[ent->current_position];
	VectorCopy( ent->curstate.angles, ph->angles );
	VectorCopy( ent->curstate.origin, ph->origin );
	ph->animtime = ent->curstate.animtime;
}

void CL_ResetPositions( cl_entity_t* ent ) {
    if ( !ent ) {
        return;
    }

    cse::interpolation::Correction* correction = CL_PlayerCorrection( ent );
    if ( correction ) {
        *correction = cse::interpolation::Correction{};
    }

    const position_history_t store = ent->ph[ent->current_position];

    ent->current_position = 1;
    Q_memset( ent->ph, 0, sizeof( ent->ph ) );
    ent->ph[1] = store;
    ent->ph[0] = store;
}

qboolean CL_FindInterpolationUpdates(
    cl_entity_t* ent, float targettime, position_history_t** ph0, position_history_t** ph1, int* ph0Index) {
    const int current = ent->current_position;
    int newer = current & HISTORY_MASK;
    int older = (current - 1) & HISTORY_MASK;
    int oldest = newer;
    qboolean extrapolate = TRUE;

    if (ent->ph[newer].animtime >= targettime) {
        for (int offset = 1; offset < HISTORY_MAX; ++offset) {
            const int index = (current - offset) & HISTORY_MASK;
            const float animTime = ent->ph[index].animtime;
            if (animTime == 0.0f) {
                break;
            }

            oldest = index;
            if (!(animTime >= targettime)) {
                newer = (current - offset + 1) & HISTORY_MASK;
                older = index;
                extrapolate = FALSE;
                break;
            }
        }
    }

    // Use one pose when the target predates the history or only one sample is available.
    const float oldestTime = ent->ph[oldest].animtime;
    if (extrapolate && oldestTime != 0.0f && (targettime <= oldestTime || ent->ph[older].animtime == 0.0f)) {
        newer = oldest;
        older = oldest;
        extrapolate = FALSE;
    }

    if (ph0) {
        *ph0 = &ent->ph[newer];
    }
    if (ph1) {
        *ph1 = &ent->ph[older];
    }
    if (ph0Index) {
        *ph0Index = newer;
    }

    return extrapolate;
}

void CL_PureOrigin( cl_entity_t* ent, float targettime, vec_t* outorigin, vec_t* outangles )
{
	position_history_t* ph0;
	position_history_t* ph1;
	vec3_t delta, origin, angles;
	float frac;

	CL_FindInterpolationUpdates( ent, targettime, &ph0, &ph1, NULL );
	if ( !ph0 || !ph1 )
		return;

	if ( ph0->animtime == 0 )
	{
		VectorCopy( ph1->origin, outorigin );
		VectorCopy( ph1->angles, outangles );
		return;
	}

	VectorSubtract( ph0->origin, ph1->origin, delta );

	frac = 1.0f;
	if ( ph0->animtime != ph1->animtime )
		frac = ( targettime - ph1->animtime ) / ( ph0->animtime - ph1->animtime );

	if ( frac < 0 )
		frac = 0;
	else if ( frac > 1.2 )
		frac = (float)1.2;

	VectorMA( ph1->origin, frac, delta, origin );
	InterpolateAngles( ph1->angles, ph0->angles, angles, frac );

	VectorCopy( origin, outorigin );
	VectorCopy( angles, outangles );
}

void CL_ComputePlayerOrigin( cl_entity_t* ent )
{
	if ( !ent->player || ent->index - 1 == cl.playernum )
		return;

	CL_InterpolateEntity( ent );
}

namespace {

cse::interpolation::Sample CL_InterpolationSample( const position_history_t& history ) {
    cse::interpolation::Sample sample;
    sample.time = history.animtime;
    for ( std::size_t axis = 0; axis < sample.origin.size(); ++axis ) {
        sample.origin[axis] = history.origin[axis];
        sample.angles[axis] = history.angles[axis];
    }
    return sample;
}

// The history around targettime, chosen by the same search as the classic path.
cse::interpolation::Window CL_InterpolationWindow( cl_entity_t* ent, float targettime ) {
    position_history_t* newer = nullptr;
    position_history_t* older = nullptr;
    int newerIndex = 0;
    CL_FindInterpolationUpdates( ent, targettime, &newer, &older, &newerIndex );
    const int olderIndex = static_cast<int>( older - ent->ph );
    return cse::interpolation::HistoryWindow( newerIndex, olderIndex, ent->current_position, HISTORY_MASK,
        [ent]( int index ) {
            return CL_InterpolationSample( ent->ph[index] );
        } );
}

void CL_SmoothOrigin( cl_entity_t* ent, cse::interpolation::Correction& correction, float targettime ) {
    const float headTime = ent->ph[ent->current_position & HISTORY_MASK].animtime;
    const cse::interpolation::Pose pose = cse::interpolation::Smooth( correction, cl.time, targettime, headTime,
        [ent]( float time ) {
            return cse::interpolation::Evaluate( CL_InterpolationWindow( ent, time ), time );
        } );

    for ( std::size_t axis = 0; axis < pose.origin.size(); ++axis ) {
        ent->origin[axis] = pose.origin[axis];
        ent->angles[axis] = pose.angles[axis];
    }
    NormalizeAngles( ent->angles );
}

} // namespace

void CL_InterpolateEntity( cl_entity_t* ent ) {
    // Both paths sample the history at this time, the delay that lerp_msec reports to lag compensation.
    const float targettime = (float)( cl.time - ex_interp.value );

    cse::interpolation::Correction* correction = CL_PlayerCorrection( ent );
    if ( correction && cl_smoothinterp.value != 0.0f ) {
        CL_SmoothOrigin( ent, *correction, targettime );
        return;
    }
    if ( correction ) {
        // Turning smoothing back on starts without a stale correction.
        *correction = cse::interpolation::Correction{};
    }

    vec3_t origin;
    vec3_t angles;
    CL_PureOrigin( ent, targettime, origin, angles );

    VectorCopy( angles, ent->angles );
    VectorCopy( origin, ent->origin );
}
