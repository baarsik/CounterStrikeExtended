#include "snapshot_file.h"

#include <cstring>

#include "byte_reader.h"

namespace cse::botbrain::demo {

namespace {

constexpr char SnapshotMagic[8] = { 'B', 'B', 'S', 'N', 'A', 'P', '\0', '\0' };
constexpr std::size_t FlushThresholdBytes = 1 << 20;

void PutU8(std::vector<std::uint8_t> &out, std::uint8_t value) {
    out.push_back(value);
}

void PutU16(std::vector<std::uint8_t> &out, std::uint16_t value) {
    out.push_back(static_cast<std::uint8_t>(value & 0xFFu));
    out.push_back(static_cast<std::uint8_t>(value >> 8));
}

void PutU32(std::vector<std::uint8_t> &out, std::uint32_t value) {
    for (int shift = 0; shift < 32; shift += 8) {
        out.push_back(static_cast<std::uint8_t>((value >> shift) & 0xFFu));
    }
}

void PutS32(std::vector<std::uint8_t> &out, std::int32_t value) {
    PutU32(out, static_cast<std::uint32_t>(value));
}

void PutF32(std::vector<std::uint8_t> &out, float value) {
    std::uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    PutU32(out, bits);
}

void PutVec3(std::vector<std::uint8_t> &out, const bb_vec3 &value) {
    PutF32(out, value.x);
    PutF32(out, value.y);
    PutF32(out, value.z);
}

void PutFixedString(std::vector<std::uint8_t> &out, const std::string &value, std::size_t size) {
    // Always leave room for the terminator.
    const std::size_t length = value.size() < size ? value.size() : size - 1;
    out.insert(out.end(), value.begin(), value.begin() + static_cast<std::ptrdiff_t>(length));
    out.insert(out.end(), size - length, 0);
}

bb_vec3 ReadVec3(ByteReader &reader) {
    bb_vec3 value {};
    value.x = reader.ReadF32();
    value.y = reader.ReadF32();
    value.z = reader.ReadF32();
    return value;
}

void PutCommand(std::vector<std::uint8_t> &out, const bb_command &command) {
    PutVec3(out, command.view_angles);
    PutF32(out, command.forward_move);
    PutF32(out, command.side_move);
    PutF32(out, command.up_move);
    PutU16(out, command.buttons);
    PutU8(out, command.impulse);
    PutU8(out, command.msec);
}

bb_command ReadCommand(ByteReader &reader) {
    bb_command command {};
    command.view_angles = ReadVec3(reader);
    command.forward_move = reader.ReadF32();
    command.side_move = reader.ReadF32();
    command.up_move = reader.ReadF32();
    command.buttons = reader.ReadU16();
    command.impulse = reader.ReadU8();
    command.msec = reader.ReadU8();
    return command;
}

std::string ReadFixedString(ByteReader &reader, std::size_t size) {
    const std::uint8_t *bytes = reader.Take(size);
    if (bytes == nullptr) {
        return std::string();
    }

    std::size_t length = 0;
    while (length < size && bytes[length] != 0) {
        length++;
    }

    return std::string(reinterpret_cast<const char *>(bytes), length);
}

} // namespace

SnapshotWriter::~SnapshotWriter() {
    if (m_file != nullptr) {
        std::fclose(m_file);
    }
}

bool SnapshotWriter::Open(const std::string &path, const SnapshotFileHeader &header, std::string &error) {
    m_file = std::fopen(path.c_str(), "wb");
    if (m_file == nullptr) {
        error = "cannot create " + path;
        return false;
    }

    m_buffer.clear();
    m_buffer.insert(m_buffer.end(), SnapshotMagic, SnapshotMagic + sizeof(SnapshotMagic));
    PutU32(m_buffer, SnapshotFileVersion);
    PutU32(m_buffer, static_cast<std::uint32_t>(SnapshotFileHeaderBytes));
    PutFixedString(m_buffer, header.mapName, SnapshotMapNameBytes);
    PutFixedString(m_buffer, header.gameDirectory, SnapshotGameDirectoryBytes);
    PutS32(m_buffer, header.netProtocol);
    PutS32(m_buffer, header.recorderEntity);
    PutU32(m_buffer, header.maxClients);
    PutU32(m_buffer, header.flags);
    PutU32(m_buffer, header.mapCrc);
    if (m_buffer.size() != SnapshotFileHeaderBytes) {
        error = "internal error: snapshot file header size changed";
        return false;
    }

    return Flush(error);
}

bool SnapshotWriter::Write(const bb_snapshot &snapshot, const SnapshotCommands &commands, std::string &error) {
    if (m_file == nullptr) {
        error = "snapshot file is not open";
        return false;
    }

    std::uint32_t commandFlags = 0;
    if (commands.previous.known) {
        commandFlags |= SnapshotPreviousKnown;
    }

    if (commands.response.known) {
        commandFlags |= SnapshotResponseKnown;
    }

    const std::size_t start = m_buffer.size();
    PutF32(m_buffer, snapshot.time);
    PutU32(m_buffer, commands.hostFrame);
    PutU32(m_buffer, snapshot.player_count);
    PutU32(m_buffer, snapshot.self);
    PutU32(m_buffer, snapshot.round.flags);
    PutF32(m_buffer, snapshot.round.time_remaining);
    PutU32(m_buffer, commandFlags);
    PutS32(m_buffer, commands.previous.frameOffset);
    PutS32(m_buffer, commands.response.frameOffset);
    PutF32(m_buffer, commands.previous.demoTime);
    PutF32(m_buffer, commands.response.demoTime);
    PutCommand(m_buffer, commands.previous.command);
    PutCommand(m_buffer, commands.response.command);
    if (m_buffer.size() - start != SnapshotFrameHeaderBytes) {
        error = "internal error: snapshot frame header size changed";
        return false;
    }

    for (std::uint32_t index = 0; index < snapshot.player_count; index++) {
        const bb_player_state &player = snapshot.players[index];
        PutS32(m_buffer, player.entity_index);
        PutS32(m_buffer, player.team);
        PutU32(m_buffer, player.flags);
        PutVec3(m_buffer, player.origin);
        PutVec3(m_buffer, player.velocity);
        PutVec3(m_buffer, player.view_angles);
        PutVec3(m_buffer, player.punch_angles);
        PutF32(m_buffer, player.health);
        PutF32(m_buffer, player.armor);
        PutS32(m_buffer, player.weapon_id);
        PutS32(m_buffer, player.weapon_clip);
    }

    if (m_buffer.size() - start != SnapshotFrameHeaderBytes + SnapshotPlayerBytes * snapshot.player_count) {
        error = "internal error: snapshot player record size changed";
        return false;
    }

    m_frames++;
    if (m_buffer.size() >= FlushThresholdBytes) {
        return Flush(error);
    }

    return true;
}

bool SnapshotWriter::Close(std::string &error) {
    if (m_file == nullptr) {
        return true;
    }

    const bool flushed = Flush(error);
    const bool closed = std::fclose(m_file) == 0;
    m_file = nullptr;
    if (flushed && !closed) {
        error = "cannot finish writing the snapshot file";
    }

    return flushed && closed;
}

bool SnapshotWriter::Flush(std::string &error) {
    if (!m_buffer.empty() && std::fwrite(m_buffer.data(), 1, m_buffer.size(), m_file) != m_buffer.size()) {
        error = "cannot write the snapshot file";
        return false;
    }

    m_buffer.clear();
    return true;
}

bool SnapshotReader::Open(const std::string &path, std::string &error) {
    std::FILE *file = std::fopen(path.c_str(), "rb");
    if (file == nullptr) {
        error = "cannot open " + path;
        return false;
    }

    m_bytes.clear();
    std::uint8_t buffer[65536];
    std::size_t count = 0;
    while ((count = std::fread(buffer, 1, sizeof(buffer), file)) > 0) {
        m_bytes.insert(m_bytes.end(), buffer, buffer + count);
    }

    std::fclose(file);

    ByteReader reader(m_bytes.data(), m_bytes.size());
    char magic[sizeof(SnapshotMagic)] {};
    if (!reader.ReadBytes(magic, sizeof(magic)) || std::memcmp(magic, SnapshotMagic, sizeof(magic)) != 0) {
        error = "not a snapshot file";
        return false;
    }

    const std::uint32_t version = reader.ReadU32();
    const std::uint32_t headerBytes = reader.ReadU32();
    if (version != SnapshotFileVersion || headerBytes != SnapshotFileHeaderBytes) {
        error = "unsupported snapshot file version";
        return false;
    }

    m_header.mapName = ReadFixedString(reader, SnapshotMapNameBytes);
    m_header.gameDirectory = ReadFixedString(reader, SnapshotGameDirectoryBytes);
    m_header.netProtocol = reader.ReadS32();
    m_header.recorderEntity = reader.ReadS32();
    m_header.maxClients = reader.ReadU32();
    m_header.flags = reader.ReadU32();
    m_header.mapCrc = reader.ReadU32();
    if (reader.Overflowed()) {
        error = "truncated snapshot file header";
        return false;
    }

    m_position = reader.Position();
    m_firstFrame = m_position;
    return true;
}

bool SnapshotReader::Next(SnapshotFrame &frame, std::string &error) {
    error.clear();
    if (m_position == m_bytes.size()) {
        return false;
    }

    ByteReader reader(m_bytes.data() + m_position, m_bytes.size() - m_position);
    bb_snapshot &snapshot = frame.snapshot;
    SnapshotCommands &commands = frame.commands;
    snapshot = bb_snapshot {};
    commands = SnapshotCommands {};
    snapshot.time = reader.ReadF32();
    commands.hostFrame = reader.ReadU32();
    snapshot.player_count = reader.ReadU32();
    snapshot.self = reader.ReadU32();
    snapshot.round.flags = reader.ReadU32();
    snapshot.round.time_remaining = reader.ReadF32();
    const std::uint32_t commandFlags = reader.ReadU32();
    commands.previous.known = (commandFlags & SnapshotPreviousKnown) != 0;
    commands.response.known = (commandFlags & SnapshotResponseKnown) != 0;
    commands.previous.frameOffset = reader.ReadS32();
    commands.response.frameOffset = reader.ReadS32();
    commands.previous.demoTime = reader.ReadF32();
    commands.response.demoTime = reader.ReadF32();
    commands.previous.command = ReadCommand(reader);
    commands.response.command = ReadCommand(reader);

    if (reader.Overflowed() || snapshot.player_count > reader.Remaining() / SnapshotPlayerBytes) {
        error = "truncated snapshot frame";
        return false;
    }

    frame.players.resize(snapshot.player_count);
    for (bb_player_state &player : frame.players) {
        player.entity_index = reader.ReadS32();
        player.team = reader.ReadS32();
        player.flags = reader.ReadU32();
        player.origin = ReadVec3(reader);
        player.velocity = ReadVec3(reader);
        player.view_angles = ReadVec3(reader);
        player.punch_angles = ReadVec3(reader);
        player.health = reader.ReadF32();
        player.armor = reader.ReadF32();
        player.weapon_id = reader.ReadS32();
        player.weapon_clip = reader.ReadS32();
    }

    snapshot.players = frame.players.data();
    m_position += reader.Position();
    return true;
}

} // namespace cse::botbrain::demo
