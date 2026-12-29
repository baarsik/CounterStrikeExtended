//========= Copyright © 1996-2002, Valve LLC, All rights reserved. ============
//
// Purpose: 
//
// $NoKeywords: $
//=============================================================================

// Triangle rendering, if any

#include "hud.h"
#include "cl_util.h"

// Triangle rendering apis are in gEngfuncs.pTriAPI

#include "const.h"
#include "entity_state.h"
#include "cl_entity.h"
#include "triangleapi.h"
#include "r_studioint.h"
#include "../../cl_dll/Exports.h"
#include "tri.h"
#include "z_weather.h"
#include "../../public/cse_client_features_api.h"
#include "../../public/cse_fog.h"
#include "../../public/soft_smoke_api.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

extern engine_studio_api_t IEngineStudio;
extern cvar_t* cl_fog_density;
extern cvar_t* cl_fog_r;
extern cvar_t* cl_fog_g;
extern cvar_t* cl_fog_b;
extern int g_iWaterLevel;
extern int g_iUser1;
extern float g_flGravity;
extern Vector v_angles;

FogParameters g_FogParameters;

namespace {
// The game's fog uses only its density. The distances are what the game has always passed.
constexpr float kFogStart = 100.0f;
constexpr float kFogEnd = 2000.0f;
// Water levels: 1 feet, 2 waist, 3 eyes.
constexpr int kDeepestLevelWithFog = 1;
constexpr int kDeepestLevelWithLockedFog = 2;

const cse::clientfeatures::ClientFeaturesApi* clientFeatures = nullptr;
}

void Fog_SetEngineFactory(CreateInterfaceFn factory) {
    clientFeatures = cse::clientfeatures::QueryClientFeatures(factory);
}

void CreateGasSmoke( Vector origin, Vector velocity, bool insideSmoke, bool spawnInside, bool blowable )
{
	if ( !g_pParticleMan )
		return;

	const char* spriteName = IEngineStudio.IsHardware() ?
		"sprites/gas_puff_01.spr" : "sprites/black_smoke4.spr";
	model_s* sprite = const_cast<model_s*>( gEngfuncs.GetSpritePointer( gEngfuncs.pfnSPR_Load( spriteName ) ) );
	if ( !sprite )
	{
		gEngfuncs.Con_DPrintf( "Couldn't load Sprite: sprites/gas_puff_01.spr\n" );
		return;
	}

	float scale = gEngfuncs.pfnRandomFloat( 175, 225 );
	CPartSmokeGrenade* smoke = new CPartSmokeGrenade;
	if ( !smoke )
		return;

	smoke->InitializeSprite( origin, Vector( 0, 0, 1 ), sprite, scale, 190 );
	smoke->SetCollisionFlags( TRI_COLLIDEWORLD );
	smoke->m_flGravity = 0;
	smoke->m_iRendermode = kRenderTransAlpha;
	smoke->m_vRingOrigin = origin;
	smoke->m_vVelocity = velocity;
	smoke->m_flSize = scale;
	smoke->m_flScaleSpeed = 0.1f;
	smoke->m_iFrame = IEngineStudio.IsHardware() ?
		gEngfuncs.pfnRandomLong( 0, 1 ) : gEngfuncs.pfnRandomLong( 15, 25 );

	if ( insideSmoke )
	{
		smoke->m_vAVelocity = Vector( 0.0f, 0.0f, gEngfuncs.pfnRandomFloat( -0.8f, 0.8f ) );
		smoke->m_flDampingTime = 0;
		smoke->m_bInsideSmoke = true;
		smoke->m_flScaleSpeed = 0.05f;
		smoke->m_bSpawnInside = spawnInside;
		smoke->m_flDieTime = gEngfuncs.GetClientTime() + 30;
	}
	else
	{
		smoke->m_vAVelocity = Vector( 0.0f, 0.0f, gEngfuncs.pfnRandomFloat( -1, 1 ) );
		smoke->m_flDampingTime = gEngfuncs.GetClientTime() + 0.001;
		smoke->m_bInsideSmoke = false;
		smoke->m_bSpawnInside = spawnInside;
		smoke->m_bDampMod = false;
		smoke->m_flDieTime = gEngfuncs.GetClientTime() + 20;
	}

	smoke->m_flMass = gEngfuncs.pfnRandomFloat( 1, 1.5 );
	float shade = gEngfuncs.pfnRandomFloat( 155, 175 );
	smoke->m_bAffectedByForce = false;
	smoke->m_flFadeSpeed = -1;
	smoke->m_vColor = Vector( shade, shade, shade );
	smoke->SetCullFlag( CULL_PVS | CULL_FRUSTUM_SPHERE );
	smoke->SetLightFlag( LIGHT_NONE );
	smoke->SetRenderFlag( RENDER_FACEPLAYER_ROTATEZ );
	if ( !blowable )
		smoke->m_bAffectedByForce = true;
}

