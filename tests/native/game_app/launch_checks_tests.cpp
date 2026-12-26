#include "launch_checks.h"
#include "test_support.h"

using namespace cse::game_app;

namespace {

struct Situation {
    bool intact = true;
    SteamStatus steam = SteamStatus::Ready;
    bool steamInstalled = true;
    GameDataState data = GameDataState::Valid;
    bool preset = false;
};

// Returns the problem and the probes that ran, in order.
std::pair<Problem, std::string> Check(const Situation& situation) {
    std::string calls;
    const LaunchProbes probes{
        [&] { calls += 'a'; return situation.intact; },
        [&] { calls += 's'; return situation.steam; },
        [&] { calls += 'i'; return situation.steamInstalled; },
        [&] { calls += 'd'; return situation.data; },
    };
    const Problem problem = CheckLaunch(probes, situation.preset);
    return {problem, calls};
}

void Expect(const Situation& situation, Problem problem, const char* calls, const char* message) {
    const auto result = Check(situation);
    Require(result.first == problem && result.second == calls, message);
}

void TestProblems() {
    using State = GameDataState;
    using Steam = SteamStatus;
    Expect({}, Problem::None, "asd", "everything is ready");
    Expect({false}, Problem::AppDamaged, "a", "damaged app");
    Expect({true, Steam::NotRunning}, Problem::SteamNotRunning, "asi", "Steam closed");
    Expect({true, Steam::NotRunning, false}, Problem::NoSteam, "asi", "Steam not installed");
    Expect({true, Steam::NotReady}, Problem::SteamNotReady, "as", "Steam refused the connection");
    Expect({true, Steam::NotOwned}, Problem::NotOwned, "as", "license missing");
    Expect({true, Steam::Unavailable}, Problem::AppDamaged, "as", "Steam library missing from the app");
    Expect({true, Steam::Ready, true, State::Missing}, Problem::GameDataMissing, "asd", "nothing imported");
    Expect({true, Steam::Ready, true, State::Damaged}, Problem::GameDataDamaged, "asd", "damaged data");
}

void TestOrder() {
    using State = GameDataState;
    using Steam = SteamStatus;
    Expect({false, Steam::NotOwned, false, State::Missing}, Problem::AppDamaged, "a", "the app is checked first");
    Expect({true, Steam::NotOwned, true, State::Missing}, Problem::NotOwned, "as", "the license comes before data");
    Expect({true, Steam::NotReady, true, State::Damaged}, Problem::SteamNotReady, "as", "Steam comes before data");
    Expect({true, Steam::Ready, true, State::Missing, true}, Problem::None, "as", "a preset skips only the data check");
    Expect({true, Steam::NotOwned, true, State::Valid, true}, Problem::NotOwned, "as", "a preset keeps the license check");
    Expect({false, Steam::Ready, true, State::Valid, true}, Problem::AppDamaged, "a", "a preset keeps the app check");
}

void TestGames() {
    Require(SelectedGame({}).empty() && SelectedGame({"-game"}).empty(), "no game selected");
    Require(SelectedGame({"-windowed", "-GAME", "Valve", "-game", "cstrike"}) == "valve", "the first game counts");
    const std::vector<std::uint32_t> counterStrike{10};
    const std::vector<std::uint32_t> halfLife{10, 70};
    Require(RequiredApps("") == counterStrike && RequiredApps("cstrike") == counterStrike, "Counter-Strike license");
    Require(RequiredApps("valve") == halfLife, "Half-Life needs both licenses");
}

} // namespace

int main() {
    TestProblems();
    TestOrder();
    TestGames();
#if defined(_WIN32)
    constexpr char OtherLibrary[] = "C:\\Windows\\System32\\version.dll";
#else
    constexpr char OtherLibrary[] = "/usr/lib/libz.1.dylib";
#endif
    Require(QuerySteam("/nonexistent/steam_api", {10}) == SteamStatus::Unavailable, "missing Steam library");
    Require(QuerySteam(OtherLibrary, {10}) == SteamStatus::Unavailable, "library without the Steam API");
    std::puts("PASS: launch checks");
}
