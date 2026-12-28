// Bit reading, delta decoding and server message parsing checks on synthetic
// messages encoded the way a protocol 48 server writes them.

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "demo/bit_reader.h"
#include "demo/byte_reader.h"
#include "demo/delta.h"
#include "demo/message_parser.h"
#include "demo/snapshot_builder.h"

namespace {

using namespace cse::botbrain::demo;

int g_failures = 0;

void Check(bool condition, const char *expression, int line) {
    if (!condition) {
        std::fprintf(stderr, "demo_parser_tests.cpp:%d: check failed: %s\n", line, expression);
        g_failures++;
    }
}

#define CHECK(expression) Check((expression), #expression, __LINE__)

bool Near(double value, double expected) {
    constexpr double Tolerance = 0.01;
    return std::fabs(value - expected) <= Tolerance;
}

// Writes bits least significant first, like the engine.
class BitWriter {
public:
    void Bits(std::uint32_t value, int count) {
        for (int index = 0; index < count; index++) {
            if (m_bit % BitsPerByte == 0) {
                m_bytes.push_back(0);
            }

            if (((value >> index) & 1u) != 0) {
                m_bytes.back() = static_cast<std::uint8_t>(m_bytes.back() | (1u << (m_bit % BitsPerByte)));
            }

            m_bit++;
        }
    }

    void Bit(bool value) {
        Bits(value ? 1u : 0u, 1);
    }

    void SignedBits(std::int32_t value, int count) {
        Bit(value < 0);
        Bits(static_cast<std::uint32_t>(value < 0 ? -value : value), count - 1);
    }

    void String(const std::string &value) {
        constexpr int CharacterBits = 8;
        for (const char character : value) {
            Bits(static_cast<std::uint8_t>(character), CharacterBits);
        }

        Bits(0, CharacterBits);
    }

