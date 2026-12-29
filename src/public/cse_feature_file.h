// The server's cse_features.json: which extended features are allowed or required on a map, and its fog.
// Shared by the engine and the csextended module: standard library and yyjson only. It opens no files.
#pragma once

#include "cse_features.h"
#include "cse_fog.h"

#include <array>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace cse::features {

inline constexpr char kFeatureFileName[] = "cse_features.json";
inline constexpr std::size_t kMaxFeatureFileBytes = 64 * 1024;
inline constexpr std::size_t kMaxMapEntries = 256;

// The csextended.inc constants CseFeatureMode have the same numbers.
enum class Mode { Default = 0, Off, Allow, Require };
// The csextended.inc constants CseFogShow have the same numbers.
enum class FogShow { Map = 0, Off, On };

struct Message {
    // A mistake makes the file unusable. The rest are notes.
    bool mistake;
    // Both start at 1. Line 0 means no place in the file: the note is about a feature that the file does not name, and
    // contains the line to add. Such a note is meant to be shown once per server start, the others at every reading.
    // There are none beside a mistake.
    int line;
    int column;
    std::string text;
};

// A file that has been read and checked. It needs neither the text nor the messages any more.
class FeatureFile;

// Replaces the messages. Returns null after a mistake. Checks the top of the file and every map entry combined with it.
std::shared_ptr<const FeatureFile> ReadFeatureFile(std::string_view text, FeatureTable table,
                                                   std::vector<Message>& messages);

// The text for a missing file, with comments: every feature on "default" and fog on "map". ReadFeatureFile reads it
// without messages, so a server that cannot write the file can still use it.
std::string DefaultFeatureFile(FeatureTable table);

// From cse_set_fog. With Map and Off only show counts.
struct FogChoice {
    FogShow show = FogShow::Map;
    cse::fog::Kind kind = cse::fog::Kind::Matched;
    std::array<int, 3> color{200, 190, 170};
    // In millionths. 0 is the default of the kind.
    int density = 0;
};

// What plugins have chosen for this map. The caller checks the values first; Decide ignores a choice that is invalid.
struct PluginChoices {
    struct Entry {
        // Default leaves the choice to the file.
        Mode mode = Mode::Default;
        // 0 is the newest version that the server knows.
        int version = 0;
    };
    // The feature with number n is at n - 1. May be shorter than the table.
    std::vector<Entry> features;
    std::optional<FogChoice> fog;
};

struct MapFacts {
    std::string_view name;
    // From the map's first env_fog.
    std::optional<cse::fog::FlatFog> fog;
    // The median height of the feet over all player spawns.
    int spawnHeight = 0;
};

// The spawnHeight for these origin heights of info_player_start and info_player_deathmatch. 0 without any.
int SpawnHeight(std::vector<float> origins);

enum class Origin { BuiltIn, File, MapEntry, Plugin };

struct Decision {
    Policy policy;
    // The feature with number n is at n - 1.
    std::vector<Origin> origins;
    // At least one feature is required, so other clients than ours are refused.
    bool required = false;
    // The fog line to send, if any. Always there when show is On.
    std::optional<cse::fog::Fog> fog;
    // What to do with env_fog. On: one with ToFlatFog(*fog). Off: none. Map: leave it alone.
    FogShow show = FogShow::Map;
    // Free fog hides less from players who do not use the feature, and nobody has to use it. Worth a line per map.
    bool unevenFog = false;
};

// The file may be null: after a mistake, without an earlier version. Then nothing is allowed, whatever plugins chose,
// and the map keeps its own fog.
Decision Decide(const FeatureFile* file, FeatureTable table, bool ownServer, const PluginChoices& plugin,
                const MapFacts& map);

// The lines that cse_feature_list prints, without line ends.
std::vector<std::string> DescribeDecision(FeatureTable table, const Decision& decision);

} // namespace cse::features
