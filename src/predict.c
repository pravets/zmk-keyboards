/* Model wrapper: one symbol in, next-symbol log-probabilities out. */
#include "rp1c.h"

#include <string.h>

#include "model.h"

/* Keep the live window short enough for the speculative suffix decoding in
 * complete.c (it steps up to RP_SUFFIX_MAX candidates ahead), and slide it by
 * replaying the newest symbols instead of restarting at BOS. */
#define RP_WINDOW_MAX (MS_CONTEXT - RP_SUFFIX_MAX)
#define RP_KEEP 32

static float scores[RP_SYMBOL_COUNT];
static uint8_t hist[MS_CONTEXT];
static uint8_t hist_len;

const float *rp_scores(void) { return scores; }

static void replay(void) {
    ms_truncate(0);
    ms_step(RP_BOS, scores);
    for (uint8_t i = 0; i < hist_len; ++i) {
        ms_step(hist[i], scores);
    }
}

void rp_reset(void) {
    ms_truncate(0);
    hist_len = 0;
    memset(scores, 0, sizeof scores);
}

bool rp_init(void) {
    if (!ms_open(rp_model_data)) {
        return false;
    }
    rp_reset();
    return true;
}

void rp_undo(void) {
    if (!hist_len) {
        return;
    }
    hist_len--;
    replay();
}

void rp_next(uint8_t symbol) {
    if (!symbol) {
        rp_reset();
        return;
    }
    if (!hist_len && ms_length() == 0) {
        ms_step(RP_BOS, scores);
    }
    if (ms_length() >= RP_WINDOW_MAX) {
        memmove(hist, hist + (hist_len - RP_KEEP), RP_KEEP);
        hist_len = RP_KEEP;
        replay();
    }
    hist[hist_len++] = symbol;
    ms_step(symbol, scores);
}
