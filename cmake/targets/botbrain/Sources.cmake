# Authoritative CMake build definition; edit this file directly.
# Native fixtures include this list to compile the same library sources.
set(CSE_BOTBRAIN_SOURCES
  "${CSE_SDK_DIR}/botbrain/bot.cpp"
  "${CSE_SDK_DIR}/botbrain/botbrain.cpp"
  "${CSE_SDK_DIR}/botbrain/features.cpp"
  "${CSE_SDK_DIR}/botbrain/hand.cpp"
  "${CSE_SDK_DIR}/botbrain/held_keys.cpp"
  "${CSE_SDK_DIR}/botbrain/intent.cpp"
  "${CSE_SDK_DIR}/botbrain/lookcost.cpp"
  "${CSE_SDK_DIR}/botbrain/lookout.cpp"
  "${CSE_SDK_DIR}/botbrain/map/blocks.cpp"
  "${CSE_SDK_DIR}/botbrain/map/brushes.cpp"
  "${CSE_SDK_DIR}/botbrain/map/bsp.cpp"
  "${CSE_SDK_DIR}/botbrain/map/gaps.cpp"
  "${CSE_SDK_DIR}/botbrain/map/hops.cpp"
  "${CSE_SDK_DIR}/botbrain/map/ladders.cpp"
  "${CSE_SDK_DIR}/botbrain/map/nav.cpp"
  "${CSE_SDK_DIR}/botbrain/map/movement.cpp"
  "${CSE_SDK_DIR}/botbrain/map/movers.cpp"
  "${CSE_SDK_DIR}/botbrain/map/navgraph.cpp"
  "${CSE_SDK_DIR}/botbrain/map/route.cpp"
  "${CSE_SDK_DIR}/botbrain/map/ways.cpp"
  "${CSE_SDK_DIR}/botbrain/model.cpp"
  "${CSE_SDK_DIR}/botbrain/nade_places.cpp"
  "${CSE_SDK_DIR}/botbrain/places.cpp"
  "${CSE_SDK_DIR}/botbrain/play_record.cpp"
  "${CSE_SDK_DIR}/botbrain/presence.cpp"
  "${CSE_SDK_DIR}/botbrain/rollout.cpp"
  "${CSE_SDK_DIR}/botbrain/scaled_network.cpp"
  "${CSE_SDK_DIR}/botbrain/sights.cpp"
  "${CSE_SDK_DIR}/botbrain/smoke.cpp"
  "${CSE_SDK_DIR}/botbrain/stops.cpp"
  "${CSE_SDK_DIR}/botbrain/team.cpp"
  "${CSE_SDK_DIR}/botbrain/threats.cpp"
  "${CSE_SDK_DIR}/botbrain/turn_network.cpp"
  "${CSE_SDK_DIR}/botbrain/world.cpp"
)
set(CSE_BOTBRAIN_INCLUDE_DIR "${CSE_SDK_DIR}/botbrain/include")
# Library-internal headers ("map/bsp.h", "vec3.h"), for the library and its fixtures.
set(CSE_BOTBRAIN_PRIVATE_INCLUDE_DIR "${CSE_SDK_DIR}/botbrain")

# Demo reading and training export for offline tools only; never linked into
# cs_server. They build on CSE_BOTBRAIN_SOURCES and include
# "common/legacy_demo_records.h" relative to CSE_SDK_DIR.
set(CSE_BOTBRAIN_DEMO_SOURCES
  "${CSE_SDK_DIR}/botbrain/demo/bit_reader.cpp"
  "${CSE_SDK_DIR}/botbrain/demo/delta.cpp"
  "${CSE_SDK_DIR}/botbrain/demo/demo_file.cpp"
  "${CSE_SDK_DIR}/botbrain/demo/grenade_set.cpp"
  "${CSE_SDK_DIR}/botbrain/demo/map_files.cpp"
  "${CSE_SDK_DIR}/botbrain/demo/message_parser.cpp"
  "${CSE_SDK_DIR}/botbrain/demo/nade_places_builder.cpp"
  "${CSE_SDK_DIR}/botbrain/demo/output_check.cpp"
  "${CSE_SDK_DIR}/botbrain/demo/play_set.cpp"
  "${CSE_SDK_DIR}/botbrain/demo/presence_builder.cpp"
  "${CSE_SDK_DIR}/botbrain/demo/replay.cpp"
  "${CSE_SDK_DIR}/botbrain/demo/snapshot_builder.cpp"
  "${CSE_SDK_DIR}/botbrain/demo/snapshot_file.cpp"
  "${CSE_SDK_DIR}/botbrain/demo/team_set.cpp"
  "${CSE_SDK_DIR}/botbrain/demo/threat_builder.cpp"
  "${CSE_SDK_DIR}/botbrain/demo/training_set.cpp"
  "${CSE_SDK_DIR}/botbrain/demo/way_audit.cpp"
)
