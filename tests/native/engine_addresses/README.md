# Engine address boundary fixtures

These standalone fixtures compile the actual production `progs.h` header, the
complete `GL_MakeAliasModelDisplayLists` method and the alias offset helper.
`extract_production.py` copies their C++ without changing it. The alias
declarations and relevant constants also come from
their actual production headers. This does not compile or qualify the complete
renderer or engine translation units.

Coverage:

- The real edict is standard layout. Its area link follows the two 32-bit prefix
  fields at offset 8, contains native prev/next pointers, and leads back to the
  correct high-address object while traversing a three-edict ring. The macro's
  input is evaluated once. All four `world.cpp` uses and the `sv_user.cpp` use
  recover this same `edict_t::area` member. No edict field or external interface
  changes.
- The complete alias method reads controlled cached command/order records and
  allocates from one high-address region. It must retain exact command bytes and
  pose byte order, including after relocating the entire header/data span, as
  `Mod_LoadAliasModel` does. The actual pointer-free header stays 268 bytes, with
  32-bit pose/command offsets at 92/96. The normal engine hunk allocator uses
  integer sizes and one contiguous hunk; no offset/header/cache width is widened.
  Native fault cases reserve a contiguous region larger than 2 GiB, commit only
  the touched pages, and return a command or pose allocation at `INT32_MAX + 1`.
  The method must reject before updating the corresponding field or payload.
  Separate helper cases cover both signed limits and the first values outside
  them. Win32's valid pointer differences already fit the retained signed int.
