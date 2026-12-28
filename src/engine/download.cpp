// HTTP resource downloads over Steam HTTP.
//
// CL_BatchResourceRequest queues every missing resource when the server supplied a download location, marks the
// server/map pair, disconnects and calls CL_BeginHTTPDownloads. When the batch finishes, the client issues retry;
// files still missing then fall back to UDP because the marked pair disables HTTP for that connection.
//
// The request manager (http_download_steam.cpp and http_download_policy.cpp) ports the behavior of
// CS-NextClient/NextClient revision 27f2f6729c8c4c663c64b007e823f2df695d6281 (retrieved 2026-12-04),
// nextclient/engine_mini/src/client/http_download/. Upstream supplied no repository-wide license file at this
// revision; this note does not add or change its licensing terms.
//
// An interrupted download continues from "<file>.http.part" in the download directory; see http_download_partial.h.

#include "client.h"
#include "cmd.h"
#include "common.h"
#include "conprint.h"
#include "controls.h"
#include "cvar.h"
#include "filesystem.h"
#include "host.h"
#include "server.h"
#include "unicode_strtools.h"
#include "vgui_intwrap2.h"
#include "http_download_steam.h"
#include "../external/steamworks/isteamhttp.h"
#include "../external/steamworks/steam_api_common.h"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#if defined(__APPLE__) && defined(CSE_DEDICATED_ENGINE) && defined(CSE_OWNED_STEAM_PROVIDER)
extern "C" void CseSteamCallResultDelivered(CCallbackBase* callback, SteamAPICall_t call);
#endif

// Defaults match http_download::kDefaultMaxActiveRequests and kDefaultMaxRetries; values are clamped on use.
cvar_t http_max_active_requests = { "http_max_active_requests", "5", FCVAR_ARCHIVE };
cvar_t http_max_requests_retries = { "http_max_requests_retries", "3", FCVAR_ARCHIVE };

namespace {

constexpr const char* kDownloadPathId = "GAMEDOWNLOAD";
constexpr const char* kProgressPhase = "Http";
constexpr const char* kLocalServerName = "local";
constexpr const char* kFilesToken = "#CSE_HttpDownload_Files";
constexpr const char* kRateToken = "#CSE_HttpDownload_Rate";
constexpr const char* kKilobytesPerSecondToken = "#CSE_Unit_KBps";
constexpr const char* kMegabytesPerSecondToken = "#CSE_Unit_MBps";
constexpr const char* kDecimalSeparatorToken = "#CSE_Number_DecimalSeparator";
constexpr int kFilesParameters = 3;
constexpr int kRateParameters = 2;
// The HTTP loading dialog shows the totals before this separator and the speed and time left on a second line.
constexpr char kStatusLineSeparator = '\n';
constexpr std::size_t kStatusLineChars = 256;
constexpr std::size_t kSpeedChars = 64;
constexpr std::size_t kMaxUtf8SequenceBytes = 4;
// The engine's file functions take an element size and a count, which must be 1.
constexpr int kFileElements = 1;

template <class T, class P> class CMultipleCallResults : public CCallbackBase {
public:
    // The call handle identifies the request when an I/O failure leaves the payload invalid.
    using func_t = void (T::*)(P*, bool, SteamAPICall_t);

    CMultipleCallResults(T* object, func_t function)
        : m_object(object), m_function(function) {
        m_nCallbackFlags = 0;
        m_iCallback = P::k_iCallback;
    }

    ~CMultipleCallResults() {
        for (SteamAPICall_t call : m_calls) {
            SteamAPI_UnregisterCallResult(this, call);
        }
    }

    void Track(SteamAPICall_t call) {
        m_calls.insert(call);
        SteamAPI_RegisterCallResult(this, call);
    }

    void Untrack(SteamAPICall_t call) {
        if (m_calls.erase(call) != 0) {
            SteamAPI_UnregisterCallResult(this, call);
        }
    }

    void Run(void* param) override {
        (m_object->*m_function)(static_cast<P*>(param), false, 0);
    }

    void Run(void* param, bool ioFailure, SteamAPICall_t call) override {
        if (m_calls.erase(call) == 0) {
            return;
        }
#if defined(__APPLE__) && defined(CSE_DEDICATED_ENGINE) && defined(CSE_OWNED_STEAM_PROVIDER)
        CseSteamCallResultDelivered(this, call);
#endif
        (m_object->*m_function)(static_cast<P*>(param), ioFailure, call);
    }

    int GetCallbackSizeBytes() override {
        return sizeof(P);
    }

private:
    std::set<SteamAPICall_t> m_calls;
    T* m_object;
    func_t m_function;
};

class EngineFileReader final : public http_download::DownloadReader {
public:
    explicit EngineFileReader(FileHandle_t file)
        : m_file(file) {
    }

