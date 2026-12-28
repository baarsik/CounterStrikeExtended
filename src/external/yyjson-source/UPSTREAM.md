# yyjson 0.13.0

The unmodified source archive that GitHub makes for the release tag comes from [ibireme/yyjson](https://github.com/ibireme/yyjson/releases/tag/0.13.0): `https://github.com/ibireme/yyjson/archive/refs/tags/0.13.0.tar.gz`. The project publishes no digest of its own. CMake checks the archive against the SHA-256 recorded when it was added, `34e0f62a2bc11ab20d601e8ca1cc2b2079503aa45119a19133d89d19b94a0fae`, before extracting it.

The engine, the dedicated server, the standalone AMXX module and the native tests use a static library to read `cse_features.json`. The writer, the incremental reader, file access and JSON Pointer/Patch are left out, and nesting is limited to 8 levels.
