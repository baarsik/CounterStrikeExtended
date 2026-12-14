#pragma once

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <string_view>
#include <vector>

namespace cse {

// One player row of a server's status reply. Plugins that fake players can give bots a ping and another account's
// SteamID in the data the scoreboard reads, but status lists the engine's own fake-client flag and the ID the server
// authenticated.
struct ServerStatusPlayer {
    enum class Kind {
        Bot,
        Steam,
        NoSteam,
        Unknown,
    };

    int userId = 0;
    Kind kind = Kind::Unknown;
    std::uint64_t steamId = 0;
};

namespace server_status_detail {

inline void SkipSpaces(std::string_view& text) {
    while (!text.empty() && text.front() == ' ') {
        text.remove_prefix(1);
    }
}

template <typename Integer>
bool ReadInteger(std::string_view& text, Integer& value) {
    SkipSpaces(text);
    const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
    if (result.ec != std::errc{}) {
        return false;
    }
    text.remove_prefix(static_cast<std::size_t>(result.ptr - text.data()));
    return true;
}

inline bool StartsWith(std::string_view text, std::string_view prefix) {
    return text.substr(0, prefix.size()) == prefix;
}

// STEAM_X:Y:Z, where Y is the low bit of the account number and Z the rest. X names the universe, which older
// engines print as 0 for public accounts.
inline bool ParseSteamId(std::string_view text, std::uint64_t& steamId) {
    constexpr std::string_view prefix = "STEAM_";
    // SteamID64 of public individual account 0; account numbers count up from it.
    constexpr std::uint64_t individualAccountBase = 76561197960265728ULL;
    constexpr unsigned int maxAccountBit = 1;
    if (!StartsWith(text, prefix)) {
        return false;
    }
    text.remove_prefix(prefix.size());

    unsigned int universe = 0;
    unsigned int accountBit = 0;
    std::uint32_t accountHalf = 0;
    if (!ReadInteger(text, universe) || text.empty() || text.front() != ':') {
        return false;
    }
    text.remove_prefix(1);
    if (!ReadInteger(text, accountBit) || accountBit > maxAccountBit || text.empty() || text.front() != ':') {
        return false;
    }
    text.remove_prefix(1);
    if (!ReadInteger(text, accountHalf) || !text.empty()) {
        return false;
    }

    steamId = individualAccountBase + static_cast<std::uint64_t>(accountHalf) * 2 + accountBit;
    return true;
}

inline ServerStatusPlayer::Kind ClassifyUniqueId(std::string_view uniqueId, std::uint64_t& steamId) {
    steamId = 0;
    if (uniqueId == "BOT") {
        return ServerStatusPlayer::Kind::Bot;
    }
    if (ParseSteamId(uniqueId, steamId)) {
        return ServerStatusPlayer::Kind::Steam;
    }
    // HLTV proxies, LAN players and non-Steam clients have no Steam account to show.
    if (uniqueId == "HLTV" || uniqueId == "STEAM_ID_LAN" || StartsWith(uniqueId, "VALVE_")) {
        return ServerStatusPlayer::Kind::NoSteam;
    }
    // STEAM_ID_PENDING, UNKNOWN and anything else say nothing yet.
    return ServerStatusPlayer::Kind::Unknown;
}

} // namespace server_status_detail

// Parses a player row: #<slot> "<name>" <userid> <uniqueid> followed by frags, time, ping and loss.
inline bool ParseServerStatusPlayer(std::string_view line, ServerStatusPlayer& player) {
    using namespace server_status_detail;
    if (line.empty() || line.front() != '#') {
        return false;
    }
    line.remove_prefix(1);

    int slot = 0;
    if (!ReadInteger(line, slot)) {
        return false;
    }
    SkipSpaces(line);
    // Names cannot hold quotes in an info string, but a plugin may still print one; the last quote closes the name
    // because nothing after it is quoted.
    const std::size_t closingQuote = line.rfind('"');
    if (line.empty() || line.front() != '"' || closingQuote == 0 || closingQuote == std::string_view::npos) {
        return false;
    }
    line.remove_prefix(closingQuote + 1);

    ServerStatusPlayer parsed;
    if (!ReadInteger(line, parsed.userId) || parsed.userId <= 0) {
        return false;
    }
    SkipSpaces(line);
    const std::size_t uniqueIdEnd = line.find(' ');
    const std::string_view uniqueId = line.substr(0, uniqueIdEnd);
    if (uniqueId.empty()) {
        return false;
    }
    parsed.kind = ClassifyUniqueId(uniqueId, parsed.steamId);
    player = parsed;
    return true;
}

// Asks the server for status when unknown players appear, reads the reply and hides the replies it asked for. The
// server prints status in pieces, one per field, all inside one reliable message, so a reply is read from its
// "hostname:" line through its "<count> users" line.
class ServerStatusProbe {
public:
    // Players who join together, such as bots added at round start, are covered by one request.
    static constexpr double SettleSeconds = 2.0;
    static constexpr double MinRequestIntervalSeconds = 10.0;
    // A server that ignores or blocks status gets no more requests until the next map.
    static constexpr double ReplyTimeoutSeconds = 10.0;
    // The server prints a whole reply from one command, so its pieces arrive together. A reply still open after this
    // long was cut short, and what follows is not part of it.
    static constexpr double ReplyCompleteSeconds = 2.0;

