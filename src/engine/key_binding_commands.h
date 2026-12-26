#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace cse {

// The command line that a key runs for a binding that starts with '+': the binding itself on a press, and the same with
// '-' in place of each button command's '+' on a release. The other commands run both times, as in the original engine.
// Each button command gets the key number, so that two keys bound to one button release it only when both are up.
inline std::string ButtonBindingCommands(std::string_view binding, int key, bool down) {
    constexpr std::string_view Blanks = " \t";
    const std::string keyArgument = " " + std::to_string(key);
    std::string commands;
    int buttonCount = 0;
    bool quoted = false;
    std::size_t start = 0;
    for (std::size_t index = 0; index <= binding.size(); ++index) {
        const bool atEnd = index == binding.size();
        if (!atEnd && binding[index] == '"') {
            quoted = !quoted;
        }
        if (!atEnd && (quoted || binding[index] != ';')) {
            continue;
        }
        std::string command(binding.substr(start, index - start));
        const std::size_t first = command.find_first_not_of(Blanks);
        if (first != std::string::npos && command[first] == '+') {
            command[first] = down ? '+' : '-';
            command += keyArgument;
            ++buttonCount;
        }
        commands += command;
        if (!atEnd) {
            commands += ';';
        }
        start = index + 1;
    }
    if (buttonCount == 1) {
        // With one button command, keep the original engine's text, which has the key number at the very end.
        commands = (down ? "+" : "-") + std::string(binding.substr(1)) + keyArgument;
    }
    return commands + '\n';
}

} // namespace cse
