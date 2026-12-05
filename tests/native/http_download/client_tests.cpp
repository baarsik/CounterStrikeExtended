#include "fake_steam_http.h"
#include "test_check.h"

#include <string>

using namespace http_download;

namespace {

constexpr int kStatusOk = 200;
constexpr int kStatusNotFound = 404;
constexpr int kStatusUnavailable = 503;
constexpr int kStatusTooManyRequests = 429;
const std::string kBase = "http://fast.example/cstrike";

struct Fixture {
    FakeSteamHttp http;
    FakeHost host;
    HttpDownloadClient client{host};

    Fixture() {
        host.http = &http;
        CHECK(client.SetBaseUrl(kBase));
    }

    FakeRequest& Request(const std::string& suffix) {
        FakeRequest* request = http.FindUrl(suffix);
        CHECK(request != nullptr);
        static FakeRequest missing;
        return request != nullptr ? *request : missing;
    }

    // The latest request for a path, for retried files.
    FakeRequest& Latest(const std::string& suffix) {
        FakeRequest* latest = nullptr;
        for (FakeRequest& request : http.requests) {
            if (request.url.size() >= suffix.size() &&
                request.url.compare(request.url.size() - suffix.size(), suffix.size(), suffix) == 0) {
                latest = &request;
            }
        }
        CHECK(latest != nullptr);
        static FakeRequest missing;
        return latest != nullptr ? *latest : missing;
    }

    void Complete(const FakeRequest& request, int status, bool ioFailure = false, bool transportOk = true) {
        HTTPRequestCompleted_t result{};
        result.m_hRequest = request.handle;
        result.m_ulContextValue = request.context;
        result.m_bRequestSuccessful = transportOk;
        result.m_eStatusCode = static_cast<EHTTPStatusCode>(status);
        result.m_unBodySize = static_cast<uint32>(request.body.size());
        client.OnCompleted(result, ioFailure, request.call);
    }

    // Steam does not promise a valid payload with an I/O failure; only the call handle identifies the request.
    void FailIo(const FakeRequest& request) {
        HTTPRequestCompleted_t garbage{};
        garbage.m_hRequest = 0xDEADu;
        garbage.m_ulContextValue = 0xBADC0DEull;
        garbage.m_bRequestSuccessful = true;
        garbage.m_eStatusCode = k_EHTTPStatusCode200OK;
        client.OnCompleted(garbage, true, request.call);
    }

    void Succeed(const std::string& suffix, const std::string& body) {
        FakeRequest& request = Latest(suffix);
        request.body = body;
        Complete(request, kStatusOk);
    }

