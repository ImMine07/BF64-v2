#include "bf64.h"

/* =========================================================================
 * BF64 b2.2 (32-bit Protected Mode) Kernel Main, POST, Line Editor & Shell
 * ========================================================================= */

const Bf64VerStamp g_bf64_ver_stamp __attribute__((section(".rodata.bf64_ver"), used)) = {
    BF64_VER_MAGIC,
    BF64_VER_MAJOR,
    BF64_VER_MINOR,
    BF64_BUILD_YEAR,
    BF64_BUILD_SEQ,
    0
};

BootInfo g_boot_info;
uint8_t  g_vm_opt_mode    = 0;      /* 0 = Classic (default), 1 = Optimize */
uint8_t  g_bfc_cache_mode = 0;      /* 0 = OFF, 1 = ON (default follows g_vm_opt_mode) */
uint8_t  g_shell_mode     = 0;      /* 0 = Classic Blue (default), 1 = Extended B/W */
char     g_cur_drive      = 'C';    /* Current working drive (default C:) */
uint8_t  g_prog_ram[PROG_RAM_SIZE];
uint8_t  g_exec_buf[EXEC_BUF_SIZE];
uint8_t  g_tape[TAPE_SIZE];

/* --- System Power & Reset Control (helpers live in pak/<feature>.pak) --- */

void sys_reboot(void) {
    __asm__ volatile("cli");
    for (uint32_t i = 0; i < 100000U; i++) {
        if (!(inb(0x64) & 0x02)) break;
    }
    outb(0x64, 0xFE);
    /* Fallback: triple fault via empty IDT */
    uint8_t null_idt[6] = {0, 0, 0, 0, 0, 0};
    __asm__ volatile("lidt (%0); int $3" : : "r"(null_idt));
    for (;;) __asm__ volatile("hlt");
}

static void invoke_rm16_tramp(uint32_t mode, uint8_t bios_dl) {
    k_memcpy((void *)RM16_TRAMP_ADDR, g_rm16_tramp, g_rm16_tramp_size);
    typedef void (*rm16_fn_t)(uint32_t, uint32_t);
    rm16_fn_t fn = (rm16_fn_t)RM16_TRAMP_ADDR;
    fn(mode, (uint32_t)bios_dl);
    __asm__ volatile("cli");
    for (;;) __asm__ volatile("hlt");
}

void sys_chainload_rm16(uint8_t bios_dl) {
    invoke_rm16_tramp(0, bios_dl);
}

static bool acpi_checksum(const uint8_t *p, uint32_t len) {
    uint8_t sum = 0;
    for (uint32_t i = 0; i < len; i++) sum = (uint8_t)(sum + p[i]);
    return sum == 0;
}

static const uint8_t *acpi_find_rsdp_range(uint32_t start, uint32_t end) {
    for (uint32_t addr = start; addr + 20U <= end; addr += 16U) {
        const uint8_t *p = (const uint8_t *)addr;
        if (k_memcmp(p, "RSD PTR ", 8) == 0 && acpi_checksum(p, 20)) return p;
    }
    return NULL;
}

