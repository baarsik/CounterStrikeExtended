#pragma once

// Steam-free policy for HTTP resource downloads: scheduling, retry classification, transfer statistics,
// request URLs, response validation and status values.
//
// The manager behavior (parallel request limit, retry count, byte and speed figures, oldest-request
// secondary progress) is ported from CS-NextClient/NextClient revision
// 27f2f6729c8c4c663c64b007e823f2df695d6281 (retrieved 2026-12-04),
// nextclient/engine_mini/src/client/http_download/. Upstream supplied no repository-wide license file at
// this revision; this note does not add or change its licensing terms. Status-aware retries, HTML
// rejection, URL encoding and the windowed speed are local changes.

#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace http_download {

// Upstream's http_max_active_requests default and range.
constexpr int kDefaultMaxActiveRequests = 5;
constexpr int kMinActiveRequests = 1;
constexpr int kMaxActiveRequests = 30;

// Upstream's http_max_requests_retries default and range. The count is the number of attempts after the first.
constexpr int kDefaultMaxRetries = 3;
constexpr int kMinRetries = 0;
constexpr int kMaxRetries = 10;

// A retried file waits kRetryBaseDelaySeconds before its first retry, doubling for each later retry, up to
// kMaxRetryDelaySeconds. A Retry-After header replaces the backoff and is capped the same way, so a server cannot
// hold the loading dialog for long.
constexpr double kRetryBaseDelaySeconds = 1.0;
constexpr double kMaxRetryDelaySeconds = 30.0;

// A request with no network activity for this long fails with a retryable transport error.
constexpr std::uint32_t kNetworkActivityTimeoutSeconds = 10;

// Speed is the transfer over this window, sampled at this interval.
constexpr double kSpeedWindowSeconds = 5.0;
constexpr double kSpeedSampleIntervalSeconds = 1.0;

// The primary progress bar runs over this many points instead of the file count.
constexpr int kProgressResolution = 1000;

// The longest normalized base URL kept, matching the reconstructed manager's base-URL buffer.
constexpr std::size_t kMaxBaseUrlBytes = 1024;

// Leading whitespace beyond this many bytes is not skipped when looking for an HTML document start.
constexpr std::size_t kHtmlSniffBytes = 1024;

constexpr std::uint64_t kBytesPerKilobyte = 1024;
constexpr std::uint64_t kBytesPerMegabyte = kBytesPerKilobyte * kBytesPerKilobyte;

using RequestId = std::uint64_t;

// Never assigned to a request, so a zero Steam context value is always unknown.
constexpr RequestId kInvalidRequestId = 0;

int ClampMaxActiveRequests(float value);
int ClampMaxRetries(float value);

// Accepts only http:// and https:// (any case) with a host part, appends a trailing '/', and rejects results
// longer than kMaxBaseUrlBytes.
std::optional<std::string> NormalizeBaseUrl(std::string_view url);

// Joins a normalized base URL and a game path. Backslashes become '/', leading slashes are dropped, and bytes
// outside the RFC 3986 unreserved set and '/' are percent-encoded.
std::string BuildRequestUrl(std::string_view normalizedBase, std::string_view gamePath);

enum class Outcome {
    kSaved,
    kRetry,
    kFailed,
};

enum class FailureReason {
    kNone,
    kTransport,
    kHttpStatus,
    kEmptyBody,
    kHtmlBody,
    kWriteFailed,
    kRequestFailed,
};

const char* DescribeFailure(FailureReason reason);

// The wait before retry number retryNumber (1 for the first retry) of a file.
double RetryDelaySeconds(int retryNumber, std::optional<double> retryAfterSeconds);

// Seconds since the Unix epoch for an RFC 9110 IMF-fixdate such as "Sun, 06 Nov 1994 08:49:37 GMT". The obsolete
// RFC 850 and asctime forms are rejected.
std::optional<std::int64_t> ParseHttpDate(std::string_view text);

// Seconds to wait for a Retry-After value: delay-seconds, or an HTTP date measured from the response's Date header
// when it parses, otherwise from nowUnixSeconds. Dates in the past give zero.
std::optional<double> ParseRetryAfter(std::string_view value, std::string_view dateHeader,
                                      std::int64_t nowUnixSeconds);

// Widens a formatted ASCII number, replacing '.' with the localized decimal separator unless it is empty.
std::wstring WidenNumber(std::string_view ascii, std::wstring_view decimalSeparator);

struct ResponseInfo {
    bool transportOk = false;
    int status = 0;
    // The start of the body. Only the first kHtmlSniffBytes plus a document start are inspected.
    std::string_view body;
    std::uint64_t bodySize = 0;
};

struct Classification {
    Outcome outcome = Outcome::kFailed;
    FailureReason reason = FailureReason::kNone;
};

// HTML and text resources may legitimately start with HTML markup.
bool IsMarkupAllowedPath(std::string_view gamePath);
// True when the body starts with an HTML doctype or <html> tag. Content-Type is not used: some hosts label every
// file text/html.
bool LooksLikeHtml(std::string_view body);

// kSaved means the body may be written; the write itself can still fail.
Classification Classify(const ResponseInfo& response, std::string_view gamePath);

