#include "server_dns_srv.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

using cse::server_dns::IsSrvCandidate;
using cse::server_dns::ParseSrvResponse;
using cse::server_dns::SelectSrvRecord;
using cse::server_dns::SrvRecord;

namespace {
constexpr uint16_t TypeA = 1;
constexpr uint16_t TypeSrv = 33;
constexpr uint16_t ClassInternet = 1;
constexpr uint16_t ResponseOk = 0x8180;
constexpr uint16_t ResponseNameError = 0x8183;
constexpr uint16_t QueryFlags = 0x0100;
constexpr uint32_t RecordTtl = 300;
constexpr size_t QuestionOffset = 12;

void Require(bool condition, const char* message) {
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        std::exit(EXIT_FAILURE);
    }
}

class Message {
public:
    std::vector<unsigned char> bytes;

    void U16(uint16_t value) {
        bytes.push_back(static_cast<unsigned char>(value >> 8));
        bytes.push_back(static_cast<unsigned char>(value & 0xff));
    }
    void U32(uint32_t value) {
        U16(static_cast<uint16_t>(value >> 16));
        U16(static_cast<uint16_t>(value & 0xffff));
    }
    void Name(const std::string& name) {
        size_t start = 0;
        while (start < name.size()) {
            const size_t dot = name.find('.', start);
            const size_t end = dot == std::string::npos ? name.size() : dot;
            bytes.push_back(static_cast<unsigned char>(end - start));
            bytes.insert(bytes.end(), name.begin() + static_cast<std::ptrdiff_t>(start),
                name.begin() + static_cast<std::ptrdiff_t>(end));
            start = end + 1;
        }
        bytes.push_back(0);
    }
    void Pointer(uint16_t offset) {
        U16(static_cast<uint16_t>(0xc000 | offset));
    }
    void Header(uint16_t flags, uint16_t questions, uint16_t answers) {
        U16(0x1234);
        U16(flags);
        U16(questions);
        U16(answers);
        U16(0);
        U16(0);
    }
    void Question(const std::string& name) {
        Name(name);
        U16(TypeSrv);
        U16(ClassInternet);
    }
    // Owner is a pointer to the question name.
    void Srv(uint16_t priority, uint16_t weight, uint16_t port, const std::string& target) {
        Pointer(QuestionOffset);
        U16(TypeSrv);
        U16(ClassInternet);
        U32(RecordTtl);
        Message data;
        data.U16(priority);
        data.U16(weight);
        data.U16(port);
        data.Name(target);
        U16(static_cast<uint16_t>(data.bytes.size()));
        bytes.insert(bytes.end(), data.bytes.begin(), data.bytes.end());
    }
};

bool Parse(const Message& message, std::vector<SrvRecord>& records) {
    // Copy into an exact-size heap buffer so sanitizers catch any read past the end.
    auto* exact = new unsigned char[message.bytes.size()];
    std::memcpy(exact, message.bytes.data(), message.bytes.size());
    const bool parsed = ParseSrvResponse(exact, message.bytes.size(), records);
    delete[] exact;
    return parsed;
}

void Candidates() {
    for (const char* good : {"play.example.com", "cs-1.example.org", "a.b"}) {
        Require(IsSrvCandidate(good), "host name was not an SRV candidate");
    }
    for (const char* bad : {"", "localhost", "local", "1", "127.0.0.1", "10.0.0", "play.example.com:27015",
            "play.example.com.", ".example.com", "-x.example.com", "a..b", "host;quit.com", "host .com",
            "host\n.com", "\"host.com\"", "host_name.com", "a.-b.com", "a-.example.com",
            "example.com-"}) {
        Require(!IsSrvCandidate(bad), "invalid or explicit address was an SRV candidate");
    }
    std::string longName;
    for (const char label : {'a', 'b', 'c', 'd', 'e'}) {
        longName += std::string(60, label) + '.';
    }
    longName += "com";
    Require(!IsSrvCandidate(longName), "overlong name was an SRV candidate");
    Require(!IsSrvCandidate(std::string(64, 'a') + ".com"), "overlong label was an SRV candidate");
    Require(IsSrvCandidate(std::string(63, 'a') + ".com"), "63-byte label was not an SRV candidate");
}