static void acpi_s5_poweroff(void) {
    /* 1) Locate RSDP in EBDA (first 1 KB) or BIOS ROM (0xE0000..0xFFFFF) */
    volatile uintptr_t ebda_bda = 0x0000040EU;
    uint32_t ebda = (uint32_t)(*(const volatile uint16_t *)ebda_bda) << 4;
    const uint8_t *rsdp = NULL;
    if (ebda >= 0x80000U && ebda < 0xA0000U) {
        rsdp = acpi_find_rsdp_range(ebda, ebda + 1024U);
    }
    if (!rsdp) rsdp = acpi_find_rsdp_range(0x000E0000U, 0x00100000U);
    if (!rsdp) return;

    /* 2) Locate FADT ("FACP") via RSDT */
    uint32_t rsdt_addr = pak_rd32(rsdp + 16);
    if (rsdt_addr == 0 || rsdt_addr >= 0xFFFF0000U) return;
    const uint8_t *rsdt = (const uint8_t *)rsdt_addr;
    if (k_memcmp(rsdt, "RSDT", 4) != 0) return;
    uint32_t rsdt_len = pak_rd32(rsdt + 4);
    if (rsdt_len < 36 || !acpi_checksum(rsdt, rsdt_len)) return;

    const uint8_t *fadt = NULL;
    uint32_t entries = (rsdt_len - 36U) >> 2;
    for (uint32_t i = 0; i < entries; i++) {
        uint32_t eaddr = pak_rd32(rsdt + 36U + i * 4U);
        if (eaddr == 0 || eaddr >= 0xFFFF0000U) continue;
        const uint8_t *tbl = (const uint8_t *)eaddr;
        if (k_memcmp(tbl, "FACP", 4) == 0) {
            uint32_t flen = pak_rd32(tbl + 4);
            if (flen >= 72 && acpi_checksum(tbl, flen)) { fadt = tbl; break; }
        }
    }
    if (!fadt) return;

    uint32_t dsdt_addr = pak_rd32(fadt + 40);
    uint32_t smi_cmd   = pak_rd32(fadt + 48);
    uint8_t  acpi_en   = fadt[52];
    uint32_t pm1a_cnt  = pak_rd32(fadt + 64);
    uint32_t pm1b_cnt  = pak_rd32(fadt + 68);
    if (pm1a_cnt == 0 || dsdt_addr == 0 || dsdt_addr >= 0xFFFF0000U) return;

    /* 3) Parse _S5_ AML package in DSDT to extract SLP_TYPa / SLP_TYPb */
    const uint8_t *dsdt = (const uint8_t *)dsdt_addr;
    if (k_memcmp(dsdt, "DSDT", 4) != 0) return;
    uint32_t dlen = pak_rd32(dsdt + 4);
    if (dlen < 44 || dlen > 0x00400000U) return;

    uint16_t slp_typa = 0, slp_typb = 0;
    bool found_s5 = false;
    for (uint32_t i = 36; i + 8 < dlen; i++) {
        if (k_memcmp(dsdt + i, "_S5_", 4) != 0) continue;
        uint8_t prev = dsdt[i - 1];
        if (prev != 0x08 && prev != 0x5C && prev != 0x5E) continue;
        const uint8_t *p = dsdt + i + 4;
        if (*p != 0x12) continue; /* PackageOp */
        p++;
        p += 1 + ((*p >> 6) & 3); /* Skip PkgLength */
        p++;                      /* Skip NumElements */
        if (p + 4 > dsdt + dlen) continue;
        if (*p == 0x0A) p++;      /* BytePrefix */
        slp_typa = (uint16_t)(*p++) << 10;
        if (*p == 0x0A) p++;
        slp_typb = (uint16_t)(*p) << 10;
        found_s5 = true;
        break;
    }
    if (!found_s5) return;

    /* 4) Enable ACPI mode via SMI_CMD if SCI_EN (bit 0) is not yet set */
    if ((inw((uint16_t)pm1a_cnt) & 1U) == 0 && smi_cmd != 0 && acpi_en != 0) {
        outb((uint16_t)smi_cmd, acpi_en);
        for (int t = 0; t < 100; t++) {
            if (inw((uint16_t)pm1a_cnt) & 1U) break;
            k_delay_ms(5);
        }
    }

    /* 5) Write SLP_TYPx | SLP_EN (bit 13) to enter S5 Soft-Off */
    outw((uint16_t)pm1a_cnt, (uint16_t)(slp_typa | (1U << 13)));
    if (pm1b_cnt != 0) {
        outw((uint16_t)pm1b_cnt, (uint16_t)(slp_typb | (1U << 13)));
    }
    k_delay_ms(100);
}

void sys_shutdown(void) {
    /* Tier 1: Real hardware / VM ACPI S5 power-off */
    acpi_s5_poweroff();

    /* Tier 2: QEMU / Bochs / VirtualBox direct ACPI/exit ports */
    outw(0x0604, 0x2000);
    outw(0xB004, 0x2000);
    outw(0x4004, 0x3400);

    /* Tier 3: Legacy BIOS APM 1.2 power-off via 32->16-bit Real Mode trampoline */
    invoke_rm16_tramp(1, 0);
}

/* --- Line-Numbered Program Editor (100% BF64 v1.3 binary record compatible) --- */

