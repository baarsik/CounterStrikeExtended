# Spoken sentences

Compiles the actual `S_Say` and `S_Say_Reliable` commands of `src/engine/snd_dma.cpp` with recording stand-ins for the
sound engine. Text and named sentences must start the same sounds as before. A full sentence table must not be written
past its end, no entry may remain after a command returns, and long names must be reported instead of ending the process.

Configure with `-DCSE_SPOKEN_SANITIZERS=ON` to run the commands under ASan and UBSan.
