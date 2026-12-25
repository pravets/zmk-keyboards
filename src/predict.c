/* Model wrapper: one symbol in, next-symbol log-probabilities out. */
#include "rp1c.h"

#include <string.h>

#include "model.h"

static float scores[RP_SYMBOL_COUNT];

const float *rp_scores(void) { return scores; }

void rp_reset(void) {
    ms_truncate(0);
    memset(scores, 0, sizeof scores);
}

bool rp_init(void) {
    if (!ms_open(rp_model_data)) {
        return false;
    }
    rp_reset();
    return true;
}

void rp_next(uint8_t symbol) {
    if (!symbol) {
        rp_reset();
        return;
    }
    if (ms_length() >= MS_CONTEXT) {
        rp_reset();
    }
    if (!ms_length()) {
        ms_step(RP_BOS, scores);
    }
    ms_step(symbol, scores);
}
