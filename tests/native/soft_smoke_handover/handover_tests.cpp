// Follows smoke puffs from the game's own function through the particle library, the smoke class, the engine's service
// and the render thread to the renderer, which is a stand-in here.
#include "engine_side.h"
#include "soft_smoke_api.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <functional>
#include <map>
#include <new>
#include <random>
#include <stdexcept>
#include <thread>

namespace {

std::atomic<bool> countAllocations{false};
std::atomic<int> allocations{0};

} // namespace

void* operator new(std::size_t size) {
    if (countAllocations) {
        ++allocations;
    }
    void* memory = std::malloc(size > 0 ? size : 1);
    if (!memory) {
        throw std::bad_alloc();
    }
    return memory;
}

void operator delete(void* memory) noexcept {
    std::free(memory);
}

void operator delete(void* memory, std::size_t) noexcept {
    std::free(memory);
}

namespace {

using namespace handover;
using cse::softsmoke::DrawnPuff;
using cse::softsmoke::MakePuffConstants;
using cse::softsmoke::Puff;
using cse::softsmoke::PuffConstants;
using cse::softsmoke::SoftSmokeApi;
using cse::softsmoke::SoftSmokeFrame;
using cse::softsmoke::SpriteDensity;

using Events = std::vector<std::string>;

constexpr double kGameTime = 41.5;
constexpr float kClientTime = 41.5f;

// The game as it is when a puff appears: both sides run, the service allows soft smoke, a view was drawn.
void StartGame(Threading threading = Threading::Inline, Factory factory = engine::CreateInterface) {
    engine::Start(threading);
    client::Start();
    client::UseFactory(factory);
    engine::SetTime(kGameTime);
    client::SetTime(kClientTime);
    engine::SetCamera({});
    client::SetView({});
    // Without puffs. The particle library takes a second view at the same time for a pause, so puffs keep their values.
    engine::DrawView();
}

// Forgets what the view of StartGame did.
void ClearRecords() {
    client::TakeCalls();
    client::TakeColors();
    client::TakeOrder();
    engine::TakeEvents();
    engine::TakeDraws();
    engine::TakeConsoleText();
}

void StopGame() {
    client::Stop();
    engine::Stop();
    Require(engine::LiveRenderers() == 0, "the renderer ends with the game");
}

PuffValues PuffAt(const model_s* sprite, float distance, float left = 0.0f, float up = 0.0f) {
    PuffValues values;
    values.origin = {distance, left, up};
    values.sprite = sprite;
    return values;
}

void UseCamera(const Camera& camera) {
    engine::SetCamera(camera);
    client::SetView(camera);
}

SpriteDensity DensityOf(const SpritePixels& pixels) {
    std::vector<std::uint8_t> alpha;
    const int count = pixels.width * pixels.height;
    for (int frame = 0; frame < pixels.frames; ++frame) {
        for (int pixel = 0; pixel < count; ++pixel) {
            alpha.push_back(SpriteAlpha(pixels, frame, pixel));
        }
    }
    SpriteDensity density;
    density.Build(alpha.data(), static_cast<std::size_t>(count), static_cast<std::uint32_t>(pixels.frames));
    return density;
}

// The puff in the form of the renderer, with the bytes of color that the engine makes for the picture.
PuffConstants Expected(const PuffValues& values, const Camera& camera, const SpriteDensity& density) {
    constexpr float kByte = 255.0f;
    const Color color = engine::TriangleColor(values.shade / kByte, values.shade / kByte, values.shade / kByte,
        values.brightness / kByte);
    Puff puff{};
    std::copy(values.origin.begin(), values.origin.end(), puff.origin);
    puff.side = values.side;
    puff.rollDegrees = values.roll;
    puff.frame = static_cast<std::uint32_t>(values.frame);
    puff.alpha = color[3];
    puff.grey = color[0];
    const float eye[3] = {camera.eye[0], camera.eye[1], camera.eye[2]};
    PuffConstants constants{};
    Require(MakePuffConstants(puff, eye, density, constants), "the test uses a visible puff");
    return constants;
}

bool Same(const PuffConstants& first, const PuffConstants& second) {
    return std::memcmp(&first, &second, sizeof(first)) == 0;
}

void RequirePuffs(const SoftSmokeFrame& frame, const std::vector<PuffConstants>& expected, const std::string& what) {
    Require(frame.puffs.size() == expected.size(), what + ": number of puffs is " +
        std::to_string(frame.puffs.size()) + " instead of " + std::to_string(expected.size()));
    for (std::size_t index = 0; index < expected.size(); ++index) {
        Require(Same(frame.puffs[index], expected[index]), what + ": puff " + std::to_string(index));
    }
}

void RequireNoSoftSmoke(const std::string& what) {
    for (const std::string& event : engine::TakeEvents()) {
        Require(event != "flush" && event != "draw", what + ": the frame is not interrupted");
    }
    Require(engine::TakeDraws().empty(), what + ": the renderer gets nothing");
}

// Draws the view and requires exactly the calls that the particle library alone makes.
void RequirePictures(const std::string& what, ViewKind kind = ViewKind::Normal) {
    client::TakeCalls();
    engine::DrawView(kind);
    const CallBytes calls = client::TakeCalls();
    client::DrawPuffsAsPictures();
    Require(!calls.empty(), what + ": the puffs are drawn");
    Require(calls == client::TakeCalls(), what + ": the pictures are drawn as before");
    RequireNoSoftSmoke(what);
}

engine::Drawn DrawSoftSmoke(const std::string& what) {
    client::TakeCalls();
    engine::DrawView();
    Require(client::TakeCalls().empty(), what + ": the client draws no picture");
    std::vector<engine::Drawn> draws = engine::TakeDraws();
    Require(draws.size() == 1, what + ": the renderer draws once");
    return draws[0];
}

void AddMixedPuffs(const model_s* sprite) {
    for (int index = 0; index < 20; ++index) {
        PuffValues values = PuffAt(sprite, 300.0f + static_cast<float>((index * 7) % 20) * 40.0f,
            static_cast<float>(index % 5) * 30.0f - 60.0f, static_cast<float>(index % 3) * 25.0f);
        values.roll = static_cast<float>(index) * 17.3f;
        values.frame = index % 2;
        values.brightness = 60.0f + static_cast<float>(index) * 9.7f;
        values.shade = 155.0f + static_cast<float>(index) * 1.01f;
        values.side = 150.0f + static_cast<float>(index) * 5.0f;
        client::AddPuff(values);
    }
}

void TestLayout() {
    StartGame();
    client::CheckLayout();
    StopGame();
}

// Every color a puff can have, in small steps, and some it should never have.
void TestRounding() {
    constexpr int kPuffsPerView = 1500;
    constexpr int kViews = 8;
    constexpr float kLowest = -3.0f;
    constexpr float kHighest = 262.0f;
    constexpr float kStep = (kHighest - kLowest) / static_cast<float>(kPuffsPerView * kViews);
    constexpr float kByte = 255.0f;
    int compared = 0;
    for (int view = 0; view < kViews; ++view) {
        StartGame();
        const model_s* sprite = engine::LoadSprite(0, {});
        for (int index = 0; index < kPuffsPerView; ++index) {
            const float value = kLowest + static_cast<float>(index * kViews + view) * kStep;
            PuffValues values = PuffAt(sprite, 300.0f + static_cast<float>(index) * 2.0f);
            // One value rises, the other falls. An alpha below zero is no color, so it stays in range.
            values.shade = value;
            values.brightness = std::max(0.0f, kHighest - (value - kLowest));
            client::AddPuff(values);
        }
        ClearRecords();
        const engine::Drawn drawn = DrawSoftSmoke("rounding");
        client::TakeColors();
        client::DrawPuffsAsPictures();
        std::size_t next = 0;
        for (const std::array<float, 4>& color : client::TakeColors()) {
            const Color bytes = engine::TriangleColor(color[0], color[1], color[2], color[3]);
            if (bytes[3] == 0) {
                continue;
            }
            Require(next < drawn.frame.puffs.size(), "every visible puff is handed over");
            const PuffConstants& puff = drawn.frame.puffs[next];
            ++next;
            Require(puff.grey == static_cast<float>(bytes[0]), "grey " + std::to_string(puff.grey) + " is " +
                std::to_string(bytes[0]) + " in the picture");
            Require(std::lround(puff.alpha * kByte) == bytes[3], "alpha " + std::to_string(puff.alpha * kByte) +
                " is " + std::to_string(bytes[3]) + " in the picture");
            ++compared;
        }
        Require(next == drawn.frame.puffs.size(), "no invisible puff is handed over");
        StopGame();
    }
    Require(compared > kPuffsPerView * kViews * 9 / 10, "nearly all puffs were visible");
}

SoftSmokeApi testApi{};
int testSubmits = 0;
bool testTakes = true;
std::string askedName;

void* TestFactory(const char* name, int* result) {
    askedName = name;
    if (result) {
        *result = 0;
    }
    return testApi.size == 0 ? nullptr : &testApi;
}

bool CSE_ABI_CALL TestAvailable() {
    return true;
}

bool CSE_ABI_CALL TestSubmit(const DrawnPuff*) {
    ++testSubmits;
    return testTakes;
}

int testDraws = 0;

void CSE_ABI_CALL TestDraw() {
    ++testDraws;
}

// The pictures without any service, for every sort of puff and other particles between them.
void TestStock() {
    StartGame(Threading::Inline, nullptr);
    const model_s* sprite = engine::LoadSprite(0, {});
    AddMixedPuffs(sprite);
    RequirePictures("no factory");
    UseCamera({{40.0f, 10.0f, 5.0f}, {3.0f, 8.0f, 0.0f}});
    RequirePictures("another view");

    // Another particle does not change and stays between the puffs at its distance.
    PuffValues other = PuffAt(sprite, 420.0f);
    client::AddOtherParticle(other);
    engine::DrawView();
    const CallBytes withoutService = client::TakeCalls();
    testApi = {sizeof(SoftSmokeApi), cse::softsmoke::SoftSmokeVersion, TestAvailable, TestSubmit, TestDraw};
    testTakes = false;
    client::UseFactory(TestFactory);
    engine::DrawView();
    Require(client::TakeCalls() == withoutService, "a service that takes nothing changes no call");
    StopGame();
}

void TestMissingService() {
    const SoftSmokeApi good{sizeof(SoftSmokeApi), cse::softsmoke::SoftSmokeVersion, TestAvailable, TestSubmit,
        TestDraw};
    struct Service {
        const char* name;
        SoftSmokeApi api;
    };
    std::vector<Service> services{{"no interface", {}}, {"smaller interface", good}, {"other version", good},
        {"no Available", good}, {"no Submit", good}, {"no Draw", good}};
    // The interface as it was before it got Draw.
    services[1].api.size = offsetof(SoftSmokeApi, Draw);
    services[2].api.version = cse::softsmoke::SoftSmokeVersion + 1;
    services[3].api.Available = nullptr;
    services[4].api.Submit = nullptr;
    services[5].api.Draw = nullptr;
    testTakes = true;
    for (const Service& service : services) {
        testApi = service.api;
        testSubmits = 0;
        StartGame(Threading::Inline, TestFactory);
        Require(askedName == cse::softsmoke::SoftSmokeInterface, "the client asks for soft smoke");
        AddMixedPuffs(engine::LoadSprite(0, {}));
        ClearRecords();
        RequirePictures(service.name);
        Require(testSubmits == 0, std::string(service.name) + ": the client does not use it");
        StopGame();
    }

    // A later engine can add functions at the end.
    testApi = good;
    testApi.size = sizeof(SoftSmokeApi) + sizeof(void*);
    testSubmits = 0;
    StartGame(Threading::Inline, TestFactory);
    client::AddPuff(PuffAt(engine::LoadSprite(0, {}), 500.0f));
    ClearRecords();
    engine::DrawView();
    Require(testSubmits == 1 && client::TakeCalls().empty(), "the client uses a larger interface");

    // And the client forgets the service with the engine's factory.
    client::UseFactory(nullptr);
    RequirePictures("factory taken away");
    Require(testSubmits == 1, "the client forgets the service");
    StopGame();
}

SoftSmokeApi* Service() {
    int result = 0;
    auto* service = static_cast<SoftSmokeApi*>(engine::CreateInterface(cse::softsmoke::SoftSmokeInterface, &result));
    Require(service != nullptr, "the engine has the service");
    return service;
}

void TestUnavailable() {
    struct Reason {
        const char* name;
        std::function<void()> prepare;
        ViewKind kind;
        bool available;
    };
    Camera outside;
    outside.x = 1;
    Camera below;
    below.bottom = -1;
    const std::vector<Reason> reasons{
        {"not allowed", []() { engine::Allow(false); }, ViewKind::Normal, false},
        {"no renderer", []() { engine::StopSmokeService(); }, ViewKind::Normal, false},
        {"no depth", []() { engine::ProvideDepth(false); }, ViewKind::Normal, false},
        {"no pipeline", []() { engine::LetPrepareFail(true); }, ViewKind::Normal, false},
        {"no scene", []() { engine::ResizeScene(0, 0); }, ViewKind::Normal, false},
        {"overview", []() {}, ViewKind::ClientOverview, true},
        {"developer overview", []() {}, ViewKind::DeveloperOverview, true},
        {"environment map", []() {}, ViewKind::EnvironmentMap, true},
        {"wider than the scene", [outside]() { UseCamera(outside); }, ViewKind::Normal, true},
        {"below the scene", [below]() { UseCamera(below); }, ViewKind::Normal, true},
    };
    for (const Threading threading : {Threading::Inline, Threading::Threaded}) {
        for (const Reason& reason : reasons) {
            StartGame(threading);
            // The answer of the first view lasts, so start the renderer again.
            engine::StopSmokeService();
            engine::StartSmokeService();
            reason.prepare();
            AddMixedPuffs(engine::LoadSprite(0, {}));
            ClearRecords();
            RequirePictures(reason.name, reason.kind);
            Require(Service()->Available() == reason.available, std::string(reason.name) + ": availability");
            StopGame();
        }
    }

    // The renderer refuses these depths, and its refusal ends the game. The far plane comes from the server.
    Camera reversed;
    reversed.farPlane = 3.0;
    Camera flat;
    flat.depthNear = 0.5;
    flat.depthFar = 0.5;
    for (const Camera& camera : {reversed, flat}) {
        StartGame();
        UseCamera(camera);
        client::AddPuff(PuffAt(engine::LoadSprite(0, {}), 60.0f));
        ClearRecords();
        RequirePictures(camera.farPlane == reversed.farPlane ? "far plane before the near plane" : "no depth range");
        StopGame();
    }

    // A failure is told once and not tried again in each view.
    StartGame();
    engine::StopSmokeService();
    engine::StartSmokeService();
    engine::LetPrepareFail(true);
    AddMixedPuffs(engine::LoadSprite(0, {}));
    ClearRecords();
    engine::DrawView();
    engine::DrawView();
    engine::LetPrepareFail(false);
    engine::DrawView();
    Require(engine::TakeEvents() == Events{"prepare 640x480"}, "a failed preparation is tried once");
    Require(engine::TakeConsoleText() == "Soft smoke unavailable: test pipeline\n", "the reason is told once");

    // Without a scene nothing is decided yet.
    engine::StopSmokeService();
    engine::StartSmokeService();
    engine::ResizeScene(0, 0);
    engine::DrawView();
    engine::ResizeScene(kSceneWidth, kSceneHeight);
    ClearRecords();
    DrawSoftSmoke("the scene arrived later");

    // Outside a view nobody would draw the puff.
    DrawnPuff puff{};
    Require(!Service()->Submit(&puff) && !Service()->Submit(nullptr), "no puff is taken outside a view");
    ClearRecords();
    Service()->Draw();
    RequireNoSoftSmoke("outside a view");
    StopGame();
}

// What the server's policy learns. A required feature that cannot be drawn ends the connection, so the answer must
// neither come too early nor change.
void TestSupport() {
    Require(SoftSmoke_Support() == SoftSmokeSupport::No && !SoftSmoke_MayDraw(), "OpenGL cannot draw soft smoke");
    for (const Threading threading : {Threading::Inline, Threading::Threaded}) {
        const auto restart = [threading](std::uint32_t width, std::uint32_t height) {
            engine::Start(threading);
            engine::StopSmokeService();
            engine::ResizeScene(width, height);
            engine::StartSmokeService();
            engine::TakeEvents();
        };

        restart(kSceneWidth, kSceneHeight);
        Require(SoftSmoke_MayDraw() && engine::TakeEvents().empty(), "the first question creates nothing");
        Require(SoftSmoke_Support() == SoftSmokeSupport::Yes && SoftSmoke_MayDraw(), "a renderer that can");
        Require(engine::TakeEvents() == Events{"prepare 640x480"}, "everything exists before the player is in");
        // A minimized window.
        engine::ResizeScene(0, 0);
        engine::LetPrepareFail(true);
        Require(SoftSmoke_Support() == SoftSmokeSupport::Yes && Service()->Available(), "the answer stays");
        Require(engine::TakeEvents().empty(), "and nothing is created again");
        StopGame();

        restart(0, 0);
        Require(SoftSmoke_Support() == SoftSmokeSupport::Undecided && SoftSmoke_MayDraw(),
            "a window without a size is no reason to leave a server");
        Require(!Service()->Available() && engine::TakeEvents().empty(), "but nothing can be drawn yet");
        engine::ResizeScene(kSceneWidth, kSceneHeight);
        Require(SoftSmoke_Support() == SoftSmokeSupport::Yes && Service()->Available(), "the size has come");
        StopGame();

        restart(kSceneWidth, kSceneHeight);
        engine::LetPrepareFail(true);
        Require(SoftSmoke_Support() == SoftSmokeSupport::No, "a failure");
        engine::LetPrepareFail(false);
        engine::ResizeScene(1280, 960);
        Require(SoftSmoke_Support() == SoftSmokeSupport::No && !SoftSmoke_MayDraw() && !Service()->Available(),
            "a failure stays");
        Require(engine::TakeEvents() == Events{"prepare 640x480"}, "and is not tried again");
        engine::StopSmokeService();
        Require(SoftSmoke_Support() == SoftSmokeSupport::No, "no renderer");
        engine::StartSmokeService();
        Require(SoftSmoke_Support() == SoftSmokeSupport::Yes, "the next renderer is asked again");
        StopGame();
    }

    struct Depth {
        SDL_GPUSampleCount samples;
        bool singleSample;
        SoftSmokeSupport support;
    };
    constexpr Depth kDepths[] = {
        {SDL_GPU_SAMPLECOUNT_2, true, SoftSmokeSupport::OnlyWithoutAntialiasing},
        {SDL_GPU_SAMPLECOUNT_8, true, SoftSmokeSupport::OnlyWithoutAntialiasing},
        {SDL_GPU_SAMPLECOUNT_2, false, SoftSmokeSupport::No},
        {SDL_GPU_SAMPLECOUNT_1, false, SoftSmokeSupport::No},
    };
    for (const Depth& depth : kDepths) {
        // The scene can also get its size only after the start.
        for (const bool sizeAtStart : {true, false}) {
            engine::Start(Threading::Threaded);
            engine::StopSmokeService();
            engine::SetSamples(depth.samples);
            engine::ProvideDepth(false);
            engine::ProvideSingleSampleDepth(depth.singleSample);
            if (!sizeAtStart) {
                engine::ResizeScene(0, 0);
            }
            engine::StartSmokeService();
            Require(SoftSmoke_MayDraw() != sizeAtStart, "the options page knows as soon as there is a scene");
            engine::ResizeScene(kSceneWidth, kSceneHeight);
            engine::TakeEvents();
            Require(SoftSmoke_Support() == depth.support, "the reason why the depth cannot be read");
            Require(!SoftSmoke_MayDraw() && !Service()->Available(), "no soft smoke without the depth");
            Require(engine::TakeEvents().empty() && engine::TakeConsoleText().empty(),
                "nothing is created, and nobody who does not need soft smoke is told");
            StopGame();
        }
    }
}

// cl_effect_quality counts from the next view.
void TestQuality() {
    StartGame(Threading::Threaded);
    client::AddPuff(PuffAt(engine::LoadSprite(0, {}), 500.0f));
    ClearRecords();
    for (const bool high : {true, false, true}) {
        engine::ChooseHighQuality(high);
        Require(DrawSoftSmoke("quality").frame.quality ==
            (high ? cse::softsmoke::SmokeQualityHigh : cse::softsmoke::SmokeQualityLow), "the chosen quality");
    }
    StopGame();
}

void TestOrder() {
    for (const Threading threading : {Threading::Inline, Threading::Threaded}) {
        StartGame(threading);
        const SpritePixels pixels;
        const model_s* sprite = engine::LoadSprite(0, pixels);
        const SpriteDensity density = DensityOf(pixels);
        constexpr int kPuffs = 40;
        constexpr int kShuffle = 17;
        std::map<int, PuffValues> byRank;
        for (int index = 0; index < kPuffs; ++index) {
            const int rank = index * kShuffle % kPuffs;
            PuffValues values = PuffAt(sprite, 300.0f + static_cast<float>(rank) * 20.0f);
            values.roll = static_cast<float>(rank) * 31.7f - 400.0f;
            values.frame = rank % 4;
            values.brightness = 40.0f + static_cast<float>(rank) * 5.3f;
            values.shade = 155.0f + static_cast<float>(rank) * 0.49f;
            values.side = 100.0f + static_cast<float>(rank);
            client::AddPuff(values);
            byRank[rank] = values;
        }
        std::vector<PuffConstants> expected;
        for (auto entry = byRank.rbegin(); entry != byRank.rend(); ++entry) {
            expected.push_back(Expected(entry->second, {}, density));
        }
        ClearRecords();
        const engine::Drawn drawn = DrawSoftSmoke("order");
        RequirePuffs(drawn.frame, expected, "from far to near");
        Require(drawn.onOtherThread == (threading == Threading::Threaded), "the render thread draws");
        Require(engine::TakeEvents() == Events{"flush", "prepare 640x480", "draw"},
            "the scene so far is drawn before the smoke");
        StopGame();
    }
}

PuffValues WeatherAt(const model_s* sprite, int frame, float distance, float left = 0.0f, float up = 0.0f) {
    PuffValues values = PuffAt(sprite, distance, left, up);
    values.side = 2.0f;
    values.frame = frame;
    return values;
}

void RequireOrder(const std::vector<int>& expected, const std::string& what) {
    const std::vector<int> order = client::TakeOrder();
    std::string text;
    for (const int entry : order) {
        text += entry == kSoftSmoke ? " smoke" : " " + std::to_string(entry);
    }
    Require(order == expected, what + ": the order is" + text);
}

// Weather behind the smoke is drawn before it and weather in front of it after it, and the smoke does not change.
void TestWeather() {
    constexpr int kBehind = 10;
    constexpr int kBetween = 11;
    constexpr int kInFront = 12;
    const Weather kinds[] = {Weather::Rain, Weather::Snow, Weather::Grass, Weather::Wind, Weather::Ripple,
        Weather::Splash};
    for (const Threading threading : {Threading::Inline, Threading::Threaded}) {
        for (const Weather kind : kinds) {
            const std::string name = "weather " + std::to_string(static_cast<int>(kind));
            StartGame(threading);
            const SpritePixels pixels;
            const model_s* sprite = engine::LoadSprite(0, pixels);
            client::AddWeather(kind, WeatherAt(sprite, kInFront, 300.0f));
            client::AddWeather(kind, WeatherAt(sprite, kBehind, 900.0f));
            ClearRecords();
            engine::DrawView();
            const CallBytes alone = client::TakeCalls();
            RequireOrder({kBehind, kInFront}, name + " without smoke");
            RequireNoSoftSmoke(name + " without smoke");

            const PuffValues far = PuffAt(sprite, 700.0f);
            const PuffValues near = PuffAt(sprite, 500.0f);
            client::AddPuff(near);
            client::AddPuff(far);
            const std::vector<PuffConstants> smoke{Expected(far, {}, DensityOf(pixels)),
                Expected(near, {}, DensityOf(pixels))};
            for (int view = 0; view < 2; ++view) {
                ClearRecords();
                engine::DrawView();
                Require(client::TakeCalls() == alone, name + ": every call and value is as without smoke");
                RequireOrder({kBehind, kSoftSmoke, kInFront}, name);
                const std::vector<engine::Drawn> draws = engine::TakeDraws();
                Require(draws.size() == 1, name + ": the smoke is drawn once");
                RequirePuffs(draws[0].frame, smoke, name);
            }

            client::AddWeather(kind, WeatherAt(sprite, kBetween, 600.0f));
            ClearRecords();
            engine::DrawView();
            RequireOrder({kBehind, kBetween, kSoftSmoke, kInFront}, name + " in the cloud");
            RequirePuffs(engine::TakeDraws().at(0).frame, smoke, name + " in the cloud");
            StopGame();
        }
    }

    // Without weather in front the engine draws the smoke at the end, as ever.
    StartGame();
    const model_s* sprite = engine::LoadSprite(0, {});
    client::AddPuff(PuffAt(sprite, 700.0f));
    client::AddWeather(Weather::Rain, WeatherAt(sprite, kBehind, 900.0f));
    ClearRecords();
    engine::DrawView();
    RequireOrder({kBehind, kSoftSmoke}, "only weather behind");
    // Particles of other kinds do not wait.
    PuffValues other = PuffAt(sprite, 300.0f);
    other.frame = kInFront;
    client::AddOtherParticle(other);
    engine::DrawView();
    RequireOrder({kBehind, kInFront, kSoftSmoke}, "another particle");
    StopGame();
}

// Weather can be in front of one cloud and beside or behind a nearer one.
void TestWeatherClouds() {
    constexpr int kFarBehind = 10;
    constexpr int kBeforeLeft = 11;
    constexpr int kBehindRight = 12;
    constexpr int kNear = 13;
    constexpr int kStreak = 14;
    StartGame();
    const model_s* sprite = engine::LoadSprite(0, {});
    client::AddPuff(PuffAt(sprite, 900.0f, 500.0f));
    client::AddPuff(PuffAt(sprite, 400.0f, -300.0f));
    client::AddWeather(Weather::Snow, WeatherAt(sprite, kFarBehind, 1100.0f, 610.0f));
    client::AddWeather(Weather::Snow, WeatherAt(sprite, kBeforeLeft, 524.0f, 291.0f));
    client::AddWeather(Weather::Snow, WeatherAt(sprite, kBehindRight, 560.0f, -420.0f));
    client::AddWeather(Weather::Snow, WeatherAt(sprite, kNear, 200.0f, -150.0f));
    ClearRecords();
    engine::DrawView();
    RequireOrder({kFarBehind, kBehindRight, kSoftSmoke, kBeforeLeft, kNear}, "two clouds");
    Require(engine::TakeDraws().at(0).frame.puffs.size() == 2, "both clouds are drawn at once");

    // Only the upper end of the streak is behind the right cloud.
    client::AddWeather(Weather::Rain, WeatherAt(sprite, kStreak, 560.0f, -420.0f, -290.0f));
    engine::DrawView();
    RequireOrder({kFarBehind, kStreak, kBehindRight, kSoftSmoke, kBeforeLeft, kNear}, "a long raindrop");

    // The eye counts, not the player, whom a chasing camera looks at. From here the right cloud hides the weather that
    // was in front of the left one.
    Camera chase;
    chase.eye = {338.0f, -594.0f, 0.0f};
    chase.angles = {0.0f, 78.0f, 0.0f};
    engine::SetCamera(chase);
    engine::DrawView();
    const std::vector<int> order = client::TakeOrder();
    const auto smoke = std::find(order.begin(), order.end(), kSoftSmoke);
    Require(smoke != order.end() && std::find(order.begin(), smoke, kBeforeLeft) != smoke,
        "a camera beside the player");
    StopGame();
}

// Whether the ray from the eye goes through the picture of the puff, which soft smoke turns towards the eye.
bool Hits(const PuffConstants& puff, std::array<float, 3> ray) {
    const float length = std::sqrt(ray[0] * ray[0] + ray[1] * ray[1] + ray[2] * ray[2]);
    float distance = 0.0f;
    float u = 0.0f;
    float v = 0.0f;
    for (std::size_t axis = 0; axis < ray.size(); ++axis) {
        ray[axis] /= length;
        distance += ray[axis] * puff.centre[axis];
        u += ray[axis] * puff.uAxis[axis];
        v += ray[axis] * puff.vAxis[axis];
    }
    return distance > 0.0f && std::fabs(u) < 0.5f && std::fabs(v) < 0.5f;
}

// Random clouds and weather: nothing behind a puff appears in front of the smoke, and nothing clearly beside all nearer
// puffs is lost.
void TestWeatherRandom() {
    constexpr int kScenes = 300;
    constexpr int kPuffs = 8;
    constexpr int kDrops = 60;
    constexpr int kFirstFrame = 100;
    const SpritePixels pixels;
    const SpriteDensity density = DensityOf(pixels);
    std::mt19937 random(7);
    const auto between = [&random](float low, float high) {
        return low + (high - low) * static_cast<float>(random() % 100000) / 100000.0f;
    };
    const auto square = [](const PuffValues& values) {
        return values.origin[0] * values.origin[0] + values.origin[1] * values.origin[1] +
            values.origin[2] * values.origin[2];
    };
    int inFront = 0;
    int hidden = 0;
    for (int scene = 0; scene < kScenes; ++scene) {
        StartGame();
        const model_s* sprite = engine::LoadSprite(0, pixels);
        std::vector<PuffValues> puffs;
        std::vector<PuffValues> drops;
        for (int index = 0; index < kPuffs; ++index) {
            const float distance = between(250.0f, 1200.0f);
            PuffValues puff = PuffAt(sprite, distance, distance * between(-0.8f, 0.8f),
                distance * between(-0.5f, 0.5f));
            puff.roll = between(0.0f, 360.0f);
            puffs.push_back(puff);
            client::AddPuff(puff);
        }
        for (int index = 0; index < kDrops; ++index) {
            const float distance = between(100.0f, 1300.0f);
            drops.push_back(WeatherAt(sprite, kFirstFrame + index, distance, distance * between(-0.8f, 0.8f),
                distance * between(-0.5f, 0.5f)));
            client::AddWeather(Weather::Snow, drops.back());
        }
        ClearRecords();
        engine::DrawView();
        const std::vector<int> order = client::TakeOrder();
        Require(order.size() == kDrops + 1, "all the weather and the smoke are drawn");
        const auto smoke = std::find(order.begin(), order.end(), kSoftSmoke);
        for (const PuffValues& drop : drops) {
            const bool after = std::find(smoke, order.end(), drop.frame) != order.end();
            bool behindPuff = false;
            bool closeToNearer = false;
            bool beforePuff = false;
            for (const PuffValues& puff : puffs) {
                const PuffConstants constants = Expected(puff, {}, density);
                const bool hits = Hits(constants, drop.origin);
                const bool nearer = square(puff) < square(drop);
                beforePuff = beforePuff || (hits && !nearer);
                behindPuff = behindPuff || (hits && nearer);
                // From the puff's middle to the ray, against the corner of its picture and some room.
                constexpr float kRoom = 5.0f;
                float along = 0.0f;
                for (std::size_t axis = 0; axis < drop.origin.size(); ++axis) {
                    along += puff.origin[axis] * drop.origin[axis];
                }
                const float gap = std::sqrt(std::max(0.0f, square(puff) - along * along / square(drop)));
                closeToNearer = closeToNearer || (nearer && gap < puff.side * 0.7072f + kRoom);
            }
            Require(!after || !behindPuff, "weather behind a puff stays covered");
            Require(after || closeToNearer || !beforePuff, "weather in front of the smoke stays visible");
            inFront += after && beforePuff ? 1 : 0;
            hidden += behindPuff ? 1 : 0;
        }
        StopGame();
    }
    std::printf("Weather: %d particles in front of smoke, %d behind it\n", inFront, hidden);
    Require(inFront > kScenes && hidden > kScenes, "the scenes cover both cases");
}

SoftSmokeApi* realService = nullptr;

bool CSE_ABI_CALL DrawAfterFirst(const DrawnPuff* puff) {
    const bool taken = realService->Submit(puff);
    realService->Draw();
    return taken;
}

bool CSE_ABI_CALL FailAtSecond(const DrawnPuff*) {
    ++testSubmits;
    if (testSubmits == 2) {
        throw std::runtime_error("the view ends here");
    }
    return true;
}

void TestWeatherViews() {
    constexpr int kBehind = 10;
    constexpr int kInFront = 11;
    // Where soft smoke is not taken, everything keeps its place.
    StartGame();
    const model_s* sprite = engine::LoadSprite(0, {});
    client::AddPuff(PuffAt(sprite, 700.0f));
    client::AddPuff(PuffAt(sprite, 600.0f));
    client::AddWeather(Weather::Rain, WeatherAt(sprite, kInFront, 300.0f));
    client::AddWeather(Weather::Rain, WeatherAt(sprite, kBehind, 900.0f));
    ClearRecords();
    const std::vector<int> pictures{kBehind, 0, 0, kInFront};
    const std::vector<int> soft{kBehind, kSoftSmoke, kInFront};
    engine::DrawView();
    RequireOrder(soft, "normal view");
    for (const ViewKind kind : {ViewKind::ClientOverview, ViewKind::DeveloperOverview, ViewKind::EnvironmentMap}) {
        engine::DrawView(kind);
        RequireOrder(pictures, "view without soft smoke");
        engine::DrawView();
        RequireOrder(soft, "normal view after it");
    }
    engine::Allow(false);
    engine::DrawView();
    RequireOrder(pictures, "not allowed");
    engine::Allow(true);

    // The other direction has weather and no smoke.
    Camera back;
    back.angles = {0.0f, 180.0f, 0.0f};
    UseCamera(back);
    ClearRecords();
    engine::DrawView();
    RequireOrder({kBehind, kInFront}, "a view without smoke");
    RequireNoSoftSmoke("a view without smoke");
    UseCamera({});
    engine::DrawView();
    RequireOrder(soft, "the first direction again");
    StopGame();

    // The client draws a puff with another sprite itself, and the weather behind that comes first.
    StartGame();
    sprite = engine::LoadSprite(0, {});
    client::AddPuff(PuffAt(sprite, 900.0f));
    PuffValues other = PuffAt(engine::LoadSprite(1, {}), 500.0f);
    other.frame = 1;
    client::AddPuff(other);
    client::AddWeather(Weather::Rain, WeatherAt(sprite, kBehind, 700.0f));
    client::AddWeather(Weather::Rain, WeatherAt(sprite, kInFront, 300.0f));
    ClearRecords();
    engine::DrawView();
    RequireOrder({kBehind, 1, kSoftSmoke, kInFront}, "a puff that stays a picture");
    StopGame();

    // After Draw the client keeps the rest of the puffs, so none is lost.
    StartGame();
    realService = Service();
    testApi = {sizeof(SoftSmokeApi), cse::softsmoke::SoftSmokeVersion, TestAvailable, DrawAfterFirst, TestDraw};
    client::UseFactory(TestFactory);
    sprite = engine::LoadSprite(0, {});
    client::AddPuff(PuffAt(sprite, 900.0f));
    client::AddPuff(PuffAt(sprite, 500.0f));
    ClearRecords();
    engine::DrawView();
    RequireOrder({kSoftSmoke, 0}, "a puff after Draw");
    Require(engine::TakeDraws().size() == 1, "the engine draws the smoke only once");
    StopGame();

    // An error leaves the view while weather waits. The particles can be gone in the next one.
    testApi.Submit = FailAtSecond;
    testSubmits = 0;
    testDraws = 0;
    StartGame(Threading::Inline, TestFactory);
    sprite = engine::LoadSprite(0, {});
    client::AddPuff(PuffAt(sprite, 900.0f));
    client::AddPuff(PuffAt(sprite, 500.0f));
    client::AddWeather(Weather::Rain, WeatherAt(sprite, kBehind, 700.0f));
    ClearRecords();
    bool failed = false;
    try {
        engine::DrawView();
    } catch (const std::runtime_error&) {
        failed = true;
    }
    Require(failed && client::TakeOrder().empty(), "the view ends while the weather waits");
    client::RemoveParticles();
    client::AddWeather(Weather::Rain, WeatherAt(sprite, kInFront, 700.0f));
    engine::DrawView();
    RequireOrder({kInFront}, "the view after an error");
    Require(testDraws == 0, "the view after an error has no smoke");
    StopGame();
}

void TestFull() {
    constexpr int kPuffs = 1875;
    constexpr std::size_t kWords = (kPuffs + 31) / 32;
    StartGame(Threading::Threaded);
    const SpritePixels pixels;
    const model_s* sprite = engine::LoadSprite(0, pixels);
    const SpriteDensity density = DensityOf(pixels);
    std::vector<PuffConstants> expected(kPuffs);
    for (int index = 0; index < kPuffs; ++index) {
        PuffValues values = PuffAt(sprite, 300.0f + static_cast<float>(index) * 1.5f);
        values.roll = static_cast<float>(index);
        client::AddPuff(values);
        expected[static_cast<std::size_t>(kPuffs - 1 - index)] = Expected(values, {}, density);
    }
    ClearRecords();
    const engine::Drawn drawn = DrawSoftSmoke("full");
    Require(client::PuffsAlive() == kPuffs, "all puffs of the particle library live");
    RequirePuffs(drawn.frame, expected, "full");
    const cse::softsmoke::SmokeTiles& tiles = drawn.frame.tiles;
    Require(tiles.wordsPerTile == kWords, "the tiles have a bit for each puff");
    Require(tiles.words.size() == kWords * static_cast<std::size_t>(tiles.columns * tiles.rows),
        "all tiles are handed over");
    // The tile in the middle of the screen sees them all.
    const std::size_t middle = static_cast<std::size_t>(tiles.rows / 2 * tiles.columns + tiles.columns / 2) * kWords;
    for (int index = 0; index < kPuffs; ++index) {
        const std::uint32_t word = tiles.words[middle + static_cast<std::size_t>(index / 32)];
        Require((word >> (index % 32) & 1u) != 0, "the middle of the screen has puff " + std::to_string(index));
    }
    StopGame();
}

void TestDead() {
    StartGame();
    const SpritePixels pixels;
    const model_s* sprite = engine::LoadSprite(0, pixels);
    const PuffValues living = PuffAt(sprite, 600.0f);
    client::AddPuff(living);
    client::AddDyingPuff(PuffAt(sprite, 400.0f));
    client::AddDyingPuff(PuffAt(sprite, 800.0f));
    ClearRecords();
    const engine::Drawn drawn = DrawSoftSmoke("dead");
    RequirePuffs(drawn.frame, {Expected(living, {}, DensityOf(pixels))}, "only the living puff");
    engine::DrawView();
    Require(client::PuffsAlive() == 1, "dead puffs leave the particle library");

    // The normal drawing leaves out a puff that ends right now. So must this one, with a service that takes all.
    testApi = {sizeof(SoftSmokeApi), cse::softsmoke::SoftSmokeVersion, TestAvailable, TestSubmit, TestDraw};
    testTakes = true;
    testSubmits = 0;
    client::UseFactory(TestFactory);
    client::AddDyingPuff(PuffAt(sprite, 400.0f));
    client::TakeCalls();
    client::DrawNewestPuff();
    Require(testSubmits == 0 && client::TakeCalls().empty(), "a puff that ends now is not drawn");
    StopGame();
}

void TestPause() {
    StartGame();
    const model_s* sprite = engine::LoadSprite(0, {});
    AddMixedPuffs(sprite);
    // The farthest puff grows, so it differs as soon as the time goes on.
    PuffValues growing = PuffAt(sprite, 1500.0f);
    growing.growth = 1.0f;
    client::AddPuff(growing);
    ClearRecords();
    const engine::Drawn first = DrawSoftSmoke("before the pause");
    const engine::Drawn second = DrawSoftSmoke("in the pause");
    RequirePuffs(second.frame, first.frame.puffs, "in the pause");
    Require(first.frame.time == second.frame.time && first.frame.sprite == second.frame.sprite &&
        first.frame.tiles.words == second.frame.tiles.words, "in the pause nothing moves");

    constexpr float kStep = 0.25f;
    engine::SetTime(kGameTime + kStep);
    client::SetTime(kClientTime + kStep);
    const engine::Drawn later = DrawSoftSmoke("after the pause");
    Require(later.frame.time == static_cast<float>(kGameTime + kStep), "the time goes on");
    Require(later.frame.puffs.size() == first.frame.puffs.size() &&
        later.frame.puffs[0].halfSide > first.frame.puffs[0].halfSide, "the puffs go on");
    StopGame();
}

void TestViews() {
    for (const Threading threading : {Threading::Inline, Threading::Threaded}) {
        StartGame(threading);
        const SpritePixels pixels;
        const model_s* sprite = engine::LoadSprite(0, pixels);
        const SpriteDensity density = DensityOf(pixels);
        const PuffValues ahead = PuffAt(sprite, 700.0f);
        const PuffValues behind = PuffAt(sprite, -900.0f);
        client::AddPuff(ahead);
        client::AddPuff(behind);
        ClearRecords();

        Camera front;
        front.eye = {10.0f, 20.0f, 30.0f};
        Camera mirror;
        mirror.eye = {-50.0f, 0.0f, 8.0f};
        mirror.angles = {0.0f, 180.0f, 0.0f};
        mirror.x = 400;
        mirror.bottom = 300;
        mirror.width = 200;
        mirror.height = 150;
        if (threading == Threading::Threaded) {
            engine::Hold();
        }
        UseCamera(front);
        engine::DrawView();
        UseCamera(mirror);
        engine::DrawView();
        // An overview between the views does not disturb them.
        engine::DrawView(ViewKind::ClientOverview);
        engine::Release();
        const std::vector<engine::Drawn> draws = engine::TakeDraws();
        Require(draws.size() == 2, "each view is drawn");
        RequirePuffs(draws[0].frame, {Expected(ahead, front, density)}, "first view");
        RequirePuffs(draws[1].frame, {Expected(behind, mirror, density)}, "second view");
        Require(draws[0].frame.viewport.width == kSceneWidth && draws[1].frame.viewport.width == mirror.width,
            "each view has its own viewport");
        StopGame();
    }
}

void TestCamera() {
    StartGame();
    client::AddPuff(PuffAt(engine::LoadSprite(0, {}), 500.0f));
    Camera camera;
    camera.eye = {12.5f, -3.0f, 41.0f};
    camera.angles = {4.0f, -7.0f, 11.0f};
    camera.x = 100;
    camera.bottom = 50;
    camera.width = 320;
    camera.height = 200;
    camera.tanHalfWidth = 0.8f;
    camera.tanHalfHeight = 0.5f;
    camera.depthNear = 0.5;
    camera.depthFar = 0.25;
    UseCamera(camera);
    ClearRecords();
    const SoftSmokeFrame frame = DrawSoftSmoke("camera").frame;
    float forward[3];
    float right[3];
    float up[3];
    AngleVectors(camera.angles.data(), forward, right, up);
    for (int axis = 0; axis < 3; ++axis) {
        Require(frame.eye[axis] == camera.eye[static_cast<std::size_t>(axis)] && frame.forward[axis] == forward[axis] &&
            frame.right[axis] == right[axis] && frame.up[axis] == up[axis], "the place and the axes of the view");
    }
    constexpr float kTolerance = 1e-5f;
    Require(std::fabs(frame.tanHalfWidth - camera.tanHalfWidth) < kTolerance &&
        std::fabs(frame.tanHalfHeight - camera.tanHalfHeight) < kTolerance, "the angles of the view");
    // 480 rows, of which 50 are below the viewport and 230 above it.
    Require(frame.viewport.x == 100 && frame.viewport.y == 230 && frame.viewport.width == 320 &&
        frame.viewport.height == 200, "the viewport counts from the top");
    Require(frame.nearPlane == cse::softsmoke::NearPlane && frame.farPlane == kFarPlane, "near and far plane");
    Require(frame.depthRange[0] == 0.5f && frame.depthRange[1] == 0.25f, "the depth range in its order");
    Require(frame.time == static_cast<float>(kGameTime), "the time of the game");
    Require(frame.quality == cse::softsmoke::SmokeQualityHigh, "the quality");
    const cse::softsmoke::PixelRect& bounds = frame.tiles.bounds;
    Require(bounds.right > bounds.left && bounds.bottom > bounds.top && bounds.right <= camera.width &&
        bounds.bottom <= camera.height, "the tiles belong to the viewport");
    StopGame();
}

void RequireSprite(const SoftSmokeFrame& frame, const SpritePixels& pixels, const std::string& what) {
    Require(frame.sprite != nullptr, what + ": the frame has a sprite");
    const cse::softsmoke::SmokeSprite& sprite = *frame.sprite;
    const int count = pixels.width * pixels.height;
    Require(sprite.width == static_cast<std::uint32_t>(pixels.width) &&
        sprite.height == static_cast<std::uint32_t>(pixels.height) &&
        sprite.frames == static_cast<std::uint32_t>(pixels.frames) &&
        sprite.pixels.size() == static_cast<std::size_t>(count * pixels.frames), what + ": the size of the sprite");
    for (int frameIndex = 0; frameIndex < pixels.frames; ++frameIndex) {
        for (int pixel = 0; pixel < count; ++pixel) {
            Require(sprite.pixels[static_cast<std::size_t>(frameIndex * count + pixel)] ==
                SpriteAlpha(pixels, frameIndex, pixel), what + ": the pixels of the sprite");
        }
    }
}

void TestSprites() {
    StartGame();
    SpritePixels small;
    SpritePixels large;
    large.width = 16;
    large.height = 4;
    large.frames = 3;
    large.seed = 90;
    const model_s* first = engine::LoadSprite(0, small);
    const model_s* second = engine::LoadSprite(1, large);
    const PuffValues far = PuffAt(first, 900.0f);
    const PuffValues middle = PuffAt(second, 700.0f);
    const PuffValues near = PuffAt(first, 500.0f);
    client::AddPuff(far);
    client::AddPuff(middle);
    client::AddPuff(near);
    ClearRecords();
    engine::DrawView();
    const CallBytes calls = client::TakeCalls();
    std::vector<engine::Drawn> draws = engine::TakeDraws();
    Require(draws.size() == 1, "the view is drawn once");
    RequirePuffs(draws[0].frame, {Expected(far, {}, DensityOf(small)), Expected(near, {}, DensityOf(small))},
        "the sprite of the first puff");
    RequireSprite(draws[0].frame, small, "first sprite");
    // The puff with the other sprite is drawn as a picture, so it does not vanish.
    client::DrawPuffsAsPictures();
    const CallBytes all = client::TakeCalls();
    Require(!calls.empty() && calls.size() * 3 == all.size() &&
        std::equal(calls.begin(), calls.end(), all.begin() + static_cast<std::ptrdiff_t>(calls.size())),
        "the client draws the puff with another sprite itself");
    StopGame();

    // The next view can have another sprite.
    StartGame();
    first = engine::LoadSprite(0, small);
    second = engine::LoadSprite(1, large);
    client::AddPuff(PuffAt(first, 700.0f));
    client::AddPuff(PuffAt(second, -700.0f));
    ClearRecords();
    RequireSprite(DrawSoftSmoke("first direction").frame, small, "first direction");
    Camera back;
    back.angles = {0.0f, 180.0f, 0.0f};
    UseCamera(back);
    const SoftSmokeFrame behind = DrawSoftSmoke("second direction").frame;
    RequireSprite(behind, large, "second direction");
    RequirePuffs(behind, {Expected(PuffAt(second, -700.0f), back, DensityOf(large))}, "second direction");
    StopGame();

    // Frames of different sizes do not fit into one picture.
    StartGame();
    small.uneven = true;
    AddMixedPuffs(engine::LoadSprite(0, small));
    ClearRecords();
    RequirePictures("uneven frames");
    StopGame();

    // Every graphics card takes 256 pictures in one texture, but not every one takes more.
    constexpr int kMostFrames = 256;
    for (const int frames : {kMostFrames, kMostFrames + 1}) {
        SpritePixels many;
        many.frames = frames;
        StartGame();
        AddMixedPuffs(engine::LoadSprite(0, many));
        ClearRecords();
        if (frames <= kMostFrames) {
            RequireSprite(DrawSoftSmoke("many frames").frame, many, "many frames");
        } else {
            RequirePictures("too many frames");
        }
        StopGame();
    }
}

// The smoke's grey takes the place of the picture's color, so only a white picture can become soft smoke.
void TestColoredSprites() {
    SpritePixels colored;
    colored.color = {120, 220, 120};
    SpritePixels nearlyWhite;
    nearlyWhite.color = {255, 255, 254};
    SpritePixels opaque;
    opaque.color = {90, 90, 90};
    opaque.opaque = true;
    for (const SpritePixels& pixels : {colored, nearlyWhite, opaque}) {
        StartGame();
        AddMixedPuffs(engine::LoadSprite(0, pixels));
        ClearRecords();
        RequirePictures("a colored sprite");
        // Each view finds the same textures, so it does not look at all their pixels again.
        engine::WhitenUnnoticed(0);
        RequirePictures("the same sprite in the next view");
        // A map change brings other textures.
        AddMixedPuffs(engine::LoadSprite(0, {}));
        RequireSprite(DrawSoftSmoke("a white sprite in its place").frame, {}, "a white sprite in its place");
        engine::LoadSprite(0, pixels);
        ClearRecords();
        RequirePictures("the colored sprite again");
        StopGame();
    }

    StartGame();
    SpritePixels hidden;
    hidden.color = {0, 0, 0};
    hidden.hiddenColor = true;
    // The last pixel of the last frame is invisible.
    hidden.seed = 38;
    Require(SpriteAlpha(hidden, hidden.frames - 1, hidden.width * hidden.height - 1) == 0, "an invisible pixel");
    AddMixedPuffs(engine::LoadSprite(0, hidden));
    ClearRecords();
    RequireSprite(DrawSoftSmoke("color that nobody sees").frame, hidden, "color that nobody sees");
    StopGame();
}

void TestMapChange() {
    StartGame(Threading::Threaded);
    SpritePixels pixels;
    const model_s* before = engine::LoadSprite(0, pixels);
    client::AddPuff(PuffAt(before, 500.0f));
    ClearRecords();
    const SoftSmokeFrame first = DrawSoftSmoke("first map").frame;
    const SoftSmokeFrame second = DrawSoftSmoke("first map again").frame;
    Require(first.sprite == second.sprite, "the same sprite stays one object");

    // The same address, other pictures.
    pixels.seed = 200;
    const model_s* after = engine::LoadSprite(0, pixels);
    Require(before == after, "the engine uses the place of the model again");
    const SoftSmokeFrame third = DrawSoftSmoke("second map").frame;
    Require(third.sprite != first.sprite, "the renderer sees that the sprite changed");
    RequireSprite(third, pixels, "second map");
    RequirePuffs(third, {Expected(PuffAt(after, 500.0f), {}, DensityOf(pixels))}, "second map");
    StopGame();
}

// The game goes on, and even changes the map, before the render thread gets to the smoke.
void TestOwnership() {
    const auto run = [](Threading threading) {
        StartGame(threading);
        const SpritePixels pixels;
        AddMixedPuffs(engine::LoadSprite(0, pixels));
        ClearRecords();
        if (threading == Threading::Threaded) {
            engine::Hold();
        }
        engine::DrawView();
        engine::SetTime(kGameTime * 2);
        Camera other;
        other.eye = {1000.0f, 1000.0f, 1000.0f};
        other.angles = {80.0f, 80.0f, 80.0f};
        other.width = 10;
        UseCamera(other);
        engine::RemoveSprite(0);
        engine::Release();
        std::vector<engine::Drawn> draws = engine::TakeDraws();
        Require(draws.size() == 1, "the smoke is drawn");
        RequireSprite(draws[0].frame, pixels, "late drawing");
        StopGame();
        return draws[0].frame;
    };
    const SoftSmokeFrame early = run(Threading::Inline);
    const SoftSmokeFrame late = run(Threading::Threaded);
    RequirePuffs(late, early.puffs, "late drawing");
    Require(late.tiles.words == early.tiles.words && late.time == early.time &&
        late.viewport.width == early.viewport.width && late.tanHalfWidth == early.tanHalfWidth,
        "late drawing uses the values of its view");
    for (int axis = 0; axis < 3; ++axis) {
        Require(late.eye[axis] == early.eye[axis] && late.forward[axis] == early.forward[axis] &&
            late.right[axis] == early.right[axis] && late.up[axis] == early.up[axis],
            "late drawing uses the camera of its view");
    }
}

void RequireNothing(const std::string& what) {
    engine::DrawView();
    client::TakeCalls();
    ClearRecords();
    const std::uint64_t before = engine::PostWork();
    engine::DrawView();
    Require(engine::PostWork() == before + 1, what + ": the render thread gets no work");
    RequireNoSoftSmoke(what);
    Require(client::TakeCalls().empty(), what + ": the client draws nothing");
}

void TestNothingToDraw() {
    StartGame(Threading::Threaded);
    RequireNothing("no puffs");
    countAllocations = true;
    engine::DrawView();
    countAllocations = false;
    Require(allocations == 0, "a view without puffs allocates nothing");

    const model_s* sprite = engine::LoadSprite(0, {});
    client::AddPuff(PuffAt(sprite, -700.0f));
    RequireNothing("a puff behind the camera");

    PuffValues invisible = PuffAt(sprite, 700.0f);
    invisible.brightness = 0.0f;
    client::AddPuff(invisible);
    RequireNothing("an invisible puff");
    StopGame();
}

// A view that takes puffs but has nothing to draw leaves nothing for the next one.
void TestLeftovers() {
    Camera back;
    back.angles = {0.0f, 180.0f, 0.0f};
    SpritePixels other;
    other.seed = 120;

    StartGame();
    PuffValues invisible = PuffAt(engine::LoadSprite(0, {}), 700.0f);
    invisible.brightness = 0.0f;
    client::AddPuff(invisible);
    const PuffValues behind = PuffAt(engine::LoadSprite(1, other), -700.0f);
    client::AddPuff(behind);
    ClearRecords();
    engine::DrawView();
    RequireNoSoftSmoke("only an invisible puff");
    UseCamera(back);
    const SoftSmokeFrame frame = DrawSoftSmoke("after an invisible puff").frame;
    RequireSprite(frame, other, "after an invisible puff");
    StopGame();

    // The particle library looks at each side of the view alone. It keeps a puff that reaches over two of them outside
    // the corner of the screen, although no ray gets there.
    StartGame();
    const model_s* sprite = engine::LoadSprite(0, other);
    client::AddPuff(PuffAt(sprite, 60.0f, 255.0f, 205.0f));
    ClearRecords();
    engine::DrawView();
    Require(client::CheckVisibility().game, "the particle library keeps the puff outside the corner");
    RequireNoSoftSmoke("a puff outside the corner");
    client::AddPuff(PuffAt(sprite, -700.0f));
    UseCamera(back);
    RequirePuffs(DrawSoftSmoke("after a puff outside the corner").frame,
        {Expected(PuffAt(sprite, -700.0f), back, DensityOf(other))}, "after a puff outside the corner");
    StopGame();
}

// Whether a ray through the screen hits the sprite, which soft smoke turns towards the eye.
bool Shows(const PuffConstants& puff) {
    constexpr int kRays = 160;
    const Camera camera;
    for (int row = 0; row <= kRays; ++row) {
        for (int column = 0; column <= kRays; ++column) {
            // The camera looks along x, and y points to the left.
            const std::array<float, 3> ray{1.0f,
                camera.tanHalfWidth * (1.0f - 2.0f * static_cast<float>(column) / kRays),
                camera.tanHalfHeight * (1.0f - 2.0f * static_cast<float>(row) / kRays)};
            if (Hits(puff, ray)) {
                return true;
            }
        }
    }
    return false;
}

void TestCulling() {
    StartGame();
    const SpritePixels pixels;
    const model_s* sprite = engine::LoadSprite(0, pixels);
    const SpriteDensity density = DensityOf(pixels);
    PuffValues values = PuffAt(sprite, 500.0f);
    values.roll = 45.0f;
    client::AddPuff(values);
    engine::DrawView();
    int shown = 0;
    int lostByBox = 0;
    int hidden = 0;
    constexpr float kDegrees = 0.017453292f;
    for (const float distance : {40.0f, 120.0f, 300.0f, 900.0f}) {
        for (int yaw = 0; yaw <= 180; yaw += 2) {
            for (int pitch = -60; pitch <= 60; pitch += 20) {
                const float flat = distance * std::cos(static_cast<float>(pitch) * kDegrees);
                values.origin = {flat * std::cos(static_cast<float>(yaw) * kDegrees),
                    flat * std::sin(static_cast<float>(yaw) * kDegrees),
                    distance * std::sin(static_cast<float>(pitch) * kDegrees)};
                client::MoveNewestPuff(values.origin);
                const client::Visibility visibility = client::CheckVisibility();
                hidden += visibility.game ? 0 : 1;
                if (!Shows(Expected(values, {}, density))) {
                    continue;
                }
                ++shown;
                lostByBox += visibility.box ? 0 : 1;
                Require(visibility.game, "a puff on the screen is handed over, distance " + std::to_string(distance) +
                    ", yaw " + std::to_string(yaw) + ", pitch " + std::to_string(pitch));
            }
        }
    }
    std::printf("Culling: %d places on the screen, the former box test loses %d, %d places are left out\n", shown,
        lostByBox, hidden);
    Require(shown > 0 && hidden > 0, "the places cover both cases");
    Require(lostByBox > 0, "the former box test would lose puffs");
    StopGame();
}

void TestResize() {
    for (const Threading threading : {Threading::Inline, Threading::Threaded}) {
        StartGame(threading);
        client::AddPuff(PuffAt(engine::LoadSprite(0, {}), 500.0f));
        ClearRecords();
        DrawSoftSmoke("first size");
        engine::TakeEvents();
        engine::ResizeScene(1280, 960);
        Camera larger;
        larger.width = 1280;
        larger.height = 960;
        UseCamera(larger);
        const engine::Drawn drawn = DrawSoftSmoke("second size");
        Require(drawn.width == 1280 && drawn.height == 960 && drawn.frame.viewport.y == 0,
            "the smoke is drawn into the new scene");
        Require(engine::TakeEvents() == Events{"flush", "prepare 1280x960", "draw"},
            "the renderer follows the size before it draws");

        // The window shrank, and the view of this frame is still the old one.
        engine::ResizeScene(kSceneWidth, kSceneHeight);
        RequirePictures("the view does not fit");
        StopGame();
    }
}

void TestFailure() {
    for (const Threading threading : {Threading::Inline, Threading::Threaded}) {
        for (const bool preparation : {true, false}) {
            StartGame(threading);
            client::AddPuff(PuffAt(engine::LoadSprite(0, {}), 500.0f));
            ClearRecords();
            DrawSoftSmoke("before the failure");
            std::string reason;
            Require(!engine::ThreadFailed(reason), "no failure yet");
            if (preparation) {
                engine::LetPrepareFail(true);
            } else {
                engine::LetDrawFail(true);
            }
            engine::DrawView();
            Require(engine::ThreadFailed(reason), "a failure stops the render thread");
            Require(reason == (preparation ? "Soft smoke: test pipeline" : "Soft smoke: test draw"),
                "the reason is " + reason);
            StopGame();
        }
    }
}

void TestRestart() {
    StartGame(Threading::Threaded);
    const SpritePixels pixels;
    client::AddPuff(PuffAt(engine::LoadSprite(0, pixels), 500.0f));
    ClearRecords();
    const SoftSmokeFrame before = DrawSoftSmoke("before the restart").frame;
    engine::TakeEvents();
    Require(engine::LiveRenderers() == 1, "one renderer");

    // Work that still waits is done before the renderer goes.
    engine::Hold();
    engine::DrawView();
    std::thread later([]() {
        // Long enough for the end of the renderer to begin, which has to wait then.
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        engine::Release();
    });
    engine::StopSmokeService();
    later.join();
    Require(engine::TakeEvents() == Events{"flush", "prepare 640x480", "draw", "release"},
        "the renderer ends after its last draw");
    Require(engine::LiveRenderers() == 0 && !Service()->Available(), "no renderer after the end");
    engine::StopSmokeService();
    Require(engine::TakeEvents().empty(), "a second end does nothing");
    ClearRecords();
    RequirePictures("after the end");

    engine::StartSmokeService();
    const SoftSmokeFrame after = DrawSoftSmoke("after the restart").frame;
    Require(after.sprite != before.sprite, "a new renderer gets a new sprite");
    RequireSprite(after, pixels, "after the restart");
    StopGame();
}

} // namespace

