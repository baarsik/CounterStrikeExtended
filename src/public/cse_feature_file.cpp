#include "cse_feature_file.h"

#include <yyjson.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <utility>

namespace cse::features {
namespace {
using cse::fog::Fog;
using cse::fog::Kind;
using cse::fog::Range;

constexpr char kFeaturesKey[] = "features";
constexpr char kFogObjectKey[] = "fog";
constexpr char kMapsKey[] = "maps";
constexpr char kAtSpawns[] = "spawns";
constexpr char kWildcard = '*';
// A file with hundreds of errors gets this many messages of each kind.
constexpr std::size_t kMaxMessages = 32;
constexpr std::size_t kMaxQuotedBytes = 64;

template <typename Value>
struct Word {
    std::string_view text;
    Value value;
};
constexpr Word<Mode> kModes[] = {
    {"default", Mode::Default}, {"off", Mode::Off}, {"allow", Mode::Allow}, {"require", Mode::Require}};
constexpr Word<FogShow> kShows[] = {{"map", FogShow::Map}, {"off", FogShow::Off}, {"on", FogShow::On}};
constexpr Word<Kind> kKinds[] = {{"matched", Kind::Matched}, {"free", Kind::Free}};

struct Base {
    bool atSpawns = true;
    int height = 0;
};

// The values that one "fog" object names.
struct FogChanges {
    std::optional<FogShow> show;
    std::optional<Kind> kind;
    std::optional<std::array<int, 3>> color;
    std::optional<int> density;
    std::optional<int> light;
    std::optional<int> skyColor;
    std::optional<int> skyBrightness;
    std::optional<int> tint;
    std::optional<Base> base;
    std::optional<int> falloff;
    std::optional<int> sun;
    std::optional<std::array<int, 2>> sunAngle;
};

// The top of the file, or one map entry.
struct Section {
    // The feature with number n is at n - 1.
    std::vector<std::optional<Mode>> features;
    FogChanges fog;
};

struct MapEntry {
    // In lower case, without the wildcard.
    std::string name;
    bool pattern = false;
    Section section;
};

// Complete fog values, from the defaults and the sections that count.
struct FogSettings {
    FogShow show = FogShow::Map;
    Fog fog;
    Base base;
};

std::size_t HighestNumber(FeatureTable table) {
    int highest = 0;
    for (std::size_t index = 0; index < table.size; ++index) {
        highest = std::max(highest, table.data[index].number);
    }
    return static_cast<std::size_t>(highest);
}

std::size_t IndexOf(const Feature& feature) {
    return static_cast<std::size_t>(feature.number) - 1;
}

const Feature* FindFeature(FeatureTable table, std::string_view name) {
    const Feature* const end = table.data + table.size;
    const Feature* const found =
        std::find_if(table.data, end, [name](const Feature& feature) { return feature.name == name; });
    return found == end ? nullptr : found;
}

std::string LowerCase(std::string_view text) {
    std::string lower(text);
    for (char& letter : lower) {
        if (letter >= 'A' && letter <= 'Z') {
            letter = static_cast<char>(letter - 'A' + 'a');
        }
    }
    return lower;
}

// A name from the file for a log line. The file can contain anything, such as a line end.
std::string Quoted(std::string_view name) {
    constexpr char kFirstPrintable = ' ';
    constexpr char kLastPrintable = '~';
    std::string quoted = "\"";
    for (const char letter : name.substr(0, kMaxQuotedBytes)) {
        quoted += letter < kFirstPrintable || letter > kLastPrintable ? '?' : letter;
    }
    return quoted.append(name.size() > kMaxQuotedBytes ? "...\"" : "\"");
}

// A density as an owner writes it, such as 0.0005.
std::string DensityText(int millionths) {
    constexpr std::size_t kDecimals = 6;
    std::string digits = std::to_string(millionths);
    if (digits.size() <= kDecimals) {
        digits.insert(0, kDecimals + 1 - digits.size(), '0');
    }
    digits.insert(digits.size() - kDecimals, 1, '.');
    const std::size_t end = digits.find_last_not_of('0');
    return digits.substr(0, digits[end] == '.' ? end : end + 1);
}

std::string_view KindName(Kind kind) {
    return kind == Kind::Free ? "free" : "matched";
}

template <typename Value>
void Replace(Value& value, const std::optional<Value>& change) {
    if (change) {
        value = *change;
    }
}

void Apply(const FogChanges& changes, FogSettings& settings) {
    Fog& fog = settings.fog;
    Replace(settings.show, changes.show);
    if (changes.kind && *changes.kind != fog.kind) {
        fog.kind = *changes.kind;
        fog.density = cse::fog::DefaultDensity(fog.kind);
    }
    Replace(fog.color, changes.color);
    Replace(fog.density, changes.density);
    Replace(fog.light, changes.light);
    Replace(fog.skyColor, changes.skyColor);
    Replace(fog.skyBrightness, changes.skyBrightness);
    Replace(fog.tint, changes.tint);
    Replace(settings.base, changes.base);
    Replace(fog.falloff, changes.falloff);
    Replace(fog.sun, changes.sun);
    if (changes.sunAngle) {
        fog.hasSunAngle = true;
        fog.sunYaw = (*changes.sunAngle)[0];
        fog.sunPitch = (*changes.sunAngle)[1];
    }
}
} // namespace

class FeatureFile {
public:
    Section top;
    std::vector<MapEntry> maps;

