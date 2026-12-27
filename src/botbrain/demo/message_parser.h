#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "botbrain/botbrain.h"
#include "delta.h"
#include "demo_file.h"

namespace cse::botbrain::demo {

class ByteReader;

// Player slots the protocol can address (entity indices 1..MaxPlayers).
constexpr int MaxPlayers = 32;
// The client keeps this many received frames for delta compression.
constexpr std::size_t FrameHistory = 64;
// weapon_data_t slots in clientdata.
constexpr std::size_t MaxWeaponSlots = 64;

enum class EntityKind : std::uint8_t {
    Normal,
    Player,
    Custom,
};

struct PacketEntity {
    int number = 0;
    EntityKind kind = EntityKind::Normal;
    DeltaState state;
};

// One received server frame: the entities in view and the recorder's own data.
struct PacketFrame {
    bool hasEntities = false;
    std::vector<PacketEntity> entities;   // sorted by number
    DeltaState clientData;
    std::array<DeltaState, MaxWeaponSlots> weapons;
    // Netchan sequence clientData was decoded for; the slot is reused every
    // FrameHistory packets, so older data must not be taken as current.
    std::int32_t clientDataSequence = -1;
};

// HUD values from the game's user messages. Health, armor and weapon describe
// the recording player; -1 means not received yet.
struct GameMessages {
    int health = -1;
    int armor = -1;
    int weaponId = -1;
    int weaponClip = -1;
    // RoundTime value in seconds and the server time it arrived; -1 if none.
    int roundSeconds = -1;
    double roundStartedAt = 0.0;
    bool bombPlanted = false;
    std::array<std::string, MaxPlayers + 1> teams;      // by entity index
    std::array<int, MaxPlayers + 1> scoreAttributes {}; // ScoreAttrib flags by entity index
    // Grenades the recording player carries, by GrenadeSlotOf(weapon id).
    std::array<int, 3> grenades {};
};

// Slot of a grenade's weapon id in GameMessages::grenades: explosive, flash,
// smoke; -1 for other weapons.
int GrenadeSlotOf(int weaponId);

// What one server message told of grenades besides their entities, which only
// reach a client that could see them. Sounds carry the grenade's entity and
// reach farther.
enum class GrenadeSignalKind : std::uint8_t {
    Bounced,    // entity hit something; weaponId is the explosive's, or 0 for a flash or a smoke
    Burst,      // entity went off; an explosive's burst names no entity (0)
    Called,     // the thrower entity's "Fire in the hole!", which only its team hears
};

struct GrenadeSignal {
    GrenadeSignalKind kind = GrenadeSignalKind::Bounced;
    int entity = 0;
    int weaponId = 0;
    bb_vec3 origin {};
};

// ScoreAttrib flag bits sent by the game.
constexpr int ScoreAttributeDead = 1 << 0;

// Decodes the server messages of a demo's Startup and Normal frames, keeping
// what a client needs to know about players: delta descriptions, baselines,
// packet entities, clientdata and the game's HUD messages.
class MessageParser {
public:
    MessageParser();

    // Parses one frame's message. Returns false when the stream cannot be
    // followed any more; error then says why.
    bool Parse(const Frame &frame, std::string &error);

    int MaxClients() const {
        return m_maxClients;
    }

    // Entity index of the recording client, 0 before serverinfo.
    int RecorderEntity() const {
        return m_playerSlot + 1;
    }

    // True for HLTV and spectator recordings, which have no clientdata.
    bool Spectator() const {
        return m_spectator;
    }

    const std::string &LevelName() const {
        return m_levelName;
    }

    double ServerTime() const {
        return m_serverTime;
    }

    // Netchan sequence of the last parsed message.
    std::int32_t IncomingSequence() const {
        return m_incomingSequence;
    }

    std::uint64_t MessagesParsed() const {
        return m_messages;
    }

