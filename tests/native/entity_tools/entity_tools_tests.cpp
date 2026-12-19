#include "entity_tools_policy.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace {

using namespace cse::enttools;

int failures = 0;

void Check(bool condition, const char* description) {
    if (!condition) {
        std::fprintf(stderr, "FAIL %s\n", description);
        ++failures;
    }
}

void TestSelectors() {
    Check(ParseSelector("!cross").kind == SelectorKind::Crosshair, "!cross selects the crosshair");
    Check(ParseSelector("!CROSS").kind == SelectorKind::Crosshair, "!cross ignores case");

    const Selector index = ParseSelector("42");
    Check(index.kind == SelectorKind::Index && index.index == 42, "plain number is an edict index");
    Check(ParseSelector("0").kind == SelectorKind::Index, "world index parses");

    const Selector instance = ParseSelector("!12_7");
    Check(instance.kind == SelectorKind::Instance && instance.index == 12 && instance.serial == 7,
        "instance code carries index and serial");

    Check(ParseSelector("!12").kind == SelectorKind::Invalid, "instance code needs a serial");
    Check(ParseSelector("!_7").kind == SelectorKind::Invalid, "instance code needs an index");
    Check(ParseSelector("!12_").kind == SelectorKind::Invalid, "instance code needs serial digits");
    Check(ParseSelector("!12_7x").kind == SelectorKind::Invalid, "instance code rejects trailing text");
    Check(ParseSelector("!a_1").kind == SelectorKind::Invalid, "instance code rejects letters");
    Check(ParseSelector("!").kind == SelectorKind::Invalid, "bare ! is invalid");
    Check(ParseSelector("").kind == SelectorKind::Invalid, "empty selector is invalid");
    Check(ParseSelector(nullptr).kind == SelectorKind::Invalid, "missing selector is invalid");

    // Ten digits could overflow int; such a value is a name pattern, never a wrapped index.
    Check(ParseSelector("9999999999").kind == SelectorKind::Pattern, "overlong number is not an index");
    Check(ParseSelector("!9999999999_1").kind == SelectorKind::Invalid, "overlong instance index is refused");
    Check(ParseSelector("-1").kind == SelectorKind::Pattern, "negative number is not an index");

    const Selector pattern = ParseSelector("func_door*");
    Check(pattern.kind == SelectorKind::Pattern && std::strcmp(pattern.pattern, "func_door*") == 0,
        "other text is a name pattern");

    const std::string longSelector(MAX_ARGUMENT_BYTES, 'a');
    Check(ParseSelector(longSelector.c_str()).kind == SelectorKind::Invalid, "overlong selector is refused");
}

void TestPatterns() {
    Check(MatchPattern("door1", "door1"), "exact name matches");
    Check(MatchPattern("DOOR1", "door1"), "match ignores case");
    Check(!MatchPattern("door", "door1"), "prefix alone does not match");
    Check(MatchPattern("door*", "door1"), "trailing star matches");
    Check(MatchPattern("*door*", "func_door_rotating"), "surrounding stars match");
    Check(MatchPattern("func_?oor", "func_door"), "question mark matches one character");
    Check(!MatchPattern("func_?oor", "func_oor"), "question mark needs a character");
    Check(MatchPattern("*", ""), "star matches empty");
    Check(!MatchPattern("a", ""), "literal does not match empty");
    Check(MatchPattern("a*b*c", "aXXbYYc"), "multiple stars backtrack");
    Check(!MatchPattern("a*b*c", "aXXbYY"), "missing tail fails");
    Check(!MatchPattern(nullptr, "x") && !MatchPattern("x", nullptr), "null inputs do not match");
    Check(MatchPattern("", "") && !MatchPattern("", "a"), "empty pattern matches only empty");
    Check(MatchPattern("a\\*b", "a*b") && !MatchPattern("a\\*b", "aXb"), "escaped star is literal");
    Check(MatchPattern("a\\?", "a?") && !MatchPattern("a\\?", "ab"), "escaped question mark is literal");
    Check(MatchPattern("*\\*", "x*") && !MatchPattern("*\\*", "xy"), "escape after star");

    // A pathological pattern must finish promptly (exponential matchers do not).
    const std::string value(4096, 'a');
    Check(!MatchPattern("*a*a*a*a*a*a*a*a*a*a*b", value.c_str()), "pathological pattern terminates");
}