int main(int argc, char** argv) {
    const std::map<std::string, void (*)()> cases{{"layout", TestLayout}, {"rounding", TestRounding},
        {"stock", TestStock}, {"missing-service", TestMissingService}, {"unavailable", TestUnavailable},
        {"support", TestSupport}, {"quality", TestQuality},
        {"order", TestOrder}, {"weather", TestWeather}, {"weather-clouds", TestWeatherClouds},
        {"weather-random", TestWeatherRandom}, {"weather-views", TestWeatherViews},
        {"full", TestFull}, {"dead", TestDead}, {"pause", TestPause}, {"views", TestViews},
        {"camera", TestCamera}, {"sprites", TestSprites}, {"colored-sprites", TestColoredSprites},
        {"map-change", TestMapChange}, {"ownership", TestOwnership}, {"nothing-to-draw", TestNothingToDraw},
        {"leftovers", TestLeftovers},
        {"culling", TestCulling}, {"resize", TestResize}, {"failure", TestFailure}, {"restart", TestRestart}};
    const auto selected = argc == 2 ? cases.find(argv[1]) : cases.end();
    Require(selected != cases.end(), "the first argument names a case");
    selected->second();
    std::printf("Soft smoke hand-over %s passed\n", argv[1]);
    return EXIT_SUCCESS;
}
