#include "http_download_partial.h"

#include "http_download_policy.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <utility>
#include <vector>

namespace http_download {

namespace {

constexpr std::string_view kInfoHeader = "http-download-partial 1";
constexpr std::string_view kUrlField = "url ";
constexpr std::string_view kValidatorField = "validator ";
constexpr std::string_view kTotalField = "total ";
constexpr std::string_view kBytesField = "bytes ";
constexpr std::string_view kChecksumField = "checksum ";
// Covers every line before it, so a truncated or damaged info file is noticed.
constexpr std::string_view kInfoChecksumField = "info-checksum ";

constexpr std::string_view kRangeUnit = "bytes ";
constexpr std::size_t kReadChunkBytes = 64 * 1024;

// RFC 9110 lets a client treat Last-Modified as strong only when the response's Date is later. A file replaced twice
// within the margin could otherwise keep its date.
constexpr std::int64_t kStrongDateMarginSeconds = 60;

constexpr std::uint32_t kCrcPolynomial = 0xEDB88320u;
constexpr std::uint32_t kCrcFinalXor = 0xFFFFFFFFu;
constexpr std::size_t kByteValues = 256;
constexpr int kBitsPerByte = 8;
constexpr unsigned kByteMask = 0xFF;
constexpr std::uint64_t kDecimalBase = 10;

constexpr std::array<std::uint32_t, kByteValues> MakeCrcTable() {
    std::array<std::uint32_t, kByteValues> table{};
    for (std::size_t index = 0; index < kByteValues; ++index) {
        std::uint32_t value = static_cast<std::uint32_t>(index);
        for (int bit = 0; bit < kBitsPerByte; ++bit) {
            value = (value & 1u) != 0 ? (value >> 1) ^ kCrcPolynomial : value >> 1;
        }
        table[index] = value;
    }
    return table;
}

constexpr std::array<std::uint32_t, kByteValues> kCrcTable = MakeCrcTable();

std::optional<std::uint64_t> ParseNumber(std::string_view text) {
    if (text.empty()) {
        return std::nullopt;
    }
    constexpr std::uint64_t kMaximum = (std::numeric_limits<std::uint64_t>::max)();
    std::uint64_t value = 0;
    for (char character : text) {
        if (character < '0' || character > '9') {
            return std::nullopt;
        }
        const std::uint64_t digit = static_cast<std::uint64_t>(character - '0');
        if (value > (kMaximum - digit) / kDecimalBase) {
            return std::nullopt;
        }
        value = value * kDecimalBase + digit;
    }
    return value;
}

std::string_view TrimSpaces(std::string_view text) {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
        text.remove_prefix(1);
    }
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) {
        text.remove_suffix(1);
    }
    return text;
}

bool HasControlCharacter(std::string_view text) {
    constexpr unsigned char kFirstPrintable = ' ';
    constexpr unsigned char kDelete = 0x7F;
    return std::any_of(text.begin(), text.end(), [](char character) {
        const unsigned char value = static_cast<unsigned char>(character);
        return value < kFirstPrintable || value == kDelete;
    });
}

// Weak tags start with W/ and may cover different bytes.
bool IsStrongEtag(std::string_view text) {
    constexpr std::size_t kQuoteCount = 2;
    if (text.size() < kQuoteCount || text.front() != '"' || text.back() != '"') {
        return false;
    }
    const std::string_view tag = text.substr(1, text.size() - kQuoteCount);
    return tag.find('"') == std::string_view::npos && tag.find(' ') == std::string_view::npos &&
           !HasControlCharacter(tag);
}

std::uint32_t TextChecksum(std::string_view text) {
    Checksum checksum;
    checksum.Add(reinterpret_cast<const std::uint8_t*>(text.data()), text.size());
    return checksum.Value();
}

// Takes "<field><value>\n" from the front of text.
std::optional<std::string_view> TakeLine(std::string_view& text, std::string_view field) {
    const std::size_t end = text.find('\n');
    if (end == std::string_view::npos || text.substr(0, field.size()) != field || end < field.size()) {
        return std::nullopt;
    }
    const std::string_view value = text.substr(field.size(), end - field.size());
    text.remove_prefix(end + 1);
    return value;
}

