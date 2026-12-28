#pragma once

// Steam HTTP client for resource downloads. It maps http_download policy decisions to ISteamHTTP requests and
// reaches the engine only through HttpDownloadHost, so it can run against a fake ISteamHTTP in native tests.
// See http_download_policy.h for provenance.
//
// Each file is one streamed GET. Steam hands the body over in chunks of up to 64 KiB, so a file of any size takes
// little memory, and what arrived before an interruption is on disk. Steam tells the status code only when a request
// ends. The start of a body is therefore held in memory: a small file or an error page is judged as a whole, and only
// a larger body goes to the partial file while it arrives.
//
// A complete file whose size differs from the one the game server advertised is not used at once: the game server's own
// copy is better. It stays on disk in reserve, because some servers refuse to send files themselves.

#include "http_download_partial.h"
#include "http_download_policy.h"
#include "../external/steamworks/isteamhttp.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace http_download {

class HttpDownloadHost : public DownloadStorage {
public:
    // May return null when Steam HTTP is unavailable.
    virtual ISteamHTTP* Http() = 0;

    virtual bool IsSafePath(const std::string& gamePath) = 0;

    // The address of the server the player joins or is on. It does not change when a batch disconnects and retries.
    virtual std::string ServerName() = 0;

    // Judges a complete file in reserve, stored under dataPath, before it gets its final name.
    virtual bool AcceptReserve(const std::string& gamePath, const std::string& dataPath) = 0;

    // Lines without a trailing newline.
    virtual void Print(const std::string& line) = 0;
    virtual void DevPrint(const std::string& line) = 0;

    virtual void StartProgress(const std::string& label, int points) = 0;
    virtual void ContinueProgress(int point) = 0;
    virtual void SetStatus(const StatusValues& status) = 0;
    virtual void SetSecondary(float fraction, const std::string& text) = 0;
    virtual void StopProgress() = 0;

    virtual void IssueRetry() = 0;
    // Monotonic seconds.
    virtual double Now() = 0;
    // Wall-clock seconds since the Unix epoch, for Retry-After dates.
    virtual std::int64_t UnixTime() = 0;
    // Delivers the call's result to OnCompleted, and the data of streamed responses to OnDataReceived.
    virtual void TrackCall(SteamAPICall_t call) = 0;
    // Stops delivery of a tracked call's result.
    virtual void UntrackCall(SteamAPICall_t call) = 0;
};

// The primary point and status line are refreshed at most this often.
constexpr double kStatusRefreshSeconds = 0.25;

// Bodies up to this size are held in memory until the request ends.
constexpr std::size_t kMaxHeldBodyBytes = 64 * 1024;

// How much of a body that cannot be the file is received to learn its status. Longer ones are not error pages.
constexpr std::uint64_t kMaxSkippedBytes = kBytesPerMegabyte;

enum class ReserveResult {
    // Nothing was in reserve for a missing file.
    kNone,
    kPlaced,
    // The copy was damaged or could not be moved, and is gone.
    kLost,
    // The host did not accept the copy, and it is gone.
    kRefused,
};

class HttpDownloadClient {
public:
    explicit HttpDownloadClient(HttpDownloadHost& host);

    // Stores the normalized base URL, or clears it when the location is unusable.
    bool SetBaseUrl(std::string_view location);

    bool HasBaseUrl() const {
        return !m_baseUrl.empty();
    }

    const std::string& BaseUrl() const {
        return m_baseUrl;
    }

    bool Available() const;

    // Skips and reports unsafe paths.
    bool Queue(const std::string& gamePath, std::uint32_t advertisedSize);

    // Files queued or in flight.
    std::size_t QueuedCount() const {
        return m_scheduler.RemainingCount();
    }

    bool Running() const {
        return m_running;
    }

    // Shows the HTTP loading dialog for the queued files. Nothing starts before this.
    bool Begin();

    // Starts requests, samples progress and finishes the batch, issuing retry once, when nothing is left.
    void Update(int maxActive, int retryBudget);

    // A chunk of a streamed body. Callbacks for requests of other code are ignored.
    void OnDataReceived(const HTTPRequestDataReceived_t& data);

    // The call is the tracked SteamAPICall_t; the result payload is not used when ioFailure is set.
    void OnCompleted(const HTTPRequestCompleted_t& result, bool ioFailure, SteamAPICall_t call);

    // Releases every request and drops the batch without issuing retry. Partial files are kept for a later batch.
    // Returns true when a running batch was interrupted.
    bool Stop();

    // Like Stop, without console or loading-dialog calls, for Steam shutdown. Drops the files in reserve.
    void Abandon();

    // True when a file for the current server is in reserve.
    bool HasReserve(std::string_view gamePath);

