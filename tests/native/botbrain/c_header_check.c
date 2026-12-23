#include "botbrain/botbrain.h"

int botbrain_c_header_check(void) {
    bb_command command = { { 0.0f, 0.0f, 0.0f }, 0.0f, 0.0f, 0.0f, 0u, 0u, 0u };
    bb_brush_state brush = { 1u, BB_BRUSH_GONE | BB_BRUSH_BREAKABLE, 0.0f, { 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 0.0f } };
    bb_push push = { 0.0f, 250.0f, BB_OBSTACLE_MAP };
    bb_block block = { { 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 0.0f }, 0u, 0.0f };
    uint32_t model = 0;
    bb_route_result route;
    route.flags = BB_ROUTE_LOOK | BB_ROUTE_BREAK | BB_ROUTE_KNIFE | BB_ROUTE_WAIT | BB_ROUTE_WALK;
    route.look = brush.origin;
    if (bb_world_brushes(0, &model, 1u) != 0u || bb_world_set_brushes(0, &brush, 1u) != BB_INVALID_ARGUMENT) {
        return (int)route.flags + (int)BB_ROUTE_CAUSE_WAITED + (int)route.look.x;
    }

    if (bb_route_push(0, 0, &push, 0.0f, &block) != 0 || push.speed * BB_PUSH_STUCK_SHARE <= 0.0f) {
        return (int)BB_MOVEMENT_SHARES_BLOCKS + (int)BB_OBSTACLE_MOVING + (int)block.strikes;
    }

    if (bb_world_set_players(0, 0, 0u, 0.0f) != BB_INVALID_ARGUMENT) {
        return (int)BB_MOVEMENT_LADDER_TURNS + (int)BB_ROUTE_CAUSE_TURNED_BACK + (int)BB_ROUTE_CAUSE_JUMPED_OFF;
    }

    bb_world_desc desc = { "map", 0, 0u, 0, 0u, 0, 0u, 0, 0u };
    if (bb_world_ways(0) != 0 || desc.ways_data != 0 || desc.ways_size != 0u) {
        return (int)BB_MOVEMENT_WAYS;
    }

    if (BB_BUTTON_USE == 0u || BB_ROUTE_RIDE == BB_ROUTE_WAIT) {
        return (int)BB_MOVEMENT_RIDES;
    }

    return (int)command.msec + (int)BB_OK;
}