    ~EngineFileReader() override {
        FS_Close(m_file);
    }

    std::uint64_t Size() const override {
        return FS_Size(m_file);
    }

    std::size_t Read(std::uint8_t* buffer, std::size_t size) override {
        const int read = FS_Read(buffer, static_cast<int>(size), kFileElements, m_file);
        return read > 0 ? static_cast<std::size_t>(read) : 0;
    }

private:
    FileHandle_t m_file;
};

class EngineFileWriter final : public http_download::DownloadWriter {
public:
    explicit EngineFileWriter(FileHandle_t file)
        : m_file(file) {
    }

    ~EngineFileWriter() override {
        FS_Close(m_file);
    }

    bool Write(const std::uint8_t* data, std::size_t size) override {
        return FS_Write(data, static_cast<int>(size), kFileElements, m_file) == static_cast<int>(size);
    }

    bool Flush() override {
        FS_Flush(m_file);
        return FS_IsOk(m_file) != 0;
    }

private:
    FileHandle_t m_file;
};

std::string WideToUtf8(const wchar_t* text) {
    std::string utf8;
    char sequence[kMaxUtf8SequenceBytes];
    if constexpr (sizeof(wchar_t) == sizeof(uchar16)) {
        const uchar16* cursor = reinterpret_cast<const uchar16*>(text);
        while (*cursor != 0) {
            uchar32 character = 0;
            bool error = false;
            const int consumed = Q_UTF16ToUChar32(cursor, character, error);
            cursor += consumed > 0 ? consumed : 1;
            utf8.append(sequence, Q_UChar32ToUTF8(character, sequence));
        }
    } else {
        for (const wchar_t* cursor = text; *cursor != 0; ++cursor) {
            uchar32 character = static_cast<uchar32>(*cursor);
            if (!Q_IsValidUChar32(character)) {
                character = '?';
            }
            utf8.append(sequence, Q_UChar32ToUTF8(character, sequence));
        }
    }
    return utf8;
}

std::string FormatStatusText(const http_download::StatusValues& status) {
    const std::string files = std::to_string(status.filesLeft);
    const std::string done = http_download::FormatMegabytes(status.doneBytes);
    const std::string total = http_download::FormatMegabytes(status.totalBytes);
    const http_download::SpeedText speed = http_download::FormatSpeed(status.bytesPerSecond);
    const bool hasEta = status.etaSeconds.has_value();
    const std::string eta = hasEta ? http_download::FormatDuration(*status.etaSeconds) : "";

    vgui2::ILocalize* localize = vgui2::localize();
    wchar_t* unitFormat = nullptr;
    wchar_t* filesFormat = nullptr;
    wchar_t* rateFormat = nullptr;
    const wchar_t* decimalSeparator = nullptr;
    if (localize != nullptr) {
        unitFormat = localize->Find(speed.megabytes ? kMegabytesPerSecondToken : kKilobytesPerSecondToken);
        filesFormat = localize->Find(kFilesToken);
        rateFormat = localize->Find(kRateToken);
        decimalSeparator = localize->Find(kDecimalSeparatorToken);
    }
    // An empty view keeps '.', which is also the fallback when the token is missing.
    const std::wstring_view separator = decimalSeparator != nullptr ? decimalSeparator : L"";
    if (unitFormat == nullptr || filesFormat == nullptr || rateFormat == nullptr) {
        char fallback[kStatusLineChars];
        std::snprintf(fallback, sizeof(fallback), "Files left: %s, %s / %s MB%c%s %s%s%s", files.c_str(),
                      done.c_str(), total.c_str(), kStatusLineSeparator, speed.value.c_str(),
                      speed.megabytes ? "MB/s" : "KB/s", hasEta ? ", time left: " : "", eta.c_str());
        return fallback;
    }

    const std::wstring wideSpeedValue = http_download::WidenNumber(speed.value, separator);
    wchar_t wideSpeed[kSpeedChars] = {};
    localize->ConstructString(wideSpeed, sizeof(wideSpeed), unitFormat, 1, wideSpeedValue.c_str());

    const std::wstring wideFiles = http_download::WidenNumber(files, separator);
    const std::wstring wideDone = http_download::WidenNumber(done, separator);
    const std::wstring wideTotal = http_download::WidenNumber(total, separator);
    wchar_t wideFilesLine[kStatusLineChars] = {};
    localize->ConstructString(wideFilesLine, sizeof(wideFilesLine), filesFormat, kFilesParameters,
                              wideFiles.c_str(), wideDone.c_str(), wideTotal.c_str());

    std::string text = WideToUtf8(wideFilesLine);
    text.push_back(kStatusLineSeparator);
    if (!hasEta) {
        return text + WideToUtf8(wideSpeed);
    }
    const std::wstring wideEta = http_download::WidenNumber(eta, separator);
    wchar_t wideRateLine[kStatusLineChars] = {};
    localize->ConstructString(wideRateLine, sizeof(wideRateLine), rateFormat, kRateParameters, wideSpeed,
                              wideEta.c_str());
    return text + WideToUtf8(wideRateLine);
}

// Checks a map that an HTTP download holds in reserve before it gets its final name. A wrong map in that place would
// never be requested again. Other files always pass.
bool IsReservedFileUsable(const std::string& gamePath, const std::string& dataPath) {
    if (!http_download::SameFile(gamePath, cl.levelname)) {
        return true;
    }
    std::vector<char> name(dataPath.begin(), dataPath.end());
    name.push_back(0);
    COM_FixSlashes(name.data());
    CRC32_t checksum;
    CRC32_Init(&checksum);
    return CRC_MapFile(&checksum, name.data()) && checksum == cl.serverCRC;
}

class DownloadManager final : public http_download::HttpDownloadHost {
public:
    DownloadManager()
        : m_client(*this), m_callResults(this, &DownloadManager::OnHTTPRequestCompleted) {
    }