void TestClassnames() {
    Check(CheckCreatableClassname("weapon_ak47") == ClassnameCheck::Allowed, "weapon class allowed");
    Check(CheckCreatableClassname("info_target") == ClassnameCheck::Allowed, "point class allowed");
    Check(CheckCreatableClassname("light") == ClassnameCheck::Allowed, "class without underscore allowed");
    Check(CheckCreatableClassname("") == ClassnameCheck::Empty, "empty class refused");
    Check(CheckCreatableClassname(nullptr) == ClassnameCheck::Empty, "missing class refused");

    // Game API entry points and mangled C++ symbols are exported too and must never be called as factories.
    Check(CheckCreatableClassname("GiveFnptrsToDll") == ClassnameCheck::BadCharacter, "API entry point refused");
    Check(CheckCreatableClassname("GetEntityAPI2") == ClassnameCheck::BadCharacter, "API table refused");
    Check(CheckCreatableClassname("_ZN11CBaseEntity5SpawnEv") == ClassnameCheck::BadCharacter,
        "mangled symbol refused");
    Check(CheckCreatableClassname("_start") == ClassnameCheck::BadCharacter, "leading underscore refused");
    Check(CheckCreatableClassname("1weapon") == ClassnameCheck::BadCharacter, "leading digit refused");
    Check(CheckCreatableClassname("weapon-ak47") == ClassnameCheck::BadCharacter, "punctuation refused");
    Check(CheckCreatableClassname("weapon ak47") == ClassnameCheck::BadCharacter, "space refused");
    Check(CheckCreatableClassname("../x") == ClassnameCheck::BadCharacter, "path refused");
    Check(CheckCreatableClassname("worldspawn") == ClassnameCheck::Reserved, "worldspawn reserved");
    Check(CheckCreatableClassname("player") == ClassnameCheck::Reserved, "player reserved");

    const std::string longest(MAX_CLASSNAME_BYTES - 1, 'a');
    const std::string tooLong(MAX_CLASSNAME_BYTES, 'a');
    Check(CheckCreatableClassname(longest.c_str()) == ClassnameCheck::Allowed, "longest class allowed");
    Check(CheckCreatableClassname(tooLong.c_str()) == ClassnameCheck::TooLong, "overlong class refused");
}

void TestFireActions() {
    const char* const documented[] = { "health", "gravity", "movetype", "solid", "rendermode", "rendercolor",
        "renderfx", "renderamt", "hullmin", "hullmax", "angles", "rename", "settarget", "setmodel", "set", "touch",
        "use", "movehere", "drop2floor", "moveup", "becomeowner", "becomeenemy", "becomeaiment", "setflag",
        "clearflag", "setspawnflag", "clearspawnflag", "kill", "help" };
    std::size_t count = 0;
    FireActions(&count);
    Check(count == sizeof(documented) / sizeof(documented[0]), "action table size");
    for (const char* name : documented) {
        const FireActionInfo* action = FindFireAction(name);
        Check(action && std::strcmp(action->name, name) == 0, name);
        Check(action && action->minimumValues <= action->maximumValues, "action value bounds ordered");
    }
    Check(FindFireAction("USE") != nullptr, "action lookup ignores case");
    Check(FindFireAction("explode") == nullptr, "unknown action refused");
    Check(FindFireAction("") == nullptr && FindFireAction(nullptr) == nullptr, "empty action refused");

    Check(FindFireAction("touch")->requirement == Requirement::OtherOrCallerPlayer, "touch takes a toucher");
    Check(FindFireAction("use")->requirement == Requirement::OtherOrCallerPlayer, "use takes an activator");
    Check(FindFireAction("becomeowner")->requirement == Requirement::OtherOrCallerPlayer, "become takes an entity");
    Check(FindFireAction("movehere")->requirement == Requirement::CallerPlayer, "movehere needs a player");
    Check(FindFireAction("moveup")->maximumValues == 2, "moveup takes up and forward distances");
    Check(FindFireAction("angles")->minimumValues == 0 && FindFireAction("angles")->maximumValues == 3,
        "angles takes up to three values");
    Check(FindFireAction("set")->minimumValues == 2 && FindFireAction("set")->maximumValues == 2, "set takes 2");
    Check(FindFireAction("rendercolor")->maximumValues == VECTOR_COMPONENTS, "vector actions take 3 values");
}

