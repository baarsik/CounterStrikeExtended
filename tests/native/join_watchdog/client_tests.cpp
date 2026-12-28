// The client's side of the join watchdog, and the production functions that drive it: CL_ReadPackets, CL_ConnectClient
// and Host_Reconnect_f. The network channel, message parser, console and loading dialog are stand-ins.
#include "check.h"

#include <cstddef>
#include <deque>
#include <string>
#include <vector>

#include "join_watchdog.h"

using qboolean = int;
using byte = unsigned char;
enum cactive_t { ca_dedicated, ca_disconnected, ca_connecting, ca_connected, ca_uninitialized, ca_active };
enum netadrtype_t { NA_UNUSED, NA_LOOPBACK, NA_IP };
enum netsrc_t { NS_CLIENT };
constexpr int FALSE = 0;
constexpr int TRUE = 1;
constexpr int SIGNONS = 2;
constexpr int MAX_STREAMS = 2;
constexpr int MAX_PACKETS_PER_FRAME = 250;
constexpr int clc_stringcmd = 3;
constexpr int svc_serverinfo = 11;
constexpr int svc_resourcelist = 43;

struct netadr_t {
    netadrtype_t type;
};
struct cvar_t {
    float value;
};
struct fragbuf_t {
    fragbuf_t* next;
};
struct sizebuf_t {
    byte* data;
    int cursize;
};
struct netchan_t {
    netadr_t remote_address;
    float last_received;
    sizebuf_t message;
    int reliable_length;
    void* waitlist[MAX_STREAMS];
    fragbuf_t* fragbufs[MAX_STREAMS];
    int reliable_fragment[MAX_STREAMS];
    unsigned int reliable_fragid[MAX_STREAMS];
    fragbuf_t* incomingbufs[MAX_STREAMS];
    qboolean incomingready[MAX_STREAMS];
    char incomingfilename[260];
};
struct client_static_t {
    cactive_t state;
    int signon;
    qboolean demoplayback;
    qboolean passive;
    char servername[260];
    netchan_t netchan;
    netadr_t connect_stream;
    int userid;
    char trueaddress[32];
    int build_num;
    double connect_time;
    int demonum;
    int lastoutgoingcommand;
    double nextcmdtime;
} cls;
struct resource_t {
    resource_t* pNext;
};
struct {
    resource_t resourcesneeded;
    int validsequence;
    int delta_sequence;
} cl;

int msg_buckets[64];
double realtime;
netadr_t net_from;
sizebuf_t net_message;
char gDownloadFile[128];
cvar_t cl_timeout = {60.0f};
cvar_t cl_shownet;
cvar_t scr_downloading;
cvar_t fs_startup_timings;
float g_demotimescale;

static void CL_ConnectClient();

namespace {
enum class Packet {
    // The server accepts the connection.
    Accept,
    // Any packet of the connection
    Sequenced,
};

bool serverActive;
bool disconnected;
std::vector<std::string> requests;
std::string queued;
std::string reason;
std::deque<Packet> packets;
int processedFiles;
int progressUpdates;
}

qboolean Host_IsServerActive() {
    return serverActive;
}

template <class... Values> void Con_Printf(const char*, Values...) {
}

