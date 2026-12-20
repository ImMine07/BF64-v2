#include "bf64.h"

/* =========================================================================
 * BF64 v2.0 Dual Brainfuck Execution Engine (32-bit Protected Mode)
 *   - Classic Mode (default): direct 1:1 interpreter
 *   - Optimize Mode: bfint.cpp 3-pass IR compiler (RLE + CLEAR/MUL/SCAN + O(1) JZ/JNZ)
 * ========================================================================= */

typedef enum {
    OP_END = 0,
    OP_ADD,
    OP_MOVE,
    OP_CLEAR,
    OP_MUL,
    OP_SCAN,
    OP_OUT,
    OP_IN,
    OP_JZ,
    OP_JNZ
} OpKind;

typedef struct {
    uint8_t  kind;
    uint8_t  arg2;      /* 8-bit add delta / mul factor */
    uint16_t arg1;      /* 16-bit tape offset / stride / jump target */
} BfOp;

typedef struct {
    uint16_t off;
    uint8_t  delta;
    uint8_t  pad;
} LoopDelta;

static BfOp      s_ir[OPT_IR_MAX_OPS];
static uint16_t  s_stk[OPT_STK_MAX];
static LoopDelta s_map[OPT_MAP_MAX];

/* Returns: 0 = OK, 1 = Syntax error, 2 = IR buffer overflow (fallback to Classic) */
static int bf_compile_opt(const char *src, uint32_t *out_ops) {
    /* Pass 1: RLE contraction (+- and <>) + bracket validation */
    uint32_t p1 = 0;
    uint32_t sp = 0;
    const char *p = src;

    while (*p) {
        char c = *p;
        if (c == '+' || c == '-') {
            uint8_t delta = 0;
            while (*p) {
                if (*p == '+')      { delta++; p++; }
                else if (*p == '-') { delta--; p++; }
                else if (pak_is_bf_op(*p)) break;
                else p++;
            }
            if (delta != 0) {
                if (p1 >= OPT_IR_MAX_OPS - 1) return 2;
                s_ir[p1].kind = OP_ADD;
                s_ir[p1].arg2 = delta;
                s_ir[p1].arg1 = 0;
                p1++;
            }
        } else if (c == '>' || c == '<') {
            uint32_t mv = 0;
            while (*p) {
                if (*p == '>')      { mv++; p++; }
                else if (*p == '<') { mv--; p++; }
                else if (pak_is_bf_op(*p)) break;
                else p++;
            }
            mv &= (TAPE_SIZE - 1);
            if (mv != 0) {
                if (p1 >= OPT_IR_MAX_OPS - 1) return 2;
                s_ir[p1].kind = OP_MOVE;
                s_ir[p1].arg2 = 0;
                s_ir[p1].arg1 = (uint16_t)mv;
                p1++;
            }
        } else if (c == '.') {
            if (p1 >= OPT_IR_MAX_OPS - 1) return 2;
            s_ir[p1].kind = OP_OUT; s_ir[p1].arg2 = 0; s_ir[p1].arg1 = 0; p1++;
            p++;
        } else if (c == ',') {
            if (p1 >= OPT_IR_MAX_OPS - 1) return 2;
            s_ir[p1].kind = OP_IN; s_ir[p1].arg2 = 0; s_ir[p1].arg1 = 0; p1++;
            p++;
        } else if (c == '[') {
            if (sp >= OPT_STK_MAX || p1 >= OPT_IR_MAX_OPS - 1) return 2;
            s_stk[sp++] = (uint16_t)p1;
            s_ir[p1].kind = OP_JZ; s_ir[p1].arg2 = 0; s_ir[p1].arg1 = 0; p1++;
            p++;
        } else if (c == ']') {
            if (sp == 0) return 1;
            if (p1 >= OPT_IR_MAX_OPS - 1) return 2;
            uint16_t open_i = s_stk[--sp];
            s_ir[open_i].arg1 = (uint16_t)p1;
            s_ir[p1].kind = OP_JNZ; s_ir[p1].arg2 = 0; s_ir[p1].arg1 = open_i; p1++;
            p++;
        } else {
            p++;
        }
    }
    if (sp != 0) return 1;

    /* Pass 2 (In-Place, out <= i always holds): SCAN / CLEAR / MUL+CLEAR */
    uint32_t out = 0;
    for (uint32_t i = 0; i < p1; ) {
        if (s_ir[i].kind != OP_JZ) {
            s_ir[out++] = s_ir[i++];
            continue;
        }
        uint32_t end_i = s_ir[i].arg1;

        /* Pattern A: [>] / [<<] -> OP_SCAN */
        if (end_i == i + 2 && s_ir[i + 1].kind == OP_MOVE) {
            s_ir[out].kind = OP_SCAN;
            s_ir[out].arg2 = 0;
            s_ir[out].arg1 = s_ir[i + 1].arg1;
            out++;
            i = end_i + 1;
            continue;
        }

        /* Check simple body (only OP_ADD / OP_MOVE) */
        bool simple = true;
        for (uint32_t k = i + 1; k < end_i; k++) {
            if (s_ir[k].kind != OP_ADD && s_ir[k].kind != OP_MOVE) {
                simple = false;
                break;
            }
        }

        bool matched = false;
        if (simple) {
            uint32_t map_cnt = 0;
            uint16_t cur_off = 0;
            bool map_ok = true;
            for (uint32_t k = i + 1; k < end_i; k++) {
                if (s_ir[k].kind == OP_MOVE) {
                    cur_off = (uint16_t)((cur_off + s_ir[k].arg1) & (TAPE_SIZE - 1));
                } else {
                    bool found = false;
                    for (uint32_t m = 0; m < map_cnt; m++) {
                        if (s_map[m].off == cur_off) {
                            s_map[m].delta = (uint8_t)(s_map[m].delta + s_ir[k].arg2);
                            found = true;
                            break;
                        }
                    }
                    if (!found) {
                        if (map_cnt >= OPT_MAP_MAX) { map_ok = false; break; }
                        s_map[map_cnt].off = cur_off;
                        s_map[map_cnt].delta = s_ir[k].arg2;
                        map_cnt++;
                    }
                }
            }

            if (map_ok && cur_off == 0 && map_cnt > 0) {
                bool has_self = false;
                uint8_t self_delta = 0;
                uint32_t nz_others = 0;
                for (uint32_t m = 0; m < map_cnt; m++) {
                    if (s_map[m].off == 0) {
                        has_self = true;
                        self_delta = s_map[m].delta;
                    } else if (s_map[m].delta != 0) {
                        nz_others++;
                    }
                }
                if (has_self && nz_others == 0 && (self_delta == 0xFF || self_delta == 0x01)) {
                    s_ir[out].kind = OP_CLEAR;
                    s_ir[out].arg2 = 0;
                    s_ir[out].arg1 = 0;
                    out++;
                    i = end_i + 1;
                    matched = true;
                } else if (has_self && nz_others > 0 && self_delta == 0xFF) {
                    for (uint32_t m = 0; m < map_cnt; m++) {
                        if (s_map[m].off != 0 && s_map[m].delta != 0) {
                            s_ir[out].kind = OP_MUL;
                            s_ir[out].arg2 = s_map[m].delta;
                            s_ir[out].arg1 = s_map[m].off;
                            out++;
                        }
                    }
                    s_ir[out].kind = OP_CLEAR;
                    s_ir[out].arg2 = 0;
                    s_ir[out].arg1 = 0;
                    out++;
                    i = end_i + 1;
                    matched = true;
                }
            }
        }

        if (!matched) {
            s_ir[out++] = s_ir[i++];
        }
    }
    s_ir[out].kind = OP_END;
    s_ir[out].arg2 = 0;
    s_ir[out].arg1 = 0;

    /* Pass 3: Resolve final O(1) JZ / JNZ jump targets */
    sp = 0;
    for (uint32_t i = 0; i < out; i++) {
        if (s_ir[i].kind == OP_JZ) {
            s_stk[sp++] = (uint16_t)i;
        } else if (s_ir[i].kind == OP_JNZ) {
            uint16_t open_i = s_stk[--sp];
            s_ir[open_i].arg1 = (uint16_t)(i + 1);
            s_ir[i].arg1 = (uint16_t)(open_i + 1);
        }
    }
    if (out_ops) *out_ops = out + 1U;
    return 0;
}

