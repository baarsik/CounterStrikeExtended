// In-memory engine services for the complete network channel source.
#pragma once

#include "net.h"

#include <cstddef>
#include <map>
#include <set>
#include <string>
#include <vector>

struct FixtureFile {
    std::string bytes;
    int time = 1;
    bool directory = false;
};

extern std::map<std::string, FixtureFile> gameFiles;
extern std::map<std::string, std::string> downloadedFiles;
extern std::set<std::string> reservedFiles;    // Files that an HTTP download holds in reserve.
extern std::vector<std::string> sentPackets;
extern std::string consoleText;
extern bool storeWrites;       // A file cannot be opened for writing when false.
extern int shortWriteBytes;    // Bytes missing from every write to a game file.
extern std::size_t liveAllocations;
extern int openFiles;
extern int filesWritten;

void ReceivePacket(const std::string& packet, const netadr_t& from);

// Declared by the engine sources that call them.
int Netchan_CreateFileFragments(qboolean server, netchan_t* channel, char* filename);
