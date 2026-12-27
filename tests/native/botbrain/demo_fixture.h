#pragma once

// A small made-up demo of a protocol 48 server, message by message, for tests
// that read whole demos: a recorder and a teammate, or HLTV watching both, the
// grenades in sight, and what the game tells of grenades.

#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <string>
#include <vector>

#include "demo/delta.h"
#include "demo/demo_file.h"

namespace demo_fixture {

using cse::botbrain::demo::FrameType;

constexpr int Recorder = 1;
constexpr int Mate = 2;
constexpr std::uint32_t FlashModel = 1;
constexpr std::uint32_t ExplosiveModel = 2;
constexpr std::uint32_t MoveTypeToss = 6;     // lies about to be picked up
constexpr std::uint32_t MoveTypeBounce = 10;  // flies

using Bytes = std::vector<std::uint8_t>;

template <typename Value>
void Put(Bytes &out, const Value &value) {
    const auto *begin = reinterpret_cast<const std::uint8_t *>(&value);
    out.insert(out.end(), begin, begin + sizeof(value));
}

inline void PutString(Bytes &out, const std::string &value) {
    out.insert(out.end(), value.begin(), value.end());
    out.push_back(0);
}

// Writes bits least significant first, like the engine.
class Bits {
public:
    Bits &Add(std::uint32_t value, int count) {
        constexpr int ByteBits = 8;
        for (int index = 0; index < count; index++) {
            if (m_bit % ByteBits == 0) {
                m_bytes.push_back(0);
            }

            const std::uint32_t bit = (value >> index) & 1u;
            m_bytes.back() = static_cast<std::uint8_t>(m_bytes.back() | (bit << (m_bit % ByteBits)));
            m_bit++;
        }

        return *this;
    }

    Bits &Text(const std::string &value) {
        for (const char character : value) {
            Add(static_cast<std::uint8_t>(character), 8);
        }

        return Add(0, 8);
    }

    void AppendTo(Bytes &out) const {
        out.insert(out.end(), m_bytes.begin(), m_bytes.end());
    }

private:
    Bytes m_bytes;
    int m_bit = 0;
};

struct Field {
    const char *name;
    std::uint32_t type;
    int bits;
};

// Every delta sends all fields of its description, each at its own four bytes.
constexpr Field EntityFields[] = {
    { "origin[0]", cse::botbrain::demo::DeltaFloat | cse::botbrain::demo::DeltaSigned, 16 },
    { "modelindex", cse::botbrain::demo::DeltaInteger, 10 },
    { "movetype", cse::botbrain::demo::DeltaInteger, 4 },
    { "owner", cse::botbrain::demo::DeltaInteger, 5 },
};
constexpr Field ClientFields[] = {
    { "health", cse::botbrain::demo::DeltaInteger, 10 },
};

class Demo {
public:
    explicit Demo(bool hltv) : m_hltv(hltv), m_demo(sizeof(cse::demo::LegacyDemoHeader), 0) {
        constexpr std::uint8_t SvcServerInfo = 11;
        constexpr std::uint8_t SvcHltv = 50;
        constexpr std::uint8_t MaxClients = 8;
        constexpr std::size_t ClientDllHashBytes = 16;
        if (hltv) {
            constexpr std::uint8_t HltvActive = 0;
            m_message.insert(m_message.end(), { SvcHltv, HltvActive });
        }

        m_message.push_back(SvcServerInfo);
        Put(m_message, NetProtocol);
        Put(m_message, std::int32_t { 1 });
        Put(m_message, std::int32_t { 0 });
        m_message.insert(m_message.end(), ClientDllHashBytes, 0);
        m_message.insert(m_message.end(), { MaxClients, Recorder - 1, 0 });
        PutString(m_message, "cstrike");
        PutString(m_message, "test server");
        PutString(m_message, "maps/de_test.bsp");
        PutString(m_message, "");
        m_message.push_back(0);
        for (const char *name : { "entity_state_t", "entity_state_player_t", "custom_entity_state_t" }) {
            Describe(name, EntityFields, sizeof(EntityFields) / sizeof(EntityFields[0]));
        }

        for (const char *name : { "clientdata_t", "weapon_data_t" }) {
            Describe(name, ClientFields, sizeof(ClientFields) / sizeof(ClientFields[0]));
        }

        PutModels();
        std::uint8_t number = FirstUserMessage;
        for (const char *name : { "TeamInfo", "WeaponList", "AmmoX", "SendAudio" }) {
            constexpr std::uint8_t SvcNewUserMessage = 39;
            constexpr std::uint8_t VariableSize = 255;
            constexpr std::size_t NameBytes = 16;
            m_message.insert(m_message.end(), { SvcNewUserMessage, number, VariableSize });
            std::string padded(name);
            padded.resize(NameBytes);
            m_message.insert(m_message.end(), padded.begin(), padded.end());
            number++;
        }

        for (const int player : { Recorder, Mate }) {
            Tell(TeamInfo, { static_cast<std::uint8_t>(player), 'C', 'T', 0 });
        }

        // An empty name, the ammunition, four bytes, the slot's place, the weapon, flags.
        for (const int id : { 4, 25, 9 }) {
            const auto weapon = static_cast<std::uint8_t>(id);
            Tell(WeaponList, { 0, weapon, 1, 255, 255, 3, 1, weapon, 0 });
        }

        PutFrame(FrameType::Startup, 0.0f);
    }

