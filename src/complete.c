/* Greedy constrained completion over dictionary candidates (port of
 * zmk-predict-1c/training/complete1c.py with case matching, prefer-shortest
 * and stop-at-divergence enabled). */
#include "rp1c.h"

#include <math.h>
#include <string.h>

#include "model.h"
#include "symbols_1c.h"

#define BONUS 0.69314718f
#define MIN_CONF 0.80f
#define DIVERGE_CONF 1.01f

struct rp_cand {
    uint8_t suffix[RP_SUFFIX_MAX];
    uint8_t slen;
    uint8_t tier;
    uint32_t upper;
    bool exact;
};

static struct {
    uint8_t prefix_len;
    uint8_t prefix[RP_PREFIX_MAX];
    uint32_t prefix_upper;
    uint8_t os;
    uint8_t count;
    bool skip;
    bool exact_any;
    struct rp_cand c[RP_MAX_OPTIONS];
} st;

static inline bool is_letter(uint8_t s) { return (s >= 3 && s <= 61); }

static inline bool is_word(uint8_t s) {
    return is_letter(s) || (s >= 62 && s <= 71) || s == 88;
}

bool rp_is_word(uint8_t symbol) { return is_word(symbol); }

static bool collect(const uint8_t *word, uint8_t length, uint8_t tier, uint8_t flags,
                    uint32_t mask) {
    if (st.skip) {
        return true;
    }
    if (length < st.prefix_len || memcmp(word, st.prefix, st.prefix_len) != 0) {
        return false;
    }
    if (length == st.prefix_len) {
        st.skip = true; /* a complete word: leave the trigger alone */
        return true;
    }
    unsigned n = length - st.prefix_len;
    if (n > RP_SUFFIX_MAX) {
        return false;
    }
    for (unsigned i = 0; i < n; ++i) {
        if (!rp_out_map[st.os][word[st.prefix_len + i]]) {
            return false; /* a character we could not type on this layout */
        }
    }
    if (st.count == RP_MAX_OPTIONS) {
        st.skip = true; /* too many alternatives */
        return true;
    }
    unsigned slot = st.count;
    struct rp_cand *c = &st.c[slot];
    memcpy(c->suffix, word + st.prefix_len, n);
    c->slen = (uint8_t)n;
    c->tier = tier;
    c->exact = false;

    uint32_t chosen = mask;
    uint32_t forms[4];
    unsigned nf = 0;
    forms[nf++] = mask;
    if (flags & 4) {
        forms[nf++] = 0; /* lowercase variant */
    }
    if (flags & 8 || flags & 16) {
        uint32_t letters = 0;
        for (unsigned i = 0; i < length; ++i) {
            if (is_letter(word[i])) {
                letters |= 1u << i;
            }
        }
        if (flags & 8) {
            forms[nf++] = letters; /* UPPERCASE variant */
        }
        if (flags & 16) {
            forms[nf++] = letters & 1u; /* Titlecase variant */
        }
    }
    for (unsigned f = 0; f < nf; ++f) {
        bool ok = true;
        for (unsigned i = 0; i < st.prefix_len; ++i) {
            unsigned want = (st.prefix_upper >> i) & 1u;
            unsigned have = (forms[f] >> i) & 1u;
            if (want != have) {
                ok = false;
                break;
            }
        }
        if (ok) {
            chosen = forms[f];
            c->exact = true;
            st.exact_any = true;
            break;
        }
    }
    c->upper = (chosen >> st.prefix_len) & ((1u << n) - 1u);
    st.count++;
    return false;
}

