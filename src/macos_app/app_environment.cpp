#include "app_environment.h"

#include "../common/mac_user_data.h"
#include "../game_app/game_data_import.h"

#include <ApplicationServices/ApplicationServices.h>
#include <Security/Security.h>
#include <cstdint>
#include <mach-o/dyld.h>

namespace cse::game_app {
namespace {

template <typename Reference>
class CoreFoundationOwner {
public:
    explicit CoreFoundationOwner(Reference reference = nullptr) : reference_(reference) {}

    ~CoreFoundationOwner() {
        if (reference_) {
            CFRelease(reference_);
        }
    }

    CoreFoundationOwner(const CoreFoundationOwner&) = delete;
    CoreFoundationOwner& operator=(const CoreFoundationOwner&) = delete;

    Reference Get() const {
        return reference_;
    }

    Reference* Receive() {
        return &reference_;
    }

private:
    Reference reference_;
};

} // namespace

bool ResolveAppPaths(AppPaths& paths, std::string& error) {
    char executable[MAXPATHLEN];
    std::uint32_t length = sizeof(executable);
    std::error_code problem;
    if (_NSGetExecutablePath(executable, &length) != 0) {
        error = "The application path is too long.";
        return false;
    }
    const auto resolved = std::filesystem::canonical(executable, problem);
    if (problem) {
        error = "Unable to resolve the application path: " + problem.message();
        return false;
    }
    const auto contents = resolved.parent_path().parent_path();
    paths.bundle = contents.parent_path();
    paths.entry = contents / "MacOS/CSEGameEntry";
    paths.setup = contents / "MacOS/CSEGameSetup";
    paths.runtime = contents / "Resources/runtime";
    paths.steamLibrary = paths.runtime / "libsteam_api.dylib";
    std::string userData;
    if (!user_data::ResolveMacDirectory(userData, error)) {
        return false;
    }
    paths.userData = userData;
    paths.gameData = paths.userData / GameDataFolder;
    return true;
}

bool IsAppIntact(const std::filesystem::path& bundle) {
    const std::string& path = bundle.native();
    const CoreFoundationOwner<CFURLRef> url(CFURLCreateFromFileSystemRepresentation(kCFAllocatorDefault,
        reinterpret_cast<const UInt8*>(path.data()), static_cast<CFIndex>(path.size()), true));
    CoreFoundationOwner<SecStaticCodeRef> code;
    if (!url.Get() || SecStaticCodeCreateWithPath(url.Get(), kSecCSDefaultFlags, code.Receive()) != errSecSuccess) {
        return false;
    }
    constexpr SecCSFlags Flags = kSecCSCheckNestedCode | kSecCSStrictValidate;
    return SecStaticCodeCheckValidity(code.Get(), Flags, nullptr) == errSecSuccess;
}

bool IsSteamInstalled() {
    const CoreFoundationOwner<CFArrayRef> applications(
        LSCopyApplicationURLsForBundleIdentifier(CFSTR("com.valvesoftware.steam"), nullptr));
    return applications.Get() && CFArrayGetCount(applications.Get()) > 0;
}

std::filesystem::path SteamDirectory() {
    std::string directory;
    std::string error;
    if (!user_data::ResolveMacApplicationSupport(directory, error)) {
        return {};
    }
    return std::filesystem::path(directory) / "Steam";
}

bool IsOptionKeyDown() {
    return (CGEventSourceFlagsState(kCGEventSourceStateCombinedSessionState) & kCGEventFlagMaskAlternate) != 0;
}

std::vector<std::string> PreferredLocales() {
    std::vector<std::string> locales;
    const CoreFoundationOwner<CFArrayRef> languages(CFLocaleCopyPreferredLanguages());
    const CFIndex count = languages.Get() ? CFArrayGetCount(languages.Get()) : 0;
    for (CFIndex index = 0; index < count; ++index) {
        constexpr CFIndex Capacity = 64;
        char name[Capacity];
        const auto language = static_cast<CFStringRef>(CFArrayGetValueAtIndex(languages.Get(), index));
        if (CFStringGetCString(language, name, Capacity, kCFStringEncodingUTF8)) {
            locales.push_back(name);
        }
    }
    return locales;
}

} // namespace cse::game_app