    // What the next message tells. The ammunition is numbered like the weapon.
    void Count(int weaponId, int count) {
        Tell(AmmoX, { static_cast<std::uint8_t>(weaponId), static_cast<std::uint8_t>(count) });
    }

    void Call(int thrower) {
        Bytes data { static_cast<std::uint8_t>(thrower) };
        PutString(data, "%!MRAD_FIREINHOLE");
        Tell(SendAudio, data);
    }

    void See(int entity, std::uint32_t model, std::uint32_t moveType, int owner, int x) {
        m_seen.push_back({ entity, model, moveType, owner, x });
    }

    // Sends what was told, the players and the grenades seen. Everybody
    // stands at the origin.
    void Send(float time, bool recorderAlive = true) {
        constexpr std::uint8_t SvcTime = 7;
        constexpr std::uint8_t SvcClientData = 15;
        constexpr std::uint8_t SvcPacketEntities = 40;
        constexpr std::uint32_t FullHealth = 100;
        m_message.push_back(SvcTime);
        Put(m_message, time);
        if (!m_hltv) {
            // From no earlier frame, the health, and no weapons.
            m_message.push_back(SvcClientData);
            Bits client;
            client.Add(0, 1).Add(1, MaskCountBits).Add(1, MaskBits);
            client.Add(recorderAlive ? FullHealth : 0, ClientFields[0].bits).Add(0, 1);
            client.AppendTo(m_message);
        }

        m_message.insert(m_message.end(), { SvcPacketEntities, 0, 0 });
        Bits entities;
        if (m_hltv) {
            PutEntity(entities, { Recorder, 0, 0, 0, 0 });
        }

        PutEntity(entities, { Mate, 0, 0, 0, 0 });
        for (const Entity &entity : m_seen) {
            PutEntity(entities, entity);
        }

        constexpr int EndBits = 16;
        entities.Add(0, EndBits).AppendTo(m_message);
        m_seen.clear();
        PutFrame(FrameType::Normal, time);
    }

    // The file: one segment with every message.
    Bytes Finish() const {
        Bytes demo = m_demo;
        cse::demo::LegacyDemoEntry entry {};
        entry.nOffset = static_cast<std::int32_t>(sizeof(cse::demo::LegacyDemoHeader));
        entry.nFileLength = static_cast<std::int32_t>(demo.size()) - entry.nOffset;
        cse::demo::LegacyDemoHeader header {};
        std::memcpy(header.szFileStamp, "HLDEMO", sizeof("HLDEMO"));
        header.nDemoProtocol = 5;
        header.nNetProtocolVersion = NetProtocol;
        std::strcpy(header.szMapName, "de_test");
        header.nDirectoryOffset = static_cast<std::int32_t>(demo.size());
        std::memcpy(demo.data(), &header, sizeof(header));
        Put(demo, std::int32_t { 1 });
        Put(demo, entry);
        return demo;
    }

private:
    struct Entity {
        int number;
        std::uint32_t model;
        std::uint32_t moveType;
        int owner;
        int x;
    };

