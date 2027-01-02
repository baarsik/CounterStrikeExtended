// Handles packets of a game server as the client does, and then draws a frame from what they left behind.
//
// The first byte holds the start options below. After it come up to 32 packets. Each has a length of two bytes and the
// messages, without the header of the network channel.
#include "cse_client_features.h"
#include "cse_client_features_api.h"
#include "cse_client_messages.h"
#include "delta_table.h"
#include "engine_state.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>

void DELTA_FreeDescription(delta_t** description);
void DELTA_ClearDefinitions();
void DELTA_ClearRegistrations();
void DELTA_Init();
qboolean DELTA_ParseDescription(char* name, delta_t** description, char* text);
void CL_AdjustClock();
extern cvar_t cl_smoothclock;
void CL_FlushEventSystem();
void CL_InitTEnts();
void CL_ParseClientdata();
void CL_SetSolidEntities();
void R_InitParticles();
void R_DrawParticles();
extern local_state_t spectatorState;
extern playermove_t g_clmove;

namespace {
// Start options.
constexpr unsigned Connecting = 1; // The server has not sent anything yet, or else the game is running.
constexpr unsigned Spectator = 2;
constexpr unsigned DemoPlayback = 4;
constexpr unsigned MissingDescriptions = 8;
constexpr unsigned SinglePlayer = 16;
constexpr unsigned ClassicClock = 32;
constexpr unsigned ExtendedFeatures = 64; // The game that runs is on a server that allows them.

constexpr int MaximumPackets = 32;
constexpr int Clients = 32;
constexpr int PlayerNumber = 1;
constexpr int StartSequence = 100;
constexpr int CommandDelay = 3; // packets between a command and its answer
constexpr int CommandMilliseconds = 10;
constexpr int KnownModels = 8;
constexpr int FirstUserMessage = 64;
constexpr double StartTime = 100.0;
constexpr double FrameSeconds = 0.05;
constexpr std::size_t PacketLengthBytes = 2;
// The bit reader copies whole words, and the coordinates of a sound are read even if the message ends before them.
// The game has a buffer of a fixed size that is larger than its messages.
constexpr std::size_t ReadAheadBytes = 32;

constexpr const char* StructureNames[] = {"clientdata_t", "weapon_data_t", "usercmd_t", "entity_state_t",
    "entity_state_player_t", "custom_entity_state_t", "event_t"};
constexpr int StructureCount = static_cast<int>(sizeof(StructureNames) / sizeof(StructureNames[0]));
constexpr int MaximumFields = 64;
constexpr const char* EventName = "events/fuzz.sc";

struct UserMessage {
    const char* name;
    byte size;
};
constexpr byte VariableSize = 255;
constexpr UserMessage UserMessages[] = {{"Fixed", 4}, {"Variable", VariableSize},
    {cse::messages::kUserMessage, VariableSize}};
// The features of test_feature_table.cpp. The last one has no handler.
constexpr char Policy[] = "1,211";
constexpr const char* HandledFeatures[] = {"example_smoke", "example_fog"};

delta_t savedDescriptions[StructureCount];
delta_description_t savedFields[StructureCount][MaximumFields];

char* Text(const char* text) {
    return const_cast<char*>(text);
}

int ReadUserMessage(const char* name, int size, void* data) {
    stand_in::ReadText(name);
    stand_in::Read(data, static_cast<std::size_t>(size));
    return 1;
}

// A handler sees only the version in use, and what it learns about a slot is what the client keeps.
void ReadExtensionMessage(const cse::messages::Message& message) {
    stand_in::Read(message.data.data(), message.data.size());
    const cse::messages::SharedMessage kept = CL_CseKeptMessages().Find(cse::messages::KeyOf(message));
    const bool keptIsRight = !message.kept || (message.Removes() ? kept == nullptr
        : kept != nullptr && kept->data == message.data);
    if (!cse::messages::IsValid(message) || !keptIsRight) {
        std::abort();
    }
}

void ReadKeptMessages() {
    const cse::messages::KeptStore& store = CL_CseKeptMessages();
    if (store.Bytes() > cse::messages::kMaxKeptBytes || store.Messages().size() > cse::messages::kMaxKeptEntries) {
        std::abort();
    }
    for (const auto& entry : store.Messages()) {
        stand_in::Read(entry.second->data.data(), entry.second->data.size());
    }
}

void ReadEvent(event_args_t* arguments) {
    stand_in::Read(arguments, sizeof(*arguments));
    // Weapon events look the shooter up in this way.
    stand_in::ReadEntity(arguments->entindex);
}

void SetStartSequence() {
    cls.netchan.incoming_sequence = StartSequence;
    cls.netchan.incoming_acknowledged = StartSequence - CommandDelay;
    cls.netchan.outgoing_sequence = StartSequence + 1;
}

// Leaves the server. Every input starts from the state after this.
void Finish() {
    // The handler of the client data keeps the numbers of the last packet. A packet for a spectator only sets them.
    SetStartSequence();
    cls.spectator = TRUE;
    CL_ParseClientdata();
    CL_Disconnect_f();
    if (!CL_CseKeptMessages().Messages().empty()) {
        std::abort();
    }
    CL_ShutDownUsrMessages();
    CL_FlushEventSystem();
    DELTA_ClearRegistrations();
}

// The text table is slow to parse, so keep the result and copy it for every input.
void PrepareOnce() {
    COM_Init(nullptr);
    std::strcpy(com_gamedir, "cstrike");
    DELTA_Init();
    for (int index = 0; index < StructureCount; ++index) {
        delta_t* description = nullptr;
        if (!DELTA_ParseDescription(Text(StructureNames[index]), &description, Text(DeltaTable))) {
            std::abort();
        }
        savedDescriptions[index] = *description;
        std::copy_n(description->pdd, description->fieldCount, savedFields[index]);
        DELTA_FreeDescription(&description);
    }
    DELTA_ClearDefinitions();
    R_InitParticles();
    CL_InitTEnts();
    CL_InitCseFeatures();
    CL_InitCseMessages();
    for (const char* feature : HandledFeatures) {
        CL_SetCseMessageHandler(feature, ReadExtensionMessage);
    }
    Finish();
    // The parser of the text table has returned some of its memory without Mem_Free.
    stand_in::ForgetMemory();
}

void RegisterDescriptions(bool received) {
    for (int index = 0; index < StructureCount; ++index) {
        DELTA_RegisterDescription(Text(StructureNames[index]));
        if (!received) {
            continue;
        }
        const std::size_t fieldBytes =
            sizeof(delta_description_t) * static_cast<std::size_t>(savedDescriptions[index].fieldCount);
        delta_t* description = static_cast<delta_t*>(Mem_Malloc(sizeof(delta_t)));
        *description = savedDescriptions[index];
        description->pdd = static_cast<delta_description_t*>(Mem_Malloc(fieldBytes));
        std::memcpy(description->pdd, savedFields[index], fieldBytes);
        *DELTA_LookupRegistration(Text(StructureNames[index])) = description;
    }
}

void ReceivePacket(const byte* data, std::size_t size) {
    net_message = {};
    net_message.buffername = "net_message";
    net_message.data = static_cast<byte*>(Mem_ZeroMalloc(size + ReadAheadBytes));
    if (size > 0) {
        std::memcpy(net_message.data, data, size);
    }
    net_message.maxsize = static_cast<int>(size);
    net_message.cursize = static_cast<int>(size);
    ++cls.netchan.incoming_sequence;
    cls.netchan.incoming_acknowledged = cls.netchan.incoming_sequence - CommandDelay;
    ++cls.netchan.outgoing_sequence;
    MSG_BeginReading();
    CL_ParseServerMessage(TRUE);
    CL_SetSolidEntities();
    Mem_Free(net_message.data);
    net_message.data = nullptr;
}

void HookUserMessages() {
    for (const UserMessage& message : UserMessages) {
        const bool extension = std::strcmp(message.name, cse::messages::kUserMessage) == 0;
        HookServerMsg(message.name, extension ? CL_ReceiveCseMessage : ReadUserMessage);
    }
}

void AnnounceUserMessages() {
    byte packet[sizeof(UserMessages) / sizeof(UserMessages[0]) * (USER_MESSAGE_NAME_BYTES + 3)] = {};
    byte* next = packet;
    int number = FirstUserMessage;
    for (const UserMessage& message : UserMessages) {
        next[0] = svc_newusermsg;
        next[1] = static_cast<byte>(number++);
        next[2] = message.size;
        std::memcpy(next + 3, message.name, std::strlen(message.name));
        next += USER_MESSAGE_NAME_BYTES + 3;
    }
    ReceivePacket(packet, sizeof(packet));
}

void StartExtendedFeatures() {
    constexpr int ReportBytes = 64;
    byte report[ReportBytes] = {};
    sizebuf_t buffer{};
    buffer.buffername = "report";
    buffer.data = report;
    buffer.maxsize = sizeof(report);
    CL_SetCsePolicy(Policy, "");
    CL_StartCseMessages(&buffer);
}

void StartGame(unsigned options) {
    constexpr const char* ModelNames[KnownModels] = {"", "maps/fuzz.bsp", "*1", "models/fuzz.mdl", "sprites/fuzz.spr",
        "models/player.mdl", "sprites/beam.spr", "*2"};
    cls.state = ca_active;
    cls.signon = 2;
    cl.maxclients = (options & SinglePlayer) ? 1 : Clients;
    cl.playernum = (options & SinglePlayer) ? 0 : PlayerNumber;
    cl.viewentity = cl.playernum + 1;
    CL_ReallocateDynamicData(cl.maxclients);
    cl.num_entities = cl.maxclients + 1;
    cl.validsequence = StartSequence;
    for (int index = 1; index < KnownModels; ++index) {
        cl.model_precache[index] = Mod_ForName(ModelNames[index], FALSE, FALSE);
    }
    cl.model_precache_count = KnownModels;
    cl.worldmodel = cl.model_precache[1];
    cl_entities[0].model = cl.worldmodel;
    cl.event_precache[1].index = 1;
    cl.event_precache[1].filename = Mem_Strdup(EventName);
    cl.event_precache[1].pszScript = Mem_Strdup("");
    AnnounceUserMessages();
    if (options & ExtendedFeatures) {
        StartExtendedFeatures();
    }
}

void Connect(unsigned options) {
    cls = {};
    SetStartSequence();
    cls.netchan.message.data = cls.netchan.message_buf;
    cls.netchan.message.flags = FSB_ALLOWOVERFLOW;
    cls.netchan.message.maxsize = sizeof(cls.netchan.message_buf);
    cls.netchan.message.buffername = "netchan->message";
    cls.state = ca_connected;
    cls.demonum = -1;
    movevars = {};
    movevars.gravity = 800.0f;
    movevars.maxspeed = 320.0f;
    movevars.zmax = 4096.0f;
    std::memset(decal_names, 0, sizeof(decal_names));
    spectatorState = {};
    g_clmove.numphysent = 0;
    realtime = StartTime;
    R_ClearParticles();
    HookUserMessages();
    CL_HookEvent(Text(EventName), ReadEvent);
    // Two equal times also clear the clock difference that the last input left.
    cl.time = StartTime;
    cl.oldtime = StartTime - FrameSeconds;
    cl.mtime[0] = StartTime;
    cl.mtime[1] = StartTime - FrameSeconds;
    if (!(options & Connecting)) {
        StartGame(options);
    }
    cls.spectator = (options & Spectator) != 0;
    cls.demoplayback = (options & DemoPlayback) != 0;
    cl_smoothclock.value = (options & ClassicClock) ? 0.0f : 1.0f;
    host_frametime = FrameSeconds;
    CL_ResetClock();
    CL_AdvanceClock();
}

void WriteCommand() {
    if (!*DELTA_LookupRegistration(Text("usercmd_t"))) {
        return;
    }
    constexpr int CommandBytes = 256;
    byte output[CommandBytes] = {};
    sizebuf_t buffer{};
    buffer.buffername = "command";
    buffer.data = output;
    buffer.maxsize = sizeof(output);
    buffer.flags = FSB_ALLOWOVERFLOW;
    usercmd_t previous{};
    usercmd_t command{};
    command.msec = CommandMilliseconds;
    command.viewangles[1] = 90.0f;
    command.forwardmove = 250.0f;
    command.buttons = 1;
    MSG_WriteUsercmd(&buffer, &command, &previous);
}

// Asks for the features and the fog of the server as the client library and the options page do.
void ReadFeatures() {
    static const auto* api = cse::clientfeatures::QueryClientFeatures(CreateInterface);
    if (api == nullptr) {
        std::abort();
    }
    for (std::uint32_t index = 0; index < api->Count(); ++index) {
        cse::clientfeatures::FeatureState feature{};
        feature.size = sizeof(feature);
        if (!api->State(api->Name(index), &feature)) {
            std::abort();
        }
        stand_in::Read(&feature, sizeof(feature));
    }
    cse::clientfeatures::FogState fog{};
    fog.size = sizeof(fog);
    if (api->Fog(&fog)) {
        stand_in::Read(&fog, sizeof(fog));
    }
}

void RunFrame() {
    ReadFeatures();
    ReadKeptMessages();
    CL_FinishClockFrame();
    if (cls.state == ca_active && cl.worldmodel) {
        CL_SetUpPlayerPrediction(FALSE, FALSE);
        CL_SetSolidPlayers(cl.playernum);
        CL_EmitEntities();
        for (int index = 0; index < cl_numvisedicts; ++index) {
            stand_in::Read(cl_visedicts[index]->model, sizeof(model_t));
        }
        R_DrawParticles();
        stand_in::Read(pmove->physents, sizeof(physent_t) * static_cast<std::size_t>(pmove->numphysent));
        WriteCommand();
    }
    CL_AdjustClock();
    ++host_framecount;
    realtime += FrameSeconds;
    CL_AdvanceClock();
}
}

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    static const bool prepared = [] {
        PrepareOnce();
        return true;
    }();
    if (!prepared || size == 0) {
        return 0;
    }
    const unsigned options = data[0];
    ++data;
    --size;
    stand_in::ResetServices();
    RegisterDescriptions(!(options & MissingDescriptions));
    try {
        Connect(options);
        for (int packet = 0; packet < MaximumPackets && size >= PacketLengthBytes; ++packet) {
            const std::size_t length = data[0] | static_cast<std::size_t>(data[1]) << 8;
            data += PacketLengthBytes;
            size -= PacketLengthBytes;
            const std::size_t received = std::min(length, size);
            ReceivePacket(data, received);
            data += received;
            size -= received;
            RunFrame();
            if (cls.state == ca_disconnected) {
                break;
            }
        }
    } catch (const stand_in::Refusal&) {
        // The game leaves the server.
    }
    // Nothing may refuse here, so an exception ends the program.
    Finish();
    stand_in::FreeMemory();
    return 0;
}
