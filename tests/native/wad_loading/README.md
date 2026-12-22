# WAD loading

Compiles the actual body of `src/engine/wad.cpp` against `wad.h` and loads authored WAD3 files from exact-size blocks.
Valid lumps must keep their lookup results. Directories and lumps outside the file must be skipped without reading or
writing past it, and names that fill all 16 bytes must be compared within their record.

Configure with `-DCSE_WAD_SANITIZERS=ON` to run the loader under ASan and UBSan.
