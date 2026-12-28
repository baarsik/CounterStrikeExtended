#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "vec3.h"

namespace cse::botbrain {

// Where people throw grenades on one map, learned from recordings: from where,
// to where, along which view, when in the round, which kind and for which team.
// A bot carrying grenades looks here for what people threw from where it stands
// at this time of the round. Files ("BBNPLACE", version 1) come from demo2snap
// --places; docs/bot-brain.md describes the layout.
constexpr std::uint32_t NadePlacesFileVersion = 1;
constexpr std::size_t NadePlacesHeaderBytes = 64;
constexpr std::size_t NadeThrowBytes = 20;

// A person's throw. Positions keep whole units, the view hundredths of a degree
// and the time whole seconds.
struct PersonThrow {
    Vec3 origin;    // of the player, as its state has it
    Vec3 burst;
    float pitch = 0.0f;
    float yaw = 0.0f;
    float roundSeconds = 0.0f;    // since the freeze time ended, at most 255
    int team = 0;                 // bb_team
    int weaponId = 0;             // an explosive's, a flash's or a smoke's
    bool planted = false;         // the bomb was down
    bool professional = true;     // else a player of a public server
    int recording = 0;            // tells apart the recordings of one file
};

struct NadeView {
    float pitch = 0.0f;
    float yaw = 0.0f;
};

constexpr int NadePlaceViews = 4;
constexpr float MostPublicWeight = 12.0f;

// A place people threw one kind of grenade at.
struct NadePlace {
    int weaponId = 0;
    // The burst with the most others around it.
    Vec3 burst;
    // How many of the throws went there, and what they weigh: bots are to play like
    // a mix of professionals and players of public servers, and most recordings
    // are professionals', so the others' throws count for more, up to
    // MostPublicWeight each.
    int throws = 0;
    float weight = 0.0f;
    // The views of those thrown from nearest the asker, the nearest first.
    std::array<NadeView, NadePlaceViews> views {};
    int viewCount = 0;
};

// Who asks for places, where and when.
struct NadeQuery {
    int team = 0;
    Vec3 origin;
    float roundSeconds = 0.0f;
    bool planted = false;
};

class NadePlaces {
public:
    // Reads a file from memory for a map with this CRC; on failure it stays empty.
    bool Load(const std::uint8_t *data, std::size_t size, std::uint32_t mapCrc, std::string &error);

    // Throws at a kind, team, time or place a file cannot hold are left out.
    static std::vector<std::uint8_t> Serialize(std::uint32_t mapCrc, std::uint32_t recordings,
        const std::vector<PersonThrow> &throws);

    bool Loaded() const {
        return !m_throws.empty();
    }

    std::size_t Count() const {
        return m_throws.size();
    }

    // The places people of the asker's team threw at from within reach of it at
    // about this time of the round, the most often used first, at most limit.
    // A place needs a few throws, from more than one recording.
    void Find(const NadeQuery &query, std::size_t limit, std::vector<NadePlace> &places) const;

    void Clear() {
        m_throws.clear();
        m_publicWeight = 1.0f;
    }

private:
    std::vector<PersonThrow> m_throws;
    float m_publicWeight = 1.0f;
};

} // namespace cse::botbrain
