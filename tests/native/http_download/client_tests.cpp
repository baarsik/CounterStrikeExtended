#include "fake_steam_http.h"
#include "test_check.h"

#include <algorithm>
#include <string>

using namespace http_download;

namespace {

constexpr int kStatusOk = 200;
constexpr int kStatusPartialContent = 206;
constexpr int kStatusNotFound = 404;
constexpr int kStatusRangeNotSatisfiable = 416;
constexpr int kStatusUnavailable = 503;
constexpr int kStatusTooManyRequests = 429;
constexpr std::size_t kSteamChunkBytes = 64 * 1024;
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

    // Hands the next bytes of the scripted body to the client in chunks like Steam's.
    void Feed(HTTPRequestHandle handle, std::size_t bytes) {
        while (bytes > 0) {
            FakeRequest* request = http.Find(handle);
            if (request == nullptr || request->releases != 0 || request->delivered >= request->body.size()) {
                return;
            }
            request->chunk = std::min({bytes, kSteamChunkBytes, request->body.size() - request->delivered});
            HTTPRequestDataReceived_t data{};
            data.m_hRequest = handle;
            data.m_ulContextValue = request->context;
            data.m_cOffset = static_cast<uint32>(request->delivered);
            data.m_cBytesReceived = static_cast<uint32>(request->chunk);
            client.OnDataReceived(data);
            request->delivered += request->chunk;
            bytes -= request->chunk;
        }
    }

    // Delivers the rest of the body and ends the request.
    void Complete(const FakeRequest& ended, int status, bool ioFailure = false, bool transportOk = true) {
        const FakeRequest request = ended;
        const bool untracked = host.Untracked(request.call);
        if (transportOk && !ioFailure) {
            Feed(request.handle, request.body.size());
        }
        if (!untracked && host.Untracked(request.call)) {
            // The client gave the request up while it received the body.
            return;
        }
        HTTPRequestCompleted_t result{};
        result.m_hRequest = request.handle;
        result.m_ulContextValue = request.context;
        result.m_bRequestSuccessful = transportOk;
        result.m_eStatusCode = static_cast<EHTTPStatusCode>(status);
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
        CHECK(f.client.Queue("sound/a b" + std::to_string(index) + ".wav", 4));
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
    CHECK_STR(first.headers.at("Accept-Encoding"), "identity");
    CHECK_EQ(first.headers.count("Range"), 0u);
    CHECK_EQ(first.headers.count("If-Range"), 0u);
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
    CHECK_STR(f.host.disk->files["maps/de_x.bsp"], "BSP!");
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
    CHECK_EQ(f.host.disk->files.count("maps/de_x.bsp"), 0u);
    f.client.Update(5, 3);
    CHECK(f.host.Printed("HTTP downloads: 1 file,"));
}

void TestIoFailureReleasesAndRetries() {
    Fixture f;
    f.client.Queue("maps/a.bsp", 4);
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
    CHECK_STR(f.host.disk->files["maps/a.bsp"], "data");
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
    f.client.Queue("maps/b.bsp", 1);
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
    f.client.Queue("motd.html", 20);
    f.client.Queue("gfx/b.tga", 6);
    f.client.Begin();
    f.client.Update(5, 3);
    f.Succeed("maps/a.bsp", "  <!DOCTYPE html><title>Not found</title>");
    f.Succeed("motd.html", "<html>welcome</html>");
    // Some hosts label every file text/html; only the body decides.
    FakeRequest& typed = f.Request("gfx/b.tga");
    typed.responseHeaders["Content-Type"] = "text/html; charset=UTF-8";
    f.Succeed("gfx/b.tga", "binary");
    f.client.Update(5, 3);
    CHECK_EQ(f.host.disk->files.count("maps/a.bsp"), 0u);
    CHECK_STR(f.host.disk->files["gfx/b.tga"], "binary");
    CHECK_STR(f.host.disk->files["motd.html"], "<html>welcome</html>");
    CHECK_EQ(f.RequestsFor("maps/a.bsp"), 1);
    CHECK(f.host.Printed("HTTP download of maps/a.bsp failed: server returned an HTML page"));
    CHECK(f.host.Printed("1 file failed"));
}

void TestShortWriteFails() {
    Fixture f;
    f.host.failWrites = true;
    f.client.Queue("maps/a.bsp", 4);
    f.client.Begin();
    f.client.Update(5, 3);
    f.Succeed("maps/a.bsp", "data");
    f.client.Update(5, 3);
    CHECK_EQ(f.host.disk->files.count("maps/a.bsp"), 0u);
    CHECK(f.host.disk->files.empty());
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
    CHECK_EQ(f.host.disk->files.count("maps/a.bsp"), 0u);
    CHECK(f.host.Printed("empty response"));
}

void TestUnknownAndStaleContexts() {
    Fixture f;
    f.client.Queue("maps/a.bsp", 4);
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
    CHECK_EQ(f.host.disk->files.count("maps/a.bsp"), 0u);

    // An unknown call naming an owned handle never releases that handle.
    FakeRequest wrongCall = request;
    wrongCall.call = request.call + 1;
    f.Complete(wrongCall, kStatusOk);
    CHECK_EQ(f.http.ReleasesOf(request.handle), 0);
    CHECK_EQ(f.host.disk->files.count("maps/a.bsp"), 0u);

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
    CHECK_STR(f.host.disk->files["maps/a.bsp"], "data");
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
    CHECK_EQ(f.host.disk->files.count("maps/a.bsp"), 0u);
    f.client.Update(2, 3);
    CHECK_EQ(f.host.retries, 0);
    CHECK_EQ(f.http.requests.size(), 2u);

    // Stop with nothing running does not touch the dialog.
    CHECK(!f.client.Stop());
    CHECK_EQ(f.host.stops, 1);

    // A new batch after Stop uses fresh request IDs.
    f.client.Queue("maps/d.bsp", 1);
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

    const HTTPRequestHandle big = f.Request("maps/big.bsp").handle;
    f.http.Find(big)->body = std::string(1000, 'x');
    f.Feed(big, 500);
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
    f.Feed(big, 100);
    f.host.now = 2.0 + kStatusRefreshSeconds / 2;
    f.client.Update(2, 3);
    CHECK_EQ(f.host.statuses.size(), shown);
    CHECK_EQ(f.host.points.size(), pointsShown);
    CHECK(f.host.secondaryFraction == 0.6f);

    // The oldest active request drives the secondary bar once the first finishes. Its size comes from the response.
    f.Complete(*f.http.Find(big), kStatusOk);
    const HTTPRequestHandle small = f.Request("maps/small.bsp").handle;
    f.http.Find(small)->body = std::string(100, 'y');
    f.http.Find(small)->responseHeaders["Content-Length"] = "100";
    f.Feed(small, 90);
    f.host.now = 3.0;
    f.client.Update(2, 3);
    CHECK_STR(f.host.secondaryText, "maps/small.bsp");
    CHECK(f.host.secondaryFraction == 0.9f);
    // A file of unknown size raises both figures alike.
    CHECK_EQ(f.host.statuses.back().doneBytes, 1090u);
    CHECK_EQ(f.host.statuses.back().totalBytes, 2090u);
    CHECK_EQ(f.host.statuses.back().filesLeft, 2);

    // A failed request's progress leaves the bar where it was.
    const HTTPRequestHandle image = f.Request("gfx/c.tga").handle;
    f.http.Find(image)->body = std::string(1000, 'z');
    f.Feed(image, 800);
    f.host.now = 4.0;
    f.client.Update(2, 3);
    const int before = f.host.points.back();
    CHECK(before > 800);
    f.http.Find(image)->body.resize(800);
    f.Complete(*f.http.Find(image), kStatusUnavailable);
    f.host.now = 5.0;
    f.client.Update(2, 3);
    CHECK_EQ(f.host.statuses.back().doneBytes, 1090u);
    CHECK_EQ(f.host.points.back(), before);
    for (std::size_t index = 1; index < f.host.points.size(); ++index) {
        CHECK(f.host.points[index] >= f.host.points[index - 1]);
    }
}

// A file on the fake web server.
struct WebFile {
    std::string data;
    std::string etag = "\"v1\"";
    std::string lastModified = "Sun, 06 Nov 1994 08:49:37 GMT";
    bool rangesSupported = true;
    // A server that sends a range of a changed file.
    bool ignoresIfRange = false;
};

constexpr const char* kDate = "Mon, 28 Dec 2026 01:44:14 GMT";
const std::string kMap = "maps/de_x.bsp";
const std::string kMapData = kMap + ".http.part";
const std::string kMapInfo = kMap + ".http.info";
const std::string kMapReplacement = kMap + ".http.new";
constexpr std::size_t kMapBytes = 1000 * 1000;

// Content that differs at every position a wrong join could hide.
std::string MapContent(std::size_t size, unsigned seed = 1) {
    std::string content(size, '\0');
    std::uint32_t state = seed;
    for (char& character : content) {
        state = state * 1664525u + 1013904223u;
        character = static_cast<char>(state >> 24);
    }
    return content;
}

// Scripts the answer of a web server to the client's request and returns its status.
int Answer(FakeRequest& request, const WebFile& file) {
    request.responseHeaders.clear();
    request.delivered = 0;
    if (!file.etag.empty()) {
        request.responseHeaders["ETag"] = file.etag;
    }
    if (!file.lastModified.empty()) {
        request.responseHeaders["Last-Modified"] = file.lastModified;
    }
    request.responseHeaders["Date"] = kDate;
    request.body = file.data;
    int status = kStatusOk;
    const auto range = request.headers.find("Range");
    if (file.rangesSupported && range != request.headers.end()) {
        const std::string condition = request.headers.count("If-Range") != 0 ? request.headers["If-Range"] : "";
        const bool matches = condition == file.etag || condition == file.lastModified;
        const std::string prefix = "bytes=";
        CHECK_STR(range->second.substr(0, prefix.size()), prefix);
        const std::size_t first = std::stoul(range->second.substr(prefix.size()));
        const std::string total = std::to_string(file.data.size());
        if (matches || file.ignoresIfRange) {
            if (first >= file.data.size()) {
                request.body.clear();
                request.responseHeaders["Content-Range"] = "bytes */" + total;
                status = kStatusRangeNotSatisfiable;
            } else {
                request.body = file.data.substr(first);
                request.responseHeaders["Content-Range"] =
                    "bytes " + std::to_string(first) + "-" + std::to_string(file.data.size() - 1) + "/" + total;
                status = kStatusPartialContent;
            }
        }
    }
    request.responseHeaders["Content-Length"] = std::to_string(request.body.size());
    return status;
}

struct ResumeFixture : Fixture {
    explicit ResumeFixture(FakeDisk& disk, std::uint32_t advertised = kMapBytes, const std::string& path = kMap) {
        host.disk = &disk;
        client.Queue(path, advertised);
        client.Begin();
        client.Update(5, 3);
    }