static uint16_t rec_len(uint16_t off) { return g_prog_ram[off]; }
static uint16_t rec_num(uint16_t off) { return pak_rd16(g_prog_ram + off + 1); }

static uint16_t prog_end_off(void) {
    uint16_t p = 0;
    while (p < PROG_LIMIT && g_prog_ram[p] != 0) {
        uint16_t len = rec_len(p);
        if (len < 4 || p + len > PROG_LIMIT) break;
        p = (uint16_t)(p + len);
    }
    g_prog_ram[p] = 0;
    return p;
}

static bool parse_u16(const char **pp, uint16_t *out) {
    const char *p = *pp;
    uint32_t v = 0;
    int digits = 0;
    while (*p >= '0' && *p <= '9') {
        v = v * 10U + (uint32_t)(*p - '0');
        if (v > 65535U) return false;
        p++;
        digits++;
    }
    if (digits == 0) return false;
    *out = (uint16_t)v;
    *pp = p;
    return true;
}

static void handle_line_num(const char *line) {
    uint16_t lnum = 0;
    if (!parse_u16(&line, &lnum)) { vga_shell_puts("\n?SYNTAX ERROR"); return; }
    if (*line == ' ') line++;

    uint16_t end = prog_end_off();
    uint16_t pos = 0;
    while (pos < end) {
        uint16_t num = rec_num(pos);
        if (num >= lnum) break;
        pos = (uint16_t)(pos + rec_len(pos));
    }

    /* Delete existing line with same number */
    if (pos < end && rec_num(pos) == lnum) {
        uint16_t old_len = rec_len(pos);
        for (uint16_t i = pos; i + old_len <= end; i++) {
            g_prog_ram[i] = g_prog_ram[i + old_len];
        }
        end = (uint16_t)(end - old_len);
    }

    if (*line == 0) return; /* Empty text = delete only */

    size_t clen = k_strlen(line);
    if (clen > 250) clen = 250;
    uint16_t new_len = (uint16_t)(clen + 4);
    if (end + new_len >= PROG_LIMIT) {
        vga_shell_puts("\n?OUT OF MEMORY ERROR");
        return;
    }

    /* Shift tail up */
    for (int i = (int)end; i >= (int)pos; i--) {
        g_prog_ram[i + new_len] = g_prog_ram[i];
    }
    g_prog_ram[pos + 0] = (uint8_t)new_len;
    g_prog_ram[pos + 1] = (uint8_t)(lnum & 0xFF);
    g_prog_ram[pos + 2] = (uint8_t)(lnum >> 8);
    k_memcpy(g_prog_ram + pos + 3, line, clen);
    g_prog_ram[pos + 3 + clen] = 0;
}

static void cmd_list(const char *arg) {
    uint16_t lo = 0, hi = 65535;
    while (*arg == ' ') arg++;
    if (*arg) {
        if (*arg == '-') {
            arg++;
            if (!parse_u16(&arg, &hi)) { vga_shell_puts("\n?SYNTAX ERROR"); return; }
        } else {
            if (!parse_u16(&arg, &lo)) { vga_shell_puts("\n?SYNTAX ERROR"); return; }
            if (*arg == '-') {
                arg++;
                if (*arg) {
                    if (!parse_u16(&arg, &hi)) { vga_shell_puts("\n?SYNTAX ERROR"); return; }
                }
            } else {
                hi = lo;
            }
        }
        while (*arg == ' ') arg++;
        if (*arg) { vga_shell_puts("\n?SYNTAX ERROR"); return; }
    }

    uint16_t end = prog_end_off();
    uint16_t pos = 0;
    while (pos < end) {
        if (kbd_check_esc()) { vga_shell_puts("\nBREAK"); return; }
        uint16_t num = rec_num(pos);
        if (num >= lo && num <= hi) {
            vga_shell_put_u32(num);
            vga_shell_putchar(' ');
            vga_shell_puts((const char *)(g_prog_ram + pos + 3));
            vga_shell_putchar('\n');
        }
        pos = (uint16_t)(pos + rec_len(pos));
    }
}

