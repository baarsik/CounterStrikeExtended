# ReHLDS interface headers

The headers that `src/amxx/csextended/rehlds/rehlds.cpp` needs to use the add-on interface of
[ReHLDS](https://github.com/rehlds/ReHLDS), interface version 3.0. They are unchanged copies from
[s1lentq/CSSDK](https://github.com/s1lentq/CSSDK), commit `a09ee092843489fa95a8c002a44860427812094c`, which
ReGameDLL_CS also uses. `LICENSE` is the license of that repository; the headers carry their own notices.

ReHLDS only adds to this interface within a major version, so newer 3.x servers work with these headers.