unsigned rp_complete(const uint8_t *prefix, uint32_t prefix_upper, uint8_t length, uint8_t os,
                     const float *scores_in, uint8_t *out_syms, uint32_t *out_upper,
                     bool (*cancelled)(void)) {
    if (!out_syms || !out_upper || !scores_in) {
        return 0;
    }
    out_syms[0] = 0;
    *out_upper = 0;
    if (length < RP_PREFIX_MIN || length > RP_PREFIX_MAX || os > 1) {
        return 0;
    }
    st.prefix_len = length;
    memcpy(st.prefix, prefix, length);
    st.prefix_upper = prefix_upper;
    st.os = os;
    st.count = 0;
    st.skip = false;
    st.exact_any = false;
    rp_dict_lookup(prefix, length, collect, cancelled);
    if (st.skip || st.count == 0) {
        return 0;
    }

    /* Prefer candidates whose stored spelling matches the typed prefix case. */
    uint64_t active = 0;
    if (st.exact_any) {
        for (unsigned i = 0; i < st.count; ++i) {
            if (st.c[i].exact) {
                active |= 1ull << i;
            }
        }
    } else {
        for (unsigned i = 0; i < st.count; ++i) {
            active |= 1ull << i;
        }
    }

    const uint8_t base = ms_length();
    const float *scores = scores_in;
    float next[RP_SYMBOL_COUNT];
    float confidence = 1.0f;
    unsigned result = 0;

    for (unsigned n = 0; n <= RP_SUFFIX_MAX; ++n) {
        if (cancelled && cancelled()) {
            goto done;
        }
        uint8_t weight[RP_SYMBOL_COUNT] = {0};
        int best = -1;
        float highest = -1e30f;
        unsigned active_count = 0;
        bool has_end = false;
        unsigned ends_tier = 0;
        for (unsigned i = 0; i < st.count; ++i) {
            if (!(active & (1ull << i))) {
                continue;
            }
            active_count++;
            uint8_t symbol = n < st.c[i].slen ? st.c[i].suffix[n] : RP_SPACE;
            if (n == st.c[i].slen) {
                has_end = true;
                if (st.c[i].tier > ends_tier) {
                    ends_tier = st.c[i].tier;
                }
            }
            if (weight[symbol] > st.c[i].tier) {
                continue;
            }
            weight[symbol] = st.c[i].tier + 1;
            float value = scores[symbol] + BONUS * st.c[i].tier;
            if (best < 0 || value > highest) {
                best = symbol;
                highest = value;
            }
        }
        bool end_stop = false;
        if (has_end) {
            /* A word ends here and longer candidates continue it: stop at the
             * shorter word (never insert a space).  Stopping on a word boundary
             * is always a valid prefix, so floor and confidence do not apply. */
            best = RP_SPACE;
            highest = scores[RP_SPACE] + BONUS * ends_tier;
            end_stop = true;
        }
        unsigned distinct = 0;
        for (unsigned i = 0; i < RP_SYMBOL_COUNT; ++i) {
            if (weight[i]) {
                distinct++;
            }
        }
        if (!end_stop && best != RP_SPACE && distinct > 1) {
            /* Several candidates continue with different letters.  The common
             * part is a valid prefix of every remaining candidate, so offer it
             * without passing the floor/confidence gates. */
            if (n == 0) {
                goto done;
            }
            for (unsigned i = 0; i < st.count; ++i) {
                if (active & (1ull << i)) {
                    memcpy(out_syms, st.c[i].suffix, n);
                    *out_upper = st.c[i].upper & ((1u << n) - 1u);
                    result = n;
                    goto done;
                }
            }
            goto done;
        }
        float floor = (active_count == 1 && length >= 5) ? -4.6f : -2.5f;
        if (best < 0 || (!end_stop && scores[best] < (n ? -7.5f : floor))) {
            goto done;
        }
        float total = 1.0f;
        if (!end_stop) {
            for (unsigned i = 0; i < RP_SYMBOL_COUNT; ++i) {
                if (weight[i] && (int)i != best) {
                    total += expf(scores[i] + BONUS * (weight[i] - 1) - highest);
                }
            }
        }
        confidence /= total;
        if (!(confidence >= MIN_CONF)) {
            goto done;
        }
        if (best == RP_SPACE) {
            for (unsigned i = 0; i < st.count; ++i) {
                if ((active & (1ull << i)) && st.c[i].slen == n) {
                    memcpy(out_syms, st.c[i].suffix, n);
                    *out_upper = st.c[i].upper;
                    result = n;
                    goto done;
                }
            }
            goto done;
        }
        if (n == RP_SUFFIX_MAX) {
            goto done;
        }
        uint64_t next_active = 0;
        for (unsigned i = 0; i < st.count; ++i) {
            if (!(active & (1ull << i))) {
                continue;
            }
            uint8_t symbol = n < st.c[i].slen ? st.c[i].suffix[n] : RP_SPACE;
            if (symbol == best) {
                next_active |= 1ull << i;
            }
        }
        active = next_active;
        if (!active || ms_length() >= MS_CONTEXT) {
            goto done;
        }
        ms_step((uint8_t)best, next);
        scores = next;
    }

done:
    ms_truncate(base);
    return result;
}