    // The entry with the exact name, otherwise the longest pattern that fits, otherwise null.
    const Section* FindMap(std::string_view mapName) const {
        const std::string name = LowerCase(mapName);
        const MapEntry* best = nullptr;
        for (const MapEntry& entry : maps) {
            if (!entry.pattern) {
                if (entry.name == name) {
                    return &entry.section;
                }
            } else if (name.compare(0, entry.name.size(), entry.name) == 0 &&
                       (best == nullptr || entry.name.size() > best->name.size())) {
                best = &entry;
            }
        }
        return best == nullptr ? nullptr : &best->section;
    }
};

namespace {
struct DocumentDeleter {
    void operator()(yyjson_doc* document) const { yyjson_doc_free(document); }
};

std::string_view Text(const yyjson_val* value) {
    const char* const text = yyjson_get_str(value);
    return text == nullptr ? std::string_view() : std::string_view(text, yyjson_get_len(value));
}

// Calls visit(key, value) for each member of an object.
template <typename Visit>
void ForEachMember(const yyjson_val* object, const Visit& visit) {
    yyjson_obj_iter iterator = yyjson_obj_iter_with(object);
    while (yyjson_val* key = yyjson_obj_iter_next(&iterator)) {
        visit(key, yyjson_obj_iter_get_val(key));
    }
}

class Reader {
public:
    Reader(std::string_view text, FeatureTable table, std::vector<Message>& messages)
        : m_Text(text), m_Table(table), m_Messages(messages) {
        m_Messages.clear();
    }

    std::shared_ptr<const FeatureFile> Read() {
        auto file = std::make_shared<FeatureFile>();
        const std::unique_ptr<yyjson_doc, DocumentDeleter> document = Parse();
        if (document != nullptr) {
            ReadFile(yyjson_doc_get_root(document.get()), *file);
        }
        if (m_Mistakes > 0) {
            return nullptr;
        }
        return file;
    }

private:
    std::unique_ptr<yyjson_doc, DocumentDeleter> Parse() {
        if (m_Text.size() > kMaxFeatureFileBytes) {
            AddMessage(true, 0, "The file is larger than " + std::to_string(kMaxFeatureFileBytes) + " bytes.");
            return nullptr;
        }
        // The strings of the document then stay where they are in the file, which gives the place of every key.
        m_Buffer.assign(m_Text.begin(), m_Text.end());
        m_Buffer.resize(m_Text.size() + YYJSON_PADDING_SIZE, '\0');
        constexpr yyjson_read_flag kFlags = YYJSON_READ_INSITU | YYJSON_READ_ALLOW_COMMENTS |
                                            YYJSON_READ_ALLOW_TRAILING_COMMAS | YYJSON_READ_ALLOW_BOM;
        yyjson_read_err error{};
        std::unique_ptr<yyjson_doc, DocumentDeleter> document(
            yyjson_read_opts(m_Buffer.data(), m_Text.size(), kFlags, nullptr, &error));
        if (document == nullptr) {
            AddMessage(true, error.pos, "This is not valid JSON: " + std::string(error.msg) + ".");
        }
        return document;
    }

