#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "map/navgraph.h"
#include "map/ways.h"
#include "message_parser.h"
#include "snapshot_file.h"
#include "vec3.h"

namespace cse::botbrain {
class World;
}

namespace cse::botbrain::demo {

// What a player did that takes much longer over the graph.
enum class WayKind : std::uint8_t {
    Move,       // walked, fell or jumped
    Ladder,     // was on a ladder
    Ground,     // stood on ground the graph does not have
    Fall,       // fell so far that it hurt
    Through,    // went where the map has a brush: a broken window, a moved crate
    Assisted,   // rose higher or flew longer than one player jumps
};

constexpr int WayKindCount = 6;

enum class WayVerdict : std::uint8_t {
    Learned,    // one of the ways
    Covered,    // another learned way made it needless
    Refused,    // the simulated player does not make it every time
    Full,       // there are as many ways as a file holds
    Reported,   // no kind that can be learned, or made by too few people
};

constexpr int WayVerdictCount = 5;

// "move", "ladder", "ground", "fall", "through" or "assisted".
const char *KindName(WayKind kind);
// "learned", "covered", "refused", "full" or "reported".
const char *VerdictName(WayVerdict verdict);

// A place where people make a move that takes much longer over the graph.
struct WayFinding {
    WayKind kind = WayKind::Move;
    WayVerdict verdict = WayVerdict::Reported;
    std::uint32_t people = 0;       // distinct pairs of recording and player
    std::uint32_t recordings = 0;
    std::uint32_t moves = 0;
    Vec3 from;                      // the first move's ends, feet positions
    Vec3 to;
    float seconds = 0.0f;           // median time people took
    float graphSeconds = 0.0f;      // median time over the graph; infinite without a way
};

struct WayAuditStats {
    std::uint32_t recordings = 0;
    std::uint64_t samples = 0;
    // Of those, on ground the graph does not have.
    std::uint64_t groundless = 0;
    // Moves off the graph's ground and back, and those much slower over it.
    std::uint64_t moves = 0;
    std::uint64_t slower = 0;
};

// How many recorded moves went the way of one the audited navigation has.
struct WayUse {
    std::uint64_t moves = 0;
    // Of those, by somebody slower than a run at some time just before.
    std::uint64_t stopped = 0;
};

// Finds the moves that people make on a map and that take much longer over the
// navigation generated for it, and learns those a simulated player repeats.
class WayAudit {
public:
    // Audits world's navigation, with the learned ways it has. World needs map
    // data and must outlive the audit.
    explicit WayAudit(const World &world);
    WayAudit(const WayAudit &) = delete;
    WayAudit &operator=(const WayAudit &) = delete;

    // Adds one recording. False, with error set and nothing counted, when it is
    // damaged or not of exactly this world's map.
    bool Add(SnapshotReader &reader, std::string &error);

    // Groups and judges what was added; call once. ways are those learned, the
    // ones most people use first.
    void Finish(std::vector<WayFinding> &findings, std::vector<NavWay> &ways);

    const WayAuditStats &Stats() const {
        return m_stats;
    }

    // For each of the learned ways of world's navigation, in their order.
    const std::vector<WayUse> &Uses() const {
        return m_uses;
    }

private:
    // A move that is much slower over the graph.
    struct Move {
        Vec3 from;
        Vec3 to;
        float seconds = 0.0f;
        float graphSeconds = 0.0f;
        std::uint32_t recording = 0;
        std::uint8_t player = 0;
        WayKind kind = WayKind::Move;
    };

    // Where a player last stood on the graph's ground, and what it did since.
    struct Track {
        bool known = false;
        float time = 0.0f;
        Vec3 origin;
        // When it was last slower than a run on the ground.
        float slowAt = 0.0f;
        bool anchored = false;
        Vec3 anchor;
        float anchoredAt = 0.0f;
        bool stopped = false;
        bool left = false;
        bool flew = false;
        bool climbed = false;
        bool offGraph = false;
        bool inSolid = false;
        float highest = 0.0f;
    };

    // What one recording holds, added to the rest once all of it was read.
    struct Batch {
        WayAuditStats stats;
        std::vector<WayUse> uses;
        std::vector<Move> moves;
    };

    // A group of moves with about the same ends.
    struct Place {
        std::vector<std::size_t> moves;
        WayFinding finding;
    };

    void AddSample(const bb_player_state &player, float time, Track &track, Batch &batch) const;
    void EndMove(const Track &track, const Vec3 &feet, float time, int player, Batch &batch) const;
    static WayKind KindOf(const Track &track, const Vec3 &feet, float seconds);
    // The quickest way over the graph from one place to another, in seconds, with
    // breakables whole or, where that is much slower than recorded, gone.
    float GraphSeconds(const Vec3 &from, const Vec3 &to, float recorded) const;
    std::vector<Place> FindPlaces() const;
    // How much longer the graph's way takes than the first moves of a place, in
    // the median.
    float MedianSaved(const Place &place) const;
    WayVerdict Judge(const Place &place, std::vector<NavWay> &ways);

    const World &m_world;
    NavGraph m_graph;
    NavAbility m_ability;
    // With every breakable gone.
    NavBrushes m_goneBrushes;
    NavQuery m_broken;
    WayAuditStats m_stats;
    std::vector<WayUse> m_uses;
    std::vector<Move> m_moves;
};

} // namespace cse::botbrain::demo
