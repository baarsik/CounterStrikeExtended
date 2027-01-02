#include "harness.h"

#include "common/entity_state.h"
#include "common/legacy_demo_records.h"
#include "common/weaponinfo.h"

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <iostream>

namespace {
constexpr int VariableSize = 255;
constexpr int DemoCommandHeaderInts = 7;

struct OpenFile {
    Bytes* data;
    Bytes owned;
    std::size_t position = 0;
};

std::string Format(const char* format, va_list arguments) {
    char text[4096];
    std::vsnprintf(text, sizeof(text), format, arguments);
    return text;
}
} // namespace

int RunScenarios(const Scenario* const* tables, const char* name) {
    try {
        for (; *tables != nullptr; ++tables) {
            for (const Scenario* entry = *tables; entry->name != nullptr; ++entry) {
                if (std::strcmp(entry->name, name) == 0) {
                    entry->run();
                    return 0;
                }
            }
        }
        std::cerr << "Unknown scenario " << name << '\n';
    } catch (const std::exception& error) {
        std::cerr << name << ": " << error.what() << '\n';
    }
    return 1;
}

FileHandle_t MemoryFileSystem::Open(const char* name, const char* options, const char*) {
    auto* file = new OpenFile;
    const bool writing = std::strchr(options, 'w') != nullptr;
    if (writing) {
        files[name].clear();
    }
    const auto found = files.find(name);
    if (found != files.end()) {
        file->data = &found->second;
        return file;
    }
    std::FILE* disk = allowDisk ? std::fopen(name, "rb") : nullptr;
    if (disk == nullptr) {
        delete file;
        return nullptr;
    }
    std::fseek(disk, 0, SEEK_END);
    file->owned.resize(static_cast<std::size_t>(std::ftell(disk)));
    std::fseek(disk, 0, SEEK_SET);
    const std::size_t read = std::fread(file->owned.data(), 1, file->owned.size(), disk);
    std::fclose(disk);
    file->owned.resize(read);
    file->data = &file->owned;
    return file;
}

void MemoryFileSystem::Close(FileHandle_t file) {
    delete static_cast<OpenFile*>(file);
}

void MemoryFileSystem::Seek(FileHandle_t handle, int position, FileSystemSeek_t origin) {
    auto* file = static_cast<OpenFile*>(handle);
    long long target = position;
    if (origin == FILESYSTEM_SEEK_CURRENT) {
        target += static_cast<long long>(file->position);
    } else if (origin == FILESYSTEM_SEEK_TAIL) {
        target += static_cast<long long>(file->data->size());
    }
    // Like fseek, a negative position leaves the file where it was.
    if (target >= 0) {
        file->position = static_cast<std::size_t>(target);
    }
}

unsigned int MemoryFileSystem::Tell(FileHandle_t handle) {
    return static_cast<unsigned int>(static_cast<OpenFile*>(handle)->position);
}

unsigned int MemoryFileSystem::Size(FileHandle_t handle) {
    return static_cast<unsigned int>(static_cast<OpenFile*>(handle)->data->size());
}

int MemoryFileSystem::Read(void* buffer, int size, FileHandle_t handle) {
    auto* file = static_cast<OpenFile*>(handle);
    Require(size >= 0, "Negative file read");
    const std::size_t length = file->data->size();
    const std::size_t left = file->position < length ? length - file->position : 0;
    const std::size_t count = left < static_cast<std::size_t>(size) ? left : static_cast<std::size_t>(size);
    if (count != 0) {
        std::memcpy(buffer, file->data->data() + file->position, count);
    }
    file->position += count;
    return static_cast<int>(count);
}

int MemoryFileSystem::Write(const void* buffer, int size, FileHandle_t handle) {
    auto* file = static_cast<OpenFile*>(handle);
    Require(size >= 0, "Negative file write");
    const std::size_t end = file->position + static_cast<std::size_t>(size);
    if (file->data->size() < end) {
        file->data->resize(end);
    }
    std::memcpy(file->data->data() + file->position, buffer, static_cast<std::size_t>(size));
    file->position = end;
    return size;
}

