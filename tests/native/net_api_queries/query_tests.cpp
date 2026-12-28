#include "engine_bindings.h"

#include "common.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace {

constexpr double StartTime = 100.0;
constexpr double ShortTimeout = 1.0;
constexpr double LongTimeout = 1000.0;
constexpr int Multiple = FNETAPI_MULTIPLE_RESPONSE;
constexpr char PingReply = 'j';
constexpr char PlayersReply = 'D';
constexpr char RulesReply = 'E';
constexpr char DetailsReply = 'm';
constexpr char ServerListReply = 'f';

void Require(bool condition, const char* expression, int line) {
    if (!condition) {
        std::fprintf(stderr, "line %d: %s\n", line, expression);
        std::exit(1);
    }
}
#define CHECK(expression) Require(!!(expression), #expression, __LINE__)

struct Event {
    int context;
    int type;
    int error;
    double ping;
    unsigned short port;
    std::string text;
};

std::vector<Event> events;
// Runs inside the callback, after the event is recorded.
std::function<void(net_response_t&)> onResponse;

void Callback(net_response_t* response) {
    Event event{response->context, response->type, response->error, response->ping, response->remote_address.port, ""};
    if (response->response && response->type != NETAPI_REQUEST_SERVERLIST) {
        event.text = static_cast<const char*>(response->response);
    }
    events.push_back(event);
    if (onResponse) {
        onResponse(*response);
    }
}

using Contexts = std::vector<int>;

Contexts Answered() {
    Contexts contexts;
    for (const Event& event : events) {
        contexts.push_back(event.context);
    }
    return contexts;
}

int Count(int context) {
    int count = 0;
    for (const Event& event : events) {
        count += event.context == context;
    }
    return count;
}

netadr_t Server(unsigned short port) {
    netadr_t address{};
    address.type = NA_IP;
    address.ip[0] = 10;
    address.port = port;
    return address;
}

// Every context has its own server, whose port is the context.
void Send(int context, int type = NETAPI_REQUEST_PING, int flags = 0, double timeout = LongTimeout) {
    netadr_t address = Server(static_cast<unsigned short>(context));
    netapi.SendRequest(context, type, flags, timeout, &address, Callback);
}

int Receive(const std::string& bytes, int port) {
    static std::string packet;
    packet = std::string(4, '\xff') + bytes;
    net_message.data = reinterpret_cast<byte*>(&packet[0]);
    net_message.cursize = static_cast<int>(packet.size());
    net_message.maxsize = net_message.cursize;
    net_from = Server(static_cast<unsigned short>(port));
    return Net_APIProcess();
}

int Reply(int context) {
    return Receive(std::string(1, PingReply), context);
}

std::string Text(const char* text) {
    return std::string(text, std::strlen(text) + 1);
}

std::string Long(int value) {
    std::string bytes;
    for (int shift = 0; shift < 32; shift += 8) {
        bytes += static_cast<char>(value >> shift);
    }
    return bytes;
}

// One packet with the servers 1.2.3.4 on the given ports. A batch that is not 0 announces another packet.
std::string ServerList(const std::vector<int>& ports, int batch = 0) {
    std::string bytes = std::string(1, ServerListReply) + '\n' + Long(batch);
    for (const int port : ports) {
        bytes += {1, 2, 3, 4, static_cast<char>(port >> 8), static_cast<char>(port)};
    }
    return bytes;
}

std::vector<int> Ports(const net_response_t& response) {
    std::vector<int> ports;
    for (auto* entry = static_cast<const net_adrlist_t*>(response.response); entry; entry = entry->next) {
        ports.push_back(entry->remote_address.port);
    }
    return ports;
}

void ExpireShortTimeouts() {
    realtime += ShortTimeout + 1.0;
    Net_APICheckTimeouts();
}

// Each registered query answers once, or stays when it takes several responses.
void CheckRegistered(int context, bool registered) {
    const int before = Count(context);
    onResponse = nullptr;
    CHECK(Reply(context) == (registered ? 1 : 0));
    CHECK(Count(context) == before + (registered ? 1 : 0));
}

