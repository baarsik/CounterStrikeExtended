#include "../../../src/common/preference_directory.h"
#if defined(__APPLE__)
#include "../../../src/common/mac_settings_store.cpp"
#endif

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <sys/stat.h>

#if defined(_WIN32)
#include <process.h>
#else
#include <unistd.h>
#endif

namespace {

#define CHECK(condition) Check((condition), #condition, __LINE__)

void Check(bool passed, const char* expression, int line) {
    if (!passed) {
        std::fprintf(stderr, "line %d: %s\n", line, expression);
        std::exit(EXIT_FAILURE);
    }
}

void SetVariable(const char* value) {
    const char* name = cse::preference_directory::EnvironmentVariable;
#if defined(_WIN32)
    CHECK(_putenv_s(name, value ? value : "") == 0);
#else
    CHECK((value ? setenv(name, value, 1) : unsetenv(name)) == 0);
#endif
}

bool Exists(const std::string& path) {
    struct stat information {};
    return stat(path.c_str(), &information) == 0;
}

void WithoutReplacement() {
    for (const char* value : {static_cast<const char*>(nullptr), "", "relative/preferences"}) {
        SetVariable(value);
        std::string directory = "kept";
        CHECK(!cse::preference_directory::UseReplacement(directory));
        CHECK(directory == "kept");
        CHECK(!cse::preference_directory::Replacement());
    }
    CHECK(!Exists("relative/preferences"));
}

void MissingFolderIsCreated(const std::string& root) {
    const std::string chosen = root + "/missing/chosen preferences";
    SetVariable(chosen.c_str());
    std::string directory;
    CHECK(cse::preference_directory::UseReplacement(directory));
    CHECK(directory == chosen);
    CHECK(Exists(chosen));
    // Again, now that it exists.
    CHECK(cse::preference_directory::UseReplacement(directory));
    CHECK(directory == chosen);
}

// A replacement that cannot be created must not let the caller fall back to the player's folder.
void UnusableFolderIsStillTheReplacement(const std::string& root) {
    const std::string file = root + "/file";
    std::FILE* stream = std::fopen(file.c_str(), "wb");
    CHECK(stream);
    std::fclose(stream);
    SetVariable((file + "/preferences").c_str());
    std::string directory = "old";
    CHECK(cse::preference_directory::UseReplacement(directory));
    CHECK(directory.empty());
}

#if defined(__APPLE__)
// The settings that Windows keeps in the registry move with the folder.
void SettingsFollow(const std::string& root) {
    using namespace cse::mac_settings;
    SetVariable(nullptr);
    CHECK(SettingsDomain() == ProductDomain);

    const std::string chosen = root + "/settings";
    SetVariable(chosen.c_str());
    // Checked before anything is written, so that a failure cannot write the player's settings.
    CHECK(SettingsDomain() == chosen + "/" + ProductDomain);
    constexpr std::int32_t Written = 1234;
    CHECK(WriteInt32("fixture value", Written));
    std::int32_t value = 0;
    CHECK(ReadInt32("fixture value", value) && value == Written);
    CHECK(Exists(chosen + "/" + ProductDomain + ".plist"));
}
#endif

} // namespace

int main(int argc, char** argv) {
    CHECK(argc == 2);
    const std::string parent = argv[1];
#if defined(_WIN32)
    const std::string root = parent + "-" + std::to_string(_getpid());
#else
    const std::string root = parent + "-" + std::to_string(getpid());
#endif
    CHECK(cse::user_data::EnsureDirectory(root));
    WithoutReplacement();
    MissingFolderIsCreated(root);
    UnusableFolderIsStillTheReplacement(root);
#if defined(__APPLE__)
    SettingsFollow(root);
#endif
    std::puts("preference directory: passed");
    return EXIT_SUCCESS;
}
