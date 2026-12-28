#include "message_parser.h"

#include <algorithm>
#include <cstring>

#include "byte_reader.h"

namespace cse::botbrain::demo {

namespace {

// Server message numbers of protocol 48; larger numbers are game user messages.
enum ServerCommand : int {
    SvcBad = 0,
    SvcNop = 1,
    SvcDisconnect = 2,
    SvcEvent = 3,
    SvcVersion = 4,
    SvcSetView = 5,
    SvcSound = 6,
    SvcTime = 7,
    SvcPrint = 8,
    SvcStuffText = 9,
    SvcSetAngle = 10,
    SvcServerInfo = 11,
    SvcLightStyle = 12,
    SvcUpdateUserInfo = 13,
    SvcDeltaDescription = 14,
    SvcClientData = 15,
    SvcStopSound = 16,
    SvcPings = 17,
    SvcParticle = 18,
    SvcDamage = 19,
    SvcSpawnStatic = 20,
    SvcEventReliable = 21,
    SvcSpawnBaseline = 22,
    SvcTempEntity = 23,
    SvcSetPause = 24,
    SvcSignonNum = 25,
    SvcCenterPrint = 26,
    SvcKilledMonster = 27,
    SvcFoundSecret = 28,
    SvcSpawnStaticSound = 29,
    SvcIntermission = 30,
    SvcFinale = 31,
    SvcCdTrack = 32,
    SvcRestore = 33,
    SvcCutscene = 34,
    SvcWeaponAnim = 35,
    SvcDecalName = 36,
    SvcRoomType = 37,
    SvcAddAngle = 38,
    SvcNewUserMsg = 39,
    SvcPacketEntities = 40,
    SvcDeltaPacketEntities = 41,
    SvcChoke = 42,
    SvcResourceList = 43,
    SvcNewMoveVars = 44,
    SvcResourceRequest = 45,
    SvcCustomization = 46,
    SvcCrosshairAngle = 47,
    SvcSoundFade = 48,
    SvcFileTransferFailed = 49,
    SvcHltv = 50,
    SvcDirector = 51,
    SvcVoiceInit = 52,
    SvcVoiceData = 53,
    SvcSendExtraInfo = 54,
    SvcTimeScale = 55,
    SvcResourceLocation = 56,
    SvcSendCvarValue = 57,
    SvcSendCvarValue2 = 58,
    SvcExec = 59,
    SvcLastMessage = SvcExec,
};

// Fixed payload sizes of messages that carry nothing the converter uses.
constexpr std::size_t SetAngleBytes = 3 * sizeof(std::int16_t);
constexpr std::size_t CdKeyHashBytes = 16;
constexpr std::size_t ParticleBytes = 11;
constexpr std::size_t SpawnStaticSoundBytes = 14;
constexpr std::size_t CdTrackBytes = 2;
constexpr std::size_t WeaponAnimBytes = 2;
constexpr std::size_t CrosshairAngleBytes = 2;
constexpr std::size_t SoundFadeBytes = 4;
constexpr std::size_t MoveVarsLeadingFloats = 16;
constexpr std::size_t MoveVarsTrailingFloats = 8;
constexpr std::size_t CustomizationHashFlag = 4;
constexpr std::size_t ResourceHashBytes = 16;
constexpr std::size_t ResourceReservedBytes = 32;

// svc_spawnstatic: model index, sequence, frame, colormap, skin, then origin
// and angles, then a render mode with five more bytes when it is not normal.
constexpr std::size_t SpawnStaticRenderBytes = 5;

// Bit widths of bit-packed sections.
constexpr int EventCountBits = 5;
constexpr int EventIndexBits = 10;
constexpr int EventPacketIndexBits = 11;
constexpr int EventDelayBits = 16;
constexpr int SoundFlagBits = 9;
constexpr int SoundVolumeBits = 8;
constexpr int SoundAttenuationBits = 8;
constexpr int SoundChannelBits = 3;
constexpr int SoundEntityBits = 11;
constexpr int SoundLargeIndexBits = 16;
constexpr int SoundSmallIndexBits = 8;
constexpr int SoundPitchBits = 8;
constexpr int SoundFlagVolume = 1 << 0;
constexpr int SoundFlagAttenuation = 1 << 1;
constexpr int SoundFlagLargeIndex = 1 << 2;
constexpr int SoundFlagPitch = 1 << 3;
constexpr int PingSlotBits = 5;
constexpr int PingValueBits = 12;
constexpr int PingLossBits = 7;
constexpr int ClientDataSequenceBits = 8;
constexpr int WeaponIndexBits = 6;
// Servers of protocol 46 and earlier index at most 32 weapons in clientdata
// until their last builds (2511 and 2545 in archived demos), which send 64
// like Steam servers. Those builds also add the voice quality to
// svc_voiceinit; older ones (1786 to 2470) send neither.
constexpr std::int32_t LastLegacyProtocol = 46;
constexpr int LegacyWeaponIndexBits = 5;
constexpr int BaselineTerminatorBits = 16;
constexpr std::uint32_t BaselineTerminator = 0xFFFF;
constexpr int BaselineIndexBits = 11;
constexpr int BaselineTypeBits = 2;
constexpr std::uint32_t BaselineTypeCustom = 1u << 1;
constexpr int InstancedCountBits = 6;
constexpr int PacketEndBits = 16;
constexpr int EntityNumberBits = 11;
constexpr int EntityStepBits = 6;
constexpr int InstancedIndexBits = 6;
constexpr int EntityOffsetBits = 6;
constexpr int ResourceCountBits = 12;
constexpr int ResourceTypeBits = 4;
constexpr int ResourceIndexBits = 12;
constexpr int ResourceSizeBits = 24;
constexpr int ResourceFlagBits = 3;
constexpr std::uint32_t ResourceFlagHash = 1u << 2;
constexpr int ConsistencyDeltaBits = 5;
constexpr int ConsistencyIndexBits = 10;
constexpr int BitsPerByte = 8;

// Resource types: sounds name what grenades do, models name packet entity
// weapon models.
constexpr std::uint32_t ResourceSound = 0;
constexpr std::uint32_t ResourceModel = 2;

// Weapon ids of the grenades.
constexpr int ExplosiveId = 4;
constexpr int SmokeId = 9;
constexpr int FlashId = 25;

// An explosive goes off with two explosion sprites, the first of this scale
// (CGrenade::Explode3); the bomb's four are larger. The first is shown 20 units
// above the burst, which itself is lifted off a surface it lies on by 45.6: it is
// given here as the game sent it, for the reader to match with the grenade.
constexpr int TempEntityExplosion = 3;
constexpr std::uint8_t ExplosiveSpriteScale = 25;
constexpr double CoordScale = 8.0;

// Netchan sequences older than this cannot be delta sources.
constexpr std::uint8_t DeltaSequenceWindow = static_cast<std::uint8_t>(FrameHistory - 1);

// svc_hltv commands.
constexpr std::uint8_t HltvActive = 0;
constexpr std::uint8_t HltvStatus = 1;
constexpr std::uint8_t HltvListen = 2;
// Status: long, short, word, long, long, word.
constexpr std::size_t HltvStatusBytes = 18;
// Proxies of protocol 45 and earlier follow command 2 with two shorts and a
// long instead of a multicast address string.
constexpr std::int32_t EarlyHltvProtocol = 45;
constexpr std::size_t EarlyHltvListenBytes = 2 * sizeof(std::int16_t) + sizeof(std::int32_t);

// svc_exec carries a class index after this exec type.
constexpr std::uint8_t ExecClassConfig = 1;

// User messages registered with this size are variable length.
constexpr std::uint8_t VariableUserMessageSize = 255;
constexpr std::size_t UserMessageNameBytes = 16;

// Temp entity payload sizes by type; -1 is variable, -2 is not a temp entity.
// TE_LINE (30) is 17 bytes like TE_BOX: six coordinates, a short and a color.
constexpr int InvalidTempEntity = -2;
constexpr int TempEntityBspDecal = 13;
constexpr int TempEntityTextMessage = 29;
constexpr int TempEntityTypes = 128;
constexpr int TempEntitySizes[TempEntityTypes] = {
    24, 20, 6, 11, 6, 10, 12, 17, 16, 6, 6, 6, 8, -1, 9, 19,
    -2, 10, 16, 24, 24, 24, 10, 11, 16, 19, -2, 12, 16, -1, 17, 17,
    -2, -2, -2, -2, -2, -2, -2, -2, -2, -2, -2, -2, -2, -2, -2, -2,
    -2, -2, -2, -2, -2, -2, -2, -2, -2, -2, -2, -2, -2, -2, -2, -2,
    -2, -2, -2, -2, -2, -2, -2, -2, -2, -2, -2, -2, -2, -2, -2, -2,
    -2, -2, -2, -2, -2, -2, -2, -2, -2, -2, -2, -2, -2, -2, -2, -2,
    -2, -2, -2,
    2, 10, 14, 12, 14, 9, 5, 17, 13, 24, 9, 17, 7, 10, 19, 19,
    12, 7, 7, 9, 16, 18, 6, 10, 13, 7, 1, 18, 15,
};
// TE_BSPDECAL: position, decal and entity, then a model index for a nonzero entity.
constexpr std::size_t BspDecalFixedBytes = 3 * sizeof(std::int16_t) + 2 * sizeof(std::int16_t);
// TE_TEXTMESSAGE: channel, x, y, effect, two colors, three times, an effect
// time for effect 2, then the text.
constexpr std::size_t TextMessageFixedBytes = 1 + 2 * sizeof(std::int16_t) + 1 + 8 + 3 * sizeof(std::uint16_t);
constexpr std::uint8_t TextMessageScanEffect = 2;

const char *const EntityDescriptionName = "entity_state_t";
const char *const PlayerDescriptionName = "entity_state_player_t";
const char *const CustomDescriptionName = "custom_entity_state_t";
const char *const ClientDataDescriptionName = "clientdata_t";
const char *const WeaponDescriptionName = "weapon_data_t";
const char *const EventDescriptionName = "event_t";

std::string CommandError(const std::string &what, int command) {
    return what + " (server message " + std::to_string(command) + ")";
}

// What a grenade's sound says, as the game's CGrenade plays them.
bool SignalForSound(const std::string &name, GrenadeSignal &signal) {
    struct GrenadeSound {
        const char *prefix;
        GrenadeSignalKind kind;
        int weaponId;
    };
    constexpr GrenadeSound Sounds[] = {
        { "weapons/he_bounce-", GrenadeSignalKind::Bounced, ExplosiveId },
        { "weapons/grenade_hit", GrenadeSignalKind::Bounced, 0 },
        { "weapons/flashbang-", GrenadeSignalKind::Burst, FlashId },
        { "weapons/sg_explode", GrenadeSignalKind::Burst, SmokeId },
    };
    for (const GrenadeSound &sound : Sounds) {
        if (name.compare(0, std::strlen(sound.prefix), sound.prefix) == 0) {
            signal.kind = sound.kind;
            signal.weaponId = sound.weaponId;
            return true;
        }
    }

    return false;
}

} // namespace

int GrenadeSlotOf(int weaponId) {
    switch (weaponId) {
    case ExplosiveId:
        return 0;
    case FlashId:
        return 1;
    case SmokeId:
        return 2;
    default:
        return -1;
    }
}

MessageParser::MessageParser() {
    m_instancedBaselines.reserve(1u << InstancedCountBits);
}

const DeltaDescription *MessageParser::Description(const std::string &name) const {
    const auto found = m_descriptions.find(name);
    return found == m_descriptions.end() ? nullptr : &found->second;
}

const std::string &MessageParser::ModelName(int index) const {
    static const std::string empty;
    if (index < 0 || static_cast<std::size_t>(index) >= m_models.size()) {
        return empty;
    }

    return m_models[static_cast<std::size_t>(index)];
}

const DeltaDescription *MessageParser::RequireDescription(const char *name, std::string &error) const {
    const DeltaDescription *description = Description(name);
    if (description == nullptr) {
        error = std::string("delta description ") + name + " used before the server sent it";
    }

    return description;
}

EntityKind MessageParser::KindFor(int number, bool custom) const {
    if (custom) {
        return EntityKind::Custom;
    }

    return number >= 1 && number <= m_maxClients ? EntityKind::Player : EntityKind::Normal;
}

const DeltaDescription *MessageParser::DescriptionFor(EntityKind kind) const {
    switch (kind) {
    case EntityKind::Player:
        return Description(PlayerDescriptionName);
    case EntityKind::Custom:
        return Description(CustomDescriptionName);
    default:
        return Description(EntityDescriptionName);
    }
}

template <typename Body>
bool MessageParser::ReadBitSection(ByteReader &reader, Body body) {
    const std::size_t available = reader.Remaining();
    const std::uint8_t *data = reader.Take(0);
    if (data == nullptr) {
        return false;
    }

    BitReader bits(data, available);
    const bool ok = body(bits);
    if (!ok || bits.Overflowed()) {
        return false;
    }

    const std::size_t consumed = bits.BytesConsumed();
    if (consumed > available) {
        return false;
    }

    return reader.Skip(consumed);
}

bool MessageParser::Parse(const Frame &frame, std::string &error) {
    m_entitiesUpdated = false;
    m_clientDataUpdated = false;
    m_grenadeSignals.clear();
    if (frame.message == nullptr || frame.messageSize == 0) {
        return true;
    }

    m_incomingSequence = frame.netchan.incomingSequence;
    m_current = static_cast<std::size_t>(m_incomingSequence) & (FrameHistory - 1);

    ByteReader reader(frame.message, frame.messageSize);
    while (reader.Remaining() > 0) {
        const std::size_t start = reader.Position();
        const int command = reader.ReadU8();
        bool ok = false;
        if (command > SvcLastMessage) {
            ok = ParseUserMessage(reader, command, error);
        } else {
            ok = ParseCommand(reader, command, error);
        }

        if (!ok || reader.Overflowed()) {
            if (error.empty()) {
                error = CommandError("message is shorter than its contents", command);
            }

            error += " at byte " + std::to_string(start) + " of a " + std::to_string(frame.messageSize)
                + "-byte frame message";
            return false;
        }

        if (command != SvcNop) {
            m_messages++;
        }
    }

    return true;
}

bool MessageParser::ParseCommand(ByteReader &reader, int command, std::string &error) {
    switch (command) {
    case SvcBad:
        error = CommandError("illegible server message", command);
        return false;

    case SvcNop:
    case SvcDamage:
    case SvcKilledMonster:
    case SvcFoundSecret:
    case SvcIntermission:
    case SvcChoke:
        return true;

    case SvcDisconnect:
    case SvcPrint:
    case SvcStuffText:
    case SvcCenterPrint:
    case SvcFinale:
    case SvcCutscene:
    case SvcFileTransferFailed:
    case SvcResourceLocation:
    case SvcSendCvarValue:
        reader.ReadString();
        return true;

    case SvcEvent:
        return ParseEvent(reader, error);

    case SvcVersion:
        reader.ReadS32();
        return true;

    case SvcSetView:
    case SvcStopSound:
    case SvcRoomType:
    case SvcAddAngle:
        reader.ReadS16();
        return true;

    case SvcSound:
        return ParseSound(reader);

    case SvcTime:
        m_serverTime = reader.ReadF32();
        return true;

    case SvcSetAngle:
        return reader.Skip(SetAngleBytes);

    case SvcServerInfo:
        return ParseServerInfo(reader);

    case SvcLightStyle:
    case SvcDecalName:
        reader.ReadU8();
        reader.ReadString();
        return true;

    case SvcUpdateUserInfo:
        reader.ReadU8();
        reader.ReadS32();
        reader.ReadString();
        return reader.Skip(CdKeyHashBytes);

    case SvcDeltaDescription:
        return ParseDeltaDescription(reader, error);

    case SvcClientData:
        return ParseClientData(reader, error);

    case SvcPings:
        return ParsePings(reader);

    case SvcParticle:
        return reader.Skip(ParticleBytes);

    case SvcSpawnStatic: {
        reader.ReadS16();
        reader.ReadU8();
        reader.ReadU8();
        reader.ReadS16();
        reader.ReadU8();
        for (int axis = 0; axis < 3; axis++) {
            reader.ReadS16();
            reader.ReadS8();
        }

        if (reader.ReadU8() != 0) {
            reader.Skip(SpawnStaticRenderBytes);
        }

        return true;
    }

    case SvcEventReliable:
        return ParseReliableEvent(reader, error);

    case SvcSpawnBaseline:
        return ParseSpawnBaseline(reader, error);

    case SvcTempEntity:
        return ParseTempEntity(reader, error);

    case SvcSetPause:
    case SvcSignonNum:
        reader.ReadU8();
        return true;

    case SvcSpawnStaticSound:
        return reader.Skip(SpawnStaticSoundBytes);

    case SvcCdTrack:
        return reader.Skip(CdTrackBytes);

    case SvcRestore: {
        reader.ReadString();
        const std::uint8_t count = reader.ReadU8();
        for (std::uint8_t index = 0; index < count; index++) {
            reader.ReadString();
        }

        return true;
    }

    case SvcWeaponAnim:
        return reader.Skip(WeaponAnimBytes);

    case SvcNewUserMsg: {
        const std::uint8_t id = reader.ReadU8();
        const std::uint8_t size = reader.ReadU8();
        char name[UserMessageNameBytes + 1] {};
        reader.ReadBytes(name, UserMessageNameBytes);
        UserMessage &message = m_userMessages[id];
        message.name = name;
        message.size = size == VariableUserMessageSize ? -1 : size;
        return true;
    }

    case SvcPacketEntities:
        return ParsePacketEntities(reader, false, error);

    case SvcDeltaPacketEntities:
        return ParsePacketEntities(reader, true, error);

    case SvcResourceList:
        return ParseResourceList(reader, error);

    case SvcNewMoveVars:
        reader.Skip(MoveVarsLeadingFloats * sizeof(float));
        reader.ReadU8();
        reader.Skip(MoveVarsTrailingFloats * sizeof(float));
        reader.ReadString();
        return true;

    case SvcResourceRequest:
        reader.ReadS32();
        reader.ReadS32();
        return true;

    case SvcCustomization: {
        reader.ReadU8();
        reader.ReadU8();
        reader.ReadString();
        reader.ReadS16();
        reader.ReadS32();
        const std::uint8_t flags = reader.ReadU8();
        if ((flags & CustomizationHashFlag) != 0) {
            reader.Skip(ResourceHashBytes);
        }

        return true;
    }

    case SvcCrosshairAngle:
        return reader.Skip(CrosshairAngleBytes);

    case SvcSoundFade:
        return reader.Skip(SoundFadeBytes);

    case SvcHltv:
        return ParseHltv(reader);

    case SvcDirector: {
        const std::uint8_t length = reader.ReadU8();
        return reader.Skip(length);
    }

    case SvcVoiceInit:
        return ParseVoiceInit(reader);

    case SvcSendExtraInfo:
        reader.ReadString();
        reader.ReadU8();
        return true;

    case SvcVoiceData: {
        reader.ReadU8();
        const std::uint16_t length = reader.ReadU16();
        return reader.Skip(length);
    }

    case SvcTimeScale:
        reader.ReadF32();
        return true;

    case SvcSendCvarValue2:
        reader.ReadS32();
        reader.ReadString();
        return true;

    case SvcExec:
        if (reader.ReadU8() == ExecClassConfig) {
            reader.ReadU8();
        }

        return true;

    default:
        error = CommandError("unknown server message", command);
        return false;
    }
}

bool MessageParser::ParseUserMessage(ByteReader &reader, int command, std::string &error) {
    const auto found = m_userMessages.find(command);
    if (found == m_userMessages.end()) {
        error = CommandError("user message used before it was registered", command);
        return false;
    }

    std::size_t size = 0;
    if (found->second.size < 0) {
        size = reader.ReadU8();
    } else {
        size = static_cast<std::size_t>(found->second.size);
    }

    const std::uint8_t *data = reader.Take(size);
    if (data == nullptr) {
        error = CommandError("user message " + found->second.name + " is cut short", command);
        return false;
    }

    HandleUserMessage(found->second.name, data, size);
    return true;
}

void MessageParser::HandleUserMessage(const std::string &name, const std::uint8_t *data, std::size_t size) {
    ByteReader reader(data, size);
    if (name == "TeamInfo") {
        const int entity = reader.ReadU8();
        const std::string team = reader.ReadString();
        if (!reader.Overflowed() && entity >= 1 && entity <= MaxPlayers) {
            m_game.teams[static_cast<std::size_t>(entity)] = team;
        }
    } else if (name == "ScoreAttrib") {
        const int entity = reader.ReadU8();
        const int flags = reader.ReadU8();
        if (!reader.Overflowed() && entity >= 1 && entity <= MaxPlayers) {
            m_game.scoreAttributes[static_cast<std::size_t>(entity)] = flags;
        }
    } else if (name == "Health") {
        const int health = reader.ReadU8();
        if (!reader.Overflowed()) {
            m_game.health = health;
        }
    } else if (name == "Battery") {
        const int armor = reader.ReadS16();
        if (!reader.Overflowed()) {
            m_game.armor = armor;
        }
    } else if (name == "CurWeapon") {
        const int state = reader.ReadU8();
        const int id = reader.ReadS8();
        const int clip = reader.ReadS8();
        if (reader.Overflowed()) {
            return;
        }

        if (state != 0) {
            m_game.weaponId = id;
            m_game.weaponClip = clip;
        } else if (id == 0) {
            m_game.weaponId = 0;
            m_game.weaponClip = -1;
        }
    } else if (name == "RoundTime") {
        const int seconds = reader.ReadS16();
        if (!reader.Overflowed()) {
            m_game.roundSeconds = seconds;
            m_game.roundStartedAt = m_serverTime;
            // The game sets the timer as a round restarts, as its freeze
            // period ends and for a player who joins. Spectators get no
            // ResetHUD, so this is where a round clears their planted bomb.
            m_game.bombPlanted = false;
        }
    } else if (name == "BombDrop") {
        constexpr std::size_t PositionBytes = 3 * sizeof(std::int16_t);
        constexpr int BombPlantedFlag = 1;
        reader.Skip(PositionBytes);
        const int flag = reader.ReadU8();
        if (!reader.Overflowed() && flag == BombPlantedFlag) {
            m_game.bombPlanted = true;
        }
    } else if (name == "ResetHUD") {
        m_game.bombPlanted = false;
    } else if (name == "WeaponList") {
        // Name, ammunition type and its limit, second type and limit, slot,
        // position, weapon id, flags.
        constexpr std::size_t BeforeId = 5;
        reader.ReadString();
        const int ammunition = reader.ReadS8();
        reader.Skip(BeforeId);
        const int slot = GrenadeSlotOf(reader.ReadU8());
        if (!reader.Overflowed() && slot >= 0) {
            m_grenadeAmmo[ammunition] = slot;
        }
    } else if (name == "AmmoX") {
        const auto found = m_grenadeAmmo.find(reader.ReadU8());
        const int count = reader.ReadU8();
        if (!reader.Overflowed() && found != m_grenadeAmmo.end()) {
            m_game.grenades[static_cast<std::size_t>(found->second)] = count;
        }
    } else if (name == "SendAudio") {
        // The game plays it as the grenade leaves the hand; no radio menu
        // offers it.
        GrenadeSignal signal;
        signal.kind = GrenadeSignalKind::Called;
        signal.entity = reader.ReadU8();
        const std::string audio = reader.ReadString();
        if (!reader.Overflowed() && audio == "%!MRAD_FIREINHOLE") {
            m_grenadeSignals.push_back(signal);
        }
    }
}

bool MessageParser::ParseServerInfo(ByteReader &reader) {
    constexpr std::size_t ClientDllHashBytes = 16;
    // Servers before protocol 48 (builds 2006 to 3144 in archived demos)
    // follow a set VAC byte with a length byte, that many bytes (4 or 16) and
    // a 16-byte hash before svc_sendextrainfo. Nothing here needs them.
    constexpr std::int32_t LastVacBlockProtocol = 47;
    constexpr std::size_t VacHashBytes = 16;
    // Some servers and HLTV proxies of protocol 45 end the message with the
    // level name, without the map cycle and VAC byte: the next message,
    // svc_sendextrainfo or svc_deltadescription, follows at once where the
    // map cycle text would start.
    constexpr std::int32_t LevelNameLastProtocol = 45;
    const std::int32_t protocol = reader.ReadS32();
    m_protocol = protocol;
    m_legacyWeaponIndex = protocol <= LastLegacyProtocol;
    reader.ReadS32();   // spawn count
    reader.ReadS32();   // map CRC
    reader.Skip(ClientDllHashBytes);
    m_maxClients = reader.ReadU8();
    m_playerSlot = reader.ReadU8();
    reader.ReadU8();    // deathmatch / coop
    reader.ReadString();   // game directory
    reader.ReadString();   // host name
    m_levelName = reader.ReadString();
    const std::uint8_t next = reader.PeekU8();
    const bool endsWithLevelName = protocol <= LevelNameLastProtocol
        && (reader.Remaining() == 0 || next == SvcSendExtraInfo || next == SvcDeltaDescription);
    bool vac = false;
    if (!endsWithLevelName) {
        reader.ReadString();   // map cycle
        vac = reader.ReadU8() != 0;
    }

    if (vac && protocol <= LastVacBlockProtocol) {
        reader.Skip(reader.ReadU8());
        reader.Skip(VacHashBytes);
    }

    if (m_maxClients > MaxPlayers) {
        m_maxClients = MaxPlayers;
    }

    // A new level starts with fresh state.
    m_models.clear();
    m_baselines.clear();
    m_instancedBaselines.clear();
    for (PacketFrame &frame : m_frames) {
        frame = PacketFrame();
    }

    // Spectator mode stays: HLTV sends svc_hltv before serverinfo, and the
    // engine only clears it on a new connection.
    m_game = GameMessages();
    return !reader.Overflowed();
}

bool MessageParser::ParseDeltaDescription(ByteReader &reader, std::string &error) {
    const std::string name = reader.ReadString();
    DeltaDescription description;
    const bool ok = ReadBitSection(reader, [&](BitReader &bits) {
        return ReadDeltaDescription(bits, name, description);
    });
    if (!ok) {
        error = "delta description " + name + " is malformed";
        return false;
    }

    m_descriptions[name] = std::move(description);
    return true;
}

bool MessageParser::ParseClientData(ByteReader &reader, std::string &error) {
    if (m_spectator) {
        return true;
    }

    const DeltaDescription *clientData = RequireDescription(ClientDataDescriptionName, error);
    const DeltaDescription *weapon = RequireDescription(WeaponDescriptionName, error);
    if (clientData == nullptr || weapon == nullptr) {
        return false;
    }

    PacketFrame &frame = m_frames[m_current];
    const bool ok = ReadBitSection(reader, [&](BitReader &bits) {
        const PacketFrame *from = nullptr;
        if (bits.ReadBit()) {
            from = &m_frames[bits.ReadBits(ClientDataSequenceBits) & (FrameHistory - 1)];
        }

        // Copy the source first: it may be this frame.
        const DeltaState fromClient = from != nullptr ? from->clientData : DeltaState();
        const std::array<DeltaState, MaxWeaponSlots> fromWeapons =
            from != nullptr ? from->weapons : std::array<DeltaState, MaxWeaponSlots>();
        if (!clientData->Decode(bits, fromClient, frame.clientData, ClientDataBytes, m_serverTime)) {
            return false;
        }

        const int weaponIndexBits = m_legacyWeaponIndex ? LegacyWeaponIndexBits : WeaponIndexBits;
        while (bits.ReadBit()) {
            const std::size_t slot = bits.ReadBits(weaponIndexBits);
            if (!weapon->Decode(bits, fromWeapons[slot], frame.weapons[slot], WeaponDataBytes, m_serverTime)) {
                return false;
            }
        }

        return true;
    });
    if (!ok) {
        error = "clientdata is malformed";
        return false;
    }

    frame.clientDataSequence = m_incomingSequence;
    m_clientDataUpdated = true;
    return true;
}

bool MessageParser::ParseEvent(ByteReader &reader, std::string &error) {
    const DeltaDescription *event = RequireDescription(EventDescriptionName, error);
    if (event == nullptr) {
        return false;
    }

    const bool ok = ReadBitSection(reader, [&](BitReader &bits) {
        const std::uint32_t count = bits.ReadBits(EventCountBits);
        for (std::uint32_t index = 0; index < count; index++) {
            bits.ReadBits(EventIndexBits);
            if (bits.ReadBit()) {
                bits.ReadBits(EventPacketIndexBits);
            }

            if (bits.ReadBit()) {
                DeltaState arguments;
                if (!event->Decode(bits, DeltaState(), arguments, EventArgsBytes, m_serverTime)) {
                    return false;
                }
            }

            if (bits.ReadBit()) {
                bits.ReadBits(EventDelayBits);
            }
        }

        return true;
    });
    if (!ok) {
        error = "event message is malformed";
    }

    return ok;
}

bool MessageParser::ParseReliableEvent(ByteReader &reader, std::string &error) {
    const DeltaDescription *event = RequireDescription(EventDescriptionName, error);
    if (event == nullptr) {
        return false;
    }

    const bool ok = ReadBitSection(reader, [&](BitReader &bits) {
        bits.ReadBits(EventIndexBits);
        DeltaState arguments;
        if (!event->Decode(bits, DeltaState(), arguments, EventArgsBytes, m_serverTime)) {
            return false;
        }

        if (bits.ReadBit()) {
            bits.ReadBits(EventDelayBits);
        }

        return true;
    });
    if (!ok) {
        error = "reliable event message is malformed";
    }

    return ok;
}

bool MessageParser::ParseSound(ByteReader &reader) {
    return ReadBitSection(reader, [&](BitReader &bits) {
        const std::uint32_t flags = bits.ReadBits(SoundFlagBits);
        if ((flags & SoundFlagVolume) != 0) {
            bits.ReadBits(SoundVolumeBits);
        }

        if ((flags & SoundFlagAttenuation) != 0) {
            bits.ReadBits(SoundAttenuationBits);
        }

        bits.ReadBits(SoundChannelBits);
        GrenadeSignal signal;
        signal.entity = static_cast<int>(bits.ReadBits(SoundEntityBits));
        const std::size_t sound =
            bits.ReadBits((flags & SoundFlagLargeIndex) != 0 ? SoundLargeIndexBits : SoundSmallIndexBits);
        const bool hasX = bits.ReadBit();
        const bool hasY = bits.ReadBit();
        const bool hasZ = bits.ReadBit();
        if (hasX) {
            signal.origin.x = static_cast<float>(bits.ReadCoord());
        }

        if (hasY) {
            signal.origin.y = static_cast<float>(bits.ReadCoord());
        }

        if (hasZ) {
            signal.origin.z = static_cast<float>(bits.ReadCoord());
        }

        if ((flags & SoundFlagPitch) != 0) {
            bits.ReadBits(SoundPitchBits);
        }

        if (!bits.Overflowed() && sound < m_sounds.size() && SignalForSound(m_sounds[sound], signal)) {
            m_grenadeSignals.push_back(signal);
        }

        return true;
    });
}

bool MessageParser::ParseSpawnBaseline(ByteReader &reader, std::string &error) {
    const DeltaDescription *entity = RequireDescription(EntityDescriptionName, error);
    if (entity == nullptr || RequireDescription(PlayerDescriptionName, error) == nullptr
        || RequireDescription(CustomDescriptionName, error) == nullptr) {
        return false;
    }

    const bool ok = ReadBitSection(reader, [&](BitReader &bits) {
        while (bits.PeekBits(BaselineTerminatorBits) != BaselineTerminator) {
            const int number = static_cast<int>(bits.ReadBits(BaselineIndexBits));
            const std::uint32_t type = bits.ReadBits(BaselineTypeBits);
            const EntityKind kind = KindFor(number, (type & BaselineTypeCustom) != 0);
            DeltaState &baseline = m_baselines[number];
            if (!DescriptionFor(kind)->Decode(bits, DeltaState(), baseline, EntityStateBytes, m_serverTime)) {
                return false;
            }

            if (bits.Overflowed()) {
                return false;
            }
        }

        bits.ReadBits(BaselineTerminatorBits);
        const std::uint32_t instanced = bits.ReadBits(InstancedCountBits);
        m_instancedBaselines.assign(instanced, DeltaState());
        for (DeltaState &baseline : m_instancedBaselines) {
            if (!entity->Decode(bits, DeltaState(), baseline, EntityStateBytes, m_serverTime)) {
                return false;
            }
        }

        return true;
    });
    if (!ok) {
        error = "spawnbaseline is malformed";
    }

    return ok;
}

bool MessageParser::ParseTempEntity(ByteReader &reader, std::string &error) {
    const int type = reader.ReadU8();
    if (type == TempEntityExplosion) {
        // Position, sprite, scale, frame rate, flags.
        constexpr std::size_t AfterScale = 2;
        GrenadeSignal signal;
        signal.kind = GrenadeSignalKind::Burst;
        signal.weaponId = ExplosiveId;
        signal.origin.x = static_cast<float>(reader.ReadS16() / CoordScale);
        signal.origin.y = static_cast<float>(reader.ReadS16() / CoordScale);
        signal.origin.z = static_cast<float>(reader.ReadS16() / CoordScale);
        reader.ReadS16();
        const std::uint8_t scale = reader.ReadU8();
        if (reader.Skip(AfterScale) && scale == ExplosiveSpriteScale) {
            m_grenadeSignals.push_back(signal);
        }

        return true;
    }

    const int size = type < TempEntityTypes ? TempEntitySizes[type] : InvalidTempEntity;
    if (size >= 0) {
        return reader.Skip(static_cast<std::size_t>(size));
    }

    if (type == TempEntityBspDecal) {
        reader.Skip(BspDecalFixedBytes - sizeof(std::int16_t));
        if (reader.ReadS16() != 0) {
            reader.ReadS16();
        }

        return true;
    }

    if (type == TempEntityTextMessage) {
        constexpr std::size_t EffectOffset = 1 + 2 * sizeof(std::int16_t);
        reader.Skip(EffectOffset);
        const std::uint8_t effect = reader.ReadU8();
        reader.Skip(TextMessageFixedBytes - EffectOffset - 1);
        if (effect == TextMessageScanEffect) {
            reader.ReadU16();
        }

        reader.ReadString();
        return true;
    }

    error = "unknown temp entity type " + std::to_string(type);
    return false;
}

bool MessageParser::ParsePings(ByteReader &reader) {
    return ReadBitSection(reader, [&](BitReader &bits) {
        while (bits.ReadBit()) {
            bits.ReadBits(PingSlotBits);
            bits.ReadBits(PingValueBits);
            bits.ReadBits(PingLossBits);
            if (bits.Overflowed()) {
                return false;
            }
        }

        return true;
    });
}

bool MessageParser::SkipPacketEntities(BitReader &bits, std::string &error) {
    // Mirrors the engine's CL_FlushEntityPacket: read everything, keep nothing.
    int base = 0;
    while (true) {
        int number = 0;
        bool remove = false;
        bool custom = false;
        if (bits.PeekBits(PacketEndBits) != 0) {
            remove = bits.ReadBit();
            if (bits.ReadBit()) {
                base = static_cast<int>(bits.ReadBits(EntityNumberBits));
            } else {
                base += static_cast<int>(bits.ReadBits(EntityStepBits));
            }

            if (!remove) {
                custom = bits.ReadBit();
                if (!m_instancedBaselines.empty() && bits.ReadBit()) {
                    bits.ReadBits(InstancedIndexBits);
                }
            }

            number = base;
        } else {
            number = static_cast<int>(bits.ReadBits(PacketEndBits));
        }

        if (bits.Overflowed()) {
            error = "packet entities are cut short";
            return false;
        }

        if (number == 0) {
            return true;
        }

        if (!remove) {
            const DeltaDescription *description = DescriptionFor(KindFor(number, custom));
            DeltaState ignored;
            if (description == nullptr
                || !description->Decode(bits, DeltaState(), ignored, EntityStateBytes, m_serverTime)) {
                error = "packet entity delta is malformed";
                return false;
            }
        }
    }
}

bool MessageParser::ParsePacketEntities(ByteReader &reader, bool delta, std::string &error) {
    if (RequireDescription(EntityDescriptionName, error) == nullptr
        || RequireDescription(PlayerDescriptionName, error) == nullptr
        || RequireDescription(CustomDescriptionName, error) == nullptr) {
        return false;
    }

    reader.ReadU16();   // entity count; the list below ends with a terminator
    int from = -1;
    if (delta) {
        from = reader.ReadU8();
    }

    PacketFrame &frame = m_frames[m_current];
    const bool tooOld = delta
        && static_cast<std::uint8_t>(m_incomingSequence - from) >= DeltaSequenceWindow;
    if (tooOld) {
        frame.hasEntities = false;
        frame.entities.clear();
        return ReadBitSection(reader, [&](BitReader &bits) {
            return SkipPacketEntities(bits, error);
        });
    }

    // The source may be this very frame, so take a copy.
    const std::vector<PacketEntity> old = delta ? m_frames[static_cast<std::size_t>(from) & (FrameHistory - 1)].entities
                                                : std::vector<PacketEntity>();
    const bool full = !delta;
    std::vector<PacketEntity> entities;
    entities.reserve(old.size() + 1);

    const bool ok = ReadBitSection(reader, [&](BitReader &bits) {
        std::size_t oldIndex = 0;
        int base = 0;
        constexpr int NoEntity = 9999;
        while (true) {
            bool remove = false;
            bool custom = false;
            bool newBaseline = false;
            std::uint32_t baselineIndex = 0;
            std::uint32_t offset = 0;
            int number = 0;

            if (bits.PeekBits(PacketEndBits) != 0) {
                if (full) {
                    if (bits.ReadBit()) {
                        number = base + 1;
                    } else if (bits.ReadBit()) {
                        number = static_cast<int>(bits.ReadBits(EntityNumberBits));
                    } else {
                        number = base + static_cast<int>(bits.ReadBits(EntityStepBits));
                    }
                } else {
                    remove = bits.ReadBit();
                    if (bits.ReadBit()) {
                        number = static_cast<int>(bits.ReadBits(EntityNumberBits));
                    } else {
                        number = base + static_cast<int>(bits.ReadBits(EntityStepBits));
                    }
                }

                base = number;
                if (!remove) {
                    custom = bits.ReadBit();
                    if (!m_instancedBaselines.empty()) {
                        newBaseline = bits.ReadBit();
                        if (newBaseline) {
                            baselineIndex = bits.ReadBits(InstancedIndexBits);
                        }
                    }

                    if (full && !newBaseline && bits.ReadBit()) {
                        offset = bits.ReadBits(EntityOffsetBits);
                    }
                }
            } else {
                number = static_cast<int>(bits.ReadBits(PacketEndBits));
            }

            if (bits.Overflowed()) {
                error = "packet entities are cut short";
                return false;
            }

            if (number == 0) {
                break;
            }

            int oldNumber = oldIndex < old.size() ? old[oldIndex].number : NoEntity;
            while (number > oldNumber) {
                if (full) {
                    error = "packet entities copy an old entity in a full update";
                    return false;
                }

                entities.push_back(old[oldIndex++]);
                oldNumber = oldIndex < old.size() ? old[oldIndex].number : NoEntity;
            }

            const EntityKind kind = KindFor(number, custom);
            const DeltaDescription *description = DescriptionFor(kind);
            if (number < oldNumber) {
                if (remove) {
                    if (full) {
                        error = "packet entities remove an entity in a full update";
                        return false;
                    }

                    continue;
                }

                const DeltaState *source = nullptr;
                static const DeltaState empty;
                if (newBaseline) {
                    source = baselineIndex < m_instancedBaselines.size() ? &m_instancedBaselines[baselineIndex]
                                                                         : &empty;
                } else if (offset != 0) {
                    if (offset > entities.size()) {
                        error = "packet entity baseline offset is out of range";
                        return false;
                    }

                    source = &entities[entities.size() - offset].state;
                } else {
                    const auto found = m_baselines.find(number);
                    source = found != m_baselines.end() ? &found->second : &empty;
                }

                PacketEntity entity;
                entity.number = number;
                entity.kind = kind;
                const DeltaState sourceCopy = *source;
                if (!description->Decode(bits, sourceCopy, entity.state, EntityStateBytes, m_serverTime)) {
                    error = "packet entity delta is malformed";
                    return false;
                }

                entities.push_back(std::move(entity));
            } else {
                if (remove) {
                    oldIndex++;
                    continue;
                }

                PacketEntity entity;
                entity.number = number;
                entity.kind = kind;
                if (!description->Decode(bits, old[oldIndex].state, entity.state, EntityStateBytes,
                        m_serverTime)) {
                    error = "packet entity delta is malformed";
                    return false;
                }

                entities.push_back(std::move(entity));
                oldIndex++;
            }
        }

        while (oldIndex < old.size()) {
            entities.push_back(old[oldIndex++]);
        }

        return true;
    });
    if (!ok) {
        if (error.empty()) {
            error = "packet entities are malformed";
        }

        return false;
    }

    frame.entities = std::move(entities);
    frame.hasEntities = true;
    m_entitiesUpdated = true;
    return true;
}

bool MessageParser::ParseResourceList(ByteReader &reader, std::string &error) {
    std::vector<std::string> models = m_models;
    std::vector<std::string> sounds = m_sounds;
    const bool ok = ReadBitSection(reader, [&](BitReader &bits) {
        const std::uint32_t count = bits.ReadBits(ResourceCountBits);
        for (std::uint32_t index = 0; index < count; index++) {
            const std::uint32_t type = bits.ReadBits(ResourceTypeBits);
            const std::string name = bits.ReadString();
            const std::uint32_t resourceIndex = bits.ReadBits(ResourceIndexBits);
            bits.ReadBits(ResourceSizeBits);
            const std::uint32_t flags = bits.ReadBits(ResourceFlagBits);
            if ((flags & ResourceFlagHash) != 0) {
                bits.SkipBits(ResourceHashBytes * BitsPerByte);
            }

            if (bits.ReadBit()) {
                bits.SkipBits(ResourceReservedBytes * BitsPerByte);
            }

            if (bits.Overflowed()) {
                return false;
            }

            if (type == ResourceModel || type == ResourceSound) {
                std::vector<std::string> &names = type == ResourceModel ? models : sounds;
                if (names.size() <= resourceIndex) {
                    names.resize(resourceIndex + 1);
                }

                names[resourceIndex] = name;
            }
        }

        if (bits.ReadBit()) {
            while (bits.ReadBit()) {
                if (bits.ReadBit()) {
                    bits.ReadBits(ConsistencyDeltaBits);
                } else {
                    bits.ReadBits(ConsistencyIndexBits);
                }

                if (bits.Overflowed()) {
                    return false;
                }
            }
        }

        return true;
    });
    if (!ok) {
        error = "resource list is malformed";
        return false;
    }

    m_models = std::move(models);
    m_sounds = std::move(sounds);
    return true;
}

bool MessageParser::ParseHltv(ByteReader &reader) {
    const std::uint8_t command = reader.ReadU8();
    switch (command) {
    case HltvActive:
        m_spectator = true;
        return true;
    case HltvStatus:
        return reader.Skip(HltvStatusBytes);
    case HltvListen:
        if (m_protocol <= EarlyHltvProtocol) {
            return reader.Skip(EarlyHltvListenBytes);
        }

        reader.ReadString();
        return true;
    default:
        return true;
    }
}

bool MessageParser::ParseVoiceInit(ByteReader &reader) {
    // Servers of protocol 47 and later follow the codec name with the voice
    // quality, sv_voicequality from 1 to 5. Older servers send the name alone
    // until their last builds, which send the quality too (see
    // m_legacyWeaponIndex). Their demos rarely carry the build, so a byte after
    // the name is the quality only when it is in range: without one the name
    // is followed by svc_time, svc_spawnbaseline, svc_director, svc_stufftext
    // or the end of the message.
    constexpr std::uint8_t MinVoiceQuality = 1;
    constexpr std::uint8_t MaxVoiceQuality = 5;
    reader.ReadString();   // codec
    if (m_protocol > LastLegacyProtocol) {
        reader.ReadU8();   // quality
        return true;
    }

    const std::uint8_t next = reader.PeekU8();
    if (reader.Remaining() > 0 && next >= MinVoiceQuality && next <= MaxVoiceQuality) {
        reader.ReadU8();   // quality
        m_legacyWeaponIndex = false;
    }

    return true;
}

} // namespace cse::botbrain::demo