    http_download::HttpDownloadClient& Client() {
        return m_client;
    }

    void OnHTTPRequestDataReceived(HTTPRequestDataReceived_t* data) {
        m_client.OnDataReceived(*data);
    }

    // The callback must be gone before the Steam API shuts down.
    void UnregisterDataCallback() {
        if (m_dataCallbackRegistered) {
            m_dataCallback.Unregister();
            m_dataCallbackRegistered = false;
        }
    }

    void OnHTTPRequestCompleted(HTTPRequestCompleted_t* result, bool ioFailure, SteamAPICall_t call) {
        const HTTPRequestCompleted_t empty{};
        m_client.OnCompleted(result != nullptr ? *result : empty, ioFailure || result == nullptr, call);
    }

    bool HasMapBeenDownloadedFromServer(const std::string& serverMapName) const {
        for (const std::string& downloaded : m_downloadedMaps) {
            if (_stricmp(serverMapName.c_str(), downloaded.c_str()) == 0) {
                return true;
            }
        }
        return false;
    }

    void MarkMapAsDownloadedFromServer(const std::string& serverMapName) {
        m_batchMark = serverMapName;
        if (!HasMapBeenDownloadedFromServer(serverMapName)) {
            m_downloadedMaps.push_back(serverMapName);
        }
    }

    // Lets a server/map pair use HTTP again.
    void UnmarkMap(const std::string& serverMapName) {
        for (auto it = m_downloadedMaps.begin(); it != m_downloadedMaps.end(); ++it) {
            if (_stricmp(it->c_str(), serverMapName.c_str()) == 0) {
                m_downloadedMaps.erase(it);
                break;
            }
        }
    }

    // An interrupted batch never reached its retry.
    void UnmarkInterruptedBatch() {
        UnmarkMap(m_batchMark);
        m_batchMark.clear();
    }

    void ClearDownloads() {
        m_downloadedMaps.clear();
        m_batchMark.clear();
    }

    ISteamHTTP* Http() override {
        return SteamHTTP();
    }

    bool FileExists(const std::string& gamePath) override {
        return FS_FileExists(gamePath.c_str()) != 0;
    }

    std::unique_ptr<http_download::DownloadReader> OpenForReading(const std::string& path) override {
        const FileHandle_t file = FS_OpenPathID(LocalName(path).c_str(), "rb", kDownloadPathId);
        if (file == nullptr) {
            return nullptr;
        }
        return std::make_unique<EngineFileReader>(file);
    }

