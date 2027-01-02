// The client's side for tests that also run the AMXX module: the production code that reads the server's features,
// reports the ones in use and receives extension messages. It stays apart, because the engine and the AMXX SDK have
// different types of the same names.
#pragma once

#include "cse_messages.h"

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace joined_client {

using Bytes = std::vector<std::uint8_t>;
using Arguments = std::vector<std::string>;

constexpr int kNewestSmoke = 2;

// Once, as when the game starts.
void Start();

// Joins a server whose first answer is this console command, or empty. smokeVersion is the newest version of
// example_smoke that this build of the client knows. Returns the commands that it sends before it enters the game, as
// the server's engine reads them.
std::vector<Arguments> Join(const std::string& serverCommand, int smokeVersion = kNewestSmoke);

void ReceivePart(Bytes part);

// The ordinary messages that the features have received since the last call.
std::vector<cse::messages::Message> TakeOrdinary();

// What the features know from kept messages.
std::map<cse::messages::KeptKey, Bytes> KnownToFeatures();
// What the client would give a feature that asks.
std::map<cse::messages::KeptKey, Bytes> Kept();

} // namespace joined_client
