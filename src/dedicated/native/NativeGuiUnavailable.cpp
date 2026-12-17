// Linux builds no standalone VGUI admin GUI. The command line always selects
// the text console there, so the session never opens this owner; Open still
// refuses explicitly instead of presenting an empty window.
#include "NativeGui.h"

namespace cse::dedicated {
NativeGui::~NativeGui() = default;

bool NativeGui::Open(DedicatedModuleSet&, std::string& error, std::uint64_t, const std::string&) {
    error = "The dedicated server GUI is not available on this platform; start hlds with -console";
    return false;
}

bool NativeGui::Pump() {
    return false;
}

bool NativeGui::ReadyToStart() const {
    return false;
}

bool NativeGui::Started(std::string& error) {
    error = "The dedicated server GUI is not available on this platform";
    return false;
}

bool NativeGui::ApplyStartup(DedicatedCommandLine&, std::string& error) const {
    error = "The dedicated server GUI is not available on this platform";
    return false;
}

const char* NativeGui::Commands() const {
    return nullptr;
}

void NativeGui::Stop() noexcept {
}

void NativeGui::Close() noexcept {
}

void NativeGui::Print(char*) {
}
} // namespace cse::dedicated
