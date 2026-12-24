#pragma once

#include "step_queue.h"

#include <string>
#include <vector>

// Lets scripts run commands in the game through files: the inbox and results log of -automation <dir>, the queue that
// keeps every automation command in order, and the auto_* commands. See docs/vgui-automation.md.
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

// Prints "[auto] ok <verb> <json>".
void EmitOk(const std::string& verb, const std::string& json);

// Prints "[auto] fail <verb>: <reason>" when its turn comes, and skips the commands queued after it.
void EmitFail(const std::string& verb, const std::string& reason);

// Con_Printf and Con_DPrintf pass what they print, for the result of auto_run.
void OnConsoleText(const char* text);

// What needs the renderer and the window, which a dedicated server does not have.
struct ClientHooks {
    // Encodes the last complete frame.
    bool (*captureScreenshot)(std::vector<unsigned char>& webp, int& width, int& height, std::string& error);
    // False when the game was not started with -headless.
    bool (*setWindowShown)(bool shown);
};
void SetClientHooks(const ClientHooks& hooks);

// Queues a console command. False when the command buffer is full. The ticket tells when the command has run.
bool StartConsoleCommand(const std::string& command, int& ticket);
bool ConsoleCommandDone(int ticket);

} // namespace cse::automation
