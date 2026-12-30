// The client library's part of night vision, with stand-ins for what it calls.
#include "night_vision_api.h"
#include "request_sides.h"

#include <array>

namespace {

struct Variable {
    float value;
};

class CHudNightVision {
public:
    void Reset();
    int MsgFunc_NVGToggle(const char* name, int size, void* buffer);
    int Draw(float time);

    int m_fOn = 0;
    int m_iAlpha = 110;
    Variable* m_pStyle = nullptr;
};

struct {
    std::array<float, 3> m_vecOrigin{};
} gHUD;

bool isHltv = false;
int overlays = 0;

struct {
    int IsSpectateOnly() const {
        return isHltv;
    }
    long pfnRandomLong(long low, long) const {
        return low;
    }
} gEngfuncs;

constexpr int ScreenWidth = 640;
constexpr int ScreenHeight = 480;

const unsigned char* message = nullptr;

void BEGIN_READ(const void* buffer, int) {
    message = static_cast<const unsigned char*>(buffer);
}

int READ_BYTE() {
    return *message++;
}

void FillRGBA(int, int, int, int, int, int, int, int) {
    ++overlays;
}

void EV_HLDM_CreateLight(const std::array<float, 3>&, float, int, int, int, float) {
}

} // namespace

#include "client_night_vision.inc"

namespace night_vision_requests {

namespace {

CHudNightVision hud;
Variable style{0.0f};

} // namespace

void StartClient(CreateInterfaceFn factory) {
    NightVision_SetEngineFactory(factory);
    hud.m_pStyle = &style;
    hud.Reset();
    isHltv = false;
    overlays = 0;
}

void SetStyle(float value) {
    style.value = value;
}

void SetHltv(bool on) {
    isHltv = on;
}

void ReceiveToggle(bool on) {
    unsigned char value = on ? 1 : 0;
    hud.MsgFunc_NVGToggle("NVGToggle", sizeof(value), &value);
}

int DrawHud() {
    const int before = overlays;
    hud.Draw(0.0f);
    return overlays - before;
}

} // namespace night_vision_requests
