#include "http_download_policy.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>

namespace http_download {

namespace {

constexpr std::string_view kHttpScheme = "http://";
constexpr std::string_view kHttpsScheme = "https://";
constexpr std::string_view kDoctypeHtml = "<!doctype html";
constexpr std::string_view kHtmlTag = "<html";
constexpr std::string_view kUtf8ByteOrderMark = "\xEF\xBB\xBF";

constexpr int kHttpStatusOk = 200;
constexpr int kHttpStatusPartialContent = 206;
constexpr int kHttpStatusNotModified = 304;
constexpr int kHttpStatusRequestTimeout = 408;
constexpr int kHttpStatusRangeNotSatisfiable = 416;
constexpr int kHttpStatusTooManyRequests = 429;
constexpr int kFirstServerErrorStatus = 500;
constexpr int kLastServerErrorStatus = 599;

constexpr int kSecondsPerMinute = 60;
constexpr int kSecondsPerHour = 60 * kSecondsPerMinute;
// The longest duration shown, 99:59:59.
constexpr int kMaxDurationHours = 100;
constexpr double kMaxDurationSeconds = static_cast<double>(kMaxDurationHours) * kSecondsPerHour - 1.0;

constexpr char kHexDigits[] = "0123456789ABCDEF";
constexpr int kHexDigitBits = 4;
constexpr unsigned kLowNibbleMask = 0x0F;

constexpr std::size_t kNumberBufferBytes = 64;

// Retry-After delay-seconds beyond this are not accumulated further; any such value exceeds the delay cap.
constexpr double kMaxParsedRetryAfterSeconds = 1e9;
constexpr int kMaxBackoffDoublings = 30;
constexpr int kDecimalBase = 10;

// RFC 9110 IMF-fixdate fields.
constexpr std::string_view kDayNames[] = {"Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"};
constexpr std::string_view kMonthNames[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                            "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
constexpr int kDaysInMonth[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
constexpr std::size_t kTwoDigits = 2;
constexpr std::size_t kYearDigits = 4;
constexpr int kFebruary = 2;
constexpr int kHoursPerDay = 24;
constexpr int kMinutesPerHour = 60;
// Allows a leap second.
constexpr int kMaxSecond = 60;
constexpr std::int64_t kSecondsPerDay = 86400;

// Howard Hinnant's days_from_civil: proleptic Gregorian dates in 400-year eras counted from March.
constexpr int kYearsPerEra = 400;
constexpr std::int64_t kDaysPerEra = 146097;
constexpr int kDaysPerYear = 365;
constexpr int kLeapYearInterval = 4;
constexpr int kCenturyYears = 100;
constexpr int kMarchBasedMonthDays = 153;
constexpr int kMarchBasedMonthTerms = 5;
constexpr int kMonthsFromMarch = 3;
constexpr int kMonthsToMarch = 9;
// Days from 0000-03-01 to 1970-01-01.
constexpr std::int64_t kDaysToUnixEpoch = 719468;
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

bool IsLeapYear(int year) {
    return (year % kLeapYearInterval == 0 && year % kCenturyYears != 0) || year % kYearsPerEra == 0;
}

std::int64_t DaysFromCivil(int year, int month, int day) {
    year -= month <= kFebruary ? 1 : 0;
    const int era = (year >= 0 ? year : year - (kYearsPerEra - 1)) / kYearsPerEra;
    const int yearOfEra = year - era * kYearsPerEra;
    const int marchMonth = month > kFebruary ? month - kMonthsFromMarch : month + kMonthsToMarch;
    const int dayOfYear = (kMarchBasedMonthDays * marchMonth + 2) / kMarchBasedMonthTerms + day - 1;
    const int dayOfEra = yearOfEra * kDaysPerYear + yearOfEra / kLeapYearInterval - yearOfEra / kCenturyYears +
                         dayOfYear;
    return static_cast<std::int64_t>(era) * kDaysPerEra + dayOfEra - kDaysToUnixEpoch;
}

// Consumes fixed-format text from the front.
class Reader {
public:
    explicit Reader(std::string_view text)
        : m_text(text) {
    }

    bool Literal(std::string_view expected) {
        if (m_text.substr(0, expected.size()) != expected) {
            return false;
        }
        m_text.remove_prefix(expected.size());
        return true;
    }

    std::optional<int> Digits(std::size_t count) {
        if (m_text.size() < count) {
            return std::nullopt;
        }
        int value = 0;
        for (std::size_t index = 0; index < count; ++index) {
            const char digit = m_text[index];
            if (digit < '0' || digit > '9') {
                return std::nullopt;
            }
            value = value * kDecimalBase + (digit - '0');
        }
        m_text.remove_prefix(count);
        return value;
    }

    // Returns the index of the name that comes next, or -1.
    template <std::size_t Count> int Name(const std::string_view (&names)[Count]) {
        for (std::size_t index = 0; index < Count; ++index) {
            if (Literal(names[index])) {
                return static_cast<int>(index);
            }
        }
        return -1;
    }

    bool Done() const {
        return m_text.empty();
    }

private:
    std::string_view m_text;
};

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

std::optional<std::uint64_t> ExactAdvertisedSize(std::uint32_t advertisedSize) {
    if (advertisedSize == 0 || advertisedSize >= kSaturatedAdvertisedSize) {
        return std::nullopt;
    }
    return advertisedSize;
}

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
        case FailureReason::kDamagedFile:
            return "the downloaded data changed on disk";
        case FailureReason::kRequestFailed:
            return "could not create the request";
        case FailureReason::kRangeRejected:
            return "the server's file changed or it cannot continue the download";
        case FailureReason::kTruncatedBody:
            return "the download ended early";
        case FailureReason::kOversizedBody:
            return "the server sent more than it declared";
        case FailureReason::kSizeMismatch:
            return "wrong file size";
        case FailureReason::kTooLarge:
            return "the file is too large";
    }
    return "unknown error";
}

double RetryDelaySeconds(int retryNumber, std::optional<double> retryAfterSeconds) {
    if (retryAfterSeconds.has_value()) {
        if (!(*retryAfterSeconds > 0.0)) {
            return 0.0;
        }
        return std::min(*retryAfterSeconds, kMaxRetryDelaySeconds);
    }
    const int doublings = std::clamp(retryNumber - 1, 0, kMaxBackoffDoublings);
    return std::min(std::ldexp(kRetryBaseDelaySeconds, doublings), kMaxRetryDelaySeconds);
}

std::optional<std::int64_t> ParseHttpDate(std::string_view text) {
    Reader reader(text);
    if (reader.Name(kDayNames) < 0 || !reader.Literal(", ")) {
        return std::nullopt;
    }
    const std::optional<int> day = reader.Digits(kTwoDigits);
    if (!day.has_value() || !reader.Literal(" ")) {
        return std::nullopt;
    }
    const int monthIndex = reader.Name(kMonthNames);
    if (monthIndex < 0 || !reader.Literal(" ")) {
        return std::nullopt;
    }
    const std::optional<int> year = reader.Digits(kYearDigits);
    if (!year.has_value() || !reader.Literal(" ")) {
        return std::nullopt;
    }
    const std::optional<int> hour = reader.Digits(kTwoDigits);
    if (!hour.has_value() || !reader.Literal(":")) {
        return std::nullopt;
    }
    const std::optional<int> minute = reader.Digits(kTwoDigits);
    if (!minute.has_value() || !reader.Literal(":")) {
        return std::nullopt;
    }
    const std::optional<int> second = reader.Digits(kTwoDigits);
    if (!second.has_value() || !reader.Literal(" GMT") || !reader.Done()) {
        return std::nullopt;
    }

    const int month = monthIndex + 1;
    int monthDays = kDaysInMonth[monthIndex];
    if (month == kFebruary && IsLeapYear(*year)) {
        ++monthDays;
    }
    if (*day < 1 || *day > monthDays || *hour >= kHoursPerDay || *minute >= kMinutesPerHour || *second > kMaxSecond) {
        return std::nullopt;
    }
    return DaysFromCivil(*year, month, *day) * kSecondsPerDay +
           static_cast<std::int64_t>(*hour) * kSecondsPerHour + static_cast<std::int64_t>(*minute) * kSecondsPerMinute +
           *second;
}

std::optional<double> ParseRetryAfter(std::string_view value, std::string_view dateHeader,
                                      std::int64_t nowUnixSeconds) {
    value = Trim(value);
    if (value.empty()) {
        return std::nullopt;
    }
    if (std::all_of(value.begin(), value.end(), [](char digit) { return digit >= '0' && digit <= '9'; })) {
        double seconds = 0.0;
        for (char digit : value) {
            seconds = seconds * kDecimalBase + (digit - '0');
            if (seconds > kMaxParsedRetryAfterSeconds) {
                break;
            }
        }
        return seconds;
    }

    const std::optional<std::int64_t> target = ParseHttpDate(value);
    if (!target.has_value()) {
        return std::nullopt;
    }
    const std::optional<std::int64_t> serverNow = ParseHttpDate(Trim(dateHeader));
    const std::int64_t reference = serverNow.has_value() ? *serverNow : nowUnixSeconds;
    return *target > reference ? static_cast<double>(*target - reference) : 0.0;
}

std::wstring WidenNumber(std::string_view ascii, std::wstring_view decimalSeparator) {
    std::wstring wide;
    wide.reserve(ascii.size());
    for (char character : ascii) {
        if (character == '.' && !decimalSeparator.empty()) {
            wide.append(decimalSeparator);
        } else {
            wide.push_back(static_cast<wchar_t>(static_cast<unsigned char>(character)));
        }
    }
    return wide;
}

bool IsMarkupAllowedPath(std::string_view gamePath) {
    const std::size_t separator = gamePath.find_last_of("/\\");
    const std::string_view name = separator == std::string_view::npos ? gamePath : gamePath.substr(separator + 1);
    const std::size_t dot = name.rfind('.');
    if (dot == std::string_view::npos) {
        return false;
    }
    const std::string_view extension = name.substr(dot + 1);
    return EqualsIgnoreCase(extension, "htm") || EqualsIgnoreCase(extension, "html") ||
           EqualsIgnoreCase(extension, "txt");
}

bool LooksLikeHtml(std::string_view body) {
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
    const bool whole = response.status == kHttpStatusOk || response.status == kHttpStatusNotModified;
    if (response.ranged) {
        // A range the client cannot use says nothing about the file itself. A 304 does not say which part it holds.
        const bool rangeStatus = response.status == kHttpStatusPartialContent ||
                                 response.status == kHttpStatusRangeNotSatisfiable ||
                                 response.status == kHttpStatusNotModified;
        const bool continues = response.resumed && response.status == kHttpStatusPartialContent;
        if (!continues && (rangeStatus || (whole && response.resumed))) {
            return {Outcome::kRestart, FailureReason::kRangeRejected};
        }
    }
    if (!whole && !(response.ranged && response.status == kHttpStatusPartialContent)) {
        return {Outcome::kFailed, FailureReason::kHttpStatus};
    }
    if (response.bodySize == 0) {
        return {Outcome::kFailed, FailureReason::kEmptyBody};
    }
    if (!IsMarkupAllowedPath(gamePath) && LooksLikeHtml(response.body)) {
        return {Outcome::kFailed, FailureReason::kHtmlBody};
    }
    return {Outcome::kSaved, FailureReason::kNone};
}

Classification CheckSize(std::uint64_t bytes, std::optional<std::uint64_t> declaredBytes,
                         std::uint32_t advertisedSize) {
    if (declaredBytes.has_value() && bytes < *declaredBytes) {
        return {Outcome::kRetry, FailureReason::kTruncatedBody};
    }
    if (declaredBytes.has_value() && bytes > *declaredBytes) {
        return {Outcome::kRetry, FailureReason::kOversizedBody};
    }
    if (bytes != ExactAdvertisedSize(advertisedSize).value_or(bytes)) {
        return {Outcome::kFailed, FailureReason::kSizeMismatch};
    }
    return {Outcome::kSaved, FailureReason::kNone};
}

bool SameFile(std::string_view lhs, std::string_view rhs) {
    const auto isSlash = [](char character) { return character == '/' || character == '\\'; };
    std::size_t left = 0;
    std::size_t right = 0;
    while (left < lhs.size() && right < rhs.size()) {
        const bool slash = isSlash(lhs[left]);
        if (slash != isSlash(rhs[right])) {
            return false;
        }
        if (!slash) {
            if (LowerAscii(lhs[left]) != LowerAscii(rhs[right])) {
                return false;
            }
            ++left;
            ++right;
            continue;
        }
        while (left < lhs.size() && isSlash(lhs[left])) {
            ++left;
        }
        while (right < rhs.size() && isSlash(rhs[right])) {
            ++right;
        }
    }
    return left == lhs.size() && right == rhs.size();
}

void Scheduler::Enqueue(std::string gamePath, std::uint32_t advertisedSize) {
    QueuedFile file;
    file.gamePath = std::move(gamePath);
    file.advertisedSize = advertisedSize;
    file.expectedBytes = advertisedSize;
    m_queue.push_back(std::move(file));
    ++m_totalFiles;
}

std::vector<ActiveRequest> Scheduler::Start(int maxActive, double now) {
    std::vector<ActiveRequest> started;
    auto next = m_queue.begin();
    while (next != m_queue.end() && static_cast<int>(m_active.size()) < maxActive) {
        const bool busy = std::any_of(m_active.begin(), m_active.end(), [next](const ActiveRequest& active) {
            return SameFile(active.file.gamePath, next->gamePath);
        });
        if (next->readyAt > now || busy) {
            ++next;
            continue;
        }
        ActiveRequest request;
        request.id = m_nextId++;
        request.file = std::move(*next);
        next = m_queue.erase(next);
        m_active.push_back(request);
        started.push_back(std::move(request));
    }
    return started;
}

std::optional<double> Scheduler::NextReadyTime() const {
    if (m_queue.empty()) {
        return std::nullopt;
    }
    const auto earliest = std::min_element(m_queue.begin(), m_queue.end(), [](const QueuedFile& lhs,
                                                                              const QueuedFile& rhs) {
        return lhs.readyAt < rhs.readyAt;
    });
    return earliest->readyAt;
}

FinishResult Scheduler::Finish(RequestId id, Outcome outcome, int retryBudget, double now,
                               std::optional<double> retryAfterSeconds, std::uint64_t keptBytes) {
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
    file.keptBytes = keptBytes;
    if (outcome == Outcome::kRestart && !file.restarted) {
        file.restarted = true;
        file.readyAt = now;
        m_queue.push_front(std::move(file));
        return FinishResult::kRestarted;
    }
    const bool extended = keptBytes >= file.furthestBytes + kFreeRetryBytes;
    file.furthestBytes = std::max(file.furthestBytes, keptBytes);
    if (outcome != Outcome::kFailed && (extended || file.retriesUsed < retryBudget)) {
        file.readyAt = now + RetryDelaySeconds(file.retriesUsed + 1, retryAfterSeconds);
        if (!extended) {
            ++file.retriesUsed;
        }
        m_queue.push_back(std::move(file));
        return FinishResult::kRequeued;
    }
    ++m_failedFiles;
    m_failedPaths.push_back(std::move(file.gamePath));
    return FinishResult::kFailed;
}

void Scheduler::SetExpectedBytes(RequestId id, std::uint64_t expectedBytes) {
    for (ActiveRequest& request : m_active) {
        if (request.id == id) {
            request.file.expectedBytes = expectedBytes;
        }
    }
}

void Scheduler::SetResumedBytes(RequestId id, std::uint64_t resumedBytes) {
    for (ActiveRequest& request : m_active) {
        if (request.id == id) {
            request.file.furthestBytes = std::max(request.file.furthestBytes, resumedBytes);
        }
    }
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

void TransferStats::RemoveExpected(std::uint64_t advertisedSize) {
    m_expected -= std::min(m_expected, advertisedSize);
}

TransferStats::Progress* TransferStats::FindProgress(RequestId id) {
    const auto found =
        std::find_if(m_active.begin(), m_active.end(), [id](const Progress& progress) { return progress.id == id; });
    return found != m_active.end() ? &*found : nullptr;
}

void TransferStats::StartActive(RequestId id, std::uint64_t expectedBytes, std::uint64_t resumedBytes,
                                std::uint64_t keptBytes) {
    m_held -= std::min(m_held, keptBytes);
    m_active.push_back({id, resumedBytes, expectedBytes});
}

void TransferStats::RaiseExpected(RequestId id, std::uint64_t expectedBytes) {
    Progress* progress = FindProgress(id);
    if (progress != nullptr && expectedBytes > progress->expected) {
        m_expected += expectedBytes - progress->expected;
        progress->expected = expectedBytes;
    }
}

void TransferStats::UpdateActive(RequestId id, std::uint64_t bytes) {
    Progress* progress = FindProgress(id);
    if (progress != nullptr && bytes > progress->bytes) {
        m_received += bytes - progress->bytes;
        progress->bytes = bytes;
    }
}

void TransferStats::ResetActive(RequestId id) {
    Progress* progress = FindProgress(id);
    if (progress != nullptr) {
        progress->bytes = 0;
    }
}

void TransferStats::FinishActive(RequestId id, std::optional<std::uint64_t> savedBytes, std::uint64_t keptBytes) {
    const auto found =
        std::find_if(m_active.begin(), m_active.end(), [id](const Progress& progress) { return progress.id == id; });
    if (found == m_active.end()) {
        return;
    }
    const Progress progress = *found;
    m_active.erase(found);
    if (!savedBytes.has_value()) {
        m_held += keptBytes;
        return;
    }
    m_completed += *savedBytes;
    if (*savedBytes > progress.bytes) {
        m_received += *savedBytes - progress.bytes;
    }
    if (*savedBytes > progress.expected) {
        m_growth += *savedBytes - progress.expected;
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
    std::uint64_t done = m_completed + m_held;
    for (const Progress& progress : m_active) {
        done += progress.bytes;
    }
    return done;
}

std::uint64_t TransferStats::Total() const {
    std::uint64_t total = m_expected + m_growth;
    // What a file of unknown or understated size has received so far raises both figures alike.
    for (const Progress& progress : m_active) {
        total += progress.bytes > progress.expected ? progress.bytes - progress.expected : 0;
    }
    return std::max(total, Done());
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
