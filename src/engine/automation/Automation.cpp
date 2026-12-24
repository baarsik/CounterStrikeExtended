#include "Automation.h"

#include "json_text.h"

#include "../cmd.h"
#include "../common.h"
#include "../conprint.h"
#include "../cvar.h"
#include "../headless.h"
#include "../sys.h"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <string>
#include <system_error>
#include <vector>
#if defined(_WIN32)
#include <process.h>
#else
#include <unistd.h>
#endif

namespace cse::automation {
namespace {

// Starts the lines of the VGUI toolkit, and those of the inbox and the queue, also when they concern auto_* commands.
constexpr char VguiPrefix[] = "[vgui] ";
// The results of auto_* commands.
constexpr char AutoPrefix[] = "[auto] ";
// The longest line, without its end, that reaches the console whole: Con_Printf formats into 4096 bytes.
constexpr std::size_t MaxConsoleLineBytes = 4094;
// Results are shortened to what qconsole.log takes as well, which formats into 1024 bytes.
constexpr std::size_t MaxConsoleResultBytes = 1022;
constexpr float RequiredDeveloperLevel = 1.0f;
// Launch parameter naming the folder of the command inbox and the results log.
constexpr char AutomationParameter[] = "-automation";
// Launch parameter with the seconds without a new inbox batch or queued step after which the game quits. 0 means never.
constexpr char IdleParameter[] = "-automation-idle";
constexpr char InboxFileName[] = "commands.cfg";
constexpr char ResultsFileName[] = "results.log";
// Its modification time tells scripts that the game still runs frames.
constexpr char HeartbeatFileName[] = "heartbeat";
// Added to the name of a file until it is complete.
constexpr char StagingSuffix[] = ".tmp";
constexpr char ScreenshotExtension[] = ".webp";
// Internal command queued behind a console command to learn when that command has run.
constexpr char ConsoleCommandDoneCommand[] = "_vgui_then_done";
constexpr double InboxPollSeconds = 0.05;
constexpr double HeartbeatSeconds = 1.0;
// Room for any double printed with "%g".
constexpr std::size_t SecondsTextBytes = 32;
// Frames to wait before a screenshot, so that the image shows everything the commands before it did.
constexpr int ScreenshotFrames = 2;
// Console text kept for the result of one auto_run.
constexpr std::size_t MaxCapturedBytes = 64 * 1024;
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
ClientHooks g_hooks{};
double g_nextHeartbeat = 0.0;
double g_idleLimitSeconds = 0.0;
// Why the idle limit could not be read; reported once the results log is open.
std::string g_idleProblem;
IdleTimer g_idle;

// A console command of auto_run and what it has printed.
struct CommandRun {
    int ticket = 0;
    std::string output;
    bool truncated = false;
};
// Expires with the queued step that owns the run. That is at the end of the frame, not when the ticket completes: a
// command such as map runs the command buffer, completion command included, long before it is finished itself.
std::weak_ptr<CommandRun> g_commandRun;
// An automation line is being printed. It is not output of the running command.
bool g_emitting = false;

// Writes the whole line to the results log, and as much of it to the console as fits there with its end.
void EmitLine(const std::string& line, std::size_t maxConsoleBytes) {
    g_emitting = true;
    Con_Printf("%s\n", Shortened(line, maxConsoleBytes).c_str());
    g_emitting = false;
    if (g_results) {
        std::fprintf(g_results, "%s\n", line.c_str());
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
    if (!g_idleProblem.empty()) {
        EmitVgui("fail automation: " + g_idleProblem);
    }
    return true;
}

// The value of -automation. Empty when it is missing.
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

void ReadIdleLimit() {
    const int parameter = COM_CheckParm(IdleParameter);
    if (parameter <= 0) {
        return;
    }
    const std::string value = parameter + 1 < com_argc && com_argv[parameter + 1] ? com_argv[parameter + 1] : "";
    char* end = nullptr;
    const double seconds = std::strtod(value.c_str(), &end);
    if (value.empty() || *end != '\0' || !std::isfinite(seconds) || seconds < 0.0) {
        g_idleProblem = std::string(IdleParameter) + " needs a number of seconds, not " + JsonQuote(value) +
                        "; the game will not quit when idle";
        return;
    }
    g_idleLimitSeconds = seconds;
}

void PollInbox(double now) {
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
    g_idle.Restart(now);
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

void UpdateHeartbeat(double now) {
    if (now < g_nextHeartbeat) {
        return;
    }
    g_nextHeartbeat = now + HeartbeatSeconds;
    // Writing a byte changes the modification time on every file system.
    if (std::FILE* file = std::fopen((g_directory + "/" + HeartbeatFileName).c_str(), "wb")) {
        std::fputc('\n', file);
        std::fclose(file);
    }
}

// Quits a game that its script has left behind.
void CheckIdle(double now) {
    // The count starts at the first frame, not at the start of loading.
    if (!g_idle.Expired(now, Queue().Empty(), g_idleLimitSeconds) || g_idleLimitSeconds <= 0.0) {
        return;
    }
    if (AddConsoleText("quit\n")) {
        char seconds[SecondsTextBytes];
        std::snprintf(seconds, sizeof(seconds), "%g", g_idleLimitSeconds);
        EmitVgui(std::string("automation idle for ") + seconds + " seconds; quitting");
        g_idleLimitSeconds = 0.0;
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Commands

bool CheckDeveloper(const char* verb) {
    if (!DeveloperEnabled()) {
        EmitFail(verb, "automation needs developer 1");
        return false;
    }
    return true;
}

// Everything after the command name as written, without spaces around it. Cmd_Argv would lose quotes and split at
// commas.
std::string ArgumentText() {
    const char* raw = Cmd_Args();
    std::string text = raw ? raw : "";
    while (!text.empty() && static_cast<unsigned char>(text.back()) <= ' ') {
        text.pop_back();
    }
    return text;
}

void RunCommand() {
    const char* verb = "run";
    if (!CheckDeveloper(verb)) {
        return;
    }
    const std::string command = ArgumentText();
    if (command.empty()) {
        EmitFail(verb, "needs a console command");
        return;
    }
    if (WaitsInQueue(command)) {
        EmitFail(verb, "cannot run a vgui_ or auto_ command, whose result would come after its own; send that "
                       "command itself");
        return;
    }
    auto run = std::make_shared<CommandRun>();
    Queue().Enqueue(Step{verb, Runner::Engine, false, [verb, command, run](int frame) {
        if (frame == 0) {
            if (!StartConsoleCommand(command, run->ticket)) {
                EmitFail(verb, "the console command buffer is full; the command was not run");
                return StepResult::Done;
            }
            g_commandRun = run;
            return StepResult::Running;
        }
        if (!ConsoleCommandDone(run->ticket)) {
            return StepResult::Running;
        }
        EmitOk(verb, "{\"output\":" + JsonQuote(run->output) + ",\"truncated\":" +
                         (run->truncated ? "true" : "false") + "}");
        return StepResult::Done;
    }});
}

// A name without a folder that every file system accepts, such as menu.webp.
bool IsScreenshotName(const std::string& name) {
    const std::string extension = ScreenshotExtension;
    if (name.size() <= extension.size() || name.front() == '.' ||
        name.compare(name.size() - extension.size(), extension.size(), extension) != 0) {
        return false;
    }
    const std::string reserved = "/\\:*?\"<>|";
    return std::none_of(name.begin(), name.end(), [&reserved](char character) {
        return static_cast<unsigned char>(character) < ' ' || reserved.find(character) != std::string::npos;
    });
}

// The cause of a failed file operation. Never empty, also when the C library gives none.
std::error_code LastFileError() {
    return std::error_code(errno != 0 ? errno : EIO, std::generic_category());
}

// Writes under a temporary name first, so that a script never reads half a file.
std::error_code WriteWholeFile(const std::string& path, const std::vector<unsigned char>& content) {
    const std::string staging = path + StagingSuffix;
    std::FILE* file = std::fopen(staging.c_str(), "wb");
    if (!file) {
        return LastFileError();
    }
    std::error_code error;
    if (std::fwrite(content.data(), 1, content.size(), file) != content.size()) {
        error = LastFileError();
    }
    if (std::fclose(file) != 0 && !error) {
        error = LastFileError();
    }
    if (!error) {
        std::filesystem::rename(staging, path, error);
    }
    if (error) {
        std::remove(staging.c_str());
    }
    return error;
}

void ScreenshotCommand() {
    const char* verb = "screenshot";
    if (!CheckDeveloper(verb)) {
        return;
    }
    const std::string name = ArgumentText();
    if (!IsScreenshotName(name)) {
        EmitFail(verb, "the name must be a plain .webp file name");
        return;
    }
    auto firstFrame = std::make_shared<int>(0);
    Queue().Enqueue(Step{verb, Runner::Engine, true, [verb, name, firstFrame](int frame) {
        if (frame == 0) {
            *firstFrame = host_framecount;
        }
        if (host_framecount - *firstFrame < ScreenshotFrames) {
            return StepResult::Running;
        }
        std::vector<unsigned char> webp;
        int width = 0;
        int height = 0;
        std::string error = "this game draws no image";
        if (!g_hooks.captureScreenshot || !g_hooks.captureScreenshot(webp, width, height, error)) {
            EmitFail(verb, error);
            return StepResult::Done;
        }
        const std::string path = g_directory + "/" + name;
        if (const std::error_code writeError = WriteWholeFile(path, webp)) {
            EmitFail(verb, "cannot write " + path + ": " + writeError.message());
            return StepResult::Done;
        }
        EmitOk(verb, "{\"file\":" + JsonQuote(name) + ",\"width\":" + std::to_string(width) + ",\"height\":" +
                         std::to_string(height) + "}");
        return StepResult::Done;
    }});
}

void WindowCommand() {
    const char* verb = "window";
    if (!CheckDeveloper(verb)) {
        return;
    }
    const std::string action = ArgumentText();
    if (action != "show" && action != "hide") {
        EmitFail(verb, "needs show or hide");
        return;
    }
    const bool shown = action == "show";
    Queue().Enqueue(Step{verb, Runner::Engine, true, [verb, shown](int) {
        if (!g_hooks.setWindowShown || !g_hooks.setWindowShown(shown)) {
            EmitFail(verb, "the game was not started with -headless");
            return StepResult::Done;
        }
        EmitOk(verb, std::string("{\"shown\":") + (shown ? "true" : "false") + "}");
        return StepResult::Done;
    }});
}

void PingCommand() {
    const char* verb = "ping";
    if (!CheckDeveloper(verb)) {
        return;
    }
    Queue().Enqueue(Step{verb, Runner::Engine, true, [verb](int) {
#if defined(_WIN32)
        const int processId = _getpid();
#else
        const int processId = static_cast<int>(getpid());
#endif
        EmitOk(verb, "{\"pid\":" + std::to_string(processId) + ",\"headless\":" +
                         (headless::Enabled() ? "true" : "false") + "}");
        return StepResult::Done;
    }});
}

struct CommandEntry {
    const char* name;
    xcommand_t function;
};

} // namespace

void Init() {
    if (g_initialized) {
        return;
    }
    g_initialized = true;
    // Servers cannot stuff this command into a client.
    Cmd_AddCommandWithFlags(const_cast<char*>(ConsoleCommandDoneCommand), ConsoleCommandDone_f, CMD_FLAG_PRIVILEGED);
    g_directory = AutomationDirectory();
    if (!Active()) {
        return;
    }
    static const CommandEntry commands[] = {
        {"auto_run", RunCommand},
        {"auto_screenshot", ScreenshotCommand},
        {"auto_window", WindowCommand},
        {"auto_ping", PingCommand},
    };
    for (const CommandEntry& command : commands) {
        Cmd_AddCommandWithFlags(const_cast<char*>(command.name), command.function, CMD_FLAG_PRIVILEGED);
    }
    ReadIdleLimit();
    OpenResults();
}

void Poll() {
    Queue().BeginFrame();
    if (Active()) {
        const double now = Sys_FloatTime();
        UpdateHeartbeat(now);
        PollInbox(now);
        CheckIdle(now);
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
    EmitLine(VguiPrefix + line, MaxConsoleLineBytes);
}

void EmitOk(const std::string& verb, const std::string& json) {
    EmitLine(AutoPrefix + ("ok " + verb + " " + json), MaxConsoleResultBytes);
}

void EmitFail(const std::string& verb, const std::string& reason) {
    Queue().Fail([line = AutoPrefix + ("fail " + verb + ": " + reason)] {
        EmitLine(line, MaxConsoleResultBytes);
    });
}

void OnConsoleText(const char* text) {
    if (g_emitting) {
        return;
    }
    const std::shared_ptr<CommandRun> run = g_commandRun.lock();
    if (!run || run->truncated) {
        return;
    }
    run->output += text;
    if (run->output.size() > MaxCapturedBytes) {
        run->output.resize(WholeCharacterBytes(run->output, MaxCapturedBytes));
        run->truncated = true;
    }
}

void SetClientHooks(const ClientHooks& hooks) {
    g_hooks = hooks;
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