    void ReadFile(const yyjson_val* root, FeatureFile& file) {
        if (!yyjson_is_obj(root)) {
            AddMessage(true, 0, "The file must contain one object in braces.");
            return;
        }
        CheckRepeatedKeys(root);
        const yyjson_val* maps = nullptr;
        const yyjson_val* mapsKey = nullptr;
        ReadSection(root, Kind::Matched, file.top, [&](const yyjson_val* key, const yyjson_val* value) {
            if (Text(key) != kMapsKey) {
                return false;
            }
            mapsKey = key;
            maps = value;
            return true;
        });
        // The entries need the kind of fog from the top, which can come after them.
        if (mapsKey != nullptr) {
            ReadMaps(mapsKey, maps, file);
        }
        // A feature whose value is a mistake is not missing.
        if (m_Mistakes == 0) {
            NameMissingFeatures(file.top);
        }
    }

    // A new feature is not in an older file, and the file is never rewritten.
    void NameMissingFeatures(const Section& top) {
        for (std::size_t index = 0; index < m_Table.size; ++index) {
            const Feature& feature = m_Table.data[index];
            if (!top.features[IndexOf(feature)]) {
                const std::string name(feature.name);
                m_Messages.push_back({false, 0, 0, "The file does not name the feature \"" + name +
                    "\", so its default counts. The line to add to \"features\": \"" + name + "\": \"default\","});
            }
        }
    }

    void ReadMaps(const yyjson_val* mapsKey, const yyjson_val* maps, FeatureFile& file) {
        if (!yyjson_is_obj(maps)) {
            Mistake(mapsKey, "\"maps\" must be an object in braces.");
            return;
        }
        const Kind topKind = file.top.fog.kind.value_or(Kind::Matched);
        std::vector<std::string> names;
        ForEachMember(maps, [&](const yyjson_val* key, const yyjson_val* value) {
            if (names.size() >= kMaxMapEntries) {
                if (names.size() == kMaxMapEntries) {
                    Mistake(key, "There are more than " + std::to_string(kMaxMapEntries) + " map entries.");
                    names.emplace_back();
                }
                return;
            }
            MapEntry entry;
            entry.name = LowerCase(Text(key));
            names.push_back(entry.name);
            entry.pattern = !entry.name.empty() && entry.name.back() == kWildcard;
            if (entry.pattern) {
                entry.name.pop_back();
            }
            if (entry.name.empty() && !entry.pattern) {
                Mistake(key, "A map name is empty.");
            } else if (entry.name.find(kWildcard) != std::string::npos) {
                Mistake(key, "The map name " + Quoted(Text(key)) + " may have a * only at the end.");
            }
            if (!yyjson_is_obj(value)) {
                Mistake(key, "The map entry " + Quoted(Text(key)) + " must be an object in braces.");
                return;
            }
            ReadSection(value, topKind, entry.section, [](const yyjson_val*, const yyjson_val*) { return false; });
            file.maps.push_back(std::move(entry));
        });
        CheckRepeatedMaps(maps, names);
    }

    // Upper and lower case do not matter in map names. Equal spelling has been reported before.
    void CheckRepeatedMaps(const yyjson_val* maps, std::vector<std::string>& names) {
        std::sort(names.begin(), names.end());
        std::vector<std::string_view> spellings;
        ForEachMember(maps, [&](const yyjson_val* key, const yyjson_val*) { spellings.push_back(Text(key)); });
        std::sort(spellings.begin(), spellings.end());
        const bool sameSpelling = std::adjacent_find(spellings.begin(), spellings.end()) != spellings.end();
        const auto repeated = std::adjacent_find(names.begin(), names.end());
        if (sameSpelling || repeated == names.end()) {
            return;
        }
        const yyjson_val* last = nullptr;
        ForEachMember(maps, [&](const yyjson_val* key, const yyjson_val*) {
            last = LowerCase(Text(key)) == *repeated ? key : last;
        });
        Mistake(last, Quoted(Text(last)) + " appears twice. Upper and lower case do not matter in map names.");
    }

