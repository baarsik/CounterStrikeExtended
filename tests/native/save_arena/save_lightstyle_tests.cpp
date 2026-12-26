#include "server.h"
#include "host_cmd.h"
#include "eiface.h"
#include "zone.h"

#include <array>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

#ifndef _WIN32
#include <strings.h>
#endif

server_t sv{};
DLL_FUNCTIONS gEntityInterface{};

namespace {
constexpr int SavedStyleBytes = 64;
constexpr int SavedMapNameBytes = 32;
constexpr int NegativeIndex = -1;
constexpr int HighestValidIndex = MAX_LIGHTSTYLES - 1;
constexpr int TerminatedStyleCount = 4;
constexpr int InvalidRecordCount = 2;
SAVELIGHTSTYLE records[] = {
    {0, "mmnmmommommnonmmonqnmmo"},
    {1, ""},
    {2, "a"},
    {3, "ab"},
    {NegativeIndex, "abc"},
    {MAX_LIGHTSTYLES, "def"},
    {HighestValidIndex, {}},
};
std::array<std::unique_ptr<char[]>, std::size(records)> allocations;
std::size_t allocated = 0;
int printed = 0;
int dllReads = 0;

enum Token : unsigned short {
    SaveHeaderToken,
    LightstyleToken,
    LightStyleCountToken,
    ConnectionCountToken,
    MapNameToken,
    IndexToken,
    StyleToken,
    TokenCount,
};
char *tokens[TokenCount] = {
    const_cast<char *>("Save Header"),
    const_cast<char *>("LIGHTSTYLE"),
    const_cast<char *>("lightStyleCount"),
    const_cast<char *>("connectionCount"),
    const_cast<char *>("mapName"),
    const_cast<char *>("index"),
    const_cast<char *>("style"),
};

void Check(bool condition, const char *message) {
    if (!condition) {
        std::fprintf(stderr, "%s\n", message);
        std::abort();
    }
}

// Writes records in the game DLL's layout: a field group marker, then a header per field.
struct Writer {
    std::vector<char> bytes;

    void Short(unsigned short value) {
        const auto *data = reinterpret_cast<const char *>(&value);
        bytes.insert(bytes.end(), data, data + sizeof(value));
    }
    void Field(Token token, const void *payload, unsigned short size) {
        Short(size);
        Short(token);
        const auto *data = static_cast<const char *>(payload);
        bytes.insert(bytes.end(), data, data + size);
    }
    void Marker(Token token, std::int32_t fieldCount) {
        Field(token, &fieldCount, sizeof(fieldCount));
    }
    void Integer(Token token, std::int32_t value) {
        Field(token, &value, sizeof(value));
    }
    void Header(std::int32_t lightStyleCount, std::int32_t connectionCount = 0) {
        char mapName[SavedMapNameBytes] = "c1a0";
        Marker(SaveHeaderToken, 3);
        Integer(LightStyleCountToken, lightStyleCount);
        Integer(ConnectionCountToken, connectionCount);
        Field(MapNameToken, mapName, sizeof(mapName));
    }
    void Light(const SAVELIGHTSTYLE &light, unsigned short styleBytes = SavedStyleBytes) {
        Marker(LightstyleToken, 2);
        Integer(IndexToken, light.index);
        Field(StyleToken, light.style, styleBytes);
    }
};

// Copies fields the way the game DLL restores them: by name, trusting each saved byte count.
void ReadFields(SAVERESTOREDATA *save, const char *name, void *output, TYPEDESCRIPTION *fields, int fieldCount) {
    ++dllReads;
    if (std::strcmp(name, "LIGHTSTYLE") == 0) {
        Check(fieldCount == 2
            && fields[0].fieldType == FIELD_INTEGER && fields[0].fieldSize == 1
            && fields[0].fieldOffset == offsetof(SAVELIGHTSTYLE, index)
            && fields[1].fieldType == FIELD_CHARACTER && fields[1].fieldSize == SavedStyleBytes
            && fields[1].fieldOffset == offsetof(SAVELIGHTSTYLE, style),
            "Saved lightstyle format changed");
    }
    const auto read = [&](void *value, std::size_t size) {
        std::memcpy(value, save->pCurrentData, size);
        save->pCurrentData += size;
        save->size += static_cast<int>(size);
    };
    unsigned short bytes = 0;
    unsigned short token = 0;
    std::int32_t savedFields = 0;
    read(&bytes, sizeof(bytes));
    read(&token, sizeof(token));
    read(&savedFields, sizeof(savedFields));
    for (std::int32_t field = 0; field < savedFields; ++field) {
        read(&bytes, sizeof(bytes));
        read(&token, sizeof(token));
        for (int index = 0; index < fieldCount; ++index) {
            if (std::strcmp(fields[index].fieldName, save->pTokens[token]) == 0) {
                std::memcpy(static_cast<char *>(output) + fields[index].fieldOffset, save->pCurrentData, bytes);
            }
        }
        save->pCurrentData += bytes;
        save->size += bytes;
    }
}
} // namespace

