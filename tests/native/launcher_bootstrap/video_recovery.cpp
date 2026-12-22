// The registry key names follow the platform, and this policy runs only on Windows.
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <strings.h>
#include <vector>
#undef __APPLE__
#include "common/renderer_choice.h"
#define __APPLE__ 1

#define DEFAULT_DISPLAY_WIDTH 800
#define DEFAULT_DISPLAY_HEIGHT 600
#define DISPLAY_BITS_PER_PIXEL 32

namespace {
constexpr char kHardwareEngine[] = "hw.dll";
constexpr int kDesktopWidth = 2560;
constexpr int kDesktopHeight = 1440;

struct Registry {
    std::map<std::string, std::string> values;

    int ReadInt(const char* key, int defaultValue) {
        const auto value = values.find(key);
        return value == values.end() ? defaultValue : std::stoi(value->second);
    }

    void WriteInt(const char* key, int value) {
        values[key] = std::to_string(value);
    }

    // Shares one buffer between calls, as the Windows registry reader does.
    const char* ReadString(const char* key, const char* defaultValue) {
        static char text[512];
        const auto value = values.find(key);
        std::snprintf(text, sizeof(text), "%s", value == values.end() ? defaultValue : value->second.c_str());
        return text;
    }

    void WriteString(const char* key, const char* value) {
        values[key] = value;
    }
} registryState;
Registry* registry = &registryState;

struct CommandLine {
    std::vector<std::string> parameters;

    void RemoveParm(const char* parameter) {
        parameters.erase(std::remove(parameters.begin(), parameters.end(), parameter), parameters.end());
    }
} commandLineState;
CommandLine* cmdline = &commandLineState;

std::string question;
bool answer = true;

bool AskVideoChange(const char* text) {
    question = text;
    return answer;
}

void DesktopSize(int& width, int& height) {
    width = kDesktopWidth;
    height = kDesktopHeight;
}

int CaseCompare(const char* left, const char* right) {
    return strcasecmp(left, right);
}

#include "video_recovery.inc"

void Start(const char* attempt) {
    registryState.values = {{"CrashInitializingVideoMode", "1"}, {"VideoRendererAttempt", attempt},
        {"VideoRenderer", "vulkan"}, {"EngineDLL", kHardwareEngine}, {"DisplayWidth", "1920"},
        {"DisplayHeight", "1080"}, {"ScreenWindowed", "0"}};
    commandLineState.parameters = {"-game", "-d3d12", "-vulkan", "-w"};
    question.clear();
}
}

int main() {
    // A start that finished asks nothing.
    Start("d3d12");
    registry->WriteInt("CrashInitializingVideoMode", 0);
    assert(RecoverFailedVideoStart() && question.empty());
    assert(registryState.values["VideoRenderer"] == "vulkan");

    // A GPU renderer that died is replaced by OpenGL at the same size, and no flag brings it back.
    for (const auto backend : {cse::render::Backend::Direct3D12, cse::render::Backend::Vulkan}) {
        Start(cse::render::BackendName(backend));
        assert(RecoverFailedVideoStart());
        assert(question.find(cse::render::BackendLabel(backend)) != std::string::npos);
        assert(registryState.values["VideoRenderer"] == "gl");
        assert(registryState.values["VideoRendererAttempt"].empty());
        assert(registry->ReadInt("CrashInitializingVideoMode", 1) == 0);
        assert(registry->ReadInt("DisplayWidth", 0) == 1920 && registry->ReadInt("ScreenWindowed", 1) == 0);
        assert((commandLineState.parameters == std::vector<std::string>{"-game", "-w"}));
        // The next launch is clean.
        question.clear();
        assert(RecoverFailedVideoStart() && question.empty());
    }

    // Declining changes no choice; the launcher exits and the next launch tries the same renderer again.
    Start("vulkan");
    answer = false;
    assert(!RecoverFailedVideoStart());
    assert(registryState.values["VideoRenderer"] == "vulkan" && commandLineState.parameters.size() == 4);
    answer = true;

    // OpenGL, and starts of versions that recorded no attempt, retry in a small window.
    for (const char* attempt : {"gl", ""}) {
        Start(attempt);
        assert(RecoverFailedVideoStart());
        assert(question.find("800x600") != std::string::npos);
        assert(registry->ReadInt("DisplayWidth", 0) == DEFAULT_DISPLAY_WIDTH);
        assert(registry->ReadInt("DisplayHeight", 0) == DEFAULT_DISPLAY_HEIGHT);
        assert(registry->ReadInt("ScreenWindowed", 0) == 1);
        assert(registryState.values["VideoRenderer"] == "vulkan");
    }
    std::puts("failed video start recovery passed");
}
