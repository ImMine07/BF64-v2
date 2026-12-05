#include "../pak/pak_abi.h"
#include "editstat_abi.h"

/* =========================================================================
 * BF64 Text Editor - External 32-bit Application (BF64APP)
 *   - Demonstrates Hybrid Static + Dynamic PAK Linking:
 *     1) Dynamically binds kernel's static packs: tui.pak, vga.pak, kbd.pak,
 *        memstr.pak, fs.pak via BF64PakRegistry->get()
 *     2) Dynamically loads external DLL editstat.pak from disk via
 *        BF64PakRegistry->load_disk()
 *   - Supports Arrow keys (Up/Down/Left/Right), Home/End/PgUp/PgDn,
 *     Insert/Backspace/Delete/Enter/Tab, F1 Stats, F2 Clear, F3 PAK Info, ESC Exit
 * ========================================================================= */

#define ED_MAX_LINES   160
#define ED_MAX_COLS    75
#define ED_VIEW_TOP    2
#define ED_VIEW_ROWS   20
#define ED_GUTTER_W    4

#define ED_ATTR_TEXT   0x1F /* Bright white on blue */
#define ED_ATTR_GUT    0x1B /* Bright cyan on blue */
#define ED_ATTR_GUT_A  0x1E /* Yellow on blue (active line number) */
#define ED_ATTR_INFO   0x1E

static const TuiPakApi      *s_tui;
static const VgaPakApi      *s_vga;
static const KbdPakApi      *s_kbd;
static const MemStrPakApi   *s_ms;
static const FsPakApi       *s_fs;
static const EditStatPakApi *s_stat;

static char    s_lines[ED_MAX_LINES][ED_MAX_COLS + 1];
static uint8_t s_len[ED_MAX_LINES];
static int     s_line_cnt;
static int     s_cur_row;
static int     s_cur_col;
static int     s_pref_col;
static int     s_top_row;
static bool    s_modified;

static char    s_flat[16384];
static uint8_t s_sec0[512];

/* --- Document Manipulation Helpers --- */

static void ed_clear_doc(void) {
    s_ms->memset(s_lines, 0, sizeof(s_lines));
    s_ms->memset(s_len, 0, sizeof(s_len));
    s_line_cnt = 1;
    s_cur_row  = 0;
    s_cur_col  = 0;
    s_pref_col = 0;
    s_top_row  = 0;
    s_modified = false;
}

static void ed_set_line(int row, const char *text) {
    if (row < 0 || row >= ED_MAX_LINES) return;
    int n = 0;
    while (text[n] && n < ED_MAX_COLS) {
        s_lines[row][n] = text[n];
        n++;
    }
    s_lines[row][n] = 0;
    s_len[row] = (uint8_t)n;
}

static void ed_load_welcome(void) {
    ed_clear_doc();
    static const char *const welcome[] = {
        "BF64 v2.0 Text Editor  (External 32-bit Application)",
        "",
        "Powered by the BF64 Hybrid Static + Dynamic PAK Runtime:",
        "  * Kernel Static Export : tui.pak, vga.pak, kbd.pak, memstr.pak",
        "  * Dynamic Disk Module  : editstat.pak (loaded at 0x00058000)",
        "",
        "Keyboard Shortcuts:",
        "  Arrows / Home / End / PgUp / PgDn : Navigate document",
        "  Enter / Backspace / Del / Tab     : Edit text   |  Ctrl+K : Del line",
        "  F1 (Ctrl+T) : Document Statistics (via dynamic editstat.pak)",
        "  F2 (Ctrl+N) : New / Clear Buffer  |  F3 : View Loaded PAKs",
        "  ESC (Ctrl+Q): Exit cleanly to BF64 v2.0 Shell"
    };
    int count = (int)(sizeof(welcome) / sizeof(welcome[0]));
    s_line_cnt = count;
    for (int i = 0; i < count; i++) {
        ed_set_line(i, welcome[i]);
    }
    s_cur_row = 0;
    s_cur_col = 0;
    s_pref_col = 0;
    s_modified = false;
}

static void ed_ensure_visible(void) {
    if (s_cur_row < s_top_row) {
        s_top_row = s_cur_row;
    } else if (s_cur_row >= s_top_row + ED_VIEW_ROWS) {
        s_top_row = s_cur_row - ED_VIEW_ROWS + 1;
    }
    if (s_top_row < 0) s_top_row = 0;
}

