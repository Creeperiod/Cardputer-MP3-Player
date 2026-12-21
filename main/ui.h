#pragma once
#include "keyboard.h"

void ui_init(void);
void ui_handle_key(const key_event_t *ev);
void ui_tick(void);
void ui_debug_rows(void);
void ui_screenshot(void);   // serial: stream the screen as RGB565 hex   // serial: print visible browser rows          // call ~5x/s to refresh status