static void exec_bf_opt(void) {
    k_memset(g_tape, 0, TAPE_SIZE);
    uint32_t dp = 0;
    uint32_t ip = 0;
    uint32_t jnz_ticks = 0;
    uint32_t out_ticks = 0;

    for (;;) {
        BfOp op = s_ir[ip++];
        switch (op.kind) {
            case OP_ADD:
                g_tape[dp] = (uint8_t)(g_tape[dp] + op.arg2);
                break;
            case OP_MOVE:
                dp = (dp + op.arg1) & (TAPE_SIZE - 1);
                break;
            case OP_CLEAR:
                g_tape[dp] = 0;
                break;
            case OP_MUL: {
                uint8_t v = g_tape[dp];
                if (v) {
                    uint32_t tp = (dp + op.arg1) & (TAPE_SIZE - 1);
                    g_tape[tp] = (uint8_t)(g_tape[tp] + (uint8_t)(v * op.arg2));
                }
                break;
            }
            case OP_SCAN: {
                uint32_t step = 0;
                while (g_tape[dp] != 0) {
                    dp = (dp + op.arg1) & (TAPE_SIZE - 1);
                    if ((++step & 0xFFFU) == 0 && kbd_check_esc()) {
                        vga_shell_puts("\nBREAK");
                        return;
                    }
                }
                break;
            }
            case OP_JZ:
                if (g_tape[dp] == 0) ip = op.arg1;
                break;
            case OP_JNZ:
                if (g_tape[dp] != 0) {
                    if ((++jnz_ticks & 0x3FFU) == 0 && kbd_check_esc()) {
                        vga_shell_puts("\nBREAK");
                        return;
                    }
                    ip = op.arg1;
                }
                break;
            case OP_OUT:
                if ((++out_ticks & 0x3FU) == 0 && kbd_check_esc()) {
                    vga_shell_puts("\nBREAK");
                    return;
                }
                vga_shell_putchar((char)g_tape[dp]);
                break;
            case OP_IN: {
                if (!pak_bf_read_input_char(&g_tape[dp])) return;
                break;
            }
            case OP_END:
            default:
                vga_shell_putchar('\n');
                return;
        }
    }
}