    void Reset() {
        *this = ServerStatusProbe{};
    }

    void NotePlayer(int userId, double now) {
        if (userId <= 0 || Find(userId) || Contains(asked_, userId) || Contains(noted_, userId)) {
            return;
        }
        if (noted_.empty()) {
            settleAt_ = now + SettleSeconds;
        }
        noted_.push_back(userId);
    }

    // Returns true when a status request should be sent now; the caller sends it.
    bool TakeRequest(double now) {
        ExpireRequests(now);
        if (!available_ || noted_.empty() || now < settleAt_ || HasHiddenRequest()) {
            return false;
        }
        if (requestedBefore_ && now < lastRequestAt_ + MinRequestIntervalSeconds) {
            return false;
        }

        constexpr std::size_t maxAskedPlayers = 1024;
        if (asked_.size() + noted_.size() > maxAskedPlayers) {
            asked_.clear();
        }
        // Appended one at a time: the engine builds without /EHsc, and MSVC's ranged insert needs unwinding.
        for (const auto player : noted_) {
            asked_.push_back(player);
        }
        noted_.clear();
        requestedBefore_ = true;
        lastRequestAt_ = now;
        requests_.push_back({ true, now });
        return true;
    }

    // The player typed status; its reply stays visible.
    void NoteManualRequest(double now) {
        requests_.push_back({ false, now });
    }

    // Returns true when the text is part of a reply this probe asked for and should not be printed.
    bool ConsumePrint(std::string_view text, double now) {
        if (inReply_ && now >= replyStartedAt_ + ReplyCompleteSeconds) {
            // A server that cuts its replies short gets no more requests until the next map.
            if (hideReply_) {
                available_ = false;
            }
            inReply_ = false;
            line_.clear();
        }

        if (!inReply_) {
            constexpr std::string_view replyStart = "hostname:";
            if (!server_status_detail::StartsWith(text, replyStart)) {
                return false;
            }
            inReply_ = true;
            hideReply_ = !requests_.empty() && requests_.front().hidden;
            if (!requests_.empty()) {
                requests_.pop_front();
            }
            line_.clear();
            replyPlayers_.clear();
            replyLines_ = 0;
            replyStartedAt_ = now;
        }

        const bool hide = hideReply_;
        line_.append(text);
        std::size_t lineEnd = 0;
        while (inReply_ && (lineEnd = line_.find('\n')) != std::string::npos) {
            ReadLine(std::string_view(line_).substr(0, lineEnd));
            line_.erase(0, lineEnd + 1);
        }

        // A reply never ends on a server that prints something else; stop reading rather than grow without bound.
        constexpr std::size_t maxReplyLines = 512;
        constexpr std::size_t maxLineLength = 4096;
        if (inReply_ && (replyLines_ > maxReplyLines || line_.size() > maxLineLength)) {
            inReply_ = false;
            line_.clear();
        }
        return hide;
    }

    // Returns true once after each complete reply.
    bool TakeUpdate() {
        const bool updated = updated_;
        updated_ = false;
        return updated;
    }

    const ServerStatusPlayer* Find(int userId) const {
        for (const ServerStatusPlayer& player : players_) {
            if (player.userId == userId) {
                return &player;
            }
        }
        return nullptr;
    }

private:
    struct Request {
        bool hidden;
        double sentAt;
    };

    static bool Contains(const std::vector<int>& userIds, int userId) {
        for (int candidate : userIds) {
            if (candidate == userId) {
                return true;
            }
        }
        return false;
    }

    bool HasHiddenRequest() const {
        for (const Request& request : requests_) {
            if (request.hidden) {
                return true;
            }
        }
        return false;
    }

    void ExpireRequests(double now) {
        while (!requests_.empty() && now >= requests_.front().sentAt + ReplyTimeoutSeconds) {
            if (requests_.front().hidden) {
                available_ = false;
            }
            requests_.pop_front();
        }
    }

    void ReadLine(std::string_view line) {
        ++replyLines_;
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }

        ServerStatusPlayer player;
        if (ParseServerStatusPlayer(line, player)) {
            replyPlayers_.push_back(player);
            return;
        }

        constexpr std::string_view countSuffix = " users";
        int count = 0;
        if (server_status_detail::ReadInteger(line, count) && line == countSuffix) {
            players_ = replyPlayers_;
            // A reply to a typed status covers the players waiting for a request too.
            noted_.erase(std::remove_if(noted_.begin(), noted_.end(),
                             [this](int userId) { return Find(userId) != nullptr; }),
                noted_.end());
            inReply_ = false;
            updated_ = true;
        }
    }

    std::vector<ServerStatusPlayer> players_;
    std::vector<ServerStatusPlayer> replyPlayers_;
    std::vector<int> noted_;
    std::vector<int> asked_;
    std::deque<Request> requests_;
    std::string line_;
    std::size_t replyLines_ = 0;
    double settleAt_ = 0.0;
    double replyStartedAt_ = 0.0;
    double lastRequestAt_ = 0.0;
    bool requestedBefore_ = false;
    bool available_ = true;
    bool inReply_ = false;
    bool hideReply_ = false;
    bool updated_ = false;
};

} // namespace cse