static void cmd_run_ram(void) {
    uint16_t end = prog_end_off();
    uint16_t pos = 0;
    uint32_t out = 0;
    while (pos < end) {
        const char *s = (const char *)(g_prog_ram + pos + 3);
        while (*s) {
            char c = *s++;
            if (pak_is_bf_op(c)) {
                if (out >= EXEC_BUF_SIZE - 1) {
                    vga_shell_puts("\n?OUT OF MEMORY ERROR");
                    return;
                }
                g_exec_buf[out++] = (uint8_t)c;
            }
        }
        pos = (uint16_t)(pos + rec_len(pos));
    }
    g_exec_buf[out] = 0;
    exec_bf((const char *)g_exec_buf);
}

static bool match_cmd(const char *in, const char *kw, const char **rest, bool exact) {
    while (*kw) {
        if (k_toupper(*in) != *kw) return false;
        in++; kw++;
    }
    if (exact) {
        in = pak_skip_spaces(in);
        return *in == 0;
    }
    if (*in == 0 || *in == ' ' || *in == '"') {
        if (rest) *rest = in;
        return true;
    }
    return false;
}

/* --- Pre-Boot 80x25 Console POST --- */

static bool run_ram_integrity_test(uint8_t *buf, size_t len) {
    uint32_t *p32 = (uint32_t *)buf;
    size_t n32 = len >> 2;
    for (size_t i = 0; i < n32; i++) p32[i] = 0x55555555U;
    for (size_t i = 0; i < n32; i++) if (p32[i] != 0x55555555U) return false;
    for (size_t i = 0; i < n32; i++) p32[i] = 0xAAAAAAAAU;
    for (size_t i = 0; i < n32; i++) if (p32[i] != 0xAAAAAAAAU) return false;
    k_memset(buf, 0, len);
    return true;
}

static void run_boot_post(bool floppy_mode) {
    /* Preserve rows 0..5 printed during 16-bit Real Mode Check in stage2.S */
    vga_cursor_enable(false);
    vga_fill_rect(6, 0, 24, 79, ' ', CON_TEXT);

    vga_print_at(7, 0, "[Protected Mode Check]", CON_SKIP);

    /* [1/4] Verify 32-bit Protected Mode (CR0.PE=1, CS=0x08, DS=0x10) */
    vga_print_at(8, 0, "[1/4] 32-bit Protected Mode .................. ", CON_TEXT);
    uint32_t cr0 = 0;
    uint16_t cs = 0, ds = 0;
    __asm__ volatile("mov %%cr0, %0" : "=r"(cr0));
    __asm__ volatile("mov %%cs, %0"  : "=r"(cs));
    __asm__ volatile("mov %%ds, %0"  : "=r"(ds));
    bool pm_ok = ((cr0 & 1U) != 0) && (cs == 0x08) && (ds == 0x10);
    vga_print_at(8, 47, pm_ok ? "[OK]" : "[FAIL]", pm_ok ? CON_OK : CON_FAIL);
    if (!pm_ok) {
        vga_print_at(10, 0, "PROTECTED MODE CHECK FAILED. SYSTEM HALTED.", CON_FAIL);
        __asm__ volatile("cli");
        for (;;) __asm__ volatile("hlt");
    }

    /* [2/4] System Memory capacity from Real Mode BIOS probe */
    vga_print_at(9, 0, "[2/4] System Memory .......................... ", CON_TEXT);
    uint32_t total_kb = g_boot_info.conv_ram_kb + g_boot_info.ext_ram_kb;
    char kbuf[16];
    k_u32_to_str(total_kb, kbuf);
    vga_print_at(9, 47, kbuf, CON_TEXT);
    int col = 47 + (int)k_strlen(kbuf);
    vga_print_at(9, col, " KB ", CON_TEXT);
    vga_print_at(9, col + 4, "[OK]", CON_OK);

    /* [3/4] 32-bit RAM integrity test */
    vga_print_at(10, 0, "[3/4] Memory Integrity Verification .......... ", CON_TEXT);
    bool mem_ok = run_ram_integrity_test(g_exec_buf, EXEC_BUF_SIZE) &&
                  run_ram_integrity_test(g_tape, TAPE_SIZE);
    vga_print_at(10, 47, mem_ok ? "[OK]" : "[FAIL]", mem_ok ? CON_OK : CON_FAIL);
    if (!mem_ok) {
        vga_print_at(12, 0, "MEMORY CHECK FAILED. SYSTEM HALTED.", CON_FAIL);
        __asm__ volatile("cli");
        for (;;) __asm__ volatile("hlt");
    }

    /* [4/4] Storage & File System Check */
    vga_print_at(11, 0, "[4/4] Storage & File System Check ............ ", CON_TEXT);
    if (floppy_mode) {
        uint32_t secs = 0;
        if (ata_identify(0, &secs)) {
            vga_print_at(11, 47, "[OK] (Hard Disk 0)", CON_OK);
        } else {
            vga_print_at(11, 47, "[NONE]", CON_SKIP);
        }
        vga_print_at(13, 0, "Starting BF64 " BF64_VER_FULL " Setup...", CON_HDR);
        k_delay_ms(300);
        return;
    }

    DriveInfo c_drv;
    if (fs_probe_drive(0, &c_drv)) {
        if (c_drv.formatted && c_drv.fs_type == FS_BFFS) {
            uint16_t mv = 0, cln = 0;
            if (fs_defrag_drive(0, c_drv.base_lba, &mv, &cln, NULL)) {
                vga_print_at(11, 47, mv ? "[OK] (BFFS, Optimized)" : "[OK] (BFFS)", CON_OK);
            } else {
                vga_print_at(11, 47, "[SKIP]", CON_SKIP);
            }
        } else if (c_drv.formatted && c_drv.fs_type == FS_BF64FS) {
            vga_print_at(11, 47, "[OK] (BF64FS Read-Only)", CON_SKIP);
        } else {
            vga_print_at(11, 47, "[UNFORMATTED]", CON_SKIP);
        }
    } else {
        vga_print_at(11, 47, "[NONE]", CON_TEXT);
    }

    fs_load_os_cfg();
    vga_print_at(13, 0, "Starting BF64 " BF64_VER_FULL "...", CON_HDR);
    k_delay_ms(300);
}