    FakeRequest& Last() {
        return http.requests.back();
    }

    std::string RangeOf(const FakeRequest& request) {
        const auto range = request.headers.find("Range");
        return range != request.headers.end() ? range->second : "";
    }

    // Sends the first bytes of the answer.
    void Partly(const WebFile& file, std::size_t bytes) {
        Answer(Last(), file);
        Feed(Last().handle, bytes);
    }

    // Loses the connection after bytes of the answer. Steam still reports the status.
    void Interrupt(const WebFile& file, std::size_t bytes) {
        const int status = Answer(Last(), file);
        Feed(Last().handle, bytes);
        Complete(Last(), status, false, false);
    }

    void Serve(const WebFile& file) {
        const int status = Answer(Last(), file);
        Complete(Last(), status);
    }

    void NextAttempt(int retries = 3) {
        host.now += kMaxRetryDelaySeconds;
        client.Update(5, retries);
    }

    void CheckSaved(const std::string& content) {
        CHECK(host.disk->files[kMap] == content);
        CHECK_EQ(host.disk->files.size(), 1u);
        CHECK_EQ(http.Open(), 0);
        client.Update(5, 3);
        CHECK(!client.Running());
        CHECK(!host.Printed("failed"));
    }
};

// Leaves the partial files of a session that ended after bytes of the file.
void QuitAfter(FakeDisk& disk, const WebFile& file, std::size_t bytes) {
    ResumeFixture f(disk);
    f.Partly(file, bytes);
    f.client.Abandon();
    CHECK_EQ(disk.openWriters, 0);
    CHECK_EQ(disk.files.count(kMap), 0u);
}

void TestResumeInSession() {
    const WebFile file{MapContent(kMapBytes)};
    for (std::size_t bytes : {kMaxHeldBodyBytes + 1, kMapBytes / 2, kMapBytes - 1}) {
        FakeDisk disk;
        ResumeFixture f(disk);
        f.Interrupt(file, bytes);
        CHECK_EQ(disk.files.count(kMap), 0u);
        CHECK_EQ(disk.files[kMapData].size(), bytes);
        f.NextAttempt();
        CHECK_STR(f.RangeOf(f.Last()), "bytes=" + std::to_string(bytes) + "-");
        CHECK_STR(f.Last().headers["If-Range"], "\"v1\"");
        f.Serve(file);
        f.CheckSaved(file.data);
        CHECK_EQ(f.http.requests.size(), 2u);
    }

    // Several interruptions, one without any new data.
    FakeDisk disk;
    ResumeFixture f(disk);
    f.Interrupt(file, 200000);
    f.NextAttempt();
    f.Interrupt(file, 300000);
    f.NextAttempt();
    CHECK_STR(f.RangeOf(f.Last()), "bytes=500000-");
    f.FailIo(f.Last());
    f.NextAttempt();
    CHECK_STR(f.RangeOf(f.Last()), "bytes=500000-");
    f.Serve(file);
    f.CheckSaved(file.data);
}

// Little is lost, and what arrived may as well be an error page.
void TestSmallStartIsNotKept() {
    const WebFile file{MapContent(kMapBytes)};
    for (std::size_t bytes : {std::size_t{0}, std::size_t{1}, kMaxHeldBodyBytes}) {
        FakeDisk disk;
        ResumeFixture f(disk);
        f.Interrupt(file, bytes);
        CHECK(disk.files.empty());
        f.NextAttempt();
        CHECK_STR(f.RangeOf(f.Last()), "");
        f.Serve(file);
        f.CheckSaved(file.data);
    }
}

void TestResumeInNewSession() {
    const WebFile file{MapContent(kMapBytes)};
    FakeDisk disk;
    QuitAfter(disk, file, 600000);
    ResumeFixture f(disk);
    CHECK_STR(f.RangeOf(f.Last()), "bytes=600000-");
    f.Serve(file);
    f.CheckSaved(file.data);

    // Stopping keeps the partial file, too, and says nothing about it.
    FakeDisk stopped;
    {
        ResumeFixture g(stopped);
        g.Partly(file, 400000);
        CHECK(g.client.Stop());
        CHECK_EQ(stopped.openWriters, 0);
        CHECK_EQ(g.http.Open(), 0);
        // Data that was on its way is ignored.
        const std::map<std::string, std::string> kept = stopped.files;
        HTTPRequestDataReceived_t late{};
        late.m_hRequest = g.Last().handle;
        late.m_ulContextValue = g.Last().context;
        late.m_cOffset = 400000;
        late.m_cBytesReceived = 10;
        g.client.OnDataReceived(late);
        CHECK(stopped.files == kept);

        // The same client continues in its next batch.
        g.client.Queue(kMap, kMapBytes);
        g.client.Begin();
        g.client.Update(5, 3);
        CHECK_STR(g.RangeOf(g.Last()), "bytes=400000-");
        g.client.Abandon();
    }
    ResumeFixture h(stopped);
    CHECK_STR(h.RangeOf(h.Last()), "bytes=400000-");
    h.Serve(file);
    h.CheckSaved(file.data);
}

// After a crash only the last checkpoint counts, and the data file may be longer.
void TestCrash() {
    const std::size_t size = 3 * kCheckpointBytes;
    const WebFile file{MapContent(size)};
    FakeDisk crashed;
    std::size_t recorded = 0;
    {
        FakeDisk disk;
        ResumeFixture f(disk, static_cast<std::uint32_t>(size));
        f.Partly(file, kCheckpointBytes + 500000);
        crashed.files = disk.files;
        const std::optional<PartialInfo> info = ParsePartialInfo(disk.files[kMapInfo]);
        CHECK(info.has_value());
        recorded = info.has_value() ? static_cast<std::size_t>(info->bytes) : 0;
        CHECK(recorded >= kCheckpointBytes && recorded < kCheckpointBytes + kSteamChunkBytes);
    }
    // The end of the data never reached the disk.
    crashed.files[kMapData].replace(recorded, 1000, 1000, '\0');
    ResumeFixture f(crashed, static_cast<std::uint32_t>(size));
    CHECK_STR(f.RangeOf(f.Last()), "bytes=" + std::to_string(recorded) + "-");
    f.Serve(file);
    f.CheckSaved(file.data);

    // A crash before the first checkpoint leaves data without info: it is not used.
    FakeDisk early;
    early.files[kMapData] = MapContent(900000, 9);
    ResumeFixture g(early);
    CHECK_STR(g.RangeOf(g.Last()), "");
    const WebFile map{MapContent(kMapBytes)};
    g.Serve(map);
    g.CheckSaved(map.data);
}

// Every byte arrived, but the game quit before the request ended.
void TestCompletePartial() {
    const WebFile file{MapContent(kMapBytes)};
    FakeDisk disk;
    QuitAfter(disk, file, kMapBytes);
    CHECK_EQ(disk.files[kMapData].size(), kMapBytes);
    ResumeFixture f(disk);
    CHECK_STR(f.RangeOf(f.Last()), "bytes=" + std::to_string(kMapBytes - 1) + "-");
    f.Serve(file);
    f.CheckSaved(file.data);
}

void TestServerIgnoresRange() {
    for (std::size_t size : {kMapBytes, kMaxHeldBodyBytes / 2}) {
        WebFile file{MapContent(kMapBytes)};
        FakeDisk disk;
        QuitAfter(disk, file, 600000);
        // The size is not advertised, so that the shorter file can replace the longer one, too.
        ResumeFixture f(disk, 0);
        CHECK_STR(f.RangeOf(f.Last()), "bytes=600000-");
        file.data = MapContent(size, 2);
        file.rangesSupported = false;
        f.Serve(file);
        f.CheckSaved(file.data);
        CHECK_EQ(f.http.requests.size(), 1u);
    }
}

void TestChangedFile() {
    const WebFile old{MapContent(kMapBytes, 1)};
    WebFile changed{MapContent(kMapBytes, 2)};
    changed.etag = "\"v2\"";
    changed.lastModified = "Mon, 07 Nov 1994 08:49:37 GMT";

    // If-Range makes the server send the whole new file.
    FakeDisk disk;
    QuitAfter(disk, old, 600000);
    ResumeFixture f(disk);
    f.Serve(changed);
    f.CheckSaved(changed.data);
    CHECK_EQ(f.http.requests.size(), 1u);

    // A server that ignores If-Range shows the change in the ETag. The restart needs no retry and does not wait.
    changed.ignoresIfRange = true;
    QuitAfter(disk = FakeDisk(), old, 600000);
    ResumeFixture g(disk);
    g.Serve(changed);
    CHECK(disk.files.empty());
    g.client.Update(5, 0);
    CHECK_EQ(g.http.requests.size(), 2u);
    CHECK_STR(g.RangeOf(g.Last()), "");
    g.Serve(changed);
    g.CheckSaved(changed.data);

    // Without an ETag the date is compared.
    WebFile dated = old;
    dated.etag.clear();
    QuitAfter(disk = FakeDisk(), dated, 600000);
    ResumeFixture h(disk);
    CHECK_STR(h.Last().headers["If-Range"], dated.lastModified);
    changed.etag.clear();
    h.Serve(changed);
    CHECK(disk.files.empty());
    h.client.Update(5, 0);
    h.Serve(changed);
    h.CheckSaved(changed.data);

    // The same date continues.
    QuitAfter(disk = FakeDisk(), dated, 600000);
    ResumeFixture i(disk);
    i.Serve(dated);
    i.CheckSaved(dated.data);
}

void TestWrongRanges() {
    const WebFile file{MapContent(kMapBytes)};
    const std::string rest = std::to_string(kMapBytes - 1) + "/" + std::to_string(kMapBytes);
    const std::string wrong[] = {
        "bytes 0-" + rest,                                       // Another start.
        "bytes 600001-" + rest,
        "bytes 600000-999999/1000001",                           // Another total.
        "bytes 600000-999999/*",
        "bytes 999999-600000/1000000",
        "bytes 600000-1000000/1000000",
        "items 600000-" + rest,
        "bytes=600000-" + rest,
        "bytes",
    };
    for (const std::string& range : wrong) {
        FakeDisk disk;
        QuitAfter(disk, file, 600000);
        ResumeFixture f(disk);
        const int status = Answer(f.Last(), file);
        CHECK_EQ(status, kStatusPartialContent);
        f.Last().responseHeaders["Content-Range"] = range;
        f.Complete(f.Last(), status);
        CHECK(disk.files.empty());
        f.client.Update(5, 0);
        CHECK_EQ(f.http.requests.size(), 2u);
        CHECK_STR(f.RangeOf(f.Last()), "");
        f.Serve(file);
        f.CheckSaved(file.data);
    }

    // A 206 without any Content-Range, for a body that fits in memory and one that does not.
    for (std::size_t offset : {std::size_t{600000}, kMapBytes - 100}) {
        FakeDisk disk;
        QuitAfter(disk, file, offset);
        ResumeFixture f(disk);
        const int status = Answer(f.Last(), file);
        f.Last().responseHeaders.erase("Content-Range");
        f.Complete(f.Last(), status);
        CHECK_EQ(disk.files.count(kMap), 0u);
        CHECK(disk.files.empty());
    }

    // A 200 that claims to be a range.
    FakeDisk disk;
    QuitAfter(disk, file, 600000);
    ResumeFixture f(disk);
    Answer(f.Last(), file);
    f.Complete(f.Last(), kStatusOk);
    CHECK(disk.files.empty());
    f.client.Update(5, 0);
    f.Serve(file);
    f.CheckSaved(file.data);

    // A 206 nobody asked for.
    FakeDisk fresh;
    ResumeFixture g(fresh, 0);
    g.Last().responseHeaders["Content-Range"] = "bytes 500-999/1000";
    g.Last().body = std::string(500, 'x');
    g.Complete(g.Last(), kStatusPartialContent);
    CHECK(fresh.files.empty());
    CHECK(g.host.Printed("(206)"));

    // A server may send less than the rest; the next request goes on from there.
    FakeDisk capped;
    QuitAfter(capped, file, 600000);
    ResumeFixture h(capped);
    Answer(h.Last(), file);
    h.Last().body.resize(100000);
    h.Last().responseHeaders["Content-Range"] = "bytes 600000-699999/1000000";
    h.Complete(h.Last(), kStatusPartialContent);
    h.NextAttempt();
    CHECK_STR(h.RangeOf(h.Last()), "bytes=700000-");
    h.Serve(file);
    h.CheckSaved(file.data);
}

void TestRangeNotSatisfiable() {
    const WebFile old{MapContent(kMapBytes)};
    WebFile shorter{MapContent(500000, 2)};
    shorter.ignoresIfRange = true;
    FakeDisk disk;
    QuitAfter(disk, old, 600000);
    ResumeFixture f(disk, 0);
    f.Serve(shorter);
    CHECK(disk.files.empty());
    f.client.Update(5, 0);
    CHECK_STR(f.RangeOf(f.Last()), "");
    f.Serve(shorter);
    f.CheckSaved(shorter.data);

    // A server that never stops refusing ends in the ordinary failure.
    QuitAfter(disk = FakeDisk(), old, 600000);
    ResumeFixture g(disk);
    for (int attempt = 0; attempt < 10 && g.client.Running(); ++attempt) {
        g.Complete(g.Last(), kStatusRangeNotSatisfiable);
        g.NextAttempt(2);
    }
    CHECK_EQ(g.http.requests.size(), 2u);
    CHECK(g.host.Printed("(416)"));
}

void TestWithoutValidators() {
    WebFile file{MapContent(kMapBytes)};
    // No validators; a weak ETag; a date too close to the response's own.
    for (const char* etag : {"", "W/\"v1\"", "v1"}) {
        for (const char* date : {"", "Mon, 28 Dec 2026 01:44:00 GMT", "yesterday"}) {
            file.etag = etag;
            file.lastModified = date;
            FakeDisk disk;
            ResumeFixture f(disk);
            f.Interrupt(file, 600000);
            CHECK(disk.files.empty());
            f.NextAttempt();
            CHECK_STR(f.RangeOf(f.Last()), "");
            f.Serve(file);
            f.CheckSaved(file.data);
        }
    }

    // No declared size: a cut could not be told from the end.
    file = WebFile{MapContent(kMapBytes)};
    FakeDisk disk;
    ResumeFixture f(disk);
    Answer(f.Last(), file);
    f.Last().responseHeaders.erase("Content-Length");
    f.Feed(f.Last().handle, 600000);
    f.Complete(f.Last(), kStatusOk, false, false);
    CHECK(disk.files.empty());

    // An encoded body: sizes and validators do not describe what arrives.
    FakeDisk encoded;
    ResumeFixture g(encoded);
    Answer(g.Last(), file);
    g.Last().responseHeaders["Content-Encoding"] = "gzip";
    g.Last().responseHeaders["Content-Length"] = "1234";
    const FakeRequest request = g.Last();
    g.Feed(request.handle, 600000);
    g.client.Stop();
    CHECK(encoded.files.empty());

    // A client that cannot make the range conditional asks for the whole file.
    for (const char* refused : {"If-Range", "Range"}) {
        FakeDisk kept;
        QuitAfter(kept, file, 600000);
        Fixture h;
        h.host.disk = &kept;
        h.http.refusedHeader = refused;
        h.client.Queue(kMap, kMapBytes);
        h.client.Begin();
        h.client.Update(5, 3);
        CHECK_EQ(h.http.requests.back().headers.count("Range"), 0u);
        h.http.requests.back().headers.clear();
        const int status = Answer(h.http.requests.back(), file);
        h.Complete(h.http.requests.back(), status);
        CHECK(kept.files[kMap] == file.data);
    }
}

void TestAnotherServer() {
    const WebFile file{MapContent(kMapBytes)};
    FakeDisk disk;
    QuitAfter(disk, file, 600000);
    Fixture f;
    f.host.disk = &disk;
    CHECK(f.client.SetBaseUrl("http://other.example/cstrike"));
    f.client.Queue(kMap, kMapBytes);
    f.client.Begin();
    f.client.Update(5, 3);
    CHECK_EQ(f.http.requests.back().headers.count("Range"), 0u);
    CHECK(disk.files.empty());
}

void TestBodyLength() {
    // Shorter and longer than declared, in memory and on disk. Neither is saved, and retries are limited.
    for (std::size_t declared : {std::size_t{1000}, kMapBytes}) {
        for (int difference : {-1, 1}) {
            // Without a validator each attempt starts from zero.
            const WebFile file{MapContent(declared), "", ""};
            FakeDisk disk;
            ResumeFixture f(disk, static_cast<std::uint32_t>(declared));
            for (int attempt = 0; attempt < 10 && f.client.Running(); ++attempt) {
                const int status = Answer(f.Last(), file);
                const std::size_t size = f.Last().body.size();
                f.Last().body.resize(difference < 0 ? size - 1 : size + 1);
                f.Complete(f.Last(), status);
                CHECK_EQ(disk.files.count(kMap), 0u);
                f.NextAttempt(2);
            }
            CHECK_EQ(f.http.requests.size(), 3u);
            CHECK_EQ(disk.files.count(kMap), 0u);
            CHECK(f.host.Printed(difference < 0 ? "the download ended early" : "sent more than it declared"));
            CHECK_EQ(f.host.retries, 1);
        }
    }

    // A truncated download continues from where it ended.
    const WebFile file{MapContent(kMapBytes)};
    FakeDisk disk;
    ResumeFixture f(disk);
    Answer(f.Last(), file);
    f.Last().body.resize(700000);
    f.Complete(f.Last(), kStatusOk);
    f.NextAttempt();
    CHECK_STR(f.RangeOf(f.Last()), "bytes=700000-");
    f.Serve(file);
    f.CheckSaved(file.data);

    // A continuation that sends too much spoils the file.
    QuitAfter(disk = FakeDisk(), file, 600000);
    ResumeFixture g(disk);
    const int status = Answer(g.Last(), file);
    g.Last().body += "x";
    g.Complete(g.Last(), status);
    CHECK(disk.files.empty());
}

// What the game server advertises for a map whose HTTP copy has kMapBytes.
constexpr std::uint32_t kOtherBytes = kMapBytes - 1;

void TestAdvertisedSize() {
    // In memory and on disk. The HTTP copy never gets the final name on its own, and is not requested again.
    for (std::size_t size : {std::size_t{1000}, kMapBytes}) {
        for (bool declared : {true, false}) {
            for (int difference : {-1, 1}) {
                const WebFile file{MapContent(size)};
                const std::string advertised = std::to_string(static_cast<int>(size) + difference);
                FakeDisk disk;
                ResumeFixture f(disk, static_cast<std::uint32_t>(static_cast<int>(size) + difference));
                const int status = Answer(f.Last(), file);
                if (!declared) {
                    f.Last().responseHeaders.erase("Content-Length");
                }
                f.Complete(f.Last(), status);
                // Without a declared size, nothing shows that the copy is complete.
                CHECK_EQ(disk.files.size(), declared ? 1u : 0u);
                CHECK_EQ(disk.files.count(kMapData), declared ? 1u : 0u);
                CHECK_EQ(f.http.Open(), 0);
                f.NextAttempt();
                CHECK_EQ(f.http.requests.size(), 1u);
                CHECK(f.host.Printed("HTTP download of maps/de_x.bsp failed: wrong file size (" +
                                     std::to_string(size) + " bytes, but the game server's file has " + advertised));
                CHECK(f.host.Printed("in case the game server does not send its own") == declared);
                CHECK(f.host.Printed("1 file failed and will be requested from the server."));
                CHECK_EQ(f.host.retries, 1);
                CHECK(f.client.SettleReserve(kMap) == (declared ? ReserveResult::kPlaced : ReserveResult::kNone));
                CHECK(disk.files == (declared ? std::map<std::string, std::string>{{kMap, file.data}}
                                              : std::map<std::string, std::string>{}));
            }
        }
    }

    // Zero and the largest 24-bit value are not sizes.
    for (std::uint32_t advertised : {0u, kSaturatedAdvertisedSize}) {
        const WebFile file{MapContent(kMapBytes)};
        FakeDisk fresh;
        ResumeFixture g(fresh, advertised);
        g.Serve(file);
        g.CheckSaved(file.data);
    }

    // An interrupted copy of another size continues, too.
    const WebFile file{MapContent(kMapBytes)};
    FakeDisk disk;
    QuitAfter(disk, file, 600000);
    ResumeFixture h(disk, kOtherBytes);
    CHECK_STR(h.RangeOf(h.Last()), "bytes=600000-");
    h.Serve(file);
    CHECK_EQ(disk.files.count(kMap), 0u);
    CHECK(h.client.SettleReserve(kMap) == ReserveResult::kPlaced);
    CHECK(disk.files[kMap] == file.data);
}

// A client that holds a complete map of another size than the server advertised, after the batch's own retry.
struct ReserveFixture : ResumeFixture {
    const WebFile file{MapContent(kMapBytes)};

