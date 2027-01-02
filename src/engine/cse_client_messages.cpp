#include "cse_client_messages.h"

#include "client.h"
#include "common.h"
#include "conprint.h"
#include "cse_client_features.h"
#include "protocol.h"

#include <cstddef>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {

using cse::features::Feature;
using cse::features::FeatureTable;
using cse::features::Policy;
using cse::messages::Assembler;
using cse::messages::KeptKey;
using cse::messages::KeptStore;
using cse::messages::Message;
using cse::messages::Received;
using cse::messages::SharedMessage;

constexpr int kVariableSize = -1;
// The type before a text command, and the zero after it.
constexpr std::size_t kCommandExtraBytes = 2;

struct NamedHandler {
    std::string feature;
    CseMessageHandler handler;
};

// In one object of the file, because an error of the engine jumps over the destructors of local ones.
struct Connection {
    bool registered = false;
    bool reported = false;
    // Set when the map is loaded. Until then nothing is received.
    std::optional<Policy> used;
    Assembler assembler;
    KeptStore kept{cse::messages::kMaxKeptBytes};
    unsigned received = 0;
};

std::vector<NamedHandler> handlers;
Connection connection;

CseMessageHandler HandlerOf(int featureNumber) {
    const FeatureTable table = cse::features::Features();
    for (std::size_t index = 0; index < table.size; ++index) {
        const Feature& feature = table.data[index];
        if (feature.number != featureNumber) {
            continue;
        }
        for (const NamedHandler& named : handlers) {
            if (named.feature == feature.name) {
                return named.handler;
            }
        }
    }
    return nullptr;
}

void Deliver(const Message& message) {
    const CseMessageHandler handler = HandlerOf(message.feature);
    if (handler != nullptr) {
        handler(message);
    }
}

void DeliverRemoval(const KeptKey& key) {
    Message removal;
    removal.feature = key.feature;
    removal.version = key.version;
    removal.slot = key.slot;
    removal.kept = true;
    Deliver(removal);
}

void ReceiveComplete(Message received) {
    const SharedMessage message = cse::messages::Share(std::move(received));
    ++connection.received;
    if (message->kept && !connection.kept.Put(message)) {
        // A server sends less than fits. What the slot holds is out of date, and its feature must not know more than
        // the store, or it would miss a removal.
        const KeptKey key = cse::messages::KeyOf(*message);
        connection.kept.Remove(key);
        DeliverRemoval(key);
        return;
    }
    Deliver(*message);
}

void ForgetKept() {
    const KeptStore::Map forgotten = connection.kept.Messages();
    connection.kept.Clear();
    for (const auto& entry : forgotten) {
        DeliverRemoval(entry.first);
    }
}

void PrintMessages() {
    if (!connection.registered) {
        return;
    }
    std::size_t keptBytes = 0;
    for (const auto& entry : connection.kept.Messages()) {
        keptBytes += entry.second->data.size();
    }
    Con_Printf("Extension messages: %u received, %u kept with %u bytes\n", connection.received,
        static_cast<unsigned>(connection.kept.Messages().size()), static_cast<unsigned>(keptBytes));
    if (connection.reported) {
        Con_Printf("Reported to the server: %s\n", cse::features::WritePolicy(*connection.used).c_str());
    }
}

} // namespace

void CL_InitCseMessages() {
    CL_SetCseStatusEnd(PrintMessages);
}

void CL_ResetCseMessages() {
    connection = {};
}

void CL_NoteCseRegistration(const char* name, int size) {
    if (Q_strcasecmp(name, cse::messages::kUserMessage) == 0) {
        connection.registered = size == kVariableSize;
    }
}

void CL_StartCseMessages(sizebuf_t* buffer) {
    if (!connection.used) {
        connection.used = CL_CseFeaturesInUse();
    }
    if (!connection.registered || cls.passive || !CL_IsOnCseServer()) {
        return;
    }
    // Quotes, because the server would read the comma as an argument of its own.
    const std::string command = std::string(cse::messages::kCapsCommand) + " \"" +
        cse::features::WritePolicy(*connection.used) + '"';
    if (!SZ_HasSpace(buffer, static_cast<int>(command.size() + kCommandExtraBytes))) {
        return;
    }
    MSG_WriteByte(buffer, clc_stringcmd);
    MSG_WriteString(buffer, command.c_str());
    connection.reported = true;
}

int CL_ReceiveCseMessage(const char*, int size, void* data) {
    if (!connection.registered || !connection.used || size < 0) {
        return 1;
    }
    Message message;
    switch (connection.assembler.Receive(data, static_cast<std::size_t>(size), *connection.used, message)) {
        case Received::Nothing:
            break;
        case Received::Message:
            ReceiveComplete(std::move(message));
            break;
        case Received::ForgetKept:
            ForgetKept();
            break;
    }
    return 1;
}

void CL_SetCseMessageHandler(std::string_view feature, CseMessageHandler handler) {
    for (NamedHandler& named : handlers) {
        if (named.feature == feature) {
            named.handler = handler;
            return;
        }
    }
    handlers.push_back({std::string(feature), handler});
}

const KeptStore& CL_CseKeptMessages() {
    return connection.kept;
}