    // Appends the bytes the section occupies, at least one, to out.
    void FlushTo(std::vector<std::uint8_t> &out) const {
        if (m_bytes.empty()) {
            out.push_back(0);
            return;
        }

        out.insert(out.end(), m_bytes.begin(), m_bytes.end());
    }

private:
    static constexpr std::size_t BitsPerByte = 8;
    std::vector<std::uint8_t> m_bytes;
    std::size_t m_bit = 0;
};

struct TestField {
    const char *name;
    std::uint32_t type;
    int bits;
    float premultiply;
    int offset;
};

// Bit widths of the protocol's bit-packed fields.
constexpr int MaskCountBits = 3;
constexpr int MaskByteBits = 8;
constexpr int PacketEndBits = 16;
constexpr int EntityNumberBits = 11;
constexpr int ResourceCountBits = 12;
constexpr int ResourceTypeBits = 4;
constexpr int ResourceIndexBits = 12;
constexpr int ResourceSizeBits = 24;
constexpr int ResourceFlagBits = 3;
constexpr int CoordIntegerBits = 12;
constexpr int CoordFractionBits = 3;
constexpr std::uint32_t SingleMaskByte = 1;

// Engine offsets in entity_state_t.
constexpr int OriginOffset = 16;
constexpr int AnglesOffset = 28;
constexpr int WeaponModelOffset = 180;
constexpr int UseHullOffset = 200;
constexpr int FloatBytes = 4;
constexpr int OriginBits = 24;
constexpr float OriginScale = 8.0f;
constexpr int AngleBits = 16;
constexpr int ModelBits = 10;

const TestField PlayerFields[] = {
    { "origin[0]", DeltaFloat | DeltaSigned, OriginBits, OriginScale, OriginOffset },
    { "origin[1]", DeltaFloat | DeltaSigned, OriginBits, OriginScale, OriginOffset + FloatBytes },
    { "origin[2]", DeltaFloat | DeltaSigned, OriginBits, OriginScale, OriginOffset + 2 * FloatBytes },
    { "angles[0]", DeltaAngle, AngleBits, 1.0f, AnglesOffset },
    { "angles[1]", DeltaAngle, AngleBits, 1.0f, AnglesOffset + FloatBytes },
    { "weaponmodel", DeltaInteger, ModelBits, 1.0f, WeaponModelOffset },
    { "usehull", DeltaInteger, 1, 1.0f, UseHullOffset },
};

constexpr std::size_t OriginXField = 0;
constexpr std::size_t PitchField = 3;
constexpr std::size_t YawField = 4;
constexpr std::size_t WeaponModelField = 5;
constexpr std::size_t UseHullField = 6;

// Server message numbers used below.
constexpr std::uint8_t SvcSound = 6;
constexpr std::uint8_t SvcTime = 7;
constexpr std::uint8_t SvcServerInfo = 11;
constexpr std::uint8_t SvcDeltaDescription = 14;
constexpr std::uint8_t SvcClientData = 15;
constexpr std::uint8_t SvcTempEntity = 23;
constexpr std::uint8_t SvcNewUserMsg = 39;
constexpr std::uint8_t SvcPacketEntities = 40;
constexpr std::uint8_t SvcDeltaPacketEntities = 41;
constexpr std::uint8_t SvcResourceList = 43;
constexpr std::uint8_t SvcHltv = 50;
constexpr std::uint8_t SvcVoiceInit = 52;
constexpr std::uint8_t SvcSendExtraInfo = 54;
constexpr std::uint8_t TeamInfoMessage = 64;
constexpr std::uint8_t ScoreAttribMessage = 65;
constexpr std::uint8_t ScoreAttribSize = 2;
constexpr std::uint8_t ScoreAttribDead = 1;
constexpr std::uint8_t VariableSize = 255;
constexpr std::uint32_t ModelResource = 2;
constexpr std::uint32_t AkModelIndex = 5;

void PutString(std::vector<std::uint8_t> &out, const std::string &value) {
    out.insert(out.end(), value.begin(), value.end());
    out.push_back(0);
}

void PutS32(std::vector<std::uint8_t> &out, std::int32_t value) {
    for (int index = 0; index < 4; index++) {
        out.push_back(static_cast<std::uint8_t>(static_cast<std::uint32_t>(value) >> (index * 8)));
    }
}

void PutF32(std::vector<std::uint8_t> &out, float value) {
    std::int32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    PutS32(out, bits);
}

void PutDeltaDescription(std::vector<std::uint8_t> &out, const char *name, const TestField *fields,
    std::size_t count) {
    constexpr int MetaFieldCountBits = 16;
    constexpr int TypeBits = 32;
    constexpr int OffsetBits = 16;
    constexpr int SmallBits = 8;
    constexpr int MultiplierBits = 32;
    constexpr float MultiplierScale = 4000.0f;
    constexpr std::uint32_t AllMetaFields = 0x7F;

    out.push_back(SvcDeltaDescription);
    PutString(out, name);
    BitWriter bits;
    bits.Bits(static_cast<std::uint32_t>(count), MetaFieldCountBits);
    for (std::size_t index = 0; index < count; index++) {
        const TestField &field = fields[index];
        bits.Bits(SingleMaskByte, MaskCountBits);
        bits.Bits(AllMetaFields, MaskByteBits);
        bits.Bits(field.type, TypeBits);
        bits.String(field.name);
        bits.Bits(static_cast<std::uint32_t>(field.offset), OffsetBits);
        bits.Bits(FloatBytes, SmallBits);
        bits.Bits(static_cast<std::uint32_t>(field.bits), SmallBits);
        bits.Bits(static_cast<std::uint32_t>(field.premultiply * MultiplierScale), MultiplierBits);
        bits.Bits(static_cast<std::uint32_t>(MultiplierScale), MultiplierBits);
    }

    bits.FlushTo(out);
}

// A player delta that sends the given fields of PlayerFields.
void PutPlayerDelta(BitWriter &bits, float originX, float pitchAngle, float yaw, bool sendModel, bool ducking) {
    constexpr float FullCircle = 360.0f;
    constexpr float AngleSteps = 65536.0f;
    std::uint32_t mask = (1u << OriginXField) | (1u << PitchField) | (1u << YawField) | (1u << UseHullField);
    if (sendModel) {
        mask |= 1u << WeaponModelField;
    }

    bits.Bits(SingleMaskByte, MaskCountBits);
    bits.Bits(mask, MaskByteBits);
    bits.SignedBits(static_cast<std::int32_t>(originX * OriginScale), OriginBits);
    bits.Bits(static_cast<std::uint32_t>(pitchAngle / FullCircle * AngleSteps), AngleBits);
    bits.Bits(static_cast<std::uint32_t>(yaw / FullCircle * AngleSteps), AngleBits);
    if (sendModel) {
        bits.Bits(AkModelIndex, ModelBits);
    }

    bits.Bits(ducking ? 1u : 0u, 1);
}

Frame MessageFrame(FrameType type, std::int32_t sequence, const std::vector<std::uint8_t> &message) {
    Frame frame;
    frame.type = type;
    frame.netchan.incomingSequence = sequence;
    frame.message = message.data();
    frame.messageSize = message.size();
    return frame;
}

void TestBitReader() {
    const std::uint8_t bytes[] = { 0xB5, 0x01, 0xFF };
    BitReader bits(bytes, sizeof(bytes));
    CHECK(bits.BytesConsumed() == 1);
    CHECK(bits.PeekBits(4) == 0x5);
    CHECK(bits.ReadBits(4) == 0x5);
    CHECK(bits.ReadBits(0) == 0);
    CHECK(bits.ReadSignedBits(4) == -5);
    CHECK(bits.BytesConsumed() == 1);
    CHECK(bits.ReadBit());
    CHECK(bits.BytesConsumed() == 2);
    CHECK(!bits.Overflowed());
    bits.ReadBits(32);
    CHECK(bits.Overflowed());

    BitWriter writer;
    writer.Bits(1, 1);
    writer.Bits(1, 1);
    writer.Bit(true);
    writer.Bits(100, CoordIntegerBits);
    writer.Bits(4, CoordFractionBits);
    std::vector<std::uint8_t> coord;
    writer.FlushTo(coord);
    BitReader coordReader(coord.data(), coord.size());
    CHECK(Near(coordReader.ReadCoord(), -100.5));

    const std::uint8_t strings[] = { 'a', 0xFF, 'b', 0 };
    ByteReader reader(strings, sizeof(strings));
    CHECK(reader.ReadString() == "a");
    CHECK(reader.ReadString() == "b");
}

void TestDelta() {
    std::vector<std::uint8_t> message;
    PutDeltaDescription(message, "entity_state_player_t", PlayerFields, sizeof(PlayerFields) / sizeof(PlayerFields[0]));

    ByteReader reader(message.data(), message.size());
    CHECK(reader.ReadU8() == SvcDeltaDescription);
    CHECK(reader.ReadString() == "entity_state_player_t");
    BitReader bits(message.data() + reader.Position(), reader.Remaining());
    DeltaDescription description;
    CHECK(ReadDeltaDescription(bits, "entity_state_player_t", description));
    CHECK(description.Fields().size() == sizeof(PlayerFields) / sizeof(PlayerFields[0]));
    const DeltaField *origin = description.Find("origin[0]");
    CHECK(origin != nullptr && origin->offset == OriginOffset && origin->bits == OriginBits);
    CHECK(origin != nullptr && Near(origin->premultiply, OriginScale) && Near(origin->postmultiply, 1.0));

    BitWriter delta;
    PutPlayerDelta(delta, -1234.5f, 350.0f, 90.0f, true, true);
    std::vector<std::uint8_t> encoded;
    delta.FlushTo(encoded);
    BitReader deltaBits(encoded.data(), encoded.size());
    DeltaState state;
    CHECK(description.Decode(deltaBits, DeltaState(), state, EntityStateBytes, 0.0));
    CHECK(state.size() == EntityStateBytes);
    const DeltaView view(&description, &state);
    CHECK(Near(view.Number("origin[0]"), -1234.5));
    CHECK(Near(view.Number("angles[0]"), 350.0));
    CHECK(Near(view.Number("weaponmodel"), AkModelIndex));
    CHECK(view.Number("usehull") == 1.0);
    CHECK(view.Number("missing", -7.0) == -7.0);

    // A second delta that sends nothing keeps every value.
    BitWriter empty;
    empty.Bits(0, MaskCountBits);
    std::vector<std::uint8_t> emptyBytes;
    empty.FlushTo(emptyBytes);
    BitReader emptyBits(emptyBytes.data(), emptyBytes.size());
    DeltaState next;
    CHECK(description.Decode(emptyBits, state, next, EntityStateBytes, 0.0));
    CHECK(next == state);
}

void TestWeaponModels() {
    CHECK(WeaponIdForModel("models/p_ak47.mdl") == 28);
    CHECK(WeaponIdForModel("models/p_mp5.mdl") == 19);
    CHECK(WeaponIdForModel("models/shield/p_shield_usp.mdl") == 16);
    CHECK(WeaponIdForModel("models/player.mdl") == 0);
    CHECK(WeaponIdForModel("") == 0);

    CHECK(MapNameForLevel("maps/de_dust2.bsp") == "de_dust2");
    CHECK(MapNameForLevel("de_dust2") == "de_dust2");
    CHECK(MapNameForLevel("maps/de_dust2.bsp.bak") == "de_dust2.bsp.bak");
}

// The sign-on of a current server, or of an early Steam server (protocol 47)
// with VAC on, which adds a length byte, a 4-byte block and a 16-byte hash
// after the VAC byte.
std::vector<std::uint8_t> StartupMessage(bool earlySteamVac = false) {
    constexpr std::size_t ClientDllHashBytes = 16;
    constexpr std::uint8_t EarlySteamVacBlockBytes = 4;
    constexpr std::size_t VacHashBytes = 16;
    constexpr std::uint8_t MaxClients = 8;
    constexpr std::uint8_t RecorderSlot = 1;
    constexpr std::size_t UserMessageNameBytes = 16;

    std::vector<std::uint8_t> message;
    message.push_back(SvcServerInfo);
    constexpr std::int32_t NetProtocol = 48;
    constexpr std::int32_t EarlySteamProtocol = 47;
    constexpr std::int32_t SpawnCount = 1;
    constexpr std::int32_t MapCrc = 0;
    PutS32(message, earlySteamVac ? EarlySteamProtocol : NetProtocol);
    PutS32(message, SpawnCount);
    PutS32(message, MapCrc);
    message.insert(message.end(), ClientDllHashBytes, 0);
    message.push_back(MaxClients);
    message.push_back(RecorderSlot);
    message.push_back(0);
    PutString(message, "cstrike");
    PutString(message, "test server");
    PutString(message, "maps/de_test.bsp");
    PutString(message, "");
    message.push_back(earlySteamVac ? 1 : 0);
    if (earlySteamVac) {
        // Bytes that read as messages if they were not skipped.
        message.push_back(EarlySteamVacBlockBytes);
        message.insert(message.end(), EarlySteamVacBlockBytes + VacHashBytes, SvcNewUserMsg);
    }

    const std::size_t playerCount = sizeof(PlayerFields) / sizeof(PlayerFields[0]);
    PutDeltaDescription(message, "entity_state_player_t", PlayerFields, playerCount);
    PutDeltaDescription(message, "entity_state_t", PlayerFields, 1);
    PutDeltaDescription(message, "custom_entity_state_t", PlayerFields, 1);

    message.push_back(SvcNewUserMsg);
    message.push_back(TeamInfoMessage);
    message.push_back(VariableSize);
    char name[UserMessageNameBytes] {};
    std::strcpy(name, "TeamInfo");
    message.insert(message.end(), name, name + UserMessageNameBytes);

    message.push_back(SvcNewUserMsg);
    message.push_back(ScoreAttribMessage);
    message.push_back(ScoreAttribSize);
    char scoreName[UserMessageNameBytes] {};
    std::strcpy(scoreName, "ScoreAttrib");
    message.insert(message.end(), scoreName, scoreName + UserMessageNameBytes);

    message.push_back(SvcResourceList);
    BitWriter resources;
    resources.Bits(1, ResourceCountBits);
    resources.Bits(ModelResource, ResourceTypeBits);
    resources.String("models/p_ak47.mdl");
    resources.Bits(AkModelIndex, ResourceIndexBits);
    resources.Bits(0, ResourceSizeBits);
    resources.Bits(0, ResourceFlagBits);
    resources.Bit(false);
    resources.Bit(false);
    resources.FlushTo(message);

    message.push_back(TeamInfoMessage);
    const std::string team = "CT";
    message.push_back(static_cast<std::uint8_t>(1 + team.size() + 1));
    message.push_back(1);
    PutString(message, team);
    return message;
}

void TestMessagesToSnapshot() {
    constexpr std::int32_t FirstSequence = 10;
    constexpr float FirstTime = 100.0f;
    constexpr float SecondTime = 100.1f;
    constexpr float StartX = 500.0f;
    constexpr float MovedX = 525.0f;
    constexpr int RecorderEntity = 2;

    MessageParser parser;
    SnapshotBuilder builder;
    std::string error;

    const std::vector<std::uint8_t> startup = StartupMessage();
    const Frame startupFrame = MessageFrame(FrameType::Startup, 1, startup);
    CHECK(parser.Parse(startupFrame, error));
    CHECK(error.empty());
    CHECK(parser.MaxClients() == 8);
    CHECK(parser.RecorderEntity() == RecorderEntity);
    CHECK(parser.LevelName() == "maps/de_test.bsp");
    CHECK(parser.ModelName(AkModelIndex) == "models/p_ak47.mdl");
    CHECK(parser.Game().teams[1] == "CT");

    MessageParser earlySteam;
    CHECK(earlySteam.Parse(MessageFrame(FrameType::Startup, 1, StartupMessage(true)), error));
    CHECK(error.empty());
    CHECK(earlySteam.LevelName() == "maps/de_test.bsp");
    CHECK(earlySteam.ModelName(AkModelIndex) == "models/p_ak47.mdl");

    // A full update with player 1, entered by the increment bit.
    std::vector<std::uint8_t> full;
    full.push_back(SvcTime);
    PutF32(full, FirstTime);
    full.push_back(SvcPacketEntities);
    full.push_back(1);
    full.push_back(0);
    BitWriter fullBits;
    fullBits.Bit(true);
    fullBits.Bit(false);
    fullBits.Bit(false);
    PutPlayerDelta(fullBits, StartX, 350.0f, 90.0f, true, false);
    fullBits.Bits(0, PacketEndBits);
    fullBits.FlushTo(full);

    Frame fullFrame = MessageFrame(FrameType::Normal, FirstSequence, full);
    fullFrame.info.rp.cl_viewangles[1] = 45.0f;
    fullFrame.info.rp.simorg[0] = StartX;
    fullFrame.info.rp.onground = 1;
    fullFrame.info.cmd.forwardmove = 250.0f;
    fullFrame.info.cmd.buttons = 1;
    fullFrame.info.cmd.msec = 10;
    CHECK(parser.Parse(fullFrame, error));
    CHECK(error.empty());
    CHECK(parser.EntitiesUpdated());

    bb_snapshot snapshot {};
    CHECK(builder.Build(parser, fullFrame, snapshot));
    CHECK(snapshot.player_count == 2);
    CHECK(Near(snapshot.time, FirstTime));
    if (snapshot.player_count == 2) {
        const bb_player_state &player = snapshot.players[0];
        CHECK(player.entity_index == 1);
        CHECK(player.team == BB_TEAM_CT);
        CHECK(Near(player.origin.x, StartX));
        CHECK(Near(player.view_angles.x, 30.0));   // entity pitch -10 is a view pitch of 30
        CHECK(Near(player.view_angles.y, 90.0));
        CHECK(player.weapon_id == 28);
        CHECK(player.health == -1.0f);
        CHECK((player.flags & BB_PLAYER_ALIVE) != 0);
        CHECK((player.flags & BB_PLAYER_DUCKING) == 0);

        CHECK(snapshot.self == 1);
        CHECK(snapshot.players[1].entity_index == RecorderEntity);
        CHECK(Near(snapshot.players[1].view_angles.y, 45.0));
        // The recorder's state is the client's prediction; onground is 1 or 0.
        CHECK(Near(snapshot.players[1].origin.x, StartX));
        CHECK((snapshot.players[1].flags & BB_PLAYER_ON_GROUND) != 0);
    }

    // A delta update from the first frame moves the player and crouches it.
    std::vector<std::uint8_t> next;
    next.push_back(SvcTime);
    PutF32(next, SecondTime);
    next.push_back(SvcDeltaPacketEntities);
    next.push_back(1);
    next.push_back(0);
    next.push_back(static_cast<std::uint8_t>(FirstSequence));
    BitWriter nextBits;
    nextBits.Bit(false);
    nextBits.Bit(true);
    nextBits.Bits(1, EntityNumberBits);
    nextBits.Bit(false);
    PutPlayerDelta(nextBits, MovedX, 0.0f, 180.0f, false, true);
    nextBits.Bits(0, PacketEndBits);
    nextBits.FlushTo(next);

    Frame nextFrame = MessageFrame(FrameType::Normal, FirstSequence + 1, next);
    nextFrame.info.rp.onground = 0;
    CHECK(parser.Parse(nextFrame, error));
    CHECK(error.empty());
    CHECK(builder.Build(parser, nextFrame, snapshot));
    if (snapshot.player_count == 2) {
        const bb_player_state &player = snapshot.players[0];
        CHECK(Near(player.origin.x, MovedX));
        CHECK(std::fabs(player.velocity.x - (MovedX - StartX) / (SecondTime - FirstTime)) < 1.0f);
        CHECK(player.weapon_id == 28);
        CHECK((player.flags & BB_PLAYER_DUCKING) != 0);
        CHECK((snapshot.players[1].flags & BB_PLAYER_ON_GROUND) == 0);
    }

    // After a long gap the velocity estimate restarts instead of averaging.
    // Meanwhile player 3 joined the terrorists and died out of sight: the
    // scoreboard lists it dead although the packet does not carry it.
    constexpr float LateTime = 101.0f;
    constexpr float FarX = 900.0f;
    constexpr int DeadEntity = 3;
    std::vector<std::uint8_t> late;
    late.push_back(TeamInfoMessage);
    const std::string terrorists = "TERRORIST";
    late.push_back(static_cast<std::uint8_t>(1 + terrorists.size() + 1));
    late.push_back(DeadEntity);
    PutString(late, terrorists);
    late.push_back(ScoreAttribMessage);
    late.push_back(DeadEntity);
    late.push_back(ScoreAttribDead);
    late.push_back(SvcTime);
    PutF32(late, LateTime);
    late.push_back(SvcDeltaPacketEntities);
    late.push_back(1);
    late.push_back(0);
    late.push_back(static_cast<std::uint8_t>(FirstSequence + 1));
    BitWriter lateBits;
    lateBits.Bit(false);
    lateBits.Bit(true);
    lateBits.Bits(1, EntityNumberBits);
    lateBits.Bit(false);
    PutPlayerDelta(lateBits, FarX, 0.0f, 180.0f, false, false);
    lateBits.Bits(0, PacketEndBits);
    lateBits.FlushTo(late);

    const Frame lateFrame = MessageFrame(FrameType::Normal, FirstSequence + 2, late);
    CHECK(parser.Parse(lateFrame, error));
    CHECK(builder.Build(parser, lateFrame, snapshot));
    CHECK(snapshot.player_count == 3);
    if (snapshot.player_count == 3) {
        CHECK(Near(snapshot.players[0].origin.x, FarX));
        CHECK(snapshot.players[0].velocity.x == 0.0f);
        const bb_player_state &dead = snapshot.players[1];
        CHECK(dead.entity_index == DeadEntity);
        CHECK(dead.team == BB_TEAM_TERRORIST);
        CHECK((dead.flags & BB_PLAYER_ALIVE) == 0);
        CHECK(snapshot.players[snapshot.self].entity_index == RecorderEntity);
    }

    // An unregistered user message stops parsing with an error.
    const std::vector<std::uint8_t> unknown = { 200, 0 };
    const Frame unknownFrame = MessageFrame(FrameType::Normal, FirstSequence + 3, unknown);
    CHECK(!parser.Parse(unknownFrame, error));
    CHECK(!error.empty());
}

// Descriptions of the legacy sign-on: clientdata sends no fields below, a
// weapon sends its id.
const TestField ClientDataFields[] = {
    { "flags", DeltaInteger, 8, 1.0f, 0 },
};

constexpr int WeaponIdBits = 5;
const TestField WeaponFields[] = {
    { "m_iId", DeltaInteger, WeaponIdBits, 1.0f, 0 },
};

// Serverinfo of a protocol 46 server with a map cycle and VAC on, which adds
// a length byte, a 16-byte block and a 16-byte hash, then svc_sendextrainfo.
void PutLegacyServerInfo(std::vector<std::uint8_t> &message) {
    constexpr std::int32_t LegacyProtocol = 46;
    constexpr std::size_t ClientDllHashBytes = 16;
    constexpr std::uint8_t MaxClients = 8;
    constexpr std::uint8_t RecorderSlot = 1;
    constexpr std::uint8_t VacBlockBytes = 16;
    constexpr std::size_t VacHashBytes = 16;
    constexpr std::int32_t SpawnCount = 1;
    constexpr std::int32_t MapCrc = 0;
    message.push_back(SvcServerInfo);
    PutS32(message, LegacyProtocol);
    PutS32(message, SpawnCount);
    PutS32(message, MapCrc);
    message.insert(message.end(), ClientDllHashBytes, 0);
    message.push_back(MaxClients);
    message.push_back(RecorderSlot);
    message.push_back(0);
    PutString(message, "cstrike");
    PutString(message, "test server");
    PutString(message, "maps/de_test.bsp");
    PutString(message, "de_test");
    message.push_back(1);
    // Bytes that read as messages if they were not skipped.
    message.push_back(VacBlockBytes);
    message.insert(message.end(), VacBlockBytes + VacHashBytes, SvcNewUserMsg);
    message.push_back(SvcSendExtraInfo);
    PutString(message, "");
    message.push_back(0);
}

// Servers of protocol 46 send svc_voiceinit without the voice quality and
// index 32 weapons in clientdata, except their last builds, which send the
// quality and index 64 weapons like Steam servers.
void TestLegacyVoiceAndWeapons(bool lateBuild) {
    constexpr std::uint8_t VoiceQuality = 3;
    constexpr int LegacyWeaponIndexBits = 5;
    constexpr int WeaponIndexBits = 6;
    constexpr std::uint32_t FirstSlot = 3;
    constexpr std::uint32_t SecondSlot = 22;
    constexpr double FirstWeaponId = 17;
    constexpr double SecondWeaponId = 30;
    // A float whose first byte reads as svc_bad: taking svc_time for the
    // voice quality stops the parser.
    constexpr float SignonTime = 100.0f;
    constexpr float ClientDataTime = 200.0f;

    std::vector<std::uint8_t> signon;
    PutLegacyServerInfo(signon);
    PutDeltaDescription(signon, "clientdata_t", ClientDataFields,
        sizeof(ClientDataFields) / sizeof(ClientDataFields[0]));
    PutDeltaDescription(signon, "weapon_data_t", WeaponFields, sizeof(WeaponFields) / sizeof(WeaponFields[0]));
    signon.push_back(SvcVoiceInit);
    PutString(signon, "voice_miles");
    if (lateBuild) {
        signon.push_back(VoiceQuality);
    }

    signon.push_back(SvcTime);
    PutF32(signon, SignonTime);

    MessageParser parser;
    std::string error;
    CHECK(parser.Parse(MessageFrame(FrameType::Startup, 1, signon), error));
    CHECK(error.empty());
    CHECK(parser.LevelName() == "maps/de_test.bsp");
    CHECK(Near(parser.ServerTime(), SignonTime));

    // Clientdata without a source frame, no clientdata fields and two weapons.
    const int indexBits = lateBuild ? WeaponIndexBits : LegacyWeaponIndexBits;
    const std::uint32_t slots[] = { FirstSlot, SecondSlot };
    const double ids[] = { FirstWeaponId, SecondWeaponId };
    std::vector<std::uint8_t> update;
    update.push_back(SvcClientData);
    BitWriter bits;
    bits.Bit(false);
    bits.Bits(0, MaskCountBits);
    for (std::size_t index = 0; index < sizeof(slots) / sizeof(slots[0]); index++) {
        bits.Bit(true);
        bits.Bits(slots[index], indexBits);
        bits.Bits(SingleMaskByte, MaskCountBits);
        bits.Bits(1, MaskByteBits);
        bits.Bits(static_cast<std::uint32_t>(ids[index]), WeaponIdBits);
    }

    bits.Bit(false);
    bits.FlushTo(update);
    update.push_back(SvcTime);
    PutF32(update, ClientDataTime);

    CHECK(parser.Parse(MessageFrame(FrameType::Normal, 2, update), error));
    CHECK(error.empty());
    CHECK(parser.ClientDataUpdated());
    CHECK(Near(parser.ServerTime(), ClientDataTime));
    const DeltaDescription *weapon = parser.Description("weapon_data_t");
    CHECK(weapon != nullptr);
    if (weapon != nullptr) {
        const PacketFrame &frame = parser.CurrentFrame();
        CHECK(DeltaView(weapon, &frame.weapons[FirstSlot]).Number("m_iId") == FirstWeaponId);
        CHECK(DeltaView(weapon, &frame.weapons[SecondSlot]).Number("m_iId") == SecondWeaponId);
    }
}

// Fields of clientdata that say whether the recorder lives.
constexpr int HealthBits = 10;
constexpr int DeadFlagBits = 3;
constexpr int ObserverModeBits = 3;
const TestField RecorderFields[] = {
    { "health", DeltaInteger, HealthBits, 1.0f, 0 },
    { "deadflag", DeltaInteger, DeadFlagBits, 1.0f, FloatBytes },
    { "iuser1", DeltaInteger, ObserverModeBits, 1.0f, 2 * FloatBytes },
};

struct RecorderCase {
    std::uint32_t health;
    std::uint32_t deadFlag;
    std::uint32_t observerMode;
    bool alive;
};

// A dead recorder who watches another player through his eyes is sent that
// player's clientdata: alive, with his health. The observer mode stays the
// recorder's.
void TestWatchingRecorder() {
    constexpr std::uint32_t FullHealth = 100;
    constexpr std::uint32_t DeadFlagDead = 2;
    constexpr std::uint32_t ObserverRoaming = 3;
    constexpr std::uint32_t ObserverInEye = 4;
    constexpr RecorderCase Cases[] = {
        { FullHealth, 0, 0, true },
        { FullHealth, 0, ObserverInEye, false },
        { FullHealth, 0, ObserverRoaming, false },
        { 0, 0, 0, false },
        { FullHealth, DeadFlagDead, 0, false },
        // Spawned again.
        { FullHealth, 0, 0, true },
    };
    constexpr std::uint32_t AllFields = 7;
    constexpr float FirstTime = 100.0f;

    std::vector<std::uint8_t> signon = StartupMessage();
    PutDeltaDescription(signon, "clientdata_t", RecorderFields, sizeof(RecorderFields) / sizeof(RecorderFields[0]));
    PutDeltaDescription(signon, "weapon_data_t", WeaponFields, sizeof(WeaponFields) / sizeof(WeaponFields[0]));
    MessageParser parser;
    SnapshotBuilder builder;
    std::string error;
    CHECK(parser.Parse(MessageFrame(FrameType::Startup, 1, signon), error));
    CHECK(error.empty());

    std::int32_t sequence = 1;
    for (const RecorderCase &recorder : Cases) {
        sequence++;
        std::vector<std::uint8_t> update;
        update.push_back(SvcTime);
        PutF32(update, FirstTime + static_cast<float>(sequence));
        update.push_back(SvcClientData);
        BitWriter client;
        client.Bit(false);
        client.Bits(SingleMaskByte, MaskCountBits);
        client.Bits(AllFields, MaskByteBits);
        client.Bits(recorder.health, HealthBits);
        client.Bits(recorder.deadFlag, DeadFlagBits);
        client.Bits(recorder.observerMode, ObserverModeBits);
        client.Bit(false);
        client.FlushTo(update);
        update.push_back(SvcPacketEntities);
        update.push_back(1);
        update.push_back(0);
        BitWriter entities;
        entities.Bit(true);
        entities.Bit(false);
        entities.Bit(false);
        PutPlayerDelta(entities, 0.0f, 0.0f, 0.0f, true, false);
        entities.Bits(0, PacketEndBits);
        entities.FlushTo(update);

        const Frame frame = MessageFrame(FrameType::Normal, sequence, update);
        CHECK(parser.Parse(frame, error));
        CHECK(error.empty());
        CHECK(parser.ClientDataUpdated());
        bb_snapshot snapshot {};
        CHECK(builder.Build(parser, frame, snapshot));
        CHECK(snapshot.player_count == 2);
        if (snapshot.player_count == 2) {
            CHECK(((snapshot.players[snapshot.self].flags & BB_PLAYER_ALIVE) != 0) == recorder.alive);
            // The player he watches lives on.
            CHECK((snapshot.players[0].flags & BB_PLAYER_ALIVE) != 0);
        }
    }
}

// HLTV proxies of protocol 45 end serverinfo with the level name and follow
// svc_hltv command 2 with two shorts and a long.
void TestEarlyHltv() {
    constexpr std::int32_t EarlyHltvProtocol = 45;
    constexpr std::size_t ClientDllHashBytes = 16;
    constexpr std::uint8_t MaxClients = 8;
    constexpr std::int32_t SpawnCount = 1;
    constexpr std::int32_t MapCrc = 0;
    constexpr std::uint8_t HltvActive = 0;
    constexpr std::uint8_t HltvCommandTwo = 2;
    constexpr std::uint8_t Spectators = 4;
    constexpr std::uint8_t Slots = 8;
    constexpr std::int32_t HltvValue = 23;
    constexpr float StatusTime = 100.0f;

    std::vector<std::uint8_t> signon;
    signon.push_back(SvcHltv);
    signon.push_back(HltvActive);
    signon.push_back(SvcServerInfo);
    PutS32(signon, EarlyHltvProtocol);
    PutS32(signon, SpawnCount);
    PutS32(signon, MapCrc);
    signon.insert(signon.end(), ClientDllHashBytes, 0);
    signon.push_back(MaxClients);
    signon.push_back(0);
    signon.push_back(0);
    PutString(signon, "cstrike");
    PutString(signon, "test proxy");
    PutString(signon, "maps/de_test.bsp");
    PutDeltaDescription(signon, "event_t", PlayerFields, 1);

    MessageParser parser;
    std::string error;
    CHECK(parser.Parse(MessageFrame(FrameType::Startup, 1, signon), error));
    CHECK(error.empty());
    CHECK(parser.Spectator());
    CHECK(parser.LevelName() == "maps/de_test.bsp");
    CHECK(parser.Description("event_t") != nullptr);

    std::vector<std::uint8_t> status;
    status.push_back(SvcHltv);
    status.push_back(HltvCommandTwo);
    status.push_back(Spectators);
    status.push_back(0);
    status.push_back(Slots);
    status.push_back(0);
    PutS32(status, HltvValue);
    status.push_back(SvcTime);
    PutF32(status, StatusTime);
    CHECK(parser.Parse(MessageFrame(FrameType::Normal, 2, status), error));
    CHECK(error.empty());
    CHECK(Near(parser.ServerTime(), StatusTime));
}

bb_command CommandWithYaw(float yaw) {
    bb_command command {};
    command.view_angles.y = yaw;
    command.forward_move = yaw;
    return command;
}

SnapshotFrame SnapshotAtFrame(std::uint32_t hostFrame) {
    SnapshotFrame frame;
    bb_player_state self {};
    self.entity_index = 1;
    frame.players.push_back(self);
    frame.snapshot.player_count = 1;
    frame.snapshot.self = 0;
    frame.commands.hostFrame = hostFrame;
    return frame;
}

void TestCommandPairing() {
    // Client frame 10 reads two messages, frame 11 none and frame 13 one;
    // every demo frame stores the command of the client frame before it.
    constexpr std::uint32_t FirstFrame = 10;
    constexpr std::uint32_t LaterFrame = 13;
    constexpr float FrameSeconds = 0.01f;
    constexpr float PreviousYaw = 9.0f;
    constexpr float ReplyYaw = 12.0f;
    constexpr float LaterReplyYaw = 14.0f;

    CommandPairing pairing;
    SnapshotFrame frame;
    pairing.AddSnapshot(SnapshotAtFrame(FirstFrame));
    pairing.AddCommand(FirstFrame - 1, CommandWithYaw(PreviousYaw), FirstFrame * FrameSeconds);
    pairing.AddSnapshot(SnapshotAtFrame(FirstFrame));
    pairing.AddCommand(FirstFrame - 1, CommandWithYaw(PreviousYaw), FirstFrame * FrameSeconds);
    CHECK(!pairing.PopReady(false, frame));

    // Frame 13 stores command 12: the first command made after frame 10's messages.
    pairing.AddSnapshot(SnapshotAtFrame(LaterFrame));
    pairing.AddCommand(LaterFrame - 1, CommandWithYaw(ReplyYaw), LaterFrame * FrameSeconds);
    for (int index = 0; index < 2; index++) {
        CHECK(pairing.PopReady(false, frame));
        CHECK(frame.commands.hostFrame == FirstFrame);
        CHECK(frame.commands.previous.known);
        CHECK(frame.commands.previous.frameOffset == -1);
        CHECK(frame.commands.response.known);
        CHECK(frame.commands.response.frameOffset == 2);
        CHECK(frame.commands.response.command.view_angles.y == ReplyYaw);
        CHECK(Near(frame.commands.previous.demoTime, FirstFrame * FrameSeconds));
        CHECK(Near(frame.commands.response.demoTime, LaterFrame * FrameSeconds));
        // The recorder's view comes from its previous command.
        CHECK(frame.snapshot.players == frame.players.data());
        CHECK(frame.players[0].view_angles.y == PreviousYaw);
    }

    // Frame 13's own message got command 12 as its previous one. Command 13
    // was made before that message was read, so the reply is command 14,
    // stored by frame 15.
    CHECK(!pairing.PopReady(false, frame));
    pairing.AddCommand(LaterFrame, CommandWithYaw(ReplyYaw), (LaterFrame + 1) * FrameSeconds);
    CHECK(!pairing.PopReady(false, frame));
    pairing.AddCommand(LaterFrame + 1, CommandWithYaw(LaterReplyYaw), (LaterFrame + 2) * FrameSeconds);
    CHECK(pairing.PopReady(false, frame));
    CHECK(frame.commands.previous.frameOffset == 0);
    CHECK(frame.commands.previous.command.view_angles.y == ReplyYaw);
    CHECK(frame.commands.response.frameOffset == 1);
    CHECK(frame.commands.response.command.view_angles.y == LaterReplyYaw);

    // A snapshot whose reply never comes is only written when flushed.
    pairing.AddSnapshot(SnapshotAtFrame(LaterFrame + 3));
    CHECK(!pairing.PopReady(false, frame));
    CHECK(pairing.PopReady(true, frame));
    CHECK(!frame.commands.previous.known);
    CHECK(!frame.commands.response.known);
    CHECK(!pairing.PopReady(true, frame));
}

// Declares a user message of variable size.
void PutUserMessage(std::vector<std::uint8_t> &out, std::uint8_t number, const char *name) {
    constexpr std::size_t NameBytes = 16;
    out.push_back(SvcNewUserMsg);
    out.push_back(number);
    out.push_back(VariableSize);
    char bytes[NameBytes] {};
    std::strcpy(bytes, name);
    out.insert(out.end(), bytes, bytes + NameBytes);
}

void PutSoundResource(BitWriter &bits, const char *name, std::uint32_t index) {
    constexpr std::uint32_t SoundResource = 0;
    bits.Bits(SoundResource, ResourceTypeBits);
    bits.String(name);
    bits.Bits(index, ResourceIndexBits);
    bits.Bits(0, ResourceSizeBits);
    bits.Bits(0, ResourceFlagBits);
    bits.Bit(false);
}

// A sound of an entity at x, with no volume, attenuation or pitch sent.
void PutSound(std::vector<std::uint8_t> &out, int entity, std::uint32_t sound, int x) {
    constexpr int FlagBits = 9;
    constexpr int ChannelBits = 3;
    constexpr int SoundIndexBits = 8;
    out.push_back(SvcSound);
    BitWriter bits;
    bits.Bits(0, FlagBits);
    bits.Bits(0, ChannelBits);
    bits.Bits(static_cast<std::uint32_t>(entity), EntityNumberBits);
    bits.Bits(sound, SoundIndexBits);
    bits.Bit(true);
    bits.Bit(false);
    bits.Bit(false);
    // A coordinate: whether it has an integer and a fraction, its sign, the integer.
    bits.Bit(true);
    bits.Bit(false);
    bits.Bit(x < 0);
    bits.Bits(static_cast<std::uint32_t>((x < 0 ? -x : x)), CoordIntegerBits);
    bits.FlushTo(out);
}

void PutExplosion(std::vector<std::uint8_t> &out, int x, std::uint8_t scale) {
    constexpr std::uint8_t TempEntityExplosion = 3;
    constexpr int CoordScale = 8;
    out.push_back(SvcTempEntity);
    out.push_back(TempEntityExplosion);
    const int sent = x * CoordScale;
    out.push_back(static_cast<std::uint8_t>(sent));
    out.push_back(static_cast<std::uint8_t>(sent >> 8));
    // Height, depth and sprite.
    out.insert(out.end(), 6, 0);
    out.push_back(scale);
    // Frame rate and flags.
    out.insert(out.end(), 2, 0);
}

// What the recorder carries, and what sounds, radio calls and explosions say of grenades.
void TestGrenadeSignals() {
    constexpr std::uint8_t WeaponListMessage = 70;
    constexpr std::uint8_t AmmoXMessage = 71;
    constexpr std::uint8_t SendAudioMessage = 72;
    constexpr std::uint8_t FlashAmmo = 11;
    constexpr std::uint8_t RifleAmmo = 2;
    constexpr std::uint8_t FlashWeapon = 25;
    constexpr std::uint32_t FlashSound = 3;
    constexpr std::uint32_t BounceSound = 4;
    constexpr std::uint32_t StepSound = 5;
    constexpr int GrenadeEntity = 77;
    constexpr int Thrower = 4;
    constexpr int BurstX = 640;
    constexpr int BounceX = -96;
    constexpr int ExplosionX = -200;
    constexpr std::uint8_t GrenadeScale = 25;
    constexpr std::uint8_t BombScale = 150;
    constexpr std::uint32_t Sounds = 3;

    MessageParser parser;
    std::string error;
    CHECK(parser.Parse(MessageFrame(FrameType::Startup, 1, StartupMessage()), error));

    std::vector<std::uint8_t> message;
    message.push_back(SvcResourceList);
    BitWriter resources;
    resources.Bits(Sounds, ResourceCountBits);
    PutSoundResource(resources, "weapons/flashbang-2.wav", FlashSound);
    PutSoundResource(resources, "weapons/he_bounce-1.wav", BounceSound);
    PutSoundResource(resources, "player/pl_step1.wav", StepSound);
    resources.Bit(false);
    resources.FlushTo(message);
    PutUserMessage(message, WeaponListMessage, "WeaponList");
    PutUserMessage(message, AmmoXMessage, "AmmoX");
    PutUserMessage(message, SendAudioMessage, "SendAudio");

    std::vector<std::uint8_t> weapon;
    PutString(weapon, "weapon_flashbang");
    // Ammunition and its limit, no second one, slot, position, weapon, flags.
    const std::uint8_t entry[] = { FlashAmmo, 2, 255, 255, 3, 2, FlashWeapon, 24 };
    weapon.insert(weapon.end(), entry, entry + sizeof(entry));
    message.push_back(WeaponListMessage);
    message.push_back(static_cast<std::uint8_t>(weapon.size()));
    message.insert(message.end(), weapon.begin(), weapon.end());
    const std::uint8_t ammunition[] = { AmmoXMessage, 2, FlashAmmo, 2, AmmoXMessage, 2, RifleAmmo, 90 };
    message.insert(message.end(), ammunition, ammunition + sizeof(ammunition));

    const std::string call = "%!MRAD_FIREINHOLE";
    const std::string other = "%!MRAD_GO";
    for (const std::string &audio : { call, other }) {
        // Sender, sentence, pitch.
        message.push_back(SendAudioMessage);
        message.push_back(static_cast<std::uint8_t>(1 + audio.size() + 1 + 2));
        message.push_back(Thrower);
        PutString(message, audio);
        message.push_back(100);
        message.push_back(0);
    }

    PutSound(message, GrenadeEntity, FlashSound, BurstX);
    PutSound(message, GrenadeEntity, BounceSound, BounceX);
    PutSound(message, GrenadeEntity, StepSound, BounceX);
    PutExplosion(message, ExplosionX, GrenadeScale);
    PutExplosion(message, ExplosionX, BombScale);
    CHECK(parser.Parse(MessageFrame(FrameType::Startup, 2, message), error));
    CHECK(error.empty());

    CHECK(GrenadeSlotOf(FlashWeapon) == 1);
    CHECK(GrenadeSlotOf(28) == -1);
    CHECK(parser.Game().grenades[0] == 0);
    CHECK(parser.Game().grenades[1] == 2);
    CHECK(parser.Game().grenades[2] == 0);

    const std::vector<GrenadeSignal> &signals = parser.GrenadeSignals();
    CHECK(signals.size() == 4);
    if (signals.size() == 4) {
        CHECK(signals[0].kind == GrenadeSignalKind::Called && signals[0].entity == Thrower);
        CHECK(signals[1].kind == GrenadeSignalKind::Burst && signals[1].entity == GrenadeEntity);
        CHECK(signals[1].weaponId == FlashWeapon && Near(signals[1].origin.x, BurstX));
        CHECK(signals[2].kind == GrenadeSignalKind::Bounced && Near(signals[2].origin.x, BounceX));
        CHECK(signals[3].kind == GrenadeSignalKind::Burst && signals[3].weaponId == 4);
        CHECK(signals[3].entity == 0 && Near(signals[3].origin.x, ExplosionX));
    }

    // Each message has its own signals; the count stays.
    std::vector<std::uint8_t> next;
    next.push_back(SvcTime);
    PutF32(next, 1.0f);
    CHECK(parser.Parse(MessageFrame(FrameType::Startup, 3, next), error));
    CHECK(parser.GrenadeSignals().empty());
    CHECK(parser.Game().grenades[1] == 2);
}

} // namespace

