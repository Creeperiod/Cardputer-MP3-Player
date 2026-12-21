// Cardputer ADV keyboard (TCA8418 over I2C) + G0 button.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

// Non-printable key codes (values chosen outside printable ASCII)
enum {
    KEY_NONE = 0,
    KEY_ENTER = 0x0A,
    KEY_BACKSPACE = 0x08,
    KEY_TAB = 0x09,
    KEY_ESC = 0x1B,
    KEY_DEL = 0x7F,
    KEY_FN = 0x80, KEY_SHIFT, KEY_CTRL, KEY_OPT, KEY_ALT,
    KEY_UP, KEY_DOWN, KEY_LEFT, KEY_RIGHT,
    KEY_G0,
};

typedef struct {
    uint8_t key;      // after Fn/Shift translation
    uint8_t base;     // unshifted value printed on the key
    bool pressed;     // false = released
    bool fn, shift, ctrl, alt;
} key_event_t;

esp_err_t keyboard_init(void);
// Non-blocking. Returns true and fills *ev if an event was available.
bool keyboard_poll(key_event_t *ev);