void Responses() {
    Send(1, NETAPI_REQUEST_PLAYERS);
    Send(2, NETAPI_REQUEST_RULES);
    Send(3, NETAPI_REQUEST_DETAILS);
    Send(4);
    CHECK(packetsSent == 4);
    realtime += 0.5;

    CHECK(Receive(PlayersReply + std::string("\x01\x01", 2) + Text("Ann") + Long(7) + Long(0x3fc00000), 1) == 1);
    CHECK(Receive(RulesReply + std::string("\x01\x00", 2) + Text("mp_timelimit") + Text("20"), 2) == 1);
    CHECK(Receive(DetailsReply + Text("address") + Text("Name") + Text("de_dust") + Text("cstrike") + Text("CS")
        + std::string("\x05\x20\x30" "dw\x00\x00\x01", 8), 3) == 1);
    CHECK(Reply(4) == 1);
    CHECK((Answered() == Contexts{1, 2, 3, 4}));
    CHECK(events[0].text == "\\players\\1\\p1name\\Ann\\p1frags\\7\\p1time\\1.50");
    CHECK(events[1].text == "\\rules\\1\\mp_timelimit\\20");
    CHECK(events[2].text == "\\hostname\\Name\\map\\de_dust\\gamedir\\cstrike\\gamedesc\\CS\\current\\5\\max\\32"
        "\\protocol\\48\\type\\d\\os\\w\\pw\\N\\mod\\N\\secure\\1");
    CHECK(events[3].text.empty());
    for (const Event& event : events) {
        CHECK(event.error == NET_SUCCESS);
        CHECK(event.ping == 0.5);
        CHECK(event.port == event.context);
    }
    CHECK(events[0].type == NETAPI_REQUEST_PLAYERS);
    CHECK(events[3].type == NETAPI_REQUEST_PING);

    // An answered request is gone, and a server that was not asked is ignored.
    CheckRegistered(4, false);
    CheckRegistered(9, false);

    // A request without a callback is answered, too.
    netadr_t address = Server(5);
    netapi.SendRequest(5, NETAPI_REQUEST_PING, 0, LongTimeout, &address, nullptr);
    CHECK(Reply(5) == 1);
    CHECK(Reply(5) == 0);
}

void ServerListResponse() {
    std::vector<int> ports;
    onResponse = [&](net_response_t& response) { ports = Ports(response); };
    Send(1, NETAPI_REQUEST_SERVERLIST);
    CHECK(Receive(ServerList({27015}, 5), 1) == 0);
    CHECK(events.empty());
    CHECK(packetsSent == 2);
    CHECK(Receive(ServerList({27016, 27017}), 1) == 1);
    CHECK((ports == std::vector<int>{27017, 27016, 27015}));
    CHECK(LiveAllocations() == 0);

    // Nobody asked for this list.
    CHECK(Receive(ServerList({27018}), 1) == 0);
    CHECK(events.size() == 1);
    CHECK(LiveAllocations() == 0);
}

void MultipleResponses() {
    netadr_t broadcast{};
    broadcast.type = NA_BROADCAST;
    netapi.SendRequest(1, NETAPI_REQUEST_PING, Multiple, ShortTimeout, &broadcast, Callback);
    CHECK(Reply(20) == 1);
    CHECK(Reply(21) == 1);
    CHECK((Answered() == Contexts{1, 1}));
    CHECK(events[1].port == 21);
    ExpireShortTimeouts();
    CHECK(events.size() == 3);
    CHECK(events[2].error == NET_ERROR_TIMEOUT);
    CHECK(Reply(22) == 0);
}

void Timeouts() {
    Send(1, NETAPI_REQUEST_PING, 0, ShortTimeout);
    Send(2);
    Send(3, NETAPI_REQUEST_RULES, 0, ShortTimeout);
    realtime += ShortTimeout;
    Net_APICheckTimeouts();
    CHECK(events.empty());
    realtime += 1.0;
    Net_APICheckTimeouts(); // the check before turned the list round
    CHECK((Answered() == Contexts{1, 3}));
    CHECK(events[1].type == NETAPI_REQUEST_RULES);
    for (const Event& event : events) {
        CHECK(event.error == NET_ERROR_TIMEOUT);
        CHECK(event.ping == ShortTimeout + 1.0);
        CHECK(event.port == event.context);
        CHECK(event.text.empty());
    }
    Net_APICheckTimeouts();
    CHECK(events.size() == 2);
    CheckRegistered(1, false);
    CheckRegistered(2, true);
}

