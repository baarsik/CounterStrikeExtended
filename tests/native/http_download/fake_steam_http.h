#pragma once

// Scripted ISteamHTTP and HttpDownloadHost fakes. Nothing here opens a socket or loads Steam. The streaming behavior
// is what Steam showed against a local server: chunks of up to 64 KiB in order, headers readable from the first chunk
// on, a body size of zero on completion, and an unsuccessful completion with the status code after a lost connection.

#include "engine/http_download_steam.h"

#include <algorithm>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>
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
    // Body bytes handed to the client so far, and the chunk of the current callback.
    std::size_t delivered = 0;
    std::size_t chunk = 0;
};

class FakeSteamHttp : public ISteamHTTP {
public:
    std::vector<FakeRequest> requests;
    std::vector<HTTPRequestHandle> released;
    HTTPRequestHandle nextHandle = 100;
    SteamAPICall_t nextCall = 5000;
    bool failCreate = false;
    bool failSend = false;
    // Refuses to set this request header.
    std::string refusedHeader;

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
        if (request == nullptr || name == refusedHeader) {
            return false;
        }
        request->headers[name] = value;
        return true;
    }

    bool SetHTTPRequestGetOrPostParameter(HTTPRequestHandle, const char*, const char*) override {
        return false;
    }

    // The client streams every response.
    bool SendHTTPRequest(HTTPRequestHandle, SteamAPICall_t*) override {
        return false;
    }

    bool SendHTTPRequestAndStreamResponse(HTTPRequestHandle handle, SteamAPICall_t* call) override {
        FakeRequest* request = Find(handle);
        if (failSend || request == nullptr || call == nullptr) {
            return false;
        }
        request->sent = true;
        request->call = nextCall++;
        *call = request->call;
        return true;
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

    bool GetHTTPResponseBodySize(HTTPRequestHandle, uint32*) override {
        return false;
    }

    bool GetHTTPResponseBodyData(HTTPRequestHandle, uint8*, uint32) override {
        return false;
    }

    bool GetHTTPStreamingResponseBodyData(HTTPRequestHandle handle, uint32 offset, uint8* buffer,
                                          uint32 size) override {
        FakeRequest* request = Find(handle);
        if (request == nullptr || request->releases != 0 || offset != request->delivered || size != request->chunk) {
            return false;
        }
        std::memcpy(buffer, request->body.data() + offset, size);
        return true;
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

    bool GetHTTPDownloadProgressPct(HTTPRequestHandle, float*) override {
        return false;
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

class FakeReader : public http_download::DownloadReader {
public:
    FakeReader(std::string content, std::size_t& bytesRead)
        : m_content(std::move(content)), m_bytesRead(bytesRead) {
    }

    std::uint64_t Size() const override {
        return m_content.size();
    }

    std::size_t Read(std::uint8_t* buffer, std::size_t size) override {
        const std::size_t count = std::min(size, m_content.size() - m_position);
        std::memcpy(buffer, m_content.data() + m_position, count);
        m_position += count;
        m_bytesRead += count;
        return count;
    }

private:
    std::string m_content;
    std::size_t& m_bytesRead;
    std::size_t m_position = 0;
};

// The disk of FakeHost. It outlives a host, which stands for quitting and starting the game.
struct FakeDisk {
    std::map<std::string, std::string> files;
    // Bytes that still fit.
    std::size_t space = static_cast<std::size_t>(-1);
    int openWriters = 0;
    std::size_t bytesRead = 0;
};

class FakeWriter : public http_download::DownloadWriter {
public:
    FakeWriter(FakeDisk& disk, std::string path, std::size_t offset)
        : m_disk(disk), m_path(std::move(path)), m_position(offset) {
        ++m_disk.openWriters;
    }

    ~FakeWriter() override {
        --m_disk.openWriters;
    }

    // Like a full disk, writes what fits.
    bool Write(const std::uint8_t* data, std::size_t size) override {
        const std::size_t count = std::min(size, m_disk.space);
        m_disk.space -= count;
        std::string& content = m_disk.files[m_path];
        if (content.size() < m_position + count) {
            content.resize(m_position + count);
        }
        std::memcpy(content.data() + m_position, data, count);
        m_position += count;
        m_failed = m_failed || count != size;
        return count == size;
    }

    bool Flush() override {
        return !m_failed;
    }

private:
    FakeDisk& m_disk;
    std::string m_path;
    std::size_t m_position;
    bool m_failed = false;
};

class FakeHost : public http_download::HttpDownloadHost {
public:
    FakeSteamHttp* http = nullptr;
    FakeDisk ownDisk;
    FakeDisk* disk = &ownDisk;
    std::vector<std::string> existing;
    int created = 0;
    std::vector<std::string> printed;
    std::vector<std::string> devPrinted;
    std::vector<SteamAPICall_t> tracked;
    std::vector<SteamAPICall_t> untracked;
    std::vector<int> points;
    std::vector<http_download::StatusValues> statuses;
    std::string progressLabel;
    std::string server = "10.0.0.1:27015";
    int progressPoints = 0;
    int starts = 0;
    int stops = 0;
    int retries = 0;
    float secondaryFraction = -1.0f;
    std::string secondaryText;
    double now = 0.0;
    std::int64_t unixTime = 0;
    bool failWrites = false;
    bool failRename = false;
    bool acceptReserve = true;
    std::function<void()> onRename;
    // Files that AcceptReserve was asked about.
    std::vector<std::string> judged;

    ISteamHTTP* Http() override {
        return http;
    }

    bool FileExists(const std::string& gamePath) override {
        return disk->files.count(gamePath) != 0 ||
               std::find(existing.begin(), existing.end(), gamePath) != existing.end();
    }

    std::unique_ptr<http_download::DownloadReader> OpenForReading(const std::string& path) override {
        if (disk->files.count(path) == 0) {
            return nullptr;
        }
        return std::make_unique<FakeReader>(disk->files[path], disk->bytesRead);
    }

    std::unique_ptr<http_download::DownloadWriter> CreateForWriting(const std::string& path) override {
        if (failWrites) {
            return nullptr;
        }
        ++created;
        disk->files[path].clear();
        return std::make_unique<FakeWriter>(*disk, path, 0);
    }

    std::unique_ptr<http_download::DownloadWriter> OpenForWritingAt(const std::string& path,
                                                                    std::uint64_t offset) override {
        if (failWrites || disk->files.count(path) == 0 || disk->files[path].size() < offset) {
            return nullptr;
        }
        return std::make_unique<FakeWriter>(*disk, path, static_cast<std::size_t>(offset));
    }

    void RemoveDownload(const std::string& path) override {
        disk->files.erase(path);
    }

    bool PlaceDownload(const std::string& partialPath, const std::string& gamePath, std::uint64_t size) override {
        // Windows cannot rename an open file.
        if (failRename || disk->openWriters != 0 || disk->files.count(partialPath) == 0 ||
            disk->files[partialPath].size() != size) {
            return false;
        }
        disk->files[gamePath] = std::move(disk->files[partialPath]);
        disk->files.erase(partialPath);
        if (onRename) {
            onRename();
        }
        return true;
    }

    bool IsSafePath(const std::string& gamePath) override {
        return gamePath.find("..") == std::string::npos && gamePath.find(".exe") == std::string::npos;
    }

    std::string ServerName() override {
        return server;
    }

    bool AcceptReserve(const std::string& gamePath, const std::string& dataPath) override {
        judged.push_back(gamePath);
        return acceptReserve && disk->files.count(dataPath) != 0 && disk->files.count(gamePath) == 0;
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

    bool Untracked(SteamAPICall_t call) const {
        return std::find(untracked.begin(), untracked.end(), call) != untracked.end();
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
