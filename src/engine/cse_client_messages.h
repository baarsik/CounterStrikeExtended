#pragma once

#include "cse_messages.h"

#include <string_view>

struct sizebuf_s;

// Tells the server which extended features this client uses, and receives their messages. The format is in
// src/public/cse_messages.h.

// Adds the messages to what cse_status prints.
void CL_InitCseMessages();

// For a new connection, map or demo, together with CL_ResetCseFeatures. Forgets what the last server sent, without
// telling the handlers: a feature drops its state of the map itself.
void CL_ResetCseMessages();

// For every user message that the server registers. The size is -1 if it is variable.
void CL_NoteCseRegistration(const char* name, int size);

// Called when the map is loaded, directly before "spawn" is written to the buffer. Fixes the features in use until the
// next reset, and writes the report to the same buffer if the server has registered the user message. The server then
// knows the features when the player enters the game.
void CL_StartCseMessages(sizebuf_s* buffer);

// The handler of the user message. Skips everything that is not for a feature in use.
int CL_ReceiveCseMessage(const char* name, int size, void* data);

// Gets each message of a feature, always in the version in use. A kept message without data means that the server has
// removed what it kept in that slot. A handler must not end the connection or call Host_Error.
using CseMessageHandler = void (*)(const cse::messages::Message& message);

// Sets what handles the messages of a feature of this build. Called once, when the engine starts.
void CL_SetCseMessageHandler(std::string_view feature, CseMessageHandler handler);

// What the server keeps for this map.
const cse::messages::KeptStore& CL_CseKeptMessages();
