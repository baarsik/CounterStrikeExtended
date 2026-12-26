#include "key_binding_commands.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace {

constexpr int Key = 118;

void Expect(const char* binding, const char* pressed, const char* released) {
    const std::string actualPress = cse::ButtonBindingCommands(binding, Key, true);
    const std::string actualRelease = cse::ButtonBindingCommands(binding, Key, false);
    if (actualPress != pressed || actualRelease != released) {
        std::fprintf(stderr, "FAILED %s\n  press   %s  release %s", binding, actualPress.c_str(),
            actualRelease.c_str());
        std::exit(EXIT_FAILURE);
    }
}

void Single() {
    Expect("+attack", "+attack 118\n", "-attack 118\n");
    Expect("+jump; wait", "+jump; wait 118\n", "-jump; wait 118\n");
    Expect("+toggle r_drawviewmodel 0 1", "+toggle r_drawviewmodel 0 1 118\n", "-toggle r_drawviewmodel 0 1 118\n");
    Expect("+duck;", "+duck; 118\n", "-duck; 118\n");
}

void Several() {
    Expect("+jump;+duck", "+jump 118;+duck 118\n", "-jump 118;-duck 118\n");
    Expect("+jump; +duck", "+jump 118; +duck 118\n", "-jump 118; -duck 118\n");
    Expect("+jump;wait;+duck;", "+jump 118;wait;+duck 118;\n", "-jump 118;wait;-duck 118;\n");
    Expect("+a;;\t+b;say 1+1", "+a 118;;\t+b 118;say 1+1\n", "-a 118;;\t-b 118;say 1+1\n");
}

void Quotes() {
    Expect("+a;say \"x;+y\";+b", "+a 118;say \"x;+y\";+b 118\n", "-a 118;say \"x;+y\";-b 118\n");
    Expect("+a;say \"x;+y\"", "+a;say \"x;+y\" 118\n", "-a;say \"x;+y\" 118\n");
}

} // namespace

int main(int argc, char** argv) {
    const char* name = argc > 1 ? argv[1] : "";
    if (!std::strcmp(name, "single")) {
        Single();
    } else if (!std::strcmp(name, "several")) {
        Several();
    } else if (!std::strcmp(name, "quotes")) {
        Quotes();
    } else {
        std::fprintf(stderr, "Unknown case %s\n", name);
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}