void AppendLine(std::string& text, std::string_view field, std::string_view value) {
    text.append(field);
    text.append(value);
    text.push_back('\n');
}

} // namespace

void Checksum::Add(const std::uint8_t* data, std::size_t size) {
    std::uint32_t state = m_state;
    for (std::size_t index = 0; index < size; ++index) {
        state = kCrcTable[(state ^ data[index]) & kByteMask] ^ (state >> kBitsPerByte);
    }
    m_state = state;
}

std::uint32_t Checksum::Value() const {
    return m_state ^ kCrcFinalXor;
}

std::optional<ContentRange> ParseContentRange(std::string_view text) {
    text = TrimSpaces(text);
    if (text.substr(0, kRangeUnit.size()) != kRangeUnit) {
        return std::nullopt;
    }
    text.remove_prefix(kRangeUnit.size());
    const std::size_t dash = text.find('-');
    const std::size_t slash = text.find('/');
    if (dash == std::string_view::npos || slash == std::string_view::npos || dash > slash) {
        return std::nullopt;
    }
    const std::optional<std::uint64_t> first = ParseNumber(text.substr(0, dash));
    const std::optional<std::uint64_t> last = ParseNumber(text.substr(dash + 1, slash - dash - 1));
    const std::optional<std::uint64_t> total = ParseNumber(text.substr(slash + 1));
    if (!first.has_value() || !last.has_value() || !total.has_value() || *first > *last || *last >= *total) {
        return std::nullopt;
    }
    return ContentRange{*first, *last, *total};
}

std::optional<std::uint64_t> ParseContentLength(std::string_view text) {
    return ParseNumber(TrimSpaces(text));
}

std::string StrongValidator(const VersionHeaders& headers) {
    if (IsStrongEtag(headers.etag)) {
        return headers.etag;
    }
    const std::optional<std::int64_t> modified = ParseHttpDate(headers.lastModified);
    const std::optional<std::int64_t> sent = ParseHttpDate(headers.date);
    if (modified.has_value() && sent.has_value() && *sent - *modified >= kStrongDateMarginSeconds) {
        return headers.lastModified;
    }
    return {};
}

bool IsUsable(const PartialInfo& info) {
    const bool validatorKnown = IsStrongEtag(info.validator) || ParseHttpDate(info.validator).has_value();
    return validatorKnown && !info.url.empty() && !HasControlCharacter(info.url) && info.bytes > 0 &&
           info.bytes <= info.total && info.total <= kMaxFileBytes;
}

std::string FormatPartialInfo(const PartialInfo& info) {
    std::string text;
    AppendLine(text, kInfoHeader, "");
    AppendLine(text, kUrlField, info.url);
    AppendLine(text, kValidatorField, info.validator);
    AppendLine(text, kTotalField, std::to_string(info.total));
    AppendLine(text, kBytesField, std::to_string(info.bytes));
    AppendLine(text, kChecksumField, std::to_string(info.checksum));
    AppendLine(text, kInfoChecksumField, std::to_string(TextChecksum(text)));
    return text;
}

