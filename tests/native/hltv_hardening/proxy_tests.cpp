#include "fakes.h"

#include "HLTV/common/random.h"

#include <climits>

namespace {

const NetAddress Peer = MakeAddress(40);
const NetAddress Other = MakeAddress(41);

int RepliesTo(const ProxyFixture& fixture, NetAddress address) {
    int count = 0;
    for (const auto* list : {&fixture.network.socketObject.replies, &fixture.network.socketObject.sent}) {
        for (const SentPacket& packet : *list) {
            count += packet.to == address.ToString() ? 1 : 0;
        }
    }
    return count;
}

void Advance(ProxyFixture& fixture, double seconds) {
    fixture.system.time += seconds;
    fixture.proxy.RunFrame(fixture.system.time);
}

void Chat() {
    ProxyFixture fixture;
    std::snprintf(fixture.proxy.adminPassword, sizeof(fixture.proxy.adminPassword), "secret");
    ProxyClient* commentator = fixture.AddClient(Peer, "\\name\\host\\*hltv\\3\\password\\secret");
    ProxyClient* viewer = fixture.AddClient(Other);
    viewer->state = BaseClient::CLIENT_RUNNING;
    fixture.Command(commentator, "say");
    Require(viewer->clientChannel.reliableStream.CurrentSize() == 0, "an empty chat line is ignored");
    fixture.Command(commentator, "say hello");
    Require(viewer->clientChannel.reliableStream.CurrentSize() > 0, "commentator text is broadcast");
}

void DirectorPath() {
    ProxyFixture fixture;
    for (const std::string& directory : {std::string("../../evil"), std::string(".."), std::string("."),
        std::string(""), std::string("a/b"), std::string("a\\b"), std::string("c:"), std::string("/tmp"),
        std::string(4090, 'g')}) {
        fixture.world.gameDirectory = directory;
        fixture.proxy.m_Director = nullptr;
        fixture.system.requestedLibraries.clear();
        fixture.proxy.CheckDirectorModule();
        Require(fixture.system.requestedLibraries.empty(), "a server cannot choose a library outside the game folder");
        Require(fixture.proxy.m_Director == &fixture.proxy.m_DefaultDirector, "the internal director is used instead");
    }
    for (const char* directory : {"cstrike", "czero", "my_mod-1.6"}) {
        fixture.world.gameDirectory = directory;
        fixture.proxy.m_Director = nullptr;
        fixture.system.requestedLibraries.clear();
        fixture.proxy.CheckDirectorModule();
        Require(fixture.system.requestedLibraries == std::vector<std::string>({std::string(directory)
            + "/dlls/director"}), "a game's own director is still looked up");
    }
}

void ChallengeNumbers() {
    ProxyFixture fixture;
    std::set<std::string> seen;
    constexpr int Addresses = 200;
    for (int index = 0; index < Addresses; ++index) {
        const NetAddress address = MakeAddress(static_cast<unsigned char>(index + 1));
        // The shared generator is seeded from the clock, so its next values are known to anyone.
        SeedRandomNumberGenerator();
        const std::string challenge = fixture.Challenge(address);
        const long long value = std::strtoll(challenge.c_str(), nullptr, 10);
        Require(value > 0 && value <= INT_MAX && std::to_string(value) == challenge,
            "peers that read a signed number get the same challenge");
        Require(fixture.Challenge(address) == challenge, "a challenge is stable for its address");
        seen.insert(challenge);
    }
    Require(seen.size() == Addresses, "challenges do not follow the clock-seeded generator");
}

void ConnectOrder() {
    ProxyFixture fixture;
    Require(fixture.Receive(Peer, "connect 48 1 \"\\prot\\2\" \"\\" + std::string(1500, 'k') + "\\v\""),
        "an unauthenticated long key is answered");
    Require(fixture.Receive(Peer, "connect 48 1 \"\\prot\\2\" \"\\name\\" + std::string(1500, 'v') + "\""),
        "an unauthenticated long value is answered");
    Require(fixture.proxy.m_Clients.CountElements() == 0, "a wrong challenge does not connect");
    Require(fixture.Receive(Peer, "connect 48 1"), "missing fields are answered");

    // The largest user info a stock peer sends.
    std::string userinfo = "\\name\\viewer\\model\\";
    userinfo += std::string(255 - userinfo.size() - 8, 'm') + "\\topc\\99";
    Require(userinfo.size() == 255, "stock user info limit");
    ProxyClient* client = fixture.AddClient(Peer, userinfo);
    Require(std::string(client->GetClientName()) == "viewer"
        && std::string(client->GetUserInfo()->ValueForKey("topc")) == "99", "the largest stock user info connects");
}

void Rcon() {
    ProxyFixture fixture;
    std::snprintf(fixture.proxy.adminPassword, sizeof(fixture.proxy.adminPassword), "secret");
    const auto attempt = [&fixture](NetAddress from, const std::string& password) {
        const std::string challenge = fixture.Challenge(from);
        const std::size_t before = fixture.system.executed.size();
        fixture.Receive(from, "rcon " + challenge + " \"" + password + "\" status");
        return fixture.system.executed.size() != before;
    };
    Require(!attempt(Peer, "wrong") && !attempt(Peer, "typo") && attempt(Peer, "secret"),
        "a few mistakes do not lock an administrator out");
    // Packets with a forged source never know the challenge.
    for (int index = 0; index < 100; ++index) {
        fixture.Receive(Other, "rcon 1 \"guess\" status");
    }
    Require(attempt(Other, "secret"), "forged packets do not lock their claimed source out");

    int processed = 0;
    for (int index = 0; index < 1000; ++index) {
        const std::size_t before = fixture.system.printed.size();
        Require(!attempt(Peer, "guess" + std::to_string(index)), "a guess is refused");
        processed += fixture.system.printed.size() != before ? 1 : 0;
    }
    Require(processed <= 20, "guesses past the limit are not evaluated or logged");
    Require(!attempt(Peer, "secret"), "guessing is refused even when it hits");
    Require(attempt(Other, "secret"), "other administrators are unaffected");
    Advance(fixture, 1.0);
    Require(!attempt(Peer, "secret"), "the refusal lasts");
    Advance(fixture, 120.0);
    Require(attempt(Peer, "secret"), "the refusal ends by itself");

    // Commentators log in with the same password.
    const auto comment = [&fixture](NetAddress from, const std::string& password) {
        fixture.Receive(from, "connect 48 " + fixture.Challenge(from)
            + " \"\\prot\\2\" \"\\name\\host\\*hltv\\3\\password\\" + password + "\"");
        return fixture.proxy.m_Clients.CountElements() != 0;
    };
    const NetAddress guesser = MakeAddress(42);
    for (int index = 0; index < 20; ++index) {
        Require(!comment(guesser, "guess" + std::to_string(index)), "a commentator guess is refused");
    }
    Require(!comment(guesser, "secret") && !attempt(guesser, "secret"), "both logins share the limit");
    Require(comment(Other, "secret"), "a commentator with the password connects");
}

void QueryRate() {
    ProxyFixture fixture;
    Advance(fixture, 2.0);
    for (const char* query : {"TSource Engine Query", "U", "V", "listen"}) {
        Advance(fixture, 2.0);
        fixture.network.socketObject.sent.clear();
        fixture.network.socketObject.replies.clear();
        constexpr int Flood = 1000;
        for (int index = 0; index < Flood; ++index) {
            fixture.Receive(Peer, query);
        }
        const int answered = RepliesTo(fixture, Peer);
        Require(answered <= 20, "one address cannot request unlimited large replies");
        if (std::string(query) != "U") {
            Require(answered >= 4, "a server browser's queries are answered");
            Advance(fixture, 1.5);
            fixture.Receive(Peer, query);
            Require(RepliesTo(fixture, Peer) == answered + 1, "the limit is short");
        }
    }
    // Many browsers in one frame, and challenges behind a flood.
    Advance(fixture, 2.0);
    fixture.network.socketObject.sent.clear();
    fixture.network.socketObject.replies.clear();
    int answered = 0;
    constexpr int Browsers = 200;
    for (int index = 0; index < Browsers; ++index) {
        const NetAddress browser = MakeAddress(static_cast<unsigned char>(index + 1));
        fixture.Receive(browser, "TSource Engine Query");
        answered += RepliesTo(fixture, browser);
    }
    Require(answered == Browsers, "different browsers do not share one address's limit");
    for (int index = 0; index < 100; ++index) {
        fixture.Receive(Peer, "V");
        Require(!fixture.Challenge(Peer).empty(), "challenges are never limited");
    }
}

void LogSource() {
    ProxyFixture fixture;
    fixture.proxy.rconAddress = MakeAddress(80, 27015);
    // Refill the per-frame allowance before each line.
    const auto received = [&fixture](NetAddress from) {
        Advance(fixture, 1.0);
        const std::size_t before = fixture.system.printed.size();
        fixture.Receive(from, "l server said this\n");
        return fixture.system.printed.size() != before;
    };
    Require(!received(MakeAddress(66)), "strangers cannot write to the console");
    Require(received(fixture.proxy.rconAddress), "remote console output is shown");
    Require(received(fixture.server.address), "output from the connected server is shown");
}

void Resources() {
    ProxyFixture fixture;
    fixture.system.files["banner.tga"] = Bytes(1000, 1);
    char path[] = "banner.tga";
    fixture.proxy.m_BannerTGA = fixture.proxy.AddResource(path, 0, nullptr);
    Require(fixture.proxy.m_BannerTGA != nullptr, "banner");
    resource_s* replaced = fixture.proxy.AddResource(path, 0, nullptr);
    Require(replaced != nullptr && fixture.proxy.m_Resources.CountElements() == 1, "the resource is replaced");
    BitBuffer stream(1024);
    fixture.proxy.WriteSignonData(TYPE_CLIENT, &stream);

    std::string alias(1000, 'a');
    resource_s* named = fixture.proxy.AddResource(path, 0, &alias[0]);
    Require(named != nullptr && std::strlen(named->szFileName) == sizeof(named->szFileName) - 1,
        "a long alias is shortened");
    char shortAlias[] = "gfx/other.tga";
    named = fixture.proxy.AddResource(path, 0, shortAlias);
    Require(named != nullptr && std::string(named->szFileName) == shortAlias, "an alias is used");
}

void StatusReport() {
    ProxyFixture fixture;
    NetAddress relay = MakeAddress(50);
    int proxies = 0;
    int slots = 0;
    int spectators = 0;
    BitBuffer truncated(3);
    truncated.WriteByte(1);
    truncated.WriteByte(0);
    truncated.WriteByte(9);
    truncated.Reset();
    fixture.proxy.ParseStatusReport(&relay, &truncated);
    BitBuffer negative(16);
    negative.WriteWord(1);
    negative.WriteLong(static_cast<unsigned int>(-2000000000));
    negative.WriteLong(static_cast<unsigned int>(-2000000000));
    negative.Reset();
    fixture.proxy.ParseStatusReport(&relay, &negative);
    fixture.proxy.m_Status.GetLocalStats(proxies, slots, spectators);
    Require(proxies == 1 && slots == 128 && spectators == 0, "malformed reports are not counted");

    BitBuffer report(16);
    report.WriteWord(2);
    report.WriteLong(256);
    report.WriteLong(17);
    report.Reset();
    fixture.proxy.ParseStatusReport(&relay, &report);
    fixture.proxy.m_Status.GetLocalStats(proxies, slots, spectators);
    Require(proxies == 3 && slots == 128 + 256 && spectators == 17, "relay reports are added up");
}

void UserInfo() {
    ProxyFixture fixture;
    // 0xDC loses its high bit when stored and would become a key separator.
    ProxyClient* client = fixture.AddClient(Peer);
    fixture.Command(client, "setinfo topcolor a\xDC*hltv\xDC" "1");
    Require(std::string(client->GetUserInfo()->ValueForKey("*hltv")).empty(), "a value cannot add another key");
    Require(client->GetClientType() == TYPE_CLIENT, "the client type is unchanged");
}

}

bool RunProxyScenario(const std::string& scenario) {
    if (scenario == "proxy-chat") {
        Chat();
    } else if (scenario == "proxy-director-path") {
        DirectorPath();
    } else if (scenario == "proxy-challenge") {
        ChallengeNumbers();
    } else if (scenario == "proxy-connect-order") {
        ConnectOrder();
    } else if (scenario == "proxy-rcon") {
        Rcon();
    } else if (scenario == "proxy-query-rate") {
        QueryRate();
    } else if (scenario == "proxy-log-source") {
        LogSource();
    } else if (scenario == "proxy-resource") {
        Resources();
    } else if (scenario == "proxy-status-report") {
        StatusReport();
    } else if (scenario == "proxy-user-info") {
        UserInfo();
    } else {
        return false;
    }
    return true;
}