int Q_strlen(const char *text) {
    return static_cast<int>(std::strlen(text));
}

void Q_memcpy(void *output, const void *input, int bytes) {
    std::memcpy(output, input, static_cast<std::size_t>(bytes));
}

int Q_strcmp(const char *first, const char *second) {
    return std::strcmp(first, second);
}

int Q_strcasecmp(const char *first, const char *second) {
#ifdef _WIN32
    return _stricmp(first, second);
#else
    return strcasecmp(first, second);
#endif
}

void *Hunk_Alloc(int bytes) {
    auto &allocation = allocations.at(allocated++);
    allocation = std::make_unique<char[]>(static_cast<std::size_t>(bytes));
    return allocation.get();
}

void Con_Printf(const char *, ...) {
    ++printed;
}

#include "save_tables.inc"

namespace {
bool Read(std::vector<char> &bytes, int updateGlobals, SAVE_HEADER &header) {
    SAVERESTOREDATA save{};
    save.pBaseData = bytes.data();
    save.pCurrentData = bytes.data();
    save.bufferSize = static_cast<int>(bytes.size());
    save.pTokens = tokens;
    save.tokenCount = TokenCount;
    printed = 0;
    dllReads = 0;
    return ReadSaveTables(&save, &header, updateGlobals);
}

// A malformed table is refused before the game DLL reads the bad record, and no global changes.
void CheckRejected(Writer writer, int expectedDllReads, const char *message) {
    char priorStyle[] = "previous";
    sv.lightstyles[0] = priorStyle;
    allocated = 0;
    SAVE_HEADER header{};
    Check(!Read(writer.bytes, 1, header) && printed == 1 && dllReads == expectedDllReads && allocated == 0
        && sv.lightstyles[0] == priorStyle, message);
}
} // namespace

int main() {
    auto &last = records[std::size(records) - 1];
    std::memset(last.style, 'z', sizeof(last.style));

    Writer valid;
    valid.Header(static_cast<std::int32_t>(std::size(records)));
    for (const auto &light : records) {
        valid.Light(light);
    }

    char priorStyle[] = "previous";
    sv.lightstyles[0] = priorStyle;
    gEntityInterface.pfnSaveReadFields = ReadFields;
    SAVE_HEADER header{};
    Check(Read(valid.bytes, 0, header), "Valid save tables were rejected");
    Check(dllReads == static_cast<int>(std::size(records)) + 1 && allocated == 0 && printed == 0
        && sv.lightstyles[0] == priorStyle && std::strcmp(header.mapName, "c1a0") == 0,
        "Save table read modified global lightstyles");

    Check(Read(valid.bytes, 1, header), "Valid save tables were rejected");
    Check(printed == InvalidRecordCount && allocated == std::size(records) - InvalidRecordCount,
        "Invalid lightstyle indices were processed");
    for (int index = 0; index < TerminatedStyleCount; ++index) {
        Check(sv.lightstyles[index] && std::strcmp(sv.lightstyles[index], records[index].style) == 0,
            "Saved lightstyle pattern changed");
    }
    Check(sv.lightstyles[HighestValidIndex]
        && sv.lightstyles[HighestValidIndex] == std::string(SavedStyleBytes - 1, 'z'),
        "Maximum-width lightstyle was not terminated correctly");

    // A style field shorter than its description would let the DLL copy past the record.
    Writer shortStyle;
    shortStyle.Header(1);
    shortStyle.Light(records[0], SavedStyleBytes - 1);
    CheckRejected(shortStyle, 1, "Short lightstyle field was accepted");

    // A field whose byte count runs past the buffer.
    Writer truncated;
    truncated.Header(1);
    truncated.Light(records[0]);
    truncated.bytes.pop_back();
    CheckRejected(truncated, 1, "Truncated lightstyle record was accepted");

    // Counts that would index past the engine's fixed tables.
    Writer connections;
    connections.Header(0, MAX_LEVEL_CONNECTIONS + 1);
    CheckRejected(connections, 1, "Connection count past levelList was accepted");
    Writer lights;
    lights.Header(MAX_LIGHTSTYLES + 1);
    CheckRejected(lights, 1, "Lightstyle count past MAX_LIGHTSTYLES was accepted");

    // A record marker naming a different record.
    Writer wrongName;
    wrongName.Header(1);
    const auto recordStart = wrongName.bytes.size();
    wrongName.Light(records[0]);
    wrongName.bytes[recordStart + sizeof(unsigned short)] = static_cast<char>(SaveHeaderToken);
    CheckRejected(wrongName, 1, "Mismatched record marker was accepted");

    // Integer fields must hold exactly one four-byte value.
    Writer wideInteger;
    wideInteger.Marker(SaveHeaderToken, 1);
    const std::int64_t wide = 0;
    wideInteger.Field(LightStyleCountToken, &wide, sizeof(wide));
    CheckRejected(wideInteger, 0, "Oversized integer field was accepted");

    std::puts("Saved lightstyles, header bounds and record validation passed");
}