void TestFixedRateDetector() {
    constexpr int Frames = 200;
    // A stock client at 250 FPS: every command lasts its own 4 ms frame, and
    // a still player repeats the same view.
    FixedRateDetector stock;
    bb_command still {};
    still.msec = 4;
    for (int frame = 0; frame < Frames; frame++) {
        stock.Add(still, static_cast<float>(frame) * 0.004f, frame);
    }

    CHECK(!stock.Detected());
    CHECK(stock.Repeats() == 0);

    // A fixed-rate client at 250 FPS stores each 10 ms command in two or
    // three frames.
    FixedRateDetector fixed;
    for (int frame = 0; frame < Frames; frame++) {
        bb_command command {};
        command.msec = 10;
        command.view_angles.y = static_cast<float>(frame * 4 / 10);
        fixed.Add(command, static_cast<float>(frame) * 0.004f, frame);
    }

    CHECK(fixed.Detected());
    CHECK(fixed.Repeats() > Frames / 2);

    // A stock client at 100 FPS sends 10 ms commands 10 ms apart, and every
    // fifth frame reads two packets, storing its command twice.
    constexpr int DoublePacketEvery = 5;
    FixedRateDetector hundred;
    bb_command steady {};
    steady.msec = 10;
    for (int frame = 0; frame < Frames; frame++) {
        hundred.Add(steady, static_cast<float>(frame) * 0.01f, frame);
        if (frame % DoublePacketEvery == 0) {
            hundred.Add(steady, static_cast<float>(frame) * 0.01f, frame);
        }
    }

    CHECK(!hundred.Detected());
    CHECK(hundred.Repeats() == 0);
}

int main() {
    TestBitReader();
    TestDelta();
    TestWeaponModels();
    TestMessagesToSnapshot();
    TestGrenadeSignals();
    TestLegacyVoiceAndWeapons(false);
    TestLegacyVoiceAndWeapons(true);
    TestWatchingRecorder();
    TestEarlyHltv();
    TestCommandPairing();
    TestFixedRateDetector();

    if (g_failures != 0) {
        std::fprintf(stderr, "%d demo parser check(s) failed\n", g_failures);
        return 1;
    }

    std::puts("demo parser: all checks passed");
    return 0;
}
