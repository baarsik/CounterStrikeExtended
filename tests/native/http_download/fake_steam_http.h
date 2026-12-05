#pragma once

// Scripted ISteamHTTP and HttpDownloadHost fakes. Nothing here opens a socket or loads Steam.

#include "engine/http_download_steam.h"

#include <algorithm>
#include <cstring>
#include <map>
#include <string>
#include <vector>

struct FakeRequest {
    HTTPRequestHandle handle = INVALID_HTTPREQUEST_HANDLE;
    std::string url;
    std::map<std::string, std::string> headers;
    uint64 context = 0;
    uint32 timeout = 0;
    SteamAPICall_t call = 0;
    bool sent = false;
    int releases = 0;

    // Scripted response.
    std::string body;
    std::map<std::string, std::string> responseHeaders;
    float progress = 0.0f;
};

class FakeSteamHttp : public ISteamHTTP {
public:
    std::vector<FakeRequest> requests;
    std::vector<HTTPRequestHandle> released;
    HTTPRequestHandle nextHandle = 100;
    SteamAPICall_t nextCall = 5000;
    bool failCreate = false;
    bool failSend = false;

    FakeRequest* Find(HTTPRequestHandle handle) {
        for (FakeRequest& request : requests) {
            if (request.handle == handle) {
                return &request;
            }
        }
        return nullptr;
    }

    FakeRequest* FindUrl(const std::string& suffix) {
        for (FakeRequest& request : requests) {
            if (request.url.size() >= suffix.size() &&
                request.url.compare(request.url.size() - suffix.size(), suffix.size(), suffix) == 0) {
                return &request;
            }
        }
        return nullptr;
    }

    // Requests created and not yet released.
    int Open() const {
        int open = 0;
        for (const FakeRequest& request : requests) {
            if (request.releases == 0) {
                ++open;
            }
        }
        return open;
    }

    int ReleasesOf(HTTPRequestHandle handle) const {
        return static_cast<int>(std::count(released.begin(), released.end(), handle));
    }

    HTTPRequestHandle CreateHTTPRequest(EHTTPMethod method, const char* url) override {
        if (failCreate || method != k_EHTTPMethodGET) {
            return INVALID_HTTPREQUEST_HANDLE;
        }
        FakeRequest request;
        request.handle = nextHandle++;
        request.url = url;
        requests.push_back(request);
        return request.handle;
    }

    bool SetHTTPRequestContextValue(HTTPRequestHandle handle, uint64 value) override {
        FakeRequest* request = Find(handle);
        if (request == nullptr) {
            return false;
        }
        request->context = value;
        return true;
    }

    bool SetHTTPRequestNetworkActivityTimeout(HTTPRequestHandle handle, uint32 seconds) override {
        FakeRequest* request = Find(handle);
        if (request == nullptr) {
            return false;
        }
        request->timeout = seconds;
        return true;
    }

    bool SetHTTPRequestHeaderValue(HTTPRequestHandle handle, const char* name, const char* value) override {
        FakeRequest* request = Find(handle);
        if (request == nullptr) {
            return false;
        }
        request->headers[name] = value;
        return true;
    }

    bool SetHTTPRequestGetOrPostParameter(HTTPRequestHandle, const char*, const char*) override {
        return false;
    }

    bool SendHTTPRequest(HTTPRequestHandle handle, SteamAPICall_t* call) override {
        FakeRequest* request = Find(handle);
        if (failSend || request == nullptr || call == nullptr) {
            return false;
        }
        request->sent = true;
        request->call = nextCall++;
        *call = request->call;
        return true;
    }

    bool SendHTTPRequestAndStreamResponse(HTTPRequestHandle, SteamAPICall_t*) override {
        return false;
    }

    bool DeferHTTPRequest(HTTPRequestHandle) override {
        return false;
    }

    bool PrioritizeHTTPRequest(HTTPRequestHandle) override {
        return false;
    }

    // Like Steam, the size includes the terminating null.
    bool GetHTTPResponseHeaderSize(HTTPRequestHandle handle, const char* name, uint32* size) override {
        FakeRequest* request = Find(handle);
        if (request == nullptr || size == nullptr || request->responseHeaders.count(name) == 0) {
            return false;
        }
        *size = static_cast<uint32>(request->responseHeaders[name].size() + 1);
        return true;
    }

    bool GetHTTPResponseHeaderValue(HTTPRequestHandle handle, const char* name, uint8* buffer,
                                    uint32 size) override {
        uint32 needed = 0;
        if (!GetHTTPResponseHeaderSize(handle, name, &needed) || size < needed) {
            return false;
        }
        std::memcpy(buffer, Find(handle)->responseHeaders[name].c_str(), needed);
        return true;
    }

    bool GetHTTPResponseBodySize(HTTPRequestHandle handle, uint32* size) override {
        FakeRequest* request = Find(handle);
        if (request == nullptr || size == nullptr) {
            return false;
        }
        *size = static_cast<uint32>(request->body.size());
        return true;
    }

