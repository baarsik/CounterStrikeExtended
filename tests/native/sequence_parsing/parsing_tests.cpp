#include <cctype>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#if !defined(_WIN32)
#include <strings.h>
#define _stricmp strcasecmp
#endif

using qboolean = int;
#include "Sequence.h"

namespace {
int liveBlocks = 0;
int errors = 0;
std::map<std::string, std::string> files;

void Check(bool condition, const std::string& reason) {
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", reason.c_str());
        std::exit(EXIT_FAILURE);
    }
}
}

struct EngineCallbacks {
    void (*pfnSequenceGet)(const char**, const char**);
    void (*pfnSequencePickSentence)(const char**, int*, int**);
};
EngineCallbacks g_engdstAddrs = {[](const char**, const char**) {}, [](const char**, int*, int**) {}};

// A content error must never end the process.
[[noreturn]] void Sys_Error(const char* format, ...) {
    va_list arguments;
    va_start(arguments, format);
    std::vfprintf(stderr, format, arguments);
    va_end(arguments);
    std::fputs("FAIL: a sequence file ended the process\n", stderr);
    std::exit(EXIT_FAILURE);
}

void Con_Printf(const char*, ...) {
    ++errors;
}

void Con_DPrintf(const char*, ...) {}

int RandomLong(int low, int high) {
    Check(low <= high, "a picked group has sentences");
    return high;
}

void* Mem_Malloc(std::size_t bytes) {
    ++liveBlocks;
    return std::malloc(bytes);
}

void* Mem_ZeroMalloc(std::size_t bytes) {
    ++liveBlocks;
    return std::calloc(1, bytes);
}

void Mem_Free(void* block) {
    Check(block != nullptr, "only live blocks are freed");
    --liveBlocks;
    std::free(block);
}

char* Mem_Strdup(const char* text) {
    if (!text) {
        return nullptr;
    }
    char* copy = static_cast<char*>(Mem_Malloc(std::strlen(text) + 1));
    std::strcpy(copy, text);
    return copy;
}

#define Q_strncpy std::strncpy
#define Q_memset std::memset
#define Q_strcasecmp _stricmp

#include "actual_parser.inc"

namespace {
// Each load has its own exact-size block, as the text ends with one terminator.
std::vector<unsigned char*> loadedFiles;
}

byte* COM_LoadTempFile(char* path, int* length) {
    const auto file = files.find(path);
    if (file == files.end()) {
        return nullptr;
    }
    const std::string& text = file->second;
    byte* bytes = static_cast<byte*>(std::malloc(text.size() + 1));
    std::memcpy(bytes, text.c_str(), text.size() + 1);
    *length = static_cast<int>(text.size());
    loadedFiles.push_back(bytes);
    return bytes;
}

