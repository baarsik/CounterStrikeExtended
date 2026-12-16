#include "server_rules_query.h"

#if defined(_WIN32)
#include <winsock2.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include <array>
#include <cstring>

namespace {

// A server that has not answered in this time is given up on until the next query.
constexpr double kTimeoutSeconds = 3.0;
// A server that keeps sending new challenges is given up on after this many.
constexpr int kMaxChallenges = 2;
// The request without a challenge asks the server for one.
constexpr std::int32_t kNoChallenge = -1;
// GoldSrc sends connectionless packets of at most 1400 bytes; this leaves room for larger ones.
constexpr std::size_t kPacketBytes = 4096;
// Packets read in one poll, so a flood cannot stall a frame.
constexpr int kMaxPacketsPerPoll = 32;

#if defined(_WIN32)
using Socket = SOCKET;
constexpr std::intptr_t kNoSocket = static_cast<std::intptr_t>(INVALID_SOCKET);

bool StartSockets() {
    // The engine has already started Winsock; this only takes a reference of our own.
    static const bool started = [] {
        WSADATA data;
        return WSAStartup(MAKEWORD(2, 2), &data) == 0;
    }();
    return started;
}

void CloseSocket(std::intptr_t handle) {
    closesocket(static_cast<Socket>(handle));
}

bool MakeNonBlocking(std::intptr_t handle) {
    u_long enabled = 1;
    return ioctlsocket(static_cast<Socket>(handle), FIONBIO, &enabled) == 0;
}
#else
using Socket = int;
constexpr std::intptr_t kNoSocket = -1;

bool StartSockets() {
    return true;
}

void CloseSocket(std::intptr_t handle) {
    close(static_cast<Socket>(handle));
}

bool MakeNonBlocking(std::intptr_t handle) {
    const int flags = fcntl(static_cast<Socket>(handle), F_GETFL, 0);
    return flags >= 0 && fcntl(static_cast<Socket>(handle), F_SETFL, flags | O_NONBLOCK) == 0;
}
#endif

} // namespace

ServerRulesQuery::~ServerRulesQuery() {
    Cancel();
}

void ServerRulesQuery::Start(std::uint32_t address, std::uint16_t port, const char* rule, double now) {
    Cancel();
    if (!rule || !StartSockets()) {
        return;
    }
    const Socket handle = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    socket_ = static_cast<std::intptr_t>(handle);
    if (socket_ == kNoSocket) {
        socket_ = -1;
        return;
    }
    sockaddr_in server{};
    server.sin_family = AF_INET;
    server.sin_addr.s_addr = htonl(address);
    server.sin_port = htons(port);
    // A connected socket receives only the server's packets.
    if (!MakeNonBlocking(socket_) ||
        connect(handle, reinterpret_cast<const sockaddr*>(&server), sizeof(server)) != 0) {
        Cancel();
        return;
    }
    rule_ = rule;
    deadline_ = now + kTimeoutSeconds;
    challenges_ = 0;
    reply_ = {};
    Send(kNoChallenge);
}

void ServerRulesQuery::Send(std::int32_t challenge) {
    const auto request = cse::matchhud::RulesRequest(challenge);
    send(static_cast<Socket>(socket_), reinterpret_cast<const char*>(request.data()),
        static_cast<int>(request.size()), 0);
}

std::optional<std::string> ServerRulesQuery::Poll(double now) {
    if (socket_ == -1) {
        return std::nullopt;
    }
    if (now > deadline_) {
        Cancel();
        return std::nullopt;
    }
    std::array<std::uint8_t, kPacketBytes> packet{};
    for (int read = 0; read < kMaxPacketsPerPoll; ++read) {
        const auto size = recv(static_cast<Socket>(socket_), reinterpret_cast<char*>(packet.data()),
            static_cast<int>(packet.size()), 0);
        if (size <= 0) {
            // Nothing waiting, or an ICMP error from a closed port; the deadline ends the query either way.
            return std::nullopt;
        }
        switch (reply_.Add(packet.data(), static_cast<std::size_t>(size))) {
            case cse::matchhud::RulesReply::Result::Challenge:
                if (++challenges_ > kMaxChallenges) {
                    Cancel();
                    return std::nullopt;
                }
                Send(reply_.Challenge());
                break;
            case cse::matchhud::RulesReply::Result::Complete: {
                auto value = reply_.Find(rule_);
                Cancel();
                return value;
            }
            case cse::matchhud::RulesReply::Result::Pending:
            case cse::matchhud::RulesReply::Result::Invalid:
                break;
        }
    }
    return std::nullopt;
}

void ServerRulesQuery::Cancel() {
    if (socket_ != -1) {
        CloseSocket(socket_);
    }
    socket_ = -1;
}