    // The game server is done with a file: it was delivered, or it never will be. If the file is still missing, a copy
    // in reserve for this server takes its place. The reserve ends either way.
    ReserveResult SettleReserve(std::string_view gamePath);

private:
    struct OpenRequest {
        RequestId id = kInvalidRequestId;
        HTTPRequestHandle handle = INVALID_HTTPREQUEST_HANDLE;
        SteamAPICall_t call = 0;
        std::string gamePath;
        std::string url;
        std::uint32_t advertisedSize = 0;
        std::unique_ptr<PartialDownload> partial;
        // The request asked for the bytes from this offset, unless it is 0.
        std::uint64_t offset = 0;
        // Known from the first chunk on.
        bool headersRead = false;
        VersionHeaders version;
        std::optional<ContentRange> range;
        bool hasRange = false;
        // The size of the whole file by the response headers.
        std::optional<std::uint64_t> declaredBytes;
        // Bytes of this response.
        std::uint64_t received = 0;
        // The start of a body that is not on disk yet.
        std::vector<std::uint8_t> held;
        // The body goes to the partial file: from the start, or as a continuation when resumed is set.
        bool writing = false;
        bool resumed = false;
        // Set when the body cannot be the file, with the byte count at that time. The request goes on for a while,
        // because only its end tells whether it is an error answer.
        std::optional<FailureReason> skipReason;
        std::uint64_t skippedFrom = 0;

        std::uint64_t FileBytes() const {
            return (resumed ? offset : 0) + received;
        }
    };

    // A partial file on disk whose verified state is known.
    struct SuspendedFile {
        std::string gamePath;
        ResumePoint point;
    };

    // A complete file of another size than the server advertised, under the name of the partial data.
    struct ReservedFile {
        std::string server;
        std::string gamePath;
        std::uint32_t advertisedSize = 0;
        std::uint64_t bytes = 0;
        std::uint32_t checksum = 0;
    };

    void StartRequests(ISteamHTTP& http, int maxActive);
    // Returns false when no more requests should start in this frame.
    bool StartRequest(ISteamHTTP& http, const ActiveRequest& request);
    // Fails a request whose answer is in reserve already.
    bool SkipReserved(const ActiveRequest& request);
    // Finds the offset to continue a partial file from, or 0.
    std::uint64_t LoadPartial(OpenRequest& open);
    bool SendRequest(ISteamHTTP& http, OpenRequest& open);
    void ReadResponseHeaders(ISteamHTTP& http, OpenRequest& open);
    // Each returns a failure to stop the request, or empty to go on.
    std::optional<Classification> Receive(ISteamHTTP& http, OpenRequest& open, const HTTPRequestDataReceived_t& data);
    std::optional<Classification> BeginBody(OpenRequest& open);
    std::optional<Classification> BeginWriting(OpenRequest& open);
    static bool OutgrowsAdvertisedSize(const OpenRequest& open);
    static void SkipBody(OpenRequest& open, FailureReason reason);
    Classification SaveBody(OpenRequest& open);
    // Settles the partial file and reports the result. The Steam request is released already.
    void EndRequest(OpenRequest& open, Classification result, int status,
                    std::optional<double> retryAfter = std::nullopt);
    // Keeps the partial file of a failed request if it is worth continuing, and returns the offset.
    std::uint64_t SettlePartial(OpenRequest& open, Classification result, int status);
    // isFile tells whether a body that does not continue the partial file is known to be the file.
    std::uint64_t SuspendPartial(OpenRequest& open, bool isFile);
    void Forget(const std::string& gamePath);
    bool ReserveBody(OpenRequest& open);
    // Removes the files in reserve for other servers.
    void DropForeignReserves();
    // Removes partial files whose file has arrived from the game server since.
    void RemoveObsoletePartials();
    void RaiseExpectedBytes(const OpenRequest& open);
    void FailAllWithoutHttp();
    void RefreshProgress();
    void FinishBatch();
    void ResetBatch();
    void ReleaseOpen();
    bool OwnsHandle(HTTPRequestHandle handle) const;

    HttpDownloadHost& m_host;
    Scheduler m_scheduler;
    TransferStats m_stats;
    std::vector<OpenRequest> m_open;
    // Partial files this session left.
    std::vector<SuspendedFile> m_suspended;
    std::vector<ReservedFile> m_reserved;
    std::string m_baseUrl;
    // The server of the current batch.
    std::string m_server;
    int m_retryBudget = kDefaultMaxRetries;
    int m_lastPoint = 0;
    double m_startTime = 0.0;
    double m_lastStatusTime = 0.0;
    bool m_statusShown = false;
    bool m_running = false;
};

} // namespace http_download
