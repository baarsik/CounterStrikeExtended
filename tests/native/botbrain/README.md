# Bot brain interface and demo reading

The fixture compiles the [bot brain library](../../../docs/bot-brain.md) sources
listed in `cmake/targets/botbrain/Sources.cmake`, with no engine or GameDLL code.
It checks world and bot lifetimes, rejection of null and unsupported arguments,
that pass-through returns the fallback command field for field, and that
malformed snapshots and non-finite commands fail without changing the caller's
command. `c_header_check.c` compiles the public header as C99. `map_tests` builds a
synthetic BSP (a room with a pillar, a glass wall brush entity and two
visibility leaves) and checks loading, rejection of malformed and cyclic node
graphs, shared clip subtrees, hull traces against the engine's distances, sight
lines and potential visibility. It also writes a version 5 navigation mesh and
checks area lookup, one-way routes, ladder links and malformed files. For the
generated navigation it checks clear spans, the movement simulation (running
speed, jump height, stamina, ducking in the air, walls), which links a player
can take under other gravity and speeds, the graph and a path around the
pillar pulled tight, and a simulated player led by a route onto a box it
steps, jumps and crouch jumps onto, and not onto one too high.

`nav_bench <maps dir> <map>...` is not a test: it generates navigation for
real maps (`<map>.bsp` with ZBot's `<map>.nav`) and reports build time,
links, coverage against ZBot's mesh and paths between the goals.

`demo_container_tests` walks a synthetic demo holding every frame type, checks
that malformed demos are rejected, and round-trips a snapshot file through a
scratch directory. `demo_parser_tests` checks bit reading, delta descriptions
and decoding, weapon model mapping, and parses synthetic server messages
(serverinfo, delta descriptions, user messages, resources, full and delta
packet entities) into snapshots, and pairs snapshots with the recorder's
previous and response commands by client frame. `features_tests` checks the feature layout and names,
rate bins, action and command conversion, half rounding, the observer on the
synthetic room (rays, routes, visibility, memory, gaps), and exports training
samples from a synthetic snapshot file. It builds a threat map from that file,
round-trips threat files and checks that mismatched ones are refused, and
checks the threat features and the threat place nearest the crosshair. It
also loads a constant model,
checks that malformed and mismatched models are refused, and runs a learned
bot through the C interface. The synthetic map and navigation
builders live in `map_fixture.h`. Real demos are not part of the fixture; check
them with `tools/demo2snap` as described in the library documentation.

Release and Debug profiles are explicit; optional ASan/UBSan uses
`CSE_ENABLE_SANITIZERS=ON` with Clang or GCC. The GameDLL adapter and its
ReGameDLL hooks are not covered here.
