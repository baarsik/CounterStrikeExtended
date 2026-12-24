// Tells what the logs of servers say of learned bots, for one set of games or two.

#include "summary.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "output.h"

namespace cse::botbrain::navtool {

namespace {

constexpr std::size_t WorstCount = 10;
constexpr double PerCent = 100.0;
constexpr char Unknown[] = "unknown";

using GameSet = std::vector<const NavGame *>;

// The games of one version of a map, those asked for and those to compare with.
struct MapGames {
    std::string map;
    std::uint32_t crc = 0;
    std::array<GameSet, 2> sets;
};

// A number with how far chance may have moved it, half of the usual 95 per cent
// range; without that there is too little to tell it by.
struct Measure {
    double value = 0.0;
    std::optional<double> error;
};

std::string Text(double value, int digits) {
    constexpr std::size_t MaxLength = 48;
    char text[MaxLength];
    std::snprintf(text, sizeof(text), "%.*f", digits, value);
    return text;
}

std::string Signed(double value, int digits) {
    return (std::signbit(value) ? "" : "+") + Text(value, digits);
}

std::string HexText(std::uint32_t value) {
    constexpr std::size_t MaxLength = 16;
    char text[MaxLength];
    std::snprintf(text, sizeof(text), "%08x", static_cast<unsigned int>(value));
    return text;
}

std::string LowerCase(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(),
        [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
    return text;
}

std::string FileName(const std::string &path) {
    return path.substr(path.find_last_of("/\\") + 1);
}

using GameNumber = std::function<double(const NavGame &game)>;

double Sum(const GameSet &games, const GameNumber &number) {
    double sum = 0.0;
    for (const NavGame *game : games) {
        sum += number(*game);
    }

    return sum;
}

// What the games together have of something for each of a unit, and from the spread
// between them how sure that is.
std::optional<Measure> Rate(const GameSet &games, const GameNumber &number, const GameNumber &units) {
    constexpr std::size_t LeastGames = 3;
    constexpr double Errors = 2.0;
    const double total = Sum(games, units);
    if (!(total > 0.0)) {
        return std::nullopt;
    }

    Measure rate;
    rate.value = Sum(games, number) / total;
    if (games.size() >= LeastGames) {
        const double squares = Sum(games, [&](const NavGame &game) {
            const double off = number(game) - rate.value * units(game);
            return off * off;
        });
        const double count = static_cast<double>(games.size());
        rate.error = Errors * std::sqrt(squares * count / (count - 1.0)) / total;
    }

    return rate;
}

// A share of independent tries.
std::optional<Measure> Share(double part, double whole) {
    constexpr double Errors = 2.0;
    if (!(whole > 0.0)) {
        return std::nullopt;
    }

    Measure share;
    share.value = part / whole;
    // As if one more had come off and one more had not: a few tries that all ended
    // alike do not make it certain.
    const double likely = (part + 1.0) / (whole + 2.0);
    share.error = Errors * std::sqrt(likely * (1.0 - likely) / whole);
    return share;
}

int ReasonCount(const NavGame &game, PlaceKind kind, const std::string &reason) {
    int count = 0;
    for (const NavPlace &place : game.places) {
        for (const NavReason &known : place.reasons) {
            count += place.kind == kind && known.name == reason ? known.count : 0;
        }
    }

    return count;
}

int KindCount(const NavGame &game, PlaceKind kind) {
    int count = 0;
    for (const NavPlace &place : game.places) {
        count += place.kind == kind ? place.count : 0;
    }

    return count;
}

double Rounds(const NavGame &game) {
    return game.rounds;
}

double Lived(const NavGame &game) {
    return game.lived;
}

// Writes a map's table, a line at a time.
class Table {
public:
    Table(const MapGames &map, bool compares) : m_map(map), m_compares(compares) {
    }

    void Row(const std::string &name, const std::string &first, const std::string &second,
        const std::string &change) {
        constexpr int NameWidth = 32;
        constexpr int ValueWidth = 14;
        std::string line = Padded(name, NameWidth) + Aligned(first, ValueWidth);
        if (m_compares) {
            line += Aligned(second, ValueWidth) + "   " + change;
        }

        line.erase(line.find_last_not_of(' ') + 1);
        m_text += line + "\n";
    }

    void Totals(const std::string &name, const GameNumber &number) {
        Row(name, Text(Sum(m_map.sets[0], number), 0), Text(Sum(m_map.sets[1], number), 0), "");
    }

    // A rate, times scale and with unit after it.
    void Rates(const std::string &name, const GameNumber &number, const GameNumber &units, int digits,
        double scale = 1.0, const std::string &unit = std::string()) {
        const std::optional<Measure> first = Rate(m_map.sets[0], number, units);
        const std::optional<Measure> second = Rate(m_map.sets[1], number, units);
        if (first || second) {
            Row(name, Shown(first, digits, scale, unit), Shown(second, digits, scale, unit),
                Change(first, second, digits, scale, unit));
        }
    }

    // How many tries there were and what share came off.
    void Shares(const std::string &name, const GameNumber &part, const GameNumber &whole) {
        std::array<std::optional<Measure>, 2> shares;
        std::array<std::string, 2> shown;
        for (std::size_t set = 0; set < shares.size(); set++) {
            const double tries = Sum(m_map.sets[set], whole);
            shares[set] = Share(Sum(m_map.sets[set], part), tries);
            shown[set] = Text(tries, 0) + " / " + Shown(shares[set], 0, PerCent, "%");
        }

        Row(name, shown[0], shown[1], Change(shares[0], shares[1], 0, PerCent, "%"));
    }

    std::string Take() {
        return std::move(m_text);
    }

private:
    static std::string Padded(const std::string &text, std::size_t width) {
        return text + std::string(text.size() < width ? width - text.size() : 1, ' ');
    }

    static std::string Aligned(const std::string &text, std::size_t width) {
        return std::string(text.size() < width ? width - text.size() : 1, ' ') + text;
    }

    static std::string Shown(
        const std::optional<Measure> &measure, int digits, double scale, const std::string &unit) {
        return measure ? Text(scale * measure->value, digits) + unit : "-";
    }

    static std::string Change(const std::optional<Measure> &first, const std::optional<Measure> &second, int digits,
        double scale, const std::string &unit) {
        if (!first || !second) {
            return std::string();
        }

        std::string text = Signed(scale * (first->value - second->value), digits) + unit;
        if (first->error && second->error) {
            text += " +-" + Text(scale * std::hypot(*first->error, *second->error), digits) + unit;
        }

        return text;
    }

    const MapGames &m_map;
    bool m_compares = false;
    std::string m_text;
};

// The names that number finds in the games' lists, those with most first.
std::vector<std::string> NamesByNumber(const MapGames &map,
    const std::function<void(const NavGame &game, std::map<std::string, double> &numbers)> &add) {
    std::map<std::string, double> numbers;
    for (const GameSet &games : map.sets) {
        for (const NavGame *game : games) {
            add(*game, numbers);
        }
    }

    std::vector<std::string> names;
    for (const auto &[name, number] : numbers) {
        names.push_back(name);
    }

    std::stable_sort(names.begin(), names.end(),
        [&numbers](const std::string &left, const std::string &right) { return numbers[left] > numbers[right]; });
    return names;
}

void AddStays(Table &table, const MapGames &map) {
    table.Rates("stays a round", [](const NavGame &game) { return game.stays; }, Rounds, 2);
    const std::vector<std::string> reasons =
        NamesByNumber(map, [](const NavGame &game, std::map<std::string, double> &numbers) {
            for (const NavPlace &place : game.places) {
                for (const NavReason &reason : place.reasons) {
                    if (place.kind == PlaceKind::Stuck) {
                        numbers[reason.name] += reason.count;
                    }
                }
            }
        });
    for (const std::string &reason : reasons) {
        table.Rates("  " + reason,
            [&reason](const NavGame &game) { return ReasonCount(game, PlaceKind::Stuck, reason); }, Rounds, 2);
    }

    table.Rates("seconds stood a round", [](const NavGame &game) { return game.stood; }, Rounds, 1);
}

void AddMoves(Table &table, const MapGames &map) {
    const auto tallyOf = [](const NavGame &game, const std::string &move) {
        const auto tally = game.moves.find(move);
        return tally != game.moves.end() ? tally->second : NavMoveTally();
    };
    const std::vector<std::string> moves =
        NamesByNumber(map, [](const NavGame &game, std::map<std::string, double> &numbers) {
            for (const auto &[move, tally] : game.moves) {
                numbers[move] += tally.landed + tally.failed;
            }
        });
    for (const std::string &move : moves) {
        const auto landed = [&](const NavGame &game) { return tallyOf(game, move).landed; };
        const auto began = [&](const NavGame &game) {
            return tallyOf(game, move).landed + tallyOf(game, move).failed;
        };
        table.Shares(move + " began / landed", landed, began);
    }
}

// What only the "round" lines tell.
void AddRoundLines(Table &table, const MapGames &map) {
    const std::vector<std::string> movers =
        NamesByNumber(map, [](const NavGame &game, std::map<std::string, double> &numbers) {
            for (const auto &[mover, tally] : game.movers) {
                numbers[mover] += tally.seconds;
            }
        });
    for (const std::string &mover : movers) {
        const auto seconds = [&mover](const NavGame &game) {
            const auto tally = game.movers.find(mover);
            return tally != game.movers.end() ? tally->second.seconds : 0.0;
        };
        table.Rates("moved by " + mover, seconds, Lived, 1, PerCent, "%");
    }

    // The rounds of an older log would count as ones without any.
    const auto rounds = [](const NavGame &game) { return game.lived > 0.0 ? Rounds(game) : 0.0; };
    table.Rates("throws a round", [](const NavGame &game) { return game.throws; }, rounds, 2);
    table.Rates("flashes that hit a round", [](const NavGame &game) { return game.blinded; }, rounds, 2);
    table.Rates("seconds without a way a round", [](const NavGame &game) { return game.noWay; }, rounds, 1);
    table.Rates("decisions a second", [](const NavGame &game) { return game.decisions; }, Lived, 1);
}

std::string PlaceText(const Vec3 &place) {
    return "(" + std::to_string(std::lround(place.x)) + " " + std::to_string(std::lround(place.y)) + " "
        + std::to_string(std::lround(place.z)) + ")";
}

// The places of a kind where the games' bots lost most time.
std::string WorstText(const GameSet &games, PlaceKind kind, const std::string &title) {
    std::vector<NavPlace> places;
    for (const NavGame *game : games) {
        for (const NavPlace &place : game->places) {
            if (place.kind == kind) {
                AddPlace(places, place);
            }
        }
    }

    std::stable_sort(places.begin(), places.end(),
        [](const NavPlace &left, const NavPlace &right) { return left.seconds > right.seconds; });
    if (places.empty()) {
        return std::string();
    }

    std::string text = title + "\n";
    for (std::size_t index = 0; index < std::min(places.size(), WorstCount); index++) {
        const NavPlace &place = places[index];
        text += "  " + Text(static_cast<double>(place.seconds), 1) + " s " + std::to_string(place.count) + "x "
            + PlaceText(place.from) + (kind == PlaceKind::Failed ? " -> " + PlaceText(place.to) : "") + " "
            + PlaceDetail(place) + "\n";
    }

    return text;
}

// The values that games of a set have for something, each once.
using Values = std::vector<std::string>;

void AddValue(Values &values, const std::string &value) {
    if (std::find(values.begin(), values.end(), value) == values.end()) {
        values.push_back(value);
    }
}

std::string Joined(const Values &values) {
    std::string text;
    for (const std::string &value : values) {
        text += (text.empty() ? "" : " and ") + value;
    }

    return text;
}

// The warnings about one thing the games should have in common.
std::string Differences(const std::string &name, std::array<Values, 2> values) {
    std::string text;
    for (Values &set : values) {
        std::sort(set.begin(), set.end());
        if (set.size() > 1) {
            text += "warning: games of one set differ: " + name + " " + Joined(set) + "\n";
        }
    }

    if (!values[0].empty() && !values[1].empty() && values[0] != values[1]) {
        text += "warning: the sets differ: " + name + " " + Joined(values[0]) + " against " + Joined(values[1])
            + "\n";
    }

    return text;
}

std::string SettingOf(const NavGame &game, const std::string &key) {
    const auto setting = std::find_if(game.settings.begin(), game.settings.end(),
        [&key](const auto &candidate) { return candidate.first == key; });
    return setting != game.settings.end() ? setting->second : Unknown;
}

// What the games were played with, where that differs.
std::string SettingWarnings(const MapGames &map) {
    constexpr char LogKey[] = "log";
    // What differs only in that some logs do not tell it is one warning.
    std::array<Values, 2> known;
    std::array<Values, 2> graphs;
    std::array<Values, 2> ways;
    std::array<Values, 2> levels;
    std::vector<std::string> keys;
    for (std::size_t set = 0; set < map.sets.size(); set++) {
        for (const NavGame *game : map.sets[set]) {
            AddValue(known[set], game->settings.empty() ? Unknown : "known");
            AddValue(graphs[set], game->graph != 0 ? HexText(game->graph) : Unknown);
            AddValue(ways[set], std::to_string(game->ways));
            // An older log tells its level only by what it holds.
            AddValue(levels[set],
                game->settings.empty() ? (game->landings ? "2" : "1") : SettingOf(*game, LogKey));
            for (const auto &[key, value] : game->settings) {
                if (key != LogKey) {
                    AddValue(keys, key);
                }
            }
        }
    }

    std::string text = Differences("settings", known) + Differences("graph", graphs)
        + Differences("learned ways", ways) + Differences("level of the log", levels);
    for (const std::string &key : keys) {
        std::array<Values, 2> values;
        for (std::size_t set = 0; set < map.sets.size(); set++) {
            for (const NavGame *game : map.sets[set]) {
                if (!game->settings.empty()) {
                    AddValue(values[set], SettingOf(*game, key));
                }
            }
        }

        text += Differences(key, values);
    }

    return text;
}

std::string SpeedWarning(const NavGame &game) {
    switch (SpeedOf(game)) {
    case NavSpeed::Full:
        return std::string();
    case NavSpeed::Unknown:
        return "speed unknown";
    case NavSpeed::Slowed:
        break;
    }

    if (game.lived > 0.0) {
        return "slowed, " + Text(game.decisions / game.lived, 1) + " decisions a second";
    }

    return "slowed, " + Text(PerCent * game.slowStays / game.stays, 0) + "% of its stays were logged late";
}

std::string GameWarnings(const NavGame &game) {
    std::string text;
    const auto warn = [&text, &game](const std::string &what) {
        text += "warning: " + FileName(game.log) + ": " + what + "\n";
    };
    const std::string speed = SpeedWarning(game);
    if (!speed.empty()) {
        warn(speed);
    }

    if (game.rounds == 0) {
        warn("no round began");
    }

    if (game.settingsChanged) {
        warn("settings changed during the game");
    }

    if (game.stats.malformed > 0) {
        warn(std::to_string(game.stats.malformed) + " damaged lines left out");
    }

    if (game.stats.beyondLimit > 0) {
        warn(std::to_string(game.stats.beyondLimit) + " lines beyond the most places left out");
    }

    if (game.full) {
        warn("the log was full before the game ended");
    }

    return text;
}

std::string MapText(const MapGames &map, bool compares) {
    const auto gamesText = [](const GameSet &games) {
        return std::to_string(games.size()) + (games.size() == 1 ? " game" : " games");
    };
    Table table(map, compares);
    table.Row(map.map + " crc " + HexText(map.crc), gamesText(map.sets[0]),
        "against " + std::to_string(map.sets[1].size()), "change");
    table.Totals("rounds", Rounds);
    AddStays(table, map);
    AddMoves(table, map);
    AddRoundLines(table, map);
    for (std::size_t kind = 0; kind < PlaceKindCount; kind++) {
        const PlaceKind counted = static_cast<PlaceKind>(kind);
        table.Totals(std::string("lines ") + PlaceKindName(counted),
            [counted](const NavGame &game) { return KindCount(game, counted); });
    }

    std::string text = table.Take();
    for (std::size_t set = 0; set < map.sets.size(); set++) {
        const std::string whose = set == 0 ? ":" : ", against:";
        text += WorstText(map.sets[set], PlaceKind::Failed, "worst moves by seconds lost" + whose);
        text += WorstText(map.sets[set], PlaceKind::Stuck, "worst places by seconds stood" + whose);
    }

    return text;
}

// Sorts the games of a set into maps; those left out as too slow become a warning.
void AddGames(const std::vector<NavGame> &games, std::size_t set, const SummaryOptions &options,
    std::vector<MapGames> &maps, std::string &leftOut) {
    for (const NavGame &game : games) {
        if (!options.map.empty() && LowerCase(options.map) != LowerCase(game.map)) {
            continue;
        }

        if (options.noSlow && SpeedOf(game) == NavSpeed::Slowed) {
            leftOut += "warning: " + FileName(game.log) + ": left out, " + SpeedWarning(game) + "\n";
            continue;
        }

        auto map = std::find_if(maps.begin(), maps.end(), [&game](const MapGames &candidate) {
            return candidate.crc == game.crc && LowerCase(candidate.map) == LowerCase(game.map);
        });
        if (map == maps.end()) {
            maps.push_back({ game.map, game.crc, {} });
            map = maps.end() - 1;
        }

        map->sets[set].push_back(&game);
    }
}

void PrintUsage() {
    std::fprintf(stderr,
        "usage: navtool summary <server.log>... [--against <server.log>...] [--map <map>] [--no-slow]\n"
        "         (the logs of servers with bot_brain_nav_log 1 or 2; --against compares them with\n"
        "         those after it, --no-slow leaves out games whose bots decided too rarely)\n");
}

bool ReadGames(const std::vector<std::string> &paths, std::vector<NavGame> &games) {
    for (const std::string &path : paths) {
        std::string error;
        if (!ReadNavGames(path, games, error)) {
            return Fail(error);
        }
    }

    return true;
}

} // namespace

std::string SummaryText(const std::vector<NavGame> &games, const std::vector<NavGame> &against,
    const SummaryOptions &options) {
    std::vector<MapGames> maps;
    std::string leftOut;
    AddGames(games, 0, options, maps, leftOut);
    AddGames(against, 1, options, maps, leftOut);
    const bool compares = !options.against.empty();
    std::string text;
    for (const MapGames &map : maps) {
        text += (text.empty() ? "" : "\n") + MapText(map, compares) + SettingWarnings(map);
        for (const GameSet &set : map.sets) {
            for (const NavGame *game : set) {
                text += GameWarnings(*game);
            }
        }

        if (compares && (map.sets[0].empty() || map.sets[1].empty())) {
            text += "warning: only one set has games of this version of " + map.map + "\n";
        }

        const bool otherVersion = std::any_of(maps.begin(), maps.end(), [&map](const MapGames &other) {
            return other.crc != map.crc && LowerCase(other.map) == LowerCase(map.map);
        });
        if (otherVersion) {
            text += "warning: there are games of another version of " + map.map + "\n";
        }
    }

    return text + leftOut + (maps.empty() ? "no games\n" : "");
}

bool RunSummary(int argc, char **argv) {
    SummaryOptions options;
    std::vector<std::string> *logs = &options.logs;
    for (int index = 0; index < argc; index++) {
        const std::string argument = argv[index];
        if (argument == "--against") {
            logs = &options.against;
        } else if (argument == "--no-slow") {
            options.noSlow = true;
        } else if (argument == "--map" && index + 1 < argc) {
            index++;
            options.map = argv[index];
        } else if (argument.compare(0, 2, "--") == 0) {
            return Fail(argument + " is not known or lacks its value");
        } else {
            logs->push_back(argument);
        }
    }

    if (options.logs.empty() || (logs == &options.against && options.against.empty())) {
        PrintUsage();
        return false;
    }

    std::vector<NavGame> games;
    std::vector<NavGame> against;
    if (!ReadGames(options.logs, games) || !ReadGames(options.against, against)) {
        return false;
    }

    const std::string text = SummaryText(games, against, options);
    std::fwrite(text.data(), 1, text.size(), stdout);
    return true;
}

} // namespace cse::botbrain::navtool
