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
/* At a branch point, guess the model's letter only when its share of the
 * candidate probability mass is at least this; otherwise offer the common
 * prefix (always a valid prefix of every remaining candidate). */
#define DIVERGE_CONF 0.95f

struct rp_cand {
    uint8_t suffix[RP_SUFFIX_MAX];
    uint8_t slen;
    uint8_t tier;
    uint32_t upper;
    bool exact;
    bool member;
};

static struct {
    uint8_t prefix_len;
    uint8_t prefix[RP_PREFIX_MAX];
    uint32_t prefix_upper;
    uint8_t os;
    uint8_t count;
    bool skip;
    bool exact_any;
    bool after_dot;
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
    /* Context class: after a dot the user is naming a member (method/property)
     * of the preceding object, after a space - a top-level identifier. */
    bool is_member = (flags & 32) != 0;
    bool is_top = (flags & 64) != 0;
    bool is_corpus = (flags & 128) != 0;
    if (st.after_dot) {
        if (is_top && !is_member) {
            return false; /* keywords/types/global names never follow a dot */
        }
        if (is_member && tier < 3) {
            tier = 3; /* prefer members over incidental corpus words */
        }
    } else if (is_member && !is_corpus && !is_top) {
        return false; /* platform-only member names only make sense after a dot */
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
    c->member = is_member;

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
                     bool after_dot, const float *scores_in, uint8_t *out_syms,
                     uint32_t *out_upper, bool (*cancelled)(void)) {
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
    st.after_dot = after_dot;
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
    if (st.after_dot) {
        /* After a dot restrict to platform member names when any exist; an
         * own config member (Справочник.Номенклатура) stays available through
         * the corpus fallback. */
        uint64_t member_mask = 0;
        for (unsigned i = 0; i < st.count; ++i) {
            if ((active & (1ull << i)) && st.c[i].member) {
                member_mask |= 1ull << i;
            }
        }
        if (member_mask) {
            active = member_mask;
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
        uint8_t ends_tier = 0;
        uint8_t cont_tier = 0;
        for (unsigned i = 0; i < st.count; ++i) {
            if (!(active & (1ull << i))) {
                continue;
            }
            active_count++;
            if (n < st.c[i].slen) {
                if (st.c[i].tier > cont_tier) {
                    cont_tier = st.c[i].tier;
                }
            } else {
                has_end = true;
                if (st.c[i].tier > ends_tier) {
                    ends_tier = st.c[i].tier;
                }
            }
            uint8_t symbol = n < st.c[i].slen ? st.c[i].suffix[n] : RP_SPACE;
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
        if (has_end && ends_tier >= cont_tier) {
            /* A shorter dictionary word ends here and longer candidates
             * continue it: stop at the shorter word (never insert a space). */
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
        unsigned distinct = 0;
        for (unsigned i = 0; i < RP_SYMBOL_COUNT; ++i) {
            if (weight[i]) {
                distinct++;
            }
        }
        float total = 1.0f;
        for (unsigned i = 0; i < RP_SYMBOL_COUNT; ++i) {
            if (weight[i] && (int)i != best) {
                total += expf(scores[i] + BONUS * (weight[i] - 1) - highest);
            }
        }
        confidence /= total;
        if (!(confidence >= MIN_CONF)) {
            goto done;
        }
        if (distinct > 1 && confidence < DIVERGE_CONF) {
            /* Several candidates continue with different letters and the model
             * is not sure enough: offer only the common part typed so far. */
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
        if (best < 0 || scores[best] < (n ? -7.5f : floor)) {
            goto done;
        }
        if (best == RP_SPACE) {
            for (unsigned i = 0; i < st.count; ++i) {
                if ((active & (1ull << i)) && n == st.c[i].slen) {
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
