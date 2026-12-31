#include "frame_stream.h"
#include "capture_allocation.h"
#include <algorithm>
#include <limits>
#include <new>
#include <string>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cmath>

using namespace cse::render;

namespace {

constexpr std::size_t kTriangleVertices = 3;
constexpr float kRetainedPosition = 19.0f;
constexpr std::uint32_t kPendingList = 7;

void Check(bool value, const char* message) {
    if (!value) {
        std::fprintf(stderr, "FAIL %s\n", message);
        std::exit(EXIT_FAILURE);
    }
}

Command Make(Op op, std::uint32_t argument = 0) {
    Command command;
    command.op = op;
    command.argument = argument;
    return command;
}

// Catches destructive rejection, copying instead of ownership transfer, stale
// frame charges, and an abort that leaves a primitive or list compilation open.
void RecorderBoundaryTransfer() {
    CaptureLimits limits;
    limits.frameVertices = kTriangleVertices;
    Recorder recorder(limits);
    Command triangle = Make(Op::DrawArrays, static_cast<std::uint32_t>(Primitive::Triangles));
    triangle.vertices.resize(kTriangleVertices);
    triangle.vertices.front().position[0] = kRetainedPosition;
    Check(recorder.AtFrameBoundary(), "fresh recorder is at frame boundary");
    Check(recorder.Submit(triangle) == Status::Ok, "record owned triangle");
    const Vertex* ownedVertices = recorder.Draws().front().vertices.data();
    std::vector<DrawPacket> output(1);
    Check(recorder.TakeFrameDraws(output) == Status::InvalidOperation, "nonempty output rejected");
    Check(output.size() == 1 && output.front().vertices.empty(), "rejected output unchanged");
    Check(recorder.Draws().size() == 1, "rejected transfer retains recorder draw");
    output.clear();
    Check(recorder.TakeFrameDraws(output) == Status::Ok, "boundary transfers full draw ownership");
    Check(output.size() == 1 && recorder.Draws().empty(), "transfer empties recorder only");
    Check(output.front().vertices.data() == ownedVertices, "transfer preserves owned allocation");
    triangle.vertices.front().position[0] = -kRetainedPosition;
    Check(output.front().vertices.front().position[0] == kRetainedPosition, "caller mutation is isolated");
    Check(recorder.Submit(triangle) == Status::Ok, "transfer resets frame vertex budget");
    Check(recorder.Submit(Make(Op::Begin, static_cast<std::uint32_t>(Primitive::Triangles))) == Status::Ok,
        "open primitive");
    std::vector<DrawPacket> rejected;
    Check(!recorder.AtFrameBoundary(), "primitive is not boundary");
    Check(recorder.TakeFrameDraws(rejected) == Status::InvalidOperation, "primitive transfer rejected");
    Check(rejected.empty() && recorder.Draws().size() == 1, "boundary rejection changes neither object");
    recorder.AbortPendingFrame();
    Check(recorder.AtFrameBoundary() && recorder.Draws().empty(), "abort drops primitive and current draws");
    Check(recorder.BeginList(kPendingList, false) == Status::Ok, "open list compilation");
    Check(!recorder.AtFrameBoundary(), "list compilation is not boundary");
    Check(recorder.TakeFrameDraws(rejected) == Status::InvalidOperation, "list transfer rejected");
    recorder.AbortPendingFrame();
    Check(recorder.AtFrameBoundary(), "abort abandons list compilation");
    Check(recorder.Submit(triangle) == Status::Ok, "next frame accepts geometry after abort");
    Check(output.front().vertices.front().position[0] == kRetainedPosition, "abort preserves older owned output");
}

constexpr std::uint32_t kFrameExtent = 64;
constexpr std::uint32_t kTextureName = 11;
constexpr std::size_t kImageBytes = 16;
constexpr std::uint64_t kSentinelSerial = 999;

FrameInfo Info(std::uint64_t serial = 1) {
    return {serial, 1, kFrameExtent, kFrameExtent};
}

Command Geometry(float position = kRetainedPosition) {
    Command command = Make(Op::DrawArrays, static_cast<std::uint32_t>(Primitive::Triangles));
    command.vertices.resize(kTriangleVertices);
    command.vertices[0].position = {{position, 0, 0, 1}};
    command.vertices[1].position = {{0, position, 0, 1}};
    command.vertices[2].position = {{0, 0, position, 1}};
    return command;
}

Command Image() {
    Command command = Make(Op::TextureImage);
    constexpr int kImageExtent = 2;
    command.upload.width = kImageExtent;
    command.upload.height = kImageExtent;
    command.upload.bytes = {255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 0, 255};
    return command;
}

Command Binding() {
    Command command = Make(Op::BindTexture);
    command.second = kTextureName;
    return command;
}

ClearEvent DepthClear() {
    ClearEvent clear{};
    clear.mask = kClearDepth;
    clear.color = {{0.25f, 0.5f, 0.75f, 1.0f}};
    clear.depth = 0.625;
    clear.stencil = 9;
    clear.scissor = {{-2, 3, 17, 19}};
    clear.scissorEnabled = true;
    clear.colorWrite = {{true, false, true, false}};
    clear.depthWrite = false;
    clear.stencilWriteMask = 0x35;
    return clear;
}

ReadbackEvent Read(std::uint64_t id = 1) {
    return {id, ReadbackStage::SceneColor, {{0, 0, 8, 9}}};
}

void Send(FrameRecorder& recorder, const Command& command) {
    Check(recorder.Submit(command) == Status::Ok, "valid frame command accepted");
}

void Begin(FrameRecorder& recorder, std::uint64_t serial = 1) {
    Check(recorder.BeginFrame(Info(serial)) == Status::Ok, "begin valid frame");
}

void CheckFailedSeal(FrameRecorder& recorder, Status failure) {
    FrameSnapshot output;
    output.info.serial = kSentinelSerial;
    Check(recorder.Seal(output) == failure, "seal returns first failure");
    Check(output.info.serial == kSentinelSerial && output.events.empty() && output.draws.empty(),
        "failed seal preserves sentinel output without partial admission");
}

void Order() {
    FrameRecorder recorder;
    Begin(recorder);
    Send(recorder, Geometry());
    const auto clear = DepthClear();
    Check(recorder.Clear(clear) == Status::Ok, "ordered depth clear");
    Check(recorder.BeginList(kPendingList, false) == Status::Ok, "compile replay list");
    Send(recorder, Geometry(2));
    Send(recorder, Geometry(3));
    Check(recorder.EndList() == Status::Ok, "commit two-draw list");
    Send(recorder, Make(Op::CallList, kPendingList));
    Check(recorder.Readback(Read()) == Status::Ok, "ordered readback");
    FrameSnapshot output;
    Check(recorder.Seal(output) == Status::Ok, "seal ordered frame");
    Check(output.events.size() == 5 && output.draws.size() == 3, "exact event and draw counts");
    Check(output.events[0].kind == FrameEventKind::Draw && output.events[0].drawIndex == 0 &&
        output.events[1].kind == FrameEventKind::Clear && output.events[2].kind == FrameEventKind::Draw &&
        output.events[2].drawIndex == 1 && output.events[3].kind == FrameEventKind::Draw &&
        output.events[3].drawIndex == 2 && output.events[4].kind == FrameEventKind::Readback, "exact ordered stream");
    const auto& retained = output.events[1].clear;
    Check(retained.mask == kClearDepth && retained.color == clear.color && retained.depth == 0.625 &&
        retained.stencil == 9 && retained.scissor == clear.scissor && retained.scissorEnabled &&
        retained.colorWrite == clear.colorWrite && !retained.depthWrite && retained.stencilWriteMask == 0x35,
        "all explicit clear masks and state retained");
    Check(output.events[4].readback.requestId == 1 &&
        output.events[4].readback.stage == ReadbackStage::SceneColor &&
        output.events[4].readback.rectangle == Read().rectangle, "readback identity and bottom-left rectangle retained");
    Check(output.draws[1].vertices[0].position[0] == 2 && output.draws[2].vertices[0].position[0] == 3,
        "list replay preserves draw identity and ordering");
    Check(output.info.serial == 1 && output.info.displayEpoch == 1 && output.info.width == kFrameExtent &&
        output.info.height == kFrameExtent, "frame envelope retained");
}

const std::vector<std::uint8_t>& Pixels(const FrameSnapshot& frame) {
    return frame.draws.at(0).resources[0].texture2D->levels.at(0)->pixels;
}

void RequireHigh(const void* address, const char* label) {
#if UINTPTR_MAX > UINT32_MAX
    Check(reinterpret_cast<std::uintptr_t>(address) > UINT32_MAX,
        "UNQUALIFIED high-address allocation; placement fallback required, never skip");
    std::printf("HIGH_ADDRESS %s %p\n", label, address);
#else
    (void)address;
    (void)label;
#endif
}

void Owned() {
    FrameSnapshot first;
    FrameSnapshot second;
    const auto expectedFirst = Image().upload.bytes;
    auto expectedSecond = expectedFirst;
    std::reverse(expectedSecond.begin(), expectedSecond.end());
    {
        FrameRecorder recorder;
        auto image = Image();
        auto geometry = Geometry();
        RequireHigh(image.upload.bytes.data(), "source-pixels-A");
        RequireHigh(geometry.vertices.data(), "source-vertices-A");
        Begin(recorder);
        Send(recorder, Binding());
        Send(recorder, image);
        Send(recorder, geometry);
        Check(recorder.Seal(first) == Status::Ok, "seal A while recorder remains alive");
        Begin(recorder, 2);
        image.upload.bytes = expectedSecond;
        RequireHigh(image.upload.bytes.data(), "source-pixels-B");
        Send(recorder, image);
        auto deletion = Make(Op::DeleteTextures);
        deletion.names = {kTextureName};
        Send(recorder, deletion);
        Send(recorder, Binding());
        Send(recorder, image);
        geometry.vertices[0].position[0] = -kRetainedPosition;
        RequireHigh(geometry.vertices.data(), "source-vertices-B");
        Send(recorder, geometry);
        Check(recorder.Seal(second) == Status::Ok, "seal B after replace/delete/rebind");
        image.upload.bytes.assign(kImageBytes, 0);
        geometry.vertices.assign(kTriangleVertices, Vertex{});
        Check(Pixels(first) == expectedFirst && Pixels(second) == expectedSecond, "exact independent live versions");
    }
    Check(Pixels(first) == expectedFirst && Pixels(second) == expectedSecond, "versions survive recorder destruction");
    Check(first.draws[0].vertices[0].position[0] == kRetainedPosition &&
        second.draws[0].vertices[0].position[0] == -kRetainedPosition, "full-width owned vertex reads after destruction");
    const std::array<std::array<float, 4>, kTriangleVertices> expectedPositions = {{{{19, 0, 0, 1}},
        {{0, 19, 0, 1}}, {{0, 0, 19, 1}}}};
    for (std::size_t index = 0; index < expectedPositions.size(); ++index) {
        Check(first.draws[0].vertices[index].position == expectedPositions[index], "exact A positions after destruction");
        auto expected = expectedPositions[index];
        if (index == 0) {
            expected[0] = -kRetainedPosition;
        }
        Check(second.draws[0].vertices[index].position == expected, "exact B positions after destruction");
    }
    Check(first.draws[0].resources[0].texture2D->generation != second.draws[0].resources[0].texture2D->generation,
        "name reuse retains distinct immutable generations");
}

void Boundaries() {
    RecorderBoundaryTransfer();
    FrameRecorder recorder;
    Check(recorder.Submit(Geometry()) == Status::InvalidOperation &&
        recorder.Clear(DepthClear()) == Status::InvalidOperation &&
        recorder.Readback(Read()) == Status::InvalidOperation, "out-of-frame semantic operations rejected");
    std::vector<std::uint32_t> names;
    Check(recorder.GenerateTextures(1, names) == Status::InvalidOperation && names.empty(), "name generation gated");
    Check(recorder.BeginList(1, false) == Status::InvalidOperation &&
        recorder.EndList() == Status::InvalidOperation && recorder.DeleteList(1) == Status::InvalidOperation,
        "list operations gated");
    for (int field = 0; field < 6; ++field) {
        auto info = Info();
        if (field == 0) {
            info.width = 0;
        }
        if (field == 1) {
            info.height = 0;
        }
        if (field == 2) {
            info.width = static_cast<std::uint32_t>(kTextureDimension) + 1;
        }
        if (field == 3) {
            info.height = static_cast<std::uint32_t>(kTextureDimension) + 1;
        }
        if (field == 4) {
            info.serial = 0;
        }
        if (field == 5) {
            info.displayEpoch = 0;
        }
        Check(recorder.BeginFrame(info) == Status::InvalidValue, "invalid frame envelope rejected unchanged");
    }
    Begin(recorder);
    Check(recorder.BeginFrame(Info(2)) == Status::InvalidOperation, "duplicate begin rejected unchanged");
    FrameSnapshot empty;
    Check(recorder.Seal(empty) == Status::Ok && empty.info.serial == 1 && empty.events.empty(), "empty frame valid");
    for (bool list : {false, true}) {
        Begin(recorder);
        if (list) {
            Check(recorder.BeginList(kPendingList, false) == Status::Ok, "unfinished list");
        } else {
            Send(recorder, Make(Op::Begin));
        }
        CheckFailedSeal(recorder, Status::InvalidOperation);
        Check(recorder.Clear(DepthClear()) == Status::InvalidOperation, "clear inside primitive/list rejected");
        Check(recorder.Readback(Read()) == Status::InvalidOperation, "readback inside primitive/list rejected");
        recorder.Abort();
    }
    for (bool list : {false, true}) {
        for (bool readback : {false, true}) {
            Begin(recorder);
            if (list) {
                Check(recorder.BeginList(kPendingList, false) == Status::Ok, "direct unfinished list boundary");
            } else {
                Send(recorder, Make(Op::Begin));
            }
            const auto result = readback ? recorder.Readback(Read()) : recorder.Clear(DepthClear());
            Check(result == Status::InvalidOperation, "direct clear/readback boundary rejection");
            CheckFailedSeal(recorder, Status::InvalidOperation);
            recorder.Abort();
        }
    }
    const std::array<std::array<int, 4>, 8> invalidRectangles = {{{{-1, 0, 1, 1}}, {{0, -1, 1, 1}},
        {{0, 0, 0, 1}}, {{0, 0, 1, 0}}, {{0, 0, -1, 1}}, {{63, 0, 2, 1}},
        {{1, 1, std::numeric_limits<int>::max(), 1}}, {{0, 64, 1, 1}}}};
    for (const auto& rectangle : invalidRectangles) {
        Begin(recorder);
        auto readback = Read();
        readback.rectangle = rectangle;
        Check(recorder.Readback(readback) == Status::InvalidValue, "invalid readback rectangle");
        CheckFailedSeal(recorder, Status::InvalidValue);
        recorder.Abort();
    }
    for (int invalid = 0; invalid < 2; ++invalid) {
        Begin(recorder);
        auto readback = Read();
        if (invalid == 0) {
            readback.requestId = 0;
        } else {
            readback.stage = static_cast<ReadbackStage>(UINT32_MAX);
        }
        Check(recorder.Readback(readback) == Status::InvalidValue, "invalid ID/stage rejected");
        CheckFailedSeal(recorder, Status::InvalidValue);
        recorder.Abort();
    }
    for (int invalid = 0; invalid < 8; ++invalid) {
        Begin(recorder);
        auto clear = DepthClear();
        if (invalid == 0) {
            clear.mask = 0;
        }
        if (invalid == 1) {
            clear.mask = 8;
        }
        if (invalid == 2) {
            clear.color[0] = std::numeric_limits<float>::infinity();
        }
        if (invalid == 3) {
            clear.depth = std::numeric_limits<double>::quiet_NaN();
        }
        if (invalid == 4) {
            clear.depth = -1;
        }
        if (invalid == 5) {
            clear.scissor[2] = -1;
        }
        if (invalid == 6) {
            clear.depth = 2;
        }
        if (invalid == 7) {
            clear.scissor[3] = -1;
        }
        Check(recorder.Clear(clear) == Status::InvalidValue, "invalid clear rejected");
        CheckFailedSeal(recorder, Status::InvalidValue);
        recorder.Abort();
    }
    Begin(recorder);
    Check(recorder.Readback(Read(3)) == Status::Ok, "accept initial request");
    Check(recorder.Readback(Read(2)) == Status::InvalidValue, "decreasing request within same frame rejected");
    CheckFailedSeal(recorder, Status::InvalidValue);
    recorder.Abort();
    Begin(recorder);
    Check(recorder.Readback(Read(5)) == Status::Ok, "accept request watermark");
    Check(recorder.Readback(Read(5)) == Status::InvalidValue, "duplicate in frame");
    CheckFailedSeal(recorder, Status::InvalidValue);
    recorder.Abort();
    for (std::uint64_t id : {4u, 5u}) {
        Begin(recorder);
        Check(recorder.Readback(Read(id)) == Status::InvalidValue, "accepted ID survives abort");
        recorder.Abort();
    }
    Begin(recorder);
    Check(recorder.Readback(Read(6)) == Status::Ok, "next ID accepted");
    FrameSnapshot sealed;
    Check(recorder.Seal(sealed) == Status::Ok, "seal accepted request");
    for (std::uint64_t id : {5u, 6u}) {
        Begin(recorder);
        Check(recorder.Readback(Read(id)) == Status::InvalidValue, "duplicate/decreasing ID survives seal");
        recorder.Abort();
    }
    Begin(recorder);
    auto presented = Read(std::numeric_limits<std::uint64_t>::max());
    presented.stage = ReadbackStage::PresentedColor;
    Check(recorder.Readback(presented) == Status::Ok, "max ID accepted without wrap");
    recorder.Abort();
    Begin(recorder);
    Check(recorder.Readback(Read(1)) == Status::InvalidValue, "exhausted watermark cannot wrap");
    recorder.Abort();
    Begin(recorder);
    Send(recorder, Geometry());
    Check(recorder.Seal(sealed) == Status::InvalidOperation && sealed.events.size() == 1 &&
        sealed.events[0].readback.requestId == 6, "nonempty output rejected unchanged");
    FrameSnapshot valid;
    Check(recorder.Seal(valid) == Status::Ok && valid.draws.size() == 1, "nonempty output rejection retains frame");
}

void Limits() {
    FrameLimits limits;
    limits.events = 2;
    FrameRecorder recorder(limits);
    Begin(recorder);
    Send(recorder, Geometry());
    Check(recorder.Clear(DepthClear()) == Status::Ok, "second event slot");
    Check(recorder.Readback(Read(7)) == Status::LimitExceeded, "third event bounded independently");
    Check(recorder.Submit(Geometry()) == Status::LimitExceeded, "event failure sticky");
    CheckFailedSeal(recorder, Status::LimitExceeded);
    recorder.Abort();
    Begin(recorder);
    Check(recorder.Readback(Read(7)) == Status::Ok, "failed event append does not consume ID");
    FrameSnapshot output;
    Check(recorder.Seal(output) == Status::Ok && output.events.size() == 1, "no partial prior events survive abort");
    limits.capture.drawPackets = 1;
    limits.events = 8;
    FrameRecorder listRecorder(limits);
    Begin(listRecorder);
    Check(listRecorder.BeginList(kPendingList, false) == Status::Ok, "compile list exceeding draw bound");
    Send(listRecorder, Geometry());
    Send(listRecorder, Geometry());
    Check(listRecorder.EndList() == Status::Ok, "list retained independently of frame draws");
    Check(listRecorder.Submit(Make(Op::CallList, kPendingList)) == Status::LimitExceeded,
        "replay cannot exceed draw limit despite event space");
    CheckFailedSeal(listRecorder, Status::LimitExceeded);
}

void Persistent() {
    FrameRecorder recorder;
    Begin(recorder);
    std::vector<std::uint32_t> generated;
    Check(recorder.GenerateTextures(1, generated) == Status::Ok && generated.size() == 1, "forward generated names");
    auto translation = Make(Op::Translate);
    translation.values = {{2, 3, 4, 0, 0, 0}};
    Send(recorder, translation);
    auto color = Make(Op::Color);
    color.values = {{0.25, 0.5, 0.75, 1, 0, 0}};
    Send(recorder, color);
    Send(recorder, Binding());
    Send(recorder, Image());
    Check(recorder.BeginList(kPendingList, false) == Status::Ok, "persistent list begin");
    Send(recorder, Geometry());
    Check(recorder.EndList() == Status::Ok, "persistent list end");
    FrameSnapshot first;
    Check(recorder.Seal(first) == Status::Ok && first.draws.empty(), "setup-only frame");
    Begin(recorder, 2);
    Send(recorder, Make(Op::CallList, kPendingList));
    FrameSnapshot second;
    Check(recorder.Seal(second) == Status::Ok && second.draws.size() == 1, "list survives seal");
    const auto& draw = second.draws[0];
    Check(draw.modelView.values[12] == 2 && draw.modelView.values[13] == 3 && draw.modelView.values[14] == 4 &&
        draw.vertices[0].color == std::array<float, 4>{{0.25f, 0.5f, 0.75f, 1}}, "matrix/current state survive seal");
    Check(Pixels(second) == Image().upload.bytes && recorder.Textures().IsTexture(kTextureName),
        "texture and binding survive seal");
    Begin(recorder, 3);
    Check(recorder.DeleteList(kPendingList) == Status::Ok, "delete list forwarded");
    Send(recorder, Make(Op::CallList, kPendingList));
    FrameSnapshot third;
    Check(recorder.Seal(third) == Status::Ok && third.draws.empty(), "deleted list no longer replays");
}

void Abort() {
    FrameLimits limits;
    limits.capture.listUploadBytes = kImageBytes;
    limits.capture.storedVertices = kTriangleVertices;
    FrameRecorder recorder(limits);
    Begin(recorder);
    Send(recorder, Binding());
    Send(recorder, Image());
    Check(recorder.BeginList(kPendingList, false) == Status::Ok, "prior completed list");
    Send(recorder, Geometry());
    Check(recorder.EndList() == Status::Ok, "completed list retained");
    Send(recorder, Make(Op::CallList, kPendingList));
    FrameSnapshot older;
    Check(recorder.Seal(older) == Status::Ok, "older snapshot");
    for (bool list : {false, true}) {
        Begin(recorder);
        auto color = Make(Op::Color);
        color.values = {{0.5, 0.25, 1, 1, 0, 0}};
        Send(recorder, color);
        Send(recorder, Image());
        const auto retainedBytes = recorder.Textures().StorageBytes();
        if (list) {
            Check(recorder.BeginList(kPendingList + 1, false) == Status::Ok, "pending upload list");
            Send(recorder, Image());
            Send(recorder, Geometry());
        } else {
            Send(recorder, Make(Op::Begin));
            Send(recorder, Make(Op::Vertex));
        }
        recorder.Abort();
        Check(recorder.Textures().StorageBytes() == retainedBytes, "abort keeps committed texture bytes only");
        Begin(recorder);
        Send(recorder, Make(Op::CallList, kPendingList));
        Check(recorder.BeginList(kPendingList + 1, false) == Status::Ok, "aborted list charges released");
        Send(recorder, Image());
        Check(recorder.EndList() == Status::Ok, "full upload budget reusable after abort");
        Check(recorder.DeleteList(kPendingList + 1) == Status::Ok, "release recovery upload list");
        FrameSnapshot next;
        Check(recorder.Seal(next) == Status::Ok && next.draws.size() == 1, "valid next frame after abort");
        Check(next.draws[0].vertices[0].color[0] == 0.5f && Pixels(older) == Image().upload.bytes,
            "state mutations persist and older snapshot is intact");
    }
}

class ScopedFault {
public:
    explicit ScopedFault(CaptureAllocationSite site, std::size_t failOn = 1) : site_(site), failOn_(failOn),
        previous_(ActiveCaptureAllocationHook()), previousOwner_(owner_) {
        owner_ = this;
        ActiveCaptureAllocationHook() = &Hit;
    }
    ~ScopedFault() {
        ActiveCaptureAllocationHook() = previous_;
        owner_ = previousOwner_;
    }
    std::size_t Hits() const {
        return hits_;
    }
    std::size_t AllHits() const {
        return allHits_;
    }
private:
    static void Hit(CaptureAllocationSite site) {
        ++owner_->allHits_;
        if (site == owner_->site_ && ++owner_->hits_ == owner_->failOn_) {
            throw std::bad_alloc();
        }
    }
    CaptureAllocationSite site_;
    std::size_t failOn_;
    std::size_t hits_ = 0;
    std::size_t allHits_ = 0;
    CaptureAllocationHook previous_;
    ScopedFault* previousOwner_;
    static thread_local ScopedFault* owner_;
};
thread_local ScopedFault* ScopedFault::owner_ = nullptr;

void LaterAllocationHits() {
    struct FailureCase {
        CaptureAllocationSite site;
        const char* name;
        std::size_t nth;
    };
    const std::array<FailureCase, 4> cases = {{{CaptureAllocationSite::ListUploadCopy, "ListUploadCopy", 2},
        {CaptureAllocationSite::TextureImageStorage, "TextureImageStorage", 2},
        {CaptureAllocationSite::TextureImageStorage, "TextureImageStorage", 3},
        {CaptureAllocationSite::EventGrowthAfterDraw, "EventGrowthAfterDraw", 2}}};
    for (const auto& failure : cases) {
        FrameRecorder recorder;
        Begin(recorder);
        Send(recorder, Binding());
        Send(recorder, Image());
        Send(recorder, Geometry());
        FrameSnapshot older;
        Check(recorder.Seal(older) == Status::Ok, "later-hit snapshot");
        const auto baselineBytes = recorder.Textures().StorageBytes();
        Begin(recorder, 2);
        if (failure.site == CaptureAllocationSite::ListUploadCopy) {
            Check(recorder.BeginList(kPendingList, false) == Status::Ok, "later upload-list copy");
        }
        const bool eventGrowth = failure.site == CaptureAllocationSite::EventGrowthAfterDraw;
        const auto command = eventGrowth ? Geometry() : Image();
        {
            ScopedFault fault(failure.site, failure.nth);
            if (eventGrowth) {
                Send(recorder, command);
            }
            Check(recorder.Submit(command) == Status::LimitExceeded, "later ownership allocation fails deterministically");
            Check(fault.Hits() == failure.nth, "requested Nth allocation actually hit");
            CheckFailedSeal(recorder, Status::LimitExceeded);
            const auto hits = fault.AllHits();
            recorder.Abort();
            Check(fault.AllHits() == hits, "later-hit abort is allocation-free");
            std::printf("ALLOCATION_NTH_HIT %s %zu\n", failure.name, fault.Hits());
        }
        Check(recorder.Textures().StorageBytes() == baselineBytes && Pixels(older) == Image().upload.bytes,
            "partial ownership allocation unwinds charges and preserves older image");
        Begin(recorder, 3);
        Send(recorder, Geometry());
        FrameSnapshot next;
        Check(recorder.Seal(next) == Status::Ok, "later-hit recorder recovers after abort");
    }
}

void AllocationFailure() {
    const std::array<CaptureAllocationSite, 6> sites = {{CaptureAllocationSite::EventGrowthAfterDraw,
        CaptureAllocationSite::PendingListStorage, CaptureAllocationSite::ListUploadCopy,
        CaptureAllocationSite::TextureImageStorage, CaptureAllocationSite::TextureObjectVersion,
        CaptureAllocationSite::DrawSnapshotCopy}};
    const std::array<const char*, 6> names = {{"EventGrowthAfterDraw", "PendingListStorage", "ListUploadCopy",
        "TextureImageStorage", "TextureObjectVersion", "DrawSnapshotCopy"}};
    for (std::size_t index = 0; index < sites.size(); ++index) {
        FrameLimits limits;
        limits.capture.listUploadBytes = kImageBytes;
        FrameRecorder recorder(limits);
        Begin(recorder);
        Send(recorder, Binding());
        Send(recorder, Image());
        Send(recorder, Geometry());
        FrameSnapshot older;
        Check(recorder.Seal(older) == Status::Ok, "allocation case older snapshot");
        const auto retainedBytes = recorder.Textures().StorageBytes();
        Begin(recorder, 2);
        if (sites[index] == CaptureAllocationSite::PendingListStorage ||
            sites[index] == CaptureAllocationSite::ListUploadCopy) {
            Check(recorder.BeginList(kPendingList, false) == Status::Ok, "fault pending list");
        }
        const bool upload = sites[index] == CaptureAllocationSite::ListUploadCopy ||
            sites[index] == CaptureAllocationSite::TextureImageStorage ||
            sites[index] == CaptureAllocationSite::TextureObjectVersion;
        const auto command = upload ? Image() : Geometry();
        {
            ScopedFault fault(sites[index]);
            Check(recorder.Submit(command) == Status::LimitExceeded, "allocation converted to sticky status");
            Check(fault.Hits() == 1, "named allocation seam actually hit");
            Check(recorder.Submit(Make(Op::End)) == Status::LimitExceeded, "first failure remains sticky");
            CheckFailedSeal(recorder, Status::LimitExceeded);
            FrameSnapshot sentinel;
            sentinel.info.serial = kSentinelSerial;
            sentinel.events.resize(1);
            Check(recorder.Seal(sentinel) == Status::LimitExceeded && sentinel.info.serial == kSentinelSerial &&
                sentinel.events.size() == 1, "first failure wins over nonempty sentinel output");
            const auto checkpointHits = fault.AllHits();
            recorder.Abort();
            Check(fault.AllHits() == checkpointHits, "abort invokes no allocation checkpoints");
            std::printf("ALLOCATION_HIT %s %zu\n", names[index], fault.Hits());
        }
        Check(recorder.Textures().StorageBytes() == retainedBytes, "failed allocation releases transient image charge");
        Check(Pixels(older) == Image().upload.bytes, "allocation failure leaves older snapshot intact");
        Begin(recorder, 3);
        Check(recorder.BeginList(kPendingList, false) == Status::Ok, "retry list after allocation abort");
        Send(recorder, Image());
        Send(recorder, Geometry());
        Check(recorder.EndList() == Status::Ok, "list accounting restored");
        Send(recorder, Make(Op::CallList, kPendingList));
        FrameSnapshot next;
        Check(recorder.Seal(next) == Status::Ok && next.draws.size() == 1, "valid next frame after disabled fault");
    }
    {
        ScopedFault fault(CaptureAllocationSite::RecorderConstruction);
        bool threw = false;
        try {
            FrameRecorder recorder;
        } catch (const std::bad_alloc&) {
            threw = true;
        }
        Check(threw && fault.Hits() == 1, "constructor allocation propagates to owner");
        std::printf("ALLOCATION_HIT RecorderConstruction %zu\n", fault.Hits());
    }
    LaterAllocationHits();
    FrameRecorder fresh;
    Begin(fresh);
    Send(fresh, Geometry());
    FrameSnapshot next;
    Check(fresh.Seal(next) == Status::Ok, "construction fault leaves next owner usable");
}

void ImmediateTextureInput() {
    FrameRecorder frame;
    Begin(frame);
    Send(frame, Binding());
    auto unpack = Make(Op::PixelStore, static_cast<std::uint32_t>(PixelStoreParameter::UnpackRowLength));
    unpack.values[0] = 3;
    Send(frame, unpack);
    TextureUpload upload;
    upload.width = 2;
    upload.height = 2;
    std::array<std::uint8_t, 20> pixels{{
        255, 0, 0, 255, 0, 255, 0, 255, 200, 201, 202, 203,
        0, 0, 255, 255, 255, 255, 0, 255,
    }};
    Check(frame.SubmitTextureUpload(TextureTarget::Texture2D, upload, false, pixels.data(), pixels.size()) == Status::Ok,
        "immediate upload reads padded rows with the current unpack state");
    Send(frame, Geometry());
    pixels.fill(0);
    FrameSnapshot snapshot;
    Check(frame.Seal(snapshot) == Status::Ok, "seal immediate upload frame");
    const auto& image = snapshot.draws[0].resources[0].texture2D->levels.at(0);
    const std::vector<std::uint8_t> expected{255, 0, 0, 255, 0, 255, 0, 255,
        0, 0, 255, 255, 255, 255, 0, 255};
    Check(image->pixels == expected, "synchronous upload owns reused caller pixels and excludes row padding");
}

void RecycleFrameStorage() {
    FrameRecorder recorder;
    Begin(recorder);
    Send(recorder, Binding());
    Send(recorder, Image());
    Send(recorder, Geometry());
    FrameSnapshot first;
    Check(recorder.Seal(first) == Status::Ok, "seal recyclable frame");
    const auto* drawMemory = first.draws.data();
    const auto* eventMemory = first.events.data();
    const std::weak_ptr<const TextureObject> oldImage = first.draws[0].resources[0].texture2D;
    recorder.Recycle(std::move(first));
    Begin(recorder, 2);
    Send(recorder, Image());
    Check(oldImage.expired(), "recycled storage retains no texture versions");
    {
        ScopedFault fault(CaptureAllocationSite::EventGrowthAfterDraw);
        Send(recorder, Geometry());
        Check(fault.Hits() == 0, "recycled events need no second allocation");
    }
    FrameSnapshot second;
    Check(recorder.Seal(second) == Status::Ok, "seal next frame");
    Check(second.draws.data() == drawMemory && second.events.data() == eventMemory,
        "reuse both vectors after synchronous rendering");
}

void QuadExactState() {
    Recorder recorder;
    std::array<Vertex, 4> quad{};
    Check(recorder.SubmitQuad(quad) == Status::Ok, "quad with positive matrix zero");
    auto matrix = Make(Op::LoadMatrix);
    matrix.matrix = Matrix4::Identity();
    matrix.matrix.values[1] = -0.0f;
    Check(recorder.Submit(matrix) == Status::Ok, "signed-zero matrix change");
    Check(recorder.SubmitQuad(quad) == Status::Ok, "quad with negative matrix zero");
    Check(recorder.Draws().size() == 2, "bit-distinct transforms must not merge");
    Check(std::signbit(recorder.Draws()[1].modelView.values[1]), "negative matrix zero retained");
    recorder.ClearDraws();
    auto fog = Make(Op::FogEnd);
    Check(recorder.Submit(fog) == Status::Ok && recorder.SubmitQuad(quad) == Status::Ok, "positive fog zero");
    fog.values[0] = -0.0;
    Check(recorder.Submit(fog) == Status::Ok && recorder.SubmitQuad(quad) == Status::Ok, "negative fog zero");
    Check(recorder.Draws().size() == 2, "bit-distinct floating raster state must not merge");
    Check(std::signbit(recorder.Draws()[1].raster.fogEnd), "negative raster zero retained");
}

void QuadFogGrid() {
    constexpr std::array<FogGrid, 3> kModes{{FogGrid::Surface, FogGrid::Sky, FogGrid::None}};
    Recorder recorder;
    std::array<Vertex, 4> quad{};
    Check(recorder.SubmitQuad(quad) == Status::Ok, "quad without fog grid");
    for (const auto mode : kModes) {
        Check(recorder.Submit(Make(Op::FogGrid, static_cast<std::uint32_t>(mode))) == Status::Ok, "fog grid change");
        Check(recorder.SubmitQuad(quad) == Status::Ok && recorder.SubmitQuad(quad) == Status::Ok,
            "two quads with one fog grid");
    }
    const auto& draws = recorder.Draws();
    Check(draws.size() == kModes.size() + 1, "quads with different fog grids must not merge");
    for (std::size_t index = 0; index < kModes.size(); ++index) {
        Check(draws[index + 1].raster.fogGrid == kModes[index] && draws[index + 1].vertices.size() == 2 * quad.size(),
            "quads with one fog grid merge and keep it");
    }
}

void QuadSceneAlpha() {
    constexpr std::array<SceneAlpha, 3> kModes{{SceneAlpha::Kept, SceneAlpha::Smoke, SceneAlpha::Usual}};
    Recorder recorder;
    std::array<Vertex, 4> quad{};
    Check(recorder.SubmitQuad(quad) == Status::Ok, "quad with the usual alpha");
    for (const auto mode : kModes) {
        Check(recorder.Submit(Make(Op::SceneAlpha, static_cast<std::uint32_t>(mode))) == Status::Ok,
            "scene alpha change");
        Check(recorder.SubmitQuad(quad) == Status::Ok && recorder.SubmitQuad(quad) == Status::Ok,
            "two quads with one use of the alpha");
    }
    const auto& draws = recorder.Draws();
    Check(draws.size() == kModes.size() + 1, "quads with different uses of the alpha must not merge");
    for (std::size_t index = 0; index < kModes.size(); ++index) {
        Check(draws[index + 1].raster.sceneAlpha == kModes[index] &&
            draws[index + 1].vertices.size() == 2 * quad.size(), "quads with one use of the alpha merge and keep it");
    }
}

void QuadSmoothColor() {
    constexpr std::array<SmoothColor, 3> kModes{{SmoothColor::Noise, SmoothColor::NoiseAndLight, SmoothColor::Off}};
    Recorder recorder;
    std::array<Vertex, 4> quad{};
    Check(recorder.SubmitQuad(quad) == Status::Ok, "quad with plain colors");
    for (const auto mode : kModes) {
        Check(recorder.Submit(Make(Op::SmoothColor, static_cast<std::uint32_t>(mode))) == Status::Ok,
            "smooth color change");
        Check(recorder.SubmitQuad(quad) == Status::Ok && recorder.SubmitQuad(quad) == Status::Ok,
            "two quads with one smooth color");
    }
    const auto& draws = recorder.Draws();
    Check(draws.size() == kModes.size() + 1, "quads with different smooth colors must not merge");
    for (std::size_t index = 0; index < kModes.size(); ++index) {
        Check(draws[index + 1].raster.smoothColor == kModes[index] &&
            draws[index + 1].vertices.size() == 2 * quad.size(), "quads with one smooth color merge and keep it");
    }
}

void QuadTextureVersions() {
    FrameRecorder frame;
    Begin(frame);
    Send(frame, Binding());
    Send(frame, Image());
    std::array<Vertex, 4> quad{};
    Check(frame.SubmitQuad(quad) == Status::Ok, "texture version quad");
    auto image = Image();
    image.upload.bytes[0] = 7;
    Send(frame, image);
    Check(frame.SubmitQuad(quad) == Status::Ok, "updated texture version quad");
    ReadbackEvent readback;
    readback.requestId = 1;
    readback.rectangle = {{0, 0, 1, 1}};
    Check(frame.Readback(readback) == Status::Ok, "readback closes quad batch");
    Check(frame.SubmitQuad(quad) == Status::Ok, "quad after readback");
    FrameSnapshot snapshot;
    Check(frame.Seal(snapshot) == Status::Ok, "seal versioned quad frame");
    Check(snapshot.draws.size() == 3 && snapshot.events.size() == 4, "texture versions and readback separate packets");
    const auto first = snapshot.draws[0].resources[0].texture2D;
    const auto second = snapshot.draws[1].resources[0].texture2D;
    Check(first != second && first->levels.at(0)->pixels[0] == 255 && second->levels.at(0)->pixels[0] == 7,
        "queued quads retain immutable texture contents");
    Check(snapshot.events[2].kind == FrameEventKind::Readback, "readback remains between texture-identical quads");
}

void SampledTextureSnapshots() {
    FrameRecorder frame({}, TextureCapture::SampledBindings);
    Begin(frame);
    Send(frame, Binding());
    Send(frame, Image());
    auto rectangleBinding = Make(Op::BindTexture, static_cast<std::uint32_t>(TextureTarget::Rectangle));
    rectangleBinding.second = kTextureName + 1;
    Send(frame, rectangleBinding);
    auto rectangleImage = Image();
    rectangleImage.argument = static_cast<std::uint32_t>(TextureTarget::Rectangle);
    rectangleImage.upload.bytes[0] = 37;
    Send(frame, rectangleImage);
    std::array<Vertex, 4> quad{};
    Check(frame.SubmitQuad(quad) == Status::Ok, "capture quad with no sampled textures");
    auto enable2d = Make(Op::Enable, static_cast<std::uint32_t>(Capability::Texture2D));
    enable2d.values[0] = 1;
    Send(frame, enable2d);
    Check(frame.SubmitQuad(quad) == Status::Ok && frame.SubmitQuad(quad) == Status::Ok,
        "merge quads with the same sampled texture identity");
    auto enableRectangle = Make(Op::Enable, static_cast<std::uint32_t>(Capability::TextureRectangle));
    enableRectangle.values[0] = 1;
    Send(frame, enableRectangle);
    Check(frame.SubmitQuad(quad) == Status::Ok, "record rectangle precedence");
    enableRectangle.values[0] = 0;
    Send(frame, enableRectangle);
    auto updated = Image();
    updated.upload.bytes[0] = 21;
    Send(frame, updated);
    Check(frame.SubmitQuad(quad) == Status::Ok, "return to a new 2D version");
    FrameSnapshot snapshot;
    Check(frame.Seal(snapshot) == Status::Ok, "seal sampled resource draws");
    Check(snapshot.draws.size() == 4 && snapshot.events.size() == 4,
        "capture state changes split batches while identical quads share one packet");
    const auto& noSampling = snapshot.draws[0].resources[0];
    Check(!noSampling.texture2D && !noSampling.rectangle, "disabled textures need no owners");
    const auto& twoDimensional = snapshot.draws[1].resources[0];
    Check(twoDimensional.texture2D && !twoDimensional.rectangle, "retain enabled 2D texture only");
    Check(twoDimensional.texture2D->levels.at(0)->pixels[0] == 255 && snapshot.draws[1].vertices.size() == 8,
        "sampled draw owns its earlier contents and both quads");
    const auto& rectangle = snapshot.draws[2].resources[0];
    Check(!rectangle.texture2D && rectangle.rectangle && rectangle.rectangle->levels.at(0)->pixels[0] == 37,
        "sampled rectangle wins when both targets are enabled");
    Check(snapshot.draws[3].resources[0].texture2D->levels.at(0)->pixels[0] == 21,
        "capture changed version when the rectangle becomes inactive");
}

void QuadBatches() {
    FrameRecorder frame;
    Begin(frame);
    std::array<Vertex, 4> quad{};
    quad.back().texcoords[0] = {{0.25f, 0.75f, 0, 1}};
    Check(frame.SubmitQuad(quad) == Status::Ok, "first quad");
    auto color = Make(Op::Color);
    color.values = {{0.25, 0.5, 0.75, 0.5, 0, 0}};
    Send(frame, color);
    Check(frame.SubmitQuad(quad) == Status::Ok, "second quad");
    Check(frame.State().Current().texcoords[0] == quad.back().texcoords[0], "batched quad current UV");
    Check(frame.Clear(DepthClear()) == Status::Ok, "clear breaks quad batch");
    Check(frame.SubmitQuad(quad) == Status::Ok, "quad after clear");
    auto scissor = Make(Op::Scissor);
    scissor.values = {{1, 2, 30, 40, 0, 0}};
    Send(frame, scissor);
    Check(frame.SubmitQuad(quad) == Status::Ok, "scissor breaks quad batch");
    quad[0].position[0] = std::numeric_limits<float>::infinity();
    Check(frame.SubmitQuad(quad) == Status::Ok, "invalid quad retains independent primitive boundary");
    FrameSnapshot snapshot;
    Check(frame.Seal(snapshot) == Status::Ok, "seal quads");
    Check(snapshot.draws.size() == 3 && snapshot.events.size() == 4, "adjacent compatible quads share one packet");
    Check(snapshot.draws[0].vertices.size() == 8 && snapshot.draws[2].vertices.size() == 8,
        "quad boundaries retained inside batches");
    Check(snapshot.draws[0].vertices[0].color[0] == 1 && snapshot.draws[0].vertices[4].color[0] == 0.25f,
        "current colors baked per quad without breaking order");
    Check(snapshot.events[1].kind == FrameEventKind::Clear && snapshot.events[2].drawIndex == 1 &&
        snapshot.events[3].drawIndex == 2, "clear and scissor preserve event ordering");
    FrameLimits limits;
    limits.capture.verticesPerDraw = 4;
    limits.capture.frameVertices = 8;
    FrameRecorder bounded(limits);
    Begin(bounded);
    Check(bounded.SubmitQuad(quad) == Status::Ok && bounded.SubmitQuad(quad) == Status::Ok,
        "full batch starts another packet within quotas");
    Check(bounded.SubmitQuad(quad) == Status::LimitExceeded, "batched vertices retain frame quota");
}

}