template <class... Values> void Con_DPrintf(const char*, Values...) {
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

qboolean Cmd_CurrentCommandIsPrivileged() {
    return TRUE;
}

int Cmd_Argc() {
    return 0;
}

const char* Cmd_Argv(int) {
    return "";
}

void MSG_WriteByte(sizebuf_t* message, int value) {
    REQUIRE(message == &cls.netchan.message);
    REQUIRE(value == clc_stringcmd);
}

void MSG_WriteString(sizebuf_t* message, const char* text) {
    REQUIRE(message == &cls.netchan.message);
    requests.push_back(text);
}

void MSG_BeginReading() {
}

void SZ_Clear(sizebuf_t* message) {
    message->cursize = 0;
}

void Q_strncpy_s(char* destination, const char* source, std::size_t size) {
    std::snprintf(destination, size, "%s", source);
}

const char* NET_AdrToString(const netadr_t&) {
    return "192.0.2.1:27015";
}

qboolean NET_CompareAdr(const netadr_t&, const netadr_t&) {
    return TRUE;
}

void NET_ClearLagData(qboolean, qboolean) {
}

int CL_GetFragmentSize(void*) {
    return 0;
}

void Netchan_Setup(netsrc_t, netchan_t* channel, netadr_t address, int, void*, int (*)(void*)) {
    *channel = {};
    channel->remote_address = address;
    channel->last_received = static_cast<float>(realtime);
}

void Netchan_Clear(netchan_t*) {
}

qboolean Netchan_Process(netchan_t* channel) {
    channel->last_received = static_cast<float>(realtime);
    return TRUE;
}

qboolean Netchan_IncomingReady(netchan_t* channel) {
    return channel->incomingready[0] || channel->incomingready[1];
}

// The real functions also leave nothing of a finished transfer behind.
qboolean Netchan_CopyNormalFragments(netchan_t* channel) {
    const qboolean ready = channel->incomingready[0];
    channel->incomingready[0] = FALSE;
    return ready;
}

qboolean Netchan_CopyFileFragments(netchan_t* channel) {
    const qboolean ready = channel->incomingready[1];
    channel->incomingready[1] = FALSE;
    return ready;
}

void Netchan_UpdateProgress(netchan_t*) {
    ++progressUpdates;
}

qboolean CL_GetMessage() {
    static int marker;
    if (packets.empty()) {
        return FALSE;
    }
    marker = packets.front() == Packet::Accept ? -1 : 1;
    net_message.data = reinterpret_cast<byte*>(&marker);
    net_message.cursize = 16;
    if (packets.front() == Packet::Sequenced) {
        packets.pop_front();
    }
    return TRUE;
}

static void CL_ConnectionlessPacket() {
    REQUIRE(packets.front() == Packet::Accept);
    packets.pop_front();
    CL_ConnectClient();
}

void CL_ProcessFile(qboolean, const char*) {
    ++processedFiles;
}

void CL_ParseServerMessage(qboolean) {
}

void CL_AdvanceClock() {
}

void CL_FinishClockFrame() {
}

void CL_SetSolidEntities() {
}

void Net_APICheckTimeouts() {
}

void AddStartupTiming(const char*) {
}

void SCR_BeginLoadingPlaque(qboolean) {
}

void ContinueLoadingProgressBar(const char*, int, float) {
}

void SetSecondaryProgressBar(float) {
}

void SetSecondaryProgressBarText(const char*) {
}

void SetLoadingProgressBarStatusText(const char*) {
}

#define Q_strcmp std::strcmp
#define Q_strncpy std::strncpy
#define Q_atoi std::atoi
#define _snprintf std::snprintf
#if defined(_WIN32)
#define Q_strcasecmp _stricmp
#else
#include <strings.h>
#define Q_strcasecmp strcasecmp
#endif

using std::snprintf;
using std::strcspn;

#include "client_wiring.inc"

namespace {
constexpr double FrameSeconds = 1.0 / 60.0;
constexpr double StallSeconds = cse::joinwatchdog::kStallSeconds;

// One frame of the client. The server answers unless it is silent.
void Frame(bool silent = false) {
    realtime += FrameSeconds;
    if (!silent) {
        packets.push_back(Packet::Sequenced);
    }
    CL_ReadPackets();
    REQUIRE(packets.empty());
}

void Run(double seconds, bool silent = false) {
    const double end = realtime + seconds;
    while (realtime < end && !disconnected) {
        Frame(silent);
    }
}

// What the connect command leaves for CL_ReadPackets.
void BeginConnecting(const char* server) {
    cls = {};
    cl.resourcesneeded.pNext = &cl.resourcesneeded;
    std::memset(msg_buckets, 0, sizeof(msg_buckets));
    std::strcpy(cls.servername, server);
    cls.state = ca_connecting;
    Frame();
}

// Connects through the production functions. The connection sends the first "new" itself, which is not kept here.
void Connect(const char* server = "192.0.2.1:27015") {
    BeginConnecting(server);
    net_from.type = NA_IP;
    const std::size_t earlierRequests = requests.size();
    packets.push_back(Packet::Accept);
    Frame();
    REQUIRE(cls.state == ca_connected);
    REQUIRE(requests.size() == earlierRequests + 1 && requests.back() == "new");
    requests.pop_back();
}

// The server's "reconnect" command, which sends "new" too
void ServerReconnect() {
    Host_Reconnect_f();
    REQUIRE(cls.state == ca_connected && cls.signon == 0);
    REQUIRE(!requests.empty() && requests.back() == "new");
    requests.pop_back();
}

bool Quiet() {
    return requests.empty() && queued.empty() && !disconnected;
}

void Start() {
    cls = {};
    cls.state = ca_disconnected;
    serverActive = false;
    disconnected = false;
    requests.clear();
    queued.clear();
    reason.clear();
    processedFiles = 0;
    // Ends whatever the previous test left.
    Frame();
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

// Small messages and files arrive completely within one frame, so only CL_ReadPackets notices them.
void TestCompletedTransfers() {
    for (int stream = 0; stream < MAX_STREAMS; ++stream) {
        ExpectProgress([stream](int) { cls.netchan.incomingready[stream] = TRUE; });
        REQUIRE((processedFiles > 0) == (stream == 1));
    }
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

// cl_timeout keeps ending a connection on which nothing arrives.
void TestSilentServer() {
    Start();
    Run(cl_timeout.value - 1.0, true);
    REQUIRE(Quiet());
    Run(2.0, true);
    REQUIRE(disconnected);
    REQUIRE(requests.empty() && queued.empty());
}

void TestReconnect() {
    Start();
    Run(2.0 * StallSeconds + 1.0);
    REQUIRE(requests.size() == 1 && queued == "retry\n");
    Connect();
    REQUIRE(cl_joinWatchdog.Attempts() == 2);

    // The player picks another server while the watchdog connects again.
    BeginConnecting("192.0.2.2:27015");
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
    int updatesBefore = 0;
    while (!disconnected) {
        updatesBefore = progressUpdates;
        Frame();
    }
    // The frame that gives up stops there.
    REQUIRE(progressUpdates == updatesBefore);
    REQUIRE(reason == "#GameUI_ServerConnectionTimeout");
    REQUIRE(requests.size() == 1);
    REQUIRE(queued == "retry\nretry\n");
    Frame();
    REQUIRE(cl_joinWatchdog.Attempts() == 0);
}

// The server sends "reconnect" before it changes the map, also to a client that is still joining.
void TestHostReconnect() {
    Start();
    msg_buckets[svc_serverinfo] = 1;
    Run(StallSeconds + 1.0);
    REQUIRE(requests.size() == 1 && requests[0] == "sendres");
    ServerReconnect();
    Run(StallSeconds + 1.0);
    REQUIRE(requests.size() == 2 && requests[1] == "new");
    REQUIRE(queued.empty());
}

// The server infos of an earlier connection must not count for the next one.
void TestMapChangeThenConnect() {
    Start();
    msg_buckets[svc_serverinfo] = 1;
    ServerReconnect();
    Frame();
    Connect("192.0.2.2:27015");
    Run(StallSeconds + 1.0);
    REQUIRE(requests.size() == 1 && requests[0] == "new");
    REQUIRE(queued.empty());
}

constexpr Case Cases[] = {
    {"requests", TestRequests}, {"progress", TestProgress},
    {"completed-transfers", TestCompletedTransfers}, {"exclusions", TestExclusions},
    {"silent-server", TestSilentServer}, {"reconnect", TestReconnect}, {"give-up", TestGiveUp},
    {"host-reconnect", TestHostReconnect}, {"map-change-then-connect", TestMapChangeThenConnect},
};
} // namespace

int main(int argc, char** argv) {
    return RunCases(Cases, argc, argv);
}
