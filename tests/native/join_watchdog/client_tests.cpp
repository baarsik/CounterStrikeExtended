// The client's side of the join watchdog on top of stand-ins for the network channel, console and connection code.
#include "check.h"

#include <cstddef>
#include <string>
#include <vector>

#include "join_watchdog.h"

using qboolean = int;
enum cactive_t { ca_dedicated, ca_disconnected, ca_connecting, ca_connected, ca_uninitialized, ca_active };
enum netadrtype_t { NA_UNUSED, NA_LOOPBACK, NA_IP };
constexpr int TRUE = 1;
constexpr int SIGNONS = 2;
constexpr int MAX_STREAMS = 2;
constexpr int clc_stringcmd = 3;
constexpr int svc_serverinfo = 11;
constexpr int svc_resourcelist = 43;

struct fragbuf_t {
    fragbuf_t* next;
};
struct sizebuf_t {
    int cursize;
};
struct netchan_t {
    struct {
        netadrtype_t type;
    } remote_address;
    float last_received;
    sizebuf_t message;
    int reliable_length;
    void* waitlist[MAX_STREAMS];
    fragbuf_t* fragbufs[MAX_STREAMS];
    int reliable_fragment[MAX_STREAMS];
    unsigned int reliable_fragid[MAX_STREAMS];
    fragbuf_t* incomingbufs[MAX_STREAMS];
};
struct client_static_t {
    cactive_t state;
    int signon;
    qboolean demoplayback;
    qboolean passive;
    char servername[260];
    netchan_t netchan;
} cls;
struct resource_t {
    resource_t* pNext;
};
struct {
    resource_t resourcesneeded;
} cl;

int msg_buckets[64];
double realtime;

namespace {
bool serverActive;
bool disconnected;
std::vector<std::string> requests;
std::string queued;
std::string reason;
}

qboolean Host_IsServerActive() {
    return serverActive;
}

template <class... Values> void Con_Printf(const char*, Values...) {
}

void COM_ExplainDisconnection(qboolean, const char* text) {
    reason = text;
}

void CL_Disconnect() {
    disconnected = true;
    cls.state = ca_disconnected;
}

void Cbuf_AddText(const char* text) {
    queued += text;
}

void MSG_WriteByte(sizebuf_t* message, int value) {
    REQUIRE(message == &cls.netchan.message);
    REQUIRE(value == clc_stringcmd);
}

void MSG_WriteString(sizebuf_t* message, const char* text) {
    REQUIRE(message == &cls.netchan.message);
    requests.push_back(text);
}

void Q_strncpy_s(char* destination, const char* source, std::size_t size) {
    std::snprintf(destination, size, "%s", source);
}

#define Q_strcmp std::strcmp

#include "client_wiring.inc"

