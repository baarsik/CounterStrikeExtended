#include "engine/http_download_partial.h"

#include "test_check.h"

#include <string>

using namespace http_download;

namespace {

constexpr const char* kModified = "Sun, 06 Nov 1994 08:49:37 GMT";
constexpr const char* kMuchLater = "Sun, 06 Nov 1994 09:49:37 GMT";

PartialInfo Info() {
    PartialInfo info;
    info.url = "http://fast.example/maps/a%20b.bsp";
    info.validator = "\"5f-1a\"";
    info.total = 1000;
    info.bytes = 600;
    info.checksum = 4000000000u;
    return info;
}

void TestChecksum() {
    // The CRC-32 check value.
    const std::string text = "123456789";
    Checksum checksum;
    checksum.Add(reinterpret_cast<const std::uint8_t*>(text.data()), 4);
    checksum.Add(reinterpret_cast<const std::uint8_t*>(text.data()) + 4, text.size() - 4);
    CHECK_EQ(checksum.Value(), 0xCBF43926u);
    CHECK_EQ(Checksum().Value(), 0u);

    // Pieces of any size give the same value as one bit at a time.
    std::string data;
    std::uint32_t bitwise = 0xFFFFFFFFu;
    for (unsigned index = 0; index < 100; ++index) {
        data.push_back(static_cast<char>(index * index * 37 + 11));
        bitwise ^= static_cast<std::uint8_t>(data.back());
        for (int bit = 0; bit < 8; ++bit) {
            bitwise = (bitwise & 1u) != 0 ? (bitwise >> 1) ^ 0xEDB88320u : bitwise >> 1;
        }
    }
    for (std::size_t first = 0; first <= data.size(); ++first) {
        Checksum pieces;
        pieces.Add(reinterpret_cast<const std::uint8_t*>(data.data()), first);
        pieces.Add(reinterpret_cast<const std::uint8_t*>(data.data()) + first, data.size() - first);
        CHECK_EQ(pieces.Value(), bitwise ^ 0xFFFFFFFFu);
    }
}

void TestContentRange() {
    const std::optional<ContentRange> range = ParseContentRange(" bytes 5-9/10 ");
    CHECK(range.has_value());
    if (range.has_value()) {
        CHECK_EQ(range->first, 5u);
        CHECK_EQ(range->last, 9u);
        CHECK_EQ(range->total, 10u);
    }
    CHECK(ParseContentRange("bytes 0-0/1").has_value());
    for (const char* text : {"", "bytes", "bytes ", "bytes */10", "bytes 5-9/*", "bytes 5-10/10", "bytes 9-5/10",
                             "bytes -9/10", "bytes 5-/10", "bytes 5-9/", "bytes 5-9", "bytes 5/9-10", "bytes +5-9/10",
                             "bytes 5 -9/10", "bytes 0x5-9/10", "items 5-9/10", "bytes=5-9/10", "bytes 5-9/10,",
                             "bytes 5-9/99999999999999999999999999"}) {
        CHECK(!ParseContentRange(text).has_value());
    }
    CHECK_EQ(ParseContentLength(" 42 ").value_or(0), 42u);
    CHECK_EQ(ParseContentLength("18446744073709551615").value_or(0), 18446744073709551615ull);
    CHECK(!ParseContentLength("18446744073709551616").has_value());
    CHECK(!ParseContentLength("42, 42").has_value());
    CHECK(!ParseContentLength("-1").has_value());
    CHECK(!ParseContentLength("").has_value());
}

void TestValidators() {
    CHECK_STR(StrongValidator({"\"abc\"", kModified, kMuchLater}), "\"abc\"");
    // Weak and malformed tags fall back to the date.
    for (const char* etag : {"", "W/\"abc\"", "abc", "\"", "\"a\"b\"", "\"a\nb\"", "\"a b\""}) {
        CHECK_STR(StrongValidator({etag, kModified, kMuchLater}), kModified);
        CHECK_STR(StrongValidator({etag, "", kMuchLater}), "");
    }
    // The date must be well before the response.
    CHECK_STR(StrongValidator({"", kModified, ""}), "");
    CHECK_STR(StrongValidator({"", kModified, kModified}), "");
    CHECK_STR(StrongValidator({"", kModified, "Sun, 06 Nov 1994 08:50:36 GMT"}), "");
    CHECK_STR(StrongValidator({"", kModified, "Sun, 06 Nov 1994 08:50:37 GMT"}), kModified);
    CHECK_STR(StrongValidator({"", kMuchLater, kModified}), "");
}

void TestInfoText() {
    const std::string text = FormatPartialInfo(Info());
    const std::optional<PartialInfo> parsed = ParsePartialInfo(text);
    CHECK(parsed.has_value());
    if (parsed.has_value()) {
        CHECK_STR(parsed->url, Info().url);
        CHECK_STR(parsed->validator, Info().validator);
        CHECK_EQ(parsed->total, 1000u);
        CHECK_EQ(parsed->bytes, 600u);
        CHECK_EQ(parsed->checksum, 4000000000u);
    }
    CHECK(!ParsePartialInfo("").has_value());
    CHECK(!ParsePartialInfo(text + "\n").has_value());
    CHECK(!ParsePartialInfo("x" + text).has_value());

    // Well-formed text with impossible values.
    const auto rejects = [](auto change) {
        PartialInfo info = Info();
        change(info);
        CHECK(!IsUsable(info));
        CHECK(!ParsePartialInfo(FormatPartialInfo(info)).has_value());
    };
    rejects([](PartialInfo& info) { info.bytes = 0; });
    rejects([](PartialInfo& info) { info.bytes = 1001; });
    rejects([](PartialInfo& info) { info.total = kMaxFileBytes + 1; });
    rejects([](PartialInfo& info) { info.url.clear(); });
    rejects([](PartialInfo& info) { info.url += "\nbytes 900"; });
    rejects([](PartialInfo& info) { info.validator.clear(); });
    rejects([](PartialInfo& info) { info.validator = "W/\"a\""; });
    rejects([](PartialInfo& info) { info.validator = "\"a\"\r\nHost: other"; });
}

void TestContinues() {
    const ContentRange range{600, 999, 1000};
    VersionHeaders headers;
    headers.etag = Info().validator;
    CHECK(ContinuesPartial(Info(), 600, range, headers));
    CHECK(!ContinuesPartial(Info(), 599, range, headers));
    CHECK(!ContinuesPartial(Info(), 600, {600, 999, 1001}, headers));
    headers.etag = "\"other\"";
    CHECK(!ContinuesPartial(Info(), 600, range, headers));
    headers.etag.clear();
    CHECK(!ContinuesPartial(Info(), 600, range, headers));

    PartialInfo dated = Info();
    dated.validator = kModified;
    CHECK(ContinuesPartial(dated, 600, range, headers));
    headers.lastModified = kModified;
    CHECK(ContinuesPartial(dated, 600, range, headers));
    headers.lastModified = kMuchLater;
    CHECK(!ContinuesPartial(dated, 600, range, headers));
}

} // namespace

int main() {
    TestChecksum();
    TestContentRange();
    TestValidators();
    TestInfoText();
    TestContinues();
    return FinishTests("partial");
}
