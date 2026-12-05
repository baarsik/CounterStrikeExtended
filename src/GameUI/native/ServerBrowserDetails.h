#pragma once

#include "ServerBrowserModel.h"
#include <array>

namespace cse::server_browser {
constexpr size_t DetailFrameBudget = 32;
constexpr double GameInfoRefreshSeconds = 10.0;
constexpr uint16_t DefaultServerPort = 27015;
constexpr std::array<uint16_t, 14> CommonQueryPorts{
    27015, 26900, 27016, 26901, 27017, 26902, 27018, 26903, 27019, 26904, 27020, 26905, 4242, 27215};

struct ServerAddressInput {
    std::string host;
    uint16_t port = 0;
};
bool ParseServerAddressInput(std::string_view text, ServerAddressInput &input);

// Worker owns only its result. BeginClose waits nonblocking for DNS before joining;
// no worker may outlive the native GameUI image or access a session/panel.
class ServerAddressResolver final {
public:
    ServerAddressResolver();
    ~ServerAddressResolver();
    bool Start(std::string_view text);
    bool Complete() const;
    std::optional<Address> Result() const;
    // Every IPv4 address the name resolved to, in resolver order; Result uses the first.
    std::vector<uint32_t> Addresses() const;
    bool BeginClose();
private:
    struct State;
    std::unique_ptr<State> state_;
};

// "host" or "host:port", as the name was typed.
std::string FavoriteHostText(const FavoriteHost &favorite);

// Resolves favorites added by DNS name again, one name at a time, and moves the Steam favorite of a
// name that now resolves to another endpoint. A failed lookup keeps the stored endpoint, and an
// endpoint still among a name's addresses is kept, so round-robin names do not move on every pass.
// Thread-affine like the model; BeginClose must succeed before destruction.
class FavoriteHostSync final {
public:
    FavoriteHostSync();
    ~FavoriteHostSync();
    // Queues one pass over hosts. Ignored while a pass is running or after BeginClose.
    void Start(const std::vector<FavoriteHost> &hosts);
    // Applies finished lookups. True when hosts changed: the caller saves them and refreshes favorites.
    bool Pump(ServerBrowserModel &model, std::vector<FavoriteHost> &hosts);
    bool Running() const;
    bool BeginClose();
private:
    struct State;
    std::unique_ptr<State> state_;
};

// One immutable generation. Successors start only after BeginClose retires all callbacks.
class ServerBrowserPing final {
public:
    explicit ServerBrowserPing(ISteamMatchmakingServers *servers);
    ~ServerBrowserPing();
    bool Start(Address address, bool commonPorts = false);
    std::vector<Row> TakeUpdates(size_t budget = DetailFrameBudget);
    bool Complete() const;
    bool Failed() const;
    bool BeginClose();
private:
    struct State;
    std::unique_ptr<State> state_;
};

struct DetailUpdate {
    std::string name;
    int score = 0;
    float seconds = 0;
    uint64_t generation = 0;
};
struct DetailStatus {
    bool playersComplete = false;
    bool playersFailed = false;
    bool closing = false;
};

enum class ServerRule { FreeForAll, Respawn, InfiniteAmmo, BuyAnywhere, FriendlyFire, RoundTime, FreezeTime,
    BuyTime, BombTimer, Count };

struct DetailVersions {
    std::string engine;
    std::string gameDll;
};

DetailVersions ReadVersionTags(std::string_view tags);

struct DetailRules {
    std::array<std::optional<double>, static_cast<size_t>(ServerRule::Count)> values{};
    DetailVersions versions;
    bool responded = false;

    std::optional<double> Value(ServerRule rule) const {
        return values[static_cast<size_t>(rule)];
    }
};

class ServerBrowserDetails final {
public:
    explicit ServerBrowserDetails(ISteamMatchmakingServers *servers);
    ~ServerBrowserDetails();
    bool Start(Address address);
    bool RefreshMetadata();
    std::vector<Row> TakeMetadata();
    bool MetadataFailed() const;
    bool StartPlayers();
    std::vector<DetailUpdate> TakeUpdates(size_t budget = DetailFrameBudget);
    bool StartRules();
    std::optional<DetailRules> TakeRules();
    DetailStatus Status() const;
    bool BeginClose();
private:
    struct State;
    std::unique_ptr<State> state_;
};
}
