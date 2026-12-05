#include "http_download_policy.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>

namespace http_download {

namespace {

constexpr std::string_view kHttpScheme = "http://";
constexpr std::string_view kHttpsScheme = "https://";
constexpr std::string_view kHtmlContentType = "text/html";
constexpr std::string_view kDoctypeHtml = "<!doctype html";
constexpr std::string_view kHtmlTag = "<html";
constexpr std::string_view kUtf8ByteOrderMark = "\xEF\xBB\xBF";

constexpr int kHttpStatusOk = 200;
constexpr int kHttpStatusNotModified = 304;
constexpr int kHttpStatusRequestTimeout = 408;
constexpr int kHttpStatusTooManyRequests = 429;
constexpr int kFirstServerErrorStatus = 500;
constexpr int kLastServerErrorStatus = 599;

constexpr int kSecondsPerMinute = 60;
constexpr int kSecondsPerHour = 60 * kSecondsPerMinute;
// The longest duration shown, 99:59:59.
constexpr double kMaxDurationSeconds = 100.0 * kSecondsPerHour - 1.0;

constexpr char kHexDigits[] = "0123456789ABCDEF";
constexpr int kHexDigitBits = 4;
constexpr unsigned kLowNibbleMask = 0x0F;

constexpr std::size_t kNumberBufferBytes = 64;
constexpr std::size_t kSummaryBufferBytes = 256;

char LowerAscii(char value) {
    if (value >= 'A' && value <= 'Z') {
        return static_cast<char>(value - 'A' + 'a');
    }
    return value;
}

bool EqualsIgnoreCase(std::string_view lhs, std::string_view rhs) {
    if (lhs.size() != rhs.size()) {
        return false;
    }
    for (std::size_t index = 0; index < lhs.size(); ++index) {
        if (LowerAscii(lhs[index]) != LowerAscii(rhs[index])) {
            return false;
        }
    }
    return true;
}

bool StartsWithIgnoreCase(std::string_view text, std::string_view prefix) {
    return text.size() >= prefix.size() && EqualsIgnoreCase(text.substr(0, prefix.size()), prefix);
}

bool IsHttpSpace(char value) {
    return value == ' ' || value == '\t' || value == '\r' || value == '\n' || value == '\f' || value == '\v';
}

std::string_view Trim(std::string_view text) {
    while (!text.empty() && IsHttpSpace(text.front())) {
        text.remove_prefix(1);
    }
    while (!text.empty() && IsHttpSpace(text.back())) {
        text.remove_suffix(1);
    }
    return text;
}

bool IsUnreserved(unsigned char value) {
    return (value >= 'A' && value <= 'Z') || (value >= 'a' && value <= 'z') || (value >= '0' && value <= '9') ||
           value == '-' || value == '.' || value == '_' || value == '~';
}

// True when the tag or doctype at the start of text ends there or before whitespace or '>'.
bool StartsWithMarkup(std::string_view text, std::string_view markup) {
    if (!StartsWithIgnoreCase(text, markup)) {
        return false;
    }
    if (text.size() == markup.size()) {
        return true;
    }
    const char next = text[markup.size()];
    return next == '>' || IsHttpSpace(next);
}

bool IsRetryableStatus(int status) {
    return status == kHttpStatusRequestTimeout || status == kHttpStatusTooManyRequests ||
           (status >= kFirstServerErrorStatus && status <= kLastServerErrorStatus);
}

int ClampCvar(float value, int minimum, int maximum, int fallback) {
    if (std::isnan(value)) {
        return fallback;
    }
    if (value <= static_cast<float>(minimum)) {
        return minimum;
    }
    if (value >= static_cast<float>(maximum)) {
        return maximum;
    }
    return static_cast<int>(value);
}

} // namespace

int ClampMaxActiveRequests(float value) {
    return ClampCvar(value, kMinActiveRequests, kMaxActiveRequests, kDefaultMaxActiveRequests);
}

int ClampMaxRetries(float value) {
    return ClampCvar(value, kMinRetries, kMaxRetries, kDefaultMaxRetries);
}

std::optional<std::string> NormalizeBaseUrl(std::string_view url) {
    std::size_t schemeSize = 0;
    if (StartsWithIgnoreCase(url, kHttpScheme)) {
        schemeSize = kHttpScheme.size();
    } else if (StartsWithIgnoreCase(url, kHttpsScheme)) {
        schemeSize = kHttpsScheme.size();
    } else {
        return std::nullopt;
    }
    if (url.size() == schemeSize || url[schemeSize] == '/') {
        return std::nullopt;
    }

    std::string normalized(url);
    if (normalized.back() != '/') {
        normalized.push_back('/');
    }
    if (normalized.size() > kMaxBaseUrlBytes) {
        return std::nullopt;
    }
    return normalized;
}

std::string BuildRequestUrl(std::string_view normalizedBase, std::string_view gamePath) {
    std::string url(normalizedBase);
    bool leading = true;
    for (char character : gamePath) {
        const unsigned char value = static_cast<unsigned char>(character == '\\' ? '/' : character);
        if (leading && value == '/') {
            continue;
        }
        leading = false;
        if (value == '/' || IsUnreserved(value)) {
            url.push_back(static_cast<char>(value));
        } else {
            url.push_back('%');
            url.push_back(kHexDigits[value >> kHexDigitBits]);
            url.push_back(kHexDigits[value & kLowNibbleMask]);
        }
    }
    return url;
}

const char* DescribeFailure(FailureReason reason) {
    switch (reason) {
        case FailureReason::kNone:
            return "no error";
        case FailureReason::kTransport:
            return "connection failed or timed out";
        case FailureReason::kHttpStatus:
            return "HTTP error status";
        case FailureReason::kEmptyBody:
            return "empty response";
        case FailureReason::kHtmlBody:
            return "server returned an HTML page";
        case FailureReason::kWriteFailed:
            return "could not write the file";
        case FailureReason::kRequestFailed:
            return "could not create the request";
    }
    return "unknown error";
}

bool IsHtmlPath(std::string_view gamePath) {
    const std::size_t separator = gamePath.find_last_of("/\\");
    const std::string_view name = separator == std::string_view::npos ? gamePath : gamePath.substr(separator + 1);
    const std::size_t dot = name.rfind('.');
    if (dot == std::string_view::npos) {
        return false;
    }
    const std::string_view extension = name.substr(dot + 1);
    return EqualsIgnoreCase(extension, "htm") || EqualsIgnoreCase(extension, "html");
}

bool LooksLikeHtml(std::string_view contentType, std::string_view body) {
    const std::string_view mediaType = Trim(contentType.substr(0, contentType.find(';')));
    if (EqualsIgnoreCase(mediaType, kHtmlContentType)) {
        return true;
    }

    if (StartsWithIgnoreCase(body, kUtf8ByteOrderMark)) {
        body.remove_prefix(kUtf8ByteOrderMark.size());
    }
    std::size_t skipped = 0;
    while (skipped < kHtmlSniffBytes && skipped < body.size() && IsHttpSpace(body[skipped])) {
        ++skipped;
    }
    body.remove_prefix(skipped);
    return StartsWithMarkup(body, kDoctypeHtml) || StartsWithMarkup(body, kHtmlTag);
}

Classification Classify(const ResponseInfo& response, std::string_view gamePath) {
    if (!response.transportOk || response.status == 0) {
        return {Outcome::kRetry, FailureReason::kTransport};
    }
    if (IsRetryableStatus(response.status)) {
        return {Outcome::kRetry, FailureReason::kHttpStatus};
    }
    if (response.status != kHttpStatusOk && response.status != kHttpStatusNotModified) {
        return {Outcome::kFailed, FailureReason::kHttpStatus};
    }
    if (response.bodySize == 0) {
        return {Outcome::kFailed, FailureReason::kEmptyBody};
    }
    if (!IsHtmlPath(gamePath) && LooksLikeHtml(response.contentType, response.body)) {
        return {Outcome::kFailed, FailureReason::kHtmlBody};
    }
    return {Outcome::kSaved, FailureReason::kNone};
}

void Scheduler::Enqueue(std::string gamePath, std::uint32_t advertisedSize) {
    QueuedFile file;
    file.gamePath = std::move(gamePath);
    file.advertisedSize = advertisedSize;
    m_queue.push_back(std::move(file));
    ++m_totalFiles;
}

std::vector<ActiveRequest> Scheduler::Start(int maxActive) {
    std::vector<ActiveRequest> started;
    while (!m_queue.empty() && static_cast<int>(m_active.size()) < maxActive) {
        ActiveRequest request;
        request.id = m_nextId++;
        request.file = std::move(m_queue.front());
        m_queue.pop_front();
        m_active.push_back(request);
        started.push_back(std::move(request));
    }
    return started;
}

FinishResult Scheduler::Finish(RequestId id, Outcome outcome, int retryBudget) {
    const auto found = std::find_if(m_active.begin(), m_active.end(),
                                    [id](const ActiveRequest& request) { return request.id == id; });
    if (id == kInvalidRequestId || found == m_active.end()) {
        return FinishResult::kUnknown;
    }

    QueuedFile file = std::move(found->file);
    m_active.erase(found);
    if (outcome == Outcome::kSaved) {
        ++m_savedFiles;
        return FinishResult::kSaved;
    }
    if (outcome == Outcome::kRetry && file.retriesUsed < retryBudget) {
        ++file.retriesUsed;
        m_queue.push_back(std::move(file));
        return FinishResult::kRequeued;
    }
    ++m_failedFiles;
    m_failedPaths.push_back(std::move(file.gamePath));
    return FinishResult::kFailed;
}

const ActiveRequest* Scheduler::FindActive(RequestId id) const {
    for (const ActiveRequest& request : m_active) {
        if (request.id == id) {
            return &request;
        }
    }
    return nullptr;
}

void Scheduler::Clear() {
    m_queue.clear();
    m_active.clear();
    m_failedPaths.clear();
    m_totalFiles = 0;
    m_savedFiles = 0;
    m_failedFiles = 0;
}

void TransferStats::Reset() {
    *this = TransferStats();
}

void TransferStats::AddExpected(std::uint64_t advertisedSize) {
    m_expected += advertisedSize;
}

void TransferStats::UpdateActive(RequestId id, std::uint64_t bytes) {
    for (Progress& progress : m_active) {
        if (progress.id == id) {
            if (bytes > progress.bytes) {
                m_received += bytes - progress.bytes;
                progress.bytes = bytes;
            }
            return;
        }
    }
    m_active.push_back({id, bytes});
    m_received += bytes;
}

void TransferStats::FinishActive(RequestId id, std::uint64_t advertisedSize, std::optional<std::uint64_t> savedBytes) {
    std::uint64_t progressBytes = 0;
    const auto found =
        std::find_if(m_active.begin(), m_active.end(), [id](const Progress& progress) { return progress.id == id; });
    if (found != m_active.end()) {
        progressBytes = found->bytes;
        m_active.erase(found);
    }
    if (!savedBytes.has_value()) {
        return;
    }
    m_completed += *savedBytes;
    if (*savedBytes > progressBytes) {
        m_received += *savedBytes - progressBytes;
    }
    if (*savedBytes > advertisedSize) {
        m_growth += *savedBytes - advertisedSize;
    }
}

void TransferStats::Sample(double now) {
    if (!m_samples.empty() && now - m_samples.back().time < kSpeedSampleIntervalSeconds) {
        return;
    }
    m_samples.push_back({now, m_received});
    while (now - m_samples.front().time > kSpeedWindowSeconds) {
        m_samples.pop_front();
    }
}

std::uint64_t TransferStats::Done() const {
    std::uint64_t done = m_completed;
    for (const Progress& progress : m_active) {
        done += progress.bytes;
    }
    return done;
}

std::uint64_t TransferStats::Total() const {
    return std::max(m_expected + m_growth, Done());
}

double TransferStats::Speed() const {
    if (m_samples.size() < 2) {
        return 0.0;
    }
    const SpeedSample& oldest = m_samples.front();
    const SpeedSample& newest = m_samples.back();
    const double elapsed = newest.time - oldest.time;
    if (elapsed <= 0.0) {
        return 0.0;
    }
    return static_cast<double>(newest.received - oldest.received) / elapsed;
}

std::optional<double> TransferStats::EtaSeconds() const {
    const double speed = Speed();
    if (speed <= 0.0 || !HasExpectedSize()) {
        return std::nullopt;
    }
    return static_cast<double>(Total() - Done()) / speed;
}

StatusValues ComputeStatus(const Scheduler& scheduler, const TransferStats& stats) {
    StatusValues status;
    status.filesLeft = static_cast<int>(scheduler.RemainingCount());
    status.doneBytes = stats.Done();
    status.totalBytes = stats.Total();
    status.bytesPerSecond = stats.Speed();
    status.etaSeconds = stats.EtaSeconds();

    if (stats.HasExpectedSize() && status.totalBytes > 0) {
        status.primaryPoint = static_cast<int>(static_cast<double>(status.doneBytes) * kProgressResolution /
                                               static_cast<double>(status.totalBytes));
    } else if (scheduler.TotalFiles() > 0) {
        const int finished = scheduler.SavedFiles() + scheduler.FailedFiles();
        status.primaryPoint = finished * kProgressResolution / scheduler.TotalFiles();
    }
    status.primaryPoint = std::clamp(status.primaryPoint, 0, kProgressResolution);
    return status;
}

std::string FormatMegabytes(std::uint64_t bytes) {
    char buffer[kNumberBufferBytes];
    std::snprintf(buffer, sizeof(buffer), "%.1f", static_cast<double>(bytes) / kBytesPerMegabyte);
    return buffer;
}

SpeedText FormatSpeed(double bytesPerSecond) {
    SpeedText text;
    char buffer[kNumberBufferBytes];
    if (!(bytesPerSecond > 0.0)) {
        bytesPerSecond = 0.0;
    }
    if (bytesPerSecond >= static_cast<double>(kBytesPerMegabyte)) {
        text.megabytes = true;
        std::snprintf(buffer, sizeof(buffer), "%.1f", bytesPerSecond / kBytesPerMegabyte);
    } else {
        std::snprintf(buffer, sizeof(buffer), "%.0f", bytesPerSecond / kBytesPerKilobyte);
    }
    text.value = buffer;
    return text;
}

std::string FormatDuration(double seconds) {
    if (!(seconds > 0.0)) {
        seconds = 0.0;
    }
    const long total = std::lround(std::min(seconds, kMaxDurationSeconds));
    const long hours = total / kSecondsPerHour;
    const long minutes = total % kSecondsPerHour / kSecondsPerMinute;
    const long remainder = total % kSecondsPerMinute;
    char buffer[kNumberBufferBytes];
    if (hours > 0) {
        std::snprintf(buffer, sizeof(buffer), "%ld:%02ld:%02ld", hours, minutes, remainder);
    } else {
        std::snprintf(buffer, sizeof(buffer), "%ld:%02ld", minutes, remainder);
    }
    return buffer;
}

std::string FormatSummary(int savedFiles, std::uint64_t savedBytes, double elapsedSeconds, int failedFiles) {
    char buffer[kSummaryBufferBytes];
    std::snprintf(buffer, sizeof(buffer), "HTTP downloads: %d %s, %s MB in %s.", savedFiles,
                  savedFiles == 1 ? "file" : "files", FormatMegabytes(savedBytes).c_str(),
                  FormatDuration(elapsedSeconds).c_str());
    std::string summary = buffer;
    if (failedFiles > 0) {
        std::snprintf(buffer, sizeof(buffer), " %d %s failed and will be requested from the server.", failedFiles,
                      failedFiles == 1 ? "file" : "files");
        summary += buffer;
    }
    return summary;
}

} // namespace http_download
