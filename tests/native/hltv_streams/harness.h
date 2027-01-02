#pragma once

#include "common/IBaseSystem.h"
#include "common/native/BaseSystemModule.h"
#include "launcher/public/filesystem.h"

#include <cstdint>
#include <cstring>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

using Bytes = std::vector<unsigned char>;

inline void Require(bool condition, const std::string& message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

// Runs a scenario by name; the table is terminated by a null name.
struct Scenario {
    const char* name;
    void (*run)();
};
int RunScenarios(const Scenario* const* tables, const char* name);
extern const Scenario commonScenarios[];

// Files live in memory; names that are not there can be read from disk for the replay tools.
class MemoryFileSystem : public IFileSystem {
public:
    std::map<std::string, Bytes> files;
    bool allowDisk = false;

    void Mount() override {}
    void Unmount() override {}
    void RemoveAllSearchPaths() override {}
    void AddSearchPath(const char*, const char*) override {}
    bool RemoveSearchPath(const char*) override { return false; }
    void RemoveFile(const char*, const char*) override {}
    void CreateDirHierarchy(const char*, const char*) override {}
    bool FileExists(const char* name) override { return files.count(name) != 0; }
    bool IsDirectory(const char*) override { return false; }
    FileHandle_t Open(const char* name, const char* options, const char* pathID = nullptr) override;
    void Close(FileHandle_t file) override;
    void Seek(FileHandle_t file, int position, FileSystemSeek_t origin) override;
    unsigned int Tell(FileHandle_t file) override;
    unsigned int Size(FileHandle_t file) override;
    unsigned int Size(const char*) override { return 0; }
    int GetFileTime(const char*) override { return 0; }
    void FileTimeToString(char*, int, long) override {}
    bool IsOk(FileHandle_t) override { return true; }
    void Flush(FileHandle_t) override {}
    bool EndOfFile(FileHandle_t file) override { return Tell(file) >= Size(file); }
    int Read(void* buffer, int size, FileHandle_t file) override;
    int Write(const void* buffer, int size, FileHandle_t file) override;
    char* ReadLine(char*, int, FileHandle_t) override { return nullptr; }
    int FPrintf(FileHandle_t, char*, ...) override { return 0; }
    void* GetReadBuffer(FileHandle_t, int*, bool) override { return nullptr; }
    void ReleaseReadBuffer(FileHandle_t, void*) override {}
    const char* FindFirst(const char*, FileFindHandle_t*, const char* = nullptr) override { return nullptr; }
    const char* FindNext(FileFindHandle_t) override { return nullptr; }
    bool FindIsDirectory(FileFindHandle_t) override { return false; }
    void FindClose(FileFindHandle_t) override {}
    void GetLocalCopy(const char*) override {}
    const char* GetLocalPath(const char*, char*, int) override { return nullptr; }
    char* ParseFile(char*, char*, bool*) override { return nullptr; }
    bool FullPathToRelativePath(const char*, char*) override { return false; }
    bool GetCurrentDirectory(char*, int) override { return false; }
    void PrintOpenedFiles() override {}
    void SetWarningFunc(void (*)(const char*, ...)) override {}
    void SetWarningLevel(FileWarningLevel_t) override {}
    void LogLevelLoadStarted(const char*) override {}
    void LogLevelLoadFinished(const char*) override {}
    int HintResourceNeed(const char*, int) override { return 0; }
    int PauseResourcePreloading() override { return 0; }
    int ResumeResourcePreloading() override { return 0; }
    int SetVBuf(FileHandle_t, char*, int, long) override { return 0; }
    void GetInterfaceVersion(char*, int) override {}
    bool IsFileImmediatelyAvailable(const char*) override { return true; }
    WaitForResourcesHandle_t WaitForResources(const char*) override { return 0; }
    bool GetWaitForResourcesProgress(WaitForResourcesHandle_t, float*, bool*) override { return false; }
    void CancelWaitForResources(WaitForResourcesHandle_t) override {}
    bool IsAppReadyForOfflinePlay(int) override { return true; }
    bool AddPackFile(const char*, const char*) override { return false; }
    FileHandle_t OpenFromCacheForRead(const char*, const char*, const char* = nullptr) override { return nullptr; }
    void AddSearchPathNoWrite(const char*, const char*) override {}
    int GetFileModificationTime(const char*) override { return 0; }
};

// Keeps what the code under test prints and counts the errors that would stop the whole program.
class TestSystem : public IBaseSystem, public BaseSystemModule {
public:
    MemoryFileSystem fileSystem;
    std::map<std::string, ISystemModule*> modules;
    std::string printed;
    int fatalErrors = 0;
    double time = 1.0;

    void* QueryInterface(const char* name) override;
    double GetTime() override { return time; }
    unsigned int GetTick() override { return 0; }
    void SetFPS(float) override {}
    void Printf(char* format, ...) override;
    void DPrintf(char* format, ...) override;
    void RedirectOutput(char*, int) override {}
    IFileSystem* GetFileSystem() override { return &fileSystem; }
    unsigned char* LoadFile(const char* name, int* length) override;
    void FreeFile(unsigned char* buffer) override;
    void SetTitle(char*) override {}
    void SetStatusLine(char*) override {}
    void ShowConsole(bool) override {}
    void LogConsole(char*) override {}
    bool InitVGUI(IVGuiModule*) override { return false; }
#ifdef _WIN32
    void* GetPanel() override { return nullptr; }
#endif
    bool RegisterCommand(char*, ISystemModule*, int) override { return true; }
    void GetCommandMatches(char*, ObjectList*) override {}
    void ExecuteString(char*) override {}
    void ExecuteFile(char*) override {}
    void Errorf(char* format, ...) override;
    char* CheckParam(char* name) override;
    bool AddModule(ISystemModule*, char*) override { return true; }
    ISystemModule* GetModule(char* name, char*, char*) override;
    bool RemoveModule(ISystemModule* module) override;
    void Stop() override {}
    char* COM_GetBaseDir() override { return const_cast<char*>("/game"); }
};

// Little-endian bytes and the least-significant-bit-first fields of the network protocol, written without the code
// under test.
class Writer {
public:
    Bytes bytes;

    Writer& Byte(int value);
    Writer& Short(int value);
    Writer& Long(std::uint32_t value);
    Writer& Float(float value);
    Writer& String(const std::string& text);
    Writer& Raw(const Bytes& data);
    Writer& Fill(std::size_t count, int value);
    Writer& Bits(std::uint32_t value, int count);
    // Pads the current bit field to a byte.
    Writer& End();

private:
    int m_Bit = 0;
};

struct DeltaField {
    std::uint32_t type;
    std::string name;
    int offset;
    int size;
    int bits;
    float scale = 1.0f;
};

constexpr std::uint32_t DeltaByte = 1;
constexpr std::uint32_t DeltaShort = 2;
constexpr std::uint32_t DeltaFloat = 4;
constexpr std::uint32_t DeltaInteger = 8;
constexpr std::uint32_t DeltaString = 128;

void WriteDeltaDescription(Writer& out, const std::string& name, const std::vector<DeltaField>& fields,
    int declaredCount = -1);

// One recorded packet or block of a demo file.
struct DemoFileBuilder {
    Writer body;
    int sequence = 1;

    DemoFileBuilder();
    void Block(int command, float time, const Bytes& data);
    void Packet(float time, const Bytes& message);
    Bytes Finish() const;
};

// A small but complete session: descriptions, baselines, one full and one delta frame.
struct SessionOptions {
    int maxClients = 4;
    int playerNumber = 0;
    std::string gameDirectory = "cstrike";
    std::string level = "maps/de_test.bsp";
    std::string userMessage = "SayText";
    // Commands of the server, in the order of its reply to a client that joins.
    std::vector<std::string> commands;
};
Bytes StuffText(const std::string& command);
Bytes ServerInfo(const SessionOptions& options = {});
Bytes Descriptions();
Bytes Baselines();
Bytes Signon(const SessionOptions& options = {});
Bytes FullFrame(float time);
Bytes DeltaFrame(float time, int previousSequence);
constexpr int SessionSayText = 76;
constexpr int SessionEntities = 2;