void TestNumbers() {
    float value = 0.0f;
    Check(ParseNumber("12.5", MAX_COORDINATE, &value) && value == 12.5f, "decimal parses");
    Check(ParseNumber("-3", MAX_COORDINATE, &value) && value == -3.0f, "negative parses");
    Check(!ParseNumber("12x", MAX_COORDINATE, &value), "trailing text refused");
    Check(!ParseNumber("", MAX_COORDINATE, &value), "empty refused");
    Check(!ParseNumber("nan", MAX_COORDINATE, &value), "NaN refused");
    Check(!ParseNumber("inf", MAX_COORDINATE, &value), "infinity refused");
    Check(!ParseNumber("1e300", MAX_COORDINATE, &value), "huge value refused");
    Check(!ParseNumber("16385", MAX_COORDINATE, &value), "value over limit refused");
    Check(ParseNumber("16384", MAX_COORDINATE, &value), "value at limit allowed");

    int integer = 0;
    Check(ParseInteger("5", 0, MAX_RENDER_MODE, &integer) && integer == 5, "integer at bound parses");
    Check(!ParseInteger("6", 0, MAX_RENDER_MODE, &integer), "integer over bound refused");
    Check(!ParseInteger("-1", 0, MAX_RENDER_MODE, &integer), "integer under bound refused");
    Check(!ParseInteger("1.5", 0, MAX_RENDER_MODE, &integer), "fraction refused as integer");
    Check(!ParseInteger("99999999999999999999", 0, MAX_RENDER_MODE, &integer), "overflow refused");

    int bit = 0;
    Check(ParseFlagBit("0", &bit) && bit == 0, "flag bit 0");
    Check(ParseFlagBit("31", &bit) && bit == MAX_FLAG_BIT, "flag bit 31");
    Check(!ParseFlagBit("32", &bit), "flag bit 32 refused");
    Check(!ParseFlagBit("-1", &bit), "negative flag bit refused");
    Check(IsEngineOwnedFlagBit(3) && IsEngineOwnedFlagBit(13) && IsEngineOwnedFlagBit(20) && IsEngineOwnedFlagBit(30),
        "client, bot, proxy and kill flags are engine-owned");
    Check(!IsEngineOwnedFlagBit(0) && !IsEngineOwnedFlagBit(5) && !IsEngineOwnedFlagBit(31),
        "ordinary flags are not engine-owned");
    Check(ChangesEngineOwnedFlags(0, 1 << 30) && ChangesEngineOwnedFlags(1 << 3, 0),
        "setting or clearing an engine-owned flag through any path is a change");
    Check(!ChangesEngineOwnedFlags(1 << 3, (1 << 3) | (1 << 5)), "ordinary flag changes beside engine ones pass");
    Check(IsOperatorOnly(FireAction::Kill) && !IsOperatorOnly(FireAction::Use) && !IsOperatorOnly(FireAction::Set),
        "only kill is limited to the server operator");
}

void TestVectors() {
    float vector[VECTOR_COMPONENTS] = {};
    const char* split[] = { "1", "-2", "3.5" };
    Check(ParseVector(split, 3, MAX_COORDINATE, vector) && vector[0] == 1.0f && vector[1] == -2.0f
            && vector[2] == 3.5f,
        "three arguments form a vector");
    const char* quoted[] = { " 10  20 30 " };
    Check(ParseVector(quoted, 1, MAX_COORDINATE, vector) && vector[0] == 10.0f && vector[2] == 30.0f,
        "one quoted argument forms a vector");
    const char* shortQuoted[] = { "10 20" };
    Check(!ParseVector(shortQuoted, 1, MAX_COORDINATE, vector), "two components refused");
    const char* longQuoted[] = { "1 2 3 4" };
    Check(!ParseVector(longQuoted, 1, MAX_COORDINATE, vector), "four components refused");
    const char* twoArguments[] = { "1", "2" };
    Check(!ParseVector(twoArguments, 2, MAX_COORDINATE, vector), "two arguments refused");
    const char* badComponent[] = { "1", "x", "3" };
    Check(!ParseVector(badComponent, 3, MAX_COORDINATE, vector), "bad component refused");
    const char* colorOver[] = { "255 256 0" };
    Check(!ParseVector(colorOver, 1, MAX_RENDER_CHANNEL, vector), "color channel over 255 refused");
    const std::string overlong(MAX_ARGUMENT_BYTES, '1');
    const char* overlongArgument[] = { overlong.c_str() };
    Check(!ParseVector(overlongArgument, 1, MAX_COORDINATE, vector), "overlong vector text refused");
}