void TimeoutCancelSelf() {
    // Every choice of expired requests among four, so that they stand at each place in the list.
    constexpr int Requests = 4;
    for (int expired = 1; expired < 1 << Requests; ++expired) {
        const auto expires = [expired](int context) { return (expired >> (context - 1) & 1) != 0; };
        events.clear();
        for (int context = 1; context <= Requests; ++context) {
            Send(context, NETAPI_REQUEST_PING, 0, expires(context) ? ShortTimeout : LongTimeout);
        }
        onResponse = [](net_response_t& response) { netapi.CancelRequest(response.context); };
        ExpireShortTimeouts();
        for (int context = 1; context <= Requests; ++context) {
            CHECK(Count(context) == (expires(context) ? 1 : 0));
            CheckRegistered(context, !expires(context));
        }
        CHECK(LiveAllocations() == 0);
    }
}

void TimeoutCancelAll() {
    Send(1);
    Send(2, NETAPI_REQUEST_PING, 0, ShortTimeout);
    Send(3, NETAPI_REQUEST_PING, 0, ShortTimeout);
    Send(4);
    onResponse = [](net_response_t&) { netapi.CancelAllRequests(); };
    ExpireShortTimeouts();
    CHECK(events.size() == 1);
    CHECK(LiveAllocations() == 0);
    Net_APICheckTimeouts();
    CHECK(events.size() == 1);
}

void TimeoutCancelOther() {
    // The callback of every place in the list cancels every other place, expired or not.
    constexpr int Requests = 4;
    for (int canceling = 1; canceling <= Requests; ++canceling) {
        for (int canceled = 1; canceled <= Requests; ++canceled) {
            for (const bool expired : {false, true}) {
                if (canceling == canceled) {
                    continue;
                }
                events.clear();
                for (int context = 1; context <= Requests; ++context) {
                    const bool expires = context == canceling || (expired && context == canceled);
                    Send(context, NETAPI_REQUEST_PING, 0, expires ? ShortTimeout : LongTimeout);
                }
                int answeredBefore = 0;
                onResponse = [&](net_response_t& response) {
                    if (response.context == canceling) {
                        answeredBefore = Count(canceled);
                        netapi.CancelRequest(canceled);
                    }
                };
                ExpireShortTimeouts();
                CHECK(Count(canceling) == 1);
                CHECK(Count(canceled) == answeredBefore);
                for (int context = 1; context <= Requests; ++context) {
                    CheckRegistered(context, context != canceling && context != canceled);
                }
                CHECK(LiveAllocations() == 0);
            }
        }
    }
}

void TimeoutSend() {
    // Contexts 11 to 13 are sent by the callback. Their timeouts elapse at once, in the next frame and later.
    Send(1, NETAPI_REQUEST_PING, 0, ShortTimeout);
    Send(2);
    onResponse = [](net_response_t& response) {
        if (response.context == 1) {
            Send(11, NETAPI_REQUEST_PING, 0, -1.0);
            Send(12, NETAPI_REQUEST_PING, 0, 0.0);
            Send(13);
        } else if (response.context == 11) {
            Send(11, NETAPI_REQUEST_PING, 0, -1.0);
        }
    };
    ExpireShortTimeouts();
    CHECK((Answered() == Contexts{1}));
    CHECK(LiveAllocations() == 4);

    // Asking again in every callback gives one callback for each check.
    Net_APICheckTimeouts();
    CHECK((Answered() == Contexts{1, 11}));
    realtime += 0.1;
    Net_APICheckTimeouts();
    CHECK(Count(11) == 2);
    CHECK(Count(12) == 1);
    CHECK(events.size() == 4);
    CheckRegistered(2, true);
    CheckRegistered(13, true);
    CheckRegistered(11, true);
}

