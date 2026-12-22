#include "browser_policy.h"

#include <cstdio>
#include <cstdlib>

using namespace cse::browser;

static void Require(bool value, const char* message) {
    if (!value) {
        std::fprintf(stderr, "browser_policy_failure=%s\n", message);
        std::exit(EXIT_FAILURE);
    }
}

static void TestPopupLimit() {
    Require(MayOpenPopup(0), "a page may open a popup when it loads");
    Require(MayOpenPopup(MaximumLivePopups - 1), "the last popup within the limit opens");
    Require(!MayOpenPopup(MaximumLivePopups), "a popup at the limit is refused");
    Require(!MayOpenPopup(MaximumLivePopups + 1), "a popup past the limit is refused");
}

static void TestFileHosts() {
    Require(FileUrlHost("file://server/share/a.png") == "server", "a share URL names its host");
    Require(FileUrlHost("file://server") == "server", "a host without a path is found");
    Require(FileUrlHost("file://server?query") == "server", "a query ends the host");
    Require(FileUrlHost("file:///C:/game/cstrike/motd.html").empty(), "a local drive path has no host");
    Require(FileUrlHost("file:///Users/name/game/motd.html").empty(), "a local POSIX path has no host");
    Require(FileUrlHost("https://server/file://other/").empty(), "a web address is not a file URL");
    Require(FileUrlHost("").empty() && FileUrlHost("file:").empty(), "short text has no host");
}

static void TestResourceRule() {
    Require(MayLoadUrl("https://example.com/image.png", ""), "web resources load");
    Require(MayLoadUrl("file:///C:/game/cstrike/image.png", ""), "local files keep loading");
    Require(MayLoadUrl("about:blank", "") && MayLoadUrl("data:text/plain,a", ""), "hostless schemes load");
    Require(!MayLoadUrl("file://attacker.example/share/a.png", ""), "a page cannot reach a remote share");
    Require(MayLoadUrl("file://server/games/cstrike/image.png", "server"), "a game on a share loads its own files");
    Require(!MayLoadUrl("file://attacker.example/a.png", "server"), "another share stays refused for that game");
    Require(!MayLoadUrl("file://server.attacker.example/a.png", "server"), "a longer host name does not match");
}

static void TestPopupTitles() {
    Require(PopupWindowTitle("example.com", "Rules") == "example.com - Rules", "the caption starts with the host");
    Require(PopupWindowTitle("example.com", "") == "example.com", "a page without a title shows its host");
    Require(PopupWindowTitle("", "Rules") == "CounterStrikeExtended - Rules", "a hostless page is named by the game");
    Require(PopupWindowTitle("attacker.example", "steampowered.com - Sign in") ==
            "attacker.example - steampowered.com - Sign in", "a title cannot replace the host");
}

int main() {
    TestPopupLimit();
    TestFileHosts();
    TestResourceRule();
    TestPopupTitles();
    std::puts("Browser policy checks passed");
    return 0;
}
