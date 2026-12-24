#include "Automation.h"

#include "json_text.h"

#include "../cmd.h"
#include "../common.h"
#include "../conprint.h"
#include "../cvar.h"
#include "../sys.h"

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace cse::automation {
namespace {

// Every line of the VGUI toolkit starts with this, so logs can be filtered for it.
constexpr char VguiPrefix[] = "[vgui] ";
constexpr float RequiredDeveloperLevel = 1.0f;
// Launch parameter naming the folder of the command inbox and the results log.
constexpr char AutomationParameter[] = "-automation";
constexpr char InboxFileName[] = "commands.cfg";
constexpr char ResultsFileName[] = "results.log";
// Internal command queued behind a console command to learn when that command has run.
constexpr char ConsoleCommandDoneCommand[] = "_vgui_then_done";
constexpr double InboxPollSeconds = 0.05;
// The console command buffer holds 16 KiB, and other commands may already be waiting in it.
constexpr std::size_t MaxInboxBytes = 8 * 1024;
// The inbox is read in pieces of this size.
constexpr std::size_t InboxReadChunkBytes = 4096;
// The console copies each command into a 1024-byte line buffer and cuts longer commands short.
constexpr std::size_t MaxCommandLineBytes = 1023;

bool g_initialized = false;
// The directory passed with -automation. The inbox opens once the results log in it can be created.
std::string g_directory;
std::string g_inboxPath;
std::FILE* g_results = nullptr;
double g_nextInboxPoll = 0.0;
bool g_reportedInboxWaiting = false;
bool g_reportedResultsFailure = false;
// Tickets of console commands that were queued and that have run.
int g_commandsIssued = 0;
int g_commandsCompleted = 0;

void EmitLine(const char* prefix, const std::string& line) {
    Con_Printf("%s%s\n", prefix, line.c_str());
    if (g_results) {
        std::fprintf(g_results, "%s%s\n", prefix, line.c_str());
        std::fflush(g_results);
    }
}

// Appends text to the console command buffer. The engine drops text that does not fit, without telling the caller,
// so this checks first and reports whether the text was added.
bool AddConsoleText(const std::string& text) {
    if (static_cast<std::size_t>(cmd_text.cursize) + text.size() >= static_cast<std::size_t>(cmd_text.maxsize)) {
        return false;
    }
    Cbuf_AddText(text.c_str());
    return true;
}

// The longest command in console text, split the way the console splits it: at line ends and at semicolons
// outside double quotes.
std::size_t LongestCommandBytes(const std::string& text) {
    std::size_t longest = 0;
    std::size_t length = 0;
    bool quoted = false;
    for (char character : text) {
        if (character == '"') {
            quoted = !quoted;
        }
        if (character == '\n' || (character == ';' && !quoted)) {
            longest = std::max(longest, length);
            length = 0;
            // The console counts quotes from the start of each command.
            quoted = false;
            continue;
        }
        ++length;
    }
    return std::max(longest, length);
}

// Runs after a console command started by StartConsoleCommand.
void ConsoleCommandDone_f() {
    g_commandsCompleted = std::max(g_commandsCompleted, std::atoi(Cmd_Argv(1)));
}

// ---------------------------------------------------------------------------------------------------------------------
// Inbox

// Opens the results log, which also starts inbox polling. A script may create the directory after the game starts,
// so a failure is reported once and retried on later polls.
bool OpenResults() {
    if (g_results) {
        return true;
    }
    const std::string resultsPath = g_directory + "/" + ResultsFileName;
    g_results = std::fopen(resultsPath.c_str(), "a");
    if (!g_results) {
        if (!g_reportedResultsFailure) {
            EmitVgui("fail automation: cannot open " + resultsPath + "; retrying until the directory exists");
            g_reportedResultsFailure = true;
        }
        return false;
    }
    g_inboxPath = g_directory + "/" + InboxFileName;
    EmitVgui("automation inbox " + JsonQuote(g_inboxPath) + " results " + JsonQuote(resultsPath));
    return true;
}

// Reads -automation <dir>. Empty without a directory.
std::string AutomationDirectory() {
    const int parameter = COM_CheckParm(AutomationParameter);
    if (parameter <= 0 || parameter + 1 >= com_argc || !com_argv[parameter + 1] || com_argv[parameter + 1][0] == '-') {
        return std::string();
    }
    std::string directory = com_argv[parameter + 1];
    while (!directory.empty() && (directory.back() == '/' || directory.back() == '\\')) {
        directory.pop_back();
    }
    return directory;
}

void PollInbox() {
    const double now = Sys_FloatTime();
    if (now < g_nextInboxPoll) {
        return;
    }
    g_nextInboxPoll = now + InboxPollSeconds;
    if (!OpenResults()) {
        return;
    }
    std::FILE* file = std::fopen(g_inboxPath.c_str(), "rb");
    if (!file) {
        g_reportedInboxWaiting = false;
        return;
    }
    if (!DeveloperEnabled()) {
        std::fclose(file);
        if (!g_reportedInboxWaiting) {
            EmitVgui("fail automation: commands are waiting in the inbox; set developer 1 to run them");
            g_reportedInboxWaiting = true;
        }
        return;
    }
    std::string text;
    char buffer[InboxReadChunkBytes];
    std::size_t read = 0;
    // Reading stops once the text passes the limit, so any oversized file is detected and rejected whole.
    while (text.size() <= MaxInboxBytes && (read = std::fread(buffer, 1, sizeof(buffer), file)) > 0) {
        text.append(buffer, read);
    }
    std::fclose(file);
    std::remove(g_inboxPath.c_str());
    if (text.size() > MaxInboxBytes) {
        EmitVgui("fail automation: inbox file is larger than " + std::to_string(MaxInboxBytes) + " bytes");
        return;
    }
    if (LongestCommandBytes(text) > MaxCommandLineBytes) {
        EmitVgui("fail automation: the inbox has a command longer than " + std::to_string(MaxCommandLineBytes) +
                 " bytes, which the console would cut short; nothing in it was run");
        return;
    }
    if (!AddConsoleText(text + "\n")) {
        EmitVgui("fail automation: the console command buffer is full; nothing in the inbox was run");
    }
}

} // namespace

void Init() {
    if (g_initialized) {
        return;
    }
    g_initialized = true;
    // Servers cannot stuff this command into a client.
    Cmd_AddCommandWithFlags(const_cast<char*>(ConsoleCommandDoneCommand), ConsoleCommandDone_f, CMD_FLAG_PRIVILEGED);
    g_directory = AutomationDirectory();
    if (Active()) {
        OpenResults();
    }
}

void Poll() {
    Queue().BeginFrame();
    if (Active()) {
        PollInbox();
    }
    RunSteps(Runner::Engine);
}

bool Active() {
    return !g_directory.empty();
}

StepQueue& Queue() {
    static StepQueue queue(EmitVgui);
    return queue;
}

void RunSteps(Runner runner) {
    if (!DeveloperEnabled()) {
        Queue().Cancel("developer is no longer 1");
        return;
    }
    Queue().Run(runner);
}

bool DeveloperEnabled() {
    return developer.value >= RequiredDeveloperLevel;
}

void EmitVgui(const std::string& line) {
    EmitLine(VguiPrefix, line);
}

bool StartConsoleCommand(const std::string& command, int& ticket) {
    // The engine runs the command buffer later in the frame. A completion command queued behind the console command
    // tells when it has run, even if the command itself waits.
    ticket = ++g_commandsIssued;
    return AddConsoleText(command + "\n" + ConsoleCommandDoneCommand + " " + std::to_string(ticket) + "\n");
}

bool ConsoleCommandDone(int ticket) {
    return g_commandsCompleted >= ticket;
}

} // namespace cse::automation