std::optional<PartialInfo> ParsePartialInfo(std::string_view text) {
    const std::string_view whole = text;
    const std::optional<std::string_view> header = TakeLine(text, kInfoHeader);
    const std::optional<std::string_view> url = TakeLine(text, kUrlField);
    const std::optional<std::string_view> validator = TakeLine(text, kValidatorField);
    const std::optional<std::string_view> totalText = TakeLine(text, kTotalField);
    const std::optional<std::string_view> bytesText = TakeLine(text, kBytesField);
    const std::optional<std::string_view> checksumText = TakeLine(text, kChecksumField);
    const std::string_view covered = whole.substr(0, whole.size() - text.size());
    const std::optional<std::string_view> infoChecksumText = TakeLine(text, kInfoChecksumField);
    if (!header.has_value() || !header->empty() || !url.has_value() || !validator.has_value() ||
        !totalText.has_value() || !bytesText.has_value() || !checksumText.has_value() ||
        !infoChecksumText.has_value() || !text.empty()) {
        return std::nullopt;
    }

    const std::optional<std::uint64_t> total = ParseNumber(*totalText);
    const std::optional<std::uint64_t> bytes = ParseNumber(*bytesText);
    const std::optional<std::uint64_t> checksum = ParseNumber(*checksumText);
    const std::optional<std::uint64_t> infoChecksum = ParseNumber(*infoChecksumText);
    constexpr std::uint64_t kMaxChecksum = (std::numeric_limits<std::uint32_t>::max)();
    if (!total.has_value() || !bytes.has_value() || !checksum.has_value() || *checksum > kMaxChecksum ||
        !infoChecksum.has_value() || *infoChecksum != TextChecksum(covered)) {
        return std::nullopt;
    }

    PartialInfo info;
    info.url = std::string(*url);
    info.validator = std::string(*validator);
    info.total = *total;
    info.bytes = *bytes;
    info.checksum = static_cast<std::uint32_t>(*checksum);
    if (!IsUsable(info)) {
        return std::nullopt;
    }
    return info;
}

bool ContinuesPartial(const PartialInfo& info, std::uint64_t offset, const ContentRange& range,
                      const VersionHeaders& headers) {
    if (range.first != offset || range.total != info.total) {
        return false;
    }
    if (IsStrongEtag(info.validator)) {
        // A 206 response repeats the ETag. A server that ignores If-Range shows the changed one here.
        return headers.etag == info.validator;
    }
    // A 206 response to If-Range may leave out Last-Modified.
    return headers.lastModified.empty() || headers.lastModified == info.validator;
}

std::string PartialDataPath(const std::string& gamePath) {
    return gamePath + std::string(kPartialDataSuffix);
}

std::string PartialInfoPath(const std::string& gamePath) {
    return gamePath + std::string(kPartialInfoSuffix);
}

void RemovePartial(DownloadStorage& storage, const std::string& gamePath) {
    storage.RemoveDownload(PartialInfoPath(gamePath));
    storage.RemoveDownload(PartialDataPath(gamePath));
}

PartialDownload::PartialDownload(DownloadStorage& storage, std::string gamePath)
    : m_storage(storage), m_gamePath(std::move(gamePath)) {
}

std::optional<std::uint64_t> PartialDownload::Load(const std::string& url,
                                                   std::optional<std::uint64_t> requiredTotal) {
    m_offset = 0;
    std::string text;
    {
        const std::unique_ptr<DownloadReader> reader = m_storage.OpenForReading(PartialInfoPath(m_gamePath));
        if (reader == nullptr) {
            // Data without info is replaced when this download starts to write.
            m_hasInfo = false;
            return std::nullopt;
        }
        if (reader->Size() <= kMaxInfoBytes) {
            text.resize(static_cast<std::size_t>(reader->Size()));
            text.resize(reader->Read(reinterpret_cast<std::uint8_t*>(text.data()), text.size()));
        }
    }

    const std::optional<PartialInfo> info = ParsePartialInfo(text);
    if (!info.has_value() || info->url != url || (requiredTotal.has_value() && info->total != *requiredTotal)) {
        Discard();
        return std::nullopt;
    }

    // A complete file requests its last byte again, so that the server still confirms the version with a 206.
    const std::uint64_t offset = std::min(info->bytes, info->total - 1);
    Checksum checksum;
    Checksum offsetChecksum;
    std::uint64_t position = 0;
    {
        const std::unique_ptr<DownloadReader> reader = m_storage.OpenForReading(PartialDataPath(m_gamePath));
        // Data may continue past the last recorded byte after a crash, but never past the end of the file.
        if (reader != nullptr && reader->Size() >= info->bytes && reader->Size() <= info->total) {
            std::vector<std::uint8_t> chunk(kReadChunkBytes);
            while (position < info->bytes) {
                const std::uint64_t boundary = position < offset ? offset : info->bytes;
                const std::size_t wanted =
                    static_cast<std::size_t>(std::min<std::uint64_t>(boundary - position, chunk.size()));
                if (reader->Read(chunk.data(), wanted) != wanted) {
                    break;
                }
                checksum.Add(chunk.data(), wanted);
                position += wanted;
                if (position == offset) {
                    offsetChecksum = checksum;
                }
            }
        }
    }
    if (offset == 0 || position != info->bytes || checksum.Value() != info->checksum) {
        Discard();
        return std::nullopt;
    }

    m_info = *info;
    m_offset = offset;
    m_offsetChecksum = offsetChecksum;
    return offset;
}