void* TestSystem::QueryInterface(const char* name) {
    if (cse::modules::Is(name, cse::modules::SystemName)) {
        return static_cast<IBaseSystem*>(this);
    }
    return BaseSystemModule::QueryInterface(name);
}

void TestSystem::Printf(char* format, ...) {
    va_list arguments;
    va_start(arguments, format);
    printed += Format(format, arguments);
    va_end(arguments);
}

void TestSystem::DPrintf(char* format, ...) {
    va_list arguments;
    va_start(arguments, format);
    printed += Format(format, arguments);
    va_end(arguments);
}

void TestSystem::Errorf(char* format, ...) {
    va_list arguments;
    va_start(arguments, format);
    printed += "FATAL " + Format(format, arguments);
    va_end(arguments);
    ++fatalErrors;
}

char* TestSystem::CheckParam(char* name) {
    static char cacheSize[] = "8";
    return std::strcmp(name, "-cachesize") == 0 ? cacheSize : nullptr;
}

unsigned char* TestSystem::LoadFile(const char* name, int* length) {
    FileHandle_t file = fileSystem.Open(name, "rb");
    if (file == nullptr) {
        return nullptr;
    }
    const int size = static_cast<int>(fileSystem.Size(file));
    auto* buffer = static_cast<unsigned char*>(std::malloc(static_cast<std::size_t>(size) + 1));
    fileSystem.Read(buffer, size, file);
    fileSystem.Close(file);
    buffer[size] = 0;
    *length = size;
    return buffer;
}

void TestSystem::FreeFile(unsigned char* buffer) {
    std::free(buffer);
}

ISystemModule* TestSystem::GetModule(char* name, char*, char*) {
    const auto found = modules.find(name);
    return found == modules.end() ? nullptr : found->second;
}

bool TestSystem::RemoveModule(ISystemModule* module) {
    module->ShutDown();
    return true;
}

Writer& Writer::Byte(int value) {
    bytes.push_back(static_cast<unsigned char>(value));
    return *this;
}

Writer& Writer::Short(int value) {
    return Byte(value & 0xFF).Byte(value >> 8 & 0xFF);
}

Writer& Writer::Long(std::uint32_t value) {
    return Short(static_cast<int>(value & 0xFFFF)).Short(static_cast<int>(value >> 16));
}

Writer& Writer::Float(float value) {
    std::uint32_t bits;
    std::memcpy(&bits, &value, sizeof(bits));
    return Long(bits);
}

Writer& Writer::String(const std::string& text) {
    bytes.insert(bytes.end(), text.begin(), text.end());
    return Byte(0);
}

Writer& Writer::Raw(const Bytes& data) {
    bytes.insert(bytes.end(), data.begin(), data.end());
    return *this;
}

Writer& Writer::Fill(std::size_t count, int value) {
    bytes.insert(bytes.end(), count, static_cast<unsigned char>(value));
    return *this;
}

Writer& Writer::Bits(std::uint32_t value, int count) {
    constexpr int BitsPerByte = 8;
    for (int i = 0; i < count; ++i) {
        if (m_Bit == 0) {
            bytes.push_back(0);
        }
        if ((value >> i & 1u) != 0) {
            bytes.back() = static_cast<unsigned char>(bytes.back() | 1u << m_Bit);
        }
        m_Bit = (m_Bit + 1) % BitsPerByte;
    }
    return *this;
}

Writer& Writer::End() {
    m_Bit = 0;
    return *this;
}