struct QueuedFile {
    std::string gamePath;
    std::uint32_t advertisedSize = 0;
    int retriesUsed = 0;
    // A retried file does not start before this time.
    double readyAt = 0.0;
};

struct ActiveRequest {
    RequestId id = kInvalidRequestId;
    QueuedFile file;
};

enum class FinishResult {
    kUnknown,
    kSaved,
    kRequeued,
    kFailed,
};

class Scheduler {
public:
    void Enqueue(std::string gamePath, std::uint32_t advertisedSize);

    // Moves queued files that are ready at now into the active set, oldest first, until maxActive requests are
    // active. Files waiting for a retry keep their place.
    std::vector<ActiveRequest> Start(int maxActive, double now);

    // Ends an active request. kRetry re-queues the file at the tail while it has retries left in retryBudget, ready
    // after RetryDelaySeconds from now.
    FinishResult Finish(RequestId id, Outcome outcome, int retryBudget, double now,
                        std::optional<double> retryAfterSeconds = std::nullopt);

    // The earliest time a queued file may start, or empty when nothing is queued.
    std::optional<double> NextReadyTime() const;

    const ActiveRequest* FindActive(RequestId id) const;

    // Active requests, oldest first.
    const std::deque<ActiveRequest>& Active() const {
        return m_active;
    }

    std::size_t QueuedCount() const {
        return m_queue.size();
    }

    std::size_t ActiveCount() const {
        return m_active.size();
    }

    std::size_t RemainingCount() const {
        return m_queue.size() + m_active.size();
    }

    int TotalFiles() const {
        return m_totalFiles;
    }

    int SavedFiles() const {
        return m_savedFiles;
    }

    int FailedFiles() const {
        return m_failedFiles;
    }

    const std::vector<std::string>& FailedPaths() const {
        return m_failedPaths;
    }

    bool Empty() const {
        return m_queue.empty() && m_active.empty();
    }

    // Drops queued and active files and resets the counters. Request IDs are never reused.
    void Clear();

private:
    std::deque<QueuedFile> m_queue;
    std::deque<ActiveRequest> m_active;
    std::vector<std::string> m_failedPaths;
    RequestId m_nextId = kInvalidRequestId + 1;
    int m_totalFiles = 0;
    int m_savedFiles = 0;
    int m_failedFiles = 0;
};

class TransferStats {
public:
    void Reset();

    void AddExpected(std::uint64_t advertisedSize);

    // Drops a permanently failed file's advertised size so it no longer holds back the bar and time left.
    void RemoveExpected(std::uint64_t advertisedSize);

    // Records an active request's progress. Values below the last one for the request are ignored.
    void UpdateActive(RequestId id, std::uint64_t bytes);

    // Ends an active request. A saved body counts as completed, and a body larger than advertised raises
    // the expected total. Progress of an unsaved request stops counting as done.
    void FinishActive(RequestId id, std::uint64_t advertisedSize, std::optional<std::uint64_t> savedBytes);

    // Records the received byte count at now, at most once per kSpeedSampleIntervalSeconds.
    void Sample(double now);

    std::uint64_t CompletedBytes() const {
        return m_completed;
    }

    // True when any queued file advertised a nonzero size.
    bool HasExpectedSize() const {
        return m_expected > 0;
    }

    std::uint64_t Done() const;

    // Never less than Done().
    std::uint64_t Total() const;

    // Bytes per second over the samples within kSpeedWindowSeconds of the newest one.
    double Speed() const;

    // Empty when the speed is zero or no size is known.
    std::optional<double> EtaSeconds() const;

private:
    struct Progress {
        RequestId id;
        std::uint64_t bytes;
    };

    struct SpeedSample {
        double time;
        std::uint64_t received;
    };

    std::vector<Progress> m_active;
    std::deque<SpeedSample> m_samples;
    // Sum of advertised sizes, and the bytes saved files exceeded them by.
    std::uint64_t m_expected = 0;
    std::uint64_t m_growth = 0;
    std::uint64_t m_completed = 0;
    // Monotonic count of bytes transferred, including progress of requests that later failed.
    std::uint64_t m_received = 0;
};

struct StatusValues {
    int filesLeft = 0;
    std::uint64_t doneBytes = 0;
    std::uint64_t totalBytes = 0;
    double bytesPerSecond = 0.0;
    std::optional<double> etaSeconds;
    // 0..kProgressResolution: bytes-weighted when any size is known, otherwise the finished-file ratio.
    int primaryPoint = 0;
};

StatusValues ComputeStatus(const Scheduler& scheduler, const TransferStats& stats);

// Locale-neutral numbers for the localized status format.
std::string FormatMegabytes(std::uint64_t bytes);

struct SpeedText {
    std::string value;
    bool megabytes = false;
};

SpeedText FormatSpeed(double bytesPerSecond);

// m:ss below an hour, otherwise h:mm:ss. Negative and non-finite values format as 0:00.
std::string FormatDuration(double seconds);

// The console line printed when a batch stops.
std::string FormatSummary(int savedFiles, std::uint64_t savedBytes, double elapsedSeconds, int failedFiles);

} // namespace http_download
