#include "bf64.h"

/* =========================================================================
 * BF64TUI (Internal) - 32-bit Protected Mode 80x25 XP-Style TUI Utilities
 *   Visible UI strictly displays "BF64" only.
 * ========================================================================= */

static const char *s_cur_box_title = "";

void tui_draw_status(const char *status) {
    vga_fill_rect(24, 0, 24, 79, ' ', SM_BAR);
    vga_print_at(24, 2, status, SM_BAR);
}

void tui_draw_base(const char *win_title, const char *status) {
    vga_cursor_enable(false);
    vga_fill_rect(0, 0, 23, 79, ' ', SM_TEXT);
    vga_print_at(0, 1, win_title, SM_HDR);
    int ulen = (int)k_strlen(win_title) + 1;
    if (ulen > 78) ulen = 78;
    vga_fill_rect(1, 0, 1, ulen, (char)0xCD, SM_TEXT);
    tui_draw_status(status);
}

void tui_draw_dialog(const char *box_title) {
    s_cur_box_title = box_title;
    vga_draw_box(5, 8, 20, 71, SM_HDR, SM_TEXT);
    vga_print_center(5, box_title, SM_HDR);
}

void tui_clear_dialog(void) {
    vga_fill_rect(6, 9, 19, 70, ' ', SM_TEXT);
}

void tui_draw_2opt(int sel, const char *opt0, const char *opt1) {
    pak_tui_draw_menu_row(11, sel == 0, opt0);
    pak_tui_draw_menu_row(12, sel == 1, opt1);
}

static const char *s_bar_label = "Sectors processed: ";
static uint32_t    s_last_bar_pct = 0xFFFFFFFFU;

void tui_draw_bar_frame(void) {
    s_last_bar_pct = 0xFFFFFFFFU;
    vga_draw_box(13, 14, 15, 65, SM_TEXT, SM_TEXT);
}

void tui_update_bar(uint32_t cur, uint32_t tot) {
    uint32_t pct = (tot > 0) ? ((cur * 100U) / tot) : 100U;
    if (pct > 100U) pct = 100U;
    if (cur > 0 && cur < tot && pct == s_last_bar_pct && (cur & 0x7FU) != 0) {
        return;
    }
    s_last_bar_pct = pct;

    int blocks = (int)(pct / 2U);
    if (blocks > 0)  vga_fill_rect(14, 15, 14, 15 + blocks - 1, (char)0xDB, SM_YEL);
    if (blocks < 50) vga_fill_rect(14, 15 + blocks, 14, 64, ' ', SM_TEXT);

    char line[56];
    int idx = 0;
    line[0] = 0;
    pak_sb_append(line, &idx, (int)sizeof(line), s_bar_label);
    pak_sb_u32(line, &idx, (int)sizeof(line), cur);
    pak_sb_append(line, &idx, (int)sizeof(line), " / ");
    pak_sb_u32(line, &idx, (int)sizeof(line), tot);
    pak_sb_append(line, &idx, (int)sizeof(line), " (");
    pak_sb_u32(line, &idx, (int)sizeof(line), pct);
    pak_sb_append(line, &idx, (int)sizeof(line), "%)");
    vga_fill_rect(16, 10, 16, 69, ' ', SM_TEXT);
    vga_print_center(16, line, SM_YEL);
}

static void tui_exit_to_shell(void) {
    vga_init_shell();
    vga_print_shell_banner();
}

static void tui_phase_cb(const char *msg) {
    vga_fill_rect(11, 10, 11, 69, ' ', SM_TEXT);
    vga_print_center(11, msg, SM_HDR);
}

bool tui_confirm_window(const char *win_title, const char *box_title,
                        const char *warn1, const char *warn2,
                        const char *ask, const char *status) {
    tui_draw_base(win_title, status);
    tui_draw_dialog(box_title);
    vga_print_center(9,  warn1, SM_YEL);
    vga_print_center(11, warn2, SM_TEXT);
    vga_print_center(15, ask,   SM_HDR);
    return pak_tui_wait_yn();
}

void tui_launch_help(void) {
    int page = 0;
    for (;;) {
        tui_draw_base("BF64 " BF64_VERSION " - Command Reference", "LEFT/RIGHT/SPACE=Next Page   ESC=Close");
        tui_draw_dialog("Command Reference");
        if (page == 0) {
            vga_print_center(7, "[Program Editor, Execution & System]", SM_YEL);
            vga_print_at(9, 12,
                "<N> <CODE>   Add/edit line (0..65535); <N> deletes\n"
                "LIST [N[-M]] Display program lines (ESC=BREAK)\n"
                "RUN [X:|X:F] Run RAM, app disk X:, or X:FILE.BF\n"
                "NEW / CLS    Clear program RAM / Clear screen\n"
                "VER / SYSINFO  OS version & hardware/memory info\n"
                "PAKS / HELP  Manage PAK modules / Command Help\n"
                "SETTINGS     System configuration (alias: CONFIG)\n"
                "REBOOT/SHUTDOWN  Restart / ACPI+APM Power off\n"
                "UP/DOWN/ESC  Recall command history / Clear line", SM_TEXT);
            vga_print_center(19, "Page 1 of 2", SM_YEL);
        } else {
            vga_print_center(7, "[Storage & Disk Utilities]", SM_YEL);
            vga_print_at(9, 12,
                "DIR / DIR X: List drives / List files on drive X:\n"
                "SAVE \"X:NM\"  Save program to BFFS (as-is name)\n"
                "LOAD \"X:NM\"  Load file (\"A:*\"=1st, \"A:$\"=DIR)\n"
                "RENAME X:A B Rename file on BFFS (in-place)\n"
                "DEL \"X:NM\"   Delete file from BFFS (alias: SCRATCH)\n"
                "FORMAT [X:]  Format disk as BFFS (protects C:/app)\n"
                "DEFRAG [X:]  Optimize disk storage layout\n"
                "CONVERT [X:] Upgrade legacy BF64FS disk to BFFS\n"
                "PAKS CLEAR   Unload dynamic modules from memory", SM_TEXT);
            vga_print_center(19, "Page 2 of 2", SM_YEL);
        }
        uint16_t k = kbd_getkey();
        if (k == KEY_ESC) break;
        if (k == KEY_LEFT || k == KEY_UP) page = 0;
        else if (k == KEY_RIGHT || k == KEY_DOWN) page = 1;
        else if (k == ' ' || k == KEY_ENTER) page ^= 1;
    }
    tui_exit_to_shell();
}

