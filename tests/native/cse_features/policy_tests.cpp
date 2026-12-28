// Checks the feature policy format, the version choice, the client marker and the real feature table.
#include "cse_features.h"

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <set>
#include <string>
#include <vector>

using namespace cse::features;

namespace {
constexpr char kFogLine[] = "1 1 200 190 170 500 15 90 15 100";
// The longest fog line that the format allows.
constexpr char kLongestFogLine[] = "1 1 255 255 255 10000 20 100 35 100 -360 -90";
constexpr std::size_t kUserinfoBytes = 256;

Policy Read(const std::string& text) {
    Policy policy;
    assert(ParsePolicy(text, policy));
    return policy;
}

void TestReading() {
    Policy policy = Read("1,1!1");
    assert(policy.level == 1 && policy.choices.size() == 2);
    assert(ChoiceOf(policy, 1).version == 1 && !ChoiceOf(policy, 1).required);
    assert(ChoiceOf(policy, 2).version == 1 && ChoiceOf(policy, 2).required);
    // Outside the policy everything is off.
    for (const int number : {-1, 0, 3, 1000}) {
        assert(ChoiceOf(policy, number).version == 0 && !ChoiceOf(policy, number).required);
    }

    policy = Read("1,0!2");
    assert(ChoiceOf(policy, 1).version == 0 && ChoiceOf(policy, 2).version == 2 && ChoiceOf(policy, 2).required);
    policy = Read("1");
    assert(policy.choices.empty() && !AllowsAnything(policy));
    // A newer server.
    assert(Read("255,9").level == 255 && AllowsAnything(Read("7,9")));
}

void TestInvalidPolicies() {
    for (const char* bad : {"", "0", "x", "256", "01", "-1", "+1", " 1", "1 ", "1,", ",1", "1,x", "1,1,1", "1,!",
                            "1,1!", "1,!!1", "1,!0", "1,!01", "1,0", "1,10", "1, 1", "1,1 ", "1!1", "1,1\n", "1,pbr:2",
                            "1,\\1", "1,1\"", "1,:", "1,/1"}) {
        Policy policy;
        policy.level = 5;
        policy.choices.push_back({1, true});
        assert(!ParsePolicy(bad, policy) && policy.level == 0 && policy.choices.empty());
    }
    Policy policy;
    assert(!ParsePolicy(std::string("1,1\0", 4), policy));
    const std::string longest = "1," + std::string(kMaxPolicyBytes - 2, '1');
    assert(ParsePolicy(longest, policy) && !ParsePolicy(longest + "1", policy));
}

void TestWriting() {
    for (const char* text : {"1", "1,1", "1,9", "1,1!1", "1,0!2", "1,!1", "1,001", "7,1", "255,!9!9"}) {
        assert(WritePolicy(Read(text)) == text);
    }
    // Zeros at the end are left out, and what is off cannot be required.
    assert(WritePolicy({1, {{0, false}, {0, false}}}) == "1");
    assert(WritePolicy({1, {{1, false}, {0, true}, {0, false}}}) == "1,1");
    // Values that the format cannot carry are off.
    assert(WritePolicy({1, {{10, true}, {-1, true}, {2, false}}}) == "1,002");
    assert(!AllowsAnything({1, {{10, true}}}));
    assert(WritePolicy({}) == "1");
}

void TestPlayerCommand() {
    assert(PolicyCommand(Read("1,1!1"), kFogLine) == "cse_features \"1,1!1\" \"1 1 200 190 170 500 15 90 15 100\"\n");
    assert(PolicyCommand(Read("1,1"), "") == "cse_features \"1,1\"\n");
    // Fog for everybody without any feature.
    assert(PolicyCommand(Read("1"), kFogLine) == "cse_features \"1\" \"1 1 200 190 170 500 15 90 15 100\"\n");
    assert(PolicyCommand(Read("1"), "").empty() && PolicyCommand({}, "").empty());
    Policy longest;
    assert(ParsePolicy("1," + std::string(kMaxPolicyBytes - 2, '1'), longest));
    assert(PolicyCommand(longest, kLongestFogLine).size() < 512);
}

void TestHltvCommand() {
    HltvCommand command = HltvServerinfoCommand("\\*gamedir\\cstrike", Read("1,1!1"), kFogLine);
    assert(command.text == "fullserverinfo \"\\*gamedir\\cstrike\\cse\\1,1!1"
                           "\\csefog\\1 1 200 190 170 500 15 90 15 100\"\n");
    assert(!command.withoutFog && !command.withoutPolicy);
    assert(HltvServerinfoCommand("", Read("1,1"), "").text == "fullserverinfo \"\\cse\\1,1\"\n");
    assert(HltvServerinfoCommand("", Read("1"), kFogLine).text ==
           "fullserverinfo \"\\cse\\1\\csefog\\1 1 200 190 170 500 15 90 15 100\"\n");
    command = HltvServerinfoCommand("\\a\\1", Read("1"), "");
    assert(command.text.empty() && !command.withoutFog && !command.withoutPolicy);
}

// Serverinfo with one key, of this length.
std::string Serverinfo(std::size_t bytes) {
    return "\\a\\" + std::string(bytes - 3, 'x');
}

void TestHltvRoom() {
    constexpr std::size_t kRoom = 215;
    assert(kMaxHltvServerinfoBytes == kRoom);
    const Policy policy = Read("1,1!1");
    const std::string policyPair = "\\cse\\1,1!1";
    const std::string fogPair = std::string("\\csefog\\") + kFogLine;

    HltvCommand command =
        HltvServerinfoCommand(Serverinfo(kRoom - policyPair.size() - fogPair.size()), policy, kFogLine);
    assert(command.text.size() == kRoom + std::string("fullserverinfo \"\"\n").size());
    assert(!command.withoutFog && !command.withoutPolicy);
    // The fog line goes first.
    command = HltvServerinfoCommand(Serverinfo(kRoom - policyPair.size() - fogPair.size() + 1), policy, kFogLine);
    assert(command.withoutFog && !command.withoutPolicy);
    assert(command.text.find(policyPair) != std::string::npos && command.text.find("csefog") == std::string::npos);
    command = HltvServerinfoCommand(Serverinfo(kRoom - policyPair.size()), policy, kFogLine);
    assert(command.withoutFog && !command.withoutPolicy && !command.text.empty());
    // Then the policy, and nothing is left to send.
    command = HltvServerinfoCommand(Serverinfo(kRoom - policyPair.size() + 1), policy, kFogLine);
    assert(command.withoutFog && command.withoutPolicy && command.text.empty());
    command = HltvServerinfoCommand(Serverinfo(kRoom - policyPair.size() + 1), policy, "");
    assert(!command.withoutFog && command.withoutPolicy && command.text.empty());
    // A policy that allows nothing is only there for the fog line.
    command = HltvServerinfoCommand(Serverinfo(kRoom - 10), Read("1"), kFogLine);
    assert(command.withoutFog && !command.withoutPolicy && command.text.empty());

    // A proxy stores values of up to 127 characters.
    command = HltvServerinfoCommand("", Read("1," + std::string(124, '1')), "");
    assert(!command.withoutPolicy && !command.text.empty());
    command = HltvServerinfoCommand("", Read("1," + std::string(125, '1')), "");
    assert(command.withoutPolicy && command.text.empty());
}

// An owner may have set the keys by hand.
void TestHltvReplacesKeys() {
    const auto others = [](const std::string& info) {
        const std::string command = HltvServerinfoCommand(info, Read("1,1"), kFogLine).text;
        const std::string start = "fullserverinfo \"";
        const std::string end = std::string("\\cse\\1,1\\csefog\\") + kFogLine + "\"\n";
        assert(command.compare(0, start.size(), start) == 0);
        assert(command.compare(command.size() - end.size(), end.size(), end) == 0);
        return command.substr(start.size(), command.size() - start.size() - end.size());
    };
    assert(others("\\cse\\1,9").empty() && others("\\csefog\\x\\cse\\1").empty());
    // Longer keys and equal values stay, on both sides.
    assert(others("\\cse_x\\5\\name\\cse\\cse\\1\\csefog2\\6") == "\\cse_x\\5\\name\\cse\\csefog2\\6");
    assert(others("\\cse\\1\\cse_x\\csefog") == "\\cse_x\\csefog");
    // An empty value, a repeated key and no leading separator.
    assert(others("\\cse\\\\cse\\1").empty());
    assert(others("\\cse\\1\\a\\2\\cse\\3") == "\\a\\2");
    assert(others("cse\\1\\a\\2") == "\\a\\2");
    assert(others("a\\2\\cse\\1") == "\\a\\2");
    // Cut off: a last key without a value would take ours as its value.
    assert(others("").empty() && others("\\").empty() && others("\\a").empty());
    assert(others("\\a\\") == "\\a\\" && others("\\a\\1\\") == "\\a\\1");
}

void TestVersionChoice() {
    const Feature feature{2, "test", 2, 4, false, false, true, "", ""};
    const auto allowed = [&](const char* text, bool hltv) {
        return AllowedVersion(feature, Read(text), hltv);
    };
    assert(allowed("1,03", false) == 3 && allowed("1,0!9", false) == 4);
    assert(allowed("1,01", false) == 0 && allowed("1,3", false) == 0 && allowed("1", false) == 0);
    assert(AllowedVersion(feature, {}, false) == 0);
    assert(allowed("1,03", true) == 0);
    Feature watched = feature;
    watched.hltv = true;
    assert(AllowedVersion(watched, Read("1,03"), true) == 3);
}

void TestClientLevel() {
    assert(ClientLevel("1") == 1 && ClientLevel("9") == 1 && ClientLevel("") == 0 && ClientLevel("1x") == 0);
    assert(ClientLevel("0") == 0 && ClientLevel("-1") == 0 && ClientLevel("99999999999999999999") == 1);
    assert(FormsVersion(0) == 0 && FormsVersion(1) == 2);
    assert(FormsVersion(-1) == 0 && FormsVersion(9) == 2);
}

// Settings with this many bytes. "stuff" is the largest one.
std::string Userinfo(std::size_t bytes) {
    const std::string start = "\\name\\Player\\model\\gign\\_pw\\secret\\other\\0123456789\\stuff\\";
    return start + std::string(bytes - start.size(), 'x');
}

void TestMarkerRoom() {
    using Keys = std::vector<std::string>;
    Keys removed{"old"};
    std::string info;
    assert(FitClientMarker(info, kUserinfoBytes, removed) && info == "\\*cse\\1" && removed.empty());

    // The marker needs 7 bytes, and one is for the final zero.
    info = Userinfo(248);
    assert(FitClientMarker(info, kUserinfoBytes, removed) && removed.empty());
    assert(info == Userinfo(248) + "\\*cse\\1" && info.size() == 255);
    info = Userinfo(249);
    assert(FitClientMarker(info, kUserinfoBytes, removed) && removed == Keys{"stuff"});
    assert(info == "\\name\\Player\\model\\gign\\_pw\\secret\\other\\0123456789\\*cse\\1");
    // One after another, the largest first.
    info = Userinfo(249);
    assert(FitClientMarker(info, 45, removed) && removed == (Keys{"stuff", "other"}));
    assert(info == "\\name\\Player\\model\\gign\\_pw\\secret\\*cse\\1");
}

void TestMarkerKeepsNeededSettings() {
    std::vector<std::string> removed;
    std::string needed;
    for (const char* key : {"name", "model", "topcolor", "bottomcolor", "rate", "cl_updaterate", "cl_lw", "cl_lc",
                            "cl_dlmax", "password", "_cl_autowepswitch", "*hltv"}) {
        needed += std::string("\\") + key + "\\123456789";
    }
    assert(needed.size() < 249);
    std::string info = needed + "\\a\\1";
    assert(FitClientMarker(info, needed.size() + 8, removed));
    assert(info == needed + "\\*cse\\1" && removed == std::vector<std::string>{"a"});
    // Impossible: the settings stay complete, with the optional one.
    info = needed + "\\a\\1";
    removed = {"old"};
    assert(!FitClientMarker(info, needed.size() + 7, removed) && info == needed + "\\a\\1" && removed.empty());
    assert(!FitClientMarker(info, 0, removed) && info == needed + "\\a\\1");
}

void TestMarkerInOddSettings() {
    std::vector<std::string> removed;
    // A wrong marker is replaced, and not named as removed.
    std::string info = "\\*cse\\0\\a\\1\\*cse\\9";
    assert(FitClientMarker(info, kUserinfoBytes, removed) && info == "\\a\\1\\*cse\\1" && removed.empty());
    info = "a\\1";
    assert(FitClientMarker(info, kUserinfoBytes, removed) && info == "\\a\\1\\*cse\\1");
    info = "\\a\\";
    assert(FitClientMarker(info, kUserinfoBytes, removed) && info == "\\a\\\\*cse\\1");
    // A last key without a value would take the marker as its value.
    info = "\\a\\1\\b";
    assert(!FitClientMarker(info, kUserinfoBytes, removed) && info == "\\a\\1\\b");
}

void TestJoinRefusal() {
    assert(JoinRefusal("1", "") == nullptr && JoinRefusal("1", "2") == nullptr && JoinRefusal("7", "") == nullptr);
    const std::string stock = JoinRefusal("", "");
    const std::string older = JoinRefusal("", "2");
    assert(stock.find("requires CounterStrikeExtended") != std::string::npos);
    assert(older.find("requires a newer CounterStrikeExtended") != std::string::npos);
    assert(JoinRefusal("0", "") == stock && JoinRefusal("x", "2") == older);
    for (const std::string& text : {stock, older}) {
        // The game library's buffer, and a word that clients block.
        assert(text.size() <= 127 && text.find("volume") == std::string::npos);
    }
}

// The rules for the real features.
void TestFeatureTable() {
    const FeatureTable table = Features();
    std::set<int> numbers;
    std::set<std::string_view> names;
    for (std::size_t index = 0; index < table.size; ++index) {
        const Feature& feature = table.data[index];
        // An HLTV proxy has room for so many.
        assert(feature.number >= 1 && feature.number <= 60 && numbers.insert(feature.number).second);
        assert(!feature.name.empty() && names.insert(feature.name).second);
        assert(std::all_of(feature.name.begin(), feature.name.end(), [](char letter) {
            return (letter >= 'a' && letter <= 'z') || (letter >= '0' && letter <= '9') || letter == '_';
        }));
        assert(feature.minVersion >= 1 && feature.minVersion <= feature.maxVersion &&
               feature.maxVersion <= kMaxVersion);
        assert(!feature.summary.empty() && feature.allowedByDefault == feature.reason.empty());
    }
}
}

int main() {
    TestReading();
    TestInvalidPolicies();
    TestWriting();
    TestPlayerCommand();
    TestHltvCommand();
    TestHltvRoom();
    TestHltvReplacesKeys();
    TestVersionChoice();
    TestClientLevel();
    TestMarkerRoom();
    TestMarkerKeepsNeededSettings();
    TestMarkerInOddSettings();
    TestJoinRefusal();
    TestFeatureTable();
    return 0;
}