    int RequestsFor(const std::string& suffix) const {
        int count = 0;
        for (const FakeRequest& request : http.requests) {
            if (request.url.size() >= suffix.size() &&
                request.url.compare(request.url.size() - suffix.size(), suffix.size(), suffix) == 0) {
                ++count;
            }
        }
        return count;
    }
};

void TestRequestSetupAndConcurrency() {
    Fixture f;
    CHECK(f.client.Available());
    CHECK_STR(f.client.BaseUrl(), kBase + "/");
    for (int index = 0; index < 5; ++index) {
        CHECK(f.client.Queue("sound/a b" + std::to_string(index) + ".wav", 100));
    }
    CHECK_EQ(f.client.QueuedCount(), 5u);

    // Nothing starts before Begin.
    f.client.Update(3, 3);
    CHECK_EQ(f.http.requests.size(), 0u);

    CHECK(f.client.Begin());
    CHECK_EQ(f.host.starts, 1);
    CHECK_STR(f.host.progressLabel, kBase + "/");
    CHECK_EQ(f.host.progressPoints, kProgressResolution);

    f.client.Update(3, 3);
    CHECK_EQ(f.http.requests.size(), 3u);
    CHECK_EQ(f.host.tracked.size(), 3u);
    const FakeRequest& first = f.http.requests[0];
    CHECK_STR(first.url, "http://fast.example/cstrike/sound/a%20b0.wav");
    CHECK_STR(first.headers.at("Cache-Control"), "no-cache");
    CHECK_STR(first.headers.at("User-Agent"), "Half-Life");
    CHECK_EQ(first.timeout, kNetworkActivityTimeoutSeconds);
    CHECK(first.sent);
    CHECK(first.context != 0);
    CHECK(f.http.requests[1].context != first.context);
    CHECK_EQ(f.host.tracked[0], first.call);

    // The limit holds until a request finishes.
    f.client.Update(3, 3);
    CHECK_EQ(f.http.requests.size(), 3u);
    f.Succeed("a%20b0.wav", "RIFF");
    f.client.Update(3, 3);
    CHECK_EQ(f.http.requests.size(), 4u);
    CHECK_STR(f.http.requests[3].url, "http://fast.example/cstrike/sound/a%20b3.wav");
    // A lower limit stops new starts.
    f.Succeed("a%20b1.wav", "RIFF");
    f.client.Update(1, 3);
    CHECK_EQ(f.http.requests.size(), 4u);
}

void TestSuccessSavesAndReleases() {
    Fixture f;
    f.client.Queue("maps/de_x.bsp", 4);
    f.client.Begin();
    f.client.Update(5, 3);
    f.Succeed("maps/de_x.bsp", "BSP!");
    CHECK_STR(f.host.files["maps/de_x.bsp"], "BSP!");
    CHECK_EQ(f.http.ReleasesOf(f.http.requests[0].handle), 1);
    CHECK_EQ(f.host.retries, 0);

    f.client.Update(5, 3);
    CHECK_EQ(f.host.retries, 1);
    CHECK_EQ(f.host.stops, 1);
    CHECK(!f.client.Running());
    CHECK(f.host.Printed("HTTP downloads: 1 file, 0.0 MB in 0:00."));

    // Exactly one retry per batch.
    f.client.Update(5, 3);
    f.client.Update(5, 3);
    CHECK_EQ(f.host.retries, 1);
    CHECK_EQ(f.http.Open(), 0);
}

void TestExistingFileIsNotRewritten() {
    Fixture f;
    f.host.existing.push_back("maps/de_x.bsp");
    f.client.Queue("maps/de_x.bsp", 4);
    f.client.Begin();
    f.client.Update(5, 3);
    f.Succeed("maps/de_x.bsp", "BSP!");
    CHECK_EQ(f.host.files.count("maps/de_x.bsp"), 0u);
    f.client.Update(5, 3);
    CHECK(f.host.Printed("HTTP downloads: 1 file,"));
}

void TestIoFailureReleasesAndRetries() {
    Fixture f;
    f.client.Queue("maps/a.bsp", 10);
    f.client.Begin();
    f.client.Update(5, 3);
    FakeRequest& first = f.Request("maps/a.bsp");
    f.FailIo(first);
    CHECK_EQ(f.http.ReleasesOf(first.handle), 1);
    CHECK_EQ(f.http.ReleasesOf(0xDEADu), 0);
    CHECK_EQ(f.host.retries, 0);
    f.host.now += kRetryBaseDelaySeconds;
    f.client.Update(5, 3);
    CHECK_EQ(f.RequestsFor("maps/a.bsp"), 2);
    CHECK(f.http.requests[1].context != f.http.requests[0].context);
    f.Succeed("maps/a.bsp", "data");
    f.client.Update(5, 3);
    CHECK_EQ(f.host.retries, 1);
    CHECK_STR(f.host.files["maps/a.bsp"], "data");
    CHECK_EQ(f.http.Open(), 0);
}

void TestNotFoundFailsWithoutRetry() {
    Fixture f;
    f.client.Queue("maps/missing.bsp", 10);
    f.client.Begin();
    f.client.Update(5, 3);
    f.Complete(f.Request("maps/missing.bsp"), kStatusNotFound);
    CHECK_EQ(f.http.ReleasesOf(f.http.requests[0].handle), 1);
    f.client.Update(5, 3);
    CHECK_EQ(f.RequestsFor("maps/missing.bsp"), 1);
    CHECK(f.host.Printed("HTTP download of maps/missing.bsp failed"));
    CHECK(f.host.Printed("(404)"));
    CHECK(f.host.Printed("1 file failed and will be requested from the server."));
    CHECK_EQ(f.host.retries, 1);
}

void TestServerErrorRetriedUntilBudget() {
    Fixture f;
    f.client.Queue("maps/busy.bsp", 10);
    f.client.Begin();
    for (int attempt = 0; attempt < 10; ++attempt) {
        f.client.Update(5, 2);
        if (!f.client.Running()) {
            break;
        }
        f.Complete(f.Latest("maps/busy.bsp"), kStatusUnavailable);
        f.host.now += kMaxRetryDelaySeconds;
    }
    // One attempt and exactly two retries.
    CHECK_EQ(f.RequestsFor("maps/busy.bsp"), 3);
    CHECK_EQ(f.host.retries, 1);
    CHECK_EQ(f.http.Open(), 0);
    CHECK_EQ(f.http.released.size(), 3u);
    CHECK(f.host.Printed("(503)"));
}

void TestRetryWaits() {
    Fixture f;
    f.client.Queue("maps/busy.bsp", 10);
    f.client.Queue("maps/b.bsp", 10);
    f.client.Begin();
    f.host.now = 100.0;
    f.client.Update(5, 3);
    f.Succeed("maps/b.bsp", "b");
    f.Complete(f.Latest("maps/busy.bsp"), kStatusUnavailable);

    // The batch stays open while a file waits, and nothing is requested early.
    f.client.Update(5, 3);
    f.host.now = 100.0 + kRetryBaseDelaySeconds / 2;
    f.client.Update(5, 3);
    CHECK_EQ(f.RequestsFor("maps/busy.bsp"), 1);
    CHECK(f.client.Running());
    CHECK_EQ(f.host.retries, 0);
    CHECK(f.host.statuses.back().filesLeft == 1);

    // Backoff doubles for the second retry.
    f.host.now = 100.0 + kRetryBaseDelaySeconds;
    f.client.Update(5, 3);
    CHECK_EQ(f.RequestsFor("maps/busy.bsp"), 2);
    f.Complete(f.Latest("maps/busy.bsp"), kStatusUnavailable);
    const double secondFailure = f.host.now;
    f.host.now = secondFailure + 2 * kRetryBaseDelaySeconds - kRetryBaseDelaySeconds / 4;
    f.client.Update(5, 3);
    CHECK_EQ(f.RequestsFor("maps/busy.bsp"), 2);
    f.host.now = secondFailure + 2 * kRetryBaseDelaySeconds;
    f.client.Update(5, 3);
    CHECK_EQ(f.RequestsFor("maps/busy.bsp"), 3);

    // Stop drops a waiting file without a retry command.
    f.Complete(f.Latest("maps/busy.bsp"), kStatusUnavailable);
    CHECK(f.client.Stop());
    f.host.now += kMaxRetryDelaySeconds;
    f.client.Update(5, 3);
    CHECK_EQ(f.RequestsFor("maps/busy.bsp"), 3);
    CHECK_EQ(f.host.retries, 0);
}

void TestRetryAfter() {
    // Delay-seconds.
    Fixture f;
    f.client.Queue("maps/a.bsp", 10);
    f.client.Begin();
    f.client.Update(5, 3);
    FakeRequest& limited = f.Latest("maps/a.bsp");
    limited.responseHeaders["Retry-After"] = "5";
    f.Complete(limited, kStatusTooManyRequests);
    f.host.now = 4.9;
    f.client.Update(5, 3);
    CHECK_EQ(f.RequestsFor("maps/a.bsp"), 1);
    f.host.now = 5.0;
    f.client.Update(5, 3);
    CHECK_EQ(f.RequestsFor("maps/a.bsp"), 2);

    // An HTTP date measured from the response's Date header, ignoring the local clock.
    FakeRequest& dated = f.Latest("maps/a.bsp");
    dated.responseHeaders["Retry-After"] = "Sun, 06 Nov 1994 08:49:45 GMT";
    dated.responseHeaders["Date"] = "Sun, 06 Nov 1994 08:49:37 GMT";
    f.host.unixTime = 2000000000;
    f.Complete(dated, kStatusUnavailable);
    f.host.now = 12.9;
    f.client.Update(5, 3);
    CHECK_EQ(f.RequestsFor("maps/a.bsp"), 2);
    f.host.now = 13.0;
    f.client.Update(5, 3);
    CHECK_EQ(f.RequestsFor("maps/a.bsp"), 3);

    // Long waits are capped; an unparsable value falls back to the backoff (fourth retry: 8 x base).
    FakeRequest& huge = f.Latest("maps/a.bsp");
    huge.responseHeaders["Retry-After"] = "3600";
    f.Complete(huge, kStatusUnavailable);
    f.host.now = 13.0 + kMaxRetryDelaySeconds;
    f.client.Update(5, 4);
    CHECK_EQ(f.RequestsFor("maps/a.bsp"), 4);
    FakeRequest& junk = f.Latest("maps/a.bsp");
    junk.responseHeaders["Retry-After"] = "later";
    f.Complete(junk, kStatusUnavailable);
    const double failedAt = f.host.now;
    f.host.now = failedAt + 8 * kRetryBaseDelaySeconds - 0.01;
    f.client.Update(5, 4);
    CHECK_EQ(f.RequestsFor("maps/a.bsp"), 4);
    f.host.now = failedAt + 8 * kRetryBaseDelaySeconds;
    f.client.Update(5, 4);
    CHECK_EQ(f.RequestsFor("maps/a.bsp"), 5);
}

void TestRetryAfterIgnoredForFailures() {
    // A permanent failure is not retried, whatever Retry-After says.
    Fixture f;
    f.client.Queue("maps/a.bsp", 10);
    f.client.Begin();
    f.client.Update(5, 3);
    FakeRequest& missing = f.Latest("maps/a.bsp");
    missing.responseHeaders["Retry-After"] = "1";
    f.Complete(missing, kStatusNotFound);
    f.host.now = kMaxRetryDelaySeconds;
    f.client.Update(5, 3);
    CHECK_EQ(f.RequestsFor("maps/a.bsp"), 1);
    CHECK_EQ(f.host.retries, 1);
}

void TestHtmlRejected() {
    Fixture f;
    f.client.Queue("maps/a.bsp", 10);
    f.client.Queue("motd.html", 10);
    f.client.Queue("gfx/b.tga", 10);
    f.client.Begin();
    f.client.Update(5, 3);
    f.Succeed("maps/a.bsp", "  <!DOCTYPE html><title>Not found</title>");
    f.Succeed("motd.html", "<html>welcome</html>");
    // Some hosts label every file text/html; only the body decides.
    FakeRequest& typed = f.Request("gfx/b.tga");
    typed.responseHeaders["Content-Type"] = "text/html; charset=UTF-8";
    f.Succeed("gfx/b.tga", "binary");
    f.client.Update(5, 3);
    CHECK_EQ(f.host.files.count("maps/a.bsp"), 0u);
    CHECK_STR(f.host.files["gfx/b.tga"], "binary");
    CHECK_STR(f.host.files["motd.html"], "<html>welcome</html>");
    CHECK_EQ(f.RequestsFor("maps/a.bsp"), 1);
    CHECK(f.host.Printed("HTTP download of maps/a.bsp failed: server returned an HTML page"));
    CHECK(f.host.Printed("1 file failed"));
}

void TestShortWriteFails() {
    Fixture f;
    f.host.failWrites = true;
    f.client.Queue("maps/a.bsp", 10);
    f.client.Begin();
    f.client.Update(5, 3);
    f.Succeed("maps/a.bsp", "data");
    f.client.Update(5, 3);
    CHECK_EQ(f.host.files.count("maps/a.bsp"), 0u);
    CHECK_EQ(f.host.removed.size(), 1u);
    CHECK_EQ(f.RequestsFor("maps/a.bsp"), 1);
    CHECK(f.host.Printed("could not write the file"));
    CHECK_EQ(f.http.Open(), 0);
}

void TestEmptyBodyFails() {
    Fixture f;
    f.client.Queue("maps/a.bsp", 10);
    f.client.Begin();
    f.client.Update(5, 3);
    f.Succeed("maps/a.bsp", "");
    f.client.Update(5, 3);
    CHECK_EQ(f.host.files.count("maps/a.bsp"), 0u);
    CHECK(f.host.Printed("empty response"));
}

void TestUnknownAndStaleContexts() {
    Fixture f;
    f.client.Queue("maps/a.bsp", 10);
    f.client.Begin();
    f.client.Update(5, 3);
    FakeRequest& request = f.Request("maps/a.bsp");
    request.body = "data";

    // A completion for an unknown call naming a handle this client does not own is released and ignored.
    FakeRequest stray;
    stray.handle = 9999;
    stray.context = request.context;
    stray.call = 777;
    f.Complete(stray, kStatusOk);
    CHECK_EQ(f.http.ReleasesOf(9999), 1);
    CHECK_EQ(f.host.files.count("maps/a.bsp"), 0u);

    // An unknown call naming an owned handle never releases that handle.
    FakeRequest wrongCall = request;
    wrongCall.call = request.call + 1;
    f.Complete(wrongCall, kStatusOk);
    CHECK_EQ(f.http.ReleasesOf(request.handle), 0);
    CHECK_EQ(f.host.files.count("maps/a.bsp"), 0u);

    // An I/O failure for an unknown call releases nothing: its payload may be invalid.
    FakeRequest unknownIo;
    unknownIo.call = 778;
    f.FailIo(unknownIo);
    CHECK_EQ(f.http.ReleasesOf(0xDEADu), 0);
    CHECK_EQ(f.http.ReleasesOf(request.handle), 0);

    f.Complete(request, kStatusOk);
    CHECK_EQ(f.http.ReleasesOf(request.handle), 1);
    // A duplicate completion for a finished request changes nothing.
    f.Complete(request, kStatusNotFound);
    CHECK_STR(f.host.files["maps/a.bsp"], "data");
    f.client.Update(5, 3);
    CHECK_EQ(f.host.retries, 1);
    CHECK(!f.host.Printed("failed"));
}

void TestStopReleasesAndIgnoresLateCompletion() {
    Fixture f;
    f.client.Queue("maps/a.bsp", 10);
    f.client.Queue("maps/b.bsp", 10);
    f.client.Queue("maps/c.bsp", 10);
    f.client.Begin();
    f.client.Update(2, 3);
    CHECK_EQ(f.http.Open(), 2);
    FakeRequest late = f.Request("maps/a.bsp");
    late.body = "data";
    CHECK(f.client.Stop());
    CHECK_EQ(f.http.Open(), 0);
    CHECK_EQ(f.http.ReleasesOf(late.handle), 1);
    // Stopped calls no longer deliver results.
    CHECK_EQ(f.host.untracked.size(), 2u);
    CHECK_EQ(f.host.untracked[0], f.http.requests[0].call);
    CHECK_EQ(f.host.stops, 1);
    CHECK_EQ(f.host.retries, 0);
    CHECK(!f.client.Running());
    CHECK_EQ(f.client.QueuedCount(), 0u);

    f.http.Find(late.handle)->body = "data";
    f.Complete(late, kStatusOk);
    CHECK_EQ(f.host.files.count("maps/a.bsp"), 0u);
    f.client.Update(2, 3);
    CHECK_EQ(f.host.retries, 0);
    CHECK_EQ(f.http.requests.size(), 2u);

    // Stop with nothing running does not touch the dialog.
    CHECK(!f.client.Stop());
    CHECK_EQ(f.host.stops, 1);

    // A new batch after Stop uses fresh request IDs.
    f.client.Queue("maps/d.bsp", 10);
    f.client.Begin();
    f.client.Update(2, 3);
    CHECK(f.Request("maps/d.bsp").context > late.context);
    f.Succeed("maps/d.bsp", "d");
    f.client.Update(2, 3);
    CHECK_EQ(f.host.retries, 1);
}

void TestAbandonIsQuiet() {
    Fixture f;
    f.client.Queue("maps/a.bsp", 10);
    f.client.Begin();
    f.client.Update(5, 3);
    const std::size_t printed = f.host.printed.size();
    f.client.Abandon();
    CHECK_EQ(f.http.Open(), 0);
    CHECK_EQ(f.host.untracked.size(), 1u);
    CHECK_EQ(f.host.stops, 0);
    CHECK_EQ(f.host.printed.size(), printed);
    CHECK_EQ(f.host.retries, 0);
    CHECK(!f.client.Running());
}

void TestFailedFileLeavesTotal() {
    Fixture f;
    f.client.Queue("maps/missing.bsp", 700);
    f.client.Queue("maps/a.bsp", 300);
    f.client.Begin();
    f.client.Update(1, 3);
    f.Complete(f.Request("maps/missing.bsp"), kStatusNotFound);
    f.host.now = 1.0;
    f.client.Update(1, 3);
    CHECK_EQ(f.host.statuses.back().totalBytes, 300u);
}

void TestStopBeforeBegin() {
    Fixture f;
    f.client.Queue("maps/a.bsp", 10);
    f.client.Stop();
    CHECK_EQ(f.client.QueuedCount(), 0u);
    CHECK(!f.client.Begin());
    CHECK_EQ(f.host.starts, 0);
    CHECK_EQ(f.host.stops, 0);
}

void TestWithoutSteamHttp() {
    Fixture f;
    f.host.http = nullptr;
    CHECK(!f.client.Available());
    f.client.Queue("maps/a.bsp", 10);
    f.client.Queue("maps/b.bsp", 10);
    f.client.Begin();
    f.client.Update(5, 3);
    CHECK(!f.client.Running());
    CHECK_EQ(f.host.retries, 1);
    CHECK(f.host.Printed("2 files failed"));
    f.client.OnCompleted(HTTPRequestCompleted_t{}, false, 1);
    f.client.Stop();
    CHECK_EQ(f.host.retries, 1);
}

void TestSteamHttpLostMidBatch() {
    Fixture f;
    f.client.Queue("maps/a.bsp", 10);
    f.client.Queue("maps/b.bsp", 10);
    f.client.Begin();
    f.client.Update(1, 3);
    f.host.http = nullptr;
    f.client.Update(1, 3);
    CHECK(!f.client.Running());
    CHECK_EQ(f.host.retries, 1);
    CHECK(f.host.Printed("2 files failed"));
}

void TestCreateAndSendFailures() {
    Fixture f;
    f.http.failCreate = true;
    f.client.Queue("maps/a.bsp", 10);
    f.client.Begin();
    f.client.Update(5, 3);
    // A request that cannot be created fails without retries.
    f.client.Update(5, 3);
    CHECK_EQ(f.host.retries, 1);
    CHECK(f.host.Printed("could not create the request"));

    Fixture g;
    g.http.failSend = true;
    g.client.Queue("maps/a.bsp", 10);
    g.client.Begin();
    for (int update = 0; update < 10 && g.client.Running(); ++update) {
        g.client.Update(5, 2);
        g.host.now += kMaxRetryDelaySeconds;
    }
    // A request that cannot be sent is released and retried within the budget.
    CHECK_EQ(g.RequestsFor("maps/a.bsp"), 3);
    CHECK_EQ(g.http.Open(), 0);
    CHECK_EQ(g.host.tracked.size(), 0u);
    CHECK_EQ(g.host.retries, 1);
}

void TestUnsafeAndBaseUrl() {
    Fixture f;
    CHECK(!f.client.Queue("../evil.exe", 10));
    CHECK(f.host.Printed("../evil.exe"));
    CHECK_EQ(f.client.QueuedCount(), 0u);
    CHECK(!f.client.Begin());

    CHECK(!f.client.SetBaseUrl("ftp://host/"));
    CHECK(!f.client.HasBaseUrl());
    CHECK(f.client.SetBaseUrl("https://host/x/"));
    CHECK_STR(f.client.BaseUrl(), "https://host/x/");
}

void TestProgressAndStatus() {
    Fixture f;
    f.client.Queue("maps/big.bsp", 1000);
    f.client.Queue("maps/small.bsp", 0);
    f.client.Queue("gfx/c.tga", 1000);
    f.client.Begin();
    f.host.now = 1.0;
    f.client.Update(2, 3);
    CHECK_EQ(f.host.statuses.size(), 1u);
    CHECK_EQ(f.host.statuses.back().filesLeft, 3);
    CHECK_STR(f.host.secondaryText, "maps/big.bsp");

    f.Request("maps/big.bsp").progress = 50.0f;
    f.Request("maps/small.bsp").progress = 90.0f;
    f.host.now = 2.0;
    f.client.Update(2, 3);
    CHECK_STR(f.host.secondaryText, "maps/big.bsp");
    CHECK(f.host.secondaryFraction == 0.5f);
    CHECK_EQ(f.host.points.back(), 250);
    CHECK_EQ(f.host.statuses.back().doneBytes, 500u);
    CHECK_EQ(f.host.statuses.back().totalBytes, 2000u);
    // Begin sampled zero bytes at t=0.
    CHECK(f.host.statuses.back().bytesPerSecond == 250.0);
    CHECK(f.host.statuses.back().etaSeconds.has_value());

    // Status and primary point refreshes are throttled; the secondary bar is not.
    const std::size_t shown = f.host.statuses.size();
    const std::size_t pointsShown = f.host.points.size();
    f.Request("maps/big.bsp").progress = 60.0f;
    f.host.now = 2.0 + kStatusRefreshSeconds / 2;
    f.client.Update(2, 3);
    CHECK_EQ(f.host.statuses.size(), shown);
    CHECK_EQ(f.host.points.size(), pointsShown);
    CHECK(f.host.secondaryFraction == 0.6f);

    // The oldest active request drives the secondary bar once the first finishes.
    f.Succeed("maps/big.bsp", std::string(1000, 'x'));
    f.host.now = 3.0;
    f.client.Update(2, 3);
    CHECK_STR(f.host.secondaryText, "maps/small.bsp");
    CHECK(f.host.secondaryFraction == 0.9f);
    CHECK_EQ(f.host.points.back(), 500);
    CHECK_EQ(f.host.statuses.back().filesLeft, 2);

    // A failed request's progress leaves the bar where it was.
    f.Request("gfx/c.tga").progress = 80.0f;
    f.host.now = 4.0;
    f.client.Update(2, 3);
    CHECK_EQ(f.host.points.back(), 900);
    f.Complete(f.Request("gfx/c.tga"), kStatusUnavailable);
    f.host.now = 5.0;
    f.client.Update(2, 3);
    for (std::size_t index = 1; index < f.host.points.size(); ++index) {
        CHECK(f.host.points[index] >= f.host.points[index - 1]);
    }
    CHECK_EQ(f.host.points.back(), 900);

    // Out-of-range progress is clamped.
    f.Latest("gfx/c.tga").progress = 250.0f;
    f.host.now = 6.0;
    f.client.Update(2, 3);
    CHECK(f.host.points.back() <= kProgressResolution);
}

} // namespace

int main() {
    TestRequestSetupAndConcurrency();
    TestSuccessSavesAndReleases();
    TestExistingFileIsNotRewritten();
    TestIoFailureReleasesAndRetries();
    TestNotFoundFailsWithoutRetry();
    TestServerErrorRetriedUntilBudget();
    TestRetryWaits();
    TestRetryAfter();
    TestRetryAfterIgnoredForFailures();
    TestHtmlRejected();
    TestShortWriteFails();
    TestEmptyBodyFails();
    TestUnknownAndStaleContexts();
    TestStopReleasesAndIgnoresLateCompletion();
    TestStopBeforeBegin();
    TestAbandonIsQuiet();
    TestFailedFileLeavesTotal();
    TestWithoutSteamHttp();
    TestSteamHttpLostMidBatch();
    TestCreateAndSendFailures();
    TestUnsafeAndBaseUrl();
    TestProgressAndStatus();
    return FinishTests("client");
}