static bool parse_drive_arg(const char *arg, char *out_ltr) {
    arg = pak_skip_spaces(arg);
    bool q = false;
    if (*arg == '"') { q = true; arg++; }
    char ltr = k_toupper(arg[0]);
    if (ltr < 'A' || ltr > 'Z' || arg[1] != ':') return false;
    arg += 2;
    if (q) {
        if (*arg != '"') return false;
        arg++;
    }
    arg = pak_skip_spaces(arg);
    if (*arg != 0) return false;
    *out_ltr = ltr;
    return true;
}

/* --- System Information & Version Commands --- */

static void cmd_ver(void) {
    vga_shell_puts("BF64 " BF64_VER_FULL "\n");
    vga_shell_puts("32-bit Protected Mode  |  BFFS File System\n");
}

static void cmd_sysinfo(void) {
    uint32_t total_kb = g_boot_info.conv_ram_kb + g_boot_info.ext_ram_kb;
    uint16_t prog_used = prog_end_off();
    uint32_t stat_cnt = 0, dyn_cnt = 0;
    const BF64PakRegistry *reg = bf64_pak_registry();
    if (reg) {
        char nm[16];
        uint32_t fl = 0, ver = 0;
        for (uint32_t i = 0; reg->list(i, nm, &fl, &ver); i++) {
            if (fl & PAK_FLAG_DYNAMIC) dyn_cnt++;
            else stat_cnt++;
        }
    }
    vga_shell_puts("SYSTEM INFORMATION - BF64 " BF64_VER_FULL "\n");
    vga_shell_puts("  System       : BF64 32-bit Protected Mode\n");
    vga_shell_puts("  System RAM   : "); vga_shell_put_u32(total_kb); vga_shell_puts(" KB\n");
    vga_shell_puts("  Program RAM  : "); vga_shell_put_u32(prog_used);
    vga_shell_puts(" / "); vga_shell_put_u32(PROG_LIMIT); vga_shell_puts(" bytes used\n");
    vga_shell_puts("  VM Engine    : ");
    vga_shell_puts(g_vm_opt_mode ? "Optimize (Accelerated)\n"
                                 : "Classic (Standard)\n");
    vga_shell_puts("  BFC Cache    : ");
    vga_shell_puts(!g_vm_opt_mode ? "Inactive (Classic Mode)\n"
                                  : (g_bfc_cache_mode ? "ON (.BFC IR Cache)\n" : "OFF\n"));
    vga_shell_puts("  Shell Theme  : ");
    vga_shell_puts(g_shell_mode ? "Extended Console (Black/White)\n"
                                : "Classic BF64 (Blue)\n");
    vga_shell_puts("  Modules      : "); vga_shell_put_u32(stat_cnt);
    vga_shell_puts(" Built-in, "); vga_shell_put_u32(dyn_cnt);
    vga_shell_puts(" Loaded\n");
}

