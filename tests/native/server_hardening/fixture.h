#pragma once

// The production headers, and the engine declarations that have no header.
#include "bspfile.h"
#include "client.h"
#include "cmd.h"
#include "common.h"
#include "conprint.h"
#include "cvar.h"
#include "delta.h"
#include "eiface.h"
#include "engine_edict.h"
#include "enginecallbacks.h"
#include "host.h"
#include "host_cmd.h"
#include "info.h"
#include "keys.h"
#include "mem.h"
#include "net.h"
#include "pr_dlls.h"
#include "protocol.h"
#include "server.h"
#include "server_static.h"
#include "unicode_strtools.h"
#include "world.h"

#include <array>
#include <cfenv>
#include <climits>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <random>
#include <string>
#include <vector>

// Observations and controls of the stand-ins in engine.cpp.
namespace fixture {
extern std::string console;
extern std::string hostname;
extern std::string said;
extern std::string logged;
extern std::string sent;
extern std::string commands;
extern std::string statusLog;
extern std::string resourceFile;
extern std::string configFile;
extern std::vector<int> fragments;
extern std::vector<usercmd_t> moves;
extern int drops;
extern int connects;
extern int disconnects;
extern int customizations;
extern int infoChanges;
extern std::string hltvServerinfo; // What the policy adds for proxies.
extern int newCommands;
extern int leaf;
extern int updates;
extern int commandMilliseconds;
extern bool steamAccepts;
extern bool logoQueued;

void SetArguments( const std::vector<std::string>& values );
}