void TimeoutResendCancel() {
    // A callback asks again with the same context and then gives that up.
    Send(2);
    Send(1, NETAPI_REQUEST_PING, 0, ShortTimeout);
    onResponse = [](net_response_t& response) {
        Send(response.context);
        netapi.CancelRequest(response.context);
    };
    ExpireShortTimeouts();
    CHECK((Answered() == Contexts{1}));
    CheckRegistered(1, false);
    CheckRegistered(2, true);
}

void TimeoutShutdown() {
    Send(1, NETAPI_REQUEST_PING, 0, ShortTimeout);
    Send(2, NETAPI_REQUEST_PING, 0, ShortTimeout);
    Send(3);
    onResponse = [](net_response_t&) { Net_APIShutDown(); };
    ExpireShortTimeouts();
    CHECK(events.size() == 1);
    CHECK(LiveAllocations() == 0);
}

void ResponseCancelSelf() {
    for (const int flags : {0, Multiple}) {
        events.clear();
        Send(1);
        Send(2, NETAPI_REQUEST_PING, flags);
        Send(3);
        onResponse = [](net_response_t& response) { netapi.CancelRequest(response.context); };
        CHECK(Reply(2) == 1);
        CHECK((Answered() == Contexts{2}));
        CheckRegistered(2, false);
        CheckRegistered(1, true);
        CheckRegistered(3, true);
        CHECK(LiveAllocations() == 0);
    }
}

void ResponseCancelAll() {
    for (const int flags : {0, Multiple}) {
        events.clear();
        Send(1);
        Send(2, NETAPI_REQUEST_PING, flags);
        Send(3);
        onResponse = [](net_response_t&) { netapi.CancelAllRequests(); };
        CHECK(Reply(2) == 1);
        CHECK((Answered() == Contexts{2}));
        CHECK(LiveAllocations() == 0);
    }
}

void ResponseCancelOther() {
    for (const int flags : {0, Multiple}) {
        for (const int canceled : {1, 3}) {
            events.clear();
            Send(1);
            Send(2, NETAPI_REQUEST_PING, flags);
            Send(3);
            onResponse = [&](net_response_t&) { netapi.CancelRequest(canceled); };
            CHECK(Reply(2) == 1);
            CHECK((Answered() == Contexts{2}));
            CheckRegistered(canceled, false);
            CheckRegistered(4 - canceled, true);
            CheckRegistered(2, flags == Multiple);
            netapi.CancelAllRequests();
        }
    }
}

void ResponseSend() {
    for (const int flags : {0, Multiple}) {
        events.clear();
        Send(1, NETAPI_REQUEST_PING, flags);
        onResponse = [](net_response_t&) {
            Send(1);
            Send(2);
        };
        CHECK(Reply(1) == 1);
        CHECK((Answered() == Contexts{1}));
        CHECK(LiveAllocations() == (flags == Multiple ? 3u : 2u));
        CheckRegistered(1, true);
        CheckRegistered(1, flags == Multiple);
        CheckRegistered(2, true);
        netapi.CancelAllRequests();
    }
}

void ResponseShutdown() {
    for (const int flags : {0, Multiple}) {
        Send(1, NETAPI_REQUEST_PING, flags);
        Send(2);
        onResponse = [](net_response_t&) { Net_APIShutDown(); };
        CHECK(Reply(1) == 1);
        CHECK(LiveAllocations() == 0);
    }
}

// The new request takes the memory of the canceled one, but it is a different request.
void ReplaceWhileAnswering(int flags, int replacementFlags) {
    ReuseFreedBlocks(true);
    Send(1, NETAPI_REQUEST_PING, flags);
    onResponse = [&](net_response_t&) {
        netapi.CancelRequest(1);
        Send(2, NETAPI_REQUEST_PING, replacementFlags);
    };
    CHECK(Reply(1) == 1);
    CHECK((Answered() == Contexts{1}));
    CheckRegistered(1, false);
    CheckRegistered(2, true);
    CheckRegistered(2, replacementFlags == Multiple);
}

