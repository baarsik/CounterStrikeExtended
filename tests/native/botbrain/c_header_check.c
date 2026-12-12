#include "botbrain/botbrain.h"

int botbrain_c_header_check(void) {
    bb_command command = { { 0.0f, 0.0f, 0.0f }, 0.0f, 0.0f, 0.0f, 0u, 0u, 0u };
    return (int)command.msec + (int)BB_OK;
}
