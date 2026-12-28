#include "engine/http_download_policy.h"

#include "test_check.h"

#include <cmath>
#include <limits>
#include <string>

using namespace http_download;

namespace {

// Later than any retry delay, for tests where time does not matter.
constexpr double kAnyTime = 1e9;

void TestClamping() {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    CHECK_EQ(ClampMaxActiveRequests(5.0f), 5);
    CHECK_EQ(ClampMaxActiveRequests(0.0f), kMinActiveRequests);
    CHECK_EQ(ClampMaxActiveRequests(-3.0f), kMinActiveRequests);
    CHECK_EQ(ClampMaxActiveRequests(31.0f), kMaxActiveRequests);
    CHECK_EQ(ClampMaxActiveRequests(inf), kMaxActiveRequests);
    CHECK_EQ(ClampMaxActiveRequests(-inf), kMinActiveRequests);
    CHECK_EQ(ClampMaxActiveRequests(nan), kDefaultMaxActiveRequests);
    CHECK_EQ(ClampMaxActiveRequests(2.9f), 2);
    CHECK_EQ(ClampMaxRetries(3.0f), 3);
    CHECK_EQ(ClampMaxRetries(0.0f), 0);
    CHECK_EQ(ClampMaxRetries(-1.0f), kMinRetries);
    CHECK_EQ(ClampMaxRetries(11.0f), kMaxRetries);
    CHECK_EQ(ClampMaxRetries(nan), kDefaultMaxRetries);
}

void TestNormalizeBaseUrl() {
    CHECK(NormalizeBaseUrl("http://host/cstrike").value() == "http://host/cstrike/");
    CHECK(NormalizeBaseUrl("https://host/cstrike/").value() == "https://host/cstrike/");
    CHECK(NormalizeBaseUrl("HTTP://Host").value() == "HTTP://Host/");
    CHECK(NormalizeBaseUrl("HtTpS://host/").value() == "HtTpS://host/");
    CHECK(!NormalizeBaseUrl("").has_value());
    CHECK(!NormalizeBaseUrl("ftp://host/").has_value());
    CHECK(!NormalizeBaseUrl("http://").has_value());
    CHECK(!NormalizeBaseUrl("https:/").has_value());
    CHECK(!NormalizeBaseUrl("host/cstrike").has_value());

    const std::string prefix = "http://h/";
    std::string fits = prefix + std::string(kMaxBaseUrlBytes - prefix.size(), 'a');
    fits.back() = '/';
    CHECK(NormalizeBaseUrl(fits).value() == fits);
    // Adding the slash pushes this one past the limit.
    std::string tooLong = prefix + std::string(kMaxBaseUrlBytes - prefix.size(), 'a');
    CHECK(!NormalizeBaseUrl(tooLong).has_value());
    CHECK(!NormalizeBaseUrl(fits + "a").has_value());
}

void TestBuildRequestUrl() {
    const std::string base = "http://host/cstrike/";
    CHECK_STR(BuildRequestUrl(base, "maps/de_dust2.bsp"), "http://host/cstrike/maps/de_dust2.bsp");
    CHECK_STR(BuildRequestUrl(base, "sound\\misc\\a b.wav"), "http://host/cstrike/sound/misc/a%20b.wav");
    CHECK_STR(BuildRequestUrl(base, "/maps/x.bsp"), "http://host/cstrike/maps/x.bsp");
    CHECK_STR(BuildRequestUrl(base, "a%b#c?d.txt"), "http://host/cstrike/a%25b%23c%3Fd.txt");
    CHECK_STR(BuildRequestUrl(base, "-._~AZaz09"), "http://host/cstrike/-._~AZaz09");
    CHECK_STR(BuildRequestUrl(base, "models/\xD0\xBC.mdl"), "http://host/cstrike/models/%D0%BC.mdl");
    CHECK_STR(BuildRequestUrl(base, "a+b&c=d;e"), "http://host/cstrike/a%2Bb%26c%3Dd%3Be");
}

ResponseInfo Response(bool transportOk, int status, std::string_view body) {
    ResponseInfo response;
    response.transportOk = transportOk;
    response.status = status;
    response.body = body;
    response.bodySize = body.size();
    return response;
}

void CheckClass(const Classification& got, Outcome outcome, FailureReason reason) {
    CHECK(got.outcome == outcome);
    CHECK(got.reason == reason);
}

void TestClassification() {
    const std::string_view data = "BSP\x1e data";
    CheckClass(Classify(Response(true, 200, data), "maps/a.bsp"), Outcome::kSaved, FailureReason::kNone);
    CheckClass(Classify(Response(true, 304, data), "maps/a.bsp"), Outcome::kSaved, FailureReason::kNone);
    CheckClass(Classify(Response(false, 0, {}), "maps/a.bsp"), Outcome::kRetry, FailureReason::kTransport);
    CheckClass(Classify(Response(false, 200, data), "maps/a.bsp"), Outcome::kRetry, FailureReason::kTransport);
    CheckClass(Classify(Response(true, 0, {}), "maps/a.bsp"), Outcome::kRetry, FailureReason::kTransport);
    CheckClass(Classify(Response(true, 408, {}), "maps/a.bsp"), Outcome::kRetry, FailureReason::kHttpStatus);
    CheckClass(Classify(Response(true, 429, {}), "maps/a.bsp"), Outcome::kRetry, FailureReason::kHttpStatus);
    CheckClass(Classify(Response(true, 500, {}), "maps/a.bsp"), Outcome::kRetry, FailureReason::kHttpStatus);
    CheckClass(Classify(Response(true, 503, {}), "maps/a.bsp"), Outcome::kRetry, FailureReason::kHttpStatus);
    CheckClass(Classify(Response(true, 599, {}), "maps/a.bsp"), Outcome::kRetry, FailureReason::kHttpStatus);
    CheckClass(Classify(Response(true, 404, {}), "maps/a.bsp"), Outcome::kFailed, FailureReason::kHttpStatus);
    CheckClass(Classify(Response(true, 403, data), "maps/a.bsp"), Outcome::kFailed, FailureReason::kHttpStatus);
    CheckClass(Classify(Response(true, 400, {}), "maps/a.bsp"), Outcome::kFailed, FailureReason::kHttpStatus);
    CheckClass(Classify(Response(true, 206, data), "maps/a.bsp"), Outcome::kFailed, FailureReason::kHttpStatus);
    CheckClass(Classify(Response(true, 301, {}), "maps/a.bsp"), Outcome::kFailed, FailureReason::kHttpStatus);
    CheckClass(Classify(Response(true, 600, {}), "maps/a.bsp"), Outcome::kFailed, FailureReason::kHttpStatus);
    CheckClass(Classify(Response(true, 200, {}), "maps/a.bsp"), Outcome::kFailed, FailureReason::kEmptyBody);

    // HTML by sniffing, after whitespace and a UTF-8 byte order mark.
    CheckClass(Classify(Response(true, 200, "<!DOCTYPE html><p>404"), "maps/a.bsp"), Outcome::kFailed,
               FailureReason::kHtmlBody);
    CheckClass(Classify(Response(true, 200, " \r\n\t<!doctype HTML>"), "maps/a.bsp"), Outcome::kFailed,
               FailureReason::kHtmlBody);
    CheckClass(Classify(Response(true, 200, "\xEF\xBB\xBF<HTML>"), "maps/a.bsp"), Outcome::kFailed,
               FailureReason::kHtmlBody);
    CheckClass(Classify(Response(true, 200, "<html"), "maps/a.bsp"), Outcome::kFailed, FailureReason::kHtmlBody);
    CheckClass(Classify(Response(true, 200, "<htm"), "maps/a.bsp"), Outcome::kSaved, FailureReason::kNone);
    CheckClass(Classify(Response(true, 200, "<htmlfoo"), "maps/a.bsp"), Outcome::kSaved, FailureReason::kNone);
    CheckClass(Classify(Response(true, 200, "x<html>"), "maps/a.bsp"), Outcome::kSaved, FailureReason::kNone);
    CheckClass(Classify(Response(true, 200, "<?xml version"), "maps/a.bsp"), Outcome::kSaved, FailureReason::kNone);
    const std::string farHtml = std::string(kHtmlSniffBytes + 1, ' ') + "<html>";
    CheckClass(Classify(Response(true, 200, farHtml), "maps/a.bsp"), Outcome::kSaved, FailureReason::kNone);

    // HTML and text files may contain HTML.
    CheckClass(Classify(Response(true, 200, "<html>"), "motd.html"), Outcome::kSaved, FailureReason::kNone);
    CheckClass(Classify(Response(true, 200, "<html>"), "help\\Page.HTM"), Outcome::kSaved, FailureReason::kNone);
    CheckClass(Classify(Response(true, 200, "<!DOCTYPE html>"), "readme.TXT"), Outcome::kSaved,
               FailureReason::kNone);
    CheckClass(Classify(Response(true, 200, "<html>"), "page.html.bsp"), Outcome::kFailed, FailureReason::kHtmlBody);
    CheckClass(Classify(Response(true, 200, "<html>"), "html"), Outcome::kFailed, FailureReason::kHtmlBody);

    // Status checks win over body checks.
    CheckClass(Classify(Response(true, 503, "<html>"), "maps/a.bsp"), Outcome::kRetry,
               FailureReason::kHttpStatus);

    CHECK(IsMarkupAllowedPath("a.htm"));
    CHECK(IsMarkupAllowedPath("a/b.HtMl"));
    CHECK(IsMarkupAllowedPath("a/b.txt"));
    CHECK(!IsMarkupAllowedPath("a.xhtml"));
    CHECK(!IsMarkupAllowedPath(".html/a"));
    CHECK(!IsMarkupAllowedPath("a.txt.wad"));
    CHECK(std::string(DescribeFailure(FailureReason::kHtmlBody)).size() > 0);
}

void TestSchedulerFifoAndConcurrency() {
    Scheduler scheduler;
    for (int index = 0; index < 7; ++index) {
        scheduler.Enqueue("f" + std::to_string(index), static_cast<std::uint32_t>(index * 10));
    }
    CHECK_EQ(scheduler.TotalFiles(), 7);
    CHECK_EQ(scheduler.QueuedCount(), 7u);

    std::vector<ActiveRequest> started = scheduler.Start(3, kAnyTime);
    CHECK_EQ(started.size(), 3u);
    CHECK_STR(started[0].file.gamePath, "f0");
    CHECK_STR(started[2].file.gamePath, "f2");
    CHECK_EQ(started[1].file.advertisedSize, 10u);
    CHECK(started[0].id != kInvalidRequestId);
    CHECK(started[0].id != started[1].id);
    CHECK_EQ(scheduler.ActiveCount(), 3u);
    CHECK_EQ(scheduler.Start(3, kAnyTime).size(), 0u);
    CHECK_EQ(scheduler.Start(0, kAnyTime).size(), 0u);

    CHECK(scheduler.Finish(started[1].id, Outcome::kSaved, 3, 0.0) == FinishResult::kSaved);
    CHECK(scheduler.Finish(started[1].id, Outcome::kSaved, 3, 0.0) == FinishResult::kUnknown);
    CHECK(scheduler.Finish(kInvalidRequestId, Outcome::kSaved, 3, 0.0) == FinishResult::kUnknown);
    CHECK(scheduler.FindActive(started[1].id) == nullptr);
    CHECK(scheduler.FindActive(started[0].id) != nullptr);
    CHECK_STR(scheduler.Active().front().file.gamePath, "f0");

    std::vector<ActiveRequest> more = scheduler.Start(3, kAnyTime);
    CHECK_EQ(more.size(), 1u);
    CHECK_STR(more[0].file.gamePath, "f3");
    CHECK_STR(scheduler.Active().back().file.gamePath, "f3");

    // A retry goes to the tail behind f4..f6.
    CHECK(scheduler.Finish(started[0].id, Outcome::kRetry, 3, 0.0) == FinishResult::kRequeued);
    CHECK_EQ(scheduler.RemainingCount(), 6u);
    std::vector<ActiveRequest> next = scheduler.Start(10, kAnyTime);
    CHECK_EQ(next.size(), 4u);
    CHECK_STR(next[0].file.gamePath, "f4");
    CHECK_STR(next[3].file.gamePath, "f0");
    CHECK_EQ(next[3].file.retriesUsed, 1);
    CHECK(next[3].id != started[0].id);
    CHECK_EQ(scheduler.TotalFiles(), 7);

    CHECK(scheduler.Finish(started[2].id, Outcome::kFailed, 3, 0.0) == FinishResult::kFailed);
    CHECK_EQ(scheduler.FailedFiles(), 1);
    CHECK_EQ(scheduler.FailedPaths().size(), 1u);
    CHECK_STR(scheduler.FailedPaths()[0], "f2");
    CHECK_EQ(scheduler.SavedFiles(), 1);
}

int AttemptsUntilFailed(int budget) {
    Scheduler scheduler;
    scheduler.Enqueue("a", 1);
    int attempts = 0;
    for (;;) {
        std::vector<ActiveRequest> started = scheduler.Start(1, kAnyTime);
        if (started.empty()) {
            break;
        }
        ++attempts;
        FinishResult result = scheduler.Finish(started[0].id, Outcome::kRetry, budget, 0.0);
        if (result == FinishResult::kFailed) {
            CHECK_EQ(scheduler.FailedFiles(), 1);
            CHECK(scheduler.Empty());
            break;
        }
        CHECK(result == FinishResult::kRequeued);
    }
    return attempts;
}

void TestSchedulerRetryBudget() {
    CHECK_EQ(AttemptsUntilFailed(0), 1);
    CHECK_EQ(AttemptsUntilFailed(3), 4);
    CHECK_EQ(AttemptsUntilFailed(kMaxRetries), kMaxRetries + 1);
}

void TestSchedulerClear() {
    Scheduler scheduler;
    scheduler.Enqueue("a", 1);
    scheduler.Enqueue("b", 1);
    std::vector<ActiveRequest> started = scheduler.Start(1, kAnyTime);
    scheduler.Clear();
    CHECK(scheduler.Empty());
    CHECK_EQ(scheduler.TotalFiles(), 0);
    CHECK(scheduler.Finish(started[0].id, Outcome::kSaved, 3, 0.0) == FinishResult::kUnknown);
    CHECK_EQ(scheduler.SavedFiles(), 0);
    scheduler.Enqueue("c", 1);
    std::vector<ActiveRequest> again = scheduler.Start(1, kAnyTime);
    CHECK(again[0].id > started[0].id);
}

void TestRetryDelays() {
    CHECK(RetryDelaySeconds(1, std::nullopt) == kRetryBaseDelaySeconds);
    CHECK(RetryDelaySeconds(2, std::nullopt) == 2 * kRetryBaseDelaySeconds);
    CHECK(RetryDelaySeconds(3, std::nullopt) == 4 * kRetryBaseDelaySeconds);
    CHECK(RetryDelaySeconds(kMaxRetries, std::nullopt) == kMaxRetryDelaySeconds);
    CHECK(RetryDelaySeconds(1000, std::nullopt) == kMaxRetryDelaySeconds);
    // Retry-After replaces the backoff, within the cap.
    CHECK(RetryDelaySeconds(3, 0.0) == 0.0);
    CHECK(RetryDelaySeconds(1, 7.0) == 7.0);
    CHECK(RetryDelaySeconds(1, 3600.0) == kMaxRetryDelaySeconds);
    CHECK(RetryDelaySeconds(1, -5.0) == 0.0);
}

void TestSchedulerWaitsForRetries() {
    Scheduler scheduler;
    scheduler.Enqueue("a", 1);
    scheduler.Enqueue("b", 1);
    scheduler.Enqueue("c", 1);
    std::vector<ActiveRequest> first = scheduler.Start(1, 0.0);
    CHECK_STR(first[0].file.gamePath, "a");
    CHECK(scheduler.Finish(first[0].id, Outcome::kRetry, 3, 10.0) == FinishResult::kRequeued);
    CHECK(!scheduler.Empty());

    // Waiting files are passed over; ready ones start in FIFO order.
    std::vector<ActiveRequest> next = scheduler.Start(3, 10.0);
    CHECK_EQ(next.size(), 2u);
    CHECK_STR(next[0].file.gamePath, "b");
    CHECK_STR(next[1].file.gamePath, "c");
    CHECK_EQ(scheduler.Start(3, 10.0 + kRetryBaseDelaySeconds / 2).size(), 0u);
    CHECK(scheduler.NextReadyTime().value() == 10.0 + kRetryBaseDelaySeconds);
    std::vector<ActiveRequest> retried = scheduler.Start(3, 10.0 + kRetryBaseDelaySeconds);
    CHECK_EQ(retried.size(), 1u);
    CHECK_STR(retried[0].file.gamePath, "a");
    CHECK(!scheduler.NextReadyTime().has_value());

    // The second retry waits twice as long, or as long as Retry-After says.
    CHECK(scheduler.Finish(retried[0].id, Outcome::kRetry, 3, 20.0) == FinishResult::kRequeued);
    CHECK(scheduler.NextReadyTime().value() == 20.0 + 2 * kRetryBaseDelaySeconds);
    std::vector<ActiveRequest> again = scheduler.Start(3, 30.0);
    CHECK_EQ(again.size(), 1u);
    CHECK(scheduler.Finish(again[0].id, Outcome::kRetry, 3, 30.0, 12.0) == FinishResult::kRequeued);
    CHECK(scheduler.NextReadyTime().value() == 42.0);

    // A waiting file can be forced to start.
    CHECK_EQ(scheduler.Start(3, kAnyTime).size(), 1u);
}

void TestHttpDates() {
    // RFC 9110 example.
    CHECK_EQ(ParseHttpDate("Sun, 06 Nov 1994 08:49:37 GMT").value(), 784111777);
    CHECK_EQ(ParseHttpDate("Thu, 01 Jan 1970 00:00:00 GMT").value(), 0);
    CHECK_EQ(ParseHttpDate("Tue, 29 Feb 2000 23:59:59 GMT").value(), 951868799);
    CHECK_EQ(ParseHttpDate("Sat, 05 Dec 2026 14:30:00 GMT").value(), 1796481000);
    CHECK(!ParseHttpDate("").has_value());
    CHECK(!ParseHttpDate("Sun, 06 Nov 1994 08:49:37 UTC").has_value());
    CHECK(!ParseHttpDate("Sunday, 06-Nov-94 08:49:37 GMT").has_value());
    CHECK(!ParseHttpDate("Sun, 06 Foo 1994 08:49:37 GMT").has_value());
    CHECK(!ParseHttpDate("Sun, 32 Nov 1994 08:49:37 GMT").has_value());
    CHECK(!ParseHttpDate("Sun, 06 Nov 1994 24:00:00 GMT").has_value());
    CHECK(!ParseHttpDate("Sun, 06 Nov 1994 08:49:37 GMT ").has_value());

    const std::int64_t now = 784111777;
    CHECK(ParseRetryAfter("120", "", now).value() == 120.0);
    CHECK(ParseRetryAfter(" 5 ", "", now).value() == 5.0);
    CHECK(ParseRetryAfter("0", "", now).value() == 0.0);
    CHECK(!ParseRetryAfter("", "", now).has_value());
    CHECK(!ParseRetryAfter("-1", "", now).has_value());
    CHECK(!ParseRetryAfter("1.5", "", now).has_value());
    CHECK(!ParseRetryAfter("soon", "", now).has_value());
    // Huge values saturate instead of overflowing.
    CHECK(ParseRetryAfter("99999999999999999999999", "", now).value() > kMaxRetryDelaySeconds);
    // A date is measured from the response's Date header when there is one, else from the local clock.
    CHECK(ParseRetryAfter("Sun, 06 Nov 1994 08:50:07 GMT", "", now).value() == 30.0);
    CHECK(ParseRetryAfter("Sun, 06 Nov 1994 08:50:07 GMT", "Sun, 06 Nov 1994 08:50:00 GMT", 0).value() == 7.0);
    CHECK(ParseRetryAfter("Sun, 06 Nov 1994 08:50:07 GMT", "not a date", now).value() == 30.0);
    CHECK(ParseRetryAfter("Sun, 06 Nov 1994 08:40:00 GMT", "", now).value() == 0.0);
}

void TestDecimalSeparator() {
    CHECK(WidenNumber("1234.5", L",") == L"1234,5");
    CHECK(WidenNumber("0.0 / 2.5", L",") == L"0,0 / 2,5");
    CHECK(WidenNumber("12.3", L"") == L"12.3");
    CHECK(WidenNumber("12.3", L"٫") == L"12٫3");
    CHECK(WidenNumber("1:02:05", L",") == L"1:02:05");
}

void TestStatsSizes() {
    TransferStats stats;
    CHECK_EQ(stats.Total(), 0u);
    CHECK(!stats.HasExpectedSize());
    CHECK(!stats.EtaSeconds().has_value());

    // Exact sizes.
    stats.AddExpected(1000);
    stats.AddExpected(3000);
    CHECK_EQ(stats.Total(), 4000u);
    stats.StartActive(1, 1000);
    stats.StartActive(2, 3000);
    stats.UpdateActive(1, 500);
    stats.UpdateActive(2, 1000);
    CHECK_EQ(stats.Done(), 1500u);
    stats.UpdateActive(1, 400);
    CHECK_EQ(stats.Done(), 1500u);
    stats.FinishActive(1, 1000);
    CHECK_EQ(stats.Done(), 2000u);
    CHECK_EQ(stats.CompletedBytes(), 1000u);

    // A failed request stops counting as done; the total keeps its size.
    stats.FinishActive(2, std::nullopt);
    CHECK_EQ(stats.Done(), 1000u);
    CHECK_EQ(stats.Total(), 4000u);

    // Understated: the 24-bit size of a large map.
    TransferStats large;
    large.AddExpected(100);
    large.StartActive(7, 100);
    large.UpdateActive(7, 100);
    large.FinishActive(7, 5000);
    CHECK_EQ(large.Done(), 5000u);
    CHECK_EQ(large.Total(), 5000u);
    large.AddExpected(10);
    CHECK_EQ(large.Total(), 5010u);

    // An unknown size counts as it arrives, without raising the bar's expected size.
    TransferStats unknown;
    unknown.AddExpected(0);
    CHECK(!unknown.HasExpectedSize());
    unknown.StartActive(3, 0);
    unknown.UpdateActive(3, 100);
    CHECK_EQ(unknown.Done(), 100u);
    CHECK_EQ(unknown.Total(), 100u);
    CHECK(!unknown.HasExpectedSize());
    unknown.FinishActive(3, 250);
    CHECK_EQ(unknown.Done(), 250u);
    CHECK_EQ(unknown.Total(), 250u);

    // A permanently failed file's size leaves the total, never below what is done.
    TransferStats failed;
    failed.AddExpected(300);
    failed.AddExpected(700);
    failed.StartActive(1, 300);
    failed.FinishActive(1, 300);
    failed.RemoveExpected(700);
    CHECK_EQ(failed.Total(), 300u);
    CHECK(failed.HasExpectedSize());
    failed.RemoveExpected(10000);
    CHECK(!failed.HasExpectedSize());
    CHECK_EQ(failed.Total(), 300u);

    // Overstated sizes keep the total.
    TransferStats overstated;
    overstated.AddExpected(1000);
    overstated.StartActive(4, 1000);
    overstated.FinishActive(4, 10);
    CHECK_EQ(overstated.Total(), 1000u);
    CHECK_EQ(overstated.Done(), 10u);

    stats.Reset();
    CHECK_EQ(stats.Total(), 0u);
    CHECK_EQ(stats.Done(), 0u);
    CHECK(stats.Speed() == 0.0);
}

void TestStatsSpeed() {
    TransferStats stats;
    stats.AddExpected(100 * kBytesPerKilobyte);
    stats.Sample(0.0);
    CHECK(stats.Speed() == 0.0);
    CHECK(!stats.EtaSeconds().has_value());

    stats.StartActive(1, 100 * kBytesPerKilobyte);
    stats.UpdateActive(1, 10 * kBytesPerKilobyte);
    stats.Sample(0.5);  // Too soon after the last sample.
    stats.Sample(1.0);
    CHECK(std::fabs(stats.Speed() - 10.0 * kBytesPerKilobyte) < 1e-6);
    CHECK(std::fabs(stats.EtaSeconds().value() - 9.0) < 1e-6);

    // 10 KiB/s for five seconds, then 50 KiB/s.
    for (int second = 2; second <= 5; ++second) {
        stats.UpdateActive(1, static_cast<std::uint64_t>(second) * 10 * kBytesPerKilobyte);
        stats.Sample(second);
    }
    CHECK(std::fabs(stats.Speed() - 10.0 * kBytesPerKilobyte) < 1e-6);
    // Request 1 fails with 50 KiB received; request 2 then runs at 50 KiB/s.
    stats.FinishActive(1, std::nullopt);
    stats.StartActive(2, 100 * kBytesPerKilobyte);
    for (int second = 6; second <= 10; ++second) {
        stats.UpdateActive(2, static_cast<std::uint64_t>(second - 5) * 50 * kBytesPerKilobyte);
        stats.Sample(second);
    }
    // Samples older than five seconds no longer count. Failed progress still counts as received.
    CHECK(std::fabs(stats.Speed() - 50.0 * kBytesPerKilobyte) < 1e-6);

    // A long gap leaves one sample in the window.
    stats.Sample(100.0);
    CHECK(stats.Speed() == 0.0);
    CHECK(!stats.EtaSeconds().has_value());
}

void TestStatsEtaFinished() {
    TransferStats stats;
    stats.AddExpected(10);
    stats.Sample(0.0);
    stats.StartActive(1, 10);
    stats.UpdateActive(1, 10);
    stats.Sample(1.0);
    CHECK(stats.EtaSeconds().value() == 0.0);
}

void TestStatsResume() {
    // Bytes on disk are done, but do not count as speed.
    TransferStats stats;
    stats.AddExpected(1000);
    stats.Sample(0.0);
    stats.StartActive(1, 1000, 600);
    stats.Sample(1.0);
    CHECK_EQ(stats.Done(), 600u);
    CHECK(stats.Speed() == 0.0);
    stats.UpdateActive(1, 700);
    stats.Sample(2.0);
    CHECK(stats.Speed() == 50.0);
    CHECK(stats.EtaSeconds().value_or(0.0) == 6.0);

    // They stay done between requests.
    stats.FinishActive(1, std::nullopt, 700);
    CHECK_EQ(stats.Done(), 700u);
    CHECK_EQ(stats.Total(), 1000u);
    stats.StartActive(2, 1000, 700, 700);
    CHECK_EQ(stats.Done(), 700u);

    // The whole file comes again.
    stats.ResetActive(2);
    CHECK_EQ(stats.Done(), 0u);
    stats.UpdateActive(2, 1000);
    stats.FinishActive(2, 1000);
    CHECK_EQ(stats.Done(), 1000u);
    CHECK_EQ(stats.Total(), 1000u);

    // The real size replaces a lower bound.
    TransferStats large;
    large.AddExpected(100);
    large.StartActive(1, 100);
    large.RaiseExpected(1, 5000);
    CHECK_EQ(large.Total(), 5000u);
    large.RaiseExpected(1, 50);
    large.FinishActive(1, 5000);
    CHECK_EQ(large.Total(), 5000u);
}

void TestCheckSize() {
    const auto reason = [](std::uint64_t bytes, std::optional<std::uint64_t> declared, std::uint32_t advertised) {
        return static_cast<int>(CheckSize(bytes, declared, advertised).reason);
    };
    CHECK_EQ(reason(10, 10, 10), static_cast<int>(FailureReason::kNone));
    CHECK_EQ(reason(10, std::nullopt, 0), static_cast<int>(FailureReason::kNone));
    CHECK_EQ(reason(9, 10, 10), static_cast<int>(FailureReason::kTruncatedBody));
    CHECK_EQ(reason(11, 10, 10), static_cast<int>(FailureReason::kOversizedBody));
    CHECK_EQ(reason(10, 10, 11), static_cast<int>(FailureReason::kSizeMismatch));
    CHECK_EQ(reason(10, std::nullopt, 9), static_cast<int>(FailureReason::kSizeMismatch));
    // The wire field holds 24 bits.
    CHECK_EQ(reason(20000000, 20000000, kSaturatedAdvertisedSize), static_cast<int>(FailureReason::kNone));
    CHECK_EQ(reason(20000000, 20000000, kSaturatedAdvertisedSize - 1), static_cast<int>(FailureReason::kSizeMismatch));
    CHECK(CheckSize(9, 10, 10).outcome == Outcome::kRetry);
    CHECK(CheckSize(10, 10, 11).outcome == Outcome::kFailed);
}

void TestRangeClassification() {
    const auto outcome = [](int status, bool ranged, bool resumed) {
        ResponseInfo response;
        response.transportOk = true;
        response.status = status;
        response.ranged = ranged;
        response.resumed = resumed;
        response.body = "data";
        response.bodySize = 4;
        return Classify(response, "maps/a.bsp").outcome;
    };
    CHECK(outcome(206, true, true) == Outcome::kSaved);
    CHECK(outcome(200, true, false) == Outcome::kSaved);
    CHECK(outcome(206, true, false) == Outcome::kRestart);
    CHECK(outcome(200, true, true) == Outcome::kRestart);
    CHECK(outcome(304, true, false) == Outcome::kRestart);
    CHECK(outcome(416, true, false) == Outcome::kRestart);
    CHECK(outcome(503, true, false) == Outcome::kRetry);
    CHECK(outcome(404, true, false) == Outcome::kFailed);
    CHECK(outcome(206, false, false) == Outcome::kFailed);
    CHECK(outcome(416, false, false) == Outcome::kFailed);
}

void TestSchedulerRestart() {
    Scheduler scheduler;
    scheduler.Enqueue("a", 1);
    scheduler.Enqueue("b", 1);
    std::vector<ActiveRequest> started = scheduler.Start(1, 0.0);
    // The first restart is free, goes first and does not wait.
    CHECK(scheduler.Finish(started[0].id, Outcome::kRestart, 0, 5.0) == FinishResult::kRestarted);
    started = scheduler.Start(1, 5.0);
    CHECK_STR(started[0].file.gamePath, "a");
    CHECK_EQ(started[0].file.retriesUsed, 0);
    // The next one is a retry.
    CHECK(scheduler.Finish(started[0].id, Outcome::kRestart, 0, 5.0) == FinishResult::kFailed);
}

void TestSchedulerFreeRetry() {
    Scheduler scheduler;
    scheduler.Enqueue("a", 1);
    std::uint64_t kept = 5 * kFreeRetryBytes;
    ActiveRequest request = scheduler.Start(1, 0.0).front();
    scheduler.SetResumedBytes(request.id, kept);
    // Bytes from before the request do not count.
    CHECK(scheduler.Finish(request.id, Outcome::kRetry, 1, 0.0, 0.0, kept) == FinishResult::kRequeued);
    request = scheduler.Start(1, 0.0).front();
    CHECK_EQ(request.file.retriesUsed, 1);
    kept += kFreeRetryBytes;
    CHECK(scheduler.Finish(request.id, Outcome::kRetry, 1, 0.0, 0.0, kept) == FinishResult::kRequeued);
    request = scheduler.Start(1, 0.0).front();
    CHECK_EQ(request.file.retriesUsed, 1);
    // Starting over and getting as far again is no progress.
    scheduler.SetResumedBytes(request.id, 0);
    CHECK(scheduler.Finish(request.id, Outcome::kRetry, 1, 0.0, 0.0, kept) == FinishResult::kFailed);
}

void TestSameFile() {
    CHECK(SameFile("maps/a.bsp", "maps\\A.BSP"));
    CHECK(SameFile("maps//a.bsp", "maps/a.bsp"));
    CHECK(!SameFile("maps/a.bsp", "maps/ab.bsp"));
    CHECK(!SameFile("maps/a.bsp", "mapsa.bsp"));
    CHECK(!SameFile("maps/a", "maps/a/"));
    CHECK(SameFile("", ""));

    Scheduler scheduler;
    scheduler.Enqueue("maps/a.bsp", 1);
    scheduler.Enqueue("maps/A.bsp", 1);
    std::vector<ActiveRequest> started = scheduler.Start(5, 0.0);
    CHECK_EQ(started.size(), 1u);
    scheduler.Finish(started[0].id, Outcome::kSaved, 0, 0.0);
    CHECK_EQ(scheduler.Start(5, 0.0).size(), 1u);
}

void TestStatus() {
    Scheduler scheduler;
    TransferStats stats;
    scheduler.Enqueue("a", 0);
    scheduler.Enqueue("b", 0);
    scheduler.Enqueue("c", 0);
    scheduler.Enqueue("d", 0);
    std::vector<ActiveRequest> started = scheduler.Start(2, kAnyTime);
    StatusValues status = ComputeStatus(scheduler, stats);
    CHECK_EQ(status.filesLeft, 4);
    CHECK_EQ(status.primaryPoint, 0);
    scheduler.Finish(started[0].id, Outcome::kSaved, 3, 0.0);
    stats.StartActive(started[0].id, 0);
    stats.FinishActive(started[0].id, 100);
    status = ComputeStatus(scheduler, stats);
    // No sizes known: file-count fallback.
    CHECK_EQ(status.filesLeft, 3);
    CHECK_EQ(status.primaryPoint, kProgressResolution / 4);
    CHECK_EQ(status.doneBytes, 100u);
    CHECK_EQ(status.totalBytes, 100u);
    CHECK(!status.etaSeconds.has_value());

    Scheduler sized;
    TransferStats sizedStats;
    sized.Enqueue("a", 300);
    sizedStats.AddExpected(300);
    sized.Enqueue("b", 700);
    sizedStats.AddExpected(700);
    sized.Start(2, kAnyTime);
    sizedStats.StartActive(sized.Active()[1].id, 700);
    sizedStats.UpdateActive(sized.Active()[1].id, 350);
    status = ComputeStatus(sized, sizedStats);
    CHECK_EQ(status.primaryPoint, 350);
    CHECK_EQ(status.filesLeft, 2);
    CHECK_EQ(status.totalBytes, 1000u);

    // Every file failed with no sizes known: the finished ratio still reaches the end.
    Scheduler failed;
    failed.Enqueue("a", 0);
    failed.Finish(failed.Start(1, kAnyTime)[0].id, Outcome::kFailed, 0, 0.0);
    CHECK_EQ(ComputeStatus(failed, TransferStats()).primaryPoint, kProgressResolution);
}

void TestFormatting() {
    CHECK_STR(FormatMegabytes(0), "0.0");
    CHECK_STR(FormatMegabytes(kBytesPerMegabyte * 3 / 2), "1.5");
    CHECK_STR(FormatMegabytes(kBytesPerMegabyte * 1234), "1234.0");

    SpeedText slow = FormatSpeed(512.0 * kBytesPerKilobyte);
    CHECK_STR(slow.value, "512");
    CHECK(!slow.megabytes);
    SpeedText fast = FormatSpeed(2.4 * kBytesPerMegabyte);
    CHECK_STR(fast.value, "2.4");
    CHECK(fast.megabytes);
    SpeedText none = FormatSpeed(0.0);
    CHECK_STR(none.value, "0");
    CHECK(!none.megabytes);
    CHECK_STR(FormatSpeed(-5.0).value, "0");

    CHECK_STR(FormatDuration(0.0), "0:00");
    CHECK_STR(FormatDuration(59.4), "0:59");
    CHECK_STR(FormatDuration(59.6), "1:00");
    CHECK_STR(FormatDuration(61.0), "1:01");
    CHECK_STR(FormatDuration(3600.0), "1:00:00");
    CHECK_STR(FormatDuration(3725.0), "1:02:05");
    CHECK_STR(FormatDuration(-4.0), "0:00");
    CHECK_STR(FormatDuration(std::numeric_limits<double>::quiet_NaN()), "0:00");
    CHECK_STR(FormatDuration(1e300), "99:59:59");

    CHECK_STR(FormatSummary(3, kBytesPerMegabyte * 3 / 2, 7.2, 0),
              "HTTP downloads: 3 files, 1.5 MB in 0:07.");
    CHECK_STR(FormatSummary(1, 0, 0.0, 1),
              "HTTP downloads: 1 file, 0.0 MB in 0:00. 1 file failed and will be requested from the server.");
    CHECK_STR(FormatSummary(0, 0, 2.0, 2),
              "HTTP downloads: 0 files, 0.0 MB in 0:02. 2 files failed and will be requested from the server.");
}

} // namespace

int main() {
    TestClamping();
    TestNormalizeBaseUrl();
    TestBuildRequestUrl();
    TestClassification();
    TestSchedulerFifoAndConcurrency();
    TestSchedulerRetryBudget();
    TestSchedulerClear();
    TestRetryDelays();
    TestSchedulerWaitsForRetries();
    TestHttpDates();
    TestDecimalSeparator();
    TestStatsSizes();
    TestStatsSpeed();
    TestStatsEtaFinished();
    TestStatsResume();
    TestCheckSize();
    TestRangeClassification();
    TestSchedulerRestart();
    TestSchedulerFreeRetry();
    TestSameFile();
    TestStatus();
    TestFormatting();
    return FinishTests("policy");
}
