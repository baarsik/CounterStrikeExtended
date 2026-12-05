#include "model_fixture.inc"
#include "ServerBrowserDetails.h"
#include "check.h"
#include "detail_provider_fixture.h"
#include <chrono>
#include <thread>

namespace {
constexpr Address ServerAddress{0x7f000001U, 27015, 27016};
}
int main(int argc, char **argv) {
    if (argc != 2) {
        return 2;
    }
    const std::string name = argv[1];
    return RunCase([&] {
#if defined(_WIN32)
        const FixtureWinsockContext winsock;
#endif
        DetailProvider provider;
        ServerBrowserDetails details(&provider);
        if (name == "original-metadata") {
            Require(details.Start(ServerAddress), "metadata query startup failed");
            Require(provider.pings == 1 && !provider.players && !provider.rules,
                    "GameInfo must start only metadata PingServer");
            auto response = Server(ServerAddress.ip);
            response.m_bHadSuccessfulResponse = false;
            provider.pingCallbacks.begin()->second->ServerResponded(response);
            const auto metadata = details.TakeMetadata();
            Require(metadata.size() == 1 && metadata.front().responded,
                "a successful metadata ping must mark the server as responding");
        } else if (name == "synchronous-copy") {
            provider.pingSynchronous = true;
            provider.synchronous = true;
            Require(details.Start(ServerAddress), "query startup failed");
            const auto metadata = details.TakeMetadata();
            Require(metadata.size() == 1 && metadata[0].key == ServerAddress, "metadata endpoint copy failed");
            Require(details.StartPlayers(), "player query startup failed");
            const auto updates = details.TakeUpdates(32);
            Require(provider.port == ServerAddress.queryPort, "details used connection port");
            Require(updates.size() == 1 && updates[0].name == "player name", "player data not sanitized/copied");
            Require(!provider.rules, "original GameInfo must not query rules");
            Require(details.BeginClose(), "completed queries did not close");
            Require(provider.canceled == 0, "already completed query handle canceled");
        } else if (name == "cancel-reentry") {
            Require(details.Start(ServerAddress) && details.StartPlayers(), "query startup failed");
            provider.duringCancel = [&] {
                Require(!details.BeginClose(), "reentrant cancellation authorized callback deletion");
            };
            Require(details.BeginClose(), "cancellation did not finish");
            Require(provider.canceled == 2, "outstanding queries not canceled exactly once");
            Require(details.TakeUpdates(32).empty() && details.TakeMetadata().empty(),
                    "cancellation callback leaked stale display data");
        } else if (name == "start-reentry") {
            provider.duringPing = [&] {
                Require(!details.BeginClose(), "in-flight query startup authorized deletion");
            };
            Require(!details.Start(ServerAddress), "retired startup reported active");
            Require(details.BeginClose(), "returned startup handle not cancelable");
            Require(provider.canceled == 1 && !provider.players, "retired startup created second query");
        } else if (name == "bounded-drain") {
            Require(details.Start(ServerAddress) && details.StartPlayers(), "query startup failed");
            constexpr int RowCount = 10000;
            for (int index = 0; index < RowCount; ++index) {
                provider.players->AddPlayerToList("player", 0, 0);
            }
            Require(details.TakeUpdates(32).size() == 32, "detail drain ignored budget");
            Require(!details.BeginClose(), "close synchronously reclaimed unbounded callback queue");
            int attempts = 1;
            while (!details.BeginClose()) {
                ++attempts;
            }
            Require(attempts > 300, "detail close exceeded 32-unit reclamation budget");
        } else if (name == "independent-refresh") {
            Require(details.Start(ServerAddress) && details.StartPlayers(), "query startup failed");
            auto *players = provider.players;
            Require(details.RefreshMetadata(), "metadata replacement failed");
            Require(provider.players == players && provider.canceled == 1,
                    "metadata refresh canceled independent player query");
            players->AddPlayerToList("still active", 7, 0);
            Require(details.TakeUpdates().size() == 1, "metadata refresh lost independent players");
            Require(details.TakeMetadata().empty(), "cancel callback contaminated successor generation");
        } else if (name == "player-generation") {
            Require(details.Start(ServerAddress) && details.StartPlayers(), "query startup failed");
            provider.players->AddPlayerToList("obsolete generation", 1, 0);
            Require(details.StartPlayers(), "replacement player query failed");
            provider.players->AddPlayerToList("current generation", 2, 0);
            const auto players = details.TakeUpdates();
            Require(players.size() == 1 && players[0].name == "current generation",
                    "old queued players contaminated successor generation");
        } else if (name == "rules-copy") {
            Require(details.Start(ServerAddress) && details.StartPlayers(), "query startup failed");
            auto *players = provider.players;
            provider.duringRulesStart = [&] {
                char version[] = "5.30.0.814-dev";
                provider.rules->RulesResponded("game_version", version);
                version[0] = '!';
                provider.rules->RulesResponded("sv_version", " 1.1.2.7/Stdio,48,4533\r\n");
                provider.rules->RulesResponded("mp_freeforall", "0");
                provider.rules->RulesResponded("mp_buytime", "0.25");
                provider.rules->RulesResponded("mp_roundtime", "1.5 minutes");
                provider.rules->RulesResponded("mp_freezetime", "nan");
                provider.rules->RulesResponded("sv_password", "1");
                provider.rules->RulesRefreshComplete();
            };
            Require(details.StartRules() && provider.port == ServerAddress.queryPort, "rules query used wrong port");
            Require(provider.players == players && provider.canceled == 0, "rules query retired player details");
            const auto rules = details.TakeRules();
            Require(rules && rules->responded && rules->versions.gameDll == "5.30.0.814-dev"
                    && rules->versions.engine == "1.1.2.7/Stdio,48,4533"
                    && rules->Value(ServerRule::FreeForAll) == 0.0 && rules->Value(ServerRule::BuyTime) == 0.25,
                    "rules failed to copy advertised values");
            Require(!rules->Value(ServerRule::RoundTime) && !rules->Value(ServerRule::FreezeTime)
                    && !rules->Value(ServerRule::Respawn), "missing or invalid rules were synthesized");
            Require(!details.TakeRules(), "a completed snapshot was delivered twice");
            const auto advertised = ReadVersionTags("dust2; rehlds:3.14.0.857 ,regamedll:5.30.0.814-dev");
            Require(advertised.engine == "ReHLDS 3.14.0.857" && advertised.gameDll == "ReGameDLL 5.30.0.814-dev",
                "explicit version tags were not recognized");
            const auto unrelated = ReadVersionTags("rehlds,rehlds:#token,other_regamedll:5.30,regamedll:5.30 break");
            Require(unrelated.engine.empty() && unrelated.gameDll.empty(), "unrelated tags supplied a version");
        } else if (name == "rules-refresh") {
            Require(details.Start(ServerAddress) && details.StartPlayers() && details.StartRules(),
                    "query startup failed");
            auto *players = provider.players;
            provider.rules->RulesResponded("mp_forcerespawn", "2");
            Require(!details.TakeRules(), "an incomplete reply reached the UI");
            Require(details.StartRules() && provider.players == players && provider.canceled == 1,
                    "replacing rules must only retire the previous rules query");
            provider.rules->RulesResponded("mp_friendlyfire", "1");
            provider.rules->RulesRefreshComplete();
            const auto rules = details.TakeRules();
            Require(rules && rules->responded && rules->Value(ServerRule::FriendlyFire) == 1.0
                    && !rules->Value(ServerRule::Respawn), "obsolete rules leaked into a replacement");
            Require(details.StartRules(), "second refresh failed");
            provider.rules->RulesResponded("mp_friendlyfire", "1");
            provider.rules->RulesFailedToRespond();
            const auto failure = details.TakeRules();
            Require(failure && !failure->responded && !failure->Value(ServerRule::FriendlyFire),
                    "failed rules query leaked partial data");
        } else if (name == "rules-close") {
            Require(details.Start(ServerAddress) && details.StartPlayers() && details.StartRules(),
                    "query startup failed");
            provider.duringCancel = [&] {
                Require(!details.BeginClose(), "reentrant cancellation authorized callback deletion");
            };
            Require(details.BeginClose() && provider.canceled == 3, "rules handle was not canceled exactly once");
            Require(!details.TakeRules() && details.TakeUpdates().empty(), "retired rules leaked display data");
        } else if (name == "wrong-endpoint") {
            details.Start(ServerAddress);
            auto wrong = Server();
            wrong.m_NetAdr.SetConnectionPort(27017);
            provider.pingCallbacks.begin()->second->ServerResponded(wrong);
            Require(details.TakeMetadata().empty(), "metadata retargeted selected connection port");
        } else if (name == "common-ports") {
            ServerBrowserPing ping(&provider);
            Require(ping.Start({ServerAddress.ip, 0, 0}, true), "common-port test failed");
            const std::vector<uint16_t> expected{27015, 26900, 27016, 26901, 27017, 26902, 27018,
                26903, 27019, 26904, 27020, 26905, 4242, 27215};
            Require(provider.pingPorts == expected, "original port ordering changed");
            Require(ping.BeginClose() && provider.canceled == 14, "not all test handles retired");
            Require(ping.TakeUpdates().empty(), "retired test callback leaked response");
        } else if (name == "address-input") {
            ServerAddressInput input;
            Require(ParseServerAddressInput("example.test:27016", input) && input.host == "example.test" &&
                input.port == 27016, "hostname/port rejected");
            Require(ParseServerAddressInput("127.0.0.1", input) && input.port == 0, "default-port intent lost");
            for (const char *bad : {"", "256.0.0.1", "127.0.0.1:65536", "host:999999999999999999999",
                    "host;quit", "host:1:2", "host:", "host name", "host\nquit"}) {
                Require(!ParseServerAddressInput(bad, input), "invalid address accepted");
            }
            ServerAddressResolver resolver;
            Require(resolver.Start("127.0.0.1:27016") && resolver.Complete(), "numeric resolution asynchronous");
            Require(resolver.Result() == std::optional<Address>{{ServerAddress.ip, 27016, 27016}},
                    "numeric resolver changed endpoint order");
            Require(resolver.BeginClose() && !resolver.Result(), "retired resolver returned stale address");
        } else if (name == "dns-retirement") {
            ServerAddressResolver resolver;
            Require(resolver.Start("localhost:27019"), "hostname resolver failed to start");
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
            while (!resolver.Complete() && std::chrono::steady_clock::now() < deadline) {
                std::this_thread::yield();
            }
            Require(resolver.Complete() && resolver.Result() && resolver.Result()->queryPort == 27019,
                    "local hostname resolver failed to publish owned IPv4 endpoint");
            Require(resolver.BeginClose() && !resolver.Result(), "DNS result survived retirement");
            ServerAddressResolver canceled;
            Require(canceled.Start("localhost:27020"), "cancel resolver failed to start");
            while (!canceled.BeginClose() && std::chrono::steady_clock::now() < deadline) {
                std::this_thread::yield();
            }
            Require(canceled.BeginClose() && !canceled.Result(), "closed resolver leaked late result");
        } else if (name == "favorite-host-sync") {
            // A name follows its server: a stale endpoint moves to where "localhost" resolves now.
            constexpr Address Stale{0x0a000001U, 27015, 27015};
            constexpr Address Local{0x7f000001U, 27015, 27015};
            constexpr Address Other{0x0a000002U, 27017, 27018};
            Favorites favorites;
            ServerBrowserModel model({nullptr, &favorites});
            Require(model.AddFavorite(10, Stale) && model.AddFavorite(10, Other), "favorite setup failed");
            std::vector<FavoriteHost> hosts{{10, "localhost", 0, Stale}, {10, "gone.invalid", 27017, Other}};
            const auto pass = [&](FavoriteHostSync &sync) {
                sync.Start(hosts);
                bool changed = sync.Pump(model, hosts);
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
                while (sync.Running() && std::chrono::steady_clock::now() < deadline) {
                    std::this_thread::yield();
                    changed = sync.Pump(model, hosts) || changed;
                }
                Require(!sync.Running(), "favorite host pass did not finish");
                return changed;
            };
            FavoriteHostSync sync;
            Require(pass(sync), "moved favorite host reported no change");
            Require(hosts.size() == 2 && hosts[0].address == Local, "favorite host did not follow its name");
            Require(hosts[1].address == Other, "failed lookup changed the stored endpoint");
            const auto flags = [&](Address address) {
                uint32_t value = 0;
                for (const auto &record : favorites.records) {
                    value |= record.address == address ? record.flags : 0;
                }
                return value;
            };
            Require(flags(Local) == k_unFavoriteFlagFavorite && !flags(Stale), "Steam favorite did not move");
            Require(flags(Other) == k_unFavoriteFlagFavorite, "unresolved favorite was removed");
            Require(!pass(sync), "an unchanged pass changed favorites");
            // Removing the favorite elsewhere forgets the name on the next move.
            hosts[0].address = Stale;
            Require(pass(sync) && hosts.size() == 1 && hosts[0].host == "gone.invalid",
                    "favorite removed outside the browser kept its name");
            // Two names on one endpoint: moving one keeps the other's favorite.
            hosts = {{10, "localhost", 0, Other}, {10, "gone.invalid", 27017, Other}};
            Require(pass(sync) && hosts[0].address == Address{Local.ip, 27017, 27018},
                    "shared endpoint name did not move");
            Require(flags(Other) == k_unFavoriteFlagFavorite, "shared endpoint lost its favorite");
            // A shared endpoint removed outside the browser is not added back.
            Require(model.RemoveFavorite(10, Other) && model.RemoveFavorite(10, {Local.ip, 27017, 27018}),
                    "favorite removal failed");
            hosts = {{10, "localhost", 0, Other}, {10, "gone.invalid", 27017, Other}};
            Require(pass(sync) && hosts.size() == 1 && hosts[0].host == "gone.invalid",
                    "removed shared favorite kept its name");
            Require(!flags({Local.ip, 27017, 27018}), "removed shared favorite was added back");
            // Test servers stores the advertised connection port with the typed query port; both stay.
            constexpr Address Probed{0x0a000001U, 27015, 27016};
            Require(model.AddFavorite(10, Probed), "probed favorite setup failed");
            hosts = {{10, "localhost", 27016, Probed}};
            Require(pass(sync) && hosts[0].address == Address{Local.ip, 27015, 27016},
                    "typed query port replaced the advertised connection port");
            Require(!pass(sync), "an unchanged probed favorite moved again");
            sync.Start(hosts);
            Require(sync.BeginClose() && !sync.Running(), "favorite host sync did not retire");
        } else if (name == "history-flag") {
            Favorites favorites;
            ServerBrowserModel model({nullptr, &favorites});
            Require(model.RecordAcceptedConnection(10, ServerAddress, 123) && model.AddFavorite(10, ServerAddress),
                    "history/favorite setup failed");
            Require(model.RemoveHistory(10, ServerAddress), "history removal failed");
            Require(favorites.records.front().flags == k_unFavoriteFlagFavorite,
                    "history removal destroyed independent favorite flag");
        } else {
            throw std::runtime_error("unknown details case");
        }
    });
}