    // The yyjson library does not report them. The nesting limit bounds the recursion.
    void CheckRepeatedKeys(const yyjson_val* value) {
        if (yyjson_is_arr(value)) {
            yyjson_arr_iter iterator = yyjson_arr_iter_with(value);
            while (const yyjson_val* element = yyjson_arr_iter_next(&iterator)) {
                CheckRepeatedKeys(element);
            }
            return;
        }
        std::vector<const yyjson_val*> keys;
        ForEachMember(value, [&](const yyjson_val* key, const yyjson_val* member) {
            keys.push_back(key);
            CheckRepeatedKeys(member);
        });
        std::stable_sort(keys.begin(), keys.end(), [](const yyjson_val* first, const yyjson_val* second) {
            return Text(first) < Text(second);
        });
        for (std::size_t index = 1; index < keys.size(); ++index) {
            if (Text(keys[index]) == Text(keys[index - 1])) {
                Mistake(keys[index], Quoted(Text(keys[index])) + " appears twice.");
            }
        }
    }

    // Reads "features" and "fog". The visitor returns whether it knows another key.
    template <typename Other>
    void ReadSection(const yyjson_val* object, Kind kindAbove, Section& section, const Other& other) {
        section.features.resize(HighestNumber(m_Table));
        ForEachMember(object, [&](const yyjson_val* key, const yyjson_val* value) {
            const std::string_view name = Text(key);
            if (name == kFeaturesKey || name == kFogObjectKey) {
                if (!yyjson_is_obj(value)) {
                    Mistake(key, Quoted(name) + " must be an object in braces.");
                } else if (name == kFeaturesKey) {
                    ReadFeatures(value, section);
                } else {
                    ReadFog(value, kindAbove, section.fog);
                }
            } else if (!other(key, value)) {
                NoteUnknown(key);
            }
        });
    }

    void ReadFeatures(const yyjson_val* object, Section& section) {
        ForEachMember(object, [&](const yyjson_val* key, const yyjson_val* value) {
            std::optional<Mode> mode;
            ReadWord(key, value, kModes, mode);
            const Feature* const feature = FindFeature(m_Table, Text(key));
            if (feature != nullptr) {
                section.features[IndexOf(*feature)] = mode;
            } else if (mode == Mode::Require) {
                Mistake(key, "The feature " + Quoted(Text(key)) + " is required, but this version does not know it.");
            } else if (mode) {
                Note(key, "This version does not know the feature " + Quoted(Text(key)) + ". It is ignored.");
            }
        });
    }

    void ReadFog(const yyjson_val* object, Kind kindAbove, FogChanges& fog) {
        // The limits of the density depend on the kind, which can come after it.
        ForEachMember(object, [&](const yyjson_val* key, const yyjson_val* value) {
            if (Text(key) == "kind") {
                ReadWord(key, value, kKinds, fog.kind);
            }
        });
        const Kind kind = fog.kind.value_or(kindAbove);
        ForEachMember(object, [&](const yyjson_val* key, const yyjson_val* value) {
            const std::string_view name = Text(key);
            if (name == "show") {
                ReadWord(key, value, kShows, fog.show);
            } else if (name == "color") {
                constexpr Range kRanges[] = {cse::fog::kColorRange, cse::fog::kColorRange, cse::fog::kColorRange};
                ReadNumbers(key, value, kRanges, "red, green and blue, each from 0 to 255", fog.color);
            } else if (name == "density") {
                ReadDensity(key, value, kind, fog.density);
            } else if (name == "sun_angle") {
                constexpr Range kRanges[] = {cse::fog::kSunYawRange, cse::fog::kSunPitchRange};
                ReadNumbers(key, value, kRanges, "yaw from -360 to 360 and pitch from -90 to 90", fog.sunAngle);
            } else if (name != "kind" && !ReadMatchedValue(key, value, kind, fog) &&
                       !ReadFreeValue(key, value, kind, fog)) {
                NoteUnknown(key);
            }
        });
    }

    // These return false when the key is not one of theirs.
    bool ReadMatchedValue(const yyjson_val* key, const yyjson_val* value, Kind kind, FogChanges& fog) {
        const std::string_view name = Text(key);
        if (name == "light") {
            ReadNumber(key, value, cse::fog::kLightRange, fog.light);
        } else if (name == "sky_color") {
            ReadNumber(key, value, cse::fog::kSkyColorRange, fog.skyColor);
        } else if (name == "sky_brightness") {
            ReadNumber(key, value, cse::fog::kSkyBrightnessRange, fog.skyBrightness);
        } else if (name == "tint") {
            ReadNumber(key, value, cse::fog::kTintRange, fog.tint);
        } else {
            return false;
        }
        if (kind != Kind::Matched) {
            NoteOtherKind(key, Kind::Matched);
            fog.light.reset();
            fog.skyColor.reset();
            fog.skyBrightness.reset();
            fog.tint.reset();
        }
        return true;
    }

