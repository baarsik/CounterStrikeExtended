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

// The numbers for bots whose model brings none. They were fitted to where the players of 219 recordings went next;
// on recordings of others the log loss of that fell from 1.75 to 1.59.
constexpr CoursePlan PeoplesCoursePlan = { 0.60445684f, -0.7537303f, 0.5154935f, 0.7537303f, -1.324661f, -1.3216535f,
    -1.1581259f, -0.92118055f, -0.8654531f, -0.36312f, -0.7302595f, -0.32824662f, -0.06043573f, 0.16084246f,
    0.58377314f };

} // namespace cse::botbrain
