#ifndef CSE_SHADER_COMPARE_H
#define CSE_SHADER_COMPARE_H

#include "shader_language.h"

// comparison counts from GL_NEVER to GL_ALWAYS.
bool AlphaPass(float alpha, uint comparison, float reference) {
    bool passes = true;
    switch (comparison) {
    case 0:
        passes = false;
        break;
    case 1:
        passes = alpha < reference;
        break;
    case 2:
        passes = alpha == reference;
        break;
    case 3:
        passes = alpha <= reference;
        break;
    case 4:
        passes = alpha > reference;
        break;
    case 5:
        passes = alpha != reference;
        break;
    case 6:
        passes = alpha >= reference;
        break;
    default:
        break;
    }
    return passes;
}

#endif