    bool GetHTTPResponseBodyData(HTTPRequestHandle handle, uint8* buffer, uint32 size) override {
        FakeRequest* request = Find(handle);
        if (request == nullptr || size != request->body.size()) {
            return false;
        }
        std::memcpy(buffer, request->body.data(), size);
        return true;
    }

    bool GetHTTPStreamingResponseBodyData(HTTPRequestHandle, uint32, uint8*, uint32) override {
        return false;
    }

    bool ReleaseHTTPRequest(HTTPRequestHandle handle) override {
        released.push_back(handle);
        FakeRequest* request = Find(handle);
        if (request == nullptr) {
            return false;
        }
        ++request->releases;
        return request->releases == 1;
    }

    bool GetHTTPDownloadProgressPct(HTTPRequestHandle handle, float* percent) override {
        FakeRequest* request = Find(handle);
        if (request == nullptr || percent == nullptr) {
            return false;
        }
        *percent = request->progress;
        return true;
    }

    bool SetHTTPRequestRawPostBody(HTTPRequestHandle, const char*, uint8*, uint32) override {
        return false;
    }

    HTTPCookieContainerHandle CreateCookieContainer(bool) override {
        return INVALID_HTTPCOOKIE_HANDLE;
    }

    bool ReleaseCookieContainer(HTTPCookieContainerHandle) override {
        return false;
    }

    bool SetCookie(HTTPCookieContainerHandle, const char*, const char*, const char*) override {
        return false;
    }

    bool SetHTTPRequestCookieContainer(HTTPRequestHandle, HTTPCookieContainerHandle) override {
        return false;
    }

    bool SetHTTPRequestUserAgentInfo(HTTPRequestHandle, const char*) override {
        return false;
    }

    bool SetHTTPRequestRequiresVerifiedCertificate(HTTPRequestHandle, bool) override {
        return false;
    }

    bool SetHTTPRequestAbsoluteTimeoutMS(HTTPRequestHandle, uint32) override {
        return false;
    }

    bool GetHTTPRequestWasTimedOut(HTTPRequestHandle, bool*) override {
        return false;
    }
};

class FakeHost : public http_download::HttpDownloadHost {
public:
    FakeSteamHttp* http = nullptr;
    std::map<std::string, std::string> files;
    std::vector<std::string> existing;
    std::vector<std::string> removed;
    std::vector<std::string> printed;
    std::vector<std::string> devPrinted;
    std::vector<SteamAPICall_t> tracked;
    std::vector<SteamAPICall_t> untracked;
    std::vector<int> points;
    std::vector<http_download::StatusValues> statuses;
    std::string progressLabel;
    int progressPoints = 0;
    int starts = 0;
    int stops = 0;
    int retries = 0;
    float secondaryFraction = -1.0f;
    std::string secondaryText;
    double now = 0.0;
    std::int64_t unixTime = 0;
    bool failWrites = false;

    ISteamHTTP* Http() override {
        return http;
    }

    bool FileExists(const std::string& gamePath) override {
        return files.count(gamePath) != 0 ||
               std::find(existing.begin(), existing.end(), gamePath) != existing.end();
    }

    bool SaveFile(const std::string& gamePath, const std::uint8_t* data, std::uint32_t size) override {
        if (failWrites) {
            removed.push_back(gamePath);
            return false;
        }
        files[gamePath] = std::string(reinterpret_cast<const char*>(data), size);
        return true;
    }

    bool IsSafePath(const std::string& gamePath) override {
        return gamePath.find("..") == std::string::npos && gamePath.find(".exe") == std::string::npos;
    }

    void Print(const std::string& line) override {
        printed.push_back(line);
    }

    void DevPrint(const std::string& line) override {
        devPrinted.push_back(line);
    }

    void StartProgress(const std::string& label, int pointCount) override {
        ++starts;
        progressLabel = label;
        progressPoints = pointCount;
    }

    void ContinueProgress(int point) override {
        points.push_back(point);
    }

    void SetStatus(const http_download::StatusValues& status) override {
        statuses.push_back(status);
    }

    void SetSecondary(float fraction, const std::string& text) override {
        secondaryFraction = fraction;
        secondaryText = text;
    }

    void StopProgress() override {
        ++stops;
    }

    void IssueRetry() override {
        ++retries;
    }

    double Now() override {
        return now;
    }

    std::int64_t UnixTime() override {
        return unixTime;
    }

    void TrackCall(SteamAPICall_t call) override {
        tracked.push_back(call);
    }

    void UntrackCall(SteamAPICall_t call) override {
        untracked.push_back(call);
    }

    bool Printed(const std::string& fragment) const {
        for (const std::string& line : printed) {
            if (line.find(fragment) != std::string::npos) {
                return true;
            }
        }
        return false;
    }
};