void tui_launch_settings(void) {
    int cat = 0;
    for (;;) {
        tui_draw_base("BF64 " BF64_VERSION " - System Settings", "UP/DOWN=Select   ENTER/1-3=Open   ESC=Close");
        tui_draw_dialog("System Settings");
        vga_print_center(8, "Select a system configuration category:", SM_HDR);
        pak_tui_draw_menu_row(10, cat == 0, "[1] Interpreter Engine");
        pak_tui_draw_menu_row(11, cat == 1, "[2] Shell Appearance");
        pak_tui_draw_menu_row(12, cat == 2, "[3] System Info");
        const char *cur_str = (cat == 0)
            ? (g_vm_opt_mode ? "Active: Optimize (3-Pass IR + .BFC Cache)"
                             : "Active: Classic (Standard, No .BFC Cache)")
            : (cat == 1
                ? (g_shell_mode ? "Active: Extended Console (Black/White)"
                                : "Active: Classic BF64 (Blue Screen)")
                : "View OS version, build number & system details.");
        vga_print_center(15, cur_str, SM_YEL);

        uint16_t k = kbd_getkey();
        if (k == KEY_ESC) break;
        if (k == KEY_UP   && cat > 0) { cat--; continue; }
        if (k == KEY_DOWN && cat < 2) { cat++; continue; }
        if (k == '1') cat = 0;
        else if (k == '2') cat = 1;
        else if (k == '3') cat = 2;
        else if (k != KEY_ENTER) continue;

        /* Submenu: [3] System Info */
        if (cat == 2) {
            uint32_t total_kb = g_boot_info.conv_ram_kb + g_boot_info.ext_ram_kb;
            char ram_line[48];
            int rp = 0;
            ram_line[0] = 0;
            pak_sb_append(ram_line, &rp, (int)sizeof(ram_line), "System RAM   : ");
            pak_sb_u32(ram_line, &rp, (int)sizeof(ram_line), total_kb);
            pak_sb_append(ram_line, &rp, (int)sizeof(ram_line), " KB");

            tui_draw_base("BF64 " BF64_VERSION " - System Info", "ESC/BS/ENTER=Back");
            tui_draw_dialog("System Info");
            vga_print_at(8,  14, "OS Version   : BF64 " BF64_VERSION, SM_HDR);
            vga_print_at(9,  14, "Build Number : " BF64_BUILD_STR, SM_YEL);
            vga_print_at(10, 14, "Architecture : 32-bit Protected Mode (x86)", SM_TEXT);
            vga_print_at(11, 14, "File System  : BFFS v1 (4 KB Clusters)", SM_TEXT);
            vga_print_at(12, 14, ram_line, SM_TEXT);
            vga_print_at(13, 14, g_vm_opt_mode ? "VM Engine    : Optimize (3-Pass IR + .BFC)"
                                               : "VM Engine    : Classic (Standard)", SM_TEXT);
            vga_print_at(14, 14, g_shell_mode  ? "Shell Theme  : Extended Console (B/W)"
                                               : "Shell Theme  : Classic BF64 (Blue)", SM_TEXT);
            vga_print_center(17, "Press ESC, Backspace, or ENTER to return.", SM_YEL);
            for (;;) {
                uint16_t sk = kbd_getkey();
                if (sk == KEY_ESC || sk == KEY_BS || sk == KEY_ENTER) break;
            }
            continue;
        }

        /* Submenu: [1] Interpreter Engine / [2] Shell Appearance */
        int sel = (cat == 0) ? g_vm_opt_mode : g_shell_mode;
        for (;;) {
            tui_draw_base(cat == 0 ? "BF64 " BF64_VERSION " - Interpreter Engine"
                                   : "BF64 " BF64_VERSION " - Shell Appearance",
                          "UP/DOWN=Select   ENTER/1/2=Save   ESC/BS=Back");
            tui_draw_dialog(cat == 0 ? "Interpreter Engine" : "Shell Appearance");
            vga_print_center(8, cat == 0 ? "Select Brainfuck execution engine:" : "Select shell display theme:", SM_HDR);
            vga_print_center(9, (cat == 0)
                ? (g_vm_opt_mode ? "Active: Optimize (3-Pass IR + .BFC Cache)"
                                 : "Active: Classic (Standard, No .BFC Cache)")
                : (g_shell_mode  ? "Active: Extended Console (Black/White)"
                                 : "Active: Classic BF64 (Blue Screen)"), SM_YEL);
            if (cat == 0) {
                tui_draw_2opt(sel, "[1] Classic  (Standard Interpreter)",
                                   "[2] Optimize (3-Pass IR + .BFC Cache)");
                vga_print_center(15, sel == 0 ? "Direct 1:1 execution; .BFC cache disabled."
                                              : "3-Pass IR engine with automatic .BFC caching.", SM_YEL);
            } else {
                tui_draw_2opt(sel, "[1] Classic BF64 (Blue Screen)",
                                   "[2] Extended     (Black/White Console)");
                vga_print_center(15, sel == 0 ? "Classic blue BF64 interface (Default)."
                                              : "Clean high-contrast monochrome console.", SM_YEL);
            }

            uint16_t sk = kbd_getkey();
            if (sk == KEY_ESC || sk == KEY_BS) break;
            if (sk == KEY_UP)   { sel = 0; continue; }
            if (sk == KEY_DOWN) { sel = 1; continue; }
            if (sk == '1') sel = 0;
            else if (sk == '2') sel = 1;
            else if (sk != KEY_ENTER) continue;

            if (cat == 0) g_vm_opt_mode = (uint8_t)sel;
            else          g_shell_mode  = (uint8_t)sel;
            fs_save_os_cfg();

            pak_tui_notice("System settings saved to C:.", SM_GRN, "Press any key to continue.", SM_YEL);
            break;
        }
    }
    tui_exit_to_shell();
}

