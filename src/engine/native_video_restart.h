#pragma once

#include "../public/native_restart_command_line.h"

#include <cstring>
#include <string>

namespace cse_restart {
// Only explicit video commands set this intent. A plain _restart retains the
// current launch arguments, while a menu change replaces the requested groups.
class VideoSettings {
public:
    // An empty argument keeps the renderer flags the game was launched with.
    void SetRenderer(const std::string& argument, bool windowed) {
        modeChanged = true;
        rendererArgument = argument;
        selectedWindowed = windowed;
    }

    // Whether a restart that has not happened yet already replaces the renderer flags.
    bool ReplacesRenderer() const {
        return !rendererArgument.empty();
    }

    void SetSize(int width, int height) {
        sizeChanged = true;
        selectedWidth = width;
        selectedHeight = height;
    }

    void Reset() {
        *this = VideoSettings{};
    }

    bool Append(char* output, std::size_t capacity, const std::string& resumeCommands = {}) {
        if (!modeChanged && !sizeChanged && resumeCommands.empty()) {
            return true;
        }
        if (!output) {
            return false;
        }
        std::size_t used = 0;
        while (used < capacity && output[used]) {
            ++used;
        }
        std::string generated = resumeCommands;
        if (ReplacesRenderer()) {
            generated += " " + rendererArgument;
        }
        if (modeChanged) {
            generated += selectedWindowed ? " -windowed" : " -fullscreen";
        }
        if (sizeChanged) {
            generated += " -w " + std::to_string(selectedWidth) + " -h " + std::to_string(selectedHeight);
        }
        // Validate the entire append before writing; never produce a truncated
        // command or drop one group while silently retaining another old group.
        if (used == capacity || generated.size() >= capacity - used) {
            return false;
        }
        std::memcpy(output + used, generated.c_str(), generated.size() + 1);
        Reset();
        return true;
    }

private:
    bool modeChanged = false;
    bool sizeChanged = false;
    std::string rendererArgument;
    bool selectedWindowed = false;
    int selectedWidth = 0;
    int selectedHeight = 0;
};
}