void ScalarFrames() {
    const auto scalar = [](Op op, std::array<double, 6> values = {}, std::uint32_t argument = 0) {
        ScalarCommand command;
        command.op = op;
        command.values = values;
        command.argument = argument;
        return command;
    };
    const auto triangle = [&scalar](FrameRecorder& recorder) {
        Check(recorder.SubmitScalar(scalar(Op::Begin)) == Status::Ok, "scalar begin");
        Check(recorder.SubmitScalar(scalar(Op::Vertex, {{0, 0, 0}})) == Status::Ok, "scalar vertex zero");
        Check(recorder.SubmitScalar(scalar(Op::Vertex, {{1, 0, 0}})) == Status::Ok, "scalar vertex one");
        Check(recorder.SubmitScalar(scalar(Op::Vertex, {{0, 1, 0}})) == Status::Ok, "scalar vertex two");
        Check(recorder.SubmitScalar(scalar(Op::End)) == Status::Ok, "scalar end");
    };
    FrameRecorder recorder;
    Begin(recorder);
    triangle(recorder);
    Check(recorder.Readback(Read()) == Status::Ok && recorder.Clear(DepthClear()) == Status::Ok,
        "scalar draws retain readback/clear boundaries");
    Check(recorder.BeginList(kPendingList, false) == Status::Ok, "scalar frame compile-only list");
    triangle(recorder);
    Check(recorder.EndList() == Status::Ok, "finish scalar frame list");
    Check(recorder.SubmitScalar(scalar(Op::CallList, {}, kPendingList)) == Status::Ok, "scalar list draw event");
    FrameSnapshot frame;
    Check(recorder.Seal(frame) == Status::Ok && frame.draws.size() == 2 && frame.events.size() == 4,
        "scalar End and CallList emit ordered draw events");
    Check(frame.events[0].kind == FrameEventKind::Draw && frame.events[0].drawIndex == 0 &&
        frame.events[1].kind == FrameEventKind::Readback && frame.events[2].kind == FrameEventKind::Clear &&
        frame.events[3].kind == FrameEventKind::Draw && frame.events[3].drawIndex == 1,
        "scalar frame event ordering matches consumers");
    Check(frame.draws[1].vertices[1].position == std::array<float, 4>{{1, 0, 0, 1}},
        "scalar frame owns list geometry after sealing");
    Begin(recorder, 2);
    Check(recorder.SubmitScalar(scalar(Op::TexCoord, {}, kTextureUnits)) == Status::InvalidValue,
        "invalid scalar poisons frame");
    Check(recorder.SubmitScalar(scalar(Op::Color, {{0, 1, 0, 1}})) == Status::InvalidValue &&
        recorder.State().Current().color == std::array<float, 4>{{1, 1, 1, 1}},
        "later scalar command preserves first error and state");
    CheckFailedSeal(recorder, Status::InvalidValue);
    recorder.Abort();
    Begin(recorder, 3);
    {
        ScopedFault fault(CaptureAllocationSite::EventGrowthAfterDraw);
        Check(recorder.SubmitScalar(scalar(Op::Begin)) == Status::Ok &&
            recorder.SubmitScalar(scalar(Op::Vertex)) == Status::Ok, "scalar allocation failure setup");
        Check(recorder.SubmitScalar(scalar(Op::End)) == Status::LimitExceeded && fault.Hits() == 1,
            "scalar event allocation failure is converted to sticky limit error");
    }
    CheckFailedSeal(recorder, Status::LimitExceeded);
    recorder.Abort();
}

