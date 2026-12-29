#ifndef CSEXTENDED_REHLDS_H
#define CSEXTENDED_REHLDS_H

#include <string>

// The module's link to ReHLDS. Uses only the interface that ReHLDS publishes for add-ons.

enum class RehldsResult { Ok, Missing, WrongVersion };

// Finds the interface in the running server. Until it returns Ok the other functions do nothing.
RehldsResult RehldsConnect();

// Returns the console command to send to a player, 1 to maxClients, or an empty string for none.
using JoinCommand = std::string (*)(int player);

// Called after the console command "serverinfo". ReHLDS then sends serverinfo to everybody, also when it is unchanged.
using ServerinfoSent = void (*)();

// Sends the command to every player who joins, together with the first data about the map. The player's client has it
// before it starts loading.
void RehldsHook(JoinCommand command, ServerinfoSent sent);
void RehldsUnhook();

#endif
