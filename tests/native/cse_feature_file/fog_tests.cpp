// Checks the line that brings the server's fog to our clients, and the flat fog that other players see.
#include "cse_fog.h"

#include <cassert>
#include <cmath>
#include <string>

using namespace cse::fog;

namespace {
bool Reads(const std::string& line) {
    Fog fog;
    fog.tint = 7;
    const bool read = ParseFogLine(line, fog);
    // All or nothing: a line that is not valid changes nothing, and a valid one leaves no old value.
    assert(read ? WriteFogLine(fog) == line : fog.tint == 7 && fog.density == kMatchedDensity);
    return read;
}

void TestMatchedLine() {
    Fog fog;
    assert(WriteFogLine(fog) == "0 1 200 190 170 500 15 90 15 100");
    fog.locked = true;
    assert(WriteFogLine(fog) == "1 1 200 190 170 500 15 90 15 100");
    fog.hasSunAngle = true;
    fog.sunYaw = -30;
    fog.sunPitch = -90;
    assert(WriteFogLine(fog) == "1 1 200 190 170 500 15 90 15 100 -30 -90");

    Fog read;
    assert(ParseFogLine("1 1 1 2 3 4 5 6 7 8 9 -10", read));
    assert(read.locked && read.kind == Kind::Matched && read.color == (std::array<int, 3>{1, 2, 3}));
    assert(read.density == 4 && read.light == 5 && read.skyColor == 6 && read.skyBrightness == 7 && read.tint == 8);
    assert(read.hasSunAngle && read.sunYaw == 9 && read.sunPitch == -10);
}

void TestFreeLine() {
    Fog fog;
    fog.kind = Kind::Free;
    fog.density = kFreeDensity;
    fog.base = -64;
    assert(WriteFogLine(fog) == "0 2 200 190 170 400 -64 500 300");

    Fog read;
    read.hasSunAngle = true;
    assert(ParseFogLine("0 2 1 2 3 4 -5 6 7", read));
    assert(!read.locked && read.kind == Kind::Free && read.density == 4);
    assert(read.base == -5 && read.falloff == 6 && read.sun == 7 && !read.hasSunAngle);
}

void TestLimits() {
    for (const char* line : {"0 1 0 0 0 0 0 0 0 0 -360 -90", "1 1 255 255 255 10000 20 100 35 100 360 90",
                             "0 2 0 0 0 0 -4096 0 0 -360 -90", "1 2 255 255 255 1000 4096 4096 400 360 90"}) {
        assert(Reads(line));
    }
    for (const char* line : {
             "2 1 200 190 170 500 15 90 15 100",
             "0 0 200 190 170 500 15 90 15 100",
             "0 3 200 190 170 500 15 90 15 100",
             "0 1 256 190 170 500 15 90 15 100",
             "0 1 200 -1 170 500 15 90 15 100",
             "0 1 200 190 256 500 15 90 15 100",
             "0 1 200 190 170 10001 15 90 15 100",
             "0 1 200 190 170 -1 15 90 15 100",
             "0 1 200 190 170 500 21 90 15 100",
             "0 1 200 190 170 500 15 101 15 100",
             "0 1 200 190 170 500 15 90 36 100",
             "0 1 200 190 170 500 15 90 15 101",
             "0 1 200 190 170 500 15 90 15 100 361 0",
             "0 1 200 190 170 500 15 90 15 100 0 -91",
             "0 2 200 190 170 1001 0 500 300",
             "0 2 200 190 170 400 4097 500 300",
             "0 2 200 190 170 400 0 4097 300",
             "0 2 200 190 170 400 0 500 401",
             "0 2 200 190 170 400 0 -1 300",
             "0 2 200 190 170 400 0 500 300 0 91",
         }) {
        assert(!Reads(line));
    }
}

void TestMalformedLines() {
    for (const char* line : {
             "", " ", "0", "0 1", "0 2", "x",
             "0 1 200 190 170 500 15 90 15",               // A value is missing.
             "0 1 200 190 170 500 15 90 15 100 5",         // Half an angle.
             "0 1 200 190 170 500 15 90 15 100 5 5 5",     // One too many.
             "0 2 200 190 170 400 0 500",
             "0 2 200 190 170 400 0 500 300 5",
             "0 2 200 190 170 400 0 500 300 5 5 5",
             " 0 1 200 190 170 500 15 90 15 100",
             "0 1 200 190 170 500 15 90 15 100 ",
             "0 1  200 190 170 500 15 90 15 100",
             "0\t1 200 190 170 500 15 90 15 100",
             "0 1 200 190 170 5e2 15 90 15 100",
             "0 1 200 190 170 500.0 15 90 15 100",
             "0 1 200 190 170 0500 15 90 15 100",
             "0 1 200 190 170 +500 15 90 15 100",
             "0 1 200 190 170 -0 15 90 15 100",
             "0 1 200 190 170 99999999999999999999 15 90 15 100",
             "0 1 200 190 170 500 15 90 15 100\n",
             "0 1 200 190 170 500 15 90 15 100;quit",
         }) {
        assert(!Reads(line));
    }
    assert(!Reads(std::string("0 1 200 190 170 500 15 90 15 100\0", 33)));
}

void TestInvalidFogIsNotWritten() {
    Fog fog;
    fog.density = kMatchedDensityRange.highest + 1;
    assert(WriteFogLine(fog).empty());
    fog = Fog();
    fog.kind = Kind::Free;
    fog.density = kFreeDensityRange.highest + 1;
    assert(WriteFogLine(fog).empty());
    fog = Fog();
    fog.kind = static_cast<Kind>(3);
    assert(WriteFogLine(fog).empty());
    // A value of the other kind is not in the line, so it does not matter.
    fog = Fog();
    fog.sun = -1;
    assert(!WriteFogLine(fog).empty());
}

bool Near(float value, double expected) {
    return std::abs(static_cast<double>(value) - expected) < 1e-9;
}

void TestFlatFog() {
    Fog fog;
    FlatFog flat = ToFlatFog(fog);
    assert(flat.color == fog.color && Near(flat.density, 0.0005));
    fog.kind = Kind::Free;
    fog.color = {200, 191, 254};
    fog.density = 400;
    flat = ToFlatFog(fog);
    // 191 and 254 give 114.6 and 152.4.
    assert(flat.color == (std::array<int, 3>{120, 115, 152}) && Near(flat.density, 0.0006));
    fog.color = {0, 255, 1};
    assert(ToFlatFog(fog).color == (std::array<int, 3>{0, 153, 1}));
}
}

int main() {
    TestMatchedLine();
    TestFreeLine();
    TestLimits();
    TestMalformedLines();
    TestInvalidFogIsNotWritten();
    TestFlatFog();
    return 0;
}