void ParseRecords() {
    Message message;
    message.Header(ResponseOk, 1, 2);
    message.Question("_hlds._udp.play.example.com");
    message.Srv(10, 5, 27016, "cs1.example.com");
    message.Srv(20, 0, 27017, "cs2.example.com");
    std::vector<SrvRecord> records;
    Require(Parse(message, records) && records.size() == 2, "SRV answers were not parsed");
    Require(records[0].priority == 10 && records[0].weight == 5 && records[0].port == 27016 &&
        records[0].target == "cs1.example.com", "first SRV record fields changed");
    Require(records[1].priority == 20 && records[1].port == 27017 && records[1].target == "cs2.example.com",
        "second SRV record fields changed");

    Message empty;
    empty.Header(ResponseOk, 1, 0);
    empty.Question("_hlds._udp.play.example.com");
    Require(Parse(empty, records) && records.empty(), "empty answer was not an empty success");
}

void Compression() {
    Message message;
    message.Header(ResponseOk, 1, 2);
    message.Question("_hlds._udp.example.com");
    // An A record is skipped; the SRV target "cs.example.com" points at "example.com" in the question.
    message.Pointer(QuestionOffset);
    message.U16(TypeA);
    message.U16(ClassInternet);
    message.U32(RecordTtl);
    message.U16(4);
    message.U32(0x7f000001);
    message.Pointer(QuestionOffset);
    message.U16(TypeSrv);
    message.U16(ClassInternet);
    message.U32(RecordTtl);
    // "_hlds" (6 bytes) and "_udp" (5 bytes) precede "example.com" in the question name.
    constexpr uint16_t ExampleOffset = QuestionOffset + 6 + 5;
    const std::vector<unsigned char> target{2, 'c', 's'};
    message.U16(static_cast<uint16_t>(6 + target.size() + 2));
    message.U16(0);
    message.U16(0);
    message.U16(27015);
    message.bytes.insert(message.bytes.end(), target.begin(), target.end());
    message.Pointer(ExampleOffset);
    std::vector<SrvRecord> records;
    Require(Parse(message, records) && records.size() == 1, "compressed SRV answer was not parsed");
    Require(records[0].target == "cs.example.com" && records[0].port == 27015, "compressed target changed");
}

void Rejected() {
    Message message;
    message.Header(ResponseOk, 1, 4);
    message.Question("_hlds._udp.play.example.com");
    message.Srv(0, 0, 27015, "");
    message.Srv(0, 0, 0, "zero.example.com");
    message.Srv(0, 0, 27015, "evil;quit");
    message.Srv(0, 0, 27015, "evil\"x");
    std::vector<SrvRecord> records;
    Require(Parse(message, records) && records.empty(), "unusable SRV target was accepted");
}