void TestEngineStateRules() {
    // Every movetype SV_Physics simulates for ordinary edicts, and nothing else.
    const int simulated[] = { ENTITY_MOVETYPE_NONE, ENTITY_MOVETYPE_STEP, ENTITY_MOVETYPE_FLY, ENTITY_MOVETYPE_TOSS,
        ENTITY_MOVETYPE_PUSH, ENTITY_MOVETYPE_NOCLIP, ENTITY_MOVETYPE_FLYMISSILE, ENTITY_MOVETYPE_BOUNCE,
        ENTITY_MOVETYPE_BOUNCEMISSILE, ENTITY_MOVETYPE_FOLLOW, ENTITY_MOVETYPE_PUSHSTEP };
    for (int movetype : simulated) {
        Check(IsValidMovetype(movetype, false), "simulated movetype allowed");
    }
    constexpr int MOVETYPE_ANGLENOCLIP = 1;
    constexpr int MOVETYPE_ANGLECLIP = 2;
    Check(!IsValidMovetype(MOVETYPE_ANGLENOCLIP, false) && !IsValidMovetype(MOVETYPE_ANGLECLIP, false),
        "obsolete movetypes refused");
    Check(!IsValidMovetype(ENTITY_MOVETYPE_WALK, false), "walk refused for non-players");
    Check(!IsValidMovetype(-1, false) && !IsValidMovetype(ENTITY_MOVETYPE_PUSHSTEP + 1, false), "out of range refused");
    Check(IsValidMovetype(ENTITY_MOVETYPE_WALK, true) && IsValidMovetype(ENTITY_MOVETYPE_NOCLIP, true),
        "player walk and noclip allowed");
    Check(!IsValidMovetype(ENTITY_MOVETYPE_PUSH, true), "player push refused");

    Check(IsValidSolid(ENTITY_SOLID_NOT, ENTITY_MOVETYPE_NONE, false), "non-solid allowed");
    Check(IsValidSolid(ENTITY_SOLID_BSP, ENTITY_MOVETYPE_PUSH, true), "pushing brush model may be BSP");
    Check(IsValidSolid(ENTITY_SOLID_BSP, ENTITY_MOVETYPE_PUSHSTEP, true), "pushstep brush model may be BSP");
    Check(!IsValidSolid(ENTITY_SOLID_BSP, ENTITY_MOVETYPE_NONE, true), "BSP without push movetype refused");
    Check(!IsValidSolid(ENTITY_SOLID_BSP, ENTITY_MOVETYPE_PUSH, false), "BSP without brush model refused");
    Check(!IsValidSolid(ENTITY_SOLID_BSP + 1, ENTITY_MOVETYPE_NONE, false) && !IsValidSolid(-1, 0, false),
        "out of range solid refused");

    const float mins[] = { -16.0f, -16.0f, 0.0f };
    const float maxs[] = { 16.0f, 16.0f, 72.0f };
    const float flat[] = { 16.0f, 16.0f, 0.0f };
    const float nan[] = { std::nanf(""), 0.0f, 0.0f };
    Check(IsValidHull(mins, maxs), "ordered hull allowed");
    Check(IsValidHull(flat, flat), "zero-size hull allowed");
    Check(!IsValidHull(maxs, mins), "backwards hull refused");
    Check(!IsValidHull(nan, maxs), "NaN hull refused");
}

void TestAuthorization() {
    Check(Authorize(false, Caller::ServerConsole, true) == Access::Disabled, "disabled refuses the console");
    Check(Authorize(false, Caller::ListenHost, true) == Access::Disabled, "disabled refuses the host");
    Check(Authorize(false, Caller::RemoteClient, true) == Access::Disabled, "disabled refuses players");
    Check(Authorize(true, Caller::ServerConsole, false) == Access::Allowed, "console allowed when enabled");
    Check(Authorize(true, Caller::ListenHost, false) == Access::Allowed, "host allowed when enabled");
    Check(Authorize(true, Caller::RemoteClient, false) == Access::Denied, "players need sv_enttools_players");
    Check(Authorize(true, Caller::RemoteClient, true) == Access::Allowed, "players allowed when opted in");
}

void TestCapacityAndOutput() {
    constexpr int maxEdicts = 900;
    Check(HasEdictHeadroom(0, maxEdicts), "empty server has headroom");
    Check(HasEdictHeadroom(maxEdicts - EDICT_CREATE_RESERVE - 1, maxEdicts), "one slot above the reserve");
    Check(!HasEdictHeadroom(maxEdicts - EDICT_CREATE_RESERVE, maxEdicts), "reserve is kept");
    Check(!HasEdictHeadroom(maxEdicts, maxEdicts), "full server refused");

    Check(FitsRemoteOutput(4000, 100), "short text fits");
    Check(!FitsRemoteOutput(REMOTE_OUTPUT_RESERVE + 10, 10), "reserve stays free");
    Check(!FitsRemoteOutput(REMOTE_OUTPUT_RESERVE, 0), "no room at the reserve");
    Check(!FitsRemoteOutput(-1, 0), "overflowed buffer refused");
}