void CreateGasInside( Vector origin )
{
	Vector forward, right, up;
	for ( int yaw = 0; yaw < 360; yaw += 45 )
	{
		gEngfuncs.pfnAngleVectors( Vector( 0, yaw, 0 ), forward, right, up );
		VectorNormalize( forward );
		Vector position = origin + forward * gEngfuncs.pfnRandomFloat( 90, 110 ) + up * 45;
		CreateGasSmoke( position, Vector( 0, 0, 0 ), true, false, true );
	}
	for ( int yaw = 0; yaw < 360; yaw += 45 )
	{
		gEngfuncs.pfnAngleVectors( Vector( 0, yaw, 0 ), forward, right, up );
		VectorNormalize( forward );
		CreateGasSmoke( origin + forward * 90 + up * 60, Vector( 0, 0, 0 ), true, false, true );
	}
	gEngfuncs.pfnAngleVectors( Vector( 0, 45, 0 ), forward, right, up );
	VectorNormalize( forward );
	CreateGasSmoke( origin + forward * 45 + up * 55, Vector( 0, 0, 0 ), true, false, true );
	gEngfuncs.pfnAngleVectors( Vector( 0, 270, 0 ), forward, right, up );
	VectorNormalize( forward );
	CreateGasSmoke( origin + forward * 45 + up * 55, Vector( 0, 0, 0 ), true, false, true );
	CreateGasSmoke( origin, Vector( 0, 0, 0 ), true, false, true );
}

// Draws the server's fog line as flat fog, in place of the game's Fog message and cl_fog_*. Returns false without one.
static bool RenderServerFog() {
    cse::clientfeatures::FogState state{};
    state.size = sizeof(state);
    if (clientFeatures == nullptr || !clientFeatures->Fog(&state)) {
        return false;
    }
    cse::fog::Fog fog;
    fog.kind = static_cast<cse::fog::Kind>(state.kind);
    fog.color = {state.color[0], state.color[1], state.color[2]};
    fog.density = static_cast<int>(std::lround(static_cast<double>(state.density) * cse::fog::kDensityScale));
    const cse::fog::FlatFog flat = cse::fog::ToFlatFog(fog);

    float color[3];
    for (int channel = 0; channel < 3; ++channel) {
        color[channel] = static_cast<float>(flat.color[channel]);
    }
    const int deepestLevel = state.locked != 0 ? kDeepestLevelWithLockedFog : kDeepestLevelWithFog;
    gEngfuncs.pTriAPI->FogParams(flat.density, false);
    gEngfuncs.pTriAPI->Fog(color, kFogStart, kFogEnd, g_iWaterLevel <= deepestLevel && flat.density > 0.0f);
    return true;
}

void RenderFog( void )
{
    if (RenderServerFog()) {
        return;
    }
	FogParameters fog = g_FogParameters;
	if ( cl_fog_density )
		fog.density = cl_fog_density->value;
	if ( cl_fog_r )
		fog.color[0] = cl_fog_r->value;
	if ( cl_fog_g )
		fog.color[1] = cl_fog_g->value;
	if ( cl_fog_b )
		fog.color[2] = cl_fog_b->value;

	gEngfuncs.pTriAPI->FogParams( fog.density, fog.affectsSkyBox );
	gEngfuncs.pTriAPI->Fog( fog.color, kFogStart, kFogEnd,
		g_iWaterLevel <= kDeepestLevelWithFog && fog.density > 0 );
}

void CPartSmokeGrenade::Force( void )
{
	if ( !m_bAffectedByForce )
	{
		CreateGasSmoke( m_vOrigin, Vector( 0, 0, 0 ), false, false, false );
		m_bAffectedByForce = true;
	}
}