static int tui_select_drive(const char *win_title, const char *box_title, const char *hint, DriveInfo drvs[MAX_ALL_DRIVES]) {
    int cnt = 0;
    int sel = 0;
    int top = 0;
    for (;;) {
        tui_draw_base(win_title, "Scanning storage devices... Please wait.");
        tui_draw_dialog(box_title);
        vga_print_center(11, "Scanning IDE, SATA, and Floppy drives...", SM_HDR);
        ata_rescan();
        cnt = 0;
        for (int idx = 0; idx < (int)MAX_ALL_DRIVES; idx++) {
            uint8_t dev_id = pak_drive_slot_to_dev_id(idx);
            if (fs_probe_drive(dev_id, &drvs[cnt])) cnt++;
        }
        if (sel >= cnt) sel = 0;
        top = 0;

        for (;;) {
            if (sel < top) top = sel;
            if (sel >= top + 6) top = sel - 5;

            tui_draw_base(win_title, "UP/DOWN=Select   ENTER=Continue   R=Refresh   ESC=Close");
            tui_draw_dialog(box_title);
            vga_print_center(7, hint, SM_YEL);
            vga_print_at(9, 12, "AVAILABLE VOLUMES (FILE SYSTEM, USED/TOTAL KB):", SM_HDR);

            if (cnt == 0) {
                vga_print_center(12, "No storage volumes detected. Insert media and press R.", SM_RED);
            } else {
                int vis = (cnt - top > 6) ? 6 : (cnt - top);
                for (int i = 0; i < vis; i++) {
                    int di_i = top + i;
                    char line[56];
                    pak_format_drive_summary(&drvs[di_i], line, (int)sizeof(line));
                    pak_tui_draw_menu_row(11 + i, sel == di_i, line);
                }
            }

            uint16_t k = kbd_getkey();
            if (k == KEY_ESC) return -1;
            if (k == 'r' || k == 'R') break;
            if (k == KEY_UP && sel > 0) sel--;
            else if (k == KEY_DOWN && sel + 1 < cnt) sel++;
            else if (k == KEY_ENTER && cnt > 0) return sel;
        }
    }
}

static bool tui_format_one_drive(const DriveInfo *d) {
    if (d->ata_idx == 0) {
        pak_tui_notice("Access Denied: System volume (C:) is write-protected.", SM_RED,
                       "Boot BF64 " BF64_VERSION " Setup floppy to reinstall or repair C:.", SM_YEL);
        return false;
    }
    if (d->is_bf64exec || d->is_bf64app) {
        pak_tui_notice(d->is_bf64app ? "Protected Media: Cannot format application disk."
                                     : "Protected Media: Cannot format bootable disk.", SM_RED,
                       "Insert a blank or data disk and try again.", SM_YEL);
        return false;
    }

    int mode = 0;
    for (;;) {
        tui_clear_dialog();
        tui_draw_status("UP/DOWN=Select   ENTER=Continue   1/2=Pick   ESC/BS=Back");
        vga_print_center(8, "Select format method (BFFS):", SM_HDR);
        tui_draw_2opt(mode, "[1] Quick Format (Initialize File System)",
                            "[2] Full Format  (Erase & Verify All Sectors)");
        vga_print_center(15, mode == 0 ? "Quick: Initializes BFFS file system tables."
                                       : "Full : Erases and verifies every disk sector.", SM_YEL);
        uint16_t k = kbd_getkey();
        if (k == KEY_ESC || k == KEY_BS) return false;
        if (k == KEY_UP) { mode = 0; continue; }
        if (k == KEY_DOWN) { mode = 1; continue; }
        if (k == '1') mode = 0;
        else if (k == '2') mode = 1;
        else if (k != KEY_ENTER) continue;

        tui_clear_dialog();
        tui_draw_status("Y=Format   N/ESC=Cancel");
        vga_print_center(9,  "WARNING: Formatting permanently erases all data!", SM_YEL);
        vga_print_center(12, mode == 0 ? "Format Type : BFFS Quick Format" : "Format Type : BFFS Full Format", SM_HDR);
        vga_print_center(15, "Proceed with disk format? [Y/N]", SM_HDR);
        if (!pak_tui_wait_yn()) continue;

        tui_clear_dialog();
        tui_draw_status("Formatting volume... Please wait.");
        s_bar_label = "Sectors processed: ";
        tui_draw_bar_frame();
        uint16_t files = 0;
        bool ok = fs_format_drive(d->ata_idx, 0, d->total_sectors, mode == 1,
                                  &files, tui_phase_cb, tui_update_bar);
        pak_tui_notice(ok ? "Volume formatted successfully." : "Format Failed: Disk I/O or verification error.",
                       ok ? SM_GRN : SM_RED, NULL, SM_TEXT);
        return true;
    }
}

void tui_launch_format(char target_letter) {
    if (target_letter != 0) {
        uint8_t dev_id = 0;
        DriveInfo di;
        ata_init();
        if (!fs_letter_to_dev_id(target_letter, &dev_id) || !fs_probe_drive(dev_id, &di)) {
            vga_shell_puts("\n?DEVICE NOT PRESENT ERROR");
            return;
        }
        tui_draw_base("BF64 " BF64_VERSION " - Disk Format Utility", "Disk Format Utility");
        tui_draw_dialog("Disk Format Utility");
        (void)tui_format_one_drive(&di);
        tui_exit_to_shell();
        return;
    }

    DriveInfo drvs[MAX_ALL_DRIVES];
    for (;;) {
        int idx = tui_select_drive("BF64 " BF64_VERSION " - Disk Format Utility", "Disk Format Utility",
                                   "Select a volume and press ENTER to format.", drvs);
        if (idx < 0) break;
        (void)tui_format_one_drive(&drvs[idx]);
    }
    tui_exit_to_shell();
}

