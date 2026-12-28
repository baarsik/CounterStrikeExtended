#include "training_set.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

#include "half.h"
#include "play_record.h"
#include "world.h"

namespace cse::botbrain::demo {

namespace {

constexpr char TrainingMagic[8] = { 'B', 'B', 'T', 'R', 'A', 'I', 'N', '\0' };
constexpr std::size_t FlushThresholdBytes = 1 << 20;
// In a window longer than this a whole decision passed that no frame shows. What
// was done in it would be told as one decision, so it gets no label.
constexpr float MaxWindowSeconds = 2.0f * DecisionSeconds;
// The shortest window that a frame ahead of its time may leave.
constexpr float MinEarlyWindowSeconds = 0.5f * DecisionSeconds;
// Command times are 32-bit seconds: an hour into a demo they are a quarter of a
// millisecond apart.
constexpr float ClockSlackSeconds = 0.0005f;
// View rates beyond this are server-set view changes, not a player turning.
constexpr float MaxLabelRate = 5000.0f;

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

void PutF32(std::vector<std::uint8_t> &out, float value) {
    std::uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    PutU32(out, bits);
}

std::uint32_t GetU32(const std::uint8_t *bytes) {
    return static_cast<std::uint32_t>(bytes[0]) | static_cast<std::uint32_t>(bytes[1]) << 8
        | static_cast<std::uint32_t>(bytes[2]) << 16 | static_cast<std::uint32_t>(bytes[3]) << 24;
}

float GetF32(const std::uint8_t *bytes) {
    const std::uint32_t bits = GetU32(bytes);
    float value = 0.0f;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

bool Usable(const SnapshotFrame &frame) {
    const bb_snapshot &snapshot = frame.snapshot;
    if (snapshot.self >= frame.players.size() || !frame.commands.previous.known) {
        return false;
    }

    for (const bb_player_state &player : frame.players) {
        if (!std::isfinite(player.origin.x) || !std::isfinite(player.origin.y) || !std::isfinite(player.origin.z)) {
            return false;
        }
    }

    const bb_player_state &self = frame.players[snapshot.self];
    return (self.flags & BB_PLAYER_ALIVE) != 0 && (self.team == BB_TEAM_TERRORIST || self.team == BB_TEAM_CT);
}

// What the recorder did at one frame, for the intents of earlier decisions.
struct Moment {
    int stretch = -1;   // usable frames without a break between them; -1 when unusable
    float time = 0.0f;  // server time
    float commandTime = 0.0f;
    Vec3 feet;
};

// Reads every frame once for the moments.
bool ReadMoments(SnapshotReader &reader, std::vector<Moment> &moments, std::string &error) {
    moments.clear();
    SnapshotFrame frame;
    int stretch = -1;
    bool inStretch = false;
    float lastCommandTime = 0.0f;
    float lastServerTime = 0.0f;
    Vec3 lastOrigin;
    while (reader.Next(frame, error)) {
        Moment moment;
        if (!Usable(frame)) {
            inStretch = false;
            moments.push_back(moment);
            continue;
        }

        const bb_player_state &self = frame.players[frame.snapshot.self];
        const float commandTime = frame.commands.previous.demoTime;
        const float serverTime = frame.snapshot.time;
        const Vec3 origin = ToVec3(self.origin);
        if (!inStretch || Breaks(commandTime, lastCommandTime, serverTime, lastServerTime, origin, lastOrigin)) {
            stretch++;
            inStretch = true;
        }

        lastCommandTime = commandTime;
        lastServerTime = serverTime;
        lastOrigin = origin;
        moment.stretch = stretch;
        moment.time = serverTime;
        moment.commandTime = commandTime;
        moment.feet = FeetPosition(self);
        moments.push_back(moment);
    }

    return error.empty();
}

// The intent a decision at moments[index] acted on: where the recorder stood
// BB_INTENT_GOAL_SECONDS later, or where its stretch ends, at its death or a
// break, if that is sooner.
bb_intent IntentAt(const std::vector<Moment> &moments, std::size_t index) {
    constexpr float GoalSeconds = BB_INTENT_GOAL_SECONDS;
    bb_intent intent {};
    const Moment &now = moments[index];
    if (now.stretch < 0) {
        return intent;
    }

    std::size_t last = index;
    while (last + 1 < moments.size() && moments[last + 1].stretch == now.stretch
        && moments[last + 1].time <= now.time + GoalSeconds) {
        last++;
    }

    intent.flags = BB_INTENT_GOAL;
    intent.goal = ToBbVec3(moments[last].feet);
    return intent;
}

// When the next command after moments[index] was made, or its own time when its
// stretch has none.
float NextCommandTime(const std::vector<Moment> &moments, std::size_t index) {
    const Moment &now = moments[index];
    for (std::size_t next = index + 1; next < moments.size() && moments[next].stretch == now.stretch; next++) {
        if (moments[next].commandTime > now.commandTime) {
            return moments[next].commandTime;
        }
    }

    return now.commandTime;
}

// Says which frames of an episode are decisions: those nearest to the ticks of
// a clock that runs on by DecisionSeconds, as a live bot's does. Waiting a whole
// step from the last decision, with packets 10 ms apart, made each .04 s long,
// and a bot that decides 32 times a second changed its keys 1.3 to 1.4 times as
// often as the people it learned from.
class DecisionClock {
public:
    void Start(float time) {
        m_last = time;
        m_due = time + DecisionSeconds;
    }

    // next is when the command after the one at time was made, or time if there
    // is none.
    bool Due(float time, float next) const {
        const float early = m_due - time;
        if (early <= ClockSlackSeconds) {
            return true;
        }

        return early <= next - m_due + ClockSlackSeconds && time - m_last >= MinEarlyWindowSeconds;
    }

    void Decide(float time) {
        // Decisions that no frame shows are not made up for: the clock starts
        // again.
        const float next = m_due + DecisionSeconds;
        m_due = next <= time + ClockSlackSeconds ? time + DecisionSeconds : next;
        m_last = time;
    }

private:
    float m_last = 0.0f;
    float m_due = 0.0f;   // the next tick
};

// Tells each decision the keys to hold. A key goes down or up somewhere between
// two decisions; the change belongs to the nearer of them. Told by the decision
// before, as it was once, shots came .0225 s before the turn that aimed them.
class HeldKeys {
public:
    // The command an episode begins with.
    void Start(const bb_command &command, float time) {
        m_commands.clear();
        m_held = command;
        m_told = ActionButtonsOf(command);
        m_lastTime = time;
    }

    // Every later command, in order; one passed again is left out.
    void Add(const bb_command &command, float time) {
        if (time <= m_lastTime) {
            return;
        }

        // What changed since the command before changed halfway, for all we know.
        m_commands.push_back({ 0.5f * (m_lastTime + time), command });
        m_lastTime = time;
    }

    // Ends the window from start to end. Changes after its middle wait for the
    // next one. A window that is a single command long shows a change at its
    // very middle, and that goes to its start: told at the end, the decision to
    // fire could follow the shot. moves takes the movement keys held at the
    // middle; returns the buttons. A press or a pause that is over before the
    // middle still counts, for a jump or a second shot may be one command long.
    std::uint8_t EndWindow(float start, float end, bb_command &moves) {
        const float middle = 0.5f * (start + end) + ClockSlackSeconds;
        std::uint8_t changed = static_cast<std::uint8_t>(ActionButtonsOf(m_held) ^ m_told);
        std::size_t passed = 0;
        for (; passed < m_commands.size() && m_commands[passed].changed <= middle; passed++) {
            m_held = m_commands[passed].command;
            changed = static_cast<std::uint8_t>(changed | (ActionButtonsOf(m_held) ^ m_told));
        }

        m_commands.erase(m_commands.begin(), m_commands.begin() + static_cast<std::ptrdiff_t>(passed));
        moves.forward_move = m_held.forward_move;
        moves.side_move = m_held.side_move;
        m_told = static_cast<std::uint8_t>(m_told ^ changed);
        return m_told;
    }

private:
    struct Command {
        float changed = 0.0f;   // when it began to differ from the one before
        bb_command command {};
    };

    std::vector<Command> m_commands;
    bb_command m_held {};       // the last command before those waiting
    std::uint8_t m_told = 0;    // buttons of the last decision
    float m_lastTime = 0.0f;
};

} // namespace

void SeenPlayers::Apply(SnapshotFrame &frame) {
    if (m_interpSeconds <= 0.0f) {
        return;
    }

    const float time = frame.snapshot.time;
    std::array<bool, MaxPlayers + 1> present {};
    for (std::size_t index = 0; index < frame.players.size(); index++) {
        bb_player_state &player = frame.players[index];
        if (index == frame.snapshot.self || player.entity_index < 1 || player.entity_index > MaxPlayers) {
            continue;
        }

        const auto slot = static_cast<std::size_t>(player.entity_index);
        std::vector<Position> &history = m_history[slot];
        present[slot] = true;
        // A packet with the same time replaces the last; time going back
        // starts over.
        if (!history.empty() && history.back().time > time) {
            history.clear();
        }

        if (!history.empty() && history.back().time == time) {
            history.back().origin = ToVec3(player.origin);
        } else {
            history.push_back({ time, ToVec3(player.origin) });
        }

        const float target = time - m_interpSeconds;
        std::size_t dropped = 0;
        while (history.size() - dropped >= 2 && history[dropped + 1].time <= target) {
            dropped++;
        }

        history.erase(history.begin(), history.begin() + static_cast<std::ptrdiff_t>(dropped));

        // A player seen for less than the delay is drawn where first seen;
        // one that jumped between packets is drawn after the jump.
        Vec3 seen = history.front().origin;
        if (history.size() >= 2 && history[0].time <= target) {
            const Position &from = history[0];
            const Position &to = history[1];
            const float span = to.time - from.time;
            if (Length(to.origin - from.origin) > MaxTravelSpeed * span + TeleportMargin) {
                seen = to.origin;
            } else {
                seen = from.origin + (to.origin - from.origin) * ((target - from.time) / span);
            }
        }

        player.origin = { seen.x, seen.y, seen.z };
    }

    for (std::size_t slot = 0; slot < m_history.size(); slot++) {
        if (!present[slot]) {
            m_history[slot].clear();
        }
    }
}

TrainingWriter::~TrainingWriter() {
    if (m_file != nullptr) {
        std::fclose(m_file);
    }
}

bool TrainingWriter::Open(const std::string &path, const std::string &mapName, std::string &error) {
    m_file = std::fopen(path.c_str(), "wb");
    if (m_file == nullptr) {
        error = "cannot create " + path;
        return false;
    }

    m_buffer.clear();
    m_buffer.insert(m_buffer.end(), TrainingMagic, TrainingMagic + sizeof(TrainingMagic));
    PutU32(m_buffer, TrainingFileVersion);
    PutU32(m_buffer, static_cast<std::uint32_t>(TrainingHeaderBytes));
    PutU32(m_buffer, FeatureVersion);
    PutU32(m_buffer, static_cast<std::uint32_t>(FeatureCount));
    PutU32(m_buffer, static_cast<std::uint32_t>(TrainingSampleBytes));
    PutU32(m_buffer, static_cast<std::uint32_t>(RateBinCount));
    PutU32(m_buffer, static_cast<std::uint32_t>(RateBinEdgeCount));
    PutF32(m_buffer, DecisionSeconds);
    PutF32(m_buffer, MaxRate);
    PutU32(m_buffer, static_cast<std::uint32_t>(ActionButtonCount));
    const std::size_t nameLength = std::min(mapName.size(), TrainingMapNameBytes - 1);
    m_buffer.insert(m_buffer.end(), mapName.begin(), mapName.begin() + static_cast<std::ptrdiff_t>(nameLength));
    m_buffer.insert(m_buffer.end(), TrainingMapNameBytes - nameLength, 0);
    for (float edge : RateBinEdges) {
        PutF32(m_buffer, edge);
    }

    // Where the previous decision sits, for trainers that withhold it.
    PutU32(m_buffer, static_cast<std::uint32_t>(PreviousActionOffset));
    PutU32(m_buffer, static_cast<std::uint32_t>(PreviousActionFeatures));
    if (m_buffer.size() > TrainingHeaderBytes) {
        error = "internal error: training file header is too large";
        return false;
    }

    m_buffer.resize(TrainingHeaderBytes, 0);
    return Flush(error);
}

bool TrainingWriter::Write(const TrainingSample &sample, std::string &error) {
    if (m_file == nullptr) {
        error = "training file is not open";
        return false;
    }

    const std::size_t start = m_buffer.size();
    for (float value : sample.features) {
        PutU16(m_buffer, FloatToHalf(value));
    }

    const Action &action = sample.action;
    PutU8(m_buffer, static_cast<std::uint8_t>(RateBin(action.yawRate)));
    PutU8(m_buffer, static_cast<std::uint8_t>(RateBin(action.pitchRate)));
    PutU8(m_buffer, static_cast<std::uint8_t>(action.forward));
    PutU8(m_buffer, static_cast<std::uint8_t>(action.side));
    PutU8(m_buffer, static_cast<std::uint8_t>(action.walk ? 1 : 0));
    PutU8(m_buffer, action.buttons);
    PutU16(m_buffer, static_cast<std::uint16_t>(sample.hasPrevious ? TrainingHasPrevious : 0));
    PutF32(m_buffer, action.yawRate);
    PutF32(m_buffer, action.pitchRate);
    PutU32(m_buffer, sample.episode);
    PutF32(m_buffer, sample.time);
    if (m_buffer.size() - start != TrainingSampleBytes) {
        error = "internal error: training sample size changed";
        return false;
    }

    if (m_buffer.size() >= FlushThresholdBytes) {
        return Flush(error);
    }

    return true;
}

bool TrainingWriter::Close(std::string &error) {
    if (m_file == nullptr) {
        return true;
    }

    const bool flushed = Flush(error);
    const bool closed = std::fclose(m_file) == 0;
    m_file = nullptr;
    if (flushed && !closed) {
        error = "cannot finish writing the training file";
    }

    return flushed && closed;
}

bool TrainingWriter::Flush(std::string &error) {
    if (!m_buffer.empty() && std::fwrite(m_buffer.data(), 1, m_buffer.size(), m_file) != m_buffer.size()) {
        error = "cannot write the training file";
        return false;
    }

    m_buffer.clear();
    return true;
}

TrainingReader::~TrainingReader() {
    if (m_file != nullptr) {
        std::fclose(m_file);
    }
}

bool TrainingReader::Open(const std::string &path, std::string &error) {
    // Header field offsets, as TrainingWriter::Open writes them.
    constexpr std::size_t VersionOffset = 8;
    constexpr std::size_t HeaderSizeOffset = 12;
    constexpr std::size_t FeatureVersionOffset = 16;
    constexpr std::size_t FeatureCountOffset = 20;
    constexpr std::size_t SampleSizeOffset = 24;
    constexpr std::size_t MapNameOffset = 48;

    m_file = std::fopen(path.c_str(), "rb");
    std::uint8_t header[TrainingHeaderBytes];
    if (m_file == nullptr || std::fread(header, 1, sizeof(header), m_file) != sizeof(header)
        || std::memcmp(header, TrainingMagic, sizeof(TrainingMagic)) != 0) {
        error = path + ": not a training file";
        return false;
    }

    if (GetU32(header + VersionOffset) != TrainingFileVersion
        || GetU32(header + HeaderSizeOffset) != TrainingHeaderBytes
        || GetU32(header + FeatureVersionOffset) != FeatureVersion
        || GetU32(header + FeatureCountOffset) != static_cast<std::uint32_t>(FeatureCount)
        || GetU32(header + SampleSizeOffset) != TrainingSampleBytes) {
        error = path + ": written for other features or by another version";
        return false;
    }

    const char *name = reinterpret_cast<const char *>(header + MapNameOffset);
    m_mapName.assign(name, std::find(name, name + TrainingMapNameBytes, '\0'));
    m_record.resize(TrainingSampleBytes);
    return true;
}

bool TrainingReader::Next(TrainingSample &sample, std::string &error) {
    error.clear();
    if (m_file == nullptr) {
        error = "training file is not open";
        return false;
    }

    const std::size_t read = std::fread(m_record.data(), 1, m_record.size(), m_file);
    if (read != m_record.size()) {
        if (read != 0 || std::ferror(m_file) != 0) {
            error = "truncated training file";
        }

        return false;
    }

    const std::uint8_t *bytes = m_record.data();
    for (float &value : sample.features) {
        value = HalfToFloat(static_cast<std::uint16_t>(bytes[0] | bytes[1] << 8));
        bytes += sizeof(std::uint16_t);
    }

    // Label layout as TrainingWriter::Write writes it; the bins follow from the rates.
    constexpr std::size_t ForwardOffset = 2;
    constexpr std::size_t SideOffset = 3;
    constexpr std::size_t WalkOffset = 4;
    constexpr std::size_t ButtonsOffset = 5;
    constexpr std::size_t FlagsOffset = 6;
    constexpr std::size_t YawRateOffset = 8;
    constexpr std::size_t PitchRateOffset = 12;
    constexpr std::size_t EpisodeOffset = 16;
    constexpr std::size_t TimeOffset = 20;
    Action &action = sample.action;
    action.forward = bytes[ForwardOffset];
    action.side = bytes[SideOffset];
    action.walk = bytes[WalkOffset] != 0;
    action.buttons = bytes[ButtonsOffset];
    action.yawRate = GetF32(bytes + YawRateOffset);
    action.pitchRate = GetF32(bytes + PitchRateOffset);
    sample.hasPrevious = (bytes[FlagsOffset] & TrainingHasPrevious) != 0;
    sample.episode = GetU32(bytes + EpisodeOffset);
    sample.time = GetF32(bytes + TimeOffset);
    if (action.forward >= MoveClassCount || action.side >= MoveClassCount) {
        error = "malformed training sample";
        return false;
    }

    return true;
}

bool TrainingExporter::Run(SnapshotReader &reader, TrainingWriter &writer, ExportStats &stats, std::string &error) {
    stats = ExportStats();
    std::vector<Moment> moments;
    if (!ReadMoments(reader, moments, error)) {
        return false;
    }

    reader.Rewind();
    Observer observer;
    Action previous;
    bool hasPrevious = false;
    bool inEpisode = false;
    float lastCommandTime = 0.0f;
    float lastServerTime = 0.0f;
    Vec3 lastOrigin;
    // An episode's first window starts from a view the server may replace:
    // after a respawn the client still sends the view it died with.
    bool decidedInEpisode = false;
    bool firstDecision = false;

    // The decision whose window is open: its sample waits for the label.
    bool open = false;
    TrainingSample sample;
    bb_command decisionCommand {};
    float decisionTime = 0.0f;
    DecisionClock clock;
    HeldKeys keys;
    // The reply to the last frame's message. The next frame may hold a later
    // command only.
    RecordedCommand response;

    const auto endEpisode = [&]() {
        if (open) {
            stats.unlabelled++;
        }

        open = false;
        hasPrevious = false;
        inEpisode = false;
        decidedInEpisode = false;
        observer.Reset();
    };

    SeenPlayers seenPlayers(m_interpSeconds);
    SnapshotFrame frame;
    while (reader.Next(frame, error)) {
        stats.frames++;
        seenPlayers.Apply(frame);
        if (!Usable(frame)) {
            endEpisode();
            continue;
        }

        const RecordedCommand &previousCommand = frame.commands.previous;
        const float commandTime = previousCommand.demoTime;
        const float serverTime = frame.snapshot.time;
        const Vec3 origin = ToVec3(frame.players[frame.snapshot.self].origin);
        if (inEpisode && Breaks(commandTime, lastCommandTime, serverTime, lastServerTime, origin, lastOrigin)) {
            endEpisode();
        }

        lastCommandTime = commandTime;
        lastServerTime = serverTime;
        lastOrigin = origin;
        const std::size_t moment = static_cast<std::size_t>(stats.frames - 1);
        if (moment >= moments.size()) {
            error = "the snapshot file changed while it was read";
            return false;
        }

        if (!inEpisode) {
            inEpisode = true;
            stats.episodes++;
            clock.Start(commandTime);
            keys.Start(previousCommand.command, commandTime);
        } else {
            if (response.known && response.demoTime <= commandTime) {
                keys.Add(response.command, response.demoTime);
            }

            keys.Add(previousCommand.command, commandTime);
        }

        response = frame.commands.response;
        if (open) {
            if (!clock.Due(commandTime, NextCommandTime(moments, moment))) {
                continue;
            }

            clock.Decide(commandTime);
            const float seconds = commandTime - decisionTime;
            // The turn is the one made between the two decisions' own commands.
            bb_command windowEnd = previousCommand.command;
            const std::uint8_t windowButtons = keys.EndWindow(decisionTime, commandTime, windowEnd);
            const Action label = ActionBetween(decisionCommand, windowEnd, seconds, windowButtons);
            const bool labelled = !firstDecision && seconds <= MaxWindowSeconds + ClockSlackSeconds
                && std::fabs(label.yawRate) <= MaxLabelRate && std::fabs(label.pitchRate) <= MaxLabelRate;
            open = false;
            if (labelled) {
                sample.action = label;
                if (!writer.Write(sample, error)) {
                    return false;
                }

                stats.samples++;
                previous = label;
                hasPrevious = true;
            } else {
                stats.unlabelled++;
                hasPrevious = false;
            }
        }

        // This frame is a decision, made with what the recorder went on to do.
        frame.snapshot.intent = IntentAt(moments, moment);
        if (!observer.Observe(m_world, frame.snapshot, previous, hasPrevious, sample.features)) {
            endEpisode();
            continue;
        }

        stats.decisions++;
        firstDecision = !decidedInEpisode;
        decidedInEpisode = true;
        sample.hasPrevious = sample.features[PreviousActionOffset] != 0.0f;
        sample.episode = static_cast<std::uint32_t>(stats.episodes - 1);
        sample.time = serverTime;
        decisionCommand = previousCommand.command;
        decisionTime = commandTime;
        open = true;
    }

    if (!error.empty()) {
        return false;
    }

    // The last decision has no complete window.
    if (open) {
        stats.unlabelled++;
    }

    return true;
}

} // namespace cse::botbrain::demo