void CPartSmokeGrenade::Think( float time )
{
	float remaining = m_flDieTime - time;
	if ( m_flBrightness >= 255 && remaining < 3 )
	{
		m_flScaleSpeed = 0;
		m_vAVelocity = Vector( 0, 0, 0 );
		m_flTimeCreated = time;
	}
	if ( remaining <= 5 )
	{
		if ( m_flBrightness > 0 )
			m_flBrightness -= ( time - m_flTimeCreated ) * 0.1f;
		if ( m_flBrightness < 0 )
		{
			m_flBrightness = 0;
			m_flDieTime = gEngfuncs.GetClientTime();
		}
	}
	else
	{
		if ( m_flBrightness < 255 && m_flFadeSpeed == 0 )
			m_flBrightness += ( time - m_flTimeCreated ) * 5 + ( m_bInsideSmoke ? 8 : 10 );
		if ( m_flBrightness > 255 )
			m_flBrightness = 255;
	}
	CBaseParticle::Think( time );

	if ( m_flDampingTime != 0 && time >= m_flDampingTime )
	{
		if ( !m_bDampMod )
		{
			m_flDampingTime = gEngfuncs.GetClientTime() + 0.2;
			m_bDampMod = true;
			if ( m_bSpawnInside )
				CreateGasInside( m_vRingOrigin );
		}
		if ( m_flDampingTime != 0 && time >= m_flDampingTime && m_bDampMod )
		{
			m_flDampingTime = 0;
			m_vVelocity = m_vVelocity * 0.035f;
		}
	}
}

namespace {
const cse::softsmoke::SoftSmokeApi* softSmoke = nullptr;

// The same steps as in the normal drawing: the particle library limits the color to a byte's range and divides by it,
// and the engine's triangle API makes bytes again with these factors.
constexpr float kByteMaximum = 255.0f;
constexpr float kColorToByte = 255.9f;
constexpr float kOpacityToByte = 255.0f;

std::uint8_t ColorByte(float color) {
    if (color > kByteMaximum) {
        color = kByteMaximum;
    }
    if (color < 0.0f) {
        color = 0.0f;
    }
    return static_cast<std::uint8_t>(static_cast<int>(color / kByteMaximum * kColorToByte));
}

std::uint8_t OpacityByte(float brightness) {
    return static_cast<std::uint8_t>(static_cast<int>(brightness / kByteMaximum * kOpacityToByte));
}

// The particle library draws from far to near, but the engine lays all puffs of soft smoke over the view at once. So
// weather that comes after a puff waits until the library is done. Then it is drawn before the smoke if a later puff
// covers it, and after the smoke otherwise. The smoke itself stays one piece, so it hides the same either way.
struct Ball {
    Vector center;
    float radius;
};

struct WaitingWeather {
    // Valid while the library draws and right after, since it removes particles only before it draws.
    CPartWeather* particle;
    // How many later puffs there were already when the particle came. Those are behind it.
    std::size_t puffsBehind;
};

bool softSmokeTaken = false;
std::vector<WaitingWeather> waitingWeather;
// The puffs that came after the first waiting particle.
std::vector<Ball> laterPuffs;

void ForgetWeather() {
    softSmokeTaken = false;
    waitingWeather.clear();
    laterPuffs.clear();
}

// Around the picture as the particle library draws it, which stretches it upward from its lower edge.
Ball BallAround(const CPartWeather& particle) {
    Vector forward, right, up;
    gEngfuncs.pfnAngleVectors(particle.m_vAngles, forward, right, up);
    const float width = particle.m_flSize * particle.m_flStretchX;
    const float height = particle.m_flSize * particle.m_flStretchY;
    return {particle.m_vOrigin + up * ((height - particle.m_flSize) * 0.5f), std::hypot(width, height) * 0.5f};
}

// Whether the way from the eye to the particle leads through the puff. In doubt it does.
bool Covers(const Ball& puff, const Ball& particle, const Vector& eye) {
    const Vector way = particle.center - eye;
    const Vector toPuff = puff.center - eye;
    const float lengthSquared = DotProduct(way, way);
    // The place on the way that is nearest to the puff, 0 at the eye and 1 at the particle.
    const float nearest = lengthSquared > 0.0f ? DotProduct(toPuff, way) / lengthSquared : 0.0f;
    const float share = (std::min)((std::max)(nearest, 0.0f), 1.0f);
    const Vector gap = toPuff - way * share;
    const float reach = puff.radius + particle.radius;
    return DotProduct(gap, gap) < reach * reach;
}

bool IsCovered(const WaitingWeather& weather, const Vector& eye) {
    const Ball ball = BallAround(*weather.particle);
    return std::any_of(laterPuffs.begin() + static_cast<std::ptrdiff_t>(weather.puffsBehind), laterPuffs.end(),
        [&ball, &eye](const Ball& puff) { return Covers(puff, ball, eye); });
}

void DrawWaitingWeather() {
    for (const WaitingWeather& weather : waitingWeather) {
        weather.particle->CBaseParticle::Draw();
    }
    waitingWeather.clear();
    laterPuffs.clear();
}

// Call it when the particle library is done with the view.
void FinishWeather() {
    if (!laterPuffs.empty()) {
        Vector viewOrigin, viewUp, viewRight, viewForward;
        IEngineStudio.GetViewInfo(viewOrigin, viewUp, viewRight, viewForward);
        auto uncovered = waitingWeather.begin();
        for (const WaitingWeather& weather : waitingWeather) {
            if (IsCovered(weather, viewOrigin)) {
                weather.particle->CBaseParticle::Draw();
            } else {
                *uncovered = weather;
                ++uncovered;
            }
        }
        waitingWeather.erase(uncovered, waitingWeather.end());
    }
    if (!waitingWeather.empty()) {
        softSmoke->Draw();
        DrawWaitingWeather();
    }
}
}

