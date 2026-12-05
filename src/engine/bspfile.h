#pragma once

#include "const.h"
#include "mathlib.h"
#include "../utils/common/bspfile.h"

// The engine accepts twice the stock visible-leaf limit (ValveSoftware/halflife#12). The BSP format and
// network protocol are unchanged; stock engines and the bundled compile tools keep the 8192 limit.
// HLTV mirrors this value as BSPModel::MaximumVisibleLeaves.
#undef MAX_MAP_LEAFS
#define MAX_MAP_LEAFS 16384

#include <cstddef>

#define Q1BSP_VERSION 29
