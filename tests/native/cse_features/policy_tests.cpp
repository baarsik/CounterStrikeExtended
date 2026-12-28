// Checks the feature policy format, the version choice and the client marker.
#include "cse_features.h"

#include <cassert>
#include <cstddef>
#include <string>

using namespace cse::features;

namespace {
// The longest list for HLTV: after "1", an entry of 17 characters and six of 18 make exactly 126.
std::string LongestHltvSetting() {
    std::string setting = "a2345678901234:1";
    for (char last = '0'; last < '6'; ++last) {
        setting += std::string(",a2345678901234") + last + ":1";
    }
    return setting;
}

void TestSettings() {
    std::string policy = "old";
    assert(MakePolicy("", policy) == PolicyResult::Unset && policy.empty());
    assert(MakePolicy("  ", policy) == PolicyResult::Unset && policy.empty());
    assert(MakePolicy("none", policy) == PolicyResult::Valid && policy == "1");
    assert(MakePolicy(" pbr:2, hdr:1 ", policy) == PolicyResult::Valid && policy == "1,pbr:2,hdr:1");
    for (const char* bad : {"pbr", "pbr:", ":1", "pbr:0", "pbr:256", "pbr:+1", "PBR:1", "a b:1", "pbr:1,",
                            "pbr:1,pbr:2", "none,pbr:1", "a234567890123456:1", "pbr:1\\x", "pbr:1\"", "pbr:1;quit"}) {
        assert(MakePolicy(bad, policy) == PolicyResult::Invalid && policy == "1");
    }
}

// A client drops all of serverinfo when its command filter finds one of these words in it.
void TestNamesForClientFilter() {
    std::string policy;
    for (const char* blocked : {"rate", "tickrate", "exit_signs", "fast_restart", "essay", "lcd", "volumetric",
                                "cl_fog", "gl_fog", "hud_fog", "m_fog", "r_fog"}) {
        const std::string setting = std::string("fog:1,") + blocked + ":1";
        assert(MakePolicy(setting, policy) == PolicyResult::Invalid && policy == "1");
        // Reading stays tolerant.
        Policy parsed;
        assert(ParsePolicy("1," + setting, parsed) && OfferedVersion(parsed, blocked) == 1);
    }
    // The filter looks for these only where a command can start.
    for (const char* allowed : {"color_fog", "bloom_fog", "cl", "cl2_fog"}) {
        assert(MakePolicy(std::string(allowed) + ":1", policy) == PolicyResult::Valid);
    }
    const FeatureTable table = Features();
    for (std::size_t index = 0; index < table.size; ++index) {
        assert(MakePolicy(std::string(table.data[index].name) + ":1", policy) == PolicyResult::Valid);
    }
}

void TestLongestPolicy() {
    // After "1,", an entry of 10 characters and 52 of 9 make exactly 480.
    std::string setting = "last_nam:1";
    for (int index = 100; index < 152; ++index) {
        setting += ",fogs" + std::to_string(index).substr(1) + ":1";
    }
    std::string policy;
    assert(MakePolicy(setting, policy) == PolicyResult::Valid && policy == "1," + setting);
    assert(policy.size() == 480 && kMaxPolicyBytes == 480);
    Policy parsed;
    assert(ParsePolicy(policy, parsed) && parsed.offers.size() == 53);
    assert(MakePolicy(setting + "0", policy) == PolicyResult::TooLong && policy == "1");
    assert(!ParsePolicy("1," + setting + "0", parsed));
}

void TestCommands() {
    assert(PolicyCommand("1,pbr:2") == "cse_features \"1,pbr:2\"\n");
    assert(PolicyCommand(std::string(kMaxPolicyBytes, 'x')).size() < 512);
    assert(HltvServerinfoCommand("\\*gamedir\\cstrike", "1,pbr:2") ==
           "fullserverinfo \"\\*gamedir\\cstrike\\cse\\1,pbr:2\"\n");
    assert(HltvServerinfoCommand("", "1") == "fullserverinfo \"\\cse\\1\"\n");
}

void TestHltvRoom() {
    // "\cse\1,pbr:2" is 12 characters.
    assert(!HltvServerinfoCommand("\\a\\" + std::string(200, 'x'), "1,pbr:2").empty());
    assert(HltvServerinfoCommand("\\a\\" + std::string(201, 'x'), "1,pbr:2").empty());
    const std::string longest = "1," + LongestHltvSetting();
    assert(longest.size() == 126 && !HltvServerinfoCommand("\\a\\1", longest).empty());
    assert(HltvServerinfoCommand("\\a\\1", longest + "0").empty());
}

// An owner may have set the key by hand.
void TestHltvReplacesKey() {
    const auto others = [](const std::string& info) {
        const std::string command = HltvServerinfoCommand(info, "1");
        const std::string start = "fullserverinfo \"";
        const std::string end = "\\cse\\1\"\n";
        assert(command.compare(0, start.size(), start) == 0);
        assert(command.compare(command.size() - end.size(), end.size(), end) == 0);
        return command.substr(start.size(), command.size() - start.size() - end.size());
    };
    assert(others("\\cse\\1,pbr:2").empty());
    // Longer keys and equal values stay, on both sides.
    assert(others("\\cse_x\\5\\name\\cse\\cse\\1\\cse_y\\6") == "\\cse_x\\5\\name\\cse\\cse_y\\6");
    assert(others("\\cse\\1\\cse_x\\5") == "\\cse_x\\5");
    // An empty value, a repeated key and no leading separator.
    assert(others("\\cse\\\\cse\\1").empty());
    assert(others("\\cse\\1\\a\\2\\cse\\3") == "\\a\\2");
    assert(others("cse\\1\\a\\2") == "\\a\\2");
    assert(others("a\\2\\cse\\1") == "a\\2");
    // Cut off.
    for (const char* cut : {"", "\\", "\\a", "\\a\\", "\\a\\1\\"}) {
        assert(others(cut) == cut);
    }
}

void TestPublished() {
    Policy policy;
    assert(ParsePolicy("1,pbr:2,unknown_9:255", policy) && policy.level == 1);
    assert(OfferedVersion(policy, "pbr") == 2 && OfferedVersion(policy, "unknown_9") == 255);
    assert(OfferedVersion(policy, "pb") == 0);
    assert(ParsePolicy("7,pbr:2", policy) && policy.level == 7); // A newer server.
    assert(ParsePolicy("1", policy) && policy.offers.empty());
    for (const char* bad : {"", "0", "x", "pbr:2", "1,", "1,pbr", "1 ,pbr:2", "256", "1,pbr:1,pbr:2", "1, pbr:2"}) {
        assert(!ParsePolicy(bad, policy) && policy.level == 0 && policy.offers.empty());
    }
}

void TestVersionChoice() {
    const Feature feature{"pbr", 2, 4, false, ""};
    const auto allowed = [&](const char* text, bool hltv) {
        Policy offered;
        ParsePolicy(text, offered);
        return AllowedVersion(feature, offered, hltv);
    };
    assert(allowed("1,pbr:3", false) == 3 && allowed("1,pbr:9", false) == 4);
    assert(allowed("1,pbr:1", false) == 0 && allowed("1", false) == 0 && allowed("", false) == 0);
    assert(allowed("1,pbr:3", true) == 0);
    const Feature watched{"pbr", 2, 4, true, ""};
    Policy offered;
    assert(ParsePolicy("1,pbr:3", offered) && AllowedVersion(watched, offered, true) == 3);
}

void TestClient() {
    assert(ClientLevel("1") == 1 && ClientLevel("9") == 1 && ClientLevel("") == 0 && ClientLevel("1x") == 0);
    assert(ClientLevel("0") == 0 && ClientLevel("-1") == 0 && ClientLevel("99999999999999999999") == 1);
    assert(FormsVersion(0) == 0 && FormsVersion(1) == 2);
    assert(FormsVersion(-1) == 0 && FormsVersion(9) == 2);
    assert(CanAddClientMarker(248, 256) && !CanAddClientMarker(249, 256) && !CanAddClientMarker(0, 0));
}
}

int main() {
    TestSettings();
    TestNamesForClientFilter();
    TestLongestPolicy();
    TestCommands();
    TestHltvRoom();
    TestHltvReplacesKey();
    TestPublished();
    TestVersionChoice();
    TestClient();
    return 0;
}