    static constexpr std::int32_t NetProtocol = 48;
    static constexpr int MaskCountBits = 3;
    static constexpr int MaskBits = 8;
    static constexpr std::uint8_t FirstUserMessage = 64;
    static constexpr std::uint8_t TeamInfo = FirstUserMessage;
    static constexpr std::uint8_t WeaponList = FirstUserMessage + 1;
    static constexpr std::uint8_t AmmoX = FirstUserMessage + 2;
    static constexpr std::uint8_t SendAudio = FirstUserMessage + 3;

    void Tell(std::uint8_t number, const Bytes &data) {
        m_message.insert(m_message.end(), { number, static_cast<std::uint8_t>(data.size()) });
        m_message.insert(m_message.end(), data.begin(), data.end());
    }

    void Describe(const char *name, const Field *fields, std::size_t count) {
        constexpr std::uint8_t SvcDeltaDescription = 14;
        constexpr std::uint32_t AllMetaFields = 0x7F;
        constexpr std::uint32_t FieldBytes = 4;
        constexpr std::uint32_t NoMultiplier = 4000;
        m_message.push_back(SvcDeltaDescription);
        PutString(m_message, name);
        Bits bits;
        bits.Add(static_cast<std::uint32_t>(count), 16);
        for (std::size_t index = 0; index < count; index++) {
            const Field &field = fields[index];
            bits.Add(1, MaskCountBits).Add(AllMetaFields, MaskBits).Add(field.type, 32).Text(field.name);
            bits.Add(static_cast<std::uint32_t>(index) * FieldBytes, 16).Add(FieldBytes, 8);
            bits.Add(static_cast<std::uint32_t>(field.bits), 8).Add(NoMultiplier, 32).Add(NoMultiplier, 32);
        }

        bits.AppendTo(m_message);
    }

    void PutModels() {
        constexpr std::uint8_t SvcResourceList = 43;
        constexpr std::uint32_t ModelResource = 2;
        constexpr int CountBits = 12;
        constexpr int TypeBits = 4;
        constexpr int IndexBits = 12;
        // Size, flags, and whether the entry has data of its own.
        constexpr int RestBits = 24 + 3 + 1;
        m_message.push_back(SvcResourceList);
        Bits bits;
        bits.Add(2, CountBits);
        bits.Add(ModelResource, TypeBits).Text("models/w_flashbang.mdl").Add(FlashModel, IndexBits).Add(0, RestBits);
        bits.Add(ModelResource, TypeBits).Text("models/w_hegrenade.mdl").Add(ExplosiveModel, IndexBits);
        bits.Add(0, RestBits).Add(0, 1).AppendTo(m_message);
    }

    static void PutEntity(Bits &bits, const Entity &entity) {
        constexpr int NumberBits = 11;
        constexpr std::uint32_t AllFields = 0x0F;
        // The number is given; no custom entity, no other entity's baseline.
        bits.Add(0, 1).Add(1, 1).Add(static_cast<std::uint32_t>(entity.number), NumberBits).Add(0, 2);
        bits.Add(1, MaskCountBits).Add(AllFields, MaskBits);
        bits.Add(entity.x < 0 ? 1 : 0, 1);
        bits.Add(static_cast<std::uint32_t>(entity.x < 0 ? -entity.x : entity.x), EntityFields[0].bits - 1);
        bits.Add(entity.model, EntityFields[1].bits).Add(entity.moveType, EntityFields[2].bits);
        bits.Add(static_cast<std::uint32_t>(entity.owner), EntityFields[3].bits);
    }

    void PutFrame(FrameType type, float time) {
        constexpr std::size_t OtherNetchanBytes = 6 * sizeof(std::int32_t);
        m_demo.push_back(static_cast<std::uint8_t>(type));
        Put(m_demo, time);
        Put(m_demo, m_sequence);
        Put(m_demo, cse::demo::LegacyDemoFrame {});
        Put(m_demo, m_sequence);
        m_demo.insert(m_demo.end(), OtherNetchanBytes, 0);
        Put(m_demo, static_cast<std::int32_t>(m_message.size()));
        m_demo.insert(m_demo.end(), m_message.begin(), m_message.end());
        m_message.clear();
        m_sequence++;
    }

    bool m_hltv;
    Bytes m_demo;
    Bytes m_message;
    std::vector<Entity> m_seen;
    std::int32_t m_sequence = 1;
};

} // namespace demo_fixture