    std::unique_ptr<http_download::DownloadWriter> CreateForWriting(const std::string& path) override {
        const std::string name = LocalName(path);
        const std::size_t slash = name.find_last_of("/\\");
        const std::string directory = slash != std::string::npos ? name.substr(0, slash) : std::string();
        FS_CreateDirHierarchy(directory.c_str(), kDownloadPathId);
        const FileHandle_t file = FS_OpenPathID(name.c_str(), "wb", kDownloadPathId);
        if (file == nullptr) {
            return nullptr;
        }
        return std::make_unique<EngineFileWriter>(file);
    }

    std::unique_ptr<http_download::DownloadWriter> OpenForWritingAt(const std::string& path,
                                                                    std::uint64_t offset) override {
        const FileHandle_t file = FS_OpenPathID(LocalName(path).c_str(), "r+b", kDownloadPathId);
        if (file == nullptr) {
            return nullptr;
        }
        auto writer = std::make_unique<EngineFileWriter>(file);
        if (offset > http_download::kMaxFileBytes || FS_Size(file) < offset) {
            return nullptr;
        }
        FS_Seek(file, static_cast<int>(offset), FILESYSTEM_SEEK_HEAD);
        if (FS_Tell(file) != offset) {
            return nullptr;
        }
        return writer;
    }

    void RemoveDownload(const std::string& path) override {
        FS_RemoveFile(LocalName(path).c_str(), kDownloadPathId);
    }

    bool PlaceDownload(const std::string& path, const std::string& newPath, std::uint64_t size) override {
        // The size on disk also shows buffered data that was lost when the file was closed.
        if (DownloadSize(path) != size) {
            return false;
        }
        // FS_Rename reports nothing. Both names are in the same directory, so the rename either happens or does not.
        FS_Rename(LocalName(path).c_str(), LocalName(newPath).c_str());
        return DownloadSize(newPath) == size;
    }

    bool IsSafePath(const std::string& gamePath) override {
        return IsSafeFileToDownload(gamePath.c_str()) != 0;
    }

    bool AcceptReserve(const std::string& gamePath, const std::string& dataPath) override {
        return IsReservedFileUsable(gamePath, dataPath);
    }

    std::string ServerName() override {
        return cls.servername;
    }

    void Print(const std::string& line) override {
        Con_Printf("%s\n", line.c_str());
    }

    void DevPrint(const std::string& line) override {
        Con_DPrintf("%s\n", line.c_str());
    }

    void StartProgress(const std::string& label, int points) override {
        StartLoadingProgressBar(label.c_str(), points);
    }

    void ContinueProgress(int point) override {
        ContinueLoadingProgressBar(kProgressPhase, point, 0.0f);
    }

    void SetStatus(const http_download::StatusValues& status) override {
        SetLoadingProgressBarStatusText(FormatStatusText(status).c_str());
    }

    void SetSecondary(float fraction, const std::string& text) override {
        SetSecondaryProgressBar(fraction);
        SetSecondaryProgressBarText(text.c_str());
    }

    void StopProgress() override {
        StopLoadingProgressBar();
    }

    void IssueRetry() override {
        Cbuf_AddText("retry\n");
    }