bool PartialDownload::Continue() {
    if (m_offset == 0) {
        return false;
    }
    m_writer = m_storage.OpenForWritingAt(PartialDataPath(m_gamePath), m_offset);
    if (m_writer == nullptr) {
        return false;
    }
    m_checksum = m_offsetChecksum;
    m_written = m_offset;
    m_checkpoint = m_offset;
    return true;
}

bool PartialDownload::Begin(const std::string& url, const std::string& validator,
                            std::optional<std::uint64_t> total) {
    m_writer.reset();
    // The info file goes first: it must never describe data of another version.
    RemoveInfo();
    m_written = 0;
    m_checkpoint = 0;
    m_offset = 0;
    m_checksum = Checksum();
    m_info = PartialInfo();
    m_info.url = url;
    m_info.validator = validator;
    m_info.total = total.value_or(0);
    m_writer = m_storage.CreateForWriting(PartialDataPath(m_gamePath));
    return m_writer != nullptr;
}

bool PartialDownload::Append(const std::uint8_t* data, std::size_t size) {
    if (m_writer == nullptr || !m_writer->Write(data, size)) {
        return false;
    }
    m_checksum.Add(data, size);
    m_written += size;
    if (m_written - m_checkpoint < kCheckpointBytes) {
        return true;
    }
    m_checkpoint = m_written;
    if (!m_writer->Flush()) {
        return false;
    }
    m_info.bytes = m_written;
    m_info.checksum = m_checksum.Value();
    return !IsUsable(m_info) || WriteInfo();
}

std::uint64_t PartialDownload::Suspend() {
    if (m_writer == nullptr) {
        return m_offset;
    }
    m_info.bytes = m_written;
    m_info.checksum = m_checksum.Value();
    const bool kept = IsUsable(m_info) && m_writer->Flush() && WriteInfo();
    m_writer.reset();
    if (!kept) {
        Discard();
        return 0;
    }
    m_offset = std::min(m_info.bytes, m_info.total - 1);
    return m_offset;
}

void PartialDownload::Discard() {
    // Windows cannot remove an open file.
    m_writer.reset();
    RemovePartial(m_storage, m_gamePath);
    m_hasInfo = false;
    m_written = 0;
    m_checkpoint = 0;
    m_offset = 0;
    m_checksum = Checksum();
}

bool PartialDownload::Complete() {
    const bool flushed = m_writer != nullptr && m_writer->Flush();
    m_writer.reset();
    if (!flushed || !m_storage.PlaceDownload(PartialDataPath(m_gamePath), m_gamePath, m_written)) {
        Discard();
        return false;
    }
    RemoveInfo();
    m_offset = 0;
    return true;
}

void PartialDownload::RemoveInfo() {
    if (m_hasInfo) {
        m_storage.RemoveDownload(PartialInfoPath(m_gamePath));
        m_hasInfo = false;
    }
}

bool PartialDownload::WriteInfo() {
    const std::string text = FormatPartialInfo(m_info);
    if (text.size() > kMaxInfoBytes) {
        return false;
    }
    m_hasInfo = true;
    const std::unique_ptr<DownloadWriter> writer = m_storage.CreateForWriting(PartialInfoPath(m_gamePath));
    return writer != nullptr && writer->Write(reinterpret_cast<const std::uint8_t*>(text.data()), text.size()) &&
           writer->Flush();
}

} // namespace http_download