namespace {
constexpr double FrameSeconds = 1.0 / 60.0;
constexpr double StallSeconds = cse::joinwatchdog::kStallSeconds;

bool Frame() {
    realtime += FrameSeconds;
    cls.netchan.last_received = static_cast<float>(realtime);
    return CL_CheckJoinProgress();
}

void Run(double seconds) {
    const double end = realtime + seconds;
    while (realtime < end && !Frame()) {
    }
}

void Connect() {
    cls = {};
    cl.resourcesneeded.pNext = &cl.resourcesneeded;
    std::memset(msg_buckets, 0, sizeof(msg_buckets));
    std::strcpy(cls.servername, "192.0.2.1:27015");
    cls.netchan.remote_address.type = NA_IP;
    cls.state = ca_connecting;
    Frame();
    cl_joinFirstServerInfo = msg_buckets[svc_serverinfo];
    cls.state = ca_connected;
    Frame();
}

bool Quiet() {
    return requests.empty() && queued.empty() && !disconnected;
}

void Start() {
    cls = {};
    serverActive = false;
    disconnected = false;
    requests.clear();
    queued.clear();
    reason.clear();
    CL_RestartJoinWatchdog();
    Connect();
}

void TestRequests() {
    const struct {
        cactive_t state;
        int signon;
        int serverInfos;
        const char* request;
    } stages[] = {
        {ca_connected, 0, 0, "new"},
        {ca_connected, 0, 1, "sendres"},
        {ca_uninitialized, 1, 1, "sendents"},
        {ca_uninitialized, 0, 1, nullptr},
    };
    for (const auto& stage : stages) {
        Start();
        cls.state = stage.state;
        cls.signon = stage.signon;
        msg_buckets[svc_serverinfo] = stage.serverInfos;
        Run(StallSeconds + 1.0);
        if (stage.request) {
            REQUIRE(queued.empty());
            REQUIRE(requests.size() == 1 && requests[0] == stage.request);
        } else {
            REQUIRE(requests.empty());
            REQUIRE(queued == "retry\n");
        }
        REQUIRE(!disconnected);
    }

    // Nothing is queued behind data that the server has not acknowledged.
    fragbuf_t fragment{};
    int waiting = 0;
    for (int kind = 0; kind < 4; ++kind) {
        Start();
        if (kind == 0) {
            cls.netchan.message.cursize = 1;
        } else if (kind == 1) {
            cls.netchan.reliable_length = 1;
        } else if (kind == 2) {
            cls.netchan.fragbufs[1] = &fragment;
        } else {
            cls.netchan.waitlist[0] = &waiting;
        }
        Run(StallSeconds + 1.0);
        REQUIRE(requests.empty());
        REQUIRE(queued == "retry\n");
    }
}

// Runs a join for five times the stall window while something changes every 20 seconds.
template <class Change> void ExpectProgress(Change change) {
    constexpr double ChangeSeconds = 20.0;
    Start();
    cls.state = ca_uninitialized;
    for (int count = 1; count * ChangeSeconds < 5.0 * StallSeconds; ++count) {
        change(count);
        Run(ChangeSeconds);
        REQUIRE(Quiet());
    }
}

void TestProgress() {
    std::vector<fragbuf_t> fragments(20);
    std::vector<resource_t> resources(20);
    for (int stream = 0; stream < MAX_STREAMS; ++stream) {
        ExpectProgress([&](int count) {
            fragments[count].next = cls.netchan.incomingbufs[stream];
            cls.netchan.incomingbufs[stream] = &fragments[count];
        });
        ExpectProgress([&](int count) {
            cls.netchan.reliable_fragment[stream] = TRUE;
            cls.netchan.reliable_fragid[stream] = static_cast<unsigned int>(count);
        });
    }
    ExpectProgress([](int) { ++cl_joinCompletedTransfers; });
    ExpectProgress([](int) { ++msg_buckets[svc_serverinfo]; });
    ExpectProgress([](int) { ++msg_buckets[svc_resourcelist]; });
    ExpectProgress([&](int count) {
        resources[count].pNext = cl.resourcesneeded.pNext;
        cl.resourcesneeded.pNext = &resources[count];
    });
    cl.resourcesneeded.pNext = &cl.resourcesneeded;
    ExpectProgress([](int count) { cls.signon = count % 2; });
    ExpectProgress([](int count) { cls.state = count % 2 ? ca_connected : ca_uninitialized; });

    // Other packets are not progress.
    Start();
    msg_buckets[1] = 0;
    for (int second = 0; second <= static_cast<int>(StallSeconds); ++second) {
        ++msg_buckets[1];
        ++cls.netchan.reliable_fragid[0];
        Run(1.0);
    }
    REQUIRE(requests.size() == 1);
}

void TestExclusions() {
    const std::vector<void (*)()> exclusions = {
        [] { cls.demoplayback = TRUE; },
        [] { cls.passive = TRUE; },
        [] { serverActive = true; },
        [] { cls.netchan.remote_address.type = NA_LOOPBACK; },
        [] { cls.state = ca_active; cls.signon = SIGNONS; },
        [] { cls.state = ca_uninitialized; cls.signon = SIGNONS; },
        [] { cls.state = ca_disconnected; },
        [] { cls.state = ca_connecting; },
    };
    for (const auto exclude : exclusions) {
        Start();
        exclude();
        Run(5.0 * StallSeconds);
        REQUIRE(Quiet());
    }
}

void TestReconnect() {
    Start();
    Run(2.0 * StallSeconds + 1.0);
    REQUIRE(requests.size() == 1 && queued == "retry\n");
    Connect();
    REQUIRE(cl_joinWatchdog.Attempts() == 2);

    // The player picks another server while the watchdog connects again.
    std::strcpy(cls.servername, "192.0.2.2:27015");
    cls.state = ca_connecting;
    Frame();
    REQUIRE(cl_joinWatchdog.Attempts() == 0);

    // The player uses "retry" before the watchdog has to.
    Start();
    Run(StallSeconds + 1.0);
    REQUIRE(requests.size() == 1 && queued.empty());
    Connect();
    REQUIRE(cl_joinWatchdog.Attempts() == 0);
}

void TestGiveUp() {
    Start();
    Run(2.0 * StallSeconds + 1.0);
    Connect();
    Run(StallSeconds + 1.0);
    REQUIRE(queued == "retry\nretry\n");
    Connect();
    REQUIRE(!disconnected);
    Run(StallSeconds + 1.0);
    REQUIRE(disconnected);
    REQUIRE(reason == "#GameUI_ServerConnectionTimeout");
    REQUIRE(requests.size() == 1);
    REQUIRE(queued == "retry\nretry\n");
    REQUIRE(!Frame());
    REQUIRE(cl_joinWatchdog.Attempts() == 0);
}

// The server sends "reconnect" before it changes the map, also to a client that is still joining.
void TestHostReconnect() {
    Start();
    msg_buckets[svc_serverinfo] = 1;
    Run(StallSeconds + 1.0);
    REQUIRE(requests.size() == 1 && requests[0] == "sendres");
    CL_RestartJoinWatchdog();
    Run(StallSeconds + 1.0);
    REQUIRE(requests.size() == 2 && requests[1] == "new");
    REQUIRE(queued.empty());
}

constexpr Case Cases[] = {
    {"requests", TestRequests}, {"progress", TestProgress}, {"exclusions", TestExclusions},
    {"reconnect", TestReconnect}, {"give-up", TestGiveUp}, {"host-reconnect", TestHostReconnect},
};
} // namespace

int main(int argc, char** argv) {
    return RunCases(Cases, argc, argv);
}
