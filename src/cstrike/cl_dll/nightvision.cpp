#include "hud.h"
#include "cl_util.h"
#include "parsemsg.h"
#include "eventscripts.h"
#include "../../public/night_vision_api.h"

void EV_HLDM_CreateLight(float *origin, float radius, int r, int g, int b, float time);

DECLARE_MESSAGE(m_NightVision, NVGToggle)
DECLARE_COMMAND(m_NightVision, NVGAdjustUp)
DECLARE_COMMAND(m_NightVision, NVGAdjustDown)

namespace {

const cse::nightvision::NightVisionApi* nightVisionApi = nullptr;

// Submits a phosphor request for this frame; false means the caller must draw Classic instead.
bool SubmitPhosphor(cse::nightvision::Style style, int adjust) {
    if (!nightVisionApi || !nightVisionApi->Available()) {
        return false;
    }
    const cse::nightvision::Request request{
        sizeof(cse::nightvision::Request),
        static_cast<std::uint32_t>(style),
        cse::nightvision::ExposureFromAdjust(adjust),
    };
    return nightVisionApi->Submit(&request);
}

} // namespace

void NightVision_SetEngineFactory(CreateInterfaceFn factory) {
    nightVisionApi = cse::nightvision::QueryNightVision(factory);
}

CHudNightVision::~CHudNightVision()
{
}

int CHudNightVision::Init()
{
	m_fOn = 0;
	m_iAlpha = 110;
	HOOK_MESSAGE(NVGToggle);
	HOOK_COMMAND("+nvgadjust", NVGAdjustUp);
	HOOK_COMMAND("-nvgadjust", NVGAdjustDown);
    m_pStyle = CVAR_CREATE(cse::nightvision::StyleCvar, "0", FCVAR_ARCHIVE);
	m_iFlags |= HUD_ACTIVE;
	gHUD.AddHudElem(this);
	return 1;
}

int CHudNightVision::VidInit()
{
	return 1;
}

void CHudNightVision::Reset()
{
	m_fOn = 0;
	m_iAlpha = 110;
}

int CHudNightVision::MsgFunc_NVGToggle(const char *, int size, void *buffer)
{
	BEGIN_READ(buffer, size);
	m_fOn = READ_BYTE();
	return 1;
}

void CHudNightVision::UserCmd_NVGAdjustUp()
{
	m_iAlpha += 10;
	if (m_iAlpha > 220)
		m_iAlpha = 220;
}

void CHudNightVision::UserCmd_NVGAdjustDown()
{
	m_iAlpha -= 10;
	if (m_iAlpha < 30)
		m_iAlpha = 30;
}

int CHudNightVision::Draw(float)
{
	if (!m_fOn || gEngfuncs.IsSpectateOnly())
		return 1;
    const cse::nightvision::Style style = cse::nightvision::StyleFromCvar(m_pStyle ? m_pStyle->value : 0.0f);
    // Only the Classic overlay lights the scene. Phosphor styles skip the light: its green stacks up over frames and
    // stays visible for 0.1 s after night vision is turned off, when neither the overlay nor the pass covers it.
    if (style == cse::nightvision::Style::Classic || !SubmitPhosphor(style, m_iAlpha)) {
        FillRGBA(0, 0, ScreenWidth, ScreenHeight, 50, 225, 50, m_iAlpha);
        float radius = (float)(gEngfuncs.pfnRandomLong(0, 50) + 750);
        EV_HLDM_CreateLight(gHUD.m_vecOrigin, radius, 1, 20, 1, 0.1f);
    }
	return 1;
}
