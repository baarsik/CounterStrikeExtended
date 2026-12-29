// Checks how cse_features.json is read: what is a mistake, what is only reported, and where in the file it is.
#include "cse_feature_file.h"

#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

using namespace cse::features;

namespace {
// Every feature of the test table, so that no message names a missing one.
const std::string kAllFeatures =
    R"("features": {"example_smoke": "allow", "example_fog": "allow", "example_radar": "off"})";

std::vector<Message> messages;

bool Read(const std::string& text) {
    return ReadFeatureFile(text, Features(), messages) != nullptr;
}

[[noreturn]] void Fail(const std::string& text) {
    std::fprintf(stderr, "Unexpected result for:\n%.400s\n", text.c_str());
    for (const Message& message : messages) {
        std::fprintf(stderr, "%s %d:%d %s\n", message.mistake ? "mistake" : "note", message.line, message.column,
                     message.text.c_str());
    }
    std::exit(EXIT_FAILURE);
}

bool Has(const Message& message, const std::string& part) {
    return message.text.find(part) != std::string::npos;
}

void RequireClean(const std::string& text) {
    if (!Read(text) || !messages.empty()) {
        Fail(text);
    }
}

// The file is refused with one mistake at this place, whose text contains this part.
void RequireMistake(const std::string& text, int line, int column, const std::string& part) {
    if (Read(text) || messages.size() != 1 || !messages[0].mistake || messages[0].line != line ||
        messages[0].column != column || !Has(messages[0], part)) {
        Fail(text);
    }
}

// The file is used, and one note names this place.
void RequireNote(const std::string& text, int line, int column, const std::string& part) {
    if (!Read(text) || messages.size() != 1 || messages[0].mistake || messages[0].line != line ||
        messages[0].column != column || !Has(messages[0], part)) {
        Fail(text);
    }
}

// A file with this text after the features, on the second line.
std::string File(const std::string& rest) {
    return "{" + kAllFeatures + ",\n" + rest + "}";
}

std::string FogFile(const std::string& values) {
    return File("\"fog\": {" + values + "}");
}

// The column of the first value of FogFile.
constexpr int kFogColumn = 9;

void TestJson() {
    RequireClean("{" + kAllFeatures + "}");
    // Comments, a comma after the last entry, a byte order mark and Windows line ends.
    RequireClean("\xEF\xBB\xBF// Comment\r\n{ /* \"features\": 5 */\r\n" + kAllFeatures + ",\r\n}\r\n// End");
    RequireClean(FogFile(R"("color": [1, 2, 3,],)"));

    RequireMistake("", 1, 1, "not valid JSON");
    RequireMistake("  \n", 1, 1, "not valid JSON");
    RequireMistake("[]", 1, 1, "one object");
    RequireMistake("5", 1, 1, "one object");
    RequireMistake("{\n  \"fog\": {\n    \"show\" \"on\"\n  }\n}", 3, 12, "not valid JSON");
    RequireMistake("{\"fog\": {}", 1, 11, "not valid JSON");
    RequireMistake("{} x", 1, 4, "not valid JSON");
    RequireMistake("{\"fog\": {\"show\": on}}", 1, 18, "not valid JSON");
    RequireMistake("{'fog': {}}", 1, 2, "not valid JSON");
    RequireMistake("{fog: {}}", 1, 2, "not valid JSON");
    // Other extensions of JSON are not allowed.
    for (const char* number : {"0x10", "+5", ".5", "5.", "05", "NaN", "Infinity", "1e999"}) {
        assert(!Read(FogFile(std::string("\"density\": ") + number)) && Has(messages[0], "not valid JSON"));
    }
    assert(!Read("{\"\xFF\": 1}") && !Read(std::string("{}\0", 3)) && !Read(std::string("{\0}", 3)));
}

// A comment before the place must not shift it, and neither must letters of several bytes.
void TestPlaces() {
    RequireNote("\xEF\xBB\xBF{" + kAllFeatures + ",\n/* \xC3\xA9\xE2\x82\xAC */ \"x\": 1}", 2, 10, "\"x\"");
    RequireMistake("{" + kAllFeatures + ",\r\n\r\n\t\"fog\": 5}", 3, 2, "\"fog\" must be an object");
    // Reading in place changes escaped keys. The places behind them stay right.
    RequireNote("{" + kAllFeatures + ",\n\"\\u0078\\n\\n\": 1}", 2, 1, "\"x??\"");
    RequireMistake("{" + kAllFeatures + ",\n\"f\\u006fg\": {\"li\\u0067ht\": 21}}", 2, 14, "\"light\"");
    // On the first line, a byte order mark takes no column, neither in a syntax mistake nor before a key.
    RequireMistake("\xEF\xBB\xBF{x}", 1, 2, "not valid JSON");
    RequireMistake("\xEF\xBB\xBF{\"fog\": 5}", 1, 2, "\"fog\" must be an object");
    // Comments in an old Windows code page end in bytes that look like the start of a longer letter.
    for (const char* lineEnd : {"\n", "\r\n"}) {
        const std::string comments = std::string("// \xE9") + lineEnd + "/* \xF0\xF0 */ // \xC0" + lineEnd;
        RequireMistake(comments + "{\"fog\": 5}", 3, 2, "\"fog\" must be an object");
        RequireMistake(comments + "{\"fog\" 5}", 3, 8, "not valid JSON");
    }
}

void TestLimits() {
    const auto nested = [](int depth) {
        // The file and "x" are the first two levels.
        const std::string open(static_cast<std::size_t>(depth) - 2, '[');
        const std::string close(static_cast<std::size_t>(depth) - 2, ']');
        return "{" + kAllFeatures + ",\n\"x\": {\"y\": " + open + close + "}}";
    };
    RequireNote(nested(8), 2, 1, "\"x\"");
    assert(!Read(nested(9)) && messages.size() == 1 && messages[0].line == 2 && Has(messages[0], "depth"));
    assert(!Read(std::string(10000, '[')));

    std::string text = "{" + kAllFeatures + "}";
    text.resize(64 * 1024, ' ');
    RequireClean(text);
    RequireMistake(text + " ", 1, 1, "larger than 65536 bytes");

    const auto maps = [](int count) {
        std::string entries;
        for (int index = 0; index < count; ++index) {
            entries += "\"map" + std::to_string(index) + "\": {},";
        }
        return File("\"maps\": {" + entries + "}");
    };
    RequireClean(maps(256));
    assert(!Read(maps(257)) && messages.size() == 1 && Has(messages[0], "more than 256"));
    assert(!Read(maps(400)) && messages.size() == 1);
}

void TestRepeatedKeys() {
    RequireMistake(File("\"fog\": {}, \"fog\": {}"), 2, 12, "\"fog\" appears twice");
    RequireMistake(FogFile("\"show\": \"on\", \"show\": \"on\""), 2, kFogColumn + 14, "\"show\" appears twice");
    // The same key in another spelling.
    RequireMistake(FogFile("\"show\": \"on\", \"sh\\u006fw\": \"on\""), 2, kFogColumn + 14, "appears twice");
    RequireMistake("{\"features\": {\"example_smoke\": \"off\", \"example_fog\": \"off\", \"example_radar\": \"off\",\n"
                   "\"example_fog\": \"off\"}}", 2, 1, "\"example_fog\" appears twice");
    // Also in a value that is ignored.
    assert(!Read(File("\"x\": [{\"a\": 1, \"a\": 1}]")));
    RequireMistake(File("\"maps\": {\"cs_italy\": {}, \"cs_italy\": {}}"), 2, 26, "\"cs_italy\" appears twice");
    RequireMistake(File("\"maps\": {\"cs_italy\": {}, \"CS_Italy\": {}}"), 2, 26, "Upper and lower case");
    RequireMistake(File("\"maps\": {\"aim_*\": {}, \"AIM_*\": {}}"), 2, 23, "Upper and lower case");
    // A name and a pattern are different entries, and so are equal keys in different objects.
    RequireClean(File("\"maps\": {\"aim_\": {\"fog\": {\"show\": \"on\"}}, \"aim_*\": {\"fog\": {\"show\": \"on\"}}}"));
}

void TestFeatures() {
    const std::string rest = "\"example_fog\": \"off\", \"example_radar\": \"off\"}}";
    for (const char* mode : {"default", "off", "allow", "require"}) {
        RequireClean("{\"features\": {\"example_smoke\": \"" + std::string(mode) + "\", " + rest);
    }
    for (const char* mode : {"\"on\"", "\"Allow\"", "\"\"", "1", "true", "null", "[]", "{}"}) {
        RequireMistake("{\"features\": {\"example_smoke\": " + std::string(mode) + ", " + rest, 1, 15,
                       "\"example_smoke\" must be \"default\", \"off\", \"allow\" or \"require\"");
    }
    RequireMistake("{\"features\": \"allow\"}", 1, 2, "\"features\" must be an object");
}

void TestUnknownNames() {
    const std::string start = "{\"features\": {\"example_smoke\": \"off\", \"example_fog\": \"off\", "
                              "\"example_radar\": \"off\",\n";
    for (const char* mode : {"default", "off", "allow"}) {
        RequireNote(start + "  \"new_thing\": \"" + mode + "\"}}", 2, 3, "\"new_thing\"");
    }
    RequireMistake(start + "  \"new_thing\": \"require\"}}", 2, 3, "\"new_thing\" is required");
    RequireMistake(start + "  \"new_thing\": 5}}", 2, 3, "\"new_thing\" must be");
    RequireNote(start + "  \"Example_Smoke\": \"off\"}}", 2, 3, "\"Example_Smoke\"");
    RequireMistake(File("\"maps\": {\"a\": {\"features\": {\"new_thing\": \"require\"}}}"), 2, 29, "is required");
    RequireNote(File("\"maps\": {\"a\": {\"features\": {\"new_thing\": \"allow\"}}}"), 2, 29, "\"new_thing\"");

    RequireNote(File("\"featuers\": {}"), 2, 1, "\"featuers\"");
    RequireNote(FogFile("\"colour\": 5"), 2, kFogColumn, "\"colour\"");
    RequireNote(File("\"maps\": {\"a\": {\"maps\": {}}}"), 2, 16, "\"maps\"");

    // Names come from the file, so they must not break the log.
    RequireNote(File("\"\\n%s\\u0000\\\"\": 1"), 2, 1, "\"?%s?\"\"");
    RequireNote(File("\"" + std::string(5000, 'x') + "\": 1"), 2, 1, "\"" + std::string(64, 'x') + "...\"");
}

// Once per server start the caller shows the notes without a line.
void TestMissingFeatures() {
    assert(Read("{\"features\": {\"example_fog\": \"off\"}}") && messages.size() == 2);
    assert(!messages[0].mistake && messages[0].line == 0 && messages[0].column == 0);
    assert(Has(messages[0], "\"example_smoke\": \"default\",") && Has(messages[1], "\"example_radar\": \"default\","));
    assert(Read("{}") && messages.size() == 3);
    // A map entry does not have to name them.
    RequireClean(File("\"maps\": {\"a\": {\"features\": {}}}"));
}

void TestFogWords() {
    for (const char* values : {"\"show\": \"map\"", "\"show\": \"on\"", "\"show\": \"off\"", "\"kind\": \"matched\"",
                               "\"kind\": \"free\""}) {
        RequireClean(FogFile(values));
    }
    for (const char* value : {"\"yes\"", "\"On\"", "true", "1", "null"}) {
        RequireMistake(FogFile("\"show\": " + std::string(value)), 2, kFogColumn, "\"map\", \"off\" or \"on\"");
    }
    RequireMistake(FogFile("\"kind\": \"flat\""), 2, kFogColumn, "\"kind\" must be \"matched\" or \"free\"");
    RequireMistake(FogFile("\"kind\": 1"), 2, kFogColumn, "\"matched\" or \"free\"");
}

void TestFogNumbers() {
    struct Limit {
        const char* name;
        const char* kind;
        int lowest;
        int highest;
    };
    for (const Limit& limit : {Limit{"light", "matched", 0, 20}, Limit{"sky_color", "matched", 0, 100},
                               Limit{"sky_brightness", "matched", 0, 35}, Limit{"tint", "matched", 0, 100},
                               Limit{"base", "free", -4096, 4096}, Limit{"falloff", "free", 0, 4096},
                               Limit{"sun", "free", 0, 400}}) {
        const auto file = [&limit](const std::string& value) {
            return FogFile("\"" + std::string(limit.name) + "\": " + value + ", \"kind\": \"" + limit.kind + "\"");
        };
        RequireClean(file(std::to_string(limit.lowest)));
        RequireClean(file(std::to_string(limit.highest) + ".0"));
        for (const std::string& bad : {std::to_string(limit.lowest - 1), std::to_string(limit.highest + 1),
                                       std::string("0.5"), std::string("1e300"), std::string("99999999999999999999"),
                                       std::string("\"5\""), std::string("true"), std::string("null"),
                                       std::string("[5]")}) {
            RequireMistake(file(bad), 2, kFogColumn, "whole number from " + std::to_string(limit.lowest) + " to " +
                std::to_string(limit.highest));
        }
        // A value of the other kind is reported and ignored, but its limits still count.
        const std::string other = std::string(limit.kind) == "free" ? "matched" : "free";
        const std::string value = "\"" + std::string(limit.name) + "\": ";
        RequireNote(FogFile(value + "5, \"kind\": \"" + other + "\""), 2, kFogColumn,
                    "belongs to " + std::string(limit.kind) + " fog");
        assert(!Read(FogFile(value + "5000, \"kind\": \"" + other + "\"")));
    }
    RequireClean(FogFile("\"kind\": \"free\", \"base\": \"spawns\""));
    RequireMistake(FogFile("\"base\": \"ground\", \"kind\": \"free\""), 2, kFogColumn, "\"spawns\"");
}

void TestDensity() {
    for (const char* value : {"0", "0.000001", "0.0005", "0.01", "1e-2"}) {
        RequireClean(FogFile("\"density\": " + std::string(value)));
    }
    for (const char* value : {"-0.0001", "0.0100001", "0.011", "1", "0.0000005", "\"0.0005\"", "null", "[0.0005]"}) {
        RequireMistake(FogFile("\"density\": " + std::string(value)), 2, kFogColumn, "from 0.000001 to 0.01");
    }
    RequireClean(FogFile("\"density\": 0.001, \"kind\": \"free\""));
    RequireMistake(FogFile("\"density\": 0.0011, \"kind\": \"free\""), 2, kFogColumn, "from 0.000001 to 0.001");
}

void TestFogLists() {
    RequireClean(FogFile("\"color\": [0, 255, 7]"));
    for (const char* value : {"[]", "[1, 2]", "[1, 2, 3, 4]", "[1, 2, 256]", "[-1, 2, 3]", "[1, 2.5, 3]",
                              "[1, \"2\", 3]", "\"1 2 3\"", "{}", "5"}) {
        RequireMistake(FogFile("\"color\": " + std::string(value)), 2, kFogColumn, "3 whole numbers");
    }
    for (const char* kind : {"matched", "free"}) {
        const std::string end = std::string(", \"kind\": \"") + kind + "\"";
        RequireClean(FogFile("\"sun_angle\": [-360, 90]" + end));
        for (const char* value : {"[-361, 0]", "[0, 91]", "[0]", "[0, 0, 0]", "[0, 0.5]", "0"}) {
            RequireMistake(FogFile("\"sun_angle\": " + std::string(value) + end), 2, kFogColumn, "2 whole numbers");
        }
    }
}

// Every entry is checked together with the top of the file, whatever map runs.
void TestMapEntries() {
    RequireClean(File(R"("maps": {"cs_italy": {"fog": {"density": 0.0008}}, "aim_*": {"features":
        {"example_fog": "off"}, "fog": {"show": "off"}}, "*": {}})"));
    const auto entry = [](const std::string& name) { return File("\"maps\": {\"" + name + "\": {}}"); };
    RequireMistake(entry(""), 2, 10, "empty");
    for (const char* name : {"*_italy", "cs_*_x", "aim_**", "**"}) {
        RequireMistake(entry(name), 2, 10, "only at the end");
    }
    RequireMistake(File("\"maps\": []"), 2, 1, "\"maps\" must be an object");
    RequireMistake(File("\"maps\": {\"a\": 5}"), 2, 10, "\"a\" must be an object");
    RequireMistake(File("\"maps\": {\"a\": {\"fog\": {\"show\": \"maybe\"}}}"), 2, 24, "\"show\"");

