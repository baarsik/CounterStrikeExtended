#pragma once

// Partial HTTP downloads on disk, without Steam or engine dependencies.
//
// A body too large to hold in memory is written to "<path>.http.part" beside the final file. When a transfer is
// interrupted, "<path>.http.info" records which version of the file the bytes belong to, how many there are and
// their checksum. A body that does not continue an existing partial file goes to "<path>.http.new" until the response
// proves to be the file. Only a complete body whose bytes on disk have the expected checksum is renamed to the final
// path: two clients that share a download directory write the same names. All three names contain a second dot, which
// IsSafeFileToDownload refuses, so a server can neither request nor supply them.

#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace http_download {

constexpr std::string_view kPartialDataSuffix = ".http.part";
constexpr std::string_view kPartialInfoSuffix = ".http.info";
constexpr std::string_view kReplacementSuffix = ".http.new";

// The engine's file functions take signed 32-bit sizes and offsets.
constexpr std::uint64_t kMaxFileBytes = static_cast<std::uint64_t>((std::numeric_limits<std::int32_t>::max)());

// The info file is written at least this often, which bounds what a crash loses.
constexpr std::uint64_t kCheckpointBytes = 4 * 1024 * 1024;

// Larger info files are not read.
constexpr std::size_t kMaxInfoBytes = 8192;

// The CRC-32 of ISO 3309, used only to notice damaged partial files.
class Checksum {
public:
    void Add(const std::uint8_t* data, std::size_t size);
    std::uint32_t Value() const;

private:
    std::uint32_t m_state = 0xFFFFFFFFu;
};

struct ContentRange {
    std::uint64_t first = 0;
    std::uint64_t last = 0;
    std::uint64_t total = 0;
};

// Accepts only "bytes first-last/total" with first <= last < total. An unknown total ("*") is rejected.
std::optional<ContentRange> ParseContentRange(std::string_view text);

std::optional<std::uint64_t> ParseContentLength(std::string_view text);

// Response headers that identify a file version. A header the response lacks is empty.
struct VersionHeaders {
    std::string etag;
    std::string lastModified;
    std::string date;
};

// The value for If-Range: a strong ETag, or else a Last-Modified date old enough to be a strong validator (RFC 9110
// section 8.8.2.2). Empty when the response has neither, which makes it unsafe to resume.
std::string StrongValidator(const VersionHeaders& headers);

struct PartialInfo {
    std::string url;
    std::string validator;
    std::uint64_t total = 0;
    // The first `bytes` bytes of the data file have the checksum `checksum`.
    std::uint64_t bytes = 0;
    std::uint32_t checksum = 0;
};

// True when the fields are consistent and the info can support a range request.
bool IsUsable(const PartialInfo& info);

std::string FormatPartialInfo(const PartialInfo& info);

// Rejects anything FormatPartialInfo would not write, including truncated text.
std::optional<PartialInfo> ParsePartialInfo(std::string_view text);

// A partial file that a request can continue from: its description, and the checksum of the bytes before offset.
struct ResumePoint {
    PartialInfo info;
    std::uint64_t offset = 0;
    Checksum checksum;
};

// True when a 206 response continues the version described by info at offset.
bool ContinuesPartial(const PartialInfo& info, std::uint64_t offset, const ContentRange& range,
                      const VersionHeaders& headers);

class DownloadReader {
public:
    virtual ~DownloadReader() = default;
    virtual std::uint64_t Size() const = 0;
    // Returns the number of bytes read, less than size only at the end or after an error.
    virtual std::size_t Read(std::uint8_t* buffer, std::size_t size) = 0;
};

class DownloadWriter {
public:
    virtual ~DownloadWriter() = default;
    virtual bool Write(const std::uint8_t* data, std::size_t size) = 0;
    // Hands buffered data to the operating system. False when any earlier write failed, too.
    virtual bool Flush() = 0;
};

// Files in the download directory. Paths are game paths, which may use either slash.
class DownloadStorage {
public:
    virtual ~DownloadStorage() = default;

