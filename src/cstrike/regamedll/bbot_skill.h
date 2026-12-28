#pragma once

// How good a bbot is at each difficulty: the settings' skill lines, for example
// "reaction 0.30 settle 0.30 preaim 0.25 vary 0.2", and what a single bot makes of
// them. No engine headers; the caller knows the settings and the bots.

#include <array>
#include <cstdint>
#include <optional>
#include <string>

#include <botbrain/botbrain.h>

namespace cse::bbot {

// Easy, normal, hard and expert. Every level below may be out of range and is then the
// nearest one.
constexpr int LevelCount = 4;

struct SkillLine {
    float reaction;    // seconds before a newly seen enemy exists for the bot, 0 to 1
    float settle;      // seconds in which it brings its crosshair onto an enemy, 0.1 to 1
    float preaim;      // how much it holds its crosshair where enemies show up, 0 to 1 (as today)
    float vary;        // how far single bots differ from these values, 0 to 0.5
};

SkillLine BuiltInSkill(int level);

// The same as a skill line, the default text of the level's setting.
std::string BuiltInText(int level);

// Reads a level's line: the words above in any order, each with a number of digits and
// a point, whatever the locale. A word left out, or no text at all, keeps its built-in
// value. False when anything in it is wrong: line is then the whole built-in one, and
// error says why in a few plain letters, without the name of the setting.
bool ParseSkillLine(const char *text, int level, SkillLine &line, std::string &error);

// Where a bot stands between the least and the most that vary allows, each -1 to 1.
struct SkillFactors {
    float reaction;
    float settle;
    float preaim;
};

// The same for a seed on every platform. Seeds in a row make bots that differ.
SkillFactors DrawFactors(std::uint32_t seed);

// The skill of a bot with these factors under a valid line, always one the library takes.
bb_skill SkillOf(const SkillLine &line, const SkillFactors &factors);

// The level of a team's bots: difficulty, or for terrorists the whole number in
// difficultyT when there is one.
int LevelFor(bool terrorist, int difficulty, const char *difficultyT);

// Keeps a wrong line from being told again at every spawn.
class SkillReports {
public:
    // Whether the level's line is another than at the last call. Ask for good lines
    // too, so that one put right and broken again is told again.
    bool Fresh(int level, const std::string &line);

private:
    std::array<std::optional<std::string>, LevelCount> m_last;
};

} // namespace cse::bbot
