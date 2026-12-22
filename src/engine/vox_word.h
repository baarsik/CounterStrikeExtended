#pragma once

#include <cstddef>

struct sfx_s;

typedef struct voxword {
    int volume;
    int pitch;
    int start;
    int end;
    int cbtrim;
    int fKeepCached;
    int timecompress;
    // 24.8 fixed point would wrap in a word longer than 2^23 samples.
    long long samplefrac;
    sfx_s *sfx;
} voxword_t;

// Sentence words live in memory and are rebuilt from text, never written as disk records.
static_assert(offsetof(voxword_t, sfx) % alignof(sfx_s *) == 0);
