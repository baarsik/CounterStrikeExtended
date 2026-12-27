#include "fakes.h"

#include "HLTV/Console/PrintableText.h"

#include <climits>

extern "C" char com_token[1024];

namespace {

void InfoLong() {
    InfoString info(4096);
    for (const std::string& text : {
        "\\" + std::string(2000, 'k') + "\\v\\name\\viewer",
        "\\key\\" + std::string(2000, 'v') + "\\name\\viewer"}) {
        std::string copy = text;
        Require(info.SetString(&copy[0]), "user info is stored");
        Require(std::string(info.ValueForKey("name")) == "viewer", "keys behind an oversized one are found");
        Require(info.RemoveKey("name"), "keys behind an oversized one are removed");
        Require(std::string(info.ValueForKey("name")).empty(), "the key is gone");
    }
    const std::string longest(511, 'v');
    std::string text = "\\key\\" + longest;
    info.SetString(&text[0]);
    Require(info.ValueForKey("key") == longest, "a value that fits is returned whole");
}

void InfoCharacter() {
    InfoString info(256);
    Require(info.SetValueForKey("name", "caf\xE9"), "high-bit text is accepted");
    Require(std::string(info.ValueForKey("name")) == "cafi", "high-bit text keeps its stored form");
    Require(info.SetValueForKey("name", "a\xDC" "rate\xDC" "9"), "value");
    Require(std::string(info.ValueForKey("rate")).empty(), "a value cannot start another key");
    Require(std::string(info.ValueForKey("name")) == "arate9", "the separator is left out");
}

void FileBase() {
    const auto base = [](const std::string& path) {
        Bytes input(path.begin(), path.end());
        input.push_back(0);
        char output[64] = "unchanged";
        COM_FileBase(reinterpret_cast<char*>(input.data()), output);
        return std::string(output);
    };
    Require(base("maps/de_dust2.bsp") == "de_dust2" && base("cstrike") == "cstrike" && base("a\\b.c") == "b",
        "ordinary paths");
    Require(base("").empty(), "an empty path has an empty base");
    Require(base("maps/").empty(), "a folder has an empty base");
    Require(base("maps.old/x") == "x", "a dot in the folder");

    char path[32] = "";
    COM_DefaultExtension(path, const_cast<char*>(".cfg"));
    Require(std::string(path) == ".cfg", "an empty name gets the extension");
    std::snprintf(path, sizeof(path), "server");
    COM_DefaultExtension(path, const_cast<char*>(".cfg"));
    Require(std::string(path) == "server.cfg", "a name gets the extension");
    COM_DefaultExtension(path, const_cast<char*>(".cfg"));
    Require(std::string(path) == "server.cfg", "an extension is kept");
}

void LongToken() {
    for (const bool quoted : {false, true}) {
        std::string text = quoted ? "\"" + std::string(5000, 't') + "\" next" : std::string(5000, 't') + " next";
        char* rest = COM_Parse(&text[0]);
        Require(std::string(com_token) == std::string(sizeof(com_token) - 1, 't'), "a long token is shortened");
        rest = COM_Parse(rest);
        Require(std::string(com_token) == "next" && rest != nullptr, "parsing continues behind it");
    }
}

// Parses one director command from an exact allocation.
bool Parse(DirectorCmd& command, const Bytes& bytes, int* consumed = nullptr) {
    auto data = std::make_unique<unsigned char[]>(bytes.size());
    std::memcpy(data.get(), bytes.data(), bytes.size());
    BitBuffer stream(data.get(), static_cast<unsigned int>(bytes.size()));
    const bool result = command.ReadFromStream(&stream);
    if (consumed != nullptr) {
        *consumed = stream.CurrentSize();
    }
    return result;
}

void DirectorTruncated() {
    for (int type = DRC_CMD_NONE; type <= DRC_CMD_LAST + 1; ++type) {
        for (int size = 0; size < 40; ++size) {
            Bytes bytes(1, static_cast<unsigned char>(type));
            bytes.insert(bytes.end(), static_cast<std::size_t>(size), static_cast<unsigned char>('A'));
            DirectorCmd command;
            const bool accepted = Parse(command, bytes);
            if (type == DRC_CMD_MESSAGE || type == DRC_CMD_SOUND || type == DRC_CMD_BANNER
                || type == DRC_CMD_STUFFTEXT) {
                Require(!accepted, "text without its terminator or fields is refused");
            }
            Require(command.m_Size >= 0 && command.m_Data.maxSize >= command.m_Size, "consistent size");
            BitBuffer output(512);
            command.WriteToStream(&output);
        }
    }
}

void DirectorText() {
    Bytes bytes(1, DRC_CMD_STUFFTEXT);
    bytes.insert(bytes.end(), 3000, 'x');
    bytes.push_back(0);
    DirectorCmd command;
    Require(Parse(command, bytes), "long text");
    Require(command.ToString() != nullptr && std::strlen(command.ToString()) < 1024, "its description is bounded");
    bytes[0] = DRC_CMD_SOUND;
    bytes.insert(bytes.end(), 4, 0);
    Require(Parse(command, bytes) && std::strlen(command.ToString()) < 1024, "sound description is bounded");
    bytes.insert(bytes.begin() + 1, 29, 1);
    bytes[0] = DRC_CMD_MESSAGE;
    Require(Parse(command, bytes) && std::strlen(command.ToString()) < 1024, "message description is bounded");
}

void DirectorValid() {
    // Payload sizes after the type byte, as stock proxies send them, and the bytes the parser consumes.
    const std::map<int, int> sizes = {{DRC_CMD_START, 0}, {DRC_CMD_EVENT, 8}, {DRC_CMD_MODE, 1},
        {DRC_CMD_CAMERA, 15}, {DRC_CMD_TIMESCALE, 4}, {DRC_CMD_STATUS, 10}, {DRC_CMD_CHASE, 7}, {DRC_CMD_INEYE, 1},
        {DRC_CMD_MAP, 10}, {DRC_CMD_CAMPATH, 14}};
    for (const auto& entry : sizes) {
        Bytes bytes(1, static_cast<unsigned char>(entry.first));
        for (int index = 0; index < entry.second + 20; ++index) {
            bytes.push_back(static_cast<unsigned char>(index + 1));
        }
        DirectorCmd command;
        int consumed = 0;
        Require(Parse(command, bytes, &consumed) && consumed == entry.second + 1, "fixed payload consumption");
        Require(command.m_Size == entry.second
            && std::memcmp(command.m_Data.data, bytes.data() + 1, static_cast<std::size_t>(command.m_Size)) == 0,
            "fixed payload bytes");
    }
    Bytes waypoints = {DRC_CMD_WAYPOINTS, 2};
    waypoints.insert(waypoints.end(), 28, 5);
    waypoints.push_back(99);
    DirectorCmd command;
    int consumed = 0;
    Require(Parse(command, waypoints, &consumed) && consumed == 30, "waypoint list consumption");
}

void DirectorCommand() {
    FakeSystem system;
    FakeWorld& world = *new FakeWorld;
    char empty[] = "";
    world.Init(&system, 3, empty);
    Director director;
    Require(director.Init(&system, 5, empty), "director");
    director.NewGame(&world, nullptr);
    {
        DirectorCmd command;
        char text[] = "say hello";
        command.SetStuffTextData(text);
        command.SetTime(5.0f);
        Require(director.AddCommand(&command) == 1, "a command is queued");
    }
    BitBuffer stream(512);
    director.WriteCommands(&stream, 4.0f, 6.0f);
    const std::string written(stream.data, stream.currentByte);
    Require(written == std::string("\x33\x0b\x0asay hello\0", 13), "the queued copy owns its text");

    DirectorCmd invalid;
    for (const int type : {-1, 0, DRC_CMD_LAST + 1, INT_MIN, INT_MAX}) {
        invalid.m_Type = type;
        invalid.m_Size = 0;
        Require(director.AddCommand(&invalid) == 0, "an unknown command is not queued");
    }
    director.ShutDown();
}

void DirectorPlayer() {
    FakeSystem system;
    FakeWorld& world = *new FakeWorld;
    char empty[] = "";
    world.Init(&system, 3, empty);
    world.maxClients = 255;
    Director director;
    Require(director.Init(&system, 5, empty), "director");
    director.NewGame(&world, nullptr);
    std::vector<entity_state_t> entities(200);
    for (std::size_t index = 0; index < entities.size(); ++index) {
        entities[index].number = static_cast<int>(index) + 1;
    }
    frame_t frame = {};
    // The last history entry: writes past its players leave the allocation.
    frame.seqnr = MAX_DIRECTOR_HISTORY - 1;
    frame.time = 1.0f;
    frame.entities = entities.data();
    frame.entitynum = static_cast<unsigned int>(entities.size());
    director.AnalyseFrame(&frame);
    director.ShutDown();
}

void FormatText() {
    const std::string longText(3000, 'x');
    Require(std::string(COM_VarArgs(const_cast<char*>("%s"), longText.c_str())) == std::string(1023, 'x'),
        "formatted text is terminated");
    Require(std::string(COM_FormatTime(65.0f)) == "01:05", "time");
    // A demo can hold any time. One that does not fit into an integer gives the same text on every platform.
    Require(std::string(COM_FormatTime(1.0e10f)) == "-596523:202458048:-8", "a time after every integer");
}

void PrintableText() {
    char text[] = "\tname \x1b]0;title\x07 \x03 \x05\x7f caf\xE9\r\n";
    ReplaceControlCharacters(text);
    Require(std::string(text) == "\tname  ]0;title  \x03    caf\xE9\r\n", "printed text cannot control the terminal");
}

}

bool RunTextScenario(const std::string& scenario) {
    if (scenario == "text-info-long") {
        InfoLong();
    } else if (scenario == "text-info-character") {
        InfoCharacter();
    } else if (scenario == "text-file-base") {
        FileBase();
    } else if (scenario == "text-token") {
        LongToken();
    } else if (scenario == "text-director-truncated") {
        DirectorTruncated();
    } else if (scenario == "text-director-text") {
        DirectorText();
    } else if (scenario == "text-director-valid") {
        DirectorValid();
    } else if (scenario == "text-director-command") {
        DirectorCommand();
    } else if (scenario == "text-director-player") {
        DirectorPlayer();
    } else if (scenario == "text-format") {
        FormatText();
    } else if (scenario == "text-printable") {
        PrintableText();
    } else {
        return false;
    }
    return true;
}
