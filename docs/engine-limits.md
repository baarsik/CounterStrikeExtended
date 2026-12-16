# Engine limits

The runtime raises several engine limits from
[ValveSoftware/halflife#12](https://github.com/ValveSoftware/halflife/issues/12). It raises only
limits that stay off the wire or that the existing protocol already carries, so stock servers and
stock clients keep working with this runtime.

## Raised limits

| Limit | Stock | Here | Defined in | Why no protocol change is needed |
| --- | --- | --- | --- | --- |
| Temporary entities | 500 | 1024 | `MAX_TEMP_ENTITIES`, `src/engine/client.h` | The client creates them; they are never sent. |
| Beams | 128 | 256 | `MAX_BEAMS`, `src/engine/r_part.cpp` | Client-only pool. |
| Visible entities per frame | 512 | 1024 | `MAX_VISEDICTS`, `src/engine/client.h` | Client-only list; it lets the larger temporary-entity pool draw. |
| Translucent draw list | server entity limit | at least visible entities + temporary entities | `MAX_TRANSLUCENT_OBJECTS`, `src/engine/client.h` | Client-only. Overflowing it is a fatal error, so it is sized to hold every visible entity plus muzzle flashes. |
| Client model slots | 512 | 1024 | `MAX_CLIENT_MODELS`, `src/engine/client.h` | Stock `delta.lst` already sends `modelindex` in 10 bits (0–1023). |
| Client model cache | 1024 | 2048 | `MAX_KNOWN_MODELS`, `src/engine/gl_model.h` | Client-only. It leaves room above the 1024 model slots for HUD sprites and temporary-entity models. |
| Studio model vertices per sub-model | 2048 | 32768 | `MAXSTUDIOVERTS`, `src/engine/studio.h` | Vertices are never sent, and servers never read them; only the client renderer sizes arrays by this. 32768 covers every signed 16-bit index a triangle command can use. |
| Visible BSP leaves | 8192 | 16384 | `MAX_MAP_LEAFS`, `src/engine/bspfile.h` | Same BSP format. The server's fat PVS/PAS buffers and HLTV's visibility buffers are sized from it. |

## Engine memory on 64-bit builds

Pointers, `string_t` and many engine structures are twice as wide on Windows x64 and macOS ARM64,
so the same map and model data needs more hunk and zone memory than on Win32. The budgets in
`src/common/NativeEngineMemory.h` scale with pointer width; Win32 keeps the stock values.

| Budget | Win32 | 64-bit | Notes |
| --- | --- | --- | --- |
| Automatic client heap | 128 MiB | 256 MiB | Half of physical RAM, at least 14 MiB, up to this budget. |
| Dedicated server heap | 40 MiB | 80 MiB | Used when `-heapsize` is absent. |
| `-heapsize` ceiling | 128 MiB | 1 GiB | Larger requests are capped. `-minmemory` still selects 14 MiB. |
| Zone | 2 MiB | 4 MiB | `-zone <KiB>` still overrides it. |

These are local allocations and do not affect the protocol.

## Unchanged limits

- **Server model and sound precache (512).** Stock clients have only 512 model slots and 512
  sound slots, so raising either would break stock clients. (`svc_sound` itself can carry 16-bit
  sound indices.)
  `MAX_MAP_MODELS` is not enforced by the engine; inline (brush) models count against the model
  precache.
- **Dedicated server model cache (1024).** `src/engine/model.h` keeps 1024, since the server
  still precaches at most 512 models.
- **Studio bones (128) and sub-models (32).** The dedicated server builds bones for hitbox traces in
  the game DLL, so raising bones would need every server updated as well. The engine never sizes
  anything by the sub-model count; the real limit is the `body` field width in the server's
  `delta.lst`.
- **Map compile tools (8192 leaves).** The bundled `src/utils` tools keep the stock limit. Maps
  above 8192 visible leaves need a newer compiler.

The 1024 client model slots only matter with a server that sends more than 512 models. Neither
this runtime's server nor stock servers do that. The larger array still keeps every 10-bit model
index from the network in bounds.

## Caveats for maps above 8192 visible leaves

Stock maps stay within 8192 visible leaves and are unaffected by the following.

- **Server memory.** The server caches a decompressed PVS and PAS row for every visible leaf, so
  these tables grow with the square of the leaf count: about 16 MB in total at 8192 leaves and
  about 64 MB at 16384.
- **Compatibility.** Stock clients and stock engines cannot load such maps at all, so a server
  running one locks out stock clients. AMX Mod X or Metamod plugins that keep their own
  1024-byte PVS buffers (sized for 8192 leaves) can overflow on these maps.

## Caveats for models above 2048 vertices

- **Compatibility.** Stock engines size their per-vertex arrays for 2048 vertices, so stock clients
  may crash or draw such models incorrectly. Servers, stock ones included, are unaffected.
- **Model compiler.** Compilers built against the stock `studio.h` stop at 2048 vertices per
  sub-model, so such models need a newer compiler.
- **Over-limit sub-models.** A sub-model that claims more than 32768 vertices is skipped instead of
  drawn.
