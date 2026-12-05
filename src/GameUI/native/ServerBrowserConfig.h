#ifndef CSE_SERVER_BROWSER_CONFIG_H
#define CSE_SERVER_BROWSER_CONFIG_H

#include "ServerBrowserModel.h"
#include "ServerBrowserMasterservers.h"
#include <array>
class IFileSystem;
namespace cse::server_browser {
enum class ReadResult { Missing, Ok, Error };
class IConfigStorage {
public:
    virtual ~IConfigStorage() = default;
    virtual ReadResult Read(std::string& output, std::string& error) = 0;
    virtual bool AtomicReplace(std::string_view bytes, std::string& error) = 0;
};
// Visual order is independent of the stored ListKind numeric identity.
inline constexpr std::array<ListKind, 6> BrowserTabKinds{ListKind::Internet, ListKind::Favorites,
    ListKind::History, ListKind::Spectate, ListKind::LAN, ListKind::Friends};
inline constexpr std::array<int, 7> BrowserPingLimits{0, 50, 100, 150, 250, 350, 600};
struct BrowserPageSettings {
    Filters filters;
    bool initialized = false;
    bool filtersExpanded = false;
    uint32_t hiddenColumns = 1U << 8; // Original IPAddr visual column.
};
inline constexpr size_t MaximumFavoriteHosts = 256;
// Letters, digits, '-' and '.', without empty labels; the same names Add Server accepts.
bool ValidFavoriteHostName(std::string_view host);
struct BrowserSettings {
    MasterserverSettings masterservers;
    ListKind kind = ListKind::Internet;
    Filters filters;
    Sort sort{Column::Address, true};
    int width = 640;
    int height = 384;
    int x = 0;
    int y = 0;
    bool savedPosition = false;
    bool filtersExpanded = false;
    bool savedSize = false;
    std::array<BrowserPageSettings, BrowserTabKinds.size()> pages;
    std::vector<FavoriteHost> favoriteHosts;
};
struct ConfigStatus {
    bool available = false;
    bool dirty = false;
    std::string error;
};
class ServerBrowserConfig final {
public:
    explicit ServerBrowserConfig(IConfigStorage& storage);
    ~ServerBrowserConfig();
    bool Load();
    const BrowserSettings& Settings() const;
    void SetSettings(const BrowserSettings& settings);
    bool Save();
    ConfigStatus Status() const;
private:
    struct State;
    std::unique_ptr<State> state_;
};
// Explicitly constructed only; empty preferenceRoot resolves configuration-specific SDL preferences.
// The borrowed filesystem must outlive this object. nullptr supports headless injected-root tools.
class NativeConfigStorage final : public IConfigStorage {
public:
    explicit NativeConfigStorage(IFileSystem* filesystem, std::string preferenceRoot = {});
    ~NativeConfigStorage() override;
    bool Available() const;
    const std::string& Directory() const;
    ReadResult Read(std::string& output, std::string& error) override;
    bool AtomicReplace(std::string_view bytes, std::string& error) override;
private:
    struct State;
    std::unique_ptr<State> state_;
};
}
#endif
