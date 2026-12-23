#include "nav_log.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <limits>

#include "botbrain/botbrain.h"
#include "demo/map_files.h"

namespace cse::botbrain::navtool {

namespace {

constexpr std::size_t MaxLineLength = 1024;
// Places this near each other, at both ends, are one.
constexpr float SamePlaceDistance = 48.0f;
constexpr double MaxCoordinate = 32768.0;
constexpr double MaxSeconds = 1.0e6;
constexpr double MaxCount = 1.0e9;
constexpr std::size_t CrcDigits = 8;
constexpr char LogPrefix[] = "bot_brain: ";
constexpr char ReportMagic[] = "bbaudit";
constexpr int ReportVersion = 1;
constexpr char ReportColumns[] = "kind\tverdict\tpeople\trecordings\tmoves\tfrom_x\tfrom_y\tfrom_z\tto_x\tto_y\tto_z\t"
                                 "seconds\tgraph_seconds";

bool IsDigit(char letter) {
    return letter >= '0' && letter <= '9';
}

bool SameText(const char *left, const char *right, std::size_t length) {
    for (std::size_t index = 0; index < length; index++) {
        if (std::tolower(static_cast<unsigned char>(left[index]))
            != std::tolower(static_cast<unsigned char>(right[index]))) {
            return false;
        }
    }

    return true;
}

// Reads a line from its start. Each function passes over what it read, or
// leaves the line as it is and returns false.
class LineReader {
public:
    explicit LineReader(const std::string &line) : m_line(line) {
    }

    bool AtEnd() const {
        return m_place == m_line.size();
    }

    std::string Rest() const {
        return m_line.substr(m_place);
    }

    bool Text(const char *text) {
        const std::size_t length = std::strlen(text);
        if (m_line.compare(m_place, length, text) != 0) {
            return false;
        }

        m_place += length;
        return true;
    }

    // A map's name, in upper or lower case.
    bool MapName(const std::string &name) {
        if (m_line.size() - m_place < name.size() || !SameText(m_line.data() + m_place, name.data(), name.size())) {
            return false;
        }

        m_place += name.size();
        return true;
    }

    // A pattern in which 0 stands for a digit and all else for itself.
    bool Pattern(const char *pattern) {
        const std::size_t length = std::strlen(pattern);
        if (m_line.size() - m_place < length) {
            return false;
        }

        for (std::size_t index = 0; index < length; index++) {
            const char letter = m_line[m_place + index];
            if (pattern[index] == '0' ? !IsDigit(letter) : letter != pattern[index]) {
                return false;
            }
        }

        m_place += length;
        return true;
    }

    // Lower case letters and hyphens.
    bool Word(std::string &word) {
        std::size_t end = m_place;
        while (end < m_line.size() && ((m_line[end] >= 'a' && m_line[end] <= 'z') || m_line[end] == '-')) {
            end++;
        }

        if (end == m_place) {
            return false;
        }

        word = m_line.substr(m_place, end - m_place);
        m_place = end;
        return true;
    }

    // A decimal number without an exponent.
    bool Number(double lowest, double highest, double &value) {
        std::size_t end = m_place;
        if (end < m_line.size() && m_line[end] == '-') {
            end++;
        }

        const std::size_t digits = end;
        while (end < m_line.size() && IsDigit(m_line[end])) {
            end++;
        }

        if (end == digits) {
            return false;
        }

        if (end + 1 < m_line.size() && m_line[end] == '.' && IsDigit(m_line[end + 1])) {
            end++;
            while (end < m_line.size() && IsDigit(m_line[end])) {
                end++;
            }
        }

        const double read = std::strtod(m_line.substr(m_place, end - m_place).c_str(), nullptr);
        if (!(read >= lowest && read <= highest)) {
            return false;
        }

        value = read;
        m_place = end;
        return true;
    }

    bool Seconds(float &value) {
        double read = 0.0;
        if (!Number(0.0, MaxSeconds, read)) {
            return false;
        }

        value = static_cast<float>(read);
        return true;
    }

    bool Count(int &value) {
        double read = 0.0;
        if (!Number(0.0, MaxCount, read) || read != std::floor(read)) {
            return false;
        }

        value = static_cast<int>(read);
        return true;
    }

    // "x y z", with separator between the numbers.
    bool Place(Vec3 &place, const char *separator) {
        double x = 0.0;
        double y = 0.0;
        double z = 0.0;
        if (!Number(-MaxCoordinate, MaxCoordinate, x) || !Text(separator)
            || !Number(-MaxCoordinate, MaxCoordinate, y) || !Text(separator)
            || !Number(-MaxCoordinate, MaxCoordinate, z)) {
            return false;
        }

        place = Vec3(static_cast<float>(x), static_cast<float>(y), static_cast<float>(z));
        return true;
    }

    // "(x y z)".
    bool PlaceInBrackets(Vec3 &place) {
        return Text("(") && Place(place, " ") && Text(")");
    }