void ReusedAddress() {
    ReplaceWhileAnswering(0, 0);
    netapi.CancelAllRequests();
    events.clear();

    // The same after a timeout.
    Send(1, NETAPI_REQUEST_PING, 0, ShortTimeout);
    onResponse = [](net_response_t&) {
        netapi.CancelRequest(1);
        Send(2);
    };
    ExpireShortTimeouts();
    CHECK((Answered() == Contexts{1}));
    CheckRegistered(1, false);
    CheckRegistered(2, true);
}

void ReusedAddressMultiple() {
    ReplaceWhileAnswering(Multiple, 0);
    events.clear();
    ReplaceWhileAnswering(Multiple, Multiple);
}

void ListCancel(const std::function<void(int)>& cancel, bool keepsOthers) {
    for (const int flags : {0, Multiple}) {
        events.clear();
        Send(1, NETAPI_REQUEST_SERVERLIST, flags);
        Send(2);
        std::vector<int> ports;
        onResponse = [&](net_response_t& response) {
            cancel(response.context);
            ports = Ports(response);
        };
        CHECK(Receive(ServerList({27015, 27016}), 1) == 1);
        CHECK((Answered() == Contexts{1}));
        CHECK((ports == std::vector<int>{27016, 27015}));
        CHECK(Receive(ServerList({27015}), 1) == 0);
        CheckRegistered(2, keepsOthers);
        CHECK(LiveAllocations() == 0);
    }
}

void ListCancelSelf() {
    ListCancel([](int context) { netapi.CancelRequest(context); }, true);
}

void ListCancelAll() {
    ListCancel([](int) { netapi.CancelAllRequests(); }, false);
}

void ListResend() {
    // The response stays readable after the callback asked for another list.
    std::vector<int> ports;
    Send(1, NETAPI_REQUEST_SERVERLIST);
    onResponse = [&](net_response_t& response) {
        if (events.size() == 1) {
            Send(1, NETAPI_REQUEST_SERVERLIST);
        }
        ports = Ports(response);
    };
    CHECK(Receive(ServerList({27015, 27016}), 1) == 1);
    CHECK((ports == std::vector<int>{27016, 27015}));
    CHECK(LiveAllocations() == 1);
    CHECK(Receive(ServerList({27017}), 1) == 1);
    CHECK((ports == std::vector<int>{27017}));
    CHECK((Answered() == Contexts{1, 1}));
    CHECK(LiveAllocations() == 0);
}

const std::map<std::string, void (*)()> cases = {
    {"responses", Responses},
    {"server-list", ServerListResponse},
    {"multiple-responses", MultipleResponses},
    {"timeouts", Timeouts},
    {"timeout-cancel-self", TimeoutCancelSelf},
    {"timeout-cancel-all", TimeoutCancelAll},
    {"timeout-cancel-other", TimeoutCancelOther},
    {"timeout-send", TimeoutSend},
    {"timeout-resend-cancel", TimeoutResendCancel},
    {"timeout-shutdown", TimeoutShutdown},
    {"response-cancel-self", ResponseCancelSelf},
    {"response-cancel-all", ResponseCancelAll},
    {"response-cancel-other", ResponseCancelOther},
    {"response-send", ResponseSend},
    {"response-shutdown", ResponseShutdown},
    {"reused-address", ReusedAddress},
    {"reused-address-multiple", ReusedAddressMultiple},
    {"list-cancel-self", ListCancelSelf},
    {"list-cancel-all", ListCancelAll},
    {"list-resend", ListResend},
};

} // namespace

int main(int argc, char** argv) {
    const auto found = argc == 2 ? cases.find(argv[1]) : cases.end();
    if (found == cases.end()) {
        std::fprintf(stderr, "name one case\n");
        return 1;
    }
    realtime = StartTime;
    Net_APIInit();
    found->second();
    Net_APIShutDown();
    CHECK(LiveAllocations() == 0);
    ReuseFreedBlocks(false);
    return 0;
}
