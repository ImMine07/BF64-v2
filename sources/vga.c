#include "bf64.h"

#define VGA_COLS 80
#define VGA_ROWS 25

static volatile uint16_t *const VGA_MEM = (volatile uint16_t *)0x000B8000U;
static int  s_row = 0;
static int  s_col = 0;
static bool s_con_black = false;

static uint8_t shell_cur_attr(void) {
    if (s_con_black) return CON_TEXT;
    return (g_shell_mode == 0) ? SHELL_CLASSIC_ATTR : SHELL_EXT_ATTR;
}

void vga_cursor_enable(bool on) {
    if (on) {
        outb(0x3D4, 0x0A);
        outb(0x3D5, 13);
        outb(0x3D4, 0x0B);
        outb(0x3D5, 15);
    } else {
        outb(0x3D4, 0x0A);
        outb(0x3D5, 0x20);
    }
}

void vga_cursor_set(int row, int col) {
    if (row < 0) row = 0;
    if (row >= VGA_ROWS) row = VGA_ROWS - 1;
    if (col < 0) col = 0;
    if (col >= VGA_COLS) col = VGA_COLS - 1;
    uint16_t pos = (uint16_t)(row * VGA_COLS + col);
    outb(0x3D4, 0x0F);
    outb(0x3D5, (uint8_t)(pos & 0xFF));
    outb(0x3D4, 0x0E);
    outb(0x3D5, (uint8_t)((pos >> 8) & 0xFF));
}

void vga_fill_rect(int r0, int c0, int r1, int c1, char ch, uint8_t attr) {
    if (r0 < 0) r0 = 0;
    if (c0 < 0) c0 = 0;
    if (r1 >= VGA_ROWS) r1 = VGA_ROWS - 1;
    if (c1 >= VGA_COLS) c1 = VGA_COLS - 1;
    if (r0 > r1 || c0 > c1) return;
    uint16_t cell = ((uint16_t)attr << 8) | (uint8_t)ch;
    uint32_t pair = (uint32_t)cell | ((uint32_t)cell << 16);
    for (int r = r0; r <= r1; r++) {
        volatile uint16_t *rowp = VGA_MEM + r * VGA_COLS + c0;
        int n = c1 - c0 + 1;
        if (((uintptr_t)rowp & 2U) && n > 0) {
            *rowp++ = cell;
            n--;
        }
        volatile uint32_t *p32 = (volatile uint32_t *)rowp;
        int pairs = n >> 1;
        for (int i = 0; i < pairs; i++) p32[i] = pair;
        if (n & 1) ((volatile uint16_t *)(p32 + pairs))[0] = cell;
    }
}

void vga_draw_box(int r0, int c0, int r1, int c1, uint8_t border_attr, uint8_t fill_attr) {
    vga_fill_rect(r0 + 1, c0 + 1, r1 - 1, c1 - 1, ' ', fill_attr);
    uint16_t h = ((uint16_t)border_attr << 8) | 0xCD;
    uint16_t v = ((uint16_t)border_attr << 8) | 0xBA;
    VGA_MEM[r0 * VGA_COLS + c0] = ((uint16_t)border_attr << 8) | 0xC9;
    VGA_MEM[r0 * VGA_COLS + c1] = ((uint16_t)border_attr << 8) | 0xBB;
    VGA_MEM[r1 * VGA_COLS + c0] = ((uint16_t)border_attr << 8) | 0xC8;
    VGA_MEM[r1 * VGA_COLS + c1] = ((uint16_t)border_attr << 8) | 0xBC;
    for (int c = c0 + 1; c < c1; c++) {
        VGA_MEM[r0 * VGA_COLS + c] = h;
        VGA_MEM[r1 * VGA_COLS + c] = h;
    }
    for (int r = r0 + 1; r < r1; r++) {
        VGA_MEM[r * VGA_COLS + c0] = v;
        VGA_MEM[r * VGA_COLS + c1] = v;
    }
}