    explicit ReserveFixture(FakeDisk& disk)
        : ResumeFixture(disk, kOtherBytes) {
        Serve(file);
        client.Update(5, 3);
        CHECK_EQ(host.retries, 1);
        // connect, then the request for the missing files.
        client.Stop();
        client.Stop();
        CHECK_EQ(disk.files.size(), 1u);
        CHECK(client.HasReserve(kMap));
    }
};

void TestReserve() {
    const std::map<std::string, std::string> empty;
    {
        // The game server refuses. It may spell the name differently.
        FakeDisk disk;
        ReserveFixture f(disk);
        CHECK(f.client.SettleReserve("maps/other.bsp") == ReserveResult::kNone);
        CHECK(f.client.SettleReserve("MAPS\\de_x.bsp") == ReserveResult::kPlaced);
        CHECK(disk.files == (std::map<std::string, std::string>{{kMap, f.file.data}}));
        CHECK(f.host.Printed("The game server did not send maps/de_x.bsp. Using the HTTP copy of another size (1000000 "
                             "bytes, but the game server's file has 999999)."));
        CHECK(!f.client.HasReserve(kMap));
        CHECK(f.client.SettleReserve(kMap) == ReserveResult::kNone);
    }
    {
        // The game server delivers. Its file is never overwritten.
        FakeDisk disk;
        ReserveFixture f(disk);
        disk.files[kMap] = "server's own";
        CHECK(f.client.SettleReserve(kMap) == ReserveResult::kNone);
        CHECK(disk.files == (std::map<std::string, std::string>{{kMap, "server's own"}}));
    }
    {
        // Another search path has it.
        FakeDisk disk;
        ReserveFixture f(disk);
        f.host.existing.push_back(kMap);
        CHECK(f.client.SettleReserve(kMap) == ReserveResult::kNone);
        CHECK(disk.files == empty);
    }
    {
        // Without a word about this file, the next batch notices.
        FakeDisk disk;
        ReserveFixture f(disk);
        disk.files[kMap] = "server's own";
        f.client.Stop();
        CHECK(!f.client.HasReserve(kMap));
        CHECK_EQ(disk.files.size(), 1u);
    }
    {
        // Connecting elsewhere drops it in the next frame, or when the other server refuses a file first.
        FakeDisk disk;
        ReserveFixture f(disk);
        f.host.server = "10.0.0.2:27015";
        f.client.Update(5, 3);
        CHECK(disk.files == empty);
        FakeDisk second;
        ReserveFixture g(second);
        g.host.server = "10.0.0.2:27015";
        CHECK(!g.client.HasReserve(kMap));
        CHECK(g.client.SettleReserve(kMap) == ReserveResult::kNone);
        CHECK(second.files == empty);
    }
    {
        FakeDisk disk;
        ReserveFixture f(disk);
        f.client.Abandon();
        CHECK(disk.files == empty);
    }
    {
        // Another program changed it.
        FakeDisk disk;
        ReserveFixture f(disk);
        disk.files[kMapData][500000] ^= 1;
        CHECK(f.client.SettleReserve(kMap) == ReserveResult::kLost);
        CHECK(f.host.judged.empty());
        CHECK(f.host.Printed("The HTTP copy of maps/de_x.bsp is lost."));
        CHECK(disk.files == empty);
    }
    {
        // The host refuses the copy, such as a map with another checksum. It never gets the final name.
        FakeDisk disk;
        ReserveFixture f(disk);
        f.host.acceptReserve = false;
        CHECK(f.client.SettleReserve(kMap) == ReserveResult::kRefused);
        CHECK_EQ(f.host.judged.size(), 1u);
        CHECK(disk.files == empty);
        CHECK(!f.client.HasReserve(kMap));
        // A file that was there already is not judged and stays.
        FakeDisk second;
        ReserveFixture g(second);
        g.host.acceptReserve = false;
        second.files[kMap] = "player's own";
        CHECK(g.client.SettleReserve(kMap) == ReserveResult::kNone);
        CHECK(g.host.judged.empty());
        CHECK(second.files == (std::map<std::string, std::string>{{kMap, "player's own"}}));
    }
    {
        // The same file in a later batch is not downloaded again, unless the game server's file changed.
        FakeDisk disk;
        ReserveFixture f(disk);
        f.client.Queue(kMap, kOtherBytes);
        f.client.Begin();
        f.client.Update(5, 3);
        CHECK_EQ(f.http.requests.size(), 1u);
        CHECK_EQ(f.host.retries, 2);
        CHECK(f.client.HasReserve(kMap));
        f.client.Queue(kMap, kMapBytes);
        f.client.Begin();
        f.client.Update(5, 3);
        CHECK_EQ(f.http.requests.size(), 2u);
        CHECK(!f.client.HasReserve(kMap));
        f.Serve(f.file);
        CHECK(disk.files == (std::map<std::string, std::string>{{kMap, f.file.data}}));
    }
    {
        // A web server that ignores the range of an earlier partial file.
        const WebFile old{MapContent(kMapBytes, 7)};
        FakeDisk disk;
        QuitAfter(disk, old, 600000);
        ResumeFixture f(disk, kOtherBytes);
        WebFile file{MapContent(kMapBytes)};
        file.rangesSupported = false;
        f.Serve(file);
        CHECK_EQ(disk.files.size(), 1u);
        CHECK(f.client.SettleReserve(kMap) == ReserveResult::kPlaced);
        CHECK(disk.files == (std::map<std::string, std::string>{{kMap, file.data}}));
    }
    // Errors, HTML pages and short bodies are never kept in reserve.
    for (int status : {kStatusOk, kStatusNotFound, kStatusUnavailable}) {
        for (std::size_t size : {std::size_t{1000}, kMapBytes}) {
            FakeDisk disk;
            ResumeFixture f(disk, 5000);
            const WebFile page{(status == kStatusOk ? "<html>" : "") + MapContent(size)};
            Answer(f.Last(), page);
            f.Complete(f.Last(), status);
            f.client.Update(5, 0);
            CHECK(!f.client.HasReserve(kMap));
            CHECK(disk.files == empty);
            CHECK(!f.host.Printed("wrong file size"));
        }
    }
}

// Two clients with one download directory write the same partial file.
void TestSharedDirectory() {
    const WebFile file{MapContent(kMapBytes)};
    FakeDisk disk;
    ResumeFixture f(disk);
    f.Partly(file, 900000);
    // The other client started later and got less far: the length is right, the content is not.
    disk.files[kMapData] = file.data.substr(0, 100000);
    f.Complete(f.Last(), kStatusOk);
    CHECK_EQ(disk.files.count(kMap), 0u);
    CHECK(disk.files.empty());
    f.client.Update(5, 3);
    CHECK_EQ(f.client.QueuedCount(), 1u);
    f.NextAttempt();
    CHECK_STR(f.RangeOf(f.Last()), "");
    f.Serve(file);
    f.CheckSaved(file.data);

    // It uses up retries.
    FakeDisk second;
    ResumeFixture g(second);
    for (int attempt = 0; attempt < 10 && g.client.Running(); ++attempt) {
        g.Partly(file, 900000);
        second.files[kMapData][5] ^= 1;
        g.Complete(g.Last(), kStatusOk);
        g.NextAttempt(2);
    }
    CHECK_EQ(g.http.requests.size(), 3u);
    CHECK(second.files.empty());
    CHECK(g.host.Printed("the downloaded data changed on disk"));
}

// Reading partial files must not hold up a frame for long.
void TestLoadCost() {
    const WebFile file{MapContent(kMapBytes)};
    const std::vector<std::string> paths = {"maps/a.bsp", "maps/b.bsp", "maps/c.bsp"};
    FakeDisk disk;
    {
        Fixture f;
        f.host.disk = &disk;
        for (const std::string& path : paths) {
            f.client.Queue(path, kMapBytes);
        }
        f.client.Begin();
        f.client.Update(5, 3);
        for (const std::string& path : paths) {
            FakeRequest& request = f.Request(path);
            Answer(request, file);
            f.Feed(request.handle, 600000);
        }
        // A lost connection continues without reading the data again.
        disk.bytesRead = 0;
        f.Complete(f.Request(paths[0]), kStatusOk, false, false);
        f.host.now += kMaxRetryDelaySeconds;
        f.client.Update(5, 3);
        CHECK_STR(f.http.requests.back().headers["Range"], "bytes=600000-");
        CHECK_EQ(disk.bytesRead, 0u);
        f.client.Stop();
        // Nor does a new batch of the same session.
        f.client.Queue(paths[1], kMapBytes);
        f.client.Begin();
        f.client.Update(5, 3);
        CHECK_STR(f.http.requests.back().headers["Range"], "bytes=600000-");
        CHECK_EQ(disk.bytesRead, 0u);
        f.client.Abandon();
    }
    // A new session reads one partial file for each frame, and starts files without one meanwhile.
    Fixture f;
    f.host.disk = &disk;
    f.client.Queue("maps/small.bsp", 4);
    for (const std::string& path : paths) {
        f.client.Queue(path, kMapBytes);
    }
    f.client.Begin();
    std::size_t requests = 1;
    for (const std::string& path : paths) {
        disk.bytesRead = 0;
        f.client.Update(5, 3);
        CHECK_EQ(f.http.requests.size(), ++requests);
        CHECK_STR(f.Request(path).headers["Range"], "bytes=600000-");
        CHECK(disk.bytesRead >= 600000 && disk.bytesRead < 600000 + kMaxInfoBytes);
    }

    // The checksum of a complete partial file is known for the byte that is asked for again.
    FakeDisk complete;
    ResumeFixture g(complete);
    g.Interrupt(file, kMapBytes);
    g.NextAttempt();
    CHECK_STR(g.RangeOf(g.Last()), "bytes=" + std::to_string(kMapBytes - 1) + "-");
    g.Serve(file);
    g.CheckSaved(file.data);
}

// Attempts that get further do not use up retries.
void TestFreeRetries() {
    constexpr std::size_t kPart = kFreeRetryBytes + 1000;
    const std::size_t size = 6 * kPart;
    const WebFile file{MapContent(size)};
    FakeDisk disk;
    ResumeFixture f(disk, static_cast<std::uint32_t>(size));
    for (int part = 1; part <= 5; ++part) {
        f.Interrupt(file, kPart);
        f.NextAttempt(0);
        CHECK_STR(f.RangeOf(f.Last()), "bytes=" + std::to_string(part * kPart) + "-");
    }
    // This one does not.
    f.Interrupt(file, kFreeRetryBytes - 1);
    f.NextAttempt(0);
    CHECK(!f.client.Running());

    // A server that changes its file each time cannot go on forever.
    FakeDisk changing;
    ResumeFixture g(changing, 0);
    int attempts = 0;
    for (; attempts < 20 && g.client.Running(); ++attempts) {
        WebFile version{MapContent(size, static_cast<unsigned>(attempts + 1))};
        version.etag = "\"" + std::to_string(attempts) + "\"";
        g.Interrupt(version, kPart);
        g.NextAttempt(1);
    }
    CHECK(attempts <= 4);
}

void TestStorageFailures() {
    const WebFile file{MapContent(kMapBytes)};
    // The disk fills up at different points, also while the state of a stopped download is written.
    for (std::size_t space : {std::size_t{0}, std::size_t{70000}, std::size_t{600000}}) {
        FakeDisk disk;
        disk.space = space;
        ResumeFixture f(disk);
        f.Serve(file);
        CHECK(disk.files.empty());
        CHECK_EQ(disk.openWriters, 0);
        f.NextAttempt();
        CHECK_EQ(f.http.requests.size(), 1u);
        CHECK(f.host.Printed("could not write the file"));
    }
    FakeDisk full;
    ResumeFixture stopped(full);
    stopped.Partly(file, 600000);
    full.space = 10;
    stopped.client.Stop();
    CHECK(full.files.empty());

    for (std::size_t size : {std::size_t{1000}, kMapBytes}) {
        FakeDisk disk;
        ResumeFixture f(disk, 0);
        f.host.failRename = true;
        f.Serve(WebFile{MapContent(size)});
        CHECK(disk.files.empty());
        f.client.Update(5, 3);
        CHECK(f.host.Printed("could not write the file"));
        CHECK_EQ(f.host.retries, 1);
    }

    // The partial file cannot be opened: the download starts again from zero.
    FakeDisk disk;
    QuitAfter(disk, file, 600000);
    ResumeFixture f(disk);
    f.host.failWrites = true;
    const int status = Answer(f.Last(), file);
    f.Complete(f.Last(), status);
    f.host.failWrites = false;
    f.client.Update(5, 0);
    CHECK_STR(f.RangeOf(f.Last()), "");
    f.Serve(file);
    f.CheckSaved(file.data);
}

void TestDamagedPartials() {
    const WebFile file{MapContent(kMapBytes)};
    FakeDisk good;
    QuitAfter(good, file, 600000);

    const auto rejects = [&file](const FakeDisk& damaged) {
        FakeDisk disk = damaged;
        ResumeFixture f(disk);
        CHECK_STR(f.RangeOf(f.Last()), "");
        f.Serve(file);
        f.CheckSaved(file.data);
    };
    for (std::size_t position : {std::size_t{0}, std::size_t{300000}, std::size_t{599999}}) {
        FakeDisk disk = good;
        disk.files[kMapData][position] ^= 1;
        rejects(disk);
    }
    // Shorter than recorded, longer than the file, and missing.
    FakeDisk disk = good;
    disk.files[kMapData].resize(599999);
    rejects(disk);
    disk = good;
    disk.files[kMapData].resize(kMapBytes + 1);
    rejects(disk);
    disk = good;
    disk.files.erase(kMapData);
    rejects(disk);
    // Damaged info: cut anywhere, changed, oversized or empty.
    const std::string info = good.files[kMapInfo];
    for (std::size_t size = 0; size < info.size(); ++size) {
        CHECK(!ParsePartialInfo(info.substr(0, size)).has_value());
        std::string changed = info;
        changed[size] ^= 1;
        CHECK(!ParsePartialInfo(changed).has_value());
    }
    for (const std::string& text : {std::string(), info.substr(0, info.size() / 2), info + info,
                                    std::string(kMaxInfoBytes + 1, 'x')}) {
        disk = good;
        disk.files[kMapInfo] = text;
        rejects(disk);
    }
}

// Error answers leave a partial file alone when they say nothing about the file, and never end up in it.
void TestErrorsKeepPartial() {
    const WebFile file{MapContent(kMapBytes)};
    FakeDisk disk;
    QuitAfter(disk, file, 600000);
    ResumeFixture f(disk);
    f.Last().body = "<html>busy</html>";
    f.Last().responseHeaders["ETag"] = "\"error\"";
    f.Complete(f.Last(), kStatusUnavailable);
    f.NextAttempt();
    CHECK_STR(f.RangeOf(f.Last()), "bytes=600000-");
    // An error page cut short.
    f.Last().body = "<html>busy</html>";
    f.Feed(f.Last().handle, 5);
    f.Complete(f.Last(), kStatusUnavailable, false, false);
    f.NextAttempt();
    CHECK_STR(f.RangeOf(f.Last()), "bytes=600000-");
    // Pages too large for memory: with the size of the file, other sizes, no size, and HTML.
    for (std::size_t size : {kMapBytes, kMapBytes / 2, kMapBytes * 2}) {
        for (bool declared : {true, false}) {
            for (const char* start : {"", "<html>"}) {
                const std::string page = start + std::string(size, 'e');
                for (bool cut : {false, true}) {
                    Answer(f.Last(), WebFile{page, "\"error\"", ""});
                    f.Last().responseHeaders.erase("Content-Range");
                    f.Last().body = page;
                    if (declared) {
                        f.Last().responseHeaders["Content-Length"] = std::to_string(page.size());
                    } else {
                        f.Last().responseHeaders.erase("Content-Length");
                    }
                    f.Feed(f.Last().handle, page.size() / 2);
                    f.Complete(f.Last(), kStatusUnavailable, !cut, false);
                    CHECK_EQ(disk.files.size(), 2u);
                    CHECK_EQ(f.client.QueuedCount(), 1u);
                    f.NextAttempt(100);
                    CHECK_STR(f.RangeOf(f.Last()), "bytes=600000-");
                }
            }
        }
    }
    CHECK(f.host.printed.empty());
    f.Serve(file);
    f.CheckSaved(file.data);

    // The same pages without an earlier partial file.
    for (std::size_t size : {kMapBytes, kMapBytes / 2, kMapBytes * 2}) {
        FakeDisk fresh;
        ResumeFixture g(fresh);
        Answer(g.Last(), WebFile{std::string(size, 'e')});
        g.Complete(g.Last(), kStatusUnavailable);
        CHECK(fresh.files.empty());
        CHECK_EQ(g.client.QueuedCount(), 1u);
        g.NextAttempt();
        g.Serve(file);
        g.CheckSaved(file.data);
    }

    // A stopped download that would have replaced a partial file may have been an error page.
    QuitAfter(disk = FakeDisk(), file, 600000);
    WebFile whole = file;
    whole.rangesSupported = false;
    {
        ResumeFixture g(disk);
        g.Partly(whole, 800000);
        CHECK_EQ(disk.files.count(kMapReplacement), 1u);
        g.client.Stop();
        CHECK_EQ(disk.files.size(), 2u);
        CHECK_EQ(disk.files[kMapData].size(), 600000u);
    }
    // One that was cut off was the file.
    {
        ResumeFixture g(disk);
        g.Interrupt(whole, 800000);
        CHECK_EQ(disk.files.size(), 2u);
        CHECK_EQ(disk.files[kMapData].size(), 800000u);
        g.NextAttempt();
        CHECK_STR(g.RangeOf(g.Last()), "bytes=800000-");
        g.Serve(file);
        g.CheckSaved(file.data);
    }

    // Other errors keep it, too. It goes when the game server delivers the file.
    QuitAfter(disk = FakeDisk(), file, 600000);
    ResumeFixture g(disk);
    g.Complete(g.Last(), kStatusNotFound);
    CHECK_EQ(disk.files.size(), 2u);
    disk.files[kMap] = file.data;
    g.client.Stop();
    CHECK_EQ(disk.files.size(), 1u);

    // An HTML page of any size is refused.
    FakeDisk html;
    ResumeFixture h(html);
    WebFile page{"<!DOCTYPE html>" + std::string(kMapBytes - 15, ' ')};
    h.Serve(page);
    CHECK(html.files.empty());
    CHECK(h.host.Printed("server returned an HTML page"));
}

// A body that cannot be the file is not received to its end just to learn the status.
void TestEndlessBody() {
    const WebFile file{MapContent(kMapBytes)};
    constexpr std::size_t kEndless = 40 * kBytesPerMegabyte;
    for (bool html : {true, false}) {
        for (bool kept : {true, false}) {
            FakeDisk disk;
            if (kept) {
                QuitAfter(disk, file, 600000);
            }
            const std::map<std::string, std::string> before = disk.files;
            ResumeFixture f(disk);
            f.Last().responseHeaders.clear();
            f.Last().body = (html ? "<html>" : "") + std::string(kEndless, 'e');
            f.Feed(f.Last().handle, kEndless);
            // Without the markup, the first bytes over the advertised size show it.
            const std::size_t wrongFrom = html ? kMaxHeldBodyBytes : kMapBytes;
            CHECK(f.Last().delivered > wrongFrom + kMaxSkippedBytes);
            CHECK(f.Last().delivered <= wrongFrom + kMaxSkippedBytes + 3 * kSteamChunkBytes);
            CHECK_EQ(f.http.Open(), 0);
            f.client.Update(5, 3);
            CHECK(!f.client.Running());
            CHECK(f.host.Printed(html ? "server returned an HTML page" : "wrong file size (over "));
            CHECK(!f.client.HasReserve(kMap));
            // The status is unknown, so this says nothing about an earlier partial file.
            CHECK(disk.files == before);
        }
    }

    // A shorter one ends with its status.
    FakeDisk disk;
    ResumeFixture f(disk);
    f.Last().body = "<html>" + std::string(kMaxSkippedBytes / 2, 'e');
    f.Complete(f.Last(), kStatusUnavailable);
    CHECK_EQ(f.client.QueuedCount(), 1u);
    f.NextAttempt();
    f.Serve(file);
    f.CheckSaved(file.data);
}

// A crash during a download that would have replaced a partial file leaves three files.
void TestCrashedReplacement() {
    const WebFile file{MapContent(kMapBytes)};
    WebFile whole = file;
    whole.rangesSupported = false;
    FakeDisk crashed;
    {
        FakeDisk disk;
        QuitAfter(disk, file, 600000);
        ResumeFixture f(disk);
        f.Partly(whole, 800000);
        crashed.files = disk.files;
        CHECK_EQ(crashed.files.size(), 3u);
    }
    {
        // The next session continues the partial file.
        FakeDisk disk = crashed;
        ResumeFixture f(disk);
        CHECK_EQ(disk.files.count(kMapReplacement), 0u);
        f.Serve(file);
        f.CheckSaved(file.data);
    }
    {
        // Or replaces it.
        FakeDisk disk = crashed;
        ResumeFixture f(disk);
        f.Serve(whole);
        f.CheckSaved(file.data);
    }
    {
        // Or cannot use it.
        FakeDisk disk = crashed;
        disk.files[kMapData][0] ^= 1;
        ResumeFixture f(disk);
        CHECK(disk.files.empty());
    }
    {
        // The crash came before the replacement took the partial file's name.
        FakeDisk disk = crashed;
        disk.files.erase(kMapData);
        ResumeFixture f(disk);
        CHECK(disk.files.empty());
    }
    for (bool sameVersion : {true, false}) {
        // The crash came right after that. The info file is still the old one, and the same bytes can be continued.
        FakeDisk disk;
        QuitAfter(disk, sameVersion ? file : WebFile{MapContent(kMapBytes, 7)}, 600000);
        {
            FakeDisk running = disk;
            ResumeFixture f(running);
            f.host.onRename = [&disk, &running] { disk.files = running.files; };
            f.Interrupt(whole, 800000);
        }
        CHECK_EQ(disk.files.count(kMapReplacement), 0u);
        CHECK_EQ(disk.files[kMapData].size(), 800000u);
        ResumeFixture f(disk);
        CHECK_STR(f.RangeOf(f.Last()), sameVersion ? "bytes=600000-" : "");
        CHECK(disk.files.empty() == !sameVersion);
        f.Serve(file);
        f.CheckSaved(file.data);
    }
    // The game server delivered the file.
    FakeDisk disk = crashed;
    FakeHost host;
    host.disk = &disk;
    RemovePartial(host, kMap);
    CHECK(disk.files.empty());
}

// The game server delivers a file whose HTTP download failed. Its partial file is then in the way.
void TestObsoletePartial() {
    const WebFile file{MapContent(kMapBytes)};
    FakeDisk disk;
    ResumeFixture f(disk);
    f.Interrupt(file, 600000);
    f.client.Update(5, 0);
    f.host.now += kMaxRetryDelaySeconds;
    f.client.Update(5, 0);
    f.FailIo(f.Last());
    f.client.Update(5, 0);
    CHECK(!f.client.Running());
    // Still useful should the player come back before that.
    f.client.Stop();
    CHECK_EQ(disk.files.count(kMapData), 1u);
    CHECK_EQ(disk.files.count(kMapInfo), 1u);
    disk.files[kMap] = file.data;
    f.client.Stop();
    CHECK_EQ(disk.files.size(), 1u);
}

void TestSteamHttpLostKeepsPartial() {
    const WebFile file{MapContent(kMapBytes)};
    FakeDisk disk;
    ResumeFixture f(disk);
    f.Partly(file, 600000);
    f.host.http = nullptr;
    f.client.Update(5, 3);
    CHECK(!f.client.Running());
    CHECK_EQ(disk.openWriters, 0);
    ResumeFixture g(disk);
    CHECK_STR(g.RangeOf(g.Last()), "bytes=600000-");
}

// Resumed bytes are done, but were not transferred.
void TestResumedProgress() {
    const WebFile file{MapContent(kMapBytes)};
    FakeDisk disk;
    QuitAfter(disk, file, 600000);
    ResumeFixture f(disk);
    CHECK_EQ(f.host.statuses.back().doneBytes, 600000u);
    CHECK_EQ(f.host.statuses.back().totalBytes, 1000000u);
    CHECK(f.host.secondaryFraction == 0.6f);
    const auto update = [&f](double now) {
        f.host.now = now;
        f.client.Update(5, 3);
        return f.host.statuses.back();
    };
    StatusValues status = update(1.0);
    CHECK(status.bytesPerSecond == 0.0);
    CHECK(!status.etaSeconds.has_value());
    f.Partly(file, 100000);
    status = update(2.0);
    CHECK_EQ(status.doneBytes, 700000u);
    CHECK_EQ(status.primaryPoint, 700);
    CHECK(status.bytesPerSecond == 50000.0);
    CHECK(status.etaSeconds.value_or(0.0) == 6.0);
    CHECK(f.host.secondaryFraction == 0.7f);

    // They stay done while the file waits for its retry.
    f.Complete(f.Last(), kStatusPartialContent, false, false);
    status = update(2.5);
    CHECK_EQ(f.http.Open(), 0);
    CHECK_EQ(status.doneBytes, 700000u);
    status = update(40.0);
    CHECK_EQ(f.http.Open(), 1);
    CHECK_EQ(status.doneBytes, 700000u);

    // The server sends everything again: what was on disk is not done any more.
    WebFile changed = file;
    changed.rangesSupported = false;
    f.Partly(changed, 2 * kSteamChunkBytes);
    status = update(41.0);
    CHECK_EQ(status.doneBytes, 2 * kSteamChunkBytes);
    CHECK_EQ(status.totalBytes, 1000000u);
    f.Complete(f.Last(), kStatusOk);
    f.client.Update(5, 3);
    CHECK(f.host.Printed("HTTP downloads: 1 file, 1.0 MB"));

    // The real size of a file over 16 MiB replaces the advertised limit.
    FakeDisk large;
    ResumeFixture g(large, kSaturatedAdvertisedSize);
    const WebFile big{std::string(20 * kBytesPerMegabyte, 'b')};
    g.Partly(big, 5 * kBytesPerMegabyte);
    g.host.now = 1.0;
    g.client.Update(5, 3);
    CHECK_EQ(g.host.statuses.back().totalBytes, 20 * kBytesPerMegabyte);
    CHECK_EQ(g.host.statuses.back().primaryPoint, 250);
}

void TestSmallFilesCostOneRequest() {
    FakeDisk disk;
    ResumeFixture f(disk, 1000);
    f.Serve(WebFile{MapContent(1000)});
    f.CheckSaved(MapContent(1000));
    CHECK_EQ(f.http.requests.size(), 1u);
    // No info file was written.
    CHECK_EQ(f.host.created, 1);
}

// Two names of one file would write the same partial file.
void TestSameFileTwice() {
    Fixture f;
    f.client.Queue("sound/A.wav", 4);
    f.client.Queue("sound\\a.wav", 4);
    f.client.Queue("sound/b.wav", 4);
    f.client.Begin();
    f.client.Update(5, 3);
    CHECK_EQ(f.http.requests.size(), 2u);
    f.Succeed("sound/A.wav", "RIFF");
    f.client.Update(5, 3);
    CHECK_EQ(f.http.requests.size(), 3u);

    // All fail without Steam HTTP.
    f.host.http = nullptr;
    f.client.Update(5, 3);
    CHECK(!f.client.Running());
}

void TestForeignData() {
    Fixture f;
    f.client.Queue("maps/a.bsp", 4);
    f.client.Begin();
    f.client.Update(5, 3);
    FakeRequest& request = f.http.requests.back();
    request.body = "data";
    HTTPRequestDataReceived_t data{};
    data.m_hRequest = request.handle + 1;
    data.m_ulContextValue = request.context;
    data.m_cBytesReceived = 4;
    f.client.OnDataReceived(data);
    data.m_hRequest = request.handle;
    data.m_ulContextValue = request.context + 1;
    f.client.OnDataReceived(data);
    CHECK_EQ(f.http.Open(), 1);
    f.Complete(request, kStatusOk);
    CHECK_STR(f.host.disk->files["maps/a.bsp"], "data");

    // A gap in the data ends the request.
    Fixture g;
    g.client.Queue("maps/a.bsp", 4);
    g.client.Begin();
    g.client.Update(5, 3);
    data.m_hRequest = g.http.requests.back().handle;
    data.m_ulContextValue = g.http.requests.back().context;
    data.m_cOffset = 2;
    data.m_cBytesReceived = 2;
    g.client.OnDataReceived(data);
    CHECK_EQ(g.http.Open(), 0);
    CHECK(g.host.disk->files.empty());
    CHECK_EQ(g.client.QueuedCount(), 1u);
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
    TestAbandonIsQuiet();
    TestFailedFileLeavesTotal();
    TestStopBeforeBegin();
    TestWithoutSteamHttp();
    TestSteamHttpLostMidBatch();
    TestCreateAndSendFailures();
    TestUnsafeAndBaseUrl();
    TestProgressAndStatus();
    TestResumeInSession();
    TestSmallStartIsNotKept();
    TestResumeInNewSession();
    TestCrash();
    TestCompletePartial();
    TestServerIgnoresRange();
    TestChangedFile();
    TestWrongRanges();
    TestRangeNotSatisfiable();
    TestWithoutValidators();
    TestAnotherServer();
    TestBodyLength();
    TestAdvertisedSize();
    TestReserve();
    TestSharedDirectory();
    TestLoadCost();
    TestFreeRetries();
    TestStorageFailures();
    TestDamagedPartials();
    TestErrorsKeepPartial();
    TestEndlessBody();
    TestCrashedReplacement();
    TestObsoletePartial();
    TestSteamHttpLostKeepsPartial();
    TestResumedProgress();
    TestSmallFilesCostOneRequest();
    TestSameFileTwice();
    TestForeignData();
    return FinishTests("client");
}
