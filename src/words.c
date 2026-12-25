/* D1C1 dictionary reader: flat, front-coded blocks read straight from flash.
 * See zmk-predict-1c/firmware/pack_assets.py for the format. */
#include "rp1c.h"

#include <string.h>

enum { BLOCK = 32, MAX_WORD = 32, HEADER = 8 };

static unsigned blocks_count;
static unsigned word_count;

static unsigned read16(unsigned off) {
    return rp_dict_data[off] | ((unsigned)rp_dict_data[off + 1] << 8);
}

static unsigned read32(unsigned off) {
    return read16(off) | (read16(off + 2) << 16);
}

static unsigned block_start(unsigned block) { return read32(HEADER + 4 * block); }

static unsigned mask_bytes(unsigned length) { return (length + 7) / 8; }

bool rp_dict_init(void) {
    if (rp_dict_size < HEADER + 4 || rp_dict_size > 0xFFFFFFFFu) {
        return false;
    }
    if (memcmp(rp_dict_data, "D1C1", 4) || read16(6) != BLOCK) {
        return false;
    }
    word_count = read16(4);
    blocks_count = (word_count + BLOCK - 1) / BLOCK;
    unsigned header = HEADER + 4 * (blocks_count + 1);
    if (!word_count || header >= rp_dict_size || block_start(0) != header ||
        block_start(blocks_count) != rp_dict_size) {
        return false;
    }
    for (unsigned i = 0; i < blocks_count; ++i) {
        if (block_start(i) >= block_start(i + 1)) {
            return false;
        }
    }
    return true;
}

/* Decode the entry at `pos` onto `word` (whose first `prev` chars are the previous word).
 * Returns the next entry position, 0 on a malformed entry. */
static unsigned decode(unsigned pos, uint8_t *word, uint8_t prev, uint8_t *length, uint8_t *tier,
                       uint8_t *flags, uint32_t *mask) {
    if (pos + 3 > rp_dict_size) {
        return 0;
    }
    unsigned shared = rp_dict_data[pos];
    unsigned length_v = rp_dict_data[pos + 1] + 1u;
    *flags = rp_dict_data[pos + 2];
    *tier = *flags & 3;
    unsigned mb = mask_bytes(length_v);
    if (shared > prev || length_v > shared + 32 || length_v < 1 || pos + 3 + mb > rp_dict_size) {
        return 0;
    }
    uint32_t m = 0;
    for (unsigned i = 0; i < mb; ++i) {
        m |= (uint32_t)rp_dict_data[pos + 3 + i] << (8 * i);
    }
    pos += 3 + mb;
    if (pos + (length_v - shared) > rp_dict_size) {
        return 0;
    }
    memcpy(word + shared, rp_dict_data + pos, length_v - shared);
    *length = (uint8_t)length_v;
    *mask = m;
    return pos + (length_v - shared);
}

void rp_dict_lookup(const uint8_t *prefix, uint8_t length, rp_visit_fn visit,
                    bool (*cancelled)(void)) {
    if (!length || length > MAX_WORD || !prefix || !visit) {
        return;
    }
    uint8_t word[MAX_WORD];
    uint8_t n, tier, flags;
    uint32_t mask;

    /* Lower bound on block first words; the previous block can still hold the
     * first match when a prefix spans blocks. */
    unsigned low = 0, high = blocks_count;
    while (low < high) {
        if (cancelled && cancelled()) {
            return;
        }
        unsigned mid = (low + high) / 2;
        unsigned pos = block_start(mid);
        pos = decode(pos, word, 0, &n, &tier, &flags, &mask);
        if (!pos) {
            return;
        }
        unsigned cmp_len = n < length ? n : length;
        int cmp = memcmp(word, prefix, cmp_len);
        if (cmp < 0 || (cmp == 0 && n < length)) {
            low = mid + 1;
        } else {
            high = mid;
        }
    }

    for (unsigned i = low ? low - 1 : 0; i < blocks_count; ++i) {
        if (cancelled && cancelled()) {
            return;
        }
        unsigned pos = block_start(i);
        uint8_t prev = 0;
        for (unsigned j = 0; j < BLOCK && i * BLOCK + j < word_count; ++j) {
            pos = decode(pos, word, prev, &n, &tier, &flags, &mask);
            if (!pos) {
                return;
            }
            prev = n;
            unsigned cmp_len = n < length ? n : length;
            int cmp = memcmp(word, prefix, cmp_len);
            if (cmp > 0) {
                return;
            }
            if (cmp == 0 && n >= length) {
                if (visit(word, n, tier, flags, mask)) {
                    return;
                }
            }
        }
    }
}
