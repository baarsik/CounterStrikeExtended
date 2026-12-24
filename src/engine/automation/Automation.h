#pragma once

#include "step_queue.h"

#include <string>

// Lets scripts run commands in the game through files: the inbox and results log of -automation <dir>, and the queue
// that keeps every automation command in order. See docs/vgui-automation.md.
namespace cse::automation {

// Reads -automation, registers the commands and opens the results log. Later calls do nothing.
void Init();

// Reads the inbox and runs engine steps. CEngine::Frame calls it once per frame, before Host_Frame.
void Poll();

// The game was started with -automation <dir>.
bool Active();

StepQueue& Queue();

// Runs the queued steps of one frame, or cancels them when developer is no longer 1.
void RunSteps(Runner runner);

bool DeveloperEnabled();

// Prints a "[vgui] " line to the console and the results log.
void EmitVgui(const std::string& line);

// Queues a console command. False when the command buffer is full. The ticket tells when the command has run.
bool StartConsoleCommand(const std::string& command, int& ticket);
bool ConsoleCommandDone(int ticket);

} // namespace cse::automation