static void ed_move_left(void) {
    if (s_cur_col > 0) {
        s_cur_col--;
    } else if (s_cur_row > 0) {
        s_cur_row--;
        s_cur_col = s_len[s_cur_row];
    }
    s_pref_col = s_cur_col;
}

static void ed_move_right(void) {
    if (s_cur_col < s_len[s_cur_row]) {
        s_cur_col++;
    } else if (s_cur_row + 1 < s_line_cnt) {
        s_cur_row++;
        s_cur_col = 0;
    }
    s_pref_col = s_cur_col;
}

static void ed_move_vertical(int delta) {
    int nr = s_cur_row + delta;
    if (nr < 0) nr = 0;
    if (nr >= s_line_cnt) nr = s_line_cnt - 1;
    s_cur_row = nr;
    s_cur_col = (s_pref_col <= s_len[s_cur_row]) ? s_pref_col : s_len[s_cur_row];
}

static void ed_insert_char(char ch) {
    int len = s_len[s_cur_row];
    if (len >= ED_MAX_COLS) return;
    for (int i = len; i >= s_cur_col; i--) {
        s_lines[s_cur_row][i + 1] = s_lines[s_cur_row][i];
    }
    s_lines[s_cur_row][s_cur_col] = ch;
    s_len[s_cur_row] = (uint8_t)(len + 1);
    s_cur_col++;
    s_pref_col = s_cur_col;
    s_modified = true;
}

static void ed_insert_newline(void) {
    if (s_line_cnt >= ED_MAX_LINES) return;
    for (int r = s_line_cnt; r > s_cur_row + 1; r--) {
        s_ms->memcpy(s_lines[r], s_lines[r - 1], ED_MAX_COLS + 1);
        s_len[r] = s_len[r - 1];
    }
    s_line_cnt++;

    int old_len = s_len[s_cur_row];
    int tail = old_len - s_cur_col;
    if (tail > 0) {
        s_ms->memcpy(s_lines[s_cur_row + 1], s_lines[s_cur_row] + s_cur_col, (size_t)tail);
    }
    s_lines[s_cur_row + 1][tail] = 0;
    s_len[s_cur_row + 1] = (uint8_t)tail;

    s_lines[s_cur_row][s_cur_col] = 0;
    s_len[s_cur_row] = (uint8_t)s_cur_col;

    s_cur_row++;
    s_cur_col = 0;
    s_pref_col = 0;
    s_modified = true;
}

static void ed_backspace(void) {
    if (s_cur_col > 0) {
        int len = s_len[s_cur_row];
        for (int i = s_cur_col - 1; i < len; i++) {
            s_lines[s_cur_row][i] = s_lines[s_cur_row][i + 1];
        }
        s_len[s_cur_row] = (uint8_t)(len - 1);
        s_cur_col--;
        s_pref_col = s_cur_col;
        s_modified = true;
    } else if (s_cur_row > 0) {
        int prev_len = s_len[s_cur_row - 1];
        int cur_len  = s_len[s_cur_row];
        if (prev_len + cur_len > ED_MAX_COLS) return;
        if (cur_len > 0) {
            s_ms->memcpy(s_lines[s_cur_row - 1] + prev_len, s_lines[s_cur_row], (size_t)cur_len);
        }
        s_lines[s_cur_row - 1][prev_len + cur_len] = 0;
        s_len[s_cur_row - 1] = (uint8_t)(prev_len + cur_len);

        for (int r = s_cur_row; r + 1 < s_line_cnt; r++) {
            s_ms->memcpy(s_lines[r], s_lines[r + 1], ED_MAX_COLS + 1);
            s_len[r] = s_len[r + 1];
        }
        s_line_cnt--;
        s_cur_row--;
        s_cur_col = prev_len;
        s_pref_col = s_cur_col;
        s_modified = true;
    }
}

