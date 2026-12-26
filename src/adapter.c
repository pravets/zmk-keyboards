/* Key listener, model worker thread and the accept entry point. */
#include <zephyr/kernel.h>
#include <string.h>

#include <zmk/ble.h>
#include <zmk/endpoints.h>
#include <zmk/event_manager.h>
#include <zmk/events/keycode_state_changed.h>
#include <zmk/events/layer_state_changed.h>
#include <zmk/hid.h>
#include <zmk/keys.h>
#include <zmk/keymap.h>
#include <zmk/usb.h>

#include "rp1c.h"
#include "symbols_1c.h"

static struct rp_session session;
static struct k_spinlock lock;
static K_SEM_DEFINE(wake, 0, 1);
static atomic_t failed;
static uint8_t os_layout; /* 0 = English, 1 = Russian; follows the base layer */

bool rp_failed(void) { return atomic_get(&failed) != 0; }

static void reset_session(void) {
    k_spinlock_key_t key = k_spin_lock(&lock);
    rp_break(&session);
    k_spin_unlock(&lock, key);
    k_sem_give(&wake);
}

static int observe(const zmk_event_t *eh) {
    const struct zmk_layer_state_changed *layer = as_zmk_layer_state_changed(eh);
    if (layer) {
        if (layer->state && layer->layer <= 1) {
            os_layout = layer->layer;
            k_spinlock_key_t key = k_spin_lock(&lock);
            session.os = layer->layer;
            k_spin_unlock(&lock, key);
        }
        return ZMK_EV_EVENT_BUBBLE;
    }
    const struct zmk_keycode_state_changed *k = as_zmk_keycode_state_changed(eh);
    if (!k) {
        return ZMK_EV_EVENT_BUBBLE;
    }
    if (k->usage_page != HID_USAGE_KEY) {
        reset_session();
        return ZMK_EV_EVENT_BUBBLE;
    }
    uint32_t kc = k->keycode;
    if (kc >= 0xE0 && kc <= 0xE7) {
        return ZMK_EV_EVENT_BUBBLE; /* modifier keys themselves are not input */
    }
    if (!k->state) {
        return ZMK_EV_EVENT_BUBBLE;
    }
    uint8_t mods = zmk_hid_get_explicit_mods() | k->implicit_modifiers | k->explicit_modifiers;
    /* The layer macros switch the OS layout with Ctrl+Shift+1/2.  Those key
     * events are not typing: ignore them so a word stays intact when the user
     * flips EN/RU in the middle of an identifier (CRMЛокализация). */
    if ((kc == 0x1E || kc == 0x1F) && (mods & 0x01) && (mods & 0x22) &&
        !(mods & ~0x23)) {
        return ZMK_EV_EVENT_BUBBLE;
    }
    if ((mods & ~0x22) || kc >= 64) {
        reset_session(); /* shortcuts and macro steps break the context */
        return ZMK_EV_EVENT_BUBBLE;
    }
    if (kc == 0x2A) { /* Backspace: delete the last symbol, keep the context */
        k_spinlock_key_t key = k_spin_lock(&lock);
        rp_input_erase(&session, k_uptime_get_32());
        k_spin_unlock(&lock, key);
        k_sem_give(&wake);
        return ZMK_EV_EVENT_BUBBLE;
    }
    bool shift = (mods & 0x22) != 0;
    uint8_t symbol = rp_in_map[os_layout][shift ? 1 : 0][kc];
    if (!symbol && (kc == 0x28 || kc == 0x2B || kc == 0x58)) {
        /* Enter / Tab / keypad Enter are just whitespace for the model, so its
         * context survives line breaks instead of restarting at BOS. */
        symbol = RP_SPACE;
    }
    if (!symbol) {
        reset_session();
        return ZMK_EV_EVENT_BUBBLE;
    }
    /* Letters: shift alone decides upper case. Caps Lock is not tracked. */
    bool upper = shift && symbol >= 3 && symbol <= 61;
    k_spinlock_key_t key = k_spin_lock(&lock);
    rp_input(&session, symbol, upper, k_uptime_get_32());
    k_spin_unlock(&lock, key);
    k_sem_give(&wake);
    return ZMK_EV_EVENT_BUBBLE;
}
ZMK_LISTENER(rp1c_events, observe);
ZMK_SUBSCRIPTION(rp1c_events, zmk_keycode_state_changed);
ZMK_SUBSCRIPTION(rp1c_events, zmk_layer_state_changed);