    bool Crc(std::uint32_t &crc) {
        constexpr int HexBase = 16;
        const std::string digits = m_line.substr(m_place, CrcDigits);
        if (digits.size() != CrcDigits || !std::all_of(digits.begin(), digits.end(), [](unsigned char letter) {
                return std::isxdigit(letter) != 0;
            })) {
            return false;
        }

        crc = static_cast<std::uint32_t>(std::strtoul(digits.c_str(), nullptr, HexBase));
        m_place += CrcDigits;
        return true;
    }

private:
    const std::string &m_line;
    std::size_t m_place = 0;
};

bool IsMove(const std::string &word) {
    for (std::int32_t move = 0; move < BB_ROUTE_MOVES; move++) {
        if (word == bb_route_move_name(move)) {
            return true;
        }
    }

    return false;
}

bool IsCause(const std::string &word) {
    static constexpr const char *Causes[] = { "time", "waited", "turned-back", "jumped-off" };
    return std::any_of(std::begin(Causes), std::end(Causes), [&](const char *cause) { return word == cause; });
}

// The part of a line after the map's name.
bool ReadStuck(LineReader &line, NavPlace &place) {
    float seconds = 0.0f;
    return line.PlaceInBrackets(place.from) && line.Text(" ") && line.Word(place.detail)
        && (place.detail == "pushing" || place.detail == "standing") && line.Text(" ") && line.Seconds(seconds)
        && line.Text(" s to ") && line.PlaceInBrackets(place.to) && line.AtEnd();
}

bool ReadFailed(LineReader &line, NavPlace &place) {
    std::string move;
    std::string cause;
    float seconds = 0.0f;
    if (!line.PlaceInBrackets(place.from) || !line.Text(" -> ") || !line.PlaceInBrackets(place.to) || !line.Text(" ")
        || !line.Word(move) || !IsMove(move) || !line.Text(" ") || !line.Word(cause) || !IsCause(cause)
        || !line.Text(" after ") || !line.Seconds(seconds) || !line.Text(" s enemy ")
        || !(line.Text("yes") || line.Text("no")) || !line.AtEnd()) {
        return false;
    }

    place.detail = move + " " + cause;
    return true;
}

bool ReadBlocked(LineReader &line, NavPlace &place) {
    int strikes = 0;
    float seconds = 0.0f;
    if (!line.PlaceInBrackets(place.from) || !line.Text(" -> ") || !line.PlaceInBrackets(place.to)
        || !line.Text(" strikes ") || !line.Count(strikes) || !line.Text(" for ") || !line.Seconds(seconds)
        || !line.Text(" s by ") || line.AtEnd()) {
        return false;
    }

    place.detail = line.Rest();
    return true;
}

// Counts place with one near it, or adds it.
void AddPlace(std::vector<NavPlace> &places, const NavPlace &place, NavLogStats &stats) {
    for (NavPlace &known : places) {
        if (known.kind == place.kind && Length(known.from - place.from) <= SamePlaceDistance
            && Length(known.to - place.to) <= SamePlaceDistance && known.detail == place.detail) {
            known.count++;
            return;
        }
    }

    if (places.size() >= MaxNavPlaces) {
        stats.beyondLimit++;
        return;
    }

    places.push_back(place);
    places.back().count = 1;
}

// Goes over the lines of a file, without their ends. LF and CRLF both end one.
class FileLines {
public:
    explicit FileLines(const std::vector<std::uint8_t> &bytes) : m_bytes(bytes) {
    }

    bool Next(std::string &line) {
        if (m_place >= m_bytes.size()) {
            return false;
        }

        const auto begin = m_bytes.begin() + static_cast<std::ptrdiff_t>(m_place);
        const auto end = std::find(begin, m_bytes.end(), static_cast<std::uint8_t>('\n'));
        line.assign(begin, end);
        m_place += line.size() + 1;
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }

        return true;
    }

private:
    const std::vector<std::uint8_t> &m_bytes;
    std::size_t m_place = 0;
};

} // namespace

const char *PlaceKindName(PlaceKind kind) {
    switch (kind) {
    case PlaceKind::Stuck:
        return "stuck";
    case PlaceKind::Failed:
        return "failed";
    case PlaceKind::Blocked:
        return "blocked";
    }

    return "unknown";
}