static void tui_defrag_one_drive(const DriveInfo *d) {
    if (d->is_bf64exec || d->is_bf64app) {
        pak_tui_notice(d->is_bf64app ? "Protected Media: Cannot optimize application disk."
                                     : "Protected Media: Cannot optimize bootable disk.", SM_RED, NULL, SM_TEXT);
        return;
    }
    if (d->formatted && d->fs_type == FS_BF64FS) {
        pak_tui_notice("Legacy BF64FS volume is read-only.", SM_YEL,
                       "Run CONVERT to upgrade this volume to BFFS first.", SM_TEXT);
        return;
    }
    tui_clear_dialog();
    tui_draw_status("Y=Optimize   N/ESC=Cancel");
    vga_print_center(10, "Optimizes file storage layout on this BFFS volume.", SM_TEXT);
    vga_print_center(14, "Optimize this volume now? [Y/N]", SM_HDR);
    if (!pak_tui_wait_yn()) return;

    tui_clear_dialog();
    tui_draw_status("Optimizing volume... Please wait.");
    vga_print_center(11, "Optimizing disk layout...", SM_HDR);
    s_bar_label = "Progress: ";
    tui_draw_bar_frame();

    uint16_t mv = 0, cln = 0;
    bool ok = fs_defrag_drive(d->ata_idx, d->base_lba, &mv, &cln, tui_update_bar);
    pak_tui_notice(ok ? "Disk optimization completed." : "Defrag Failed: Volume is unformatted or unreadable.",
                   ok ? SM_GRN : SM_RED, NULL, SM_TEXT);
}

void tui_launch_defrag(char target_letter) {
    if (target_letter != 0) {
        uint8_t dev_id = 0;
        DriveInfo di;
        ata_init();
        if (!fs_letter_to_dev_id(target_letter, &dev_id) || !fs_probe_drive(dev_id, &di)) {
            vga_shell_puts("\n?DEVICE NOT PRESENT ERROR");
            return;
        }
        tui_draw_base("BF64 " BF64_VERSION " - Disk Defragmenter", "Disk Defragmenter");
        tui_draw_dialog("Disk Defragmenter");
        tui_defrag_one_drive(&di);
        tui_exit_to_shell();
        return;
    }

    DriveInfo drvs[MAX_ALL_DRIVES];
    for (;;) {
        int idx = tui_select_drive("BF64 " BF64_VERSION " - Disk Defragmenter", "Disk Defragmenter",
                                   "Select a volume and press ENTER to optimize.", drvs);
        if (idx < 0) break;
        tui_defrag_one_drive(&drvs[idx]);
    }
    tui_exit_to_shell();
}

static void tui_convert_one_drive(const DriveInfo *d) {
    if (d->is_bf64exec || d->is_bf64app) {
        pak_tui_notice("Protected Media: Cannot convert application or boot disk.", SM_RED, NULL, SM_TEXT);
        return;
    }
    if (!d->formatted) {
        pak_tui_notice("Volume is unformatted. Use FORMAT to initialize BFFS.", SM_YEL, NULL, SM_TEXT);
        return;
    }
    if (d->fs_type == FS_BFFS) {
        pak_tui_notice("This volume is already using BFFS.", SM_GRN, NULL, SM_TEXT);
        return;
    }

    tui_clear_dialog();
    tui_draw_status("Y=Convert to BFFS   N/ESC=Cancel");
    vga_print_center(9,  "Upgrades a legacy BF64FS volume to BFFS without data loss.", SM_YEL);
    vga_print_center(11, d->ata_idx == 0 ? "System volume C: will be upgraded to a unified BFFS disk."
                                         : "All existing files will be preserved on the new BFFS volume.", SM_TEXT);
    vga_print_center(15, "Convert this volume to BFFS now? [Y/N]", SM_HDR);
    if (!pak_tui_wait_yn()) return;

    tui_clear_dialog();
    tui_draw_status("Converting volume to BFFS... Please wait.");
    s_bar_label = "Progress: ";
    tui_draw_bar_frame();

    uint16_t mig = 0;
    bool ok = fs_migrate_bf64fs_to_bffs(d->ata_idx, d->ata_idx == 0, &mig, tui_phase_cb, tui_update_bar);
    if (ok) {
        char msg[48];
        int p = 0;
        msg[0] = 0;
        pak_sb_append(msg, &p, (int)sizeof(msg), "Conversion complete: ");
        pak_sb_u32(msg, &p, (int)sizeof(msg), mig);
        pak_sb_append(msg, &p, (int)sizeof(msg), " file(s) preserved.");
        pak_tui_notice(msg, SM_GRN, NULL, SM_TEXT);
    } else {
        pak_tui_notice("Conversion Failed: Disk I/O or memory error.", SM_RED, NULL, SM_TEXT);
    }
}

void tui_launch_convert(char target_letter) {
    if (target_letter != 0) {
        uint8_t dev_id = 0;
        DriveInfo di;
        ata_init();
        if (!fs_letter_to_dev_id(target_letter, &dev_id) || !fs_probe_drive(dev_id, &di)) {
            vga_shell_puts("\n?DEVICE NOT PRESENT ERROR");
            return;
        }
        tui_draw_base("BF64 " BF64_VERSION " - BFFS Migration Utility", "BF64FS -> BFFS Converter");
        tui_draw_dialog("BF64FS -> BFFS Migration");
        tui_convert_one_drive(&di);
        tui_exit_to_shell();
        return;
    }

    DriveInfo drvs[MAX_ALL_DRIVES];
    for (;;) {
        int idx = tui_select_drive("BF64 " BF64_VERSION " - BFFS Migration Utility", "BF64FS -> BFFS Migration",
                                   "Select a legacy BF64FS volume to migrate to BFFS.", drvs);
        if (idx < 0) break;
        tui_convert_one_drive(&drvs[idx]);
    }
    tui_exit_to_shell();
}

