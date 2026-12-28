#include "http_download_steam.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <limits>

namespace http_download {

namespace {

constexpr const char* kCacheControlHeader = "Cache-Control";
constexpr const char* kCacheControlValue = "no-cache";
// Content-Length and Content-Range count encoded bytes, so only an unencoded body can be checked and continued.
constexpr const char* kAcceptEncodingHeader = "Accept-Encoding";
constexpr const char* kIdentityEncoding = "identity";
constexpr const char* kUserAgentHeader = "User-Agent";
// The user agent the stock engine sends.
constexpr const char* kUserAgentValue = "Half-Life";
constexpr const char* kRetryAfterHeader = "Retry-After";
constexpr const char* kDateHeader = "Date";
constexpr const char* kRangeHeader = "Range";
constexpr const char* kIfRangeHeader = "If-Range";
constexpr const char* kContentRangeHeader = "Content-Range";
constexpr const char* kContentLengthHeader = "Content-Length";
constexpr const char* kContentEncodingHeader = "Content-Encoding";
constexpr const char* kEtagHeader = "ETag";
constexpr const char* kLastModifiedHeader = "Last-Modified";
constexpr int kStatusOk = 200;
constexpr int kStatusPartialContent = 206;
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

std::string FailureText(FailureReason reason, int status) {
    std::string text = DescribeFailure(reason);
    if (reason == FailureReason::kHttpStatus) {
        text += " (" + std::to_string(status) + ")";
    }
    return text;
}

// complete tells whether bytes is the size of the whole file.
std::string MismatchText(std::uint64_t bytes, std::uint32_t advertisedSize, bool complete) {
    return std::string(complete ? " (" : " (over ") + std::to_string(bytes) +
           " bytes, but the game server's file has " + std::to_string(advertisedSize) + ")";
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
    m_server = m_host.ServerName();
    m_startTime = m_host.Now();
    m_lastPoint = 0;
    m_statusShown = false;
    m_stats.Sample(m_startTime);
    m_host.StartProgress(m_baseUrl, kProgressResolution);
    return true;
}

void HttpDownloadClient::Update(int maxActive, int retryBudget) {
    m_retryBudget = retryBudget;
    DropForeignReserves();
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
    RefreshProgress();
}

void HttpDownloadClient::StartRequests(ISteamHTTP& http, int maxActive) {
    // Requests that fail at once free their place only for the next frame.
    for (int count = 0; count < maxActive; ++count) {
        const int limit = std::min(maxActive, static_cast<int>(m_scheduler.ActiveCount()) + 1);
        const std::vector<ActiveRequest> started = m_scheduler.Start(limit, m_host.Now());
        if (started.empty() || !StartRequest(http, started.front())) {
            return;
        }
    }
}

bool HttpDownloadClient::StartRequest(ISteamHTTP& http, const ActiveRequest& request) {
    if (SkipReserved(request)) {
        return true;
    }
    OpenRequest open;
    open.id = request.id;
    open.gamePath = request.file.gamePath;
    open.advertisedSize = request.file.advertisedSize;
    open.url = BuildRequestUrl(m_baseUrl, open.gamePath);
    open.partial = std::make_unique<PartialDownload>(m_host, open.gamePath);
    open.offset = LoadPartial(open);
    // Reading a large partial file holds up the frame, so the next one has to wait for another.
    const bool startMore = !open.partial->ReadData();
    m_scheduler.SetResumedBytes(open.id, open.offset);
    m_stats.StartActive(open.id, request.file.expectedBytes, open.offset, request.file.keptBytes);

    open.handle = http.CreateHTTPRequest(k_EHTTPMethodGET, open.url.c_str());
    if (open.handle == INVALID_HTTPREQUEST_HANDLE) {
        EndRequest(open, {Outcome::kFailed, FailureReason::kRequestFailed}, 0);
        return startMore;
    }
    if (!SendRequest(http, open)) {
        http.ReleaseHTTPRequest(open.handle);
        EndRequest(open, {Outcome::kRetry, FailureReason::kRequestFailed}, 0);
        return startMore;
    }
    m_host.TrackCall(open.call);
    m_host.DevPrint("Requesting HTTP download of " + open.url +
                    (open.offset > 0 ? " from byte " + std::to_string(open.offset) : ""));
    m_open.push_back(std::move(open));
    return startMore;
}

bool HttpDownloadClient::SkipReserved(const ActiveRequest& request) {
    const auto reserve = std::find_if(m_reserved.begin(), m_reserved.end(), [&request](const ReservedFile& file) {
        return SameFile(file.gamePath, request.file.gamePath);
    });
    if (reserve == m_reserved.end()) {
        return false;
    }
    if (reserve->advertisedSize != request.file.advertisedSize) {
        // The game server's file changed, and the one on the web server may have, too.
        m_host.RemoveDownload(PartialDataPath(reserve->gamePath));
        m_reserved.erase(reserve);
        return false;
    }
    m_host.DevPrint("Not repeating the HTTP download of " + request.file.gamePath + ": " +
                    FailureText(FailureReason::kSizeMismatch, 0));
    m_scheduler.Finish(request.id, Outcome::kFailed, m_retryBudget, m_host.Now());
    m_stats.RemoveExpected(request.file.expectedBytes);
    return true;
}

std::uint64_t HttpDownloadClient::LoadPartial(OpenRequest& open) {
    const auto known = std::find_if(m_suspended.begin(), m_suspended.end(), [&open](const SuspendedFile& file) {
        return SameFile(file.gamePath, open.gamePath);
    });
    if (known == m_suspended.end()) {
        return open.partial->Load(open.url).value_or(0);
    }
    return open.partial->Resume(open.url, known->point).value_or(0);
}

bool HttpDownloadClient::SendRequest(ISteamHTTP& http, OpenRequest& open) {
    http.SetHTTPRequestHeaderValue(open.handle, kCacheControlHeader, kCacheControlValue);
    http.SetHTTPRequestHeaderValue(open.handle, kAcceptEncodingHeader, kIdentityEncoding);
    http.SetHTTPRequestHeaderValue(open.handle, kUserAgentHeader, kUserAgentValue);
    http.SetHTTPRequestNetworkActivityTimeout(open.handle, kNetworkActivityTimeoutSeconds);
    http.SetHTTPRequestContextValue(open.handle, open.id);
    if (open.offset > 0) {
        // Range must never go out without If-Range: a changed file would then continue the old one.
        const std::string range = "bytes=" + std::to_string(open.offset) + "-";
        const std::string& validator = open.partial->Kept()->info.validator;
        if (!http.SetHTTPRequestHeaderValue(open.handle, kIfRangeHeader, validator.c_str()) ||
            !http.SetHTTPRequestHeaderValue(open.handle, kRangeHeader, range.c_str())) {
            open.offset = 0;
            m_stats.ResetActive(open.id);
        }
    }
    return http.SendHTTPRequestAndStreamResponse(open.handle, &open.call);
}

void HttpDownloadClient::ReadResponseHeaders(ISteamHTTP& http, OpenRequest& open) {
    if (open.headersRead) {
        return;
    }
    open.headersRead = true;
    open.version.etag = ReadHeader(http, open.handle, kEtagHeader);
    open.version.lastModified = ReadHeader(http, open.handle, kLastModifiedHeader);
    open.version.date = ReadHeader(http, open.handle, kDateHeader);
    const std::string range = ReadHeader(http, open.handle, kContentRangeHeader);
    open.hasRange = !range.empty();
    open.range = ParseContentRange(range);

    const std::string encoding = ReadHeader(http, open.handle, kContentEncodingHeader);
    if (!encoding.empty() && encoding != kIdentityEncoding) {
        // The server ignored the requested encoding: its lengths and validators do not describe the bytes received.
        open.version.etag.clear();
        open.version.lastModified.clear();
        open.range.reset();
        return;
    }
    if (!open.hasRange) {
        open.declaredBytes = ParseContentLength(ReadHeader(http, open.handle, kContentLengthHeader));
    }
}

void HttpDownloadClient::OnDataReceived(const HTTPRequestDataReceived_t& data) {
    ISteamHTTP* http = m_host.Http();
    const auto found = std::find_if(m_open.begin(), m_open.end(), [&data](const OpenRequest& request) {
        return request.handle == data.m_hRequest && request.id == data.m_ulContextValue;
    });
    if (http == nullptr || found == m_open.end()) {
        return;
    }
    const std::optional<Classification> failure = Receive(*http, *found, data);
    if (!failure.has_value()) {
        if (!found->skipReason.has_value()) {
            m_stats.UpdateActive(found->id, found->FileBytes());
        }
        return;
    }
    OpenRequest open = std::move(*found);
    m_open.erase(found);
    m_host.UntrackCall(open.call);
    http->ReleaseHTTPRequest(open.handle);
    EndRequest(open, *failure, 0);
}

std::optional<Classification> HttpDownloadClient::Receive(ISteamHTTP& http, OpenRequest& open,
                                                          const HTTPRequestDataReceived_t& data) {
    if (data.m_cBytesReceived == 0) {
        return std::nullopt;
    }
    std::vector<std::uint8_t> chunk(data.m_cBytesReceived);
    // A missed chunk would leave a hole.
    if (data.m_cOffset != open.received ||
        !http.GetHTTPStreamingResponseBodyData(open.handle, data.m_cOffset, chunk.data(), data.m_cBytesReceived)) {
        return Classification{Outcome::kRetry, FailureReason::kTransport};
    }
    if (!open.headersRead) {
        ReadResponseHeaders(http, open);
        const std::optional<Classification> failure = BeginBody(open);
        if (failure.has_value()) {
            return failure;
        }
    }

    open.received += chunk.size();
    const std::uint64_t fileBytes = open.FileBytes();
    if (open.declaredBytes.has_value() && fileBytes > *open.declaredBytes) {
        return Classification{Outcome::kRetry, FailureReason::kOversizedBody};
    }
    if (fileBytes > kMaxFileBytes) {
        return Classification{Outcome::kFailed, FailureReason::kTooLarge};
    }
    if (open.skipReason.has_value()) {
        if (open.received - open.skippedFrom <= kMaxSkippedBytes) {
            return std::nullopt;
        }
        return Classification{Outcome::kFailed, *open.skipReason};
    }
    if (!open.writing) {
        // Windows builds the engine without exception unwinding, which rules out a range insert.
        const std::size_t heldBytes = open.held.size();
        open.held.resize(heldBytes + chunk.size());
        std::copy(chunk.begin(), chunk.end(), open.held.begin() + static_cast<std::ptrdiff_t>(heldBytes));
        return open.held.size() > kMaxHeldBodyBytes ? BeginWriting(open) : std::nullopt;
    }
    if (OutgrowsAdvertisedSize(open)) {
        SkipBody(open, FailureReason::kSizeMismatch);
        return std::nullopt;
    }
    if (!open.partial->Append(chunk.data(), chunk.size())) {
        return Classification{Outcome::kFailed, FailureReason::kWriteFailed};
    }
    return std::nullopt;
}

// Without a declared size, this is the first sign of a wrong file. With one, the complete file can go in reserve.
bool HttpDownloadClient::OutgrowsAdvertisedSize(const OpenRequest& open) {
    const std::optional<std::uint64_t> advertised = ExactAdvertisedSize(open.advertisedSize);
    return !open.declaredBytes.has_value() && advertised.has_value() && open.FileBytes() > *advertised;
}

void HttpDownloadClient::SkipBody(OpenRequest& open, FailureReason reason) {
    open.partial->DropWritten();
    open.writing = false;
    open.skipReason = reason;
    open.skippedFrom = open.received;
}

// Decides whether a response continues the partial file. Only a 206 response has a usable Content-Range.
std::optional<Classification> HttpDownloadClient::BeginBody(OpenRequest& open) {
    if (!open.hasRange || open.offset == 0) {
        return std::nullopt;
    }
    if (!open.range.has_value() ||
        !ContinuesPartial(open.partial->Kept()->info, open.offset, *open.range, open.version)) {
        return Classification{Outcome::kRestart, FailureReason::kRangeRejected};
    }
    if (!open.partial->Continue()) {
        return Classification{Outcome::kRestart, FailureReason::kRangeRejected};
    }
    open.resumed = true;
    open.writing = true;
    // A server may send less than the rest. The size check then asks for another part.
    open.declaredBytes = open.range->total;
    RaiseExpectedBytes(open);
    return std::nullopt;
}

// Moves a body that outgrew memory to a new partial file. The status is not known yet, so this may still be an error
// page. SettlePartial removes it then.
std::optional<Classification> HttpDownloadClient::BeginWriting(OpenRequest& open) {
    if (open.declaredBytes.value_or(0) > kMaxFileBytes) {
        return Classification{Outcome::kFailed, FailureReason::kTooLarge};
    }
    const std::string_view start(reinterpret_cast<const char*>(open.held.data()), open.held.size());
    if (!IsMarkupAllowedPath(open.gamePath) && LooksLikeHtml(start)) {
        SkipBody(open, FailureReason::kHtmlBody);
        return std::nullopt;
    }
    if (OutgrowsAdvertisedSize(open)) {
        SkipBody(open, FailureReason::kSizeMismatch);
        return std::nullopt;
    }
    const std::string validator = open.hasRange ? std::string() : StrongValidator(open.version);
    if (!open.partial->Begin(open.url, validator, open.declaredBytes) ||
        !open.partial->Append(open.held.data(), open.held.size())) {
        return Classification{Outcome::kFailed, FailureReason::kWriteFailed};
    }
    open.writing = true;
    open.held = std::vector<std::uint8_t>();
    if (open.offset > 0) {
        m_stats.ResetActive(open.id);
    }
    RaiseExpectedBytes(open);
    return std::nullopt;
}

// The advertised size of a file over 16 MiB is only a lower bound.
void HttpDownloadClient::RaiseExpectedBytes(const OpenRequest& open) {
    if (open.advertisedSize < kSaturatedAdvertisedSize || !open.declaredBytes.has_value() ||
        *open.declaredBytes < open.advertisedSize) {
        return;
    }
    m_scheduler.SetExpectedBytes(open.id, *open.declaredBytes);
    m_stats.RaiseExpected(open.id, *open.declaredBytes);
}

void HttpDownloadClient::OnCompleted(const HTTPRequestCompleted_t& result, bool ioFailure, SteamAPICall_t call) {
    ISteamHTTP* http = m_host.Http();
    if (http == nullptr) {
        return;
    }

    // The call handle identifies the request: Steam does not promise a valid payload with an I/O failure.
    const auto found = std::find_if(m_open.begin(), m_open.end(),
                                    [call](const OpenRequest& request) { return request.call == call; });
    if (found == m_open.end()) {
        // Late or foreign completions never touch a request this client still owns.
        if (!ioFailure && !OwnsHandle(result.m_hRequest)) {
            http->ReleaseHTTPRequest(result.m_hRequest);
        }
        return;
    }
    OpenRequest open = std::move(*found);
    m_open.erase(found);

    const int status = ioFailure ? 0 : static_cast<int>(result.m_eStatusCode);
    Classification classification{Outcome::kRetry, FailureReason::kTransport};
    // Retry-After accompanies a server's own retryable answer, such as 429 or 503.
    std::optional<double> retryAfter;
    if (!ioFailure && result.m_bRequestSuccessful) {
        ReadResponseHeaders(*http, open);
        ResponseInfo response;
        response.transportOk = true;
        response.status = status;
        response.ranged = open.offset > 0;
        response.resumed = open.resumed;
        response.body = std::string_view(reinterpret_cast<const char*>(open.held.data()), open.held.size());
        response.bodySize = open.FileBytes();
        classification = Classify(response, open.gamePath);
        if (classification.outcome == Outcome::kSaved) {
            classification = CheckSize(open.FileBytes(), open.declaredBytes, open.advertisedSize);
        }
        if (classification.outcome == Outcome::kRetry) {
            const std::string value = ReadHeader(*http, open.handle, kRetryAfterHeader);
            if (!value.empty()) {
                retryAfter = ParseRetryAfter(value, open.version.date, m_host.UnixTime());
            }
        }
    }
    http->ReleaseHTTPRequest(open.handle);

    if (classification.outcome == Outcome::kSaved) {
        classification = SaveBody(open);
    }
    EndRequest(open, classification, status, retryAfter);
}

Classification HttpDownloadClient::SaveBody(OpenRequest& open) {
    if (m_host.FileExists(open.gamePath)) {
        if (open.writing || open.offset > 0) {
            open.partial->Discard();
        }
        Forget(open.gamePath);
        return {Outcome::kSaved, FailureReason::kNone};
    }
    if (!open.writing && (!open.partial->Begin(open.url, {}, std::nullopt) ||
                          !open.partial->Append(open.held.data(), open.held.size()))) {
        return {Outcome::kFailed, FailureReason::kWriteFailed};
    }
    Forget(open.gamePath);
    switch (open.partial->Complete()) {
        case CompleteResult::kPlaced:
            break;
        case CompleteResult::kDamaged:
            return {Outcome::kRetry, FailureReason::kDamagedFile};
        case CompleteResult::kWriteFailed:
            return {Outcome::kFailed, FailureReason::kWriteFailed};
    }
    return {Outcome::kSaved, FailureReason::kNone};
}

bool HttpDownloadClient::ReserveBody(OpenRequest& open) {
    Forget(open.gamePath);
    // Only the response's own size shows that the file is complete.
    const bool complete = open.declaredBytes == open.FileBytes() && !open.skipReason.has_value();
    const bool stored = complete && !m_host.FileExists(open.gamePath) &&
                        (open.writing || (open.partial->Begin(open.url, {}, std::nullopt) &&
                                          open.partial->Append(open.held.data(), open.held.size())));
    if (!stored) {
        open.partial->Discard();
        return false;
    }
    if (!open.partial->Reserve()) {
        return false;
    }
    m_reserved.push_back({m_server, open.gamePath, open.advertisedSize, open.partial->Written(),
                          open.partial->WrittenChecksum()});
    return true;
}

void HttpDownloadClient::EndRequest(OpenRequest& open, Classification result, int status,
                                    std::optional<double> retryAfter) {
    const ActiveRequest* active = m_scheduler.FindActive(open.id);
    if (active == nullptr) {
        return;
    }
    const std::uint64_t expectedBytes = active->file.expectedBytes;
    const double delay = RetryDelaySeconds(active->file.retriesUsed + 1, retryAfter);

    std::optional<std::uint64_t> savedBytes;
    std::uint64_t keptBytes = 0;
    bool reserved = false;
    // A request that ended while its body was skipped has no status, so the body may have been an error page.
    const bool gaveUp = open.skipReason.has_value() && status == 0;
    if (result.outcome == Outcome::kSaved) {
        savedBytes = open.FileBytes();
    } else if (gaveUp) {
        keptBytes = SuspendPartial(open, false);
    } else if (result.reason == FailureReason::kSizeMismatch) {
        reserved = ReserveBody(open);
    } else {
        keptBytes = SettlePartial(open, result, status);
    }

    const FinishResult finish =
        m_scheduler.Finish(open.id, result.outcome, m_retryBudget, m_host.Now(), retryAfter, keptBytes);
    const bool again = finish == FinishResult::kRequeued || finish == FinishResult::kRestarted;
    m_stats.FinishActive(open.id, savedBytes, again ? keptBytes : 0);

    std::string failure = FailureText(result.reason, status);
    if (result.reason == FailureReason::kSizeMismatch) {
        failure += MismatchText(open.FileBytes(), open.advertisedSize, !gaveUp);
        if (reserved) {
            failure += ". It is kept in case the game server does not send its own";
        }
    }
    switch (finish) {
        case FinishResult::kSaved:
            m_host.DevPrint("Saved " + open.gamePath + " from HTTP");
            break;
        case FinishResult::kRequeued: {
            char delayText[kDelayTextBytes];
            std::snprintf(delayText, sizeof(delayText), " in %.1f s", delay);
            m_host.DevPrint("Retrying HTTP download of " + open.gamePath + delayText + ": " + failure);
            break;
        }
        case FinishResult::kRestarted:
            m_host.DevPrint("Restarting HTTP download of " + open.gamePath + ": " + failure);
            break;
        case FinishResult::kFailed:
            m_stats.RemoveExpected(expectedBytes);
            m_host.Print("HTTP download of " + open.gamePath + " failed: " + failure);
            break;
        case FinishResult::kUnknown:
            break;
    }
}

std::uint64_t HttpDownloadClient::SettlePartial(OpenRequest& open, Classification result, int status) {
    switch (result.reason) {
        case FailureReason::kTransport:
        case FailureReason::kTruncatedBody:
        case FailureReason::kRequestFailed: {
            // Steam reports the status of a response that was cut off. A body being written may be an error page.
            const bool isFile = status == (open.resumed ? kStatusPartialContent : kStatusOk);
            if (open.writing && status != 0 && !isFile) {
                open.partial->DropWritten();
            }
            return SuspendPartial(open, isFile);
        }
        case FailureReason::kHttpStatus:
            // An error answer says nothing about an earlier partial file.
            open.partial->DropWritten();
            return SuspendPartial(open, false);
        default:
            Forget(open.gamePath);
            open.partial->Discard();
            return 0;
    }
}

std::uint64_t HttpDownloadClient::SuspendPartial(OpenRequest& open, bool isFile) {
    const std::uint64_t keptBytes = open.partial->Suspend(isFile);
    Forget(open.gamePath);
    if (open.partial->Kept().has_value()) {
        m_suspended.push_back({open.gamePath, *open.partial->Kept()});
    }
    return keptBytes;
}

void HttpDownloadClient::Forget(const std::string& gamePath) {
    m_suspended.erase(std::remove_if(m_suspended.begin(), m_suspended.end(),
                                     [&gamePath](const SuspendedFile& file) {
                                         return SameFile(file.gamePath, gamePath);
                                     }),
                      m_suspended.end());
}

void HttpDownloadClient::RemoveObsoletePartials() {
    for (auto file = m_suspended.begin(); file != m_suspended.end();) {
        if (!m_host.FileExists(file->gamePath)) {
            ++file;
            continue;
        }
        RemovePartial(m_host, file->gamePath);
        file = m_suspended.erase(file);
    }
    for (auto file = m_reserved.begin(); file != m_reserved.end();) {
        if (!m_host.FileExists(file->gamePath)) {
            ++file;
            continue;
        }
        m_host.RemoveDownload(PartialDataPath(file->gamePath));
        file = m_reserved.erase(file);
    }
}

void HttpDownloadClient::DropForeignReserves() {
    if (m_reserved.empty()) {
        return;
    }
    const std::string server = m_host.ServerName();
    for (auto file = m_reserved.begin(); file != m_reserved.end();) {
        if (file->server == server) {
            ++file;
            continue;
        }
        m_host.RemoveDownload(PartialDataPath(file->gamePath));
        file = m_reserved.erase(file);
    }
}

bool HttpDownloadClient::HasReserve(std::string_view gamePath) {
    DropForeignReserves();
    return std::any_of(m_reserved.begin(), m_reserved.end(),
                       [gamePath](const ReservedFile& file) { return SameFile(file.gamePath, gamePath); });
}

ReserveResult HttpDownloadClient::SettleReserve(std::string_view gamePath) {
    DropForeignReserves();
    const auto found = std::find_if(m_reserved.begin(), m_reserved.end(), [gamePath](const ReservedFile& file) {
        return SameFile(file.gamePath, gamePath);
    });
    if (found == m_reserved.end()) {
        return ReserveResult::kNone;
    }
    const ReservedFile file = std::move(*found);
    m_reserved.erase(found);

    const std::string data = PartialDataPath(file.gamePath);
    if (m_host.FileExists(file.gamePath)) {
        m_host.RemoveDownload(data);
        return ReserveResult::kNone;
    }
    const bool intact = HasContent(m_host, data, file.bytes, file.checksum);
    if (intact && !m_host.AcceptReserve(file.gamePath, data)) {
        m_host.Print("The HTTP copy of " + file.gamePath + " does not match the server's file and was removed.");
        m_host.RemoveDownload(data);
        return ReserveResult::kRefused;
    }
    if (!intact || !m_host.PlaceDownload(data, file.gamePath, file.bytes)) {
        m_host.Print("The HTTP copy of " + file.gamePath + " is lost.");
        m_host.RemoveDownload(data);
        return ReserveResult::kLost;
    }
    m_host.Print("The game server did not send " + file.gamePath + ". Using the HTTP copy of another size" +
                 MismatchText(file.bytes, file.advertisedSize, true) + ".");
    return ReserveResult::kPlaced;
}

void HttpDownloadClient::FailAllWithoutHttp() {
    // Without Steam HTTP the open handles cannot be released, and no completion will arrive for them.
    const Classification failure{Outcome::kFailed, FailureReason::kRequestFailed};
    std::vector<OpenRequest> interrupted = std::move(m_open);
    m_open.clear();
    for (OpenRequest& open : interrupted) {
        m_host.UntrackCall(open.call);
        EndRequest(open, failure, 0);
    }
    // Files not started yet and those waiting for a retry fail too. A file listed twice starts only after its first
    // entry ended.
    const double anyTime = std::numeric_limits<double>::infinity();
    while (!m_scheduler.Empty()) {
        for (const ActiveRequest& request : m_scheduler.Start(std::numeric_limits<int>::max(), anyTime)) {
            OpenRequest open;
            open.id = request.id;
            open.gamePath = request.file.gamePath;
            open.partial = std::make_unique<PartialDownload>(m_host, open.gamePath);
            m_stats.StartActive(open.id, request.file.expectedBytes, 0, request.file.keptBytes);
            EndRequest(open, failure, 0);
        }
    }
}

void HttpDownloadClient::RefreshProgress() {
    const double now = m_host.Now();
    float oldestFraction = 0.0f;
    const RequestId oldestId = m_scheduler.Active().empty() ? kInvalidRequestId : m_scheduler.Active().front().id;
    for (const OpenRequest& open : m_open) {
        const std::uint64_t total = open.declaredBytes.value_or(open.advertisedSize);
        if (open.id == oldestId && total > 0) {
            // Until the first chunk, a resumed file shows what is on disk.
            const std::uint64_t done = open.headersRead ? open.FileBytes() : open.offset;
            oldestFraction = std::min(static_cast<float>(done) / static_cast<float>(total), 1.0f);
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
        m_host.DevPrint("Aborting HTTP download of " + open.gamePath);
    }
    ReleaseOpen();
    RemoveObsoletePartials();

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
    RemoveObsoletePartials();
    for (const ReservedFile& file : m_reserved) {
        m_host.RemoveDownload(PartialDataPath(file.gamePath));
    }
    m_reserved.clear();
    ResetBatch();
}

void HttpDownloadClient::ReleaseOpen() {
    ISteamHTTP* http = m_host.Http();
    for (OpenRequest& open : m_open) {
        SuspendPartial(open, false);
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