void WriteDeltaDescription(Writer& out, const std::string& name, const std::vector<DeltaField>& fields,
    int declaredCount) {
    constexpr int DeltaDescriptionMessage = 14;
    constexpr std::uint32_t AllMetaFields = 0x7F;
    constexpr float MetaScale = 4000.0f;
    out.Byte(DeltaDescriptionMessage).String(name);
    out.Bits(declaredCount < 0 ? static_cast<std::uint32_t>(fields.size()) : static_cast<std::uint32_t>(declaredCount),
        16);
    for (const DeltaField& field : fields) {
        out.Bits(1, 3).Bits(AllMetaFields, 8);
        out.Bits(field.type, 32);
        for (const char ch : field.name) {
            out.Bits(static_cast<unsigned char>(ch), 8);
        }
        out.Bits(0, 8);
        out.Bits(static_cast<std::uint32_t>(field.offset), 16);
        out.Bits(static_cast<std::uint32_t>(field.size), 8);
        out.Bits(static_cast<std::uint32_t>(field.bits), 8);
        out.Bits(static_cast<std::uint32_t>(field.scale * MetaScale), 32);
        out.Bits(static_cast<std::uint32_t>(MetaScale), 32);
    }
    out.End();
}

DemoFileBuilder::DemoFileBuilder() {
    cse::demo::LegacyDemoHeader header{};
    std::strcpy(header.szFileStamp, "HLDEMO");
    header.nDemoProtocol = 5;
    header.nNetProtocolVersion = 48;
    std::strcpy(header.szMapName, "de_test");
    std::strcpy(header.szDllDir, "cstrike");
    const auto* raw = reinterpret_cast<const unsigned char*>(&header);
    body.Raw(Bytes(raw, raw + sizeof(header)));
}

void DemoFileBuilder::Block(int command, float time, const Bytes& data) {
    body.Byte(command).Float(time).Long(static_cast<std::uint32_t>(sequence)).Raw(data);
}

void DemoFileBuilder::Packet(float time, const Bytes& message) {
    constexpr int GamePacket = 1;
    Block(GamePacket, time, {});
    body.Fill(sizeof(cse::demo::LegacyDemoFrame), 0);
    body.Long(static_cast<std::uint32_t>(sequence));
    body.Fill((DemoCommandHeaderInts - 1) * sizeof(std::int32_t), 0);
    body.Long(static_cast<std::uint32_t>(message.size())).Raw(message);
    ++sequence;
}

Bytes DemoFileBuilder::Finish() const {
    constexpr int EntryCount = 2;
    constexpr int NextSection = 5;
    Writer file = body;
    // The only section holds every packet; the second entry points at its end marker.
    const auto end = static_cast<std::int32_t>(file.bytes.size());
    file.Byte(NextSection).Float(0.0f).Long(0);
    file.Byte(NextSection).Float(0.0f).Long(0);
    const auto directory = static_cast<std::int32_t>(file.bytes.size());
    file.Long(EntryCount);
    for (int i = 0; i < EntryCount; ++i) {
        cse::demo::LegacyDemoEntry entry{};
        entry.nOffset = i == 0 ? static_cast<std::int32_t>(sizeof(cse::demo::LegacyDemoHeader)) : end;
        const auto* raw = reinterpret_cast<const unsigned char*>(&entry);
        file.Raw(Bytes(raw, raw + sizeof(entry)));
    }
    std::memcpy(file.bytes.data() + offsetof(cse::demo::LegacyDemoHeader, nDirectoryOffset), &directory,
        sizeof(directory));
    return file.bytes;
}

Bytes StuffText(const std::string& command) {
    constexpr int StuffTextMessage = 9;
    return Writer().Byte(StuffTextMessage).String(command).bytes;
}

Bytes ServerInfo(const SessionOptions& options) {
    Writer out;
    out.Byte(11).Long(48).Long(1234).Long(0x11223344);
    out.Fill(16, 0x5A);
    out.Byte(options.maxClients).Byte(options.playerNumber).Byte(0);
    out.String(options.gameDirectory).String("Test server").String(options.level).String("").Byte(0);
    return out.bytes;
}