    double Now() override {
        using Seconds = std::chrono::duration<double>;
        return std::chrono::duration_cast<Seconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    std::int64_t UnixTime() override {
        using std::chrono::system_clock;
        return std::chrono::duration_cast<std::chrono::seconds>(system_clock::now().time_since_epoch()).count();
    }

    void TrackCall(SteamAPICall_t call) override {
        if (!m_dataCallbackRegistered) {
            // Not in the constructor: this object is global, and the Steam API starts later.
            m_dataCallback.Register(this, &DownloadManager::OnHTTPRequestDataReceived);
            m_dataCallbackRegistered = true;
        }
        m_callResults.Track(call);
    }

    void UntrackCall(SteamAPICall_t call) override {
        m_callResults.Untrack(call);
    }

private:
    // FS_Rename compares separators, so every name uses the platform's.
    static std::string LocalName(const std::string& path) {
        std::vector<char> name(path.begin(), path.end());
        name.push_back(0);
        COM_FixSlashes(name.data());
        return name.data();
    }

    static std::optional<std::uint64_t> DownloadSize(const std::string& path) {
        const FileHandle_t file = FS_OpenPathID(LocalName(path).c_str(), "rb", kDownloadPathId);
        if (file == nullptr) {
            return std::nullopt;
        }
        const std::uint64_t size = FS_Size(file);
        FS_Close(file);
        return size;
    }

    http_download::HttpDownloadClient m_client;
    CMultipleCallResults<DownloadManager, HTTPRequestCompleted_t> m_callResults;
    CCallbackManual<DownloadManager, HTTPRequestDataReceived_t> m_dataCallback;
    bool m_dataCallbackRegistered = false;
    std::vector<std::string> m_downloadedMaps;
    std::string m_batchMark;
};

DownloadManager TheDownloadManager;

std::string CurrentServerMapName() {
    return std::string(cls.servername) + ":" + cl.levelname;
}

} // namespace

void CL_InitHTTPDownloads() {
    Cvar_RegisterVariable(&http_max_active_requests);
    Cvar_RegisterVariable(&http_max_requests_retries);
}

void CL_SetHTTPDownloadLocation(const char* location) {
    TheDownloadManager.Client().SetBaseUrl(location != nullptr ? location : "");
}

void CL_QueueHTTPDownload(const char* filename, int advertisedSize) {
    if (filename == nullptr || std::strcmp(cls.servername, kLocalServerName) == 0) {
        return;
    }
    TheDownloadManager.Client().Queue(filename, advertisedSize > 0 ? static_cast<std::uint32_t>(advertisedSize) : 0);
}

void CL_BeginHTTPDownloads() {
    TheDownloadManager.Client().Begin();
}

void CL_HTTPUpdate() {
    TheDownloadManager.Client().Update(http_download::ClampMaxActiveRequests(http_max_active_requests.value),
                                       http_download::ClampMaxRetries(http_max_requests_retries.value));
}

// Keeps the server/map marks of finished batches, so the batch's own retry falls back to UDP.
void CL_HTTPStop_f() {
    if (TheDownloadManager.Client().Stop()) {
        TheDownloadManager.UnmarkInterruptedBatch();
    }
}

void CL_HTTPCancel_f() {
    TheDownloadManager.Client().Stop();
    TheDownloadManager.ClearDownloads();
}

// True when a complete HTTP copy of a file waits for the game server's answer.
int CL_HasReservedHTTPDownload(const char* filename) {
    if (filename == nullptr || cls.demoplayback || cls.passive) {
        return 0;
    }
    return TheDownloadManager.Client().HasReserve(filename) ? 1 : 0;
}

// Call when the client stops waiting for a file from the game server. Returns true when a complete HTTP copy, held back
// because the server has a file of another size, now stands in for the missing file. Ends the connection when that copy
// is the server's map but differs from it.
int CL_UseReservedHTTPDownload(const char* filename) {
    // A demo's files do not come from the server of the last connection.
    if (filename == nullptr || cls.demoplayback || cls.passive) {
        return 0;
    }
    const http_download::ReserveResult result = TheDownloadManager.Client().SettleReserve(filename);
    if (result == http_download::ReserveResult::kRefused) {
        // The next attempt downloads the map again, in case the web server has the right one by then.
        TheDownloadManager.UnmarkMap(CurrentServerMapName());
        COM_ExplainDisconnection(TRUE, "Your map [%s] differs from the server's.", cl.levelname);
        Host_Error("Disconnected");
    }
    return result == http_download::ReserveResult::kPlaced ? 1 : 0;
}

// Keeps partial files, and releases requests and callbacks before the Steam API shuts down. The console and GameUI may
// already be gone.
void CL_HTTPShutdown() {
    TheDownloadManager.Client().Abandon();
    TheDownloadManager.UnregisterDataCallback();
}

int CL_GetDownloadQueueSize() {
    return static_cast<int>(TheDownloadManager.Client().QueuedCount());
}

int CL_CanUseHTTPDownload() {
    http_download::HttpDownloadClient& client = TheDownloadManager.Client();
    if (cl.downloadUrl[0] == 0 || !client.HasBaseUrl() || !client.Available()) {
        return 0;
    }
    if (TheDownloadManager.HasMapBeenDownloadedFromServer(CurrentServerMapName())) {
        return 0;
    }
    return 1;
}

void CL_MarkMapAsUsingHTTPDownload() {
    TheDownloadManager.MarkMapAsDownloadedFromServer(CurrentServerMapName());
}