// IgnoreCall drops whole rejected calls but still fails frames whose capture state is inconsistent.
void RejectionPolicies() {
    Command fog = Make(Op::FogDensity);
    fog.values[0] = std::numeric_limits<double>::infinity();
    FrameRecorder latched;
    Begin(latched);
    Check(latched.Submit(fog) == Status::InvalidValue, "nonfinite fog density rejected");
    CheckFailedSeal(latched, Status::InvalidValue);

    FrameLimits limits;
    limits.capture.drawPackets = 1;
    FrameRecorder ignoring(limits, TextureCapture::AllBindings, RejectionPolicy::IgnoreCall);
    Begin(ignoring);
    Check(ignoring.Submit(fog) == Status::InvalidValue && ignoring.CaptureStatus() == Status::Ok &&
        ignoring.State().raster.fogDensity == 1 && ignoring.RejectedCalls() == 1,
        "ignored fog density left state and frame intact");
    Command offset = Make(Op::PolygonOffset);
    offset.values[0] = std::numeric_limits<double>::quiet_NaN();
    Check(ignoring.Submit(offset) == Status::InvalidValue && ignoring.CaptureStatus() == Status::Ok,
        "nonfinite polygon offset ignored");
    Command water = Make(Op::WaterWarp, 1);
    water.values[0] = std::numeric_limits<double>::infinity();
    Check(ignoring.Submit(water) == Status::InvalidValue && ignoring.CaptureStatus() == Status::Ok &&
        !ignoring.State().raster.waterWarp, "nonfinite water phase ignored");
    const Command unknownFogGrid = Make(Op::FogGrid, static_cast<std::uint32_t>(FogGrid::Sky) + 1);
    Check(ignoring.Submit(unknownFogGrid) == Status::InvalidValue && ignoring.CaptureStatus() == Status::Ok &&
        ignoring.State().raster.fogGrid == FogGrid::None, "unknown fog grid ignored");
    const Command unknownSmoothColor = Make(Op::SmoothColor,
        static_cast<std::uint32_t>(SmoothColor::NoiseAndLight) + 1);
    Check(ignoring.Submit(unknownSmoothColor) == Status::InvalidValue && ignoring.CaptureStatus() == Status::Ok &&
        ignoring.State().raster.smoothColor == SmoothColor::Off, "unknown smooth color ignored");
    const Command unknownSceneAlpha = Make(Op::SceneAlpha, static_cast<std::uint32_t>(SceneAlpha::Smoke) + 1);
    Check(ignoring.Submit(unknownSceneAlpha) == Status::InvalidValue && ignoring.CaptureStatus() == Status::Ok &&
        ignoring.State().raster.sceneAlpha == SceneAlpha::Usual, "unknown scene alpha ignored");
    Check(ignoring.Submit(Make(Op::End)) == Status::InvalidOperation && ignoring.CaptureStatus() == Status::Ok,
        "end without begin ignored");
    Check(!ignoring.NearCapacity(kTriangleVertices), "empty frame has capacity");
    Send(ignoring, Geometry());
    Check(ignoring.NearCapacity(kTriangleVertices), "full packet quota reported before the next draw");
    Check(ignoring.Submit(Geometry()) == Status::LimitExceeded && ignoring.CaptureStatus() == Status::Ok,
        "atomic quota rejection drops only that draw");
    Send(ignoring, Make(Op::Begin, static_cast<std::uint32_t>(Primitive::Triangles)));
    Command vertex = Make(Op::Vertex);
    Send(ignoring, vertex);
    Check(ignoring.Submit(Make(Op::End)) == Status::LimitExceeded && ignoring.CaptureStatus() == Status::LimitExceeded,
        "end leaving its primitive open still fails the frame");
    CheckFailedSeal(ignoring, Status::LimitExceeded);
    ignoring.Abort();
}

int main(int argc, char** argv) {
    Check(argc == 2, "one frame case required");
    const std::string name = argv[1];
    if (name == "scalar-commands") {
        ScalarFrames();
    } else if (name == "quad-batches") {
        QuadBatches();
        QuadTextureVersions();
        SampledTextureSnapshots();
        QuadExactState();
        QuadFogGrid();
        QuadSmoothColor();
        QuadSceneAlpha();
    } else if (name == "order") {
        Order();
    } else if (name == "owned") {
        Owned();
        ImmediateTextureInput();
    } else if (name == "boundaries") {
        Boundaries();
        RecycleFrameStorage();
    } else if (name == "limits") {
        Limits();
    } else if (name == "abort") {
        Abort();
    } else if (name == "persistent") {
        Persistent();
    } else if (name == "allocation-failure") {
        AllocationFailure();
    } else if (name == "rejection-policies") {
        RejectionPolicies();
    } else {
        Check(false, "unknown frame case");
    }
    std::printf("PASS frame-%s\n", name.c_str());
    return EXIT_SUCCESS;
}