void SoftSmoke_SetEngineFactory(CreateInterfaceFn factory) {
    softSmoke = cse::softsmoke::QuerySoftSmoke(factory);
}

// Gives the puff to the engine's soft smoke. Without it, or when it does not take the puff, draws the picture.
void CPartSmokeGrenade::Draw() {
    // The normal drawing leaves out a puff that ends now, too.
    if (m_flDieTime == gEngfuncs.GetClientTime()) {
        return;
    }
    if (softSmoke != nullptr) {
        cse::softsmoke::DrawnPuff puff{};
        for (int axis = 0; axis < 3; ++axis) {
            puff.origin[axis] = m_vOrigin[axis];
        }
        puff.side = m_flSize;
        puff.rollDegrees = m_vAngles.z;
        puff.frame = static_cast<std::uint32_t>(m_iFrame);
        puff.alpha = OpacityByte(m_flBrightness);
        // CreateGasSmoke gives all three channels the same value.
        puff.grey = ColorByte(m_vColor.x);
        puff.sprite = m_pTexture;
        if (softSmoke->Submit(&puff)) {
            softSmokeTaken = true;
            if (!waitingWeather.empty()) {
                // Half the diagonal of the picture.
                laterPuffs.push_back({m_vOrigin, std::hypot(m_flSize, m_flSize) * 0.5f});
            }
            return;
        }
    }
    // The picture is drawn now, so the weather behind it must be too.
    DrawWaitingWeather();
    CBaseParticle::Draw();
}

void CPartWeather::Draw() {
    if (softSmokeTaken) {
        waitingWeather.push_back({this, laterPuffs.size()});
        return;
    }
    CBaseParticle::Draw();
}

CPartSmokeGrenade* CPartSmokeGrenade::Create( Vector origin, Vector normal, model_s* sprite,
	float size, float brightness, const char* )
{
	// Check the sprite before allocating, so a missing sprite does not leave an uninitialised particle behind
	if ( !sprite )
	{
		return NULL;
	}

	CPartSmokeGrenade* particle = new CPartSmokeGrenade;
	if ( !particle )
	{
		return NULL;
	}
	particle->InitializeSprite( origin, normal, sprite, size, brightness );
	return particle;
}

/*
=================
HUD_DrawNormalTriangles

Non-transparent triangles-- add them here
=================
*/
void CL_DLLEXPORT HUD_DrawNormalTriangles( void )
{
//	RecClDrawNormalTriangles();

	gHUD.m_Spectator.DrawOverview();
}

void CL_DLLEXPORT HUD_DrawTransparentTriangles( void )
{
	RenderFog();
	if ( g_pParticleMan )
	{
		g_pParticleMan->SetVariables( g_flGravity,
			g_iUser1 == 0 || g_iUser1 == 3 ? gHUD.m_vecAngles : v_angles );
		// An error can leave the last view early.
		ForgetWeather();
		g_pParticleMan->Update();
		FinishWeather();
		g_Environment.Update();
	}
}