bool ReadNavLog(const std::string &path, const std::string &mapName, std::uint32_t crc,
    std::vector<NavPlace> &places, NavLogStats &stats, std::string &error) {
    constexpr struct {
        const char *word;
        PlaceKind kind;
        bool (*read)(LineReader &line, NavPlace &place);
    } Forms[] = {
        { "stuck ", PlaceKind::Stuck, ReadStuck },
        { "failed ", PlaceKind::Failed, ReadFailed },
        { "blocked ", PlaceKind::Blocked, ReadBlocked },
    };
    std::vector<std::uint8_t> bytes;
    if (!demo::ReadWholeFile(path, bytes, error)) {
        return false;
    }

    FileLines lines(bytes);
    std::string text;
    bool otherVersion = false;
    bool found = false;
    while (lines.Next(text)) {
        if (text.size() > MaxLineLength) {
            continue;
        }

        // The game's log puts a time in front. What players say and are
        // called comes later in a line, so it cannot pass for one of these.
        LineReader line(text);
        line.Pattern("L 00/00/0000 - 00:00:00: ");
        if (!line.Text(LogPrefix)) {
            continue;
        }

        if (line.Text("map ")) {
            std::uint32_t loggedCrc = 0;
            otherVersion = line.MapName(mapName) && line.Text(" crc ") && line.Crc(loggedCrc) && loggedCrc != crc;
            continue;
        }

        const auto form = std::find_if(std::begin(Forms), std::end(Forms),
            [&line](const auto &candidate) { return line.Text(candidate.word); });
        if (form == std::end(Forms) || !line.MapName(mapName) || !line.Text(" ")) {
            continue;
        }

        if (otherVersion) {
            stats.otherVersion++;
            continue;
        }

        NavPlace place;
        place.kind = form->kind;
        if (!form->read(line, place)) {
            stats.malformed++;
            continue;
        }

        found = true;
        AddPlace(places, place, stats);
    }

    if (!found) {
        error = path + ": no line about a stuck bot, a failed move or a blocked way on this version of " + mapName;
        return false;
    }

    return true;
}

std::string AuditReportText(const std::string &mapName, std::uint32_t crc, std::uint32_t recordings,
    const std::vector<NavFinding> &findings) {
    std::array<char, 256> buffer {};
    std::snprintf(buffer.data(), buffer.size(), " %08x %u\n", static_cast<unsigned int>(crc), recordings);
    std::string text = std::string(ReportMagic) + " " + std::to_string(ReportVersion) + " " + mapName + buffer.data()
        + ReportColumns + "\n";
    for (const NavFinding &finding : findings) {
        text += finding.kind + "\t" + finding.verdict;
        // A time that is infinite prints as "inf".
        std::snprintf(buffer.data(), buffer.size(),
            "\t%d\t%d\t%d\t%.1f\t%.1f\t%.1f\t%.1f\t%.1f\t%.1f\t%.2f\t%.2f\n", finding.people, finding.recordings,
            finding.moves, static_cast<double>(finding.from.x), static_cast<double>(finding.from.y),
            static_cast<double>(finding.from.z), static_cast<double>(finding.to.x),
            static_cast<double>(finding.to.y), static_cast<double>(finding.to.z),
            static_cast<double>(finding.seconds), static_cast<double>(finding.graphSeconds));
        text += buffer.data();
    }

    return text;
}

bool ReadAuditReport(const std::string &path, const std::string &mapName, std::uint32_t crc,
    std::vector<NavFinding> &findings, std::string &error) {
    std::vector<std::uint8_t> bytes;
    if (!demo::ReadWholeFile(path, bytes, error)) {
        return false;
    }

    FileLines lines(bytes);
    std::string text;
    int version = 0;
    int recordings = 0;
    std::uint32_t reportCrc = 0;
    lines.Next(text);
    LineReader first(text);
    if (!first.Text(ReportMagic) || !first.Text(" ") || !first.Count(version) || !first.Text(" ")
        || version != ReportVersion) {
        error = path + ": not an audit report of version " + std::to_string(ReportVersion);
        return false;
    }

    if (!first.MapName(mapName) || !first.Text(" ") || !first.Crc(reportCrc) || !first.Text(" ")
        || !first.Count(recordings) || !first.AtEnd() || reportCrc != crc) {
        error = path + ": the report is not of this version of " + mapName;
        return false;
    }

    if (!lines.Next(text) || text != ReportColumns) {
        error = path + ": the report does not have the columns expected";
        return false;
    }

    std::vector<NavFinding> read;
    constexpr int FirstFinding = 3;
    for (int number = FirstFinding; lines.Next(text) && read.size() < MaxNavFindings; number++) {
        constexpr char Tab[] = "\t";
        NavFinding finding;
        LineReader line(text);
        if (!line.Word(finding.kind) || !line.Text(Tab) || !line.Word(finding.verdict) || !line.Text(Tab)
            || !line.Count(finding.people) || !line.Text(Tab) || !line.Count(finding.recordings) || !line.Text(Tab)
            || !line.Count(finding.moves) || !line.Text(Tab) || !line.Place(finding.from, Tab) || !line.Text(Tab)
            || !line.Place(finding.to, Tab) || !line.Text(Tab) || !line.Seconds(finding.seconds)
            || !line.Text(Tab)) {
            error = path + ": line " + std::to_string(number) + " is not a finding";
            return false;
        }

        if (line.Text("inf")) {
            finding.graphSeconds = std::numeric_limits<float>::infinity();
        } else if (!line.Seconds(finding.graphSeconds)) {
            error = path + ": line " + std::to_string(number) + " has no time over the graph";
            return false;
        }

        if (!line.AtEnd()) {
            error = path + ": line " + std::to_string(number) + " has too many columns";
            return false;
        }

        read.push_back(finding);
    }

    findings = std::move(read);
    return true;
}

} // namespace cse::botbrain::navtool
