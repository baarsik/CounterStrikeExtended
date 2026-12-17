#include "../posix/VGui1FontPlatform.h"

#include <cerrno>

namespace cse_vgui1 {
namespace {

// Linux builds only the dedicated server, which never draws VGUI1 text. This
// provider owns no font catalog: it cannot create a context, so every font
// request reports the provider as unavailable instead of rendering a substitute.
void* CreateContext() noexcept {
    return nullptr;
}

void DestroyContext(void*) noexcept {
}

int RegisterFile(void*, const void*, const char*) noexcept {
    return ENOTSUP;
}

int ReleaseOwner(void*, const void*) noexcept {
    return 0;
}

std::unique_ptr<RealizedFace> Realize(void*, const FontRequest&, const std::vector<std::string>&, int& error,
    std::string& diagnostic) noexcept {
    error = ENOTSUP;
    diagnostic = "the Linux dedicated server has no VGUI1 font provider";
    return nullptr;
}

constexpr FontProviderV1 DedicatedServerProvider{CreateContext, DestroyContext, RegisterFile, ReleaseOwner, Realize};

} // namespace

const FontProviderV1& CseVgui1QualifiedFontProviderV1() noexcept {
    return DedicatedServerProvider;
}

} // namespace cse_vgui1
