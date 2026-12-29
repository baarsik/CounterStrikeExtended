#include "cse_server_policy.h"

#include "cmd.h"
#include "common.h"
#include "conprint.h"
#include "cse_feature_file.h"
#include "cse_server_forms.h"
#include "cvar.h"
#include "eiface.h"
#include "engine_edict.h"
#include "enginecallbacks.h"
#include "filesystem.h"
#include "gl_model.h"
#include "info.h"
#include "server.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

extern cvar_t deathmatch;

namespace {

using cse::features::Decision;
using cse::features::FeatureFile;
using cse::features::FogShow;
using cse::features::kFeatureFileName;
using cse::features::Message;
using cse::fog::FlatFog;

// The game folder, or the user's own data folder in the apps. A search in all folders would also find a file that
// another server has sent.
constexpr char kFolder[] = "GAMECONFIG";
constexpr char kTemporaryName[] = "cse_features.json.tmp";
constexpr char kFogClass[] = "env_fog";
constexpr char kDensityKey[] = "density";

// The last file without mistakes. It counts until the server is restarted.
std::shared_ptr<const FeatureFile> lastFile;
// The notes that are printed once per server start.
std::set<std::string> shownNotes;
// Empty until this map's decision.
std::optional<Decision> decision;
// What the decision sends, or empty.
std::string fogLine;
cse::features::HltvLoss reportedLoss = cse::features::HltvLoss::Nothing; // On this map.

enum class FileState { Read, Missing, Unreadable };

bool FileExists(const char* name) {
    FileFindHandle_t search = FILESYSTEM_INVALID_FIND_HANDLE;
    if (FS_FindFirst(name, &search, kFolder) == nullptr) {
        return false;
    }
    FS_FindClose(search);
    return true;
}

FileState ReadWholeFile(const char* name, std::string& text) {
    const FileHandle_t file = FS_OpenPathID(name, "rb", kFolder);
    if (file == FILESYSTEM_INVALID_HANDLE) {
        return FileExists(name) ? FileState::Unreadable : FileState::Missing;
    }
    // One byte above the limit is enough for the message that the file is too large.
    const std::size_t size = std::min<std::size_t>(FS_Size(file), cse::features::kMaxFeatureFileBytes + 1);
    text.resize(size);
    const int bytesRead = size == 0 ? 0 : FS_Read(text.data(), static_cast<int>(size), 1, file);
    FS_Close(file);
    return bytesRead == static_cast<int>(size) ? FileState::Read : FileState::Unreadable;
}

// Only for a missing file. A server that stops while writing leaves nothing behind that it would read later.
bool WriteNewFile(const std::string& text) {
    const FileHandle_t file = FS_OpenPathID(kTemporaryName, "wb", kFolder);
    if (file == FILESYSTEM_INVALID_HANDLE) {
        return false;
    }
    FS_Write(text.data(), static_cast<int>(text.size()), 1, file);
    FS_Close(file);

    // Reading it again also finds errors that appear only when the file is closed.
    std::string written;
    if (ReadWholeFile(kTemporaryName, written) == FileState::Read && written == text) {
        FS_Rename(kTemporaryName, kFeatureFileName);
    }
    if (FileExists(kFeatureFileName)) {
        return true;
    }
    FS_RemoveFile(kTemporaryName, kFolder);
    return false;
}

void PrintMessages(const std::vector<Message>& messages) {
    for (const Message& message : messages) {
        if (message.line > 0) {
            Con_Printf("%s, line %d, column %d: %s\n", kFeatureFileName, message.line, message.column,
                       message.text.c_str());
        } else if (shownNotes.insert(message.text).second) {
            Con_Printf("%s: %s\n", kFeatureFileName, message.text.c_str());
        }
    }
}

void UpdateFile() {
    const cse::features::FeatureTable table = cse::features::Features();
    std::string text;
    const FileState state = ReadWholeFile(kFeatureFileName, text);
    if (state == FileState::Missing) {
        text = cse::features::DefaultFeatureFile(table);
        if (WriteNewFile(text)) {
            Con_Printf("Created %s with the defaults.\n", kFeatureFileName);
        } else {
            Con_Printf("%s does not exist and could not be created. The defaults apply.\n", kFeatureFileName);
        }
    }

    std::shared_ptr<const FeatureFile> file;
    if (state == FileState::Unreadable) {
        Con_Printf("%s exists but cannot be read.\n", kFeatureFileName);
    } else {
        std::vector<Message> messages;
        file = cse::features::ReadFeatureFile(text, table, messages);
        PrintMessages(messages);
    }
    if (file != nullptr) {
        lastFile = file;
    } else if (lastFile != nullptr) {
        Con_Printf("The last version of %s that worked stays in use.\n", kFeatureFileName);
    } else {
        Con_Printf("Until %s works, no extended features are allowed and maps keep their own fog.\n",
                   kFeatureFileName);
    }
}

// As the game reads it: numbers that are missing are 0.
FlatFog ParseMapFog(const std::string& density, const std::string& color) {
    float channels[3] = {};
    std::sscanf(color.c_str(), "%f %f %f", &channels[0], &channels[1], &channels[2]);
    FlatFog fog{};
    fog.density = static_cast<float>(std::atof(density.c_str()));
    for (std::size_t index = 0; index < fog.color.size(); ++index) {
        // In this order, something that is not a number becomes 0.
        const float limited = std::min(std::max(0.0f, channels[index]),
                                       static_cast<float>(cse::fog::kColorRange.highest));
        fog.color[index] = static_cast<int>(limited);
    }
    return fog;
}

// The first env_fog of the map, from its entity text: the game keeps the density to itself. ED_LoadFromFile has already
// accepted this text and reads it in the same way.
std::optional<FlatFog> MapFog(const char* cursor) {
    constexpr int kNotInDeathmatch = 0x800;
    while ((cursor = COM_Parse(cursor)) != nullptr && com_token[0] == '{') {
        std::string classname;
        std::string density;
        std::string color;
        int spawnFlags = 0;
        while ((cursor = COM_Parse(cursor)) != nullptr && com_token[0] != '}') {
            std::string key = com_token;
            key.erase(key.find_last_not_of(' ') + 1);
            cursor = COM_Parse(cursor);
            if (cursor == nullptr) {
                return std::nullopt;
            }
            if (key == "classname") {
                classname = com_token;
            } else if (key == kDensityKey) {
                density = com_token;
            } else if (key == "rendercolor") {
                color = com_token;
            } else if (key == "spawnflags") {
                spawnFlags = std::atoi(com_token);
            }
        }
        const bool leftOut = deathmatch.value != 0.0f && (spawnFlags & kNotInDeathmatch) != 0;
        if (classname == kFogClass && !leftOut) {
            return ParseMapFog(density, color);
        }
    }
    return std::nullopt;
}

template <typename Visitor>
void ForEachEntity(const Visitor& visitor) {
    for (int index = svs.maxclients + 1; index < sv.num_edicts; ++index) {
        edict_t* const entity = &sv.edicts[index];
        if (entity->free || (entity->v.flags & FL_KILLME) != 0 || entity->v.classname == 0) {
            continue;
        }
        visitor(entity, CseStringAddress(pr_strings, entity->v.classname));
    }
}

int MapSpawnHeight() {
    std::vector<float> origins;
    ForEachEntity([&origins](const edict_t* entity, const char* classname) {
        if (std::strcmp(classname, "info_player_start") == 0 ||
            std::strcmp(classname, "info_player_deathmatch") == 0) {
            origins.push_back(entity->v.origin[2]);
        }
    });
    return cse::features::SpawnHeight(std::move(origins));
}

// ED_Alloc ends the server when there is no room. It uses an entity again that was removed while the map was loading.
bool HasRoomForEntity() {
    if (sv.num_edicts < sv.max_edicts) {
        return true;
    }
    return std::any_of(sv.edicts + svs.maxclients + 1, sv.edicts + sv.num_edicts, [](const edict_t& entity) {
        constexpr float kLoadingSeconds = 2.0f;
        return entity.free && entity.freetime < kLoadingSeconds;
    });
}

bool SetFog(edict_t* entity, const FlatFog& fog) {
    for (std::size_t index = 0; index < fog.color.size(); ++index) {
        entity->v.rendercolor[index] = static_cast<float>(fog.color[index]);
    }
    char density[32];
    std::snprintf(density, sizeof(density), "%.7f", static_cast<double>(fog.density));
    KeyValueData data = {const_cast<char*>(kFogClass), const_cast<char*>(kDensityKey), density, 0};
    gEntityInterface.pfnKeyValue(entity, &data);
    return data.fHandled != 0;
}

bool CreateFog(const FlatFog& fog) {
    edict_t* const entity = HasRoomForEntity() ? CreateNamedEntity(AllocEngineString(kFogClass)) : nullptr;
    if (entity == nullptr) {
        return false;
    }
    if (SetFog(entity, fog) && gEntityInterface.pfnSpawn(entity) >= 0 && (entity->v.flags & FL_KILLME) == 0) {
        return true;
    }
    ED_Free(entity);
    return false;
}

// The game library sends the values of the first env_fog to every player who joins.
void ApplyFog() {
    if (decision->show == FogShow::Map) {
        return;
    }
    std::vector<edict_t*> fogEntities;
    ForEachEntity([&fogEntities](edict_t* entity, const char* classname) {
        if (std::strcmp(classname, kFogClass) == 0) {
            fogEntities.push_back(entity);
        }
    });
    const bool wanted = decision->show == FogShow::On && decision->fog;
    for (std::size_t index = wanted ? 1 : 0; index < fogEntities.size(); ++index) {
        ED_Free(fogEntities[index]);
    }
    if (!wanted) {
        return;
    }
    const FlatFog fog = cse::fog::ToFlatFog(*decision->fog);
    if (!(fogEntities.empty() ? CreateFog(fog) : SetFog(fogEntities.front(), fog))) {
        Con_Printf("The game could not create its fog. Only players with CounterStrikeExtended see the fog.\n");
    }
}

void ListFeatures_f() {
    if (!sv.active || !decision) {
        Con_Printf("Extended features need a running multiplayer game of Counter-Strike or Condition Zero.\n");
        return;
    }
    if (!lastFile) {
        Con_Printf("%s has a mistake or cannot be read, so this map allows no features and keeps its own fog.\n",
                   kFeatureFileName);
    }
    for (const std::string& line : cse::features::DescribeDecision(cse::features::Features(), *decision)) {
        Con_Printf("%s\n", line.c_str());
    }
}

} // namespace