void tui_launch_exec(char target_letter) {
    uint8_t dev_id = 0;
    DriveInfo di;
    ata_init();
    if (!fs_letter_to_dev_id(target_letter, &dev_id) || !fs_probe_drive(dev_id, &di)) {
        vga_shell_puts("\n?DEVICE NOT PRESENT ERROR");
        return;
    }

    /* Native 32-bit Protected Mode App (bf64app1): load via PAK loader & return cleanly */
    if (di.is_bf64app) {
        int rc = 0;
        if (!pak_run_app(dev_id, &rc)) {
            vga_shell_puts("\n?APP LOAD ERROR");
            return;
        }
        tui_exit_to_shell();
        if (rc != 0) {
            vga_shell_puts("APP EXITED WITH CODE ");
            vga_shell_put_u32((uint32_t)rc);
            vga_shell_putchar('\n');
        }
        return;
    }

    if (!di.is_bf64exec) {
        vga_shell_puts("\n?NOT A BF64EXEC/APP DISK ERROR");
        return;
    }
    if (!tui_confirm_window("BF64 " BF64_VERSION " - Run External Media", "Boot bf64exec Media",
                            "16-bit bootable media (bf64exec) detected.",
                            "Switches CPU into 16-bit Real Mode compatibility mode.",
                            "Boot from this bf64exec disk? [Y/N]",
                            "Y=Boot 16-bit Media   N/ESC=Cancel")) {
        tui_exit_to_shell();
        return;
    }

    if (!fs_read_raw_sector(dev_id, 0, (void *)BOOTSEC_PHYS_ADDR)) {
        pak_tui_notice("ERROR: Failed to read boot sector from media.", SM_RED, NULL, SM_TEXT);
        tui_exit_to_shell();
        return;
    }

    uint8_t bios_dl = (dev_id == DEV_FLOPPY_A) ? 0x00 :
                      (dev_id == DEV_FLOPPY_B) ? 0x01 : (uint8_t)(0x80 + dev_id);
    sys_chainload_rm16(bios_dl);
}

static void tui_installer_wait_reboot_or_retry(const char *msg, uint8_t attr, bool allow_retry) {
    tui_clear_dialog();
    vga_print_center(11, msg, attr);
    if (allow_retry) {
        vga_print_center(14, "Press R to retry or ENTER to restart computer.", SM_YEL);
        tui_draw_status("R=Retry   ENTER=Restart Computer");
    } else {
        vga_print_center(14, "Remove setup floppy and press ENTER to restart.", SM_YEL);
        tui_draw_status("ENTER=Restart Computer");
    }
    for (;;) {
        uint16_t k = kbd_getkey();
        if (k == KEY_ENTER) sys_reboot();
        if (allow_retry && (k == 'r' || k == 'R')) return;
    }
}

static const char *const s_tour_pages[6] = {
    /* Page 1: Welcome */
    "Welcome to BF64 " BF64_VERSION " Setup.\n\n"
    "This Setup installs BF64 Operating System " BF64_VERSION ", a fast\n"
    "32-bit Protected Mode OS powered by BFFS v1.\n\n"
    "During installation, Setup will:\n"
    "  * Detect your IDE or SATA (AHCI) hard disk\n"
    "  * Create a Unified BFFS Disk (System 64 KB + Data)\n"
    "  * 4 KB Linked-List Clusters & 24-Character Filenames\n"
    "  * Optional BF64FS -> BFFS Migration on Upgrade\n\n"
    "SPACE=Overview   S=Skip to Install   ESC=Exit Setup",

    /* Page 2: Architecture */
    "System Overview - BF64 " BF64_VERSION " Architecture\n\n"
    "BF64 " BF64_VERSION " runs natively in 32-bit Flat Protected Mode\n"
    "with direct bare-metal drivers and zero BIOS runtime calls.\n\n"
    "  * High-Speed 32-bit Kernel (C + x86 Assembly, < 64 KB)\n"
    "    VGA, PS/2 8042, IDE PIO, SATA AHCI, FDC, BFFS & TUI.\n"
    "  * Hybrid Static + Dynamic PAK Runtime (@ 0x00000600)\n"
    "    Exports kernel packs (tui.pak) & loads external DLLs.\n"
    "  * Dual Brainfuck Engines & Dual-Phase Startup Check\n"
    "    Classic / 3-Pass IR Engine + Real & Protected POST.",

    /* Page 3: Memory & Storage */
    "32-Bit Memory Map & BFFS Storage Architecture\n\n"
    "[32-Bit Flat Protected Mode Layout]\n"
    "  0x00000500  BootInfo & 0x0600 Hybrid PAK Registry\n"
    "  0x00007E00  Stage 2 Real Mode Check & PM32 Switch\n"
    "  0x00010000  32-bit Kernel (<= 64 KB) + Static PAKs\n"
    "  0x00058000  Dynamic .pak DLL Pool (64 KB)\n"
    "  0x00068000  External 32-bit BF64APP Region (112 KB)\n"
    "  0x00090000  32-bit Stack  |  0x000B8000 VGA 80x25\n\n"
    "[BFFS v1 & Legacy BF64FS Storage]\n"
    "  A:, B:      Hot-pluggable 1.44 MB Floppy (82077AA)\n"
    "  C:..Z:      IDE/SATA (BFFS R/W, legacy BF64FS Read-Only)",

    /* Page 4: Commands 1/2 */
    "Command Reference (1/2) : Editor & System\n\n"
    "  <Line#> <Code>  Add/replace line (0..65535); blank=del\n"
    "  LIST [N[-M]]    Display all lines, line N, or range\n"
    "  RUN / RUN X:    Run RAM or bf64app/bf64exec disk X:\n"
    "  NEW / CLS       Clear program RAM / Clear screen\n"
    "  VER / SYSINFO   Display OS version & system info\n"
    "  PAKS / HELP     Manage PAK modules / Command Help\n"
    "  SETTINGS        Interpreter & Shell Config (CONFIG)\n"
    "  REBOOT/SHUTDOWN Restart / ACPI S5 + BIOS APM Poweroff\n"
    "  UP/DOWN / ESC   Recall command history / Clear line",

    /* Page 5: Commands 2/2 */
    "Command Reference (2/2) : BFFS Storage & Disk Utilities\n\n"
    "  DIR / DIR X:    List all drives / List files on X:\n"
    "  SAVE \"X:NAME\"   Save to BFFS (4KB clusters, 24-ch name)\n"
    "  LOAD \"X:NAME\"   Load BFFS/BF64FS (\"A:*\"=1st, \"A:$\"=DIR)\n"
    "  DEL \"X:NAME\"    Delete BFFS file (alias: SCRATCH)\n"
    "  FORMAT [X:]     Format disk as BFFS (protects C:/app)\n"
    "  DEFRAG [X:]     Compact BFFS linked-list cluster chains\n"
    "  CONVERT [X:]    Migrate legacy BF64FS volume to BFFS\n\n"
    "  Settings persist on C: and load automatically on boot.",

    /* Page 6: Brainfuck & Notice */
    "Brainfuck Reference & Installation Notice\n\n"
    "[Brainfuck Instruction Set]\n"
    "  > / <   Move data pointer (32 KB circular tape)\n"
    "  + / -   Increment / decrement cell (8-bit, 0..255)\n"
    "  . / ,   Print ASCII / Read key (Enter=LF, ESC=BREAK)\n"
    "  [ / ]   Loop while current cell is non-zero\n\n"
    "[Before You Install]\n"
    "  ! Clean Install erases ALL data on Hard Disk 0.\n"
    "  ! Existing BF64FS installs can Upgrade & Migrate to BFFS.\n\n"
    "Press SPACE to continue to Installation."
};

