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
// Of a word in the log, a map's name too.
constexpr std::size_t MaxValueLength = 64;
constexpr std::size_t MaxSettings = 64;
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
    explicit LineReader(const std::string &line) : m_text(&line) {
    }

    bool AtEnd() const {
        return m_place == m_text->size();
    }

    std::string Rest() const {
        return m_text->substr(m_place);
    }

    bool Text(const char *text) {
        const std::size_t length = std::strlen(text);
        if (m_text->compare(m_place, length, text) != 0) {
            return false;
        }

        m_place += length;
        return true;
    }

    // A map's name, in upper or lower case.
    bool MapName(const std::string &name) {
        if (m_text->size() - m_place < name.size() || !SameText(m_text->data() + m_place, name.data(), name.size())) {
            return false;
        }

        m_place += name.size();
        return true;
    }

    // A pattern in which 0 stands for a digit and all else for itself.
    bool Pattern(const char *pattern) {
        const std::size_t length = std::strlen(pattern);
        if (m_text->size() - m_place < length) {
            return false;
        }

        for (std::size_t index = 0; index < length; index++) {
            const char letter = (*m_text)[m_place + index];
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
        while (end < m_text->size() && (((*m_text)[end] >= 'a' && (*m_text)[end] <= 'z') || (*m_text)[end] == '-')) {
            end++;
        }

        if (end == m_place) {
            return false;
        }

        word = m_text->substr(m_place, end - m_place);
        m_place = end;
        return true;
    }

    // A decimal number without an exponent.
    bool Number(double lowest, double highest, double &value) {
        std::size_t end = m_place;
        if (end < m_text->size() && (*m_text)[end] == '-') {
            end++;
        }

        const std::size_t digits = end;
        while (end < m_text->size() && IsDigit((*m_text)[end])) {
            end++;
        }

        if (end == digits) {
            return false;
        }

        if (end + 1 < m_text->size() && (*m_text)[end] == '.' && IsDigit((*m_text)[end + 1])) {
            end++;
            while (end < m_text->size() && IsDigit((*m_text)[end])) {
                end++;
            }
        }

        const double read = std::strtod(m_text->substr(m_place, end - m_place).c_str(), nullptr);
        if (!(read >= lowest && read <= highest)) {
            return false;
        }

        value = read;
        m_place = end;
        return true;
    }

    // The characters a value of the log may have.
    bool Value(std::string &value) {
        constexpr char Others[] = "_.,:/+-";
        std::size_t end = m_place;
        while (end < m_text->size() && (*m_text)[end] != '\0'
            && (std::isalnum(static_cast<unsigned char>((*m_text)[end])) != 0
                || std::strchr(Others, (*m_text)[end]) != nullptr)) {
            end++;
        }

        if (end == m_place || end - m_place > MaxValueLength) {
            return false;
        }

        value = m_text->substr(m_place, end - m_place);
        m_place = end;
        return true;
    }

    // Whether a value ends here.
    bool AtGap() const {
        return AtEnd() || (*m_text)[m_place] == ' ';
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
        const std::string digits = m_text->substr(m_place, CrcDigits);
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
    // A pointer, so that a reader can try a copy of itself.
    const std::string *m_text;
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

template <std::size_t Count>
bool IsOneOf(const char *const (&words)[Count], const std::string &word) {
    return std::any_of(std::begin(words), std::end(words), [&word](const char *known) { return word == known; });
}

bool IsCause(const std::string &word) {
    static constexpr const char *Causes[] = { "time", "waited", "turned-back", "jumped-off" };
    return IsOneOf(Causes, word);
}

// One of the words, or "other": so a file cannot make up names without end.
template <std::size_t Count>
std::string KnownWord(const char *const (&words)[Count], const std::string &word) {
    return IsOneOf(words, word) ? word : "other";
}

// How the value of a key in a line's tail is written.
enum class ValueForm : std::uint8_t {
    Word,
    Whole,      // 17
    Number,     // 1.3
    Seconds,    // 8.4 s
    Pair,       // 58/60
    Place,      // (632 -1144 -415)
};

struct TailKey {
    const char *name;
    ValueForm form;
};

struct TailValue {
    std::string word;
    double number = 0.0;
    double second = 0.0;
    Vec3 place;
};

using Tail = std::map<std::string, TailValue>;

bool ReadValue(LineReader &line, ValueForm form, TailValue &value) {
    switch (form) {
    case ValueForm::Word:
        return line.Value(value.word);
    case ValueForm::Whole: {
        int whole = 0;
        const bool read = line.Count(whole);
        value.number = whole;
        return read;
    }
    case ValueForm::Number:
        return line.Number(0.0, MaxSeconds, value.number);
    case ValueForm::Seconds:
        return line.Number(0.0, MaxSeconds, value.number) && line.Text(" s");
    case ValueForm::Pair:
        return line.Number(-MaxSeconds, MaxSeconds, value.number) && line.Text("/")
            && line.Number(-MaxSeconds, MaxSeconds, value.second);
    case ValueForm::Place:
        return line.PlaceInBrackets(value.place);
    }

    return false;
}

// Passes over the value of a key this reader does not know: a place, or one word
// with the unit that may follow a number.
bool SkipValue(LineReader &line) {
    TailValue value;
    if (line.PlaceInBrackets(value.place)) {
        return true;
    }

    if (!line.Value(value.word)) {
        return false;
    }

    const bool number = std::all_of(value.word.begin(), value.word.end(),
        [](char letter) { return IsDigit(letter) || letter == '.' || letter == '-'; });
    LineReader after = line;
    if (number && after.Text(" s") && after.AtGap()) {
        line.Text(" s");
    }

    return true;
}

// Reads " key value" to the line's end, or to the key named last, which is left to
// the caller. An older line without any is whole, one that ends within a pair or
// gives a known key twice is not.
template <std::size_t Count>
bool ReadTail(LineReader &line, const TailKey (&keys)[Count], Tail &tail, const char *last = nullptr) {
    while (!line.AtEnd()) {
        std::string name;
        if (!line.Text(" ") || !line.Word(name)) {
            return false;
        }

        if (last != nullptr && name == last) {
            return true;
        }

        if (!line.Text(" ")) {
            return false;
        }

        const auto key = std::find_if(
            std::begin(keys), std::end(keys), [&name](const TailKey &candidate) { return name == candidate.name; });
        TailValue value;
        const bool read = key != std::end(keys) ? ReadValue(line, key->form, value) : SkipValue(line);
        if (!read || !line.AtGap() || (key != std::end(keys) && !tail.emplace(name, value).second)) {
            return false;
        }
    }

    return true;
}

// What a line tells of its place besides the place.
struct LineFacts {
    // The number of a stay, -1 in an older log.
    int stay = -1;
    float seconds = 0.0f;
    std::string move;
    bool waited = false;
};

void SetReason(NavPlace &place, const std::string &name) {
    place.reasons = { { name, 1 } };
}

// The part of a line after the map's name.
bool ReadStuck(LineReader &line, NavPlace &place, LineFacts &facts) {
    static constexpr const char *Causes[] = { "throw", "pushes", "driven", "holds", "rule-late", "rule-reset",
        "rule-off", "unknown" };
    static constexpr TailKey Keys[] = {
        { "stay", ValueForm::Whole },
        { "cause", ValueForm::Word },
        { "place", ValueForm::Word },
        { "sent", ValueForm::Word },
        { "left", ValueForm::Whole },
        { "next", ValueForm::Place },
        { "move", ValueForm::Word },
        { "on", ValueForm::Word },
        { "by", ValueForm::Word },
        { "share", ValueForm::Whole },
        { "asked", ValueForm::Whole },
        { "keys", ValueForm::Whole },
        { "zbot", ValueForm::Whole },
        { "throw", ValueForm::Whole },
        { "rule", ValueForm::Word },
        { "clock", ValueForm::Pair },
        { "reset", ValueForm::Word },
        { "front", ValueForm::Word },
    };
    std::string how;
    Tail tail;
    if (!line.PlaceInBrackets(place.from) || !line.Text(" ") || !line.Word(how)
        || !(how == "pushing" || how == "standing") || !line.Text(" ") || !line.Seconds(facts.seconds)
        || !line.Text(" s to ") || !line.PlaceInBrackets(place.to) || !ReadTail(line, Keys, tail)) {
        return false;
    }

    const auto stay = tail.find("stay");
    const auto cause = tail.find("cause");
    facts.stay = stay != tail.end() ? static_cast<int>(stay->second.number) : -1;
    SetReason(place, cause != tail.end() ? KnownWord(Causes, cause->second.word) : how);
    place.seconds = facts.seconds;
    return true;
}

// What went wrong with a move that failed, empty when an older log does not tell.
std::string FailureOf(const Tail &tail) {
    // So much less than it needs, a jump did not come high enough.
    constexpr double LowBy = 1.0;
    const auto tries = tail.find("tries");
    if (tries == tail.end()) {
        return std::string();
    }

    if (tries->second.number == 0.0) {
        return "stayed";
    }

    const auto rose = tail.find("rose");
    if (rose != tail.end() && rose->second.second > 0.0 && rose->second.number < rose->second.second - LowBy) {
        return "low";
    }

    return tail.count("touched") == 0 ? "in-air" : "short";
}

// Both a move that failed and one that landed, which names no cause.
bool ReadMove(LineReader &line, NavPlace &place, LineFacts &facts) {
    static constexpr TailKey Keys[] = {
        { "tries", ValueForm::Whole },
        { "took-off", ValueForm::Place },
        { "speed", ValueForm::Whole },
        { "rest", ValueForm::Number },
        { "rose", ValueForm::Pair },
        { "touched", ValueForm::Place },
        { "at", ValueForm::Place },
    };
    const bool failed = place.kind == PlaceKind::Failed;
    std::string cause;
    if (!line.PlaceInBrackets(place.from) || !line.Text(" -> ") || !line.PlaceInBrackets(place.to) || !line.Text(" ")
        || !line.Word(facts.move) || !IsMove(facts.move)
        || (failed && (!line.Text(" ") || !line.Word(cause) || !IsCause(cause))) || !line.Text(" after ")
        || !line.Seconds(facts.seconds) || !line.Text(" s enemy ") || !(line.Text("yes") || line.Text("no"))) {
        return false;
    }

    Tail tail;
    if (!ReadTail(line, Keys, tail)) {
        return false;
    }

    place.detail = facts.move;
    if (!failed) {
        return true;
    }

    facts.waited = cause == "waited";
    place.detail += " " + cause;
    place.seconds = facts.seconds;
    const std::string failure = FailureOf(tail);
    if (!failure.empty()) {
        SetReason(place, failure);
    }

    return true;
}

bool ReadBlocked(LineReader &line, NavPlace &place, LineFacts &) {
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

bool ReadNoWay(LineReader &line, NavPlace &place, LineFacts &) {
    static constexpr const char *Senders[] = { "lead", "bomb", "hostage", "zbot" };
    static constexpr TailKey Keys[] = { { "sent", ValueForm::Word } };
    Tail tail;
    if (!line.PlaceInBrackets(place.from) || !line.Text(" to ") || !line.PlaceInBrackets(place.to)
        || !ReadTail(line, Keys, tail)) {
        return false;
    }

    const auto sent = tail.find("sent");
    place.detail = KnownWord(Senders, sent != tail.end() ? sent->second.word : std::string());
    return true;
}

// The lines that name a place, by the word they begin with.
struct PlaceForm {
    const char *word;
    PlaceKind kind;
    bool (*read)(LineReader &line, NavPlace &place, LineFacts &facts);
};

constexpr PlaceForm PlaceForms[] = {
    { "stuck ", PlaceKind::Stuck, ReadStuck },
    { "failed ", PlaceKind::Failed, ReadMove },
    { "blocked ", PlaceKind::Blocked, ReadBlocked },
    { "noway ", PlaceKind::NoWay, ReadNoWay },
    { "landed ", PlaceKind::Landed, ReadMove },
};
constexpr char StayEndWord[] = "unstuck ";

const PlaceForm *FormOf(LineReader &line) {
    const auto form = std::find_if(std::begin(PlaceForms), std::end(PlaceForms),
        [&line](const PlaceForm &candidate) { return line.Text(candidate.word); });
    return form != std::end(PlaceForms) ? &*form : nullptr;
}

// "(x y z) stay 17 after 8.4 s ...", after the map's name.
bool ReadStayEnd(LineReader &line, int &stay, float &seconds) {
    static constexpr TailKey Keys[] = {
        { "stay", ValueForm::Whole },
        { "after", ValueForm::Seconds },
        { "how", ValueForm::Word },
        { "by", ValueForm::Word },
        { "at", ValueForm::Place },
    };
    Vec3 place;
    Tail tail;
    if (!line.PlaceInBrackets(place) || !ReadTail(line, Keys, tail) || tail.count("stay") == 0
        || tail.count("after") == 0) {
        return false;
    }

    stay = static_cast<int>(tail["stay"].number);
    seconds = static_cast<float>(tail["after"].number);
    return true;
}

// Adds the lines' places to a list, and to a stay's place how long it lasted once
// its end is told of.
class PlaceCounter {
public:
    PlaceCounter(std::vector<NavPlace> &places, NavLogStats &stats) : m_places(places), m_stats(stats) {
    }

    void Add(const NavPlace &place, const LineFacts &facts) {
        const std::size_t index = AddPlace(m_places, place);
        if (index >= m_places.size()) {
            m_stats.beyondLimit++;
        }

        if (facts.stay >= 0) {
            m_open[facts.stay] = { index, facts.seconds };
        }
    }

    // The seconds that the end of a stay adds to those its first line told of.
    float EndStay(int stay, float seconds) {
        const auto open = m_open.find(stay);
        if (open == m_open.end()) {
            return 0.0f;
        }

        const float added = std::max(seconds - open->second.seconds, 0.0f);
        if (open->second.place < m_places.size()) {
            m_places[open->second.place].seconds += added;
        }

        m_open.erase(open);
        return added;
    }

    // The next map numbers its stays anew.
    void NextMap() {
        m_open.clear();
    }

private:
    struct OpenStay {
        std::size_t place = 0;
        float seconds = 0.0f;
    };

    std::vector<NavPlace> &m_places;
    NavLogStats &m_stats;
    std::map<int, OpenStay> m_open;
};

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

// A map's name as the log writes it.
std::string LoggedName(const std::string &name) {
    constexpr char Others[] = "_.,:/+-";
    std::string logged = name.substr(0, MaxValueLength);
    for (char &letter : logged) {
        const unsigned char value = static_cast<unsigned char>(letter);
        const bool plain = value < 0x80 && std::isalnum(value) != 0;
        if (!plain && (letter == '\0' || std::strchr(Others, letter) == nullptr)) {
            letter = '_';
        }
    }

    return logged;
}

// Passes over a map's name: its own, or that with other characters replaced.
bool ReadMapName(LineReader &line, const std::string &name) {
    LineReader exact = line;
    if (exact.MapName(name) && exact.AtGap()) {
        line = exact;
        return true;
    }

    return line.MapName(LoggedName(name)) && line.AtGap();
}

// Passes over the time that the game's own log puts in front of a line. What players
// say and are called comes later in a line, so it cannot pass for one of these.
void SkipTime(LineReader &line) {
    line.Pattern("L 00/00/0000 - 00:00:00: ");
}

// " crc 97408a07 ways 83 graph 5b1f09c2", after the map's name; an older log has no
// graph.
bool ReadVersion(LineReader &line, std::uint32_t &crc, int &ways, std::uint32_t &graph) {
    if (!line.Text(" crc ") || !line.Crc(crc) || !line.AtGap()) {
        return false;
    }

    LineReader rest = line;
    if (rest.Text(" ways ") && rest.Count(ways) && rest.Text(" graph ")) {
        rest.Crc(graph);
    }

    return true;
}

// The name before that, or empty.
std::string ReadGameMap(LineReader &line) {
    const std::string rest = line.Rest();
    const std::string name = rest.substr(0, rest.find(" crc "));
    const bool plain =
        std::all_of(name.begin(), name.end(), [](char letter) { return letter >= ' ' && letter <= '~'; });
    if (name.size() == rest.size() || name.size() > MaxValueLength || !plain) {
        return std::string();
    }

    line.Text(name.c_str());
    return name;
}

// " log 2 brain 2 ...", after the map's name.
bool ReadSettings(LineReader &line, std::vector<std::pair<std::string, std::string>> &settings) {
    while (!line.AtEnd()) {
        std::string key;
        std::string value;
        if (!line.Text(" ") || !line.Word(key) || !line.Text(" ") || !line.Value(value) || !line.AtGap()) {
            return false;
        }

        const bool known = std::any_of(
            settings.begin(), settings.end(), [&key](const auto &setting) { return setting.first == key; });
        if (known || settings.size() >= MaxSettings) {
            return false;
        }

        settings.emplace_back(key, value);
    }

    return !settings.empty();
}

// " drop 1/1 0.8 s, jump 1/2 0.5 s", after the map's name.
bool ReadMoves(LineReader &line, std::map<std::string, NavMoveTally> &moves) {
    std::map<std::string, NavMoveTally> read;
    do {
        std::string move;
        int landed = 0;
        int ended = 0;
        float seconds = 0.0f;
        if (!line.Text(" ") || !line.Word(move) || !IsMove(move) || !line.Text(" ") || !line.Count(landed)
            || !line.Text("/") || !line.Count(ended) || !line.Text(" ") || !line.Seconds(seconds) || !line.Text(" s")
            || landed > ended) {
            return false;
        }

        NavMoveTally &tally = read[move];
        tally.landed += landed;
        tally.failed += ended - landed;
        tally.seconds += static_cast<double>(seconds) * landed;
    } while (line.Text(","));

    if (!line.AtEnd()) {
        return false;
    }

    for (const auto &[move, tally] : read) {
        moves[move].landed += tally.landed;
        moves[move].failed += tally.failed;
        moves[move].seconds += tally.seconds;
    }

    return true;
}

// " policy 512.3 s 40, hurry 90.1 s 210", after the key.
bool ReadMovers(LineReader &line, std::map<std::string, NavMoverTally> &movers) {
    static constexpr const char *Movers[] = { "policy", "hurry", "edge", "walk-on", "unstick", "route", "fetch",
        "regroup", "errand", "talk", "task", "zbot", "throw" };
    do {
        std::string mover;
        float seconds = 0.0f;
        int times = 0;
        if (!line.Text(" ") || !line.Word(mover) || !line.Text(" ") || !line.Seconds(seconds) || !line.Text(" s ")
            || !line.Count(times)) {
            return false;
        }

        NavMoverTally &tally = movers[KnownWord(Movers, mover)];
        tally.seconds += static_cast<double>(seconds);
        tally.times += times;
    } while (line.Text(","));

    return line.AtEnd();
}

// " 7 bots 10 lived 812.4 s ... movers ...", after the map's name.
bool ReadRound(LineReader &line, NavGame &game) {
    static constexpr TailKey Keys[] = {
        { "bots", ValueForm::Whole },
        { "lived", ValueForm::Seconds },
        { "game", ValueForm::Seconds },
        { "frames", ValueForm::Whole },
        { "longest", ValueForm::Seconds },
        { "decisions", ValueForm::Whole },
        { "lived-t", ValueForm::Seconds },
        { "decisions-t", ValueForm::Whole },
        { "throws", ValueForm::Whole },
        { "blinded", ValueForm::Whole },
        { "noway", ValueForm::Seconds },
        { "stays", ValueForm::Whole },
    };
    constexpr char MoversKey[] = "movers";
    int number = 0;
    Tail tail;
    std::map<std::string, NavMoverTally> movers;
    if (!line.Text(" ") || !line.Count(number) || !ReadTail(line, Keys, tail, MoversKey)
        || tail.count("lived") == 0 || (!line.AtEnd() && !ReadMovers(line, movers))) {
        return false;
    }

    game.lived += tail["lived"].number;
    game.played += tail["game"].number;
    game.frames += tail["frames"].number;
    game.decisions += tail["decisions"].number;
    game.bySide = game.bySide || tail.count("lived-t") != 0;
    game.livedT += tail["lived-t"].number;
    game.decisionsT += tail["decisions-t"].number;
    game.throws += tail["throws"].number;
    game.blinded += tail["blinded"].number;
    game.noWay += tail["noway"].number;
    for (const auto &[mover, tally] : movers) {
        game.movers[mover].seconds += tally.seconds;
        game.movers[mover].times += tally.times;
    }

    return true;
}

// Reads the games of one log, a line at a time.
class GameReader {
public:
    GameReader(const std::string &path, std::vector<NavGame> &games)
        : m_path(path), m_games(games), m_before(games.size()) {
    }

    void Read(LineReader line) {
        SkipTime(line);
        if (line.Text("World triggered \"Round_Start\"")) {
            // The "map" line comes with the first line of the log, in the round.
            if (line.AtEnd()) {
                m_roundStarts++;
            }

            return;
        }

        if (line.Text("Loading map \"") || line.Text("Started map \"")) {
            Finish();
            return;
        }

        if (!line.Text(LogPrefix)) {
            return;
        }

        if (line.Text("map ")) {
            Begin(line);
        } else if (m_open) {
            ReadLine(line);
        }
    }

    // Ends the game under way.
    void Finish() {
        if (m_open) {
            m_game.rounds = m_roundStarts > 0 ? m_roundStarts : m_roundLines;
            FinishMoves();
            m_games.push_back(std::move(m_game));
        }

        m_open = false;
        m_roundStarts = 0;
        m_roundLines = 0;
    }

private:
    void Begin(LineReader &line) {
        // The round in which a log's first "map" line comes is of its game. Those before
        // it, when the log was switched on late, left no lines: they would count as
        // rounds without trouble. After it, a second one without a word of the server is
        // a new game all the same.
        const int starts = m_open ? 0 : std::min(m_roundStarts, 1);
        Finish();
        m_roundStarts = starts;
        m_game = NavGame();
        m_places.NextMap();
        m_moves.clear();
        m_game.log = m_path;
        m_game.map = ReadGameMap(line);
        m_open = !m_game.map.empty() && ReadVersion(line, m_game.crc, m_game.ways, m_game.graph)
            && m_games.size() - m_before < MaxNavGames;
    }

    void ReadLine(LineReader &line) {
        if (line.Text("log full")) {
            m_game.full = m_game.full || line.AtEnd();
            return;
        }

        const PlaceForm *form = FormOf(line);
        const auto reads = [this, &line](const char *word) {
            return line.Text(word) && ReadMapName(line, m_game.map);
        };
        bool whole = true;
        if (form != nullptr) {
            whole = !ReadMapName(line, m_game.map) || !line.Text(" ") || AddPlaceLine(line, *form);
        } else if (reads(StayEndWord)) {
            whole = EndStay(line);
        } else if (reads("settings ")) {
            whole = AddSettings(line);
        } else if (reads("moves ")) {
            whole = ReadMoves(line, m_moves);
        } else if (reads("round ")) {
            whole = ReadRound(line, m_game);
            m_roundLines += whole ? 1 : 0;
        }

        m_game.stats.malformed += whole ? 0 : 1;
    }

    bool AddPlaceLine(LineReader &line, const PlaceForm &form) {
        // Stays are told of after 5 s, later only when commands come rarely.
        constexpr float LateSeconds = 5.05f;
        NavPlace place;
        LineFacts facts;
        place.kind = form.kind;
        place.count = 1;
        if (!form.read(line, place, facts)) {
            return false;
        }

        m_places.Add(place, facts);
        if (form.kind == PlaceKind::Stuck) {
            m_game.stays++;
            m_game.slowStays += facts.seconds > LateSeconds ? 1 : 0;
            m_game.stood += static_cast<double>(facts.seconds);
        } else if (form.kind == PlaceKind::Landed) {
            NavMoveTally &tally = m_game.moves[facts.move];
            tally.landed++;
            tally.seconds += static_cast<double>(facts.seconds);
            m_game.landings = true;
        } else if (form.kind == PlaceKind::Failed) {
            NavMoveTally &tally = m_game.moves[facts.move];
            tally.waited += facts.waited ? 1 : 0;
            tally.failed += facts.waited ? 0 : 1;
            tally.lost += static_cast<double>(facts.seconds);
        }

        return true;
    }

    bool EndStay(LineReader &line) {
        int stay = 0;
        float seconds = 0.0f;
        if (!line.Text(" ") || !ReadStayEnd(line, stay, seconds)) {
            return false;
        }

        m_game.stood += static_cast<double>(m_places.EndStay(stay, seconds));
        return true;
    }

    bool AddSettings(LineReader &line) {
        std::vector<std::pair<std::string, std::string>> settings;
        if (!ReadSettings(line, settings)) {
            return false;
        }

        if (m_game.settings.empty()) {
            m_game.settings = std::move(settings);
        } else {
            m_game.settingsChanged = m_game.settingsChanged || settings != m_game.settings;
        }

        return true;
    }

    // Without lines for the moves that landed, the "moves" lines tell how many did.
    void FinishMoves() {
        if (m_game.landings) {
            return;
        }

        for (const auto &[move, tally] : m_moves) {
            NavMoveTally &counted = m_game.moves[move];
            counted.landed = tally.landed;
            counted.failed = tally.failed;
            counted.seconds = tally.seconds;
        }
    }

    std::string m_path;
    std::vector<NavGame> &m_games;
    // The games of other logs.
    std::size_t m_before = 0;
    NavGame m_game;
    PlaceCounter m_places { m_game.places, m_game.stats };
    std::map<std::string, NavMoveTally> m_moves;
    bool m_open = false;
    int m_roundStarts = 0;
    int m_roundLines = 0;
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
    case PlaceKind::NoWay:
        return "noway";
    case PlaceKind::Landed:
        return "landed";
    }

    return "unknown";
}

std::string PlaceDetail(const NavPlace &place) {
    std::vector<NavReason> reasons = place.reasons;
    std::sort(reasons.begin(), reasons.end(), [](const NavReason &left, const NavReason &right) {
        return left.count != right.count ? left.count > right.count : left.name < right.name;
    });
    std::string text;
    for (const NavReason &reason : reasons) {
        const bool alone = place.kind == PlaceKind::Stuck && reasons.size() == 1;
        text += (text.empty() ? "" : ", ") + reason.name + (alone ? "" : " " + std::to_string(reason.count));
    }

    return place.detail + (place.detail.empty() || text.empty() ? "" : ": ") + text;
}

std::size_t AddPlace(std::vector<NavPlace> &places, const NavPlace &place) {
    const auto isSame = [&place](const NavPlace &known) {
        const bool sameEnds = place.kind == PlaceKind::Stuck || Length(known.to - place.to) <= SamePlaceDistance;
        return known.kind == place.kind && Length(known.from - place.from) <= SamePlaceDistance && sameEnds
            && known.detail == place.detail;
    };
    const auto known = std::find_if(places.begin(), places.end(), isSame);
    const std::size_t index = static_cast<std::size_t>(known - places.begin());
    if (known == places.end()) {
        if (places.size() >= MaxNavPlaces) {
            return MaxNavPlaces;
        }

        places.push_back(place);
        return index;
    }

    known->count += place.count;
    known->seconds += place.seconds;
    for (const NavReason &reason : place.reasons) {
        const auto same = std::find_if(known->reasons.begin(), known->reasons.end(),
            [&reason](const NavReason &candidate) { return candidate.name == reason.name; });
        if (same != known->reasons.end()) {
            same->count += reason.count;
        } else {
            known->reasons.push_back(reason);
        }
    }

    return index;
}

bool ReadNavLog(const std::string &path, const std::string &mapName, std::uint32_t crc,
    std::vector<NavPlace> &places, NavLogStats &stats, std::string &error, std::uint32_t graph) {
    std::vector<std::uint8_t> bytes;
    if (!demo::ReadWholeFile(path, bytes, error)) {
        return false;
    }

    FileLines lines(bytes);
    PlaceCounter counter(places, stats);
    std::string text;
    bool otherVersion = false;
    bool otherGraph = false;
    bool found = false;
    while (lines.Next(text)) {
        if (text.size() > MaxLineLength) {
            continue;
        }

        LineReader line(text);
        SkipTime(line);
        if (!line.Text(LogPrefix)) {
            continue;
        }

        if (line.Text("map ")) {
            std::uint32_t loggedCrc = 0;
            std::uint32_t loggedGraph = 0;
            int ways = 0;
            const bool sameMap = ReadMapName(line, mapName) && ReadVersion(line, loggedCrc, ways, loggedGraph);
            otherVersion = sameMap && loggedCrc != crc;
            otherGraph = sameMap && graph != 0 && loggedGraph != 0 && loggedGraph != graph;
            counter.NextMap();
            continue;
        }

        const PlaceForm *form = FormOf(line);
        const bool endsStay = form == nullptr && line.Text(StayEndWord);
        if ((form == nullptr && !endsStay) || !ReadMapName(line, mapName) || !line.Text(" ")) {
            continue;
        }

        if (otherVersion) {
            stats.otherVersion++;
            continue;
        }

        if (endsStay) {
            int stay = 0;
            float seconds = 0.0f;
            if (ReadStayEnd(line, stay, seconds)) {
                counter.EndStay(stay, seconds);
            } else {
                stats.malformed++;
            }

            continue;
        }

        NavPlace place;
        LineFacts facts;
        place.kind = form->kind;
        place.count = 1;
        if (!form->read(line, place, facts)) {
            stats.malformed++;
            continue;
        }

        found = true;
        stats.otherGraph += otherGraph ? 1 : 0;
        counter.Add(place, facts);
    }

    if (!found) {
        error = path + ": no line about a stuck bot, a move or a blocked or missing way on this version of " + mapName;
        return false;
    }

    return true;
}

double SlowDecisionsOf(const NavGame &game) {
    // A bot of an unslowed game decides 31.9 times a second, one of the least slowed
    // game measured 29.8 times. The log tells the rate of models that have another than these 32,
    // and of the terrorists' where they have one of their own; an older log that of the slower one.
    constexpr double DecisionRate = 32.0;
    static constexpr double LeastShare = 30.0 / DecisionRate;
    constexpr double NoneSlow = -1.0;
    const auto rateOf = [&game](const char *name, double otherwise) {
        for (const auto &[key, value] : game.settings) {
            const double told = key == name ? std::atof(value.c_str()) : 0.0;
            if (told > 0.0) {
                return told;
            }
        }

        return otherwise;
    };
    const double rate = rateOf("decision-rate", DecisionRate);
    const double rateT = rateOf("decision-rate-t", rate);
    const auto slow = [](double decisions, double lived, double asked) {
        return lived > 0.0 && decisions / lived < LeastShare * asked;
    };
    const double livedOthers = game.lived - game.livedT;
    const double decisionsOthers = game.decisions - game.decisionsT;
    if (slow(decisionsOthers, livedOthers, rate)) {
        return decisionsOthers / livedOthers;
    }

    return game.bySide && slow(game.decisionsT, game.livedT, rateT) ? game.decisionsT / game.livedT : NoneSlow;
}

NavSpeed SpeedOf(const NavGame &game) {
    // Without the rate: at full speed no stay is told of late, in slowed games at
    // least 8 per cent were.
    constexpr double SlowStayShare = 0.05;
    constexpr int LeastStays = 20;
    if (game.lived > 0.0) {
        return SlowDecisionsOf(game) >= 0.0 ? NavSpeed::Slowed : NavSpeed::Full;
    }

    if (game.stays < LeastStays) {
        return NavSpeed::Unknown;
    }

    return game.slowStays > SlowStayShare * game.stays ? NavSpeed::Slowed : NavSpeed::Full;
}

bool ReadNavGames(const std::string &path, std::vector<NavGame> &games, std::string &error) {
    std::vector<std::uint8_t> bytes;
    if (!demo::ReadWholeFile(path, bytes, error)) {
        return false;
    }

    const std::size_t before = games.size();
    FileLines lines(bytes);
    GameReader reader(path, games);
    std::string text;
    while (lines.Next(text)) {
        if (text.size() <= MaxLineLength) {
            reader.Read(LineReader(text));
        }
    }

    reader.Finish();
    if (games.size() == before) {
        error = path + ": no game with a log of learned bots";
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