    const auto combined = [](const std::string& topFog, const std::string& mapFog) {
        return File("\"maps\": {\"a\": {\"fog\": {" + mapFog + "}}}, \"fog\": {" + topFog + "}");
    };
    constexpr int kColumn = 24;
    // The limits follow the kind from the top, even when the top comes later.
    RequireMistake(combined("\"kind\": \"free\"", "\"density\": 0.005"), 2, kColumn, "free fog");
    RequireClean(combined("\"kind\": \"free\"", "\"kind\": \"matched\", \"density\": 0.005"));
    RequireClean(combined("\"kind\": \"free\"", "\"sun\": 5"));
    RequireNote(combined("\"kind\": \"free\"", "\"light\": 5"), 2, kColumn, "matched fog");
    // A density of the top that is too large for the kind of the entry does not reach it.
    RequireClean(combined("\"density\": 0.005", "\"kind\": \"free\""));
}

void TestManyMistakes() {
    assert(!Read(FogFile("\"show\": 1, \"color\": 1, \"x\": 1, \"density\": 1")));
    int mistakes = 0;
    for (const Message& message : messages) {
        mistakes += message.mistake ? 1 : 0;
    }
    assert(messages.size() == 4 && mistakes == 3);

    std::string unknown;
    for (int index = 0; index < 1000; ++index) {
        unknown += "\"x" + std::to_string(index) + "\": 1,";
    }
    assert(Read(File(unknown)) && messages.size() == 32 && Has(messages.back(), "more unknown"));
    // The mistake behind them is not lost.
    assert(!Read(File(unknown + "\"fog\": 1")) && messages.size() == 33 && messages.back().mistake);
}

// The features of the table are written into the file with their descriptions.
void TestDefaultFile() {
    const std::string text = DefaultFeatureFile(Features());
    RequireClean(text);
    for (const char* part : {"\"example_smoke\": \"default\"", "\"example_radar\": \"default\"",
                             "// It shows more", "// Off by default: It shows more", "\"show\": \"map\"",
                             "// Test feature with two versions."}) {
        const bool found = text.find(part) != std::string::npos;
        assert(found == (std::string(part) != "// It shows more"));
    }
    const FeatureTable empty{nullptr, 0};
    assert(ReadFeatureFile(DefaultFeatureFile(empty), empty, messages) != nullptr && messages.empty());
}
}

int main() {
    TestJson();
    TestPlaces();
    TestLimits();
    TestRepeatedKeys();
    TestFeatures();
    TestUnknownNames();
    TestMissingFeatures();
    TestFogWords();
    TestFogNumbers();
    TestDensity();
    TestFogLists();
    TestMapEntries();
    TestManyMistakes();
    TestDefaultFile();
    return 0;
}