Bytes Descriptions() {
    const std::vector<DeltaField> entity = {
        {DeltaFloat, "origin[0]", offsetof(entity_state_t, origin), 4, 16, 8.0f},
        {DeltaInteger, "modelindex", offsetof(entity_state_t, modelindex), 4, 10},
        {DeltaShort, "solid", offsetof(entity_state_t, solid), 2, 3},
        {DeltaByte, "rendercolor.r", offsetof(entity_state_t, rendercolor), 1, 8},
    };
    Writer out;
    WriteDeltaDescription(out, "entity_state_t", entity);
    WriteDeltaDescription(out, "entity_state_player_t", entity);
    WriteDeltaDescription(out, "custom_entity_state_t", entity);
    WriteDeltaDescription(out, "clientdata_t",
        {{DeltaFloat, "health", offsetof(clientdata_t, health), 4, 10},
            {DeltaString, "physinfo", offsetof(clientdata_t, physinfo), 1, 1}});
    WriteDeltaDescription(out, "weapon_data_t", {{DeltaInteger, "m_iClip", offsetof(weapon_data_t, m_iClip), 4, 10}});
    WriteDeltaDescription(out, "event_t", {{DeltaInteger, "iparam1", 48, 4, 16}});
    WriteDeltaDescription(out, "usercmd_t", {{DeltaByte, "msec", 2, 1, 8}});
    return out.bytes;
}

Bytes Baselines() {
    constexpr int NormalEntity = 1;
    Writer out;
    out.Byte(22);
    for (int entity = 1; entity <= SessionEntities; ++entity) {
        out.Bits(static_cast<std::uint32_t>(entity), 11).Bits(NormalEntity, 2);
        // Model index only.
        out.Bits(1, 3).Bits(2, 8).Bits(static_cast<std::uint32_t>(10 + entity), 10);
    }
    out.Bits(0xFFFF, 16).Bits(0, 6).End();
    return out.bytes;
}

Bytes Signon(const SessionOptions& options) {
    constexpr std::size_t UserMessageNameBytes = 16;
    Writer out;
    out.Raw(ServerInfo(options)).Raw(Descriptions());
    std::string name = options.userMessage;
    name.resize(UserMessageNameBytes, '\0');
    out.Byte(39).Byte(SessionSayText).Byte(VariableSize).Raw(Bytes(name.begin(), name.end()));
    for (const std::string& command : options.commands) {
        out.Raw(StuffText(command));
    }
    out.Byte(13).Byte(0).Long(7).String("\\name\\Player\\model\\gign").Fill(16, 0x11);
    out.Raw(Baselines()).Byte(25).Byte(1);
    return out.bytes;
}

static void ClientData(Writer& out, int previousSequence) {
    out.Byte(15);
    out.Bits(previousSequence >= 0 ? 1 : 0, 1);
    if (previousSequence >= 0) {
        out.Bits(static_cast<std::uint32_t>(previousSequence), 8);
    }
    out.Bits(1, 3).Bits(3, 8).Bits(100, 10).Bits('h', 8).Bits('i', 8).Bits(0, 8);
    // One weapon, then the end of the list.
    out.Bits(1, 1).Bits(5, 6).Bits(1, 3).Bits(1, 8).Bits(30, 10).Bits(0, 1).End();
}

Bytes FullFrame(float time) {
    Writer out;
    out.Byte(7).Float(time);
    ClientData(out, -1);
    out.Byte(40).Short(SessionEntities);
    for (int entity = 0; entity < SessionEntities; ++entity) {
        // The next number, a normal entity, its own baseline; origin and colour change.
        out.Bits(1, 1).Bits(0, 1).Bits(0, 1);
        out.Bits(1, 3).Bits(9, 8).Bits(static_cast<std::uint32_t>(80 + entity), 16).Bits(200, 8);
    }
    out.Bits(0, 16).End();
    out.Byte(SessionSayText).Byte(7).Byte(1).Byte(2).String("Test");
    return out.bytes;
}

Bytes DeltaFrame(float time, int previousSequence) {
    Writer out;
    out.Byte(7).Float(time);
    ClientData(out, previousSequence);
    out.Byte(41).Short(SessionEntities).Byte(previousSequence);
    // Entity 2 changes its origin; entity 1 stays.
    out.Bits(0, 1).Bits(0, 1).Bits(2, 6).Bits(0, 1);
    out.Bits(1, 3).Bits(1, 8).Bits(96, 16);
    out.Bits(0, 16).End();
    return out.bytes;
}