namespace {
void LoadLevel(const std::string& text) {
    files["sequences/level.seq"] = text;
    errors = 0;
    Sequence_OnLevelLoad("level");
    for (unsigned char* bytes : loadedFiles) {
        std::free(bytes);
    }
    loadedFiles.clear();
}

int CountCommands(const char* entryName) {
    const sequenceEntry_s* entry = SequenceGet(nullptr, entryName);
    Check(entry != nullptr, std::string("find entry ") + entryName);
    int count = 0;
    for (const sequenceCommandLine_s* command = entry->firstCommand; command; command = command->nextCommandLine) {
        ++count;
    }
    return count;
}

void CheckGlobalContent() {
    Check(CountCommands("shared") == 2, "the global entry stays loaded");
    int picked = -1;
    const sentenceEntry_s* sentence = SequencePickSentence("GLOBAL_LINE", 0, &picked);
    Check(sentence && picked == 1 && std::strcmp(sentence->data, "second line") == 0, "global sentences stay loaded");
    Check(SequenceGetSentenceByIndex(0) != nullptr && SequenceGetSentenceByIndex(1) != nullptr
        && SequenceGetSentenceByIndex(2) == nullptr, "only the global sentences are counted");
}

void TestValidContent() {
    LoadLevel("// comment\n"
        "$fadein=0.5, holdtime=2\n"
        "%intro\n{\n"
        "$color=1 2 3\n"
        "#text=\"Hello \xC3\xA9\", pause=1.5, speaker=bob\n"
        "@shared, position=0.25 0.75\n"
        "#killtargets=\"door\", firetargets=\"lamp\"\n"
        "}\n"
        "/* block\ncomment */\n"
        "!Sentences\n{\nCT_ALERT0 go go go\nCT_ALERT1 (p90) wait\nCT_OTHER one\n}\n");
    Check(errors == 0, "well-formed text loads without a message");
    const sequenceEntry_s* entry = SequenceGet(nullptr, "INTRO");
    Check(entry != nullptr && std::strcmp(entry->fileName, "level") == 0 && !entry->isGlobal, "find the level entry");
    const sequenceCommandLine_s* text = entry->firstCommand->nextCommandLine->nextCommandLine;
    Check(std::strcmp(text->clientMessage.pMessage, "Hello \xC3\xA9") == 0 && text->delay == 1.5f, "text and pause");
    Check(text->clientMessage.r1 == 1 && text->clientMessage.g1 == 2 && text->clientMessage.b1 == 3, "color");
    Check(text->clientMessage.holdtime == 2.0f && text->clientMessage.fadein == 0.5f, "file defaults");
    Check(std::strcmp(text->speakerName, "bob") == 0, "speaker");
    // Defaults, color, text, its speaker, the gosub, two shared commands, the gosub's position and the last line.
    Check(CountCommands("intro") == 9, "the gosub adds the commands of its target");
    int picked = -1;
    const sentenceEntry_s* sentence = SequencePickSentence("ct_alert", 0, &picked);
    Check(sentence && picked == 1 && std::strcmp(sentence->data, "(p90) wait") == 0, "pick from a level group");
    Check(SequencePickSentence("missing", 0, &picked) == nullptr && picked == 0, "an unknown group has no sentence");
}

std::string Doubling(int levels) {
    std::string text = "%g0\n{\n#pause=1\n}\n";
    for (int level = 1; level <= levels; ++level) {
        const std::string target = "@g" + std::to_string(level - 1) + "\n";
        text += "%g" + std::to_string(level) + "\n{\n" + target + target + "}\n";
    }
    return text;
}

void TestMalformedContent() {
    const std::string valid = "%good\n{\n#pause=1\n}\n!Sentences\n{\nNEW_LINE0 one\n}\n";
    const std::string open = "%bad\n{\n";
    const std::vector<std::string> malformed = {
        "junk", "?", "\x80", "%", "%name", "%name\n(", "%name\n{", "$", "$fadein", "$fadein=", "$fadein=1 x",
        "$pause=1\n",
        "$unknown=1\n", "$fadein=#\n", "$fadein=1,", "!", "!Unknown\n{\n}\n", "!Sentences", "!Sentences\n(",
        "!Sentences\n{",
        "!Sentences\n{\nNAME", "!Sentences\n{\nNAME value", "!Sentences\n{\nNAME\n", "!Sentences\n{\n\x80 value\n}\n",
        "!Sentences\n{\nNAME " + std::string(1024, 'x') + "\n}\n",
        open + "x", open + "#", open + "#pause", open + "#pause=", open + "#pause=$", open + "#pause:1",
        open + "#none=1\n}",
        open + "#text", open + "#text=", open + "#text=word\n}", open + "#text=\"", open + "#text=\"open",
        open + "#text=\"" + std::string(1023, 'x'), open + "#text=\"done\"", open + "#text=\"done\",",
        open + "$pause=1\n}",
        open + "#setdefaults=1\n}", open + "#gosub=", open + "#speaker=", open + "$speaker", open + "@",
        open + "@missing\n}\n",
        open + "@bad\n}\n", open + "#repeat=-1\n}\n", open + "@other\n}\n%other\n{\n@bad\n}\n", Doubling(20)};
    for (const std::string& text : malformed) {
        LoadLevel(valid + text);
        Check(errors > 0, "report the error in: " + text.substr(0, 60));
        Check(SequenceGet(nullptr, "good") == nullptr && SequenceGet(nullptr, "bad") == nullptr
            && SequencePickSentence("NEW_LINE", 0, nullptr) == nullptr, "drop all of: " + text.substr(0, 60));
        CheckGlobalContent();
    }
    // Every cut before the closing brace leaves the sentence block open or absent.
    for (std::size_t length = 0; length + 1 < valid.size(); ++length) {
        LoadLevel(valid.substr(0, length));
        CheckGlobalContent();
    }
}

void TestBounds() {
    // Names without a letter keep their first character as the group instead of searching before the name.
    LoadLevel("!Sentences\n{\n123 digits\n= symbol\n}\n");
    Check(errors == 0 && SequencePickSentence("1", 0, nullptr) && SequencePickSentence("=", 0, nullptr),
        "names without a letter stay inside their buffer");

    const std::string longName(300, 'n');
    LoadLevel("%" + longName + "\n{\n}\n");
    CheckGlobalContent();

    // Ten doublings stay well within the limit.
    LoadLevel(Doubling(10));
    Check(errors == 0 && CountCommands("g10") > 1024, "ordinary nested gosubs still expand");

    LoadLevel("/*");
    LoadLevel("/");
    LoadLevel("//");
    LoadLevel("/*x");
    LoadLevel("");
    Check(errors == 0, "unfinished comments are not errors");
}
}

int main() {
    const std::string global = "%shared\n{\n#pause=3\n}\n"
        "!Sentences\n{\nGLOBAL_LINE0 first line\nGLOBAL_LINE1 second line\n}\n";
    files["sequences/global.seq"] = global + "%broken";
    Sequence_Init();
    Check(errors > 0 && SequenceGet(nullptr, "shared") == nullptr &&
        SequencePickSentence("GLOBAL_LINE", 0, nullptr) == nullptr,
        "a broken global file is dropped as well");
    files["sequences/global.seq"] = global;
    Sequence_Init();
    CheckGlobalContent();

    LoadLevel("%warm\n{\n#pause=1\n}\n");
    LoadLevel("");
    const int globalBlocks = liveBlocks;
    TestValidContent();
    LoadLevel("");
    CheckGlobalContent();
    TestMalformedContent();
    TestBounds();
    // The speaker and listener defaults are the only strings that outlive a load.
    constexpr int DefaultStrings = 256;
    Check(liveBlocks <= globalBlocks + DefaultStrings, "dropped files release their entries, commands and sentences");
    std::puts("PASS sequence content, dropped files, name bounds and gosub limits");
}
