#include "bf64.h"

/* Bare-metal PS/2 8042 Set-1 scancode keyboard driver (no BIOS INT 16h) */

static bool s_shift = false;
static bool s_ctrl  = false;
static bool s_caps  = false;
static bool s_e0    = false;

static const char s_map_norm[128] = {
    0,   27, '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', '-', '=', '\b', '\t',
    'q', 'w', 'e', 'r', 't', 'y', 'u', 'i', 'o', 'p', '[', ']', '\r', 0, 'a', 's',
    'd', 'f', 'g', 'h', 'j', 'k', 'l', ';', '\'', '`', 0, '\\', 'z', 'x', 'c', 'v',
    'b', 'n', 'm', ',', '.', '/', 0,   '*', 0,   ' ', 0
};

static const char s_map_shift[128] = {
    0,   27, '!', '@', '#', '$', '%', '^', '&', '*', '(', ')', '_', '+', '\b', '\t',
    'Q', 'W', 'E', 'R', 'T', 'Y', 'U', 'I', 'O', 'P', '{', '}', '\r', 0, 'A', 'S',
    'D', 'F', 'G', 'H', 'J', 'K', 'L', ':', '"', '~', 0,   '|', 'Z', 'X', 'C', 'V',
    'B', 'N', 'M', '<', '>', '?', 0,   '*', 0,   ' ', 0
};

static uint16_t decode_nav_sc(uint8_t sc) {
    if (sc == 0x47) return KEY_HOME;
    if (sc == 0x48) return KEY_UP;
    if (sc == 0x49) return KEY_PGUP;
    if (sc == 0x4B) return KEY_LEFT;
    if (sc == 0x4D) return KEY_RIGHT;
    if (sc == 0x4F) return KEY_END;
    if (sc == 0x50) return KEY_DOWN;
    if (sc == 0x51) return KEY_PGDN;
    if (sc == 0x53) return KEY_DEL;
    return KEY_NONE;
}

static uint16_t decode_scancode(uint8_t sc) {
    if (sc == 0xE0) {
        s_e0 = true;
        return KEY_NONE;
    }
    if (s_e0) {
        s_e0 = false;
        if (sc == 0x1D) { s_ctrl = true;  return KEY_NONE; }
        if (sc == 0x9D) { s_ctrl = false; return KEY_NONE; }
        if (sc & 0x80) return KEY_NONE;
        uint16_t nav = decode_nav_sc(sc);
        if (nav != KEY_NONE) return nav;
        if (sc == 0x1C) return KEY_ENTER;
        if (sc == 0x35) return '/';
        return KEY_NONE;
    }

    if (sc == 0x2A || sc == 0x36) { s_shift = true;  return KEY_NONE; }
    if (sc == 0xAA || sc == 0xB6) { s_shift = false; return KEY_NONE; }
    if (sc == 0x1D)               { s_ctrl  = true;  return KEY_NONE; }
    if (sc == 0x9D)               { s_ctrl  = false; return KEY_NONE; }
    if (sc == 0x3A)               { s_caps = !s_caps; return KEY_NONE; }
    if (sc & 0x80) return KEY_NONE;

    if (sc == 0x3B) return KEY_F1;
    if (sc == 0x3C) return KEY_F2;
    if (sc == 0x3D) return KEY_F3;
    if (sc == 0x3E) return KEY_F4;

    /* Also accept numeric keypad navigation when NumLock is off */
    uint16_t nav = decode_nav_sc(sc);
    if (nav != KEY_NONE) return nav;

    if (sc < 128) {
        char ch = s_shift ? s_map_shift[sc] : s_map_norm[sc];
        if (s_ctrl) {
            char up = k_toupper(ch);
            if (up >= 'A' && up <= 'Z') return (uint16_t)(up - 'A' + 1);
        }
        if (s_caps && ch >= 'a' && ch <= 'z') ch -= 32;
        else if (s_caps && ch >= 'A' && ch <= 'Z') ch += 32;
        return (uint16_t)(uint8_t)ch;
    }
    return KEY_NONE;
}

uint16_t kbd_getkey(void) {
    for (;;) {
        uint8_t st = inb(0x64);
        if (st & 0x01) {
            uint8_t sc = inb(0x60);
            if (st & 0x20) continue; /* Drain & ignore PS/2 AUX mouse byte */
            uint16_t k = decode_scancode(sc);
            if (k != KEY_NONE) return k;
        }
    }
}

bool kbd_check_esc(void) {
    for (;;) {
        uint8_t st = inb(0x64);
        if (!(st & 0x01)) return false;
        uint8_t sc = inb(0x60);
        if (st & 0x20) continue;
        uint16_t k = decode_scancode(sc);
        if (k == KEY_ESC) return true;
    }
}

void kbd_flush(void) {
    while (inb(0x64) & 0x01) {
        (void)inb(0x60);
    }
}
