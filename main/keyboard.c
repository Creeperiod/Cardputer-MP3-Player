// TCA8418 setup and matrix remap match M5Stack's M5Cardputer library
// (TCA8418KeyboardReader): 7x8 keypad matrix, events remapped to the
// Cardputer's 4x14 layout.
#include "keyboard.h"
#include "i2c_bus.h"
#include "board.h"
#include "esp_log.h"

static const char *TAG = "kbd";
static i2c_master_dev_handle_t s_dev;
static bool s_fn, s_shift, s_ctrl, s_alt, s_g0;

#define REG_CFG        0x01
#define REG_INT_STAT   0x02
#define REG_KEY_LCK_EC 0x03
#define REG_KEY_EVENT  0x04
#define REG_KP_GPIO1   0x1D
#define REG_KP_GPIO2   0x1E
#define REG_KP_GPIO3   0x1F

typedef struct { uint8_t normal, shifted, fn; } keyval_t;

static const keyval_t KEYMAP[4][14] = {
    { {'`','~',KEY_ESC}, {'1','!',0}, {'2','@',0}, {'3','#',0}, {'4','$',0}, {'5','%',0}, {'6','^',0},
      {'7','&',0}, {'8','*',0}, {'9','(',0}, {'0',')',0}, {'-','_',0}, {'=','+',0}, {KEY_BACKSPACE,KEY_BACKSPACE,KEY_DEL} },
    { {KEY_TAB,KEY_TAB,0}, {'q','Q',0}, {'w','W',0}, {'e','E',0}, {'r','R',0}, {'t','T',0}, {'y','Y',0},
      {'u','U',0}, {'i','I',0}, {'o','O',0}, {'p','P',0}, {'[','{',0}, {']','}',0}, {'\\','|',0} },
    { {KEY_FN,KEY_FN,KEY_FN}, {KEY_SHIFT,KEY_SHIFT,0}, {'a','A',0}, {'s','S',0}, {'d','D',0}, {'f','F',0}, {'g','G',0},
      {'h','H',0}, {'j','J',0}, {'k','K',0}, {'l','L',0}, {';',':',KEY_UP}, {'\'','"',0}, {KEY_ENTER,KEY_ENTER,0} },
    { {KEY_CTRL,KEY_CTRL,0}, {KEY_OPT,KEY_OPT,0}, {KEY_ALT,KEY_ALT,0}, {'z','Z',0}, {'x','X',0}, {'c','C',0}, {'v','V',0},
      {'b','B',0}, {'n','N',0}, {'m','M',0}, {',','<',KEY_LEFT}, {'.','>',KEY_DOWN}, {'/','?',KEY_RIGHT}, {' ',' ',0} },
};

esp_err_t keyboard_init(void)
{
    gpio_config_t g0 = {
        .pin_bit_mask = 1ULL << BOARD_BTN_G0,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    gpio_config(&g0);

    esp_err_t err = i2c_bus_add(BOARD_TCA8418_ADDR, &s_dev);
    if (err != ESP_OK) return err;
    err = i2c_reg_write(s_dev, REG_KP_GPIO1, 0x7F);      // rows 0..6 keypad
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "TCA8418 not responding");
        return err;
    }
    i2c_reg_write(s_dev, REG_KP_GPIO2, 0xFF);            // cols 0..7 keypad
    i2c_reg_write(s_dev, REG_KP_GPIO3, 0x00);
    // flush FIFO
    uint8_t ev;
    for (int i = 0; i < 16; i++) {
        if (i2c_reg_read(s_dev, REG_KEY_EVENT, &ev) != ESP_OK || ev == 0) break;
    }
    i2c_reg_write(s_dev, REG_INT_STAT, 0x03);
    i2c_reg_write(s_dev, REG_CFG, 0x01);                 // key event interrupt enable
    return ESP_OK;
}

static bool decode(uint8_t raw, key_event_t *out)
{
    bool pressed = raw & 0x80;
    int code = (raw & 0x7F) - 1;
    if (code < 0) return false;
    int r = code / 10, c = code % 10;
    int x = r * 2 + (c > 3 ? 1 : 0);   // column 0..13
    int y = c % 4;                     // row 0..3
    if (x >= 14 || y >= 4) return false;

    const keyval_t *kv = &KEYMAP[y][x];
    switch (kv->normal) {
    case KEY_FN:    s_fn = pressed; break;
    case KEY_SHIFT: s_shift = pressed; break;
    case KEY_CTRL:  s_ctrl = pressed; break;
    case KEY_ALT:   s_alt = pressed; break;
    default: break;
    }
    uint8_t key = kv->normal;
    if (s_fn && kv->fn) key = kv->fn;
    else if (s_shift) key = kv->shifted;

    *out = (key_event_t){ .key = key, .base = kv->normal, .pressed = pressed,
                          .fn = s_fn, .shift = s_shift, .ctrl = s_ctrl, .alt = s_alt };
    return true;
}

bool keyboard_poll(key_event_t *ev)
{
    bool g0 = gpio_get_level(BOARD_BTN_G0) == 0;
    if (g0 != s_g0) {
        s_g0 = g0;
        *ev = (key_event_t){ .key = KEY_G0, .base = KEY_G0, .pressed = g0 };
        return true;
    }
    if (!s_dev) return false;
    uint8_t count = 0;
    if (i2c_reg_read(s_dev, REG_KEY_LCK_EC, &count) != ESP_OK) return false;
    while ((count & 0x0F) > 0) {
        uint8_t raw = 0;
        if (i2c_reg_read(s_dev, REG_KEY_EVENT, &raw) != ESP_OK || raw == 0) break;
        count--;
        if (decode(raw, ev)) {
            i2c_reg_write(s_dev, REG_INT_STAT, 0x01);
            return true;
        }
    }
    i2c_reg_write(s_dev, REG_INT_STAT, 0x01);
    return false;
}