    bool ReadFreeValue(const yyjson_val* key, const yyjson_val* value, Kind kind, FogChanges& fog) {
        const std::string_view name = Text(key);
        if (name == "base") {
            ReadBase(key, value, fog.base);
        } else if (name == "falloff") {
            ReadNumber(key, value, cse::fog::kFalloffRange, fog.falloff);
        } else if (name == "sun") {
            ReadNumber(key, value, cse::fog::kSunRange, fog.sun);
        } else {
            return false;
        }
        if (kind != Kind::Free) {
            NoteOtherKind(key, Kind::Free);
            fog.base.reset();
            fog.falloff.reset();
            fog.sun.reset();
        }
        return true;
    }

    template <typename Value, std::size_t Count>
    void ReadWord(const yyjson_val* key, const yyjson_val* value, const Word<Value> (&words)[Count],
                  std::optional<Value>& result) {
        std::string choices;
        for (std::size_t index = 0; index < Count; ++index) {
            if (yyjson_is_str(value) && Text(value) == words[index].text) {
                result = words[index].value;
                return;
            }
            choices.append(index == 0 ? "" : index + 1 == Count ? " or " : ", ")
                .append(1, '"').append(words[index].text).append(1, '"');
        }
        Mistake(key, Quoted(Text(key)) + " must be " + choices + ".");
    }

    static bool IsWhole(const yyjson_val* value, const Range& range, int& number) {
        const double real = yyjson_get_num(value);
        if (!yyjson_is_num(value) || real != std::floor(real) || real < range.lowest || real > range.highest) {
            return false;
        }
        number = static_cast<int>(real);
        return true;
    }

    void ReadNumber(const yyjson_val* key, const yyjson_val* value, const Range& range, std::optional<int>& result) {
        int number = 0;
        if (IsWhole(value, range, number)) {
            result = number;
        } else {
            Mistake(key, Quoted(Text(key)) + " must be a whole number " + Limits(range) + ".");
        }
    }

    template <std::size_t Count>
    void ReadNumbers(const yyjson_val* key, const yyjson_val* value, const Range (&ranges)[Count],
                     std::string_view meaning, std::optional<std::array<int, Count>>& result) {
        std::array<int, Count> numbers{};
        bool valid = yyjson_is_arr(value) && yyjson_arr_size(value) == Count;
        for (std::size_t index = 0; index < Count && valid; ++index) {
            valid = IsWhole(yyjson_arr_get(value, index), ranges[index], numbers[index]);
        }
        if (valid) {
            result = numbers;
        } else {
            Mistake(key, Quoted(Text(key)) + " must be " + std::to_string(Count) + " whole numbers in brackets: " +
                std::string(meaning) + ".");
        }
    }

    void ReadDensity(const yyjson_val* key, const yyjson_val* value, Kind kind, std::optional<int>& result) {
        const Range range = cse::fog::DensityRange(kind);
        const double millionths = yyjson_get_num(value) * cse::fog::kDensityScale;
        // Not rounded first: a value just above the limit is a mistake.
        constexpr double kRoundingError = 1e-6;
        const bool tooSmall = millionths > 0.0 && millionths < 1.0 - kRoundingError;
        if (!yyjson_is_num(value) || millionths < range.lowest || millionths > range.highest + kRoundingError ||
            tooSmall) {
            Mistake(key, "\"density\" of " + std::string(KindName(kind)) + " fog must be 0 or a number from " +
                DensityText(1) + " to " + DensityText(range.highest) + ".");
            return;
        }
        result = static_cast<int>(std::lround(millionths));
    }

    void ReadBase(const yyjson_val* key, const yyjson_val* value, std::optional<Base>& result) {
        Base base;
        if (yyjson_is_str(value) && Text(value) == kAtSpawns) {
            result = base;
        } else if (IsWhole(value, cse::fog::kBaseRange, base.height)) {
            base.atSpawns = false;
            result = base;
        } else {
            Mistake(key, "\"base\" must be \"spawns\" or a whole number " + Limits(cse::fog::kBaseRange) + ".");
        }
    }

    static std::string Limits(const Range& range) {
        return "from " + std::to_string(range.lowest) + " to " + std::to_string(range.highest);
    }