void TestCrosshairScore() {
    const float eye[] = { 0.0f, 0.0f, 0.0f };
    const float forward[] = { 1.0f, 0.0f, 0.0f };
    const float aheadMin[] = { 100.0f, -10.0f, -10.0f };
    const float aheadMax[] = { 120.0f, 10.0f, 10.0f };
    Check(std::fabs(CrossScore(eye, forward, aheadMin, aheadMax) - 1.0f) < 1e-5f, "box straight ahead scores 1");

    const float besideMin[] = { 100.0f, 50.0f, -10.0f };
    const float besideMax[] = { 120.0f, 70.0f, 10.0f };
    const float beside = CrossScore(eye, forward, besideMin, besideMax);
    Check(beside > 0.0f && beside < CROSS_MINIMUM_COSINE, "box off to the side is outside the cone");

    // The nearest point of a wide box counts, not its centre: a wide box mostly ahead scores high.
    const float wideMin[] = { 100.0f, -10.0f, -10.0f };
    const float wideMax[] = { 120.0f, 200.0f, 10.0f };
    Check(CrossScore(eye, forward, wideMin, wideMax) > CROSS_MINIMUM_COSINE, "wide box scored by nearest point");

    const float behindMin[] = { -120.0f, -10.0f, -10.0f };
    const float behindMax[] = { -100.0f, 10.0f, 10.0f };
    Check(CrossScore(eye, forward, behindMin, behindMax) < 0.0f, "box behind scores negative");

    const float aroundMin[] = { -50.0f, -50.0f, -50.0f };
    const float aroundMax[] = { 50.0f, 50.0f, 50.0f };
    Check(CrossScore(eye, forward, aroundMin, aroundMax) == 0.0f, "box around the eye never wins");
}

void TestDefaultTargetname() {
    char name[64];
    DefaultTargetname("Pl4yer One", 3, 120, name, sizeof(name));
    Check(std::strcmp(name, "pl_yer_one_3_e120") == 0, "default name lowercases and replaces non-letters");
    DefaultTargetname("", 0, 7, name, sizeof(name));
    Check(std::strcmp(name, "_0_e7") == 0, "empty caller name");
    DefaultTargetname(nullptr, 1, 2, name, sizeof(name));
    Check(std::strcmp(name, "_1_e2") == 0, "missing caller name");
    char tiny[6];
    DefaultTargetname("abcdef", 1, 2, tiny, sizeof(tiny));
    Check(std::strlen(tiny) == sizeof(tiny) - 1, "default name bounded");
}

void TestSanitizing() {
    char output[64];
    SanitizeForCommandLine("door1", output, sizeof(output));
    Check(std::strcmp(output, "door1") == 0, "ordinary name kept");
    SanitizeForCommandLine("x\";quit;\"", output, sizeof(output));
    Check(std::strcmp(output, "x__quit__") == 0, "quotes and separators neutralised");
    SanitizeForCommandLine("a\nb\rc\\d", output, sizeof(output));
    Check(std::strcmp(output, "a_b_c_d") == 0, "line breaks and escapes neutralised");
    SanitizeForCommandLine(nullptr, output, sizeof(output));
    Check(output[0] == '\0', "missing text becomes empty");
    char tiny[4];
    SanitizeForCommandLine("abcdef", tiny, sizeof(tiny));
    Check(std::strcmp(tiny, "abc") == 0, "output bounded and terminated");
}

}

int main() {
    TestSelectors();
    TestPatterns();
    TestClassnames();
    TestFireActions();
    TestNumbers();
    TestVectors();
    TestEngineStateRules();
    TestAuthorization();
    TestCapacityAndOutput();
    TestCrosshairScore();
    TestDefaultTargetname();
    TestSanitizing();
    if (failures) {
        std::fprintf(stderr, "%d entity tool policy checks failed\n", failures);
        return EXIT_FAILURE;
    }
    std::puts("PASS entity tool selectors, patterns, class names, actions, values, engine rules, access and naming");
    return EXIT_SUCCESS;
}