    // True when any search path has the file.
    virtual bool FileExists(const std::string& gamePath) = 0;
    virtual std::unique_ptr<DownloadReader> OpenForReading(const std::string& path) = 0;
    // Creates missing directories and replaces an existing file.
    virtual std::unique_ptr<DownloadWriter> CreateForWriting(const std::string& path) = 0;
    // Opens an existing file of at least offset bytes and writes from there.
    virtual std::unique_ptr<DownloadWriter> OpenForWritingAt(const std::string& path, std::uint64_t offset) = 0;
    virtual void RemoveDownload(const std::string& path) = 0;
    // Renames a file of size bytes. On failure nothing is left under the new name.
    virtual bool PlaceDownload(const std::string& path, const std::string& newPath, std::uint64_t size) = 0;
};

std::string PartialDataPath(const std::string& gamePath);
std::string PartialInfoPath(const std::string& gamePath);
std::string ReplacementPath(const std::string& gamePath);

// Removes the partial files of a game path, including a replacement that a crash left behind.
void RemovePartial(DownloadStorage& storage, const std::string& gamePath);

// True when the file has exactly these bytes. Reads the whole file.
bool HasContent(DownloadStorage& storage, const std::string& path, std::uint64_t size, std::uint32_t checksum);

enum class CompleteResult {
    kPlaced,
    kWriteFailed,
    // The bytes on disk are not the ones written.
    kDamaged,
};

// The partial files of one download.
class PartialDownload {
public:
    PartialDownload(DownloadStorage& storage, std::string gamePath);

    // Reads and verifies partial files left by an earlier transfer of the same URL. Returns the offset to continue
    // from; partial files that cannot be continued are removed.
    std::optional<std::uint64_t> Load(const std::string& url);

    // True when Load read a data file, which takes time in proportion to its size.
    bool ReadData() const {
        return m_readData;
    }

    // Like Load, for a resume point that this process verified or wrote itself. Its data is not read again: Complete
    // notices if it has changed since.
    std::optional<std::uint64_t> Resume(const std::string& url, const ResumePoint& point);

    // The partial file that Load or Resume accepted, or the one that Suspend kept.
    const std::optional<ResumePoint>& Kept() const {
        return m_kept;
    }

    // Continues writing at the kept partial file's offset.
    bool Continue();

    // Starts over with an empty data file. The transfer can be resumed later when the validator and total are known.
    // A kept partial file stays until Suspend, Complete or Reserve.
    bool Begin(const std::string& url, const std::string& validator, std::optional<std::uint64_t> total);

    bool Append(const std::uint8_t* data, std::size_t size);

    // Removes what was written since Begin, and keeps a partial file from before.
    void DropWritten();

    // Closes the data file and keeps it for a later request when that is possible, or removes it. A body that would
    // replace a kept partial file does so only if isFile is set. Returns the offset to continue from later.
    std::uint64_t Suspend(bool isFile);

    void Discard();

    // Moves the finished file to its game path. On failure the partial files are removed.
    CompleteResult Complete();

    // Keeps the finished file under the name of the partial data, not to be continued. On failure it is removed.
    bool Reserve();

    std::uint64_t Written() const {
        return m_written;
    }

    std::uint32_t WrittenChecksum() const {
        return m_checksum.Value();
    }

private:
    // Closes the data file. False when data was lost.
    bool CloseWriter();
    // Gives a replacement the name of the partial data.
    bool ReplaceKept();
    bool WriteInfo();
    void RemoveInfo();
    std::string DataPath() const;

    DownloadStorage& m_storage;
    std::string m_gamePath;
    std::unique_ptr<DownloadWriter> m_writer;
    std::optional<ResumePoint> m_kept;
    PartialInfo m_info;
    Checksum m_checksum;
    // The checksum without the file's last byte, which a request for a complete partial file asks for again.
    Checksum m_lastByteChecksum;
    std::uint64_t m_written = 0;
    std::uint64_t m_checkpoint = 0;
    // The data goes to the replacement file, because a partial file is kept.
    bool m_replacing = false;
    bool m_readData = false;
    // Most files are small and never have an info file; not looking for it saves a directory search for each.
    bool m_hasInfo = true;
};

} // namespace http_download