static void ed_delete(void) {
    int len = s_len[s_cur_row];
    if (s_cur_col < len) {
        for (int i = s_cur_col; i < len; i++) {
            s_lines[s_cur_row][i] = s_lines[s_cur_row][i + 1];
        }
        s_len[s_cur_row] = (uint8_t)(len - 1);
        s_modified = true;
    } else if (s_cur_row + 1 < s_line_cnt) {
        int next_len = s_len[s_cur_row + 1];
        if (len + next_len > ED_MAX_COLS) return;
        if (next_len > 0) {
            s_ms->memcpy(s_lines[s_cur_row] + len, s_lines[s_cur_row + 1], (size_t)next_len);
        }
        s_lines[s_cur_row][len + next_len] = 0;
        s_len[s_cur_row] = (uint8_t)(len + next_len);

        for (int r = s_cur_row + 1; r + 1 < s_line_cnt; r++) {
            s_ms->memcpy(s_lines[r], s_lines[r + 1], ED_MAX_COLS + 1);
            s_len[r] = s_len[r + 1];
        }
        s_line_cnt--;
        s_modified = true;
    }
}

static void ed_delete_line(void) {
    if (s_line_cnt <= 1) {
        s_lines[0][0] = 0;
        s_len[0] = 0;
        s_cur_col = 0;
        s_pref_col = 0;
        s_modified = true;
        return;
    }
    for (int r = s_cur_row; r + 1 < s_line_cnt; r++) {
        s_ms->memcpy(s_lines[r], s_lines[r + 1], ED_MAX_COLS + 1);
        s_len[r] = s_len[r + 1];
    }
    s_line_cnt--;
    if (s_cur_row >= s_line_cnt) s_cur_row = s_line_cnt - 1;
    if (s_cur_col > s_len[s_cur_row]) s_cur_col = s_len[s_cur_row];
    s_pref_col = s_cur_col;
    s_modified = true;
}

static uint32_t ed_flatten(void) {
    uint32_t pos = 0;
    for (int r = 0; r < s_line_cnt; r++) {
        int len = s_len[r];
        if (pos + (uint32_t)len + 2U >= sizeof(s_flat)) break;
        if (len > 0) {
            s_ms->memcpy(s_flat + pos, s_lines[r], (size_t)len);
            pos += (uint32_t)len;
        }
        if (r + 1 < s_line_cnt) {
            s_flat[pos++] = '\n';
        }
    }
    s_flat[pos] = 0;
    return pos;
}

/* --- TUI Rendering (100% via dynamic tui.pak & vga.pak) --- */

static void ed_draw_line_row(int screen_r, int doc_r) {
    s_vga->fill_rect(screen_r, 0, screen_r, 79, ' ', ED_ATTR_TEXT);
    if (doc_r >= s_line_cnt) {
        s_vga->print_at(screen_r, 0, "  ~", ED_ATTR_GUT);
        return;
    }
    char gbuf[6];
    uint32_t num = (uint32_t)(doc_r + 1);
    gbuf[0] = (num >= 100U) ? (char)('0' + (num / 100U) % 10U) : ' ';
    gbuf[1] = (num >= 10U)  ? (char)('0' + (num / 10U) % 10U)  : ' ';
    gbuf[2] = (char)('0' + (num % 10U));
    gbuf[3] = (char)0xB3; /* Vertical separator bar */
    gbuf[4] = 0;
    s_vga->print_at(screen_r, 0, gbuf, (doc_r == s_cur_row) ? ED_ATTR_GUT_A : ED_ATTR_GUT);
    s_vga->print_at(screen_r, ED_GUTTER_W, s_lines[doc_r], ED_ATTR_TEXT);
}

static void ed_draw_info_bar(void) {
    s_vga->fill_rect(22, 0, 22, 79, (char)0xC4, SM_TEXT);
    s_vga->fill_rect(23, 0, 23, 79, ' ', SM_TEXT);

    char info[80];
    int pos = 0;
    info[0] = 0;
    s_ms->sb_append(info, &pos, (int)sizeof(info), " Ln ");
    s_ms->sb_u32(info, &pos, (int)sizeof(info), (uint32_t)(s_cur_row + 1));
    s_ms->sb_char(info, &pos, (int)sizeof(info), '/');
    s_ms->sb_u32(info, &pos, (int)sizeof(info), (uint32_t)s_line_cnt);
    s_ms->sb_append(info, &pos, (int)sizeof(info), "  Col ");
    s_ms->sb_u32(info, &pos, (int)sizeof(info), (uint32_t)(s_cur_col + 1));
    s_ms->sb_append(info, &pos, (int)sizeof(info), s_modified ? " [MOD]  | " : "        | ");
    s_ms->sb_append(info, &pos, (int)sizeof(info),
                    s_stat ? "PAKs: tui.pak + editstat.pak [OK]"
                           : "PAKs: tui.pak [OK]");
    s_vga->print_at(23, 0, info, ED_ATTR_INFO);
}