void SV_InitCsePolicy() {
    Cmd_AddCommand(const_cast<char*>("cse_feature_list"), ListFeatures_f);
}

void SV_ClearCsePolicy() {
    decision.reset();
    fogLine.clear();
    reportedLoss = cse::features::HltvLoss::Nothing;
}

void SV_DecideCsePolicy() {
    if (svs.maxclients <= 1 || !(g_bIsCStrike || g_bIsCZero)) {
        return;
    }
    UpdateFile();

    cse::features::MapFacts map;
    map.name = sv.name;
    map.fog = MapFog(sv.worldmodel->entities);
    map.spawnHeight = MapSpawnHeight();
    constexpr bool kOwnServer = true;
    decision = cse::features::Decide(lastFile.get(), cse::features::Features(), kOwnServer, {}, map);
    if (decision->fog) {
        fogLine = cse::fog::WriteFogLine(*decision->fog);
    }
    if (decision->unevenFog) {
        Con_Printf("Players who use the feature for free fog usually see distant players less clearly than others do. "
                   "\"require\" in %s makes it equal.\n", kFeatureFileName);
    }
    ApplyFog();
}

const char* SV_CseRefusal(const client_s& client) {
    if (!decision || !decision->required || client.fakeclient || client.proxy ||
        client.netchan.remote_address.type == NA_LOOPBACK) {
        return nullptr;
    }
    const std::string marker = Info_ValueForKey(client.userinfo, cse::features::kClientKey);
    return cse::features::JoinRefusal(marker, Info_ValueForKey(client.userinfo, cse::forms::kLegacyCapabilityKey));
}

std::string SV_CsePolicyCommand(const char* userinfo) {
    if (!decision || cse::features::ClientLevel(Info_ValueForKey(userinfo, cse::features::kClientKey)) == 0) {
        return {};
    }
    return cse::features::PolicyCommand(decision->policy, fogLine);
}

std::string SV_CseHltvServerinfoCommand() {
    if (!decision) {
        return {};
    }
    const cse::features::HltvCommand command =
        cse::features::HltvServerinfoCommand(Info_Serverinfo(), decision->policy, fogLine);
    if (command.Loss() > reportedLoss) {
        reportedLoss = command.Loss();
        Con_Printf(command.Loss() == cse::features::HltvLoss::Everything
            ? "serverinfo is too long for HLTV. Its viewers can use no extended features on this map.\n"
            : "serverinfo is too long for HLTV. Its viewers do not get this server's fog values on this map.\n");
    }
    return command.text;
}
