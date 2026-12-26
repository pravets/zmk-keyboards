/* Input session: the typed stream, the current word, the pending model queue
 * and the ready offer. Every function runs under the adapter's spinlock. */
#include "rp1c.h"

#include <string.h>

#include "symbols_1c.h"

static void clear_offer(struct rp_session *s) {
    s->offer_valid = false;
    s->offered = 0;
    s->offer_os = 0;
}

void rp_discard(struct rp_session *s) {
    s->generation++;
    clear_offer(s);
    memset(s->prefix, 0, sizeof s->prefix);
    s->prefix_upper = 0;
    s->length = 0;
    memset(s->pending, 0, sizeof s->pending);
    s->count = s->head = 0;
    s->last_symbol = 0;
    s->after_dot = false;
}

void rp_break(struct rp_session *s) { rp_discard(s); }

bool rp_idle(struct rp_session *s, uint32_t now) {
    if (now - s->last >= RP_IDLE_MS) {
        rp_discard(s);
        return true;
    }
    return false;
}

bool rp_input(struct rp_session *s, uint8_t symbol, bool upper, uint32_t now) {
    bool expired = rp_idle(s, now);
    if (symbol == RP_SPACE && s->last_symbol == RP_SPACE) {
        s->last = now; /* whitespace runs collapse to one SPACE, like in training */
        return expired;
    }
    if (s->count == RP_QUEUE) {
        rp_discard(s); /* never let the model continue across a gap in input */
    }
    s->last = now;
    s->ticket++;
    clear_offer(s);
    if (rp_is_word(symbol)) {
        if (s->length < RP_PREFIX_MAX) {
            s->prefix[s->length] = symbol;
            if (upper) {
                s->prefix_upper |= 1u << s->length;
            } else {
                s->prefix_upper &= ~(1u << s->length);
            }
            s->length++;
        } else {
            s->length = RP_PREFIX_MAX + 1; /* skip an overlong word until a boundary */
        }
    } else {
        s->length = 0;
        s->prefix_upper = 0;
        s->after_dot = (symbol == RP_DOT);
    }
    s->pending[(s->head + s->count) % RP_QUEUE] = symbol;
    s->count++;
    s->last_symbol = symbol;
    return expired;
}

bool rp_input_erase(struct rp_session *s, uint32_t now) {
    bool expired = rp_idle(s, now);
    if (s->count == RP_QUEUE) {
        rp_discard(s); /* never let the model continue across a gap in input */
    }
    s->last = now;
    s->ticket++;
    clear_offer(s);
    if (s->length > 0) {
        if (s->length > RP_PREFIX_MAX) {
            s->length = RP_PREFIX_MAX; /* drop the overflow, keep first 16 */
        } else {
            s->length--;
            s->prefix_upper &= ~(1u << s->length);
        }
        if (s->length) {
            s->last_symbol = s->prefix[s->length - 1];
        } else {
            /* cursor is back on the boundary that preceded the word */
            s->last_symbol = s->after_dot ? RP_DOT : RP_SPACE;
        }
    } else if (s->last_symbol) {
        /* deleting whitespace or the dot itself */
        s->after_dot = false;
        s->last_symbol = 0;
        s->prefix_upper = 0;
    }
    s->pending[(s->head + s->count) % RP_QUEUE] = RP_ERASE;
    s->count++;
    return expired;
}

void rp_append_word(struct rp_session *s, const uint8_t *symbols, uint32_t upper, uint8_t n) {
    if (s->length > RP_PREFIX_MAX) {
        return; /* already overlong: stay overlong until a boundary */
    }
    for (unsigned i = 0; i < n; ++i) {
        if (s->length < RP_PREFIX_MAX) {
            uint8_t pos = s->length;
            s->prefix[pos] = symbols[i];
            if (upper & (1u << i)) {
                s->prefix_upper |= 1u << pos;
            } else {
                s->prefix_upper &= ~(1u << pos);
            }
            s->length++;
        } else {
            s->length = RP_PREFIX_MAX + 1;
            return;
        }
    }
}

struct rp_job rp_take(struct rp_session *s) {
    struct rp_job job = {.generation = s->generation, .ticket = s->ticket, .key = 0};
    if (s->count) {
        job.key = s->pending[s->head];
        s->pending[s->head] = 0;
        s->head = (s->head + 1) % RP_QUEUE;
        --s->count;
        job.ticket -= s->count;
    }
    return job;
}

bool rp_eligible(const struct rp_session *s, struct rp_job job, uint32_t now) {
    return job.key && job.generation == s->generation && job.ticket == s->ticket && !s->count &&
           s->length >= RP_PREFIX_MIN && s->length <= RP_PREFIX_MAX && now - s->last < RP_OFFER_MS;
}

bool rp_offer(struct rp_session *s, struct rp_job job, const uint8_t *suffix, uint32_t upper,
              uint8_t n, uint8_t os, uint32_t now) {
    if (!rp_eligible(s, job, now) || now - s->last < RP_PAUSE_MS || !n || n > RP_SUFFIX_MAX) {
        return false;
    }
    memcpy(s->suffix, suffix, n);
    s->suffix_upper = upper;
    s->offered = n;
    s->offer_os = os;
    s->offer_ticket = job.ticket;
    s->offer_valid = true;
    return true;
}

unsigned rp_take_offer(struct rp_session *s, uint8_t *out, uint32_t *out_upper, uint8_t *out_os,
                       uint32_t now) {
    if (!s->offer_valid || s->offer_ticket != s->ticket || !s->offered || !out ||
        now - s->last >= RP_OFFER_MS) {
        return 0;
    }
    unsigned n = s->offered;
    memcpy(out, s->suffix, n);
    *out_upper = s->suffix_upper;
    *out_os = s->offer_os;
    s->offer_valid = false;
    s->offered = 0;
    return n;
}