void vga_print_at(int row, int col, const char *s, uint8_t attr) {
    int r = row, c = col;
    uint16_t hi = (uint16_t)attr << 8;
    while (*s && r < VGA_ROWS) {
        if (*s == '\n') {
            r++;
            c = col;
        } else {
            if (c >= 0 && c < VGA_COLS && r >= 0) {
                VGA_MEM[r * VGA_COLS + c] = hi | (uint8_t)(*s);
            }
            c++;
        }
        s++;
    }
}

void vga_print_center(int row, const char *s, uint8_t attr) {
    int len = (int)k_strlen(s);
    int col = (VGA_COLS - len) / 2;
    if (col < 0) col = 0;
    vga_print_at(row, col, s, attr);
}

void vga_init_console_black(void) {
    vga_fill_rect(0, 0, VGA_ROWS - 1, VGA_COLS - 1, ' ', CON_TEXT);
    vga_cursor_enable(false);
    s_row = 0;
    s_col = 0;
    s_con_black = true;
}

void vga_shell_reset_attr(void) {
    s_con_black = false;
}

void vga_init_shell(void) {
    s_con_black = false;
    vga_fill_rect(0, 0, VGA_ROWS - 1, VGA_COLS - 1, ' ', shell_cur_attr());
    s_row = 0;
    s_col = 0;
    vga_cursor_enable(true);
    vga_cursor_set(0, 0);
}

static void shell_scroll(void) {
    volatile uint32_t *dst = (volatile uint32_t *)VGA_MEM;
    volatile uint32_t *src = (volatile uint32_t *)(VGA_MEM + VGA_COLS);
    for (int i = 0; i < ((VGA_ROWS - 1) * VGA_COLS) / 2; i++) {
        dst[i] = src[i];
    }
    uint16_t blank = ((uint16_t)shell_cur_attr() << 8) | ' ';
    uint32_t pair = (uint32_t)blank | ((uint32_t)blank << 16);
    volatile uint32_t *last = (volatile uint32_t *)(VGA_MEM + (VGA_ROWS - 1) * VGA_COLS);
    for (int i = 0; i < VGA_COLS / 2; i++) {
        last[i] = pair;
    }
    s_row = VGA_ROWS - 1;
}

static void shell_putc_raw(char c) {
    if (c == '\r') {
        s_col = 0;
    } else if (c == '\n') {
        s_col = 0;
        s_row++;
        if (s_row >= VGA_ROWS) shell_scroll();
    } else {
        VGA_MEM[s_row * VGA_COLS + s_col] = ((uint16_t)shell_cur_attr() << 8) | (uint8_t)c;
        s_col++;
        if (s_col >= VGA_COLS) {
            s_col = 0;
            s_row++;
            if (s_row >= VGA_ROWS) shell_scroll();
        }
    }
}

void vga_shell_putchar(char c) {
    shell_putc_raw(c);
    vga_cursor_set(s_row, s_col);
}

void vga_shell_puts(const char *s) {
    while (*s) shell_putc_raw(*s++);
    vga_cursor_set(s_row, s_col);
}

void vga_shell_put_u32(uint32_t v) {
    char buf[16];
    k_u32_to_str(v, buf);
    vga_shell_puts(buf);
}

void vga_shell_put_u32_pad(uint32_t v, int width) {
    char buf[16];
    k_u32_to_str(v, buf);
    int len = 0;
    while (buf[len]) shell_putc_raw(buf[len++]);
    while (len < width) {
        shell_putc_raw(' ');
        len++;
    }
    vga_cursor_set(s_row, s_col);
}

void vga_shell_backspace(void) {
    if (s_col > 0) {
        s_col--;
    } else if (s_row > 0) {
        s_row--;
        s_col = VGA_COLS - 1;
    }
    VGA_MEM[s_row * VGA_COLS + s_col] = ((uint16_t)shell_cur_attr() << 8) | ' ';
    vga_cursor_set(s_row, s_col);
}

void vga_print_shell_banner(void) {
    if (g_shell_mode == 0) {
        vga_shell_puts("             **** BF64 " BF64_VERSION " ****\n\n");
        vga_shell_puts("         32-BIT PROTECTED MODE   BFFS   16K PROGRAM RAM\n\n");
    } else {
        vga_shell_puts("BF64 Operating System [" BF64_VERSION "]\n");
        vga_shell_puts("Type HELP for a list of commands.\n");
    }
}
