/* HID injection of an accepted suffix. Runs on the keymap thread: direct HID
 * reports never feed synthetic letters back into the predictor. */
#include <zephyr/kernel.h>
#include <string.h>

#include <dt-bindings/zmk/modifiers.h>
#include <zmk/ble.h>
#include <zmk/endpoints.h>
#include <zmk/hid.h>
#include <zmk/keys.h>
#include <zmk/usb.h>

#include "rp1c.h"
#include "symbols_1c.h"

#define GAP_MS 4

static bool ready(void) {
    if (rp_failed() || zmk_hid_get_explicit_mods()) {
        return false;
    }
    struct zmk_endpoint_instance ep = zmk_endpoints_selected();
    if (ep.transport == ZMK_TRANSPORT_BLE) {
        if (!zmk_ble_active_profile_is_connected()) {
            return false;
        }
    } else if (ep.transport == ZMK_TRANSPORT_USB) {
        if (!zmk_usb_is_hid_ready()) {
            return false;
        }
    } else {
        return false;
    }
    const struct zmk_hid_keyboard_report_body *body = &zmk_hid_get_keyboard_report()->body;
    if (body->modifiers) {
        return false;
    }
    for (size_t i = 0; i < sizeof(body->keys); ++i) {
        if (body->keys[i]) {
            return false;
        }
    }
    return true;
}

bool rp1c_accept_and_inject(void) {
    uint8_t syms[RP_SUFFIX_MAX];
    uint32_t upper = 0;
    uint8_t os = 0;
    if (!ready()) {
        return false;
    }
    unsigned n = rp_accept(syms, &upper, &os);
    if (!n || n > RP_SUFFIX_MAX || os > 1) {
        return false;
    }
    for (unsigned i = 0; i < n; ++i) {
        if (!rp_out_map[os][syms[i]]) {
            return false;
        }
    }
    unsigned sent = 0;
    for (unsigned i = 0; i < n; ++i) {
        uint8_t packed = rp_out_map[os][syms[i]];
        uint8_t usage = packed & 0x7F;
        bool shift = (packed & 0x80) != 0;
        if ((upper >> i) & 1u) {
            shift = !shift;
        }
        if (shift) {
            zmk_hid_implicit_modifiers_press(MOD_LSFT);
        }
        zmk_hid_keyboard_press(usage);
        zmk_endpoints_send_report(HID_USAGE_KEY);
        k_msleep(GAP_MS);
        zmk_hid_keyboard_release(usage);
        if (shift) {
            zmk_hid_implicit_modifiers_release();
        }
        zmk_endpoints_send_report(HID_USAGE_KEY);
        k_msleep(GAP_MS);
        sent++;
    }
    rp_injected(syms, sent ? (upper & ((1u << sent) - 1u)) : 0, (uint8_t)sent);
    return sent > 0;
}
