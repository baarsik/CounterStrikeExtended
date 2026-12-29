#pragma once

#include "interface.h"
#include "cse_module_abi.h"
#include <cstdint>

struct model_s;

namespace cse {
namespace softsmoke {

constexpr char SoftSmokeInterface[] = "CSESoftSmoke001";
constexpr std::uint32_t SoftSmokeVersion = 1;

// One picture of a smoke grenade as the client would draw it now: upright, turned by the roll and facing the player.
struct DrawnPuff {
    float origin[3];
    // Full width in units.
    float side;
    float rollDegrees;
    std::uint32_t frame;
    // The bytes that the triangle API makes of the opacity and the color.
    std::uint8_t alpha;
    std::uint8_t grey;
    const model_s* sprite;
};

// The alpha of the smoke's pictures: a byte for each pixel, row by row from the top, one frame after the other.
struct SmokePictures {
    const std::uint8_t* alpha;
    std::uint32_t width;
    std::uint32_t height;
    std::uint32_t frames;
};

// Optional engine service. Available reports whether the renderer can draw soft smoke and may do so on this server.
// Submit takes a puff of the view that is being drawn, in drawing order. When it returns false, the client draws the
// puff itself. That also happens in views which do not show soft smoke.
// Draw lays all puffs taken so far over the view, for a client that then draws something in front of them. The view
// takes no puffs after that. Without this call the engine draws them when the client is done.
// Pictures tells what the puffs taken in this view look like, so that the client can dim what it draws in front of only
// a part of them. It returns false before the first one. The pixels stay until the next view.
struct SoftSmokeApi {
    std::uint32_t size;
    std::uint32_t version;
    bool (CSE_ABI_CALL *Available)();
    bool (CSE_ABI_CALL *Submit)(const DrawnPuff* puff);
    void (CSE_ABI_CALL *Draw)();
    bool (CSE_ABI_CALL *Pictures)(SmokePictures* pictures);
};

inline const SoftSmokeApi* QuerySoftSmoke(CreateInterfaceFn factory) {
    const auto* api = factory ? static_cast<const SoftSmokeApi*>(factory(SoftSmokeInterface, nullptr)) : nullptr;
    return api && api->size >= sizeof(SoftSmokeApi) && api->version == SoftSmokeVersion && api->Available &&
        api->Submit && api->Draw && api->Pictures ? api : nullptr;
}

} // namespace softsmoke
} // namespace cse
