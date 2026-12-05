#include "server_dns_srv.h"

#include <chrono>
#include <random>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <windns.h>
#else
#include <netinet/in.h>
#include <resolv.h>
#endif

namespace cse::server_dns {
namespace {
constexpr size_t DnsHeaderBytes = 12;
constexpr size_t QuestionTrailerBytes = 4;
constexpr size_t RecordFixedBytes = 10;
constexpr size_t SrvFixedBytes = 6;
constexpr uint16_t DnsTypeSrv = 33;
constexpr uint16_t DnsClassInternet = 1;
constexpr uint16_t ResponseFlag = 0x8000;
constexpr uint16_t ResponseCodeMask = 0x000f;
constexpr unsigned char LabelTypeMask = 0xc0;
constexpr unsigned char CompressionPointer = 0xc0;
constexpr uint16_t CompressionOffsetMask = 0x3fff;
// More pointer jumps than labels in a maximal name can only be a loop.
constexpr size_t MaximumNameJumps = 128;
constexpr unsigned int OctetBits = 8;

uint16_t ReadUint16(const unsigned char* bytes) {
    return static_cast<uint16_t>((bytes[0] << OctetBits) | bytes[1]);
}

bool IsLabelCharacter(unsigned char character) {
    const bool digit = character >= '0' && character <= '9';
    const bool letter = (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z');
    return digit || letter || character == '-';
}

// A plain host name of RFC 1123 labels: the result is typed into console commands,
// so separators such as ';', quotes and control characters must never pass.
bool IsHostName(std::string_view name) {
    constexpr size_t MaximumLabelLength = 63;
    if (name.empty() || name.size() > MaximumHostNameLength) {
        return false;
    }
    size_t start = 0;
    while (start <= name.size()) {
        const size_t dot = name.find('.', start);
        const size_t end = dot == std::string_view::npos ? name.size() : dot;
        const std::string_view label = name.substr(start, end - start);
        if (label.empty() || label.size() > MaximumLabelLength || label.front() == '-' || label.back() == '-') {
            return false;
        }
        for (const unsigned char character : label) {
            if (!IsLabelCharacter(character)) {
                return false;
            }
        }
        start = end + 1;
    }
    return true;
}

// Reads a possibly compressed name at offset. next receives the offset after the
// name in its original position. Returns false on malformed or looping names.
bool ReadName(const unsigned char* message, size_t size, size_t offset, std::string& name, size_t& next) {
    name.clear();
    bool jumped = false;
    size_t jumps = 0;
    size_t position = offset;
    while (true) {
        if (position >= size) {
            return false;
        }
        const unsigned char length = message[position];
        if ((length & LabelTypeMask) == CompressionPointer) {
            if (position + 1 >= size || ++jumps > MaximumNameJumps) {
                return false;
            }
            if (!jumped) {
                next = position + 2;
                jumped = true;
            }
            position = ReadUint16(message + position) & CompressionOffsetMask;
            continue;
        }
        if (length & LabelTypeMask) {
            return false;
        }
        if (length == 0) {
            if (!jumped) {
                next = position + 1;
            }
            return true;
        }
        if (position + 1 + length > size) {
            return false;
        }
        if (!name.empty()) {
            name.push_back('.');
        }
        name.append(reinterpret_cast<const char*>(message + position + 1), length);
        if (name.size() > MaximumHostNameLength) {
            return false;
        }
        position += 1 + static_cast<size_t>(length);
    }
}

bool SkipName(const unsigned char* message, size_t size, size_t& offset) {
    std::string ignored;
    size_t next = 0;
    if (!ReadName(message, size, offset, ignored, next)) {
        return false;
    }
    offset = next;
    return true;
}

uint32_t RandomValue() {
    // Lookups run on the engine thread and on server browser resolver threads.
    thread_local std::mt19937 generator(static_cast<uint32_t>(
        std::chrono::steady_clock::now().time_since_epoch().count()));
    return static_cast<uint32_t>(generator());
}

std::optional<SrvRecord> SelectAccepted(const std::vector<SrvRecord>& records) {
    if (records.empty()) {
        return std::nullopt;
    }
    return SelectSrvRecord(records, RandomValue());
}
}

bool IsSrvCandidate(std::string_view address) {
    if (!IsHostName(address) || address.find('.') == std::string_view::npos) {
        return false;
    }
    bool numeric = true;
    for (const unsigned char character : address) {
        numeric = numeric && ((character >= '0' && character <= '9') || character == '.');
    }
    return !numeric;
}

bool ParseSrvResponse(const unsigned char* message, size_t size, std::vector<SrvRecord>& records) {
    records.clear();
    if (!message || size < DnsHeaderBytes) {
        return false;
    }
    const uint16_t flags = ReadUint16(message + 2);
    if (!(flags & ResponseFlag) || (flags & ResponseCodeMask)) {
        return false;
    }
    const uint16_t questions = ReadUint16(message + 4);
    const uint16_t answers = ReadUint16(message + 6);
    size_t offset = DnsHeaderBytes;
    for (uint16_t index = 0; index < questions; ++index) {
        if (!SkipName(message, size, offset) || offset + QuestionTrailerBytes > size) {
            return false;
        }
        offset += QuestionTrailerBytes;
    }
    for (uint16_t index = 0; index < answers; ++index) {
        if (!SkipName(message, size, offset) || offset + RecordFixedBytes > size) {
            return false;
        }
        const uint16_t type = ReadUint16(message + offset);
        const uint16_t recordClass = ReadUint16(message + offset + 2);
        const uint16_t dataLength = ReadUint16(message + offset + 8);
        offset += RecordFixedBytes;
        if (offset + dataLength > size) {
            return false;
        }
        const size_t end = offset + dataLength;
        if (type == DnsTypeSrv && recordClass == DnsClassInternet) {
            if (dataLength < SrvFixedBytes + 1) {
                return false;
            }
            SrvRecord record;
            record.priority = ReadUint16(message + offset);
            record.weight = ReadUint16(message + offset + 2);
            record.port = ReadUint16(message + offset + 4);
            size_t next = 0;
            // Compression pointers refer to earlier names, so the record's end bounds the target.
            if (!ReadName(message, end, offset + SrvFixedBytes, record.target, next)) {
                return false;
            }
            if (record.port && IsHostName(record.target)) {
                records.push_back(std::move(record));
            }
        }
        offset = end;
    }
    return true;
}

std::optional<SrvRecord> SelectSrvRecord(const std::vector<SrvRecord>& records, uint32_t randomValue) {
    if (records.empty()) {
        return std::nullopt;
    }
    uint16_t priority = records.front().priority;
    for (const auto& record : records) {
        if (record.priority < priority) {
            priority = record.priority;
        }
    }
    std::vector<const SrvRecord*> candidates;
    uint64_t totalWeight = 0;
    // RFC 2782 places zero-weight records first so that they keep a small chance.
    for (const bool zeroWeight : {true, false}) {
        for (const auto& record : records) {
            if (record.priority == priority && (record.weight == 0) == zeroWeight) {
                candidates.push_back(&record);
                totalWeight += record.weight;
            }
        }
    }
    if (totalWeight == 0) {
        return *candidates[randomValue % candidates.size()];
    }
    const uint64_t pick = randomValue % (totalWeight + 1);
    uint64_t running = 0;
    for (const SrvRecord* record : candidates) {
        running += record->weight;
        if (running >= pick) {
            return *record;
        }
    }
    return *candidates.back();
}

std::string FormatSrvEndpoint(const SrvRecord& record) {
    return record.target + ':' + std::to_string(record.port);
}

#if defined(_WIN32)
std::optional<SrvRecord> LookupServerSrv(std::string_view host) {
    if (!IsSrvCandidate(host)) {
        return std::nullopt;
    }
    const std::string query = std::string(ServerSrvPrefix) + std::string(host);
    PDNS_RECORDA results = nullptr;
    const DNS_STATUS status = DnsQuery_A(query.c_str(), DNS_TYPE_SRV, DNS_QUERY_STANDARD, nullptr,
        reinterpret_cast<PDNS_RECORD*>(&results), nullptr);
    if (status != ERROR_SUCCESS) {
        return std::nullopt;
    }
    std::vector<SrvRecord> records;
    for (PDNS_RECORDA item = results; item; item = item->pNext) {
        if (item->wType != DNS_TYPE_SRV || item->Flags.S.Section != DnsSectionAnswer ||
            !item->Data.SRV.pNameTarget) {
            continue;
        }
        SrvRecord record;
        record.priority = item->Data.SRV.wPriority;
        record.weight = item->Data.SRV.wWeight;
        record.port = item->Data.SRV.wPort;
        record.target = item->Data.SRV.pNameTarget;
        if (!record.target.empty() && record.target.back() == '.') {
            record.target.pop_back();
        }
        if (record.port && IsHostName(record.target)) {
            records.push_back(std::move(record));
        }
    }
    DnsRecordListFree(reinterpret_cast<PDNS_RECORD>(results), DnsFreeRecordList);
    return SelectAccepted(records);
}
#else
std::optional<SrvRecord> LookupServerSrv(std::string_view host) {
    if (!IsSrvCandidate(host)) {
        return std::nullopt;
    }
    const std::string query = std::string(ServerSrvPrefix) + std::string(host);
    // Large enough for a TCP-retried answer with many records; longer answers are truncated.
    constexpr size_t ResponseBytes = 8192;
    std::vector<unsigned char> response(ResponseBytes);
    // A private resolver state keeps lookups on worker threads independent.
    struct __res_state state {};
    if (res_ninit(&state) != 0) {
        return std::nullopt;
    }
    const int length = res_nquery(&state, query.c_str(), DnsClassInternet, DnsTypeSrv, response.data(),
        static_cast<int>(response.size()));
#if defined(__APPLE__)
    res_ndestroy(&state);
#else
    res_nclose(&state);
#endif
    if (length <= 0) {
        return std::nullopt;
    }
    const size_t received = static_cast<size_t>(length) < response.size() ? static_cast<size_t>(length) :
        response.size();
    std::vector<SrvRecord> records;
    if (!ParseSrvResponse(response.data(), received, records)) {
        return std::nullopt;
    }
    return SelectAccepted(records);
}
#endif
}