/* --- Shell Command History (UP / DOWN / ESC) --- */

#define HIST_MAX 8
static char s_hist[HIST_MAX][244];
static int  s_hist_cnt = 0;

static void hist_push(const char *line) {
    if (!line || !*line) return;
    if (s_hist_cnt > 0 && k_strcasecmp(s_hist[s_hist_cnt - 1], line) == 0) return;
    if (s_hist_cnt < HIST_MAX) {
        k_memcpy(s_hist[s_hist_cnt], line, k_strlen(line) + 1);
        s_hist_cnt++;
    } else {
        for (int i = 0; i < HIST_MAX - 1; i++) {
            k_memcpy(s_hist[i], s_hist[i + 1], 244);
        }
        k_memcpy(s_hist[HIST_MAX - 1], line, k_strlen(line) + 1);
    }
}

static void shell_replace_input(char *input, int *len, const char *replacement) {
    while (*len > 0) {
        (*len)--;
        vga_shell_backspace();
    }
    if (!replacement) return;
    while (*replacement && *len < 240) {
        input[(*len)++] = *replacement;
        vga_shell_putchar(*replacement);
        replacement++;
    }
}

/* --- Kernel Entry Point --- */

void kernel_main(BootInfo *bi) {
    if (bi) g_boot_info = *bi;
    k_memset(g_prog_ram, 0, sizeof(g_prog_ram));
    kbd_flush();
    ata_init();
    pak_registry_init();

    bool floppy_boot = (g_boot_info.boot_drive < 0x80);
    run_boot_post(floppy_boot);

    /* Booted from Floppy / bf64exec (DL < 0x80): run standalone Installer only */
    if (floppy_boot) {
        tui_run_installer();
        sys_reboot();
    }

    vga_init_shell();
    vga_print_shell_banner();

    char input[244];
    for (;;) {
        vga_shell_puts("\nREADY.\n");
        vga_shell_putchar(g_cur_drive);
        vga_shell_puts(":\\> ");

        /* Read command line with UP/DOWN command history & ESC line clear */
        int len = 0;
        int hist_pos = s_hist_cnt;
        for (;;) {
            uint16_t k = kbd_getkey();
            if (k == KEY_ENTER) {
                input[len] = 0;
                vga_shell_putchar('\n');
                break;
            } else if (k == KEY_BS) {
                if (len > 0) {
                    len--;
                    vga_shell_backspace();
                }
            } else if (k == KEY_ESC) {
                shell_replace_input(input, &len, NULL);
                hist_pos = s_hist_cnt;
            } else if (k == KEY_UP) {
                if (s_hist_cnt > 0 && hist_pos > 0) {
                    hist_pos--;
                    shell_replace_input(input, &len, s_hist[hist_pos]);
                }
            } else if (k == KEY_DOWN) {
                if (hist_pos + 1 < s_hist_cnt) {
                    hist_pos++;
                    shell_replace_input(input, &len, s_hist[hist_pos]);
                } else if (hist_pos < s_hist_cnt) {
                    hist_pos = s_hist_cnt;
                    shell_replace_input(input, &len, NULL);
                }
            } else if (k >= 0x20 && k <= 0x7E && len < 240) {
                input[len++] = (char)k;
                vga_shell_putchar((char)k);
            }
        }

        const char *p = pak_skip_spaces(input);
        if (*p == 0) continue;
        hist_push(p);

        if (*p >= '0' && *p <= '9') {
            handle_line_num(p);
            continue;
        }

        const char *arg = NULL;
        char drv_ltr = 0;
        if (match_cmd(p, "NEW", NULL, true))           { g_prog_ram[0] = 0; }
        else if (match_cmd(p, "CLS", NULL, true))      { vga_init_shell(); }
        else if (match_cmd(p, "HELP", NULL, true))     { tui_launch_help(); }
        else if (match_cmd(p, "VER", NULL, true))      { cmd_ver(); }
        else if (match_cmd(p, "SYSINFO", NULL, true) ||
                 match_cmd(p, "MEM", NULL, true))      { cmd_sysinfo(); }
        else if (match_cmd(p, "PAKS", &arg, false))    { cmd_paks(arg); }
        else if (match_cmd(p, "SETTINGS", NULL, true) ||
                 match_cmd(p, "CONFIG", NULL, true))   { tui_launch_settings(); }
        else if (match_cmd(p, "REBOOT", NULL, true))   { tui_reboot(); }
        else if (match_cmd(p, "SHUTDOWN", NULL, true)) { tui_shutdown(); }
        else if (match_cmd(p, "CD", &arg, false)) {
            arg = pak_skip_spaces(arg);
            if (*arg == 0) {
                vga_shell_putchar(g_cur_drive);
                vga_shell_puts(":\\\n");
            } else if (parse_drive_arg(arg, &drv_ltr)) {
                cmd_cd_drive(drv_ltr);
            } else {
                vga_shell_puts("\n?SYNTAX ERROR");
            }
        }
        else if (parse_drive_arg(p, &drv_ltr)) {
            cmd_cd_drive(drv_ltr);
        }
        else if (match_cmd(p, "FORMAT", &arg, false)) {
            arg = pak_skip_spaces(arg);
            if (*arg == 0) tui_launch_format(0);
            else if (parse_drive_arg(arg, &drv_ltr)) tui_launch_format(drv_ltr);
            else vga_shell_puts("\n?SYNTAX ERROR");
        }
        else if (match_cmd(p, "DEFRAG", &arg, false)) {
            arg = pak_skip_spaces(arg);
            if (*arg == 0) tui_launch_defrag(0);
            else if (parse_drive_arg(arg, &drv_ltr)) tui_launch_defrag(drv_ltr);
            else vga_shell_puts("\n?SYNTAX ERROR");
        }
        else if (match_cmd(p, "CONVERT", &arg, false)) {
            arg = pak_skip_spaces(arg);
            if (*arg == 0) tui_launch_convert(0);
            else if (parse_drive_arg(arg, &drv_ltr)) tui_launch_convert(drv_ltr);
            else vga_shell_puts("\n?SYNTAX ERROR");
        }
        else if (match_cmd(p, "RUN", &arg, false)) {
            arg = pak_skip_spaces(arg);
            if (*arg == 0) cmd_run_ram();
            else if (parse_drive_arg(arg, &drv_ltr)) tui_launch_exec(drv_ltr);
            else cmd_run_file(arg);
        }
        else if (match_cmd(p, "LIST", &arg, false))    { cmd_list(arg); }
        else if (match_cmd(p, "DIR", &arg, false)) {
            arg = pak_skip_spaces(arg);
            if (*arg == 0) cmd_dir_all();
            else if (arg[0] == '.' && *pak_skip_spaces(arg + 1) == 0) cmd_dir_drive(g_cur_drive);
            else if (parse_drive_arg(arg, &drv_ltr)) cmd_dir_drive(drv_ltr);
            else vga_shell_puts("\n?SYNTAX ERROR");
        }
        else if (match_cmd(p, "SAVE", &arg, false))    { cmd_save_file(arg); }
        else if (match_cmd(p, "LOAD", &arg, false))    { cmd_load_file(arg); }
        else if (match_cmd(p, "RENAME", &arg, false))  { cmd_rename_file(arg); }
        else if (match_cmd(p, "DEL", &arg, false) ||
                 match_cmd(p, "SCRATCH", &arg, false)) { cmd_del_file(arg); }
        else if (fs_try_exec_direct(p)) {
            /* Executed file directly from current working drive */
        }
        else if (pak_has_bf_op(p)) {
            exec_bf(p);
        }
        else {
            vga_shell_puts("\n?SYNTAX ERROR");
        }
    }
}
