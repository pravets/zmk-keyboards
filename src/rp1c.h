#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    RP_SYMBOL_COUNT = 100,
    RP_BOS = 1,
    RP_SPACE = 2,
    RP_PREFIX_MIN = 3,
    RP_PREFIX_MAX = 16,
    RP_SUFFIX_MAX = 20,
    RP_MAX_OPTIONS = 64,
    RP_QUEUE = 32,
    RP_IDLE_MS = 30000,
    RP_PAUSE_MS = 350,
    RP_OFFER_MS = 5000,
    RP_ERASE = 255, /* pending-queue marker: undo the previous typed symbol */
};

extern const uint8_t rp_model_data[];
extern const size_t rp_model_size;
extern const uint8_t rp_dict_data[];
extern const size_t rp_dict_size;

/* predict.c: model wrapper */
const float *rp_scores(void);
void rp_reset(void);
bool rp_init(void);
void rp_next(uint8_t symbol);
void rp_undo(void);

/* words.c: D1C1 dictionary reader */
typedef bool (*rp_visit_fn)(const uint8_t *word, uint8_t length, uint8_t tier, uint8_t flags,
                            uint32_t mask);
bool rp_dict_init(void);
void rp_dict_lookup(const uint8_t *prefix, uint8_t length, rp_visit_fn visit,
                    bool (*cancelled)(void));

/* complete.c: ranking of dictionary candidates */
unsigned rp_complete(const uint8_t *prefix, uint32_t prefix_upper, uint8_t length, uint8_t os,
                     bool after_dot, const float *scores, uint8_t *out_syms, uint32_t *out_upper,
                     bool (*cancelled)(void));

/* session.c: input state, offer and queue (all under the adapter lock) */
struct rp_job {
    uint32_t generation, ticket;
    uint8_t key;
};

struct rp_session {
    uint32_t generation, ticket, last;
    uint8_t pending[RP_QUEUE];
    uint8_t head, count;
    uint8_t prefix[RP_PREFIX_MAX];
    uint32_t prefix_upper;
    uint8_t length;
    uint8_t os;
    uint8_t last_symbol;
    bool after_dot;
    bool offer_valid;
    uint8_t suffix[RP_SUFFIX_MAX];
    uint32_t suffix_upper;
    uint8_t offered;
    uint8_t offer_os;
    uint32_t offer_ticket;
};

void rp_discard(struct rp_session *s);
void rp_break(struct rp_session *s);
bool rp_idle(struct rp_session *s, uint32_t now);
bool rp_is_word(uint8_t symbol);
bool rp_input(struct rp_session *s, uint8_t symbol, bool upper, uint32_t now);
bool rp_input_erase(struct rp_session *s, uint32_t now);
void rp_append_word(struct rp_session *s, const uint8_t *symbols, uint32_t upper, uint8_t n);
struct rp_job rp_take(struct rp_session *s);
bool rp_eligible(const struct rp_session *s, struct rp_job job, uint32_t now);
bool rp_offer(struct rp_session *s, struct rp_job job, const uint8_t *suffix, uint32_t upper,
              uint8_t n, uint8_t os, uint32_t now);
unsigned rp_take_offer(struct rp_session *s, uint8_t *out, uint32_t *out_upper, uint8_t *out_os,
                       uint32_t now);

/* adapter.c */
unsigned rp_accept(uint8_t *out, uint32_t *out_upper, uint8_t *out_os);
void rp_injected(const uint8_t *symbols, uint32_t upper, uint8_t n);
bool rp_failed(void);

/* accept.c */
bool rp1c_accept_and_inject(void);