    // Whether the last parsed message carried packet entities and clientdata.
    bool EntitiesUpdated() const {
        return m_entitiesUpdated;
    }

    bool ClientDataUpdated() const {
        return m_clientDataUpdated;
    }

    // The frame the last message was decoded into.
    const PacketFrame &CurrentFrame() const {
        return m_frames[m_current];
    }

    // A registered delta description, or null before the server sent it.
    const DeltaDescription *Description(const std::string &name) const;

    // Precached model or sound resource name for a model index, or empty.
    const std::string &ModelName(int index) const;

    const GameMessages &Game() const {
        return m_game;
    }

    // What the last parsed message told of grenades, in order.
    const std::vector<GrenadeSignal> &GrenadeSignals() const {
        return m_grenadeSignals;
    }

private:
    // Network protocol of the Steam engine and of every server message layout
    // the parser reads unless noted.
    static constexpr std::int32_t CurrentProtocol = 48;

    struct UserMessage {
        std::string name;
        int size = 0;   // -1 for variable length
    };

    bool ParseCommand(ByteReader &reader, int command, std::string &error);
    bool ParseUserMessage(ByteReader &reader, int command, std::string &error);
    void HandleUserMessage(const std::string &name, const std::uint8_t *data, std::size_t size);

    bool ParseServerInfo(ByteReader &reader);
    bool ParseDeltaDescription(ByteReader &reader, std::string &error);
    bool ParseClientData(ByteReader &reader, std::string &error);
    bool ParseEvent(ByteReader &reader, std::string &error);
    bool ParseReliableEvent(ByteReader &reader, std::string &error);
    bool ParseSound(ByteReader &reader);
    bool ParseSpawnBaseline(ByteReader &reader, std::string &error);
    bool ParseTempEntity(ByteReader &reader, std::string &error);
    bool ParsePings(ByteReader &reader);
    bool ParsePacketEntities(ByteReader &reader, bool delta, std::string &error);
    bool SkipPacketEntities(BitReader &bits, std::string &error);
    bool ParseResourceList(ByteReader &reader, std::string &error);
    bool ParseHltv(ByteReader &reader);
    bool ParseVoiceInit(ByteReader &reader);

    // Runs a bit-packed section starting at the reader's position and moves
    // the reader past it, as the engine does when bit reading ends.
    template <typename Body>
    bool ReadBitSection(ByteReader &reader, Body body);

    const DeltaDescription *RequireDescription(const char *name, std::string &error) const;
    EntityKind KindFor(int number, bool custom) const;
    const DeltaDescription *DescriptionFor(EntityKind kind) const;

    std::map<std::string, DeltaDescription> m_descriptions;
    std::map<int, UserMessage> m_userMessages;
    std::vector<std::string> m_models;
    std::vector<std::string> m_sounds;
    // Slot in GameMessages::grenades by ammunition type, from WeaponList.
    std::map<int, int> m_grenadeAmmo;
    std::vector<GrenadeSignal> m_grenadeSignals;
    std::map<int, DeltaState> m_baselines;
    std::vector<DeltaState> m_instancedBaselines;
    std::array<PacketFrame, FrameHistory> m_frames;
    std::size_t m_current = 0;
    std::int32_t m_incomingSequence = 0;
    GameMessages m_game;

    // Network protocol from svc_serverinfo; protocol 48 until the server sends it.
    std::int32_t m_protocol = CurrentProtocol;
    // Whether clientdata indexes weapons with the 5 bits of servers before
    // protocol 47; the last of those servers announce 6 with the voice quality.
    bool m_legacyWeaponIndex = false;
    int m_maxClients = 0;
    int m_playerSlot = -1;
    bool m_spectator = false;
    std::string m_levelName;
    double m_serverTime = 0.0;
    std::uint64_t m_messages = 0;
    bool m_entitiesUpdated = false;
    bool m_clientDataUpdated = false;
};

} // namespace cse::botbrain::demo