static void exec_bf_manual(const char *src) {
    /* Pre-verify bracket balance for parity with Optimize mode */
    int bal = 0;
    for (const char *q = src; *q; q++) {
        if (*q == '[') bal++;
        else if (*q == ']') {
            if (--bal < 0) { vga_shell_puts("\n?SYNTAX ERROR"); return; }
        }
    }
    if (bal != 0) { vga_shell_puts("\n?SYNTAX ERROR"); return; }

    k_memset(g_tape, 0, TAPE_SIZE);
    uint32_t dp = 0;
    uint32_t ticks = 0;
    const char *p = src;

    while (*p) {
        if ((++ticks & 0xFFFU) == 0 && kbd_check_esc()) {
            vga_shell_puts("\nBREAK");
            return;
        }
        char c = *p++;
        switch (c) {
            case '>': dp = (dp + 1) & (TAPE_SIZE - 1); break;
            case '<': dp = (dp - 1) & (TAPE_SIZE - 1); break;
            case '+': g_tape[dp]++; break;
            case '-': g_tape[dp]--; break;
            case '.': vga_shell_putchar((char)g_tape[dp]); break;
            case ',': {
                if (!pak_bf_read_input_char(&g_tape[dp])) return;
                break;
            }
            case '[':
                if (g_tape[dp] == 0) {
                    int depth = 1;
                    while (depth > 0) {
                        if (*p == 0) { vga_shell_puts("\n?SYNTAX ERROR"); return; }
                        if (*p == '[') depth++;
                        else if (*p == ']') depth--;
                        p++;
                    }
                }
                break;
            case ']':
                if (g_tape[dp] != 0) {
                    p--;
                    int depth = 1;
                    while (depth > 0) {
                        if (p == src) { vga_shell_puts("\n?SYNTAX ERROR"); return; }
                        p--;
                        if (*p == ']') depth++;
                        else if (*p == '[') depth--;
                    }
                    p++;
                }
                break;
            default:
                break;
        }
    }
    vga_shell_putchar('\n');
}

void exec_bf(const char *src) {
    if (g_vm_opt_mode == 0) {
        exec_bf_manual(src);
        return;
    }
    uint32_t op_cnt = 0;
    int rc = bf_compile_opt(src, &op_cnt);
    if (rc == 1) {
        vga_shell_puts("\n?SYNTAX ERROR");
        return;
    }
    if (rc == 2) {
        exec_bf_manual(src);
        return;
    }
    exec_bf_opt();
}

void exec_bf_cached(const char *src, uint32_t src_size, uint32_t src_checksum,
                    const DriveInfo *di, const char *bfc_name) {
    if (g_vm_opt_mode == 0) {
        exec_bf_manual(src);
        return;
    }

    bool use_cache = (g_bfc_cache_mode != 0 && di && di->fs_type == FS_BFFS &&
                      bfc_name && bfc_name[0] != 0);
    if (use_cache) {
        BfcHeader hdr;
        if (fs_bfc_load(di, bfc_name, &hdr, s_ir, sizeof(s_ir)) &&
            hdr.magic == BFC_MAGIC &&
            hdr.version == BFC_VERSION &&
            hdr.src_size == src_size &&
            hdr.src_checksum == src_checksum &&
            hdr.op_count >= 1U && hdr.op_count <= OPT_IR_MAX_OPS &&
            s_ir[hdr.op_count - 1U].kind == OP_END) {
            exec_bf_opt();
            return;
        }
    }

    uint32_t op_cnt = 0;
    int rc = bf_compile_opt(src, &op_cnt);
    if (rc == 1) {
        vga_shell_puts("\n?SYNTAX ERROR");
        return;
    }
    if (rc == 2) {
        exec_bf_manual(src);
        return;
    }

    if (use_cache && op_cnt >= 1U && op_cnt <= OPT_IR_MAX_OPS) {
        BfcHeader hdr;
        hdr.magic        = BFC_MAGIC;
        hdr.version      = BFC_VERSION;
        hdr.src_size     = src_size;
        hdr.src_checksum = src_checksum;
        hdr.op_count     = op_cnt;
        /* Ignore cache write failure (disk full / I/O error): RUN still executes normally */
        (void)fs_bfc_save(di, bfc_name, &hdr, s_ir, op_cnt * (uint32_t)sizeof(BfOp));
    }
    exec_bf_opt();
}
