#pragma once

#include "tracked_memory.h"

#include "client.h"
#include "common.h"
#include "conprint.h"
#include "cvar.h"
#include "engine_apiproxy.h"
#include "filesystem.h"
#include "host.h"
#include "mem.h"
#include "net.h"
#include "protocol.h"
#include "server.h"
#include "sys.h"

#include <cstddef>
#include <string>

int Netchan_CreateFileFragments(qboolean server, netchan_t* channel, char* filename);

namespace stand_in {
// Forgets the files, the settings and the packet that is put together from parts.
void ResetNetwork(bool serverReceives);

// Puts a datagram into net_message as the socket code does. False if it was only a part of a packet, or not a packet.
bool ReceiveDatagram(const unsigned char* data, std::size_t size, const netadr_t& from);

// A file that a player may download.
void AddFile(const char* name, const std::string& content);
void RemoveFiles();
}
