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

    bb_known_enemy enemy = { 2, 0, 1, -1.0f, { 0.0f, 0.0f, 0.0f } };
    if (bb_bot_known_enemies(0, &enemy, 1u) != 0u) {
        return enemy.entity_index + enemy.noticed + enemy.pending + (int)enemy.noticed_time;
    }

    bb_smoke cloud = { { 0.0f, 0.0f, 0.0f }, 115.0f };
    if (bb_world_set_smoke(0, &cloud, 1u) != BB_INVALID_ARGUMENT || BB_MAX_SMOKES < 1) {
        return (int)BB_PLAYER_BLIND;
    }

    bb_hostage hostage = { 40, { 0.0f, 0.0f, 0.0f }, 0 };
    if (bb_coordinator_set_hostages(0, &hostage, 1u, &hostage.feet, 1u) != BB_INVALID_ARGUMENT) {
        return (int)BB_MOVEMENT_ESCORTS + (int)BB_HOSTAGE_ROLE_FETCH + BB_MAX_HOSTAGES + BB_MAX_RESCUE_POINTS;
    }

    bb_route_event event = { BB_ROUTE_EVENT_NONE, 0, BB_ROUTE_CAUSE_TIME, { 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 0.0f },
        0.0f, { 0, 0, 0, { 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 0.0f }, 0.0f, BB_LONG_REST, 0.0f }, { 0.0f, 0.0f, 0.0f } };
    route.next = event.at;
    route.next_move = event.attempt.tries;
    if (bb_bot_decisions(0) != 0u || bb_bot_decision_basis(0) != 0u || bb_world_graph_id(0) != 0u) {
        return (int)route.next.x + (int)route.next_move;
    }

    bb_bot_desc bot = { BB_POLICY_LEARNED, 0, 0u, 0.0f, 0.0f, 0, { 0.0f, 0.1f, 1.0f }, 0u, 0, BB_LOOKS_OFF, 0.0f,
        0u, 0u, 0u };
    if (bb_bot_set_skill(0, &bot.skill) != BB_INVALID_ARGUMENT) {
        return (int)(bot.skill.reaction + bot.skill.settle + bot.skill.preaim_cut);
    }

    bb_play_record *record = 0;
    if (bb_play_record_create(0, "play", &record) != BB_INVALID_ARGUMENT
        || bb_play_record_add(record, 0, &command) != BB_INVALID_ARGUMENT) {
        bb_play_record_destroy(record);
    }

    return (int)command.msec + (int)BB_OK;
}