    void NoteUnknown(const yyjson_val* key) {
        Note(key, "This version does not know " + Quoted(Text(key)) + " here. It is ignored.");
    }

    void NoteOtherKind(const yyjson_val* key, Kind owner) {
        Note(key, Quoted(Text(key)) + " belongs to " + std::string(KindName(owner)) + " fog. It is ignored here.");
    }

    void Mistake(const yyjson_val* key, std::string text) {
        AddMessage(true, KeyPosition(key), std::move(text));
    }

    void Note(const yyjson_val* key, std::string text) {
        AddMessage(false, KeyPosition(key), std::move(text));
    }

    // The place of the key's opening quote in the file.
    std::size_t KeyPosition(const yyjson_val* key) const {
        const char* const text = yyjson_get_str(key);
        const char* const first = m_Buffer.data();
        const std::less<const char*> before;
        if (text == nullptr || !before(first, text) || !before(text, first + m_Text.size())) {
            return 0;
        }
        return static_cast<std::size_t>(text - first) - 1;
    }

    void AddMessage(bool mistake, std::size_t position, std::string text) {
        std::size_t& count = mistake ? m_Mistakes : m_Notes;
        ++count;
        if (count > kMaxMessages) {
            return;
        }
        if (count == kMaxMessages) {
            text = mistake ? "There are more mistakes from here on." : "There are more unknown values from here on.";
        }
        const auto [line, column] = LineAndColumn(position);
        m_Messages.push_back({mistake, line, column, std::move(text)});
    }

    // Counts in the original text: reading in place changes the buffer.
    std::pair<int, int> LineAndColumn(std::size_t position) const {
        const std::string_view before = m_Text.substr(0, position);
        const auto lineEnds = std::count(before.begin(), before.end(), '\n');
        // npos + 1 is 0, the start of the first line.
        const std::size_t lineStart = before.rfind('\n') + 1;
        // Only from the start of the line: in a comment that is not UTF-8, yyjson can skip a line end.
        const std::string_view rest = m_Text.substr(lineStart);
        std::size_t line = 1;
        std::size_t column = 1;
        std::size_t character = 0;
        if (!rest.empty()) {
            yyjson_locate_pos(rest.data(), rest.size(), before.size() - lineStart, &line, &column, &character);
        }
        return {static_cast<int>(lineEnds) + 1, static_cast<int>(column)};
    }

