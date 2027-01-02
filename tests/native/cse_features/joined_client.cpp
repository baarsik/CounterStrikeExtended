#include "joined_client.h"

#include "cse_client_features.h"
#include "cse_client_messages.h"

#include "client.h"
#include "cmd.h"
#include "common.h"
#include "cvar.h"
#include "host.h"
#include "protocol.h"
#include "unicode_strtools.h"
#include "zone.h"

#include <array>
#include <cassert>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <utility>

client_static_t cls;
char com_token[COM_TOKEN_SIZE];
qboolean com_ignorecolons;
static qboolean s_com_token_unget;
int cmd_argc;
char* cmd_argv[MAX_CMD_ARGS];
char* cmd_args;

// COM_Parse and Cmd_TokenizeString.
#include "command_functions.inc"

namespace {

constexpr int kVariableSize = -1;
constexpr int kBufferBytes = 256;
constexpr char kServerinfo[] = "\\*gamedir\\cstrike";

// Not constant, so that the client can be an older build than the server.
cse::features::Feature knownFeatures[] = {
    {1, "example_smoke", 1, joined_client::kNewestSmoke, true, false, true, "Test feature with two versions.", ""},
    {2, "example_fog", 1, 1, true, true, true, "Test feature that decides how fog looks.", ""},
};

std::vector<cse::messages::Message> ordinary;
std::map<cse::messages::KeptKey, joined_client::Bytes> known;

void Handle(const cse::messages::Message& message) {
    if (!message.kept) {
        ordinary.push_back(message);
    } else if (message.data.empty()) {
        known.erase(cse::messages::KeyOf(message));
    } else {
        known[cse::messages::KeyOf(message)] = message.data;
    }
}

joined_client::Arguments Tokenize(const std::string& command) {
    Cmd_TokenizeString(command.c_str());
    return joined_client::Arguments(cmd_argv, cmd_argv + cmd_argc);
}

} // namespace

cse::features::FeatureTable cse::features::Features() {
    return {knownFeatures, std::size(knownFeatures)};
}

namespace joined_client {

void Start() {
    CL_InitCseFeatures();
    CL_InitCseMessages();
    for (const cse::features::Feature& feature : knownFeatures) {
        CL_SetCseMessageHandler(feature.name, Handle);
    }
}

std::vector<Arguments> Join(const std::string& serverCommand, int smokeVersion) {
    CL_ResetCseFeatures();
    CL_ResetCseMessages();
    ordinary.clear();
    known.clear();

    const Arguments arguments = Tokenize(serverCommand);
    if (!arguments.empty()) {
        assert(arguments.size() >= 2 && arguments[0] == cse::features::kPolicyCommand);
        knownFeatures[0].maxVersion = smokeVersion;
        CL_SetCsePolicy(arguments[1].c_str(), arguments.size() > 2 ? arguments[2].c_str() : "");
        knownFeatures[0].maxVersion = kNewestSmoke;
    }
    CL_SetCseServerinfo(kServerinfo);
    CL_NoteCseRegistration(cse::messages::kUserMessage, kVariableSize);

    std::array<byte, kBufferBytes> data{};
    sizebuf_t buffer{};
    buffer.data = data.data();
    buffer.maxsize = kBufferBytes;
    CL_StartCseMessages(&buffer);
    std::vector<Arguments> commands;
    for (int position = 0; position < buffer.cursize;) {
        assert(data[static_cast<std::size_t>(position)] == clc_stringcmd);
        const std::string text = reinterpret_cast<const char*>(&data[static_cast<std::size_t>(position) + 1]);
        commands.push_back(Tokenize(text));
        position += static_cast<int>(text.size()) + 2;
    }
    return commands;
}

void ReceivePart(Bytes part) {
    assert(CL_ReceiveCseMessage(cse::messages::kUserMessage, static_cast<int>(part.size()), part.data()) == 1);
}

std::vector<cse::messages::Message> TakeOrdinary() {
    return std::exchange(ordinary, {});
}

std::map<cse::messages::KeptKey, Bytes> KnownToFeatures() {
    return known;
}

std::map<cse::messages::KeptKey, Bytes> Kept() {
    std::map<cse::messages::KeptKey, Bytes> kept;
    for (const auto& [key, message] : CL_CseKeptMessages().Messages()) {
        kept[key] = message->data;
    }
    return kept;
}

} // namespace joined_client

// The parts of the engine that the production code uses.

qboolean Host_IsServerActive() {
    return 0;
}

void Cvar_RegisterVariable(cvar_t* variable) {
    variable->value = static_cast<float>(std::atof(variable->string));
}

void Cmd_AddCommand(char*, xcommand_t) {}

void* Z_Malloc(int size) {
    return std::calloc(1, static_cast<std::size_t>(size));
}

void Z_Free(void* pointer) {
    std::free(pointer);
}

void Q_strcpy(char* destination, const char* source) {
    std::strcpy(destination, source);
}

// The commands under test are plain ASCII.
qboolean V_UTF8ToUChar32(const char* text, uchar32* character) {
    *character = static_cast<unsigned char>(*text);
    return 0;
}

const char* Q_UnicodeAdvance(const char* text, int count) {
    return text + count;
}

qboolean SZ_HasSpace(sizebuf_t* buffer, int length) {
    return buffer->cursize + length <= buffer->maxsize;
}

void MSG_WriteByte(sizebuf_t* buffer, int value) {
    assert(buffer->cursize < buffer->maxsize);
    buffer->data[buffer->cursize++] = static_cast<byte>(value);
}

void MSG_WriteString(sizebuf_t* buffer, const char* text) {
    do {
        MSG_WriteByte(buffer, *text);
    } while (*text++ != '\0');
}
