// Checks the feature policy format, the version choice and the client marker.
#include "cse_features.h"

#include <cassert>
#include <cstddef>
#include <string>

using namespace cse::features;

namespace {
constexpr std::size_t kLimit = 255;

void TestSettings() {
    std::string value;
    assert(MakePolicy("", 0, kLimit, value) == PolicyResult::Unset && value.empty());
    assert(MakePolicy("  ", 0, kLimit, value) == PolicyResult::Unset && value.empty());
    assert(MakePolicy("none", 0, kLimit, value) == PolicyResult::Published && value == "1");
    assert(MakePolicy(" pbr:2, hdr:1 ", 0, kLimit, value) == PolicyResult::Published && value == "1,pbr:2,hdr:1");
    for (const char* bad : {"pbr", "pbr:", ":1", "pbr:0", "pbr:256", "pbr:+1", "PBR:1", "a b:1", "pbr:1,",
                            "pbr:1,pbr:2", "none,pbr:1", "a234567890123456:1", "pbr:1\\x", "pbr:1\"", "pbr:1;quit"}) {
        assert(MakePolicy(bad, 0, kLimit, value) == PolicyResult::Invalid && value == "1");
    }
}

void TestRoom() {
    std::string value;
    // "\cse\1,pbr:2" is 12 characters, "\cse\1" is 6.
    assert(MakePolicy("pbr:2", kLimit - 12, kLimit, value) == PolicyResult::Published && value == "1,pbr:2");
    assert(MakePolicy("pbr:2", kLimit - 11, kLimit, value) == PolicyResult::NoRoom && value == "1");
    assert(MakePolicy("pbr:2", kLimit - 5, kLimit, value) == PolicyResult::NoRoom && value.empty());
    assert(MakePolicy("pbr:2", kLimit + 50, kLimit, value) == PolicyResult::NoRoom && value.empty());
}

// A client drops all of serverinfo when its command filter finds one of these words in it.
void TestNamesForClientFilter() {
    std::string value;
    for (const char* blocked : {"rate", "tickrate", "exit_signs", "fast_restart", "essay", "lcd", "volumetric",
                                "cl_fog", "gl_fog", "hud_fog", "m_fog", "r_fog"}) {
        const std::string setting = std::string("fog:1,") + blocked + ":1";
        assert(MakePolicy(setting, 0, kLimit, value) == PolicyResult::Invalid && value == "1");
        // Reading stays tolerant.
        Policy policy;
        assert(ParsePolicy("1," + setting, policy) && OfferedVersion(policy, blocked) == 1);
    }
    // The filter looks for these only where a command can start.
    for (const char* allowed : {"color_fog", "bloom_fog", "cl", "cl2_fog"}) {
        assert(MakePolicy(std::string(allowed) + ":1", 0, kLimit, value) == PolicyResult::Published);
    }
    const FeatureTable table = Features();
    for (std::size_t index = 0; index < table.size; ++index) {
        const std::string setting = std::string(table.data[index].name) + ":1";
        assert(MakePolicy(setting, 0, kLimit, value) == PolicyResult::Published);
    }
}

void TestLongestPolicy() {
    // After "1", an entry of 17 characters and six of 18 make exactly 126.
    std::string setting = "a2345678901234:1";
    for (char last = '0'; last < '6'; ++last) {
        setting += std::string(",a2345678901234") + last + ":1";
    }
    std::string value;
    assert(MakePolicy(setting, 0, kLimit, value) == PolicyResult::Published && value == "1," + setting);
    assert(value.size() == 126 && kMaxPolicyBytes == 126);
    Policy policy;
    assert(ParsePolicy(value, policy) && policy.offers.size() == 7);
    assert(MakePolicy(setting + "0", 0, kLimit, value) == PolicyResult::NoRoom && value == "1");
    assert(!ParsePolicy("1," + setting + "0", policy));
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
    assert(!ParsePolicy("1," + std::string(126, 'a'), policy)); // 128 characters
}

std::string WithoutPolicy(std::string info) {
    RemovePolicyKey(info.data());
    return info.c_str();
}

void TestRemoval() {
    assert(WithoutPolicy("\\cse\\1,pbr:2").empty());
    // Longer keys and equal values stay, on both sides.
    assert(WithoutPolicy("\\cse_x\\5\\name\\cse\\cse\\1\\cse_y\\6") == "\\cse_x\\5\\name\\cse\\cse_y\\6");
    assert(WithoutPolicy("\\cse\\1\\cse_x\\5") == "\\cse_x\\5");
    assert(WithoutPolicy("\\cse_x\\5") == "\\cse_x\\5");
    // An empty value before the real one, a repeated key and no leading separator.
    assert(WithoutPolicy("\\cse\\\\cse\\1").empty());
    assert(WithoutPolicy("\\cse\\1\\a\\2\\cse\\3") == "\\a\\2");
    assert(WithoutPolicy("cse\\1").empty());
    assert(WithoutPolicy("cse\\1\\a\\2") == "\\a\\2");
    assert(WithoutPolicy("a\\2\\cse\\1") == "a\\2");
    // Cut off.
    for (const char* cut : {"", "\\", "cse", "\\cse", "\\a\\", "\\a\\1\\", "\\a\\1\\cse"}) {
        assert(WithoutPolicy(cut) == cut);
    }
    assert(WithoutPolicy("\\cse\\").empty());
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
    TestRoom();
    TestNamesForClientFilter();
    TestLongestPolicy();
    TestPublished();
    TestRemoval();
    TestVersionChoice();
    TestClient();
    return 0;
}