unsigned rp_accept(uint8_t *out, uint32_t *out_upper, uint8_t *out_os) {
    if (rp_failed()) {
        return 0;
    }
    k_spinlock_key_t key = k_spin_lock(&lock);
    unsigned n = rp_take_offer(&session, out, out_upper, out_os, k_uptime_get_32());
    k_spin_unlock(&lock, key);
    if (n) {
        k_sem_give(&wake);
    }
    return n;
}

void rp_injected(const uint8_t *symbols, uint32_t upper, uint8_t n) {
    k_spinlock_key_t key = k_spin_lock(&lock);
    session.offer_valid = false;
    session.offered = 0;
    /* The accepted suffix becomes part of the word being typed: keep the
     * completed word as the current prefix so a following letter cannot start
     * a fresh lookup and glue an unrelated suffix onto it. */
    rp_append_word(&session, symbols, upper, n);
    if (n) {
        session.last = k_uptime_get_32();
    }
    for (unsigned i = 0; i < n; ++i) {
        if (session.count == RP_QUEUE) {
            rp_discard(&session);
            break;
        }
        session.pending[(session.head + session.count) % RP_QUEUE] = symbols[i];
        session.count++;
        session.ticket++;
    }
    k_spin_unlock(&lock, key);
    k_sem_give(&wake);
}

/* The model worker owns every engine call. Key events cancel its work through
 * the session's generation/ticket pair. */
static struct rp_job running;

static bool cancelled(void) {
    k_spinlock_key_t key = k_spin_lock(&lock);
    bool stale = !rp_eligible(&session, running, k_uptime_get_32());
    k_spin_unlock(&lock, key);
    return stale || rp_failed();
}

static void consider(struct rp_job job) {
    if (job.key == RP_SPACE) {
        return;
    }
    running = job;
    uint8_t prefix[RP_PREFIX_MAX], suffix[RP_SUFFIX_MAX];
    uint32_t prefix_upper, suffix_upper;
    uint8_t length, os;
    bool after_dot;
    for (;;) {
        k_spinlock_key_t key = k_spin_lock(&lock);
        uint32_t now = k_uptime_get_32();
        if (!rp_eligible(&session, job, now)) {
            k_spin_unlock(&lock, key);
            return;
        }
        uint32_t age = now - session.last;
        if (age >= RP_PAUSE_MS) {
            length = session.length;
            memcpy(prefix, session.prefix, sizeof prefix);
            prefix_upper = session.prefix_upper;
            os = session.os;
            after_dot = session.after_dot;
            k_spin_unlock(&lock, key);
            break;
        }
        k_spin_unlock(&lock, key);
        k_sem_take(&wake, K_MSEC(RP_PAUSE_MS - age));
    }
    unsigned n = rp_complete(prefix, prefix_upper, length, os, after_dot, rp_scores(), suffix,
                             &suffix_upper, cancelled);
    if (n && !cancelled()) {
        k_spinlock_key_t key = k_spin_lock(&lock);
        rp_offer(&session, job, suffix, suffix_upper, n, os, k_uptime_get_32());
        k_spin_unlock(&lock, key);
    }
}

static void infer(void *a, void *b, void *c) {
    bool initialized = false;
    uint32_t generation = 0;
    k_sem_take(&wake, K_FOREVER);
    for (;;) {
        k_spinlock_key_t key = k_spin_lock(&lock);
        uint32_t now = k_uptime_get_32();
        rp_idle(&session, now);
        struct rp_job job = rp_take(&session);
        k_timeout_t timeout =
            session.length ? K_MSEC(RP_IDLE_MS - (now - session.last)) : K_FOREVER;
        k_spin_unlock(&lock, key);

        if (initialized && generation != job.generation) {
            rp_reset();
        }
        generation = job.generation;
        if (!job.key) {
            k_sem_take(&wake, timeout);
            continue;
        }
        if (!initialized) {
            if (!rp_init() || !rp_dict_init()) {
                atomic_set(&failed, 1);
                k_spinlock_key_t lk = k_spin_lock(&lock);
                rp_discard(&session);
                k_spin_unlock(&lock, lk);
                return;
            }
            initialized = true;
        }
        if (job.key == RP_ERASE) {
            rp_undo();
        } else {
            rp_next(job.key);
        }
        consider(job);
    }
}
K_THREAD_DEFINE(rp1c_worker, 4096, infer, NULL, NULL, NULL, 12, 0, 0);
