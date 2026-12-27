// Demo files of the engine's own playback, and the commands that show and edit a demo file.
#include "engine.h"

#include "client.h"
#include "cl_demo.h"
#include "cmd.h"
#include "sound.h"
#include "sys.h"

#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>

void CL_ListDemo_f();
void CL_AppendDemo_f();
void CL_RemoveDemo_f();
void CL_SwapDemo_f();
void CL_SetDemoInfo_f();
void CL_GameGauge_f();

// File-scope state of cl_demo.cpp that lives from one demo to the next.
extern demodirectory_t demodir;
extern demoheader_t demoheader;
extern demoentry_t* pCurrentEntry;
extern int nCurEntryIndex;
extern int g_iSecond;
extern cvar_t cl_gamegauge;
extern qboolean bInFadeout;

namespace {
// The first byte says what happens with the rest, which is the demo file.
enum Action : std::uint8_t {
    Play,
    PlayTimed,
    PlayGauge,
    List,
    RemoveSegment,
    SwapSegments,
    SetInfo,
    Append,
    ActionCount
};

constexpr char DemoName[] = "test.dem";
constexpr double FrameSeconds = 0.25;
constexpr int MaxFrames = 300;
constexpr int MaxMessagesPerFrame = 40;

void ResetPlayback() {
    std::free(demodir.p_rgEntries);
    demodir = demodirectory_t{};
    demoheader = demoheader_t{};
    pCurrentEntry = nullptr;
    nCurEntryIndex = 0;
    g_iSecond = 0;
    cl_gamegauge.value = 0.0f;
    bInFadeout = false;
    // The history of the last frames, which the view is made of.
    static demo_info_t empty;
    constexpr int HistoryFrames = 32;
    for (int index = 0; index < HistoryFrames; ++index) {
        CL_DemoFrameInfo(&empty, 0.0f);
    }
}

void CloseFiles() {
    if (cls.demofile) {
        FS_Close(cls.demofile);
        cls.demofile = nullptr;
    }
    if (cls.demoheader) {
        FS_Close(cls.demoheader);
        cls.demoheader = nullptr;
    }
}

// Every frame reads the messages that are due, and draws the view.
void PlayFrames() {
    try {
        for (int frame = 0; frame < MaxFrames && cls.demoplayback; ++frame) {
            realtime += FrameSeconds;
            ++host_framecount;
            for (int message = 0; message < MaxMessagesPerFrame && CL_ReadDemoMessage(); ++message) {
            }
            usercmd_t command{};
            movevars_t moveVars{};
            ref_params_t view{};
            view.cmd = &command;
            view.movevars = &moveVars;
            vec3_t weaponOrigin{};
            int weaponModel = 0;
            CL_GetDemoViewInfo(&view, weaponOrigin, &weaponModel);
        }
    } catch (const stand_in::EndOfDemo&) {
        // The end of the demo, or one that cannot go on.
    }
    CL_Disconnect();
}

void PlayDemo(Action action) {
    stand_in::Command({"playdemo", DemoName});
    if (action == PlayTimed) {
        CL_TimeDemo_f();
    } else if (action == PlayGauge) {
        cl_gamegauge.value = 1.0f;
        CL_GameGauge_f();
    } else {
        CL_PlayDemo_f();
    }
    PlayFrames();
}

// Records one of everything behind the demo in the file.
void AppendToDemo() {
    cls.state = ca_active;
    stand_in::Command({"appenddemo", DemoName, "3"});
    CL_AppendDemo_f();
    if (!cls.demorecording) {
        return;
    }
    byte bytes[] = {1, 2, 3, 4, 5, 6, 7, 8};
    sizebuf_t message{};
    message.data = bytes;
    message.maxsize = sizeof(bytes);
    message.cursize = sizeof(bytes);
    client_data_t clientData{};
    event_args_t eventArguments{};
    CL_WriteDemoMessage(1, &message);
    CL_WriteDLLUpdate(&clientData);
    CL_DemoAnim(1, 0);
    CL_DemoEvent(0, 1, 0.0f, &eventArguments);
    CL_DemoQueueSound(CHAN_STATIC, "items/tool.wav", 1.0f, 1.0f, 0, PITCH_NORM);
    realtime += FrameSeconds;
    ++host_framecount;
    CL_WriteDemoMessage(0, &message);
    stand_in::Command({"stop"});
    CL_Stop_f();
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    if (size == 0) {
        return 0;
    }
    stand_in::Reset();
    ResetPlayback();
    stand_in::files[DemoName].assign(data + 1, data + size);

    const auto action = static_cast<Action>(data[0] % ActionCount);
    switch (action) {
    case List:
        stand_in::Command({"listdemo", DemoName});
        CL_ListDemo_f();
        break;
    case RemoveSegment:
        stand_in::Command({"removedemo", DemoName, "2"});
        CL_RemoveDemo_f();
        break;
    case SwapSegments:
        stand_in::Command({"swapdemo", DemoName, "2", "3"});
        CL_SwapDemo_f();
        break;
    case SetInfo:
        stand_in::Command({"setdemoinfo", DemoName, "2", "title", "A title", "play", "4", "fade", "in", "fast", "fade",
            "out", "slow"});
        CL_SetDemoInfo_f();
        break;
    case Append:
        AppendToDemo();
        break;
    default:
        break;
    }
    // An edited demo is played too.
    PlayDemo(action);
    ResetPlayback();
    CloseFiles();
    return 0;
}
