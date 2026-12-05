#include "http_download_steam.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <limits>

namespace http_download {

namespace {

constexpr float kPercentScale = 100.0f;
constexpr const char* kCacheControlHeader = "Cache-Control";
constexpr const char* kCacheControlValue = "no-cache";
constexpr const char* kUserAgentHeader = "User-Agent";
// The user agent the stock engine sends.
constexpr const char* kUserAgentValue = "Half-Life";
constexpr const char* kRetryAfterHeader = "Retry-After";
constexpr const char* kDateHeader = "Date";
// Longer response header values are ignored.
constexpr uint32 kMaxHeaderBytes = 256;
constexpr std::size_t kDelayTextBytes = 32;

std::string ReadHeader(ISteamHTTP& http, HTTPRequestHandle handle, const char* name) {
    uint32 size = 0;
    if (!http.GetHTTPResponseHeaderSize(handle, name, &size) || size == 0 || size > kMaxHeaderBytes) {
        return {};
    }
    std::vector<uint8> value(size);
    if (!http.GetHTTPResponseHeaderValue(handle, name, value.data(), size)) {
        return {};
    }
    const char* text = reinterpret_cast<const char*>(value.data());
    const void* terminator = std::memchr(text, 0, size);
    const std::size_t length = terminator != nullptr ? static_cast<const char*>(terminator) - text : size;
    return std::string(text, length);
}

float ClampPercent(float percent) {
    if (!(percent > 0.0f)) {
        return 0.0f;
    }
    return std::min(percent, kPercentScale);
}

std::string FailureText(FailureReason reason, int status) {
    std::string text = DescribeFailure(reason);
    if (reason == FailureReason::kHttpStatus) {
        text += " (" + std::to_string(status) + ")";
    }
    return text;
}

} // namespace

HttpDownloadClient::HttpDownloadClient(HttpDownloadHost& host)
    : m_host(host) {
}

bool HttpDownloadClient::SetBaseUrl(std::string_view location) {
    std::optional<std::string> normalized = NormalizeBaseUrl(location);
    if (!normalized.has_value()) {
        m_baseUrl.clear();
        return false;
    }
    m_baseUrl = std::move(*normalized);
    return true;
}

bool HttpDownloadClient::Available() const {
    return m_host.Http() != nullptr;
}

bool HttpDownloadClient::Queue(const std::string& gamePath, std::uint32_t advertisedSize) {
    if (!m_host.IsSafePath(gamePath)) {
        m_host.Print("Skipping HTTP download of unsafe path " + gamePath);
        return false;
    }
    m_scheduler.Enqueue(gamePath, advertisedSize);
    m_stats.AddExpected(advertisedSize);
    return true;
}

bool HttpDownloadClient::Begin() {
    if (m_scheduler.Empty()) {
        return false;
    }
    if (m_running) {
        return true;
    }
    m_running = true;
    m_startTime = m_host.Now();
    m_lastPoint = 0;
    m_statusShown = false;
    m_stats.Sample(m_startTime);
    m_host.StartProgress(m_baseUrl, kProgressResolution);
    return true;
}

void HttpDownloadClient::Update(int maxActive, int retryBudget) {
    m_retryBudget = retryBudget;
    if (!m_running) {
        return;
    }

    ISteamHTTP* http = m_host.Http();
    if (http == nullptr) {
        FailAllWithoutHttp();
    } else {
        StartRequests(*http, maxActive);
    }

    if (m_scheduler.Empty()) {
        FinishBatch();
        return;
    }
    RefreshProgress(http);
}

void HttpDownloadClient::StartRequests(ISteamHTTP& http, int maxActive) {
    for (const ActiveRequest& request : m_scheduler.Start(maxActive, m_host.Now())) {
        const std::string url = BuildRequestUrl(m_baseUrl, request.file.gamePath);
        const HTTPRequestHandle handle = http.CreateHTTPRequest(k_EHTTPMethodGET, url.c_str());
        if (handle == INVALID_HTTPREQUEST_HANDLE) {
            FinishRequest(request.id, Outcome::kFailed, FailureReason::kRequestFailed, 0, std::nullopt);
            continue;
        }

        http.SetHTTPRequestHeaderValue(handle, kCacheControlHeader, kCacheControlValue);
        http.SetHTTPRequestHeaderValue(handle, kUserAgentHeader, kUserAgentValue);
        http.SetHTTPRequestNetworkActivityTimeout(handle, kNetworkActivityTimeoutSeconds);
        http.SetHTTPRequestContextValue(handle, request.id);

        SteamAPICall_t call = 0;
        if (!http.SendHTTPRequest(handle, &call)) {
            http.ReleaseHTTPRequest(handle);
            FinishRequest(request.id, Outcome::kRetry, FailureReason::kRequestFailed, 0, std::nullopt);
            continue;
        }
        m_open.push_back({request.id, handle, call});
        m_host.TrackCall(call);
        m_host.DevPrint("Requesting HTTP download of " + url);
    }
}

void HttpDownloadClient::OnCompleted(const HTTPRequestCompleted_t& result, bool ioFailure, SteamAPICall_t call) {
    ISteamHTTP* http = m_host.Http();
    if (http == nullptr) {
        return;
    }

    // The call handle identifies the request: Steam does not promise a valid payload with an I/O failure.
    const auto open = std::find_if(m_open.begin(), m_open.end(),
                                   [call](const OpenRequest& request) { return request.call == call; });
    const ActiveRequest* active = open != m_open.end() ? m_scheduler.FindActive(open->id) : nullptr;
    if (active == nullptr) {
        // Late or foreign completions never touch a request this client still owns.
        if (!ioFailure && !OwnsHandle(result.m_hRequest)) {
            http->ReleaseHTTPRequest(result.m_hRequest);
        }
        return;
    }

    const RequestId id = open->id;
    const HTTPRequestHandle handle = open->handle;
    m_open.erase(open);
    const std::string gamePath = active->file.gamePath;
    const int status = ioFailure ? 0 : static_cast<int>(result.m_eStatusCode);

    Classification classification{Outcome::kRetry, FailureReason::kTransport};
    std::vector<uint8> body;
    bool bodyRead = true;
    if (!ioFailure && result.m_bRequestSuccessful) {
        uint32 bodySize = 0;
        if (http->GetHTTPResponseBodySize(handle, &bodySize) && bodySize > 0) {
            body.resize(bodySize);
            bodyRead = http->GetHTTPResponseBodyData(handle, body.data(), bodySize);
        }
    }
    if (!ioFailure && bodyRead) {
        ResponseInfo response;
        response.transportOk = result.m_bRequestSuccessful;
        response.status = status;
        response.body = std::string_view(reinterpret_cast<const char*>(body.data()), body.size());
        response.bodySize = body.size();
        classification = Classify(response, gamePath);
    }

    // Retry-After accompanies a server's own retryable answer, such as 429 or 503.
    std::optional<double> retryAfter;
    if (classification.outcome == Outcome::kRetry && !ioFailure && result.m_bRequestSuccessful) {
        const std::string value = ReadHeader(*http, handle, kRetryAfterHeader);
        if (!value.empty()) {
            retryAfter = ParseRetryAfter(value, ReadHeader(*http, handle, kDateHeader), m_host.UnixTime());
        }
    }

    std::optional<std::uint64_t> savedBytes;
    if (classification.outcome == Outcome::kSaved) {
        const std::uint32_t size = static_cast<std::uint32_t>(body.size());
        if (m_host.FileExists(gamePath) || m_host.SaveFile(gamePath, body.data(), size)) {
            savedBytes = size;
        } else {
            classification = {Outcome::kFailed, FailureReason::kWriteFailed};
        }
    }

    http->ReleaseHTTPRequest(handle);
    FinishRequest(id, classification.outcome, classification.reason, status, savedBytes, retryAfter);
}

void HttpDownloadClient::FinishRequest(RequestId id, Outcome outcome, FailureReason reason, int status,
                                       std::optional<std::uint64_t> savedBytes, std::optional<double> retryAfter) {
    const ActiveRequest* active = m_scheduler.FindActive(id);
    if (active == nullptr) {
        return;
    }
    const std::string gamePath = active->file.gamePath;
    const std::uint32_t advertisedSize = active->file.advertisedSize;
    const double delay = RetryDelaySeconds(active->file.retriesUsed + 1, retryAfter);
    m_stats.FinishActive(id, advertisedSize, savedBytes);

    switch (m_scheduler.Finish(id, outcome, m_retryBudget, m_host.Now(), retryAfter)) {
        case FinishResult::kSaved:
            m_host.DevPrint("Saved " + gamePath + " from HTTP");
            break;
        case FinishResult::kRequeued: {
            char delayText[kDelayTextBytes];
            std::snprintf(delayText, sizeof(delayText), " in %.1f s", delay);
            m_host.DevPrint("Retrying HTTP download of " + gamePath + delayText + ": " + FailureText(reason, status));
            break;
        }
        case FinishResult::kFailed:
            m_stats.RemoveExpected(advertisedSize);
            m_host.Print("HTTP download of " + gamePath + " failed: " + FailureText(reason, status));
            break;
        case FinishResult::kUnknown:
            break;
    }
}

void HttpDownloadClient::FailAllWithoutHttp() {
    // Without Steam HTTP the open handles cannot be released, and no completion will arrive for them.
    ReleaseOpen();
    while (!m_scheduler.Active().empty()) {
        const RequestId id = m_scheduler.Active().front().id;
        FinishRequest(id, Outcome::kFailed, FailureReason::kRequestFailed, 0, std::nullopt);
    }
    // Files waiting for a retry fail too.
    const double anyTime = std::numeric_limits<double>::infinity();
    for (const ActiveRequest& request : m_scheduler.Start(std::numeric_limits<int>::max(), anyTime)) {
        FinishRequest(request.id, Outcome::kFailed, FailureReason::kRequestFailed, 0, std::nullopt);
    }
}

void HttpDownloadClient::RefreshProgress(ISteamHTTP* http) {
    const double now = m_host.Now();
    float oldestFraction = 0.0f;
    const RequestId oldestId = m_scheduler.Active().empty() ? kInvalidRequestId : m_scheduler.Active().front().id;
    for (const OpenRequest& open : m_open) {
        const ActiveRequest* active = m_scheduler.FindActive(open.id);
        if (active == nullptr) {
            continue;
        }
        float percent = 0.0f;
        if (http == nullptr || !http->GetHTTPDownloadProgressPct(open.handle, &percent)) {
            percent = 0.0f;
        }
        const float fraction = ClampPercent(percent) / kPercentScale;
        m_stats.UpdateActive(open.id, static_cast<std::uint64_t>(fraction * active->file.advertisedSize));
        if (open.id == oldestId) {
            oldestFraction = fraction;
        }
    }

    m_stats.Sample(now);
    // The engine redraws the loading screen for each primary point and status change, so both are throttled.
    if (!m_statusShown || now - m_lastStatusTime >= kStatusRefreshSeconds) {
        m_statusShown = true;
        m_lastStatusTime = now;
        const StatusValues status = ComputeStatus(m_scheduler, m_stats);
        const int point = std::max(m_lastPoint, status.primaryPoint);
        if (point != m_lastPoint) {
            m_lastPoint = point;
            m_host.ContinueProgress(point);
        }
        m_host.SetStatus(status);
    }
    if (oldestId != kInvalidRequestId) {
        m_host.SetSecondary(oldestFraction, m_scheduler.Active().front().file.gamePath);
    }
}

void HttpDownloadClient::FinishBatch() {
    m_host.Print(FormatSummary(m_scheduler.SavedFiles(), m_stats.CompletedBytes(), m_host.Now() - m_startTime,
                               m_scheduler.FailedFiles()));
    m_host.StopProgress();
    ResetBatch();
    m_host.IssueRetry();
}

bool HttpDownloadClient::Stop() {
    for (const OpenRequest& open : m_open) {
        const ActiveRequest* active = m_scheduler.FindActive(open.id);
        if (active != nullptr) {
            m_host.DevPrint("Aborting HTTP download of " + active->file.gamePath);
        }
    }
    ReleaseOpen();

    const bool wasRunning = m_running;
    ResetBatch();
    if (wasRunning) {
        m_host.StopProgress();
        m_host.Print("HTTP downloads stopped.");
    }
    return wasRunning;
}

void HttpDownloadClient::Abandon() {
    ReleaseOpen();
    ResetBatch();
}

void HttpDownloadClient::ReleaseOpen() {
    ISteamHTTP* http = m_host.Http();
    for (const OpenRequest& open : m_open) {
        m_host.UntrackCall(open.call);
        if (http != nullptr) {
            http->ReleaseHTTPRequest(open.handle);
        }
    }
    m_open.clear();
}

void HttpDownloadClient::ResetBatch() {
    m_open.clear();
    m_scheduler.Clear();
    m_stats.Reset();
    m_running = false;
    m_lastPoint = 0;
    m_statusShown = false;
}

bool HttpDownloadClient::OwnsHandle(HTTPRequestHandle handle) const {
    return std::any_of(m_open.begin(), m_open.end(),
                       [handle](const OpenRequest& request) { return request.handle == handle; });
}

} // namespace http_download