void Malformed() {
    std::vector<SrvRecord> records;
    Message valid;
    valid.Header(ResponseOk, 1, 1);
    valid.Question("_hlds._udp.play.example.com");
    valid.Srv(0, 0, 27015, "cs.example.com");
    for (size_t size = 0; size < valid.bytes.size(); ++size) {
        Message truncated;
        truncated.bytes.assign(valid.bytes.begin(), valid.bytes.begin() + static_cast<std::ptrdiff_t>(size));
        Require(!Parse(truncated, records), "truncated response was accepted");
    }

    Message error;
    error.Header(ResponseNameError, 1, 0);
    error.Question("_hlds._udp.missing.example.com");
    Require(!Parse(error, records), "NXDOMAIN response was accepted");

    Message query;
    query.Header(QueryFlags, 1, 0);
    query.Question("_hlds._udp.play.example.com");
    Require(!Parse(query, records), "query message was accepted as a response");

    Message loop;
    loop.Header(ResponseOk, 1, 0);
    loop.Pointer(QuestionOffset);
    loop.U16(TypeSrv);
    loop.U16(ClassInternet);
    Require(!Parse(loop, records), "compression pointer loop was accepted");

    Message overrun;
    overrun.Header(ResponseOk, 1, 0);
    overrun.bytes.push_back(63);
    overrun.bytes.push_back('a');
    Require(!Parse(overrun, records), "label overrun was accepted");

    Message reserved;
    reserved.Header(ResponseOk, 1, 0);
    reserved.bytes.push_back(0x40);
    reserved.bytes.push_back(0);
    Require(!Parse(reserved, records), "reserved label type was accepted");

    Message longData;
    longData.Header(ResponseOk, 1, 1);
    longData.Question("_hlds._udp.play.example.com");
    longData.Pointer(QuestionOffset);
    longData.U16(TypeSrv);
    longData.U16(ClassInternet);
    longData.U32(RecordTtl);
    longData.U16(64);
    longData.U16(0);
    Require(!Parse(longData, records), "record data beyond the message was accepted");

    Message forward;
    forward.Header(ResponseOk, 1, 1);
    forward.Question("_hlds._udp.play.example.com");
    forward.Pointer(QuestionOffset);
    forward.U16(TypeSrv);
    forward.U16(ClassInternet);
    forward.U32(RecordTtl);
    forward.U16(8);
    forward.U16(0);
    forward.U16(0);
    forward.U16(27015);
    // Points past its own record into trailing bytes that only look like a name.
    forward.Pointer(static_cast<uint16_t>(forward.bytes.size() + 2));
    forward.Name("cs.example.com");
    Require(!Parse(forward, records), "target pointer beyond its record was accepted");

    Require(!ParseSrvResponse(nullptr, 0, records), "null message was accepted");
}

void Selection() {
    Require(!SelectSrvRecord({}, 0), "empty record set selected a record");
    const std::vector<SrvRecord> records{
        {20, 100, 27020, "backup.example.com"},
        {10, 0, 27010, "zero.example.com"},
        {10, 60, 27011, "large.example.com"},
        {10, 40, 27012, "small.example.com"},
    };
    std::map<std::string, int> picks;
    constexpr uint32_t Draws = 101;
    for (uint32_t value = 0; value < Draws; ++value) {
        const auto record = SelectSrvRecord(records, value);
        Require(record.has_value(), "nonempty record set selected nothing");
        ++picks[record->target];
    }
    Require(picks.count("backup.example.com") == 0, "higher priority value was selected");
    // Values 0..100 modulo a total weight of 100 + 1 cover each running-sum slot once.
    Require(picks["zero.example.com"] == 1, "zero-weight record lost its RFC 2782 slot");
    Require(picks["large.example.com"] == 60, "weight 60 was not chosen 60 times in 101");
    Require(picks["small.example.com"] == 40, "weight 40 was not chosen 40 times in 101");
}

void Weights() {
    const std::vector<SrvRecord> zero{
        {0, 0, 27015, "a.example.com"},
        {0, 0, 27016, "b.example.com"},
    };
    Require(SelectSrvRecord(zero, 0)->target == "a.example.com" &&
        SelectSrvRecord(zero, 1)->target == "b.example.com", "all-zero weights were not chosen uniformly");
    const std::vector<SrvRecord> single{{5, 1, 27015, "only.example.com"}};
    Require(SelectSrvRecord(single, UINT32_MAX)->target == "only.example.com", "single record was not chosen");
    const std::vector<SrvRecord> heavy{
        {0, UINT16_MAX, 27015, "a.example.com"},
        {0, UINT16_MAX, 27016, "b.example.com"},
    };
    Require(SelectSrvRecord(heavy, UINT32_MAX).has_value(), "maximum weights overflowed selection");
}
}

int main(int argc, char** argv) {
    const std::string name = argc > 1 ? argv[1] : "";
    const std::map<std::string, void (*)()> cases{
        {"candidates", Candidates},
        {"parse", ParseRecords},
        {"compression", Compression},
        {"rejected", Rejected},
        {"malformed", Malformed},
        {"selection", Selection},
        {"weights", Weights},
    };
    if (name.empty()) {
        for (const auto& [caseName, run] : cases) {
            run();
            std::printf("%s ok\n", caseName.c_str());
        }
        return EXIT_SUCCESS;
    }
    const auto found = cases.find(name);
    Require(found != cases.end(), "unknown test case");
    found->second();
    std::printf("%s ok\n", name.c_str());
    return EXIT_SUCCESS;
}
