# Sequence parsing

Compiles the actual body of `src/engine/Sequence.cpp` with small stand-ins for its engine services and parses authored
`.seq` text. It checks that:

- well-formed entries, gosubs, modifiers and sentence groups keep their parsed values;
- a file with any error is dropped as a whole, without ending the process or leaking memory, and the global file that
  was loaded before it stays usable;
- names, strings and lines at the ends of their buffers are not read past;
- gosubs that multiply into an excessive number of commands are refused.

Configure with `-DCSE_SEQUENCE_SANITIZERS=ON` to run the parser under ASan and UBSan.
