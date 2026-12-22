#include "fakes.h"

namespace {

// clc_* message numbers of the client-to-server protocol.
constexpr int ClientStringCommand = 3;
constexpr int ClientDelta = 4;
constexpr int ClientVoiceData = 8;

const NetAddress Viewer = MakeAddress(20);

Bytes StringCommand(const std::string& text) {
    Bytes result(1, static_cast<unsigned char>(ClientStringCommand));
    result.insert(result.end(), text.begin(), text.end());
    result.push_back(0);
    return result;
}

void Process(ProxyClient* client, const Bytes& bytes) {
    NetPacket packet;
    packet.connectionless = false;
    packet.data.Resize(static_cast<unsigned int>(bytes.size()));
    packet.data.WriteBuf(bytes.data(), static_cast<int>(bytes.size()));
    packet.data.Reset();
    client->ProcessMessage(&packet);
}

int Waiting(ProxyClient* client, int stream) {
    int count = 0;
    for (NetChannel::fragbufwaiting_t* wait = client->clientChannel.waitlist[stream]; wait; wait = wait->next) {
        ++count;
    }
    return count;
}

void Name() {
    ProxyFixture fixture;
    ProxyClient* client = fixture.AddClient(Viewer);
    fixture.Command(client, "name");
    Require(std::string(client->GetClientName()) == "viewer", "a name command without a name changes nothing");
    fixture.Command(client, "name Bob the Viewer");
    Require(std::string(client->GetClientName()) == "Bob the Viewer", "an ordinary rename works");
    fixture.Command(client, "name " + std::string(1900, 'n'));
    Require(std::string(client->GetClientName()) == std::string(31, 'n'), "a long name keeps its first characters");
    Require(std::string(client->GetUserInfo()->ValueForKey("name")) == std::string(32, 'n'),
        "the user info keeps its existing length");
}

void VoiceLength() {
    ProxyFixture fixture;
    std::snprintf(fixture.proxy.adminPassword, sizeof(fixture.proxy.adminPassword), "secret");
    ProxyClient* client = fixture.AddClient(Viewer, "\\name\\host\\*hltv\\3\\password\\secret");
    Require(client->GetClientType() == TYPE_COMMENTATOR, "commentator");
    ProxyClient* listener = fixture.AddClient(MakeAddress(21));
    listener->state = BaseClient::CLIENT_RUNNING;
    listener->voiceEnabled = true;

    Bytes voice = {static_cast<unsigned char>(ClientVoiceData), 5, 0, 'h', 'e', 'l', 'l', 'o'};
    Process(client, voice);
    Bytes expected = {53, 0, 5, 0, 'h', 'e', 'l', 'l', 'o'};
    Require(listener->clientChannel.unreliableStream.CurrentSize() == static_cast<int>(expected.size())
        && std::memcmp(listener->clientChannel.unreliableStream.data, expected.data(), expected.size()) == 0,
        "commentator voice is relayed unchanged");

    for (const int length : {3000, 4096, -1, -9, -32768}) {
        voice[1] = static_cast<unsigned char>(length & 0xff);
        voice[2] = static_cast<unsigned char>((length >> 8) & 0xff);
        ProxyClient* sender = fixture.AddClient(MakeAddress(22), "\\name\\host\\*hltv\\3\\password\\secret");
        Process(sender, voice);
        ProxyClient* spectator = fixture.AddClient(MakeAddress(23));
        Process(spectator, voice);
    }
    Require(listener->clientChannel.unreliableStream.CurrentSize() == static_cast<int>(expected.size()),
        "voice data with an impossible length is not relayed");
    Require(fixture.system.errors.empty(), "no fatal error");
}

void StarKey() {
    ProxyFixture fixture;
    ProxyClient* client = fixture.AddClient(Viewer);
    fixture.Command(client, "setinfo *hltv 1");
    Require(client->GetClientType() == TYPE_CLIENT, "a connected spectator cannot become a relay");
    fixture.Command(client, "setinfo *hltv 3");
    Require(client->GetClientType() == TYPE_CLIENT, "a connected spectator cannot become a commentator");
    fixture.Command(client, "setinfo name Alice");
    fixture.Command(client, "setinfo rate 5000");
    Require(std::string(client->GetClientName()) == "Alice" && client->clientChannel.GetRate() == 5000,
        "ordinary keys still apply");

    ProxyClient* relay = fixture.AddClient(MakeAddress(30), "\\name\\Relay\\*hltv\\1\\hdelay\\30");
    Require(relay->GetClientType() == TYPE_PROXY, "a relay still identifies itself when it connects");
    fixture.Command(relay, "setinfo hspecs 12");
    Require(relay->GetClientType() == TYPE_PROXY && std::string(relay->GetUserInfo()->ValueForKey("hspecs")) == "12",
        "a relay keeps its type while it updates its statistics");
}

void State() {
    ProxyFixture fixture;
    ProxyClient* client = fixture.AddClient(Viewer);
    Bytes packet = StringCommand("dropclient");
    for (const char* text : {"sendents", "new", "spawn 7 0"}) {
        const Bytes next = StringCommand(text);
        packet.insert(packet.end(), next.begin(), next.end());
    }
    Process(client, packet);
    fixture.Command(client, "sendents");
    fixture.Command(client, "new");
    Require(fixture.system.errors.empty(), "commands in the wrong state are not fatal for the proxy");
    Require(client->state == BaseClient::CLIENT_DISCONNECTED, "a disconnected client stays disconnected");
}

void Reconnect() {
    ProxyFixture fixture;
    ProxyClient* client = fixture.AddClient(Viewer);
    client->Disconnect(const_cast<char*>("You have been kicked.\n"));
    fixture.proxy.ReconnectClients();
    Require(fixture.system.errors.empty(), "a map change with a disconnected client is not fatal");
    Require(client->state == BaseClient::CLIENT_DISCONNECTED, "a map change does not revive a disconnected client");
    ProxyClient* again = fixture.AddClient(Viewer);
    Require(again == client && client->state == BaseClient::CLIENT_CONNECTING && fixture.system.errors.empty(),
        "a client can connect again before its old entry is removed");
    fixture.Command(client, "new");
    fixture.Command(client, "sendents");
    Require(client->IsActive(), "the new connection becomes active");
}

void EmptyCommand() {
    ProxyFixture fixture;
    ProxyClient* client = fixture.AddClient(Viewer);
    for (const char* text : {"", " ", "\n", "\t\t", "\x80\x81"}) {
        Process(client, StringCommand(text));
    }
    Require(client->state == BaseClient::CLIENT_CONNECTING, "an empty command is ignored");
}

void AfterDisconnect() {
    ProxyFixture fixture;
    ProxyClient* client = fixture.AddClient(Viewer);
    Bytes packet = StringCommand("dropclient");
    const Bytes rename = StringCommand("name Ghost");
    packet.insert(packet.end(), rename.begin(), rename.end());
    Process(client, packet);
    Require(std::string(client->GetClientName()) == "viewer", "input after a disconnect is not processed");
}

void Delta() {
    ProxyFixture fixture;
    ProxyClient* client = fixture.AddClient(Viewer);
    client->state = BaseClient::CLIENT_RUNNING;
    client->SeqNrMap[200] = 4321;
    Process(client, {static_cast<unsigned char>(ClientDelta), 200});
    Require(client->clientDelta == 200 && client->deltaFrameSeqNr == 4321, "a delta request is honoured");
    Process(client, {static_cast<unsigned char>(ClientDelta)});
    Require(client->clientDelta == 0 && client->deltaFrameSeqNr == 0, "a truncated delta request is ignored");
}

void RequestRate() {
    ProxyFixture fixture;
    ProxyClient* client = fixture.AddClient(Viewer);
    client->RunFrame(fixture.system.time);
    constexpr int Flood = 200;
    constexpr int Reasonable = 16;
    for (int index = 0; index < Flood; ++index) {
        fixture.Command(client, "new");
        fixture.Command(client, "spawn 7 0");
        fixture.Command(client, "fullupdate");
    }
    Require(fixture.world.newDataRequests >= 1 && fixture.world.newDataRequests <= Reasonable
        && fixture.world.signonRequests <= Reasonable, "repeated full-state requests are limited");
    Require(Waiting(client, 0) <= Reasonable, "queued full-state replies are limited");
    Require(client->state != BaseClient::CLIENT_DISCONNECTED, "a repeating client is not dropped");

    // An ordinary map change follows shortly after.
    client->RunFrame(fixture.system.time + 5.0);
    const int before = fixture.world.newDataRequests;
    const int signonBefore = fixture.world.signonRequests;
    fixture.Command(client, "new");
    fixture.Command(client, "spawn 7 0");
    fixture.Command(client, "sendents");
    Require(fixture.world.newDataRequests == before + 1 && fixture.world.signonRequests == signonBefore + 1
        && client->IsActive(), "ordinary requests are answered again");
}

void FileRequest() {
    ProxyFixture fixture;
    for (const char* name : {"one.tga", "two.tga"}) {
        fixture.system.files[name] = Bytes(4000, 0x11);
        std::string path = name;
        Require(fixture.proxy.AddResource(&path[0], 0, nullptr) != nullptr, "resource");
    }
    ProxyClient* client = fixture.AddClient(Viewer);
    constexpr int Flood = 500;
    for (int index = 0; index < Flood; ++index) {
        fixture.Command(client, "dlfile one.tga");
        fixture.Command(client, "dlfile ONE.tga");
        fixture.Command(client, "dlfile two.tga");
    }
    Require(Waiting(client, 1) == 2, "each file waits in the queue once");
    fixture.Command(client, "dlfile missing.tga");
    const BitBuffer& reliable = client->clientChannel.reliableStream;
    const std::string sent(reliable.data, reliable.currentByte);
    Require(sent.find("missing.tga") != std::string::npos && sent.find("one.tga") == std::string::npos,
        "only the missing file is reported as failed");
}

void VoiceSlot() {
    ProxyFixture fixture;
    ProxyClient* client = fixture.AddClient(Viewer);
    client->voiceEnabled = true;
    for (const int slot : {-1, 32, 200, 255}) {
        fixture.world.slot = slot;
        client->IsHearingVoices();
        fixture.Command(client, "VModEnable 1");
    }
    fixture.world.slot = 31;
    Require(client->IsHearingVoices(), "the last player slot is valid");
    fixture.Command(client, "vban 80000000");
    Require(!client->IsHearingVoices(), "a ban on the proxy slot mutes voice");
}

}

bool RunClientScenario(const std::string& scenario) {
    if (scenario == "client-name") {
        Name();
    } else if (scenario == "client-voice-length") {
        VoiceLength();
    } else if (scenario == "client-star-key") {
        StarKey();
    } else if (scenario == "client-state") {
        State();
    } else if (scenario == "client-reconnect") {
        Reconnect();
    } else if (scenario == "client-empty-command") {
        EmptyCommand();
    } else if (scenario == "client-after-disconnect") {
        AfterDisconnect();
    } else if (scenario == "client-delta") {
        Delta();
    } else if (scenario == "client-request-rate") {
        RequestRate();
    } else if (scenario == "client-file-request") {
        FileRequest();
    } else if (scenario == "client-voice-slot") {
        VoiceSlot();
    } else {
        return false;
    }
    return true;
}