static bool tui_run_setup_tour(void) {
    int page = 0;
    for (;;) {
        const char *st = (page == 0)
            ? "SPACE=Next   S=Skip to Install   ESC=Exit Setup"
            : (page == 5
                ? "SPACE=Continue to Install   BACKSPACE=Prev   ESC=Exit"
                : "SPACE=Next   BACKSPACE=Prev   S=Skip   ESC=Exit");
        tui_draw_base("BF64 " BF64_VERSION " - Setup", st);
        vga_fill_rect(2, 0, 23, 79, ' ', SM_TEXT);
        vga_print_at(3, 4, s_tour_pages[page], SM_TEXT);
        char pinfo[16] = "Page 1 of 6";
        pinfo[5] = (char)('1' + page);
        vga_print_at(22, 65, pinfo, SM_YEL);

        uint16_t k = kbd_getkey();
        if (k == KEY_ESC) return false;
        if (k == 's' || k == 'S') return true;
        if (k == KEY_BS || k == KEY_LEFT) {
            if (page > 0) page--;
        } else if (k == ' ' || k == KEY_RIGHT || k == KEY_ENTER) {
            if (page == 5) return true;
            page++;
        }
    }
}

static void fmt_ver_short(const Bf64VerStamp *v, char *out, int max_len) {
    int p = 0;
    out[0] = 0;
    pak_sb_char(out, &p, max_len, 'v');
    pak_sb_u32(out, &p, max_len, v->major);
    pak_sb_char(out, &p, max_len, '.');
    pak_sb_u32(out, &p, max_len, v->minor);
}

