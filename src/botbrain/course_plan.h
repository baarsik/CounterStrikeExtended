#pragma once

#include <array>
#include <cstddef>

namespace cse::botbrain {

// How a coordinator weighs a region by where a bot went of late, as some models of version 2 have it
// (Coordinator::PlanByCourse). The numbers in their order: the weight of the coordinator's own logit; what is
// added to it for a bot that stood; for the region a bot is in, and for that one when it stood; then for each
// part of its way that may have led to a region, from all of it away from there to all of it there.
constexpr std::size_t CourseParts = 11;
constexpr std::size_t CoursePlanSize = 4 + CourseParts;
using CoursePlan = std::array<float, CoursePlanSize>;

} // namespace cse::botbrain