static void ed_redraw_all(void) {
    s_tui->draw_base("BF64 v2.0 - Text Editor",
                     "Arrows=Move  Ctrl+K=DelLn  F1=Stats  F2=Clear  F3=PAKs  ESC=Exit");
    for (int i = 0; i < ED_VIEW_ROWS; i++) {
        ed_draw_line_row(ED_VIEW_TOP + i, s_top_row + i);
    }
    ed_draw_info_bar();
    s_vga->cursor_enable(true);
    s_vga->cursor_set(ED_VIEW_TOP + (s_cur_row - s_top_row), ED_GUTTER_W + s_cur_col);
}

static void ed_show_stats(void) {
    s_tui->draw_dialog("Document Statistics (editstat.pak)");
    if (!s_stat) {
        s_tui->notice("Dynamic module editstat.pak was not loaded.", SM_RED,
                      "Run from the bf64_edit.img disk to enable stats.", SM_YEL);
        return;
    }
    uint32_t len = ed_flatten();
    EditStats st;
    s_stat->analyze(s_flat, len, &st);

    char l1[64], l2[64];
    int p = 0; l1[0] = 0;
    s_ms->sb_append(l1, &p, (int)sizeof(l1), "Lines: ");
    s_ms->sb_u32(l1, &p, (int)sizeof(l1), st.lines);
    s_ms->sb_append(l1, &p, (int)sizeof(l1), "   Words: ");
    s_ms->sb_u32(l1, &p, (int)sizeof(l1), st.words);
    s_ms->sb_append(l1, &p, (int)sizeof(l1), "   Chars: ");
    s_ms->sb_u32(l1, &p, (int)sizeof(l1), st.chars);

    p = 0; l2[0] = 0;
    s_ms->sb_append(l2, &p, (int)sizeof(l2), "Brainfuck Ops (via bfutil.pak): ");
    s_ms->sb_u32(l2, &p, (int)sizeof(l2), st.bf_ops);

    s_tui->notice(l1, SM_GRN, l2, SM_YEL);
}

static void ed_show_paks(const BF64PakRegistry *reg) {
    s_tui->draw_dialog("Loaded PAK Modules");
    s_tui->clear_dialog();
    s_vga->print_center(7, "Active modules in BF64PakRegistry (@ 0x000600):", SM_YEL);
    char nm[16];
    uint32_t flags = 0, ver = 0;
    int row = 9;
    for (uint32_t i = 0; reg->list(i, nm, &flags, &ver) && row <= 18; i++) {
        char line[56];
        int p = 0; line[0] = 0;
        s_ms->sb_append(line, &p, (int)sizeof(line), nm);
        while (p < 16) s_ms->sb_char(line, &p, (int)sizeof(line), ' ');
        s_ms->sb_append(line, &p, (int)sizeof(line),
                        (flags & PAK_FLAG_DYNAMIC) ? "[DYNAMIC DLL] ABI v"
                                                   : "[STATIC EXP]  ABI v");
        s_ms->sb_u32(line, &p, (int)sizeof(line), ver);
        s_vga->print_at(row++, 14, line, (flags & PAK_FLAG_DYNAMIC) ? SM_GRN : SM_TEXT);
    }
    s_tui->draw_status("Press any key to return to editor.");
    (void)s_kbd->getkey();
}

/* --- External App Entry Point (placed at offset 0 via .entry section) --- */