void tui_run_installer(void) {
    for (;;) {
        tui_draw_base("BF64 " BF64_VERSION " - Setup", "Scanning storage controllers... Please wait.");
        tui_draw_dialog("BF64 " BF64_VERSION " Setup");
        vga_print_center(11, "Detecting IDE/SATA hard disk...", SM_HDR);

        ata_rescan();
        uint32_t total_secs = 0;
        if (!ata_identify(0, &total_secs)) {
            tui_installer_wait_reboot_or_retry("ERROR: No IDE/SATA hard disk detected.", SM_RED, true);
            continue;
        }

        if (!tui_run_setup_tour()) {
            tui_draw_base("BF64 " BF64_VERSION " - Setup", "Setup cancelled.");
            tui_draw_dialog("BF64 " BF64_VERSION " Setup");
            tui_installer_wait_reboot_or_retry("Setup cancelled by user.", SM_YEL, true);
            continue;
        }

        uint32_t p1_lba = 0, p1_cnt = 0, p2_lba = 0;
        uint8_t fs_type = FS_NONE;
        int exist = fs_detect_existing_c(&p1_lba, &p1_cnt, &p2_lba, &fs_type);

        Bf64VerStamp inst_ver;
        bool has_ver = false;
        int  ver_cmp = -1; /* -1 = legacy/older (Upgrade), 0 = same (Repair), +1 = newer (Blocked) */
        if (exist >= 2) {
            has_ver = fs_detect_installed_ver(exist, p1_lba, &inst_ver);
            ver_cmp = has_ver ? bf64_ver_cmp(&inst_ver, &g_bf64_ver_stamp) : -1;
        }

        bool allow_upgrade = (exist >= 2 && ver_cmp <= 0);
        bool is_repair     = (exist >= 2 && has_ver && ver_cmp == 0);
        bool newer_blocked = (exist >= 2 && has_ver && ver_cmp > 0);

        int action = 1; /* 0 = Upgrade/Repair, 1 = Clean, 2 = Uninstall */
        if (exist > 0) {
            action = allow_upgrade ? 0 : 1;
            bool cancelled = false;

            char hdr_line[64];
            int hp = 0;
            hdr_line[0] = 0;
            pak_sb_append(hdr_line, &hp, (int)sizeof(hdr_line),
                          (exist == 3) ? "Detected: BFFS (" : "Detected: Legacy BF64FS (");
            if (has_ver) {
                char vs[16];
                fmt_ver_short(&inst_ver, vs, (int)sizeof(vs));
                pak_sb_append(hdr_line, &hp, (int)sizeof(hdr_line), vs);
            } else {
                pak_sb_append(hdr_line, &hp, (int)sizeof(hdr_line), "Unknown / Legacy Version");
            }
            pak_sb_char(hdr_line, &hp, (int)sizeof(hdr_line), ')');

            char opt0_buf[60];
            int op = 0;
            opt0_buf[0] = 0;
            if (exist < 2) {
                pak_sb_append(opt0_buf, &op, (int)sizeof(opt0_buf),
                              "[1] Upgrade Unavailable (System Partition < 64 KB)");
            } else if (is_repair) {
                pak_sb_append(opt0_buf, &op, (int)sizeof(opt0_buf),
                              "[1] Repair BF64 " BF64_VERSION " (Keep Data)");
            } else if (has_ver) {
                char vs[16];
                fmt_ver_short(&inst_ver, vs, (int)sizeof(vs));
                pak_sb_append(opt0_buf, &op, (int)sizeof(opt0_buf), "[1] Upgrade BF64 ");
                pak_sb_append(opt0_buf, &op, (int)sizeof(opt0_buf), vs);
                pak_sb_append(opt0_buf, &op, (int)sizeof(opt0_buf), " -> " BF64_VERSION " (Keep Data)");
            } else {
                pak_sb_append(opt0_buf, &op, (int)sizeof(opt0_buf),
                              "[1] Upgrade Legacy BF64 -> " BF64_VERSION " (Keep Data)");
            }

            for (;;) {
                tui_draw_base("BF64 " BF64_VERSION " - Setup",
                              newer_blocked ? "UP/DOWN=Select  ENTER/1-2=Choose  ESC=Exit"
                                            : "UP/DOWN=Select  ENTER/1-3=Choose  ESC=Exit");
                tui_draw_dialog("BF64 " BF64_VERSION " Setup");
                vga_print_center(8, hdr_line, SM_YEL);

                if (newer_blocked) {
                    pak_tui_draw_menu_row(10, action == 1, "[1] Clean Install (Unified BFFS, Erase Disk)");
                    pak_tui_draw_menu_row(11, action == 2, "[2] Uninstall BF64 OS (Remove from Disk)");
                    vga_print_center(14, "Newer OS version installed; Upgrade is disabled.", SM_RED);
                    vga_print_center(16, (action == 1)
                        ? "Creates a Unified BFFS volume and formats Hard Disk 0."
                        : "Removes BF64 bootloader, kernel, and file system.", SM_YEL);
                } else {
                    const char *opts[3] = {
                        opt0_buf,
                        "[2] Clean Install (Unified BFFS, Erase Disk)",
                        "[3] Uninstall BF64 OS (Remove from Disk)"
                    };
                    for (int i = 0; i < 3; i++) {
                        pak_tui_draw_menu_row(10 + i, action == i, opts[i]);
                    }
                    const char *desc = (action == 0)
                        ? (exist == 3 ? (is_repair ? "Repairs BF64.SYS only; preserves BFFS files & settings."
                                                   : "Upgrades BF64.SYS only; preserves BFFS files & settings.")
                           : (exist == 2 ? "Updates OS; offers BF64FS -> BFFS migration (Keep Data)."
                                         : "Existing system partition is too small. Use Clean Install."))
                        : (action == 1 ? "Creates a Unified BFFS volume and formats Hard Disk 0."
                                       : "Removes BF64 bootloader, kernel, and file system.");
                    vga_print_center(15, desc, SM_YEL);
                }

                uint16_t k = kbd_getkey();
                if (k == KEY_ESC) { cancelled = true; break; }
                if (newer_blocked) {
                    if (k == KEY_UP)   { action = 1; continue; }
                    if (k == KEY_DOWN) { action = 2; continue; }
                    if (k == '1') action = 1;
                    else if (k == '2') action = 2;
                    else if (k != KEY_ENTER) continue;
                    break;
                } else {
                    if (k == KEY_UP && action > 0) { action--; continue; }
                    if (k == KEY_DOWN && action < 2) { action++; continue; }
                    if (k == '1') action = 0;
                    else if (k == '2') action = 1;
                    else if (k == '3') action = 2;
                    else if (k != KEY_ENTER) continue;
                    if (action == 0 && !allow_upgrade) continue;
                    break;
                }
            }
            if (cancelled) {
                tui_installer_wait_reboot_or_retry("Setup cancelled by user.", SM_YEL, true);
                continue;
            }
        }

        if (action == 2) {
            /* 2-step double check uninstall */
            if (!tui_confirm_window("BF64 " BF64_VERSION " - Uninstall", "Uninstall BF64 Operating System",
                                    "WARNING: Uninstall BF64 OS (Step 1 of 2)",
                                    "Removes MBR bootloader, OS kernel & BFFS/BF64FS volume.",
                                    "Remove BF64 OS from Hard Disk 0? [Y/N]",
                                    "Y=Continue   N/ESC=Back")) {
                continue;
            }
            if (!tui_confirm_window("BF64 " BF64_VERSION " - Uninstall", "Final Confirmation",
                                    "FINAL CHECK (Step 2 of 2): Permanent OS Removal",
                                    "All BF64 system files and stored programs will be lost!",
                                    "Confirm permanent removal of BF64? [Y/N]",
                                    "Y=Uninstall   N/ESC=Back")) {
                continue;
            }
            tui_draw_base("BF64 " BF64_VERSION " - Uninstall", "Removing BF64 Operating System... Please wait.");
            tui_draw_dialog("Uninstall BF64 Operating System");
            bool ok = fs_uninstall_hdd(tui_phase_cb);
            if (ok) {
                tui_installer_wait_reboot_or_retry("BF64 OS has been removed from Hard Disk 0.", SM_GRN, false);
            } else {
                tui_installer_wait_reboot_or_retry("ERROR: Uninstall failed (HDD I/O error).", SM_RED, true);
            }
            continue;
        }

        bool upgrade = (action == 0);
        bool full_fmt = false;
        bool migrate_to_bffs = false;
        if (!upgrade) {
            if (!tui_confirm_window("BF64 " BF64_VERSION " - Setup", "BF64 " BF64_VERSION " Setup",
                                    "WARNING: All existing data on Hard Disk 0 will be lost!",
                                    "Unified BFFS Disk: System (64 KB) + 4 KB Clusters",
                                    "Install BF64 " BF64_VERSION " on Hard Disk 0? [Y/N]",
                                    "Y=Continue   N/ESC=Cancel")) {
                if (exist > 0) continue;
                tui_installer_wait_reboot_or_retry("Installation cancelled by user.", SM_YEL, true);
                continue;
            }
            int m = 0;
            bool back = false;
            for (;;) {
                tui_draw_base("BF64 " BF64_VERSION " - Setup", "UP/DOWN=Select  ENTER/1/2=Start  ESC=Cancel");
                tui_draw_dialog("BF64 " BF64_VERSION " Setup");
                vga_print_center(8, "Select BFFS format option for Hard Disk 0:", SM_HDR);
                tui_draw_2opt(m, "[1] Format Unified Volume using BFFS (Quick)",
                                 "[2] Format Unified Volume using BFFS (Full)");
                uint16_t k = kbd_getkey();
                if (k == KEY_ESC) { back = true; break; }
                if (k == KEY_UP) { m = 0; continue; }
                if (k == KEY_DOWN) { m = 1; continue; }
                if (k == '1') m = 0;
                else if (k == '2') m = 1;
                else if (k != KEY_ENTER) continue;
                full_fmt = (m == 1);
                break;
            }
            if (back) continue;
        } else {
            if (!tui_confirm_window(is_repair ? "BF64 " BF64_VERSION " - Repair" : "BF64 " BF64_VERSION " - Upgrade",
                                    is_repair ? "Repair BF64 " BF64_VERSION : "Upgrade BF64 " BF64_VERSION,
                                    is_repair ? "Repair BF64 " BF64_VERSION " (Preserve User Data)"
                                              : "Upgrade to BF64 " BF64_VERSION " (Preserve User Data)",
                                    (exist == 3) ? "Unified BFFS volume and settings will be preserved."
                                                 : "Legacy BF64FS programs and settings will be preserved.",
                                    is_repair ? "Proceed with BF64 " BF64_VERSION " repair? [Y/N]"
                                              : "Proceed with BF64 " BF64_VERSION " upgrade? [Y/N]",
                                    is_repair ? "Y=Repair   N/ESC=Back" : "Y=Upgrade   N/ESC=Back")) {
                continue;
            }
            if (exist == 2) {
                migrate_to_bffs = tui_confirm_window(
                    "BF64 " BF64_VERSION " - BFFS Migration", "Migrate BF64FS to BFFS",
                    "Legacy BF64FS detected on C: (Read-Only in " BF64_VERSION ").",
                    "BFFS adds 4 KB clusters, 24-ch names & Unified System Disk.",
                    "Migrate C: from BF64FS to BFFS now? [Y/N]",
                    "Y=Migrate to BFFS (Recommended)   N=Keep BF64FS (RO)");
            }
        }

        tui_draw_base("BF64 " BF64_VERSION " - Setup",
                      upgrade ? (is_repair ? "Please wait while Setup repairs BF64 " BF64_VERSION "..."
                                           : "Please wait while Setup upgrades BF64 " BF64_VERSION "...")
                              : "Please wait while Setup installs BF64 " BF64_VERSION "...");
        tui_draw_dialog("BF64 " BF64_VERSION " Setup");

        /* Print Target Disk & Volume Summary */
        uint32_t eff_secs = (total_secs > MAX_TARGET_SECTORS) ? MAX_TARGET_SECTORS : total_secs;
        char line[64];
        int lp = 0;
        line[0] = 0;
        pak_sb_append(line, &lp, (int)sizeof(line), "Target Disk Size    : ");
        pak_sb_u32(line, &lp, (int)sizeof(line), eff_secs >> 1);
        pak_sb_append(line, &lp, (int)sizeof(line), " KB");
        vga_print_at(7, 12, line, SM_TEXT);
        vga_print_at(8, 12, "System Volume       : Primary Active (BFFS)", SM_TEXT);
        if (!upgrade && eff_secs > 64U) {
            uint32_t clusters = 0, fsecs = 0, dsecs = 0;
            bffs_calc_geom(eff_secs - 1U, &clusters, &fsecs, &dsecs);
            lp = 0;
            line[0] = 0;
            pak_sb_append(line, &lp, (int)sizeof(line), "Usable Capacity     : ");
            pak_sb_u32(line, &lp, (int)sizeof(line), clusters << 2);
            pak_sb_append(line, &lp, (int)sizeof(line), " KB (up to ");
            pak_sb_u32(line, &lp, (int)sizeof(line), dsecs * 8U);
            pak_sb_append(line, &lp, (int)sizeof(line), " files)");
            vga_print_at(9, 12, line, SM_TEXT);
        } else if (upgrade) {
            vga_print_at(9, 12, migrate_to_bffs
                ? "File System Action  : Upgrade BF64FS -> BFFS (Keep Data)"
                : (is_repair ? "File System Action  : Preserved (Repair Mode)"
                             : "File System Action  : Preserved (Upgrade Mode)"), SM_YEL);
        }

        s_bar_label = "Progress: ";
        tui_draw_bar_frame();
        bool ok = fs_install_hdd(full_fmt, upgrade, migrate_to_bffs, tui_phase_cb, tui_update_bar);
        if (ok) {
            tui_installer_wait_reboot_or_retry(
                upgrade ? (migrate_to_bffs
                    ? "BF64 " BF64_VERSION " upgrade & BFFS migration completed."
                    : (is_repair ? "BF64 " BF64_VERSION " repair completed. User data preserved."
                                 : "BF64 " BF64_VERSION " upgrade completed. User data preserved."))
                        : "BF64 " BF64_VERSION " (Unified BFFS) installation completed.",
                SM_GRN, false);
        } else {
            tui_installer_wait_reboot_or_retry("ERROR: Installation/Migration failed (HDD I/O error).", SM_RED, true);
        }
    }
}

void tui_reboot(void) {
    if (g_prog_ram[0] != 0) {
        if (!tui_confirm_window("BF64 " BF64_VERSION " - System Restart", "Restart Computer",
                                "WARNING: Unsaved program in memory.",
                                "Unsaved changes in Program RAM will be lost.",
                                "Restart the computer now? [Y/N]",
                                "Y=Restart   N/ESC=Cancel")) {
            tui_exit_to_shell();
            return;
        }
    }
    sys_reboot();
}

void tui_shutdown(void) {
    if (g_prog_ram[0] != 0) {
        if (!tui_confirm_window("BF64 " BF64_VERSION " - Shut Down", "Shut Down Computer",
                                "WARNING: Unsaved program in memory.",
                                "Unsaved changes in Program RAM will be lost.",
                                "Shut down the computer now? [Y/N]",
                                "Y=Shut Down   N/ESC=Cancel")) {
            tui_exit_to_shell();
            return;
        }
    }
    sys_shutdown();
}