    std::string_view m_Text;
    FeatureTable m_Table;
    std::vector<Message>& m_Messages;
    std::vector<char> m_Buffer;
    std::size_t m_Mistakes = 0;
    std::size_t m_Notes = 0;
};

struct FeatureChoice {
    Mode mode = Mode::Default;
    int version = 0;
    Origin origin = Origin::BuiltIn;
};

bool IsValid(const PluginChoices::Entry& entry, const Feature& feature) {
    const bool knownVersion =
        entry.version == 0 || (entry.version >= feature.minVersion && entry.version <= feature.maxVersion);
    return (entry.mode == Mode::Off || entry.mode == Mode::Allow || entry.mode == Mode::Require) && knownVersion;
}

FeatureChoice ChooseMode(const FeatureFile& file, const Section* map, const Feature& feature,
                         const PluginChoices& plugin) {
    const std::size_t index = IndexOf(feature);
    if (index < plugin.features.size() && IsValid(plugin.features[index], feature)) {
        return {plugin.features[index].mode, plugin.features[index].version, Origin::Plugin};
    }
    const auto named = [index](const Section& section) {
        return index < section.features.size() ? section.features[index] : std::nullopt;
    };
    if (map != nullptr && named(*map)) {
        return {*named(*map), 0, Origin::MapEntry};
    }
    if (named(file.top)) {
        return {*named(file.top), 0, Origin::File};
    }
    return {};
}

void DecideFeature(const Feature& feature, FeatureChoice choice, bool ownServer, Decision& decision) {
    if (choice.mode == Mode::Default) {
        choice.mode = ownServer && feature.allowedByDefault ? Mode::Allow : Mode::Off;
        choice.origin = Origin::BuiltIn;
    }
    decision.origins[IndexOf(feature)] = choice.origin;
    if (choice.mode == Mode::Off) {
        return;
    }
    const bool required = choice.mode == Mode::Require;
    decision.policy.choices[IndexOf(feature)] = {choice.version == 0 ? feature.maxVersion : choice.version, required};
    decision.required = decision.required || required;
}

bool IsValid(const FogChoice& choice) {
    if (choice.show == FogShow::Map || choice.show == FogShow::Off) {
        return true;
    }
    return choice.show == FogShow::On && (choice.kind == Kind::Matched || choice.kind == Kind::Free) &&
           Contains(cse::fog::DensityRange(choice.kind), choice.density) &&
           std::all_of(choice.color.begin(), choice.color.end(), [](int channel) {
               return Contains(cse::fog::kColorRange, channel);
           });
}

void Apply(const FogChoice& choice, FogSettings& settings) {
    settings.show = choice.show;
    if (choice.show != FogShow::On) {
        return;
    }
    if (choice.kind != settings.fog.kind) {
        settings.fog = Fog();
        settings.base = Base();
    }
    settings.fog.kind = choice.kind;
    settings.fog.color = choice.color;
    settings.fog.density = choice.density == 0 ? cse::fog::DefaultDensity(choice.kind) : choice.density;
}

// The map's own fog is always matched fog. Returns false when it is no fog.
bool UseMapFog(const std::optional<cse::fog::FlatFog>& mapFog, Fog& fog) {
    if (!mapFog) {
        return false;
    }
    // The game takes a density outside these limits as no fog. A number that is not one fails here too.
    const double density = static_cast<double>(mapFog->density) * cse::fog::kDensityScale;
    // The largest density as a float is a little below or above the limit.
    constexpr double kFloatError = 0.01;
    if (!(density > 0.0 && density <= cse::fog::kMatchedDensityRange.highest + kFloatError)) {
        return false;
    }
    fog.kind = Kind::Matched;
    fog.density = static_cast<int>(std::lround(density));
    for (std::size_t channel = 0; channel < fog.color.size(); ++channel) {
        fog.color[channel] =
            std::clamp(mapFog->color[channel], cse::fog::kColorRange.lowest, cse::fog::kColorRange.highest);
    }
    return fog.density > 0;
}

void DecideFog(FogSettings settings, FeatureTable table, const MapFacts& map, Decision& decision) {
    bool allowed = false;
    bool required = false;
    for (std::size_t index = 0; index < table.size; ++index) {
        if (table.data[index].fog) {
            const Choice choice = ChoiceOf(decision.policy, table.data[index].number);
            allowed = allowed || choice.version != 0;
            required = required || choice.required;
        }
    }

    Fog& fog = settings.fog;
    decision.show = settings.show;
    if (settings.show == FogShow::On && fog.density == 0) {
        decision.show = FogShow::Off;
    }
    if (decision.show == FogShow::Off || (decision.show == FogShow::Map && !(allowed && UseMapFog(map.fog, fog)))) {
        return;
    }
    fog.locked = decision.show == FogShow::On || required;
    fog.base = std::clamp(settings.base.atSpawns ? map.spawnHeight : settings.base.height,
                          cse::fog::kBaseRange.lowest, cse::fog::kBaseRange.highest);
    decision.fog = fog;
    decision.unevenFog = fog.kind == Kind::Free && allowed && !required;
}

std::string_view OriginText(Origin origin) {
    switch (origin) {
        case Origin::File:
            return kFeatureFileName;
        case Origin::MapEntry:
            return "the map's entry in cse_features.json";
        case Origin::Plugin:
            return "a plugin";
        case Origin::BuiltIn:
            break;
    }
    return "the default";
}

std::string FogText(const Decision& decision) {
    if (!decision.fog) {
        return decision.show == FogShow::Off ? "Fog: off" : "Fog: only what the map has";
    }
    const Fog& fog = *decision.fog;
    std::string text = decision.show == FogShow::On ? "Fog: on" : "Fog: the map's own";
    text.append(", ").append(KindName(fog.kind)).append(", color");
    for (const int channel : fog.color) {
        text.append(1, ' ').append(std::to_string(channel));
    }
    text.append(", density ").append(DensityText(fog.density));
    return text.append(fog.locked ? ", our players cannot turn it off" : ", players can turn it off");
}
} // namespace

std::shared_ptr<const FeatureFile> ReadFeatureFile(std::string_view text, FeatureTable table,
                                                   std::vector<Message>& messages) {
    return Reader(text, table, messages).Read();
}

std::string DefaultFeatureFile(FeatureTable table) {
    std::string text =
        "// The extended features of this server, and its fog. The server reads this file at every\n"
        "// map start and never changes it. client-features.md describes every value.\n"
        "{\n"
        "  // \"default\", \"off\", \"allow\" or \"require\". With \"require\" only players with\n"
        "  // CounterStrikeExtended can join. \"default\" is off with the AMXX module. The game's own server then\n"
        "  // allows a feature unless a line below says that it is off by default.\n"
        "  \"features\": {\n";
    for (std::size_t index = 0; index < table.size; ++index) {
        const Feature& feature = table.data[index];
        text.append("    // ").append(feature.summary).append("\n");
        if (!feature.allowedByDefault && !feature.reason.empty()) {
            text.append("    // Off by default: ").append(feature.reason).append("\n");
        }
        text.append("    \"").append(feature.name).append("\": \"default\",\n");
    }
    text +=
        "  },\n"
        "\n"
        "  // \"map\": only the fog that a map has itself. \"on\": this fog on every map. \"off\": no fog at all.\n"
        "  \"fog\": {\n"
        "    \"show\": \"map\",\n"
        "    // \"kind\": \"matched\",\n"
        "    // \"color\": [200, 190, 170],\n"
        "    // \"density\": 0.0005,\n"
        "  },\n"
        "\n"
        "  // Other values for single maps. Only one entry applies: the exact name, otherwise the\n"
        "  // longest one that fits.\n"
        "  \"maps\": {\n"
        "    // \"aim_*\": { \"fog\": { \"show\": \"off\" } },\n"
        "  },\n"
        "}\n";
    return text;
}

int SpawnHeight(std::vector<float> origins) {
    // From the origin of a standing player to the feet.
    constexpr float kFeetOffset = 36.0f;
    origins.erase(std::remove_if(origins.begin(), origins.end(), [](float height) { return !std::isfinite(height); }),
                  origins.end());
    if (origins.empty()) {
        return 0;
    }
    std::sort(origins.begin(), origins.end());
    const std::size_t middle = origins.size() / 2;
    float height = origins[middle];
    if (origins.size() % 2 == 0) {
        height = origins[middle - 1] / 2.0f + height / 2.0f;
    }
    const auto lowest = static_cast<float>(cse::fog::kBaseRange.lowest);
    const auto highest = static_cast<float>(cse::fog::kBaseRange.highest);
    return static_cast<int>(std::lround(std::clamp(height - kFeetOffset, lowest, highest)));
}

Decision Decide(const FeatureFile* file, FeatureTable table, bool ownServer, const PluginChoices& plugin,
                const MapFacts& map) {
    Decision decision;
    decision.policy.level = kLevel;
    decision.policy.choices.resize(HighestNumber(table));
    decision.origins.resize(HighestNumber(table), Origin::BuiltIn);
    if (file == nullptr) {
        return decision;
    }

    const Section* const mapSection = file->FindMap(map.name);
    for (std::size_t index = 0; index < table.size; ++index) {
        const Feature& feature = table.data[index];
        DecideFeature(feature, ChooseMode(*file, mapSection, feature, plugin), ownServer, decision);
    }

    FogSettings settings;
    Apply(file->top.fog, settings);
    if (mapSection != nullptr) {
        Apply(mapSection->fog, settings);
    }
    if (plugin.fog && IsValid(*plugin.fog)) {
        Apply(*plugin.fog, settings);
    }
    DecideFog(settings, table, map, decision);
    return decision;
}

std::vector<std::string> DescribeDecision(FeatureTable table, const Decision& decision) {
    std::vector<std::string> lines;
    if (table.size == 0) {
        lines.emplace_back("This version has no features that a server can choose.");
    }
    for (std::size_t index = 0; index < table.size; ++index) {
        const Feature& feature = table.data[index];
        const Choice choice = ChoiceOf(decision.policy, feature.number);
        std::string line(feature.name);
        if (choice.version == 0) {
            line += ": off";
        } else {
            line += (choice.required ? ": required, version " : ": allowed, version ") +
                std::to_string(choice.version);
        }
        const bool hasOrigin = IndexOf(feature) < decision.origins.size();
        const Origin origin = hasOrigin ? decision.origins[IndexOf(feature)] : Origin::BuiltIn;
        lines.push_back(line.append(" (from ").append(OriginText(origin)).append(")"));
    }
    lines.push_back(FogText(decision));
    return lines;
}

} // namespace cse::features