__attribute__((section(".entry")))
int app_main(const BF64PakRegistry *reg, uint8_t dev_id) {
    if (!reg || reg->magic != BF64_PAK_REG_MAGIC) return -1;

    /* 1) Dynamically bind kernel's statically-linked packs */
    s_tui  = (const TuiPakApi *)reg->get("tui.pak");
    s_vga  = (const VgaPakApi *)reg->get("vga.pak");
    s_kbd  = (const KbdPakApi *)reg->get("kbd.pak");
    s_ms   = (const MemStrPakApi *)reg->get("memstr.pak");
    s_fs   = (const FsPakApi *)reg->get("fs.pak");
    if (!s_tui || !s_vga || !s_kbd || !s_ms || !s_fs) return -2;

    /* 2) Dynamically load standalone editstat.pak DLL from disk if bundled */
    s_stat = (const EditStatPakApi *)reg->get("editstat.pak");
    if (!s_stat && s_fs->read_raw_sector(dev_id, 0, s_sec0)) {
        const Bf64AppHeader *hdr = (const Bf64AppHeader *)(const void *)s_sec0;
        if (hdr->extra_pak_lba > 0) {
            s_stat = (const EditStatPakApi *)reg->load_disk(dev_id, hdr->extra_pak_lba, hdr->extra_pak_secs);
        }
    }

    ed_load_welcome();
    ed_redraw_all();

    for (;;) {
        uint16_t k = s_kbd->getkey();
        int prev_top = s_top_row;
        int prev_row = s_cur_row;
        bool need_full = false;
        bool line_dirty = false;

        if (k == KEY_ESC || k == 0x11 /* Ctrl+Q */) {
            if (!s_modified) break;
            if (s_tui->confirm_window("BF64 v2.0 - Text Editor", "Exit Text Editor",
                                      "The current document has unsaved changes.",
                                      "Exiting will discard the editor buffer.",
                                      "Discard changes and return to shell? [Y/N]",
                                      "Y=Exit to Shell   N/ESC=Keep Editing")) {
                break;
            }
            ed_redraw_all();
            continue;
        } else if (k == KEY_F1 || k == 0x14 /* Ctrl+T */) {
            ed_show_stats();
            ed_redraw_all();
            continue;
        } else if (k == KEY_F2 || k == 0x0E /* Ctrl+N */) {
            if (s_tui->confirm_window("BF64 v2.0 - Text Editor", "New Document",
                                      "Clear all text in the current buffer?",
                                      "This action cannot be undone.",
                                      "Start a blank document? [Y/N]",
                                      "Y=Clear Buffer   N/ESC=Cancel")) {
                ed_clear_doc();
            }
            ed_redraw_all();
            continue;
        } else if (k == KEY_F3) {
            ed_show_paks(reg);
            ed_redraw_all();
            continue;
        } else if (k == 0x0B /* Ctrl+K */) {
            ed_delete_line();
            need_full = true;
        } else if (k == KEY_LEFT) {
            ed_move_left();
        } else if (k == KEY_RIGHT) {
            ed_move_right();
        } else if (k == KEY_UP) {
            ed_move_vertical(-1);
        } else if (k == KEY_DOWN) {
            ed_move_vertical(1);
        } else if (k == KEY_HOME) {
            s_cur_col = 0;
            s_pref_col = 0;
        } else if (k == KEY_END) {
            s_cur_col = s_len[s_cur_row];
            s_pref_col = s_cur_col;
        } else if (k == KEY_PGUP) {
            ed_move_vertical(-(ED_VIEW_ROWS - 2));
        } else if (k == KEY_PGDN) {
            ed_move_vertical(ED_VIEW_ROWS - 2);
        } else if (k == KEY_ENTER) {
            ed_insert_newline();
            need_full = true;
        } else if (k == KEY_BS) {
            int old_cnt = s_line_cnt;
            ed_backspace();
            if (s_line_cnt != old_cnt) need_full = true;
            else line_dirty = true;
        } else if (k == KEY_DEL) {
            int old_cnt = s_line_cnt;
            ed_delete();
            if (s_line_cnt != old_cnt) need_full = true;
            else line_dirty = true;
        } else if (k == KEY_TAB) {
            int spaces = 4 - (s_cur_col & 3);
            while (spaces-- > 0) ed_insert_char(' ');
            line_dirty = true;
        } else if (k >= 0x20 && k <= 0x7E) {
            ed_insert_char((char)k);
            line_dirty = true;
        }

        ed_ensure_visible();
        if (need_full || s_top_row != prev_top) {
            for (int i = 0; i < ED_VIEW_ROWS; i++) {
                ed_draw_line_row(ED_VIEW_TOP + i, s_top_row + i);
            }
        } else {
            if (prev_row != s_cur_row && prev_row >= s_top_row && prev_row < s_top_row + ED_VIEW_ROWS) {
                ed_draw_line_row(ED_VIEW_TOP + (prev_row - s_top_row), prev_row);
            }
            if (line_dirty || prev_row != s_cur_row) {
                ed_draw_line_row(ED_VIEW_TOP + (s_cur_row - s_top_row), s_cur_row);
            }
        }
        ed_draw_info_bar();
        s_vga->cursor_set(ED_VIEW_TOP + (s_cur_row - s_top_row), ED_GUTTER_W + s_cur_col);
    }

    s_vga->cursor_enable(true);
    return 0;
}
