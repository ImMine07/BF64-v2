#include "bf64.h"

/* =========================================================================
 * BF64FS v2 File System Engine (32-bit Protected Mode)
 *   - Fully compatible with BF64 v1.3 superblock & 16 KB slot format
 *   - Supports A:/B: Floppy (82077AA) and C:..Z: IDE (PIO) / SATA (AHCI)
 * ========================================================================= */

static uint8_t s_sec[512];
static uint8_t s_slot_buf[16384];
static uint8_t s_zero_chunk[512 * 32];

bool fs_letter_to_dev_id(char ltr, uint8_t *out_dev) {
    ltr = k_toupper(ltr);
    if (ltr == 'A') { *out_dev = DEV_FLOPPY_A; return true; }
    if (ltr == 'B') { *out_dev = DEV_FLOPPY_B; return true; }
    if (ltr >= 'C' && ltr <= 'Z') { *out_dev = (uint8_t)(ltr - 'C'); return true; }
    return false;
}

char fs_dev_id_to_letter(uint8_t dev_id) {
    if (dev_id == DEV_FLOPPY_A) return 'A';
    if (dev_id == DEV_FLOPPY_B) return 'B';
    if (dev_id < MAX_ATA_DRIVES) return (char)('C' + dev_id);
    return '?';
}

static bool blk_identify(uint8_t dev_id, uint32_t *out_secs) {
    if (dev_id < MAX_ATA_DRIVES) return ata_identify(dev_id, out_secs);
    if (dev_id == DEV_FLOPPY_A)  return fdc_probe(0, out_secs);
    if (dev_id == DEV_FLOPPY_B)  return fdc_probe(1, out_secs);
    return false;
}

bool fs_blk_read(uint8_t dev_id, uint32_t lba, uint8_t cnt, void *buf) {
    if (dev_id < MAX_ATA_DRIVES) return ata_read_sectors(dev_id, lba, cnt, buf);
    if (dev_id == DEV_FLOPPY_A)  return fdc_read_sectors(0, lba, cnt, buf);
    if (dev_id == DEV_FLOPPY_B)  return fdc_read_sectors(1, lba, cnt, buf);
    return false;
}

static bool blk_write(uint8_t dev_id, uint32_t lba, uint8_t cnt, const void *buf) {
    if (dev_id < MAX_ATA_DRIVES) return ata_write_sectors(dev_id, lba, cnt, buf);
    if (dev_id == DEV_FLOPPY_A)  return fdc_write_sectors(0, lba, cnt, buf);
    if (dev_id == DEV_FLOPPY_B)  return fdc_write_sectors(1, lba, cnt, buf);
    return false;
}

static void blk_flush(uint8_t dev_id) {
    if (dev_id < MAX_ATA_DRIVES) ata_flush(dev_id);
}

bool fs_read_raw_sector(uint8_t dev_id, uint32_t lba, void *buf) {
    return fs_blk_read(dev_id, lba, 1, buf);
}

static bool is_valid_superblock(const uint8_t *buf) {
    return buf[0] == 'B' && buf[1] == 'F' && buf[2] == '6' && buf[3] == '4' &&
           buf[4] == 2 && pak_rd16(buf + 16) > 0;
}

static bool is_bf64exec_sector(const uint8_t *buf) {
    return k_memcmp(buf + 3, "bf64exec", 8) == 0 && pak_rd16(buf + 0x1FE) == 0xAA55;
}

static bool is_bf64app_sector(const uint8_t *buf) {
    return k_memcmp(buf + 3, BF64_APP_SIG, 8) == 0;
}

static uint32_t find_volume_base_lba(uint8_t dev_id, bool *out_bf64exec, bool *out_bf64app, char *out_title33) {
    if (out_bf64exec) *out_bf64exec = false;
    if (out_bf64app)  *out_bf64app  = false;
    if (!fs_blk_read(dev_id, 0, 1, s_sec)) return 0xFFFFFFFFU;
    if (is_bf64app_sector(s_sec)) {
        if (out_bf64app) *out_bf64app = true;
        if (out_title33) {
            const Bf64AppHeader *hdr = (const Bf64AppHeader *)(const void *)s_sec;
            k_memcpy(out_title33, hdr->title, 32);
            out_title33[32] = 0;
        }
        return 0;
    }
    if (is_bf64exec_sector(s_sec)) {
        if (out_bf64exec) *out_bf64exec = true;
        return 0;
    }
    if (is_valid_superblock(s_sec)) return 0;
    if (dev_id < MAX_ATA_DRIVES && pak_rd16(s_sec + 0x1FE) == 0xAA55 && s_sec[0x1CE + 4] == 0xBF) {
        uint32_t p2 = pak_rd32(s_sec + 0x1CE + 8);
        if (p2 > 0) return p2;
    }
    return 0;
}

static bool probe_count_cb(uint16_t slot, const uint8_t *ent, uint32_t dsec,
                           const uint8_t *sec512, void *ctx) {
    (void)slot; (void)dsec; (void)sec512;
    uint16_t *used = (uint16_t *)ctx;
    if (ent[0] == 1) (*used)++;
    return true;
}

bool fs_probe_drive(uint8_t dev_id, DriveInfo *out) {
    k_memset(out, 0, sizeof(*out));
    if (dev_id >= MAX_ALL_DRIVES) return false;
    out->ata_idx = dev_id;
    out->letter = fs_dev_id_to_letter(dev_id);
    out->is_floppy = (dev_id >= MAX_ATA_DRIVES);

    uint32_t secs = 0;
    if (!blk_identify(dev_id, &secs)) return false;
    out->present = true;
    out->total_sectors = secs;

    bool is_exec = false, is_app = false;
    uint32_t base = find_volume_base_lba(dev_id, &is_exec, &is_app, out->app_title);
    if (base == 0xFFFFFFFFU) return true;
    out->base_lba = base;
    out->is_bf64exec = is_exec;
    out->is_bf64app  = is_app;
    if (is_exec || is_app) return true;

    if (!fs_blk_read(dev_id, base, 1, s_sec)) return true;
    if (!is_valid_superblock(s_sec)) return true;

    out->formatted = true;
    out->data_lba  = pak_rd32(s_sec + 12);
    out->max_slots = pak_rd16(s_sec + 16);

    uint16_t used = 0;
    (void)pak_dir_scan(dev_id, base, out->max_slots, false, probe_count_cb, &used);
    out->used_slots = used;
    return true;
}

void fs_load_os_cfg(void) {
    g_vm_opt_mode = 0;
    g_shell_mode  = 0;
    uint32_t secs = 0;
    if (!ata_identify(0, &secs)) return;
    uint32_t base = find_volume_base_lba(0, NULL, NULL, NULL);
    if (base == 0xFFFFFFFFU) return;
    if (!ata_read_sectors(0, base, 1, s_sec)) return;
    if (!is_valid_superblock(s_sec)) return;
    if (s_sec[5] == 1) g_vm_opt_mode = 1;
    if (s_sec[6] == 1) g_shell_mode  = 1;
}

void fs_save_os_cfg(void) {
    uint32_t secs = 0;
    if (!ata_identify(0, &secs)) return;
    uint32_t base = find_volume_base_lba(0, NULL, NULL, NULL);
    if (base == 0xFFFFFFFFU) return;
    if (!ata_read_sectors(0, base, 1, s_sec)) return;
    if (!is_valid_superblock(s_sec)) return;
    s_sec[5] = g_vm_opt_mode;
    s_sec[6] = g_shell_mode;
    if (ata_write_sectors(0, base, 1, s_sec)) ata_flush(0);
}

static bool zero_and_verify_range(uint8_t dev_id, uint32_t start_lba, uint32_t total_cnt,
                                  void (*progress_cb)(uint32_t cur, uint32_t tot),
                                  bool is_verify_phase) {
    k_memset(s_zero_chunk, 0, sizeof(s_zero_chunk));
    uint32_t done = 0;
    uint8_t max_chunk = (dev_id >= MAX_ATA_DRIVES) ? 8 : 32;
    if (progress_cb) progress_cb(0, total_cnt);
    while (done < total_cnt) {
        uint8_t chunk = (total_cnt - done > max_chunk) ? max_chunk : (uint8_t)(total_cnt - done);
        if (!is_verify_phase) {
            if (!blk_write(dev_id, start_lba + done, chunk, s_zero_chunk)) return false;
        } else {
            if (!fs_blk_read(dev_id, start_lba + done, chunk, s_zero_chunk)) return false;
            const uint32_t *w = (const uint32_t *)(const void *)s_zero_chunk;
            uint32_t words = (uint32_t)chunk * 128U;
            for (uint32_t i = 0; i < words; i++) {
                if (w[i] != 0) return false;
            }
        }
        done += chunk;
        if (progress_cb) progress_cb(done, total_cnt);
    }
    return true;
}

void fs_calc_geom(uint32_t vol_secs, uint16_t *out_slots, uint16_t *out_dir_secs) {
    uint32_t avail = (vol_secs > 1) ? (vol_secs - 1) : 0;
    uint32_t slots = avail >> 5;
    if (slots > 65535U) slots = 65535U;
    while (slots > 0) {
        uint32_t dsecs = (slots + 31U) >> 5;
        if ((slots << 5) + dsecs <= avail) {
            *out_slots = (uint16_t)slots;
            *out_dir_secs = (uint16_t)dsecs;
            return;
        }
        slots--;
    }
    *out_slots = 0;
    *out_dir_secs = 0;
}

bool fs_defrag_drive(uint8_t dev_id, uint32_t base_lba, uint16_t *moved_out, uint16_t *cleaned_out,
                     void (*progress_cb)(uint32_t cur, uint32_t tot)) {
    if (!fs_blk_read(dev_id, base_lba, 1, s_sec)) return false;
    if (!is_valid_superblock(s_sec)) return false;

    uint32_t data_lba    = pak_rd32(s_sec + 12);
    uint16_t max_slots   = pak_rd16(s_sec + 16);
    uint32_t total_dsecs = ((uint32_t)max_slots + 31U) >> 5;
    uint16_t write_slot  = 1, moved = 0, cleaned = 0;
    uint32_t buf_start   = 0xFFFFFFFFU;
    uint32_t buf_cnt     = 0;
    uint8_t *dbuf        = pak_dir_buf();

    if (progress_cb) progress_cb(0, max_slots);

    for (uint32_t r = 1; r <= max_slots; r++) {
        uint32_t dsec = (r - 1U) >> 5;
        if (buf_start == 0xFFFFFFFFU || dsec < buf_start || dsec >= buf_start + buf_cnt) {
            if (!pak_dir_read_chunk(dev_id, base_lba, dsec, total_dsecs, &buf_cnt)) return false;
            buf_start = dsec;
        }
        uint32_t off = ((dsec - buf_start) << 9) + (((r - 1U) & 31U) << 4);
        uint8_t *ent = dbuf + off;

        if (ent[0] == 1) {
            if (r != write_slot) {
                uint8_t saved_ent[16];
                k_memcpy(saved_ent, ent, 16);
                uint32_t src_lba = data_lba + (r - 1U) * 32U;
                uint32_t dst_lba = data_lba + (uint32_t)(write_slot - 1U) * 32U;
                if (!fs_blk_read(dev_id, src_lba, 32, s_slot_buf)) return false;
                if (!blk_write(dev_id, dst_lba, 32, s_slot_buf)) return false;

                /* Clear old directory entry */
                uint32_t rsec_lba = base_lba + 1U + dsec;
                k_memset(ent, 0, 16);
                if (!blk_write(dev_id, rsec_lba, 1, dbuf + ((dsec - buf_start) << 9))) return false;

                /* Write new directory entry */
                uint32_t wdsec = (uint32_t)(write_slot - 1U) >> 5;
                uint32_t wsec_lba = base_lba + 1U + wdsec;
                if (wdsec >= buf_start && wdsec < buf_start + buf_cnt) {
                    uint8_t *wsec_ptr = dbuf + ((wdsec - buf_start) << 9);
                    k_memcpy(wsec_ptr + (((write_slot - 1U) & 31U) << 4), saved_ent, 16);
                    if (!blk_write(dev_id, wsec_lba, 1, wsec_ptr)) return false;
                } else {
                    if (!fs_blk_read(dev_id, wsec_lba, 1, s_sec)) return false;
                    k_memcpy(s_sec + (((write_slot - 1U) & 31U) << 4), saved_ent, 16);
                    if (!blk_write(dev_id, wsec_lba, 1, s_sec)) return false;
                }
                moved++;
            }
            write_slot++;
        } else {
            const uint32_t *ew = (const uint32_t *)(const void *)ent;
            if ((ew[0] | ew[1] | ew[2] | ew[3]) != 0) {
                k_memset(ent, 0, 16);
                if (!blk_write(dev_id, base_lba + 1U + dsec, 1, dbuf + ((dsec - buf_start) << 9))) return false;
                cleaned++;
            }
        }
        if (progress_cb && ((r & 63U) == 0 || r == max_slots)) progress_cb(r, max_slots);
    }
    if (moved > 0 || cleaned > 0) blk_flush(dev_id);
    if (moved_out) *moved_out = moved;
    if (cleaned_out) *cleaned_out = cleaned;
    return true;
}

bool fs_format_drive(uint8_t dev_id, uint32_t base_lba, uint32_t total_secs, bool full_mode,
                     uint16_t *slots_out, void (*phase_cb)(const char *msg),
                     void (*progress_cb)(uint32_t cur, uint32_t tot)) {
    if (total_secs > MAX_TARGET_SECTORS) total_secs = MAX_TARGET_SECTORS;
    if (total_secs <= base_lba + 34U) return false;
    uint32_t vol_secs = total_secs - base_lba;
    uint16_t max_slots = 0, dir_secs = 0;
    fs_calc_geom(vol_secs, &max_slots, &dir_secs);
    if (max_slots == 0) return false;

    uint32_t wipe_cnt = full_mode ? vol_secs : (uint32_t)(1U + dir_secs);
    if (phase_cb) phase_cb(full_mode ? "Erasing all sectors (Full Format)..."
                                     : "Initializing file system (Quick Format)...");
    if (!zero_and_verify_range(dev_id, base_lba, wipe_cnt, progress_cb, false)) return false;

    if (phase_cb) phase_cb(full_mode ? "Verifying disk surface..."
                                     : "Verifying file system metadata...");
    if (!zero_and_verify_range(dev_id, base_lba, wipe_cnt, progress_cb, true)) return false;

    k_memset(s_sec, 0, 512);
    s_sec[0] = 'B'; s_sec[1] = 'F'; s_sec[2] = '6'; s_sec[3] = '4';
    s_sec[4] = 2;
    pak_wr32(s_sec + 8,  base_lba);
    pak_wr32(s_sec + 12, base_lba + 1U + dir_secs);
    pak_wr32(s_sec + 16, max_slots);
    pak_wr16(s_sec + 20, dir_secs);
    pak_wr16(s_sec + 22, 32);
    if (!blk_write(dev_id, base_lba, 1, s_sec)) return false;
    blk_flush(dev_id);

    if (slots_out) *slots_out = max_slots;
    return true;
}

/* Returns: 0 = none, 1 = BF64 found (P1 < 128 sectors), 2 = BF64 found (P1 >= 128 sectors, upgrade OK) */
int fs_detect_existing_c(uint32_t *p1_lba, uint32_t *p1_cnt, uint32_t *p2_lba) {
    uint32_t secs = 0;
    if (!ata_identify(0, &secs)) return 0;
    if (!ata_read_sectors(0, 0, 1, s_sec)) return 0;

    if (is_valid_superblock(s_sec)) {
        if (p1_lba) *p1_lba = 0;
        if (p1_cnt) *p1_cnt = 0;
        if (p2_lba) *p2_lba = 0;
        return 1;
    }
    if (pak_rd16(s_sec + 0x1FE) != 0xAA55) return 0;
    if (s_sec[0x1BE + 4] != 0xDA || s_sec[0x1CE + 4] != 0xBF) return 0;

    uint32_t l1 = pak_rd32(s_sec + 0x1BE + 8);
    uint32_t c1 = pak_rd32(s_sec + 0x1BE + 12);
    uint32_t l2 = pak_rd32(s_sec + 0x1CE + 8);
    if (l2 == 0) return 0;

    if (!ata_read_sectors(0, l2, 1, s_sec)) return 0;
    if (!is_valid_superblock(s_sec)) return 0;

    if (p1_lba) *p1_lba = l1;
    if (p1_cnt) *p1_cnt = c1;
    if (p2_lba) *p2_lba = l2;
    if (l1 >= 1 && c1 >= P1_SECTORS && l1 + P1_SECTORS <= l2) return 2;
    return 1;
}

bool fs_install_hdd(bool full_mode, bool upgrade_only,
                    void (*phase_cb)(const char *msg),
                    void (*progress_cb)(uint32_t cur, uint32_t tot)) {
    uint32_t total_secs = 0;
    if (!ata_identify(0, &total_secs)) return false;
    if (total_secs > MAX_TARGET_SECTORS) total_secs = MAX_TARGET_SECTORS;
    if (total_secs < P2_DEFAULT_LBA + 35U) return false;

    uint8_t saved_ptbl[64];
    uint32_t p1_lba = 1, p1_cnt = P1_SECTORS, p2_lba = P2_DEFAULT_LBA;

    if (upgrade_only) {
        if (!ata_read_sectors(0, 0, 1, s_sec)) return false;
        k_memcpy(saved_ptbl, s_sec + 0x1BE, 64);
        p1_lba = pak_rd32(saved_ptbl + 8);
        p1_cnt = pak_rd32(saved_ptbl + 12);
        p2_lba = pak_rd32(saved_ptbl + 16 + 8);
        if (p1_lba == 0 || p1_cnt < P1_SECTORS || p1_lba + P1_SECTORS > p2_lba) return false;

        if (phase_cb) phase_cb("Formatting Partition 1 (OS)...");
        if (!zero_and_verify_range(0, p1_lba, P1_SECTORS, progress_cb, false)) return false;
        if (phase_cb) phase_cb("Verifying Partition 1 (OS)...");
        if (!zero_and_verify_range(0, p1_lba, P1_SECTORS, progress_cb, true)) return false;
    } else {
        uint16_t max_slots = 0, dir_secs = 0;
        fs_calc_geom(total_secs - P2_DEFAULT_LBA, &max_slots, &dir_secs);
        if (max_slots == 0) return false;

        uint32_t wipe_cnt = full_mode ? total_secs : (P2_DEFAULT_LBA + 1U + dir_secs);
        if (phase_cb) phase_cb(full_mode ? "Formatting entire disk (Full)..."
                                         : "Formatting system & metadata (Quick)...");
        if (!zero_and_verify_range(0, 0, wipe_cnt, progress_cb, false)) return false;
        if (phase_cb) phase_cb(full_mode ? "Verifying disk surface..."
                                         : "Verifying file system metadata...");
        if (!zero_and_verify_range(0, 0, wipe_cnt, progress_cb, true)) return false;

        /* Build clean MBR partition table */
        k_memset(saved_ptbl, 0, 64);
        saved_ptbl[0] = 0x80; saved_ptbl[2] = 0x02; saved_ptbl[4] = 0xDA;
        saved_ptbl[5] = 0xFE; saved_ptbl[6] = 0xFF; saved_ptbl[7] = 0xFF;
        pak_wr32(saved_ptbl + 8,  1);
        pak_wr32(saved_ptbl + 12, P1_SECTORS);

        saved_ptbl[16 + 1] = 0xFE; saved_ptbl[16 + 2] = 0xFF; saved_ptbl[16 + 3] = 0xFF;
        saved_ptbl[16 + 4] = 0xBF; saved_ptbl[16 + 5] = 0xFE; saved_ptbl[16 + 6] = 0xFF; saved_ptbl[16 + 7] = 0xFF;
        pak_wr32(saved_ptbl + 16 + 8,  P2_DEFAULT_LBA);
        pak_wr32(saved_ptbl + 16 + 12, total_secs - P2_DEFAULT_LBA);

        /* Write Partition 2 BF64FS v2 superblock */
        k_memset(s_sec, 0, 512);
        s_sec[0] = 'B'; s_sec[1] = 'F'; s_sec[2] = '6'; s_sec[3] = '4';
        s_sec[4] = 2;
        s_sec[5] = g_vm_opt_mode;
        s_sec[6] = g_shell_mode;
        pak_wr32(s_sec + 8,  P2_DEFAULT_LBA);
        pak_wr32(s_sec + 12, P2_DEFAULT_LBA + 1U + dir_secs);
        pak_wr32(s_sec + 16, max_slots);
        pak_wr16(s_sec + 20, dir_secs);
        pak_wr16(s_sec + 22, 32);
        if (!ata_write_sectors(0, P2_DEFAULT_LBA, 1, s_sec)) return false;
    }

    if (phase_cb) phase_cb("Copying BF64 v2.0 operating system files...");
    /* Write MBR (embedded template + partition table) */
    k_memcpy(s_sec, g_mbr_template, 512);
    k_memcpy(s_sec + 0x1BE, saved_ptbl, 64);
    pak_wr16(s_sec + 0x1FE, 0xAA55);
    if (!ata_write_sectors(0, 0, 1, s_sec)) return false;

    /* Write Stage 2 PM32 trampoline (1 sector @ p1_lba) */
    if (!ata_write_sectors(0, p1_lba, 1, (const void *)STAGE2_PHYS_ADDR)) return false;

    /* Write 32-bit Kernel binary (127 sectors @ p1_lba+1) */
    const uint8_t *kptr = (const uint8_t *)KERNEL_PHYS_ADDR;
    for (uint32_t s = 0; s < KERNEL_MAX_SECTORS; ) {
        uint8_t chunk = (KERNEL_MAX_SECTORS - s > 32) ? 32 : (uint8_t)(KERNEL_MAX_SECTORS - s);
        if (!ata_write_sectors(0, p1_lba + 1U + s, chunk, kptr + s * 512U)) return false;
        s += chunk;
        if (progress_cb) progress_cb(s, KERNEL_MAX_SECTORS);
    }
    ata_flush(0);
    return true;
}

bool fs_uninstall_hdd(void (*phase_cb)(const char *msg)) {
    uint32_t p1_lba = 0, p1_cnt = 0, p2_lba = 0;
    int st = fs_detect_existing_c(&p1_lba, &p1_cnt, &p2_lba);
    if (st == 0) return false;

    if (phase_cb) phase_cb("Removing boot loader, kernel & BF64FS metadata...");
    if (!zero_and_verify_range(0, 0, 1, NULL, false)) return false;
    if (!zero_and_verify_range(0, 0, 1, NULL, true)) return false;

    if (p1_lba > 0 && p1_cnt > 0) {
        uint32_t erase_p1 = (p1_cnt > P1_SECTORS) ? P1_SECTORS : p1_cnt;
        if (!zero_and_verify_range(0, p1_lba, erase_p1, NULL, false)) return false;
        if (!zero_and_verify_range(0, p1_lba, erase_p1, NULL, true)) return false;
    }

    if (p2_lba > 0) {
        if (!zero_and_verify_range(0, p2_lba, 1, NULL, false)) return false;
        if (!zero_and_verify_range(0, p2_lba, 1, NULL, true)) return false;
    }
    ata_flush(0);
    return true;
}

/* --- Shell Disk Commands: DIR, SAVE, LOAD, DEL --- */

static bool parse_drive_and_name(const char *arg, uint8_t *out_dev, char *out_name13) {
    arg = pak_skip_spaces(arg);
    bool quoted = false;
    if (*arg == '"') { quoted = true; arg++; }

    if (arg[1] != ':' || !fs_letter_to_dev_id(arg[0], out_dev)) return false;
    arg += 2;

    int len = 0;
    while (*arg) {
        if (quoted && *arg == '"') { arg++; break; }
        if (!quoted && (*arg == ' ' || *arg == ',')) break;
        if (len < 12) out_name13[len++] = k_toupper(*arg);
        arg++;
    }
    out_name13[len] = 0;
    arg = pak_skip_spaces(arg);
    /* Allow optional C64/v1.3 trailing device suffix like ,8 */
    if (*arg == ',') {
        arg++;
        while (*arg == ' ' || (*arg >= '0' && *arg <= '9')) arg++;
    }
    return (*arg == 0 && len > 0);
}

void cmd_dir_all(void) {
    ata_init();
    vga_shell_puts("DRIVES (USED/TOTAL KB, SLOTS):\n");
    int found = 0;
    char line[64];
    for (int idx = 0; idx < (int)MAX_ALL_DRIVES; idx++) {
        uint8_t dev_id = pak_drive_slot_to_dev_id(idx);
        DriveInfo di;
        if (!fs_probe_drive(dev_id, &di)) continue;
        found++;
        pak_format_drive_summary(&di, line, (int)sizeof(line));
        vga_shell_puts(line);
        vga_shell_putchar('\n');
    }
    if (found == 0) {
        vga_shell_puts("NO DRIVES DETECTED.\n");
    }
}

typedef struct {
    uint16_t used;
    bool     brk;
} DirListCtx;

static bool dir_list_cb(uint16_t slot, const uint8_t *ent, uint32_t dsec,
                        const uint8_t *sec512, void *ctx) {
    (void)slot; (void)dsec; (void)sec512;
    DirListCtx *c = (DirListCtx *)ctx;
    if (ent[0] == 1) {
        if (kbd_check_esc()) { c->brk = true; return false; }
        c->used++;
        vga_shell_put_u32_pad(pak_rd16(ent + 14), 6);
        vga_shell_putchar('"');
        char nm[13];
        pak_extract_entry_name(ent, nm);
        vga_shell_puts(nm);
        vga_shell_puts("\" BF\n");
    }
    return true;
}

void cmd_dir_drive(char ltr) {
    uint8_t dev_id = 0;
    if (!fs_letter_to_dev_id(ltr, &dev_id)) { vga_shell_puts("\n?DEVICE NOT PRESENT ERROR"); return; }
    DriveInfo di;
    if (!fs_probe_drive(dev_id, &di)) {
        vga_shell_puts("\n?DEVICE NOT PRESENT ERROR");
        return;
    }
    if (di.is_bf64app) {
        vga_shell_puts("0 \"BF64APP: ");
        vga_shell_puts(di.app_title[0] ? di.app_title : "32-BIT APP");
        vga_shell_puts("\" 01 2A\n");
        return;
    }
    if (di.is_bf64exec) {
        vga_shell_puts("0 \"BF64EXEC BOOT DISK\" 01 2A\n");
        return;
    }
    if (!di.formatted) {
        vga_shell_puts("\n?DEVICE NOT PRESENT ERROR");
        return;
    }
    vga_shell_puts("0 \"BF64 v2.0 VOLUME\" 01 2A\n");
    DirListCtx ctx = { 0, false };
    int rc = pak_dir_scan(di.ata_idx, di.base_lba, di.max_slots, true, dir_list_cb, &ctx);
    if (rc == PAK_DIR_BREAK || ctx.brk) { vga_shell_puts("\nBREAK"); return; }
    if (rc == PAK_DIR_IOERR) { vga_shell_puts("\n?DEVICE NOT PRESENT ERROR"); return; }
    vga_shell_put_u32(di.max_slots - ctx.used);
    vga_shell_puts(" SLOTS FREE.\n");
}

static uint16_t find_prog_bytes(void) {
    uint16_t p = 0;
    while (p < PROG_LIMIT && g_prog_ram[p] != 0) {
        p = (uint16_t)(p + g_prog_ram[p]);
    }
    return (p < PROG_LIMIT) ? (uint16_t)(p + 1) : PROG_LIMIT;
}

typedef struct {
    const char *name;
    bool        wildcard;
    bool        want_free;
    bool        copy_sec;
    uint16_t    found_slot;
    uint16_t    first_free;
    uint32_t    found_dsec;
} DirFindCtx;

static bool dir_find_cb(uint16_t slot, const uint8_t *ent, uint32_t dsec,
                        const uint8_t *sec512, void *ctx) {
    DirFindCtx *c = (DirFindCtx *)ctx;
    if (ent[0] == 1) {
        char en[13];
        pak_extract_entry_name(ent, en);
        if (c->wildcard || k_strcasecmp(en, c->name) == 0) {
            c->found_slot = slot;
            c->found_dsec = dsec;
            if (c->copy_sec) k_memcpy(s_sec, sec512, 512);
            return false; /* Stop early */
        }
    } else if (c->want_free && c->first_free == 0) {
        c->first_free = slot;
    }
    return true;
}

void cmd_save_file(const char *arg) {
    uint8_t drv = 0;
    char name[13];
    if (!parse_drive_and_name(arg, &drv, name)) { vga_shell_puts("\n?SYNTAX ERROR"); return; }
    DriveInfo di;
    if (!fs_probe_drive(drv, &di) || !di.formatted) { vga_shell_puts("\n?DEVICE NOT PRESENT ERROR"); return; }

    DirFindCtx fc = { name, false, true, false, 0, 0, 0 };
    if (pak_dir_scan(drv, di.base_lba, di.max_slots, false, dir_find_cb, &fc) == PAK_DIR_IOERR) {
        vga_shell_puts("\n?DEVICE NOT PRESENT ERROR");
        return;
    }
    uint16_t target = fc.found_slot ? fc.found_slot : fc.first_free;
    if (target == 0) { vga_shell_puts("\n?DISK FULL ERROR"); return; }

    vga_shell_puts("SAVING ");
    vga_shell_puts(name);
    vga_shell_putchar('\n');

    uint16_t bytes = find_prog_bytes();
    uint32_t slot_lba = di.data_lba + (uint32_t)(target - 1) * 32U;
    if (!blk_write(drv, slot_lba, 32, g_prog_ram)) { vga_shell_puts("\n?DEVICE NOT PRESENT ERROR"); return; }

    uint32_t tdsec = (uint32_t)((target - 1) >> 5);
    if (!fs_blk_read(drv, di.base_lba + 1 + tdsec, 1, s_sec)) { vga_shell_puts("\n?DEVICE NOT PRESENT ERROR"); return; }
    uint8_t *ent = s_sec + (((target - 1) & 31) << 4);
    k_memset(ent, 0, 16);
    ent[0] = 1;
    k_memcpy(ent + 1, name, k_strlen(name));
    pak_wr16(ent + 14, bytes);
    if (!blk_write(drv, di.base_lba + 1 + tdsec, 1, s_sec)) { vga_shell_puts("\n?DEVICE NOT PRESENT ERROR"); return; }
    blk_flush(drv);
}

void cmd_load_file(const char *arg) {
    uint8_t drv = 0;
    char name[13];
    if (!parse_drive_and_name(arg, &drv, name)) { vga_shell_puts("\n?SYNTAX ERROR"); return; }
    if (name[0] == '$' && name[1] == 0) {
        cmd_dir_drive(fs_dev_id_to_letter(drv));
        return;
    }
    DriveInfo di;
    if (!fs_probe_drive(drv, &di) || !di.formatted) { vga_shell_puts("\n?DEVICE NOT PRESENT ERROR"); return; }

    vga_shell_puts("SEARCHING FOR ");
    vga_shell_puts(name);
    vga_shell_putchar('\n');

    DirFindCtx fc = { name, (name[0] == '*' && name[1] == 0), false, false, 0, 0, 0 };
    if (pak_dir_scan(drv, di.base_lba, di.max_slots, false, dir_find_cb, &fc) == PAK_DIR_IOERR) {
        vga_shell_puts("\n?DEVICE NOT PRESENT ERROR");
        return;
    }
    if (fc.found_slot == 0) { vga_shell_puts("\n?FILE NOT FOUND ERROR"); return; }

    vga_shell_puts("LOADING\n");
    uint32_t slot_lba = di.data_lba + (uint32_t)(fc.found_slot - 1) * 32U;
    if (!fs_blk_read(drv, slot_lba, 32, g_prog_ram)) { vga_shell_puts("\n?DEVICE NOT PRESENT ERROR"); return; }
    g_prog_ram[PROG_LIMIT] = 0;
}

void cmd_del_file(const char *arg) {
    uint8_t drv = 0;
    char name[13];
    if (!parse_drive_and_name(arg, &drv, name)) { vga_shell_puts("\n?SYNTAX ERROR"); return; }
    DriveInfo di;
    if (!fs_probe_drive(drv, &di) || !di.formatted) { vga_shell_puts("\n?DEVICE NOT PRESENT ERROR"); return; }

    DirFindCtx fc = { name, false, false, true, 0, 0, 0 };
    if (pak_dir_scan(drv, di.base_lba, di.max_slots, false, dir_find_cb, &fc) == PAK_DIR_IOERR) {
        vga_shell_puts("\n?DEVICE NOT PRESENT ERROR");
        return;
    }
    if (fc.found_slot == 0) { vga_shell_puts("\n?FILE NOT FOUND ERROR"); return; }

    k_memset(s_sec + (((fc.found_slot - 1) & 31) << 4), 0, 16);
    if (!blk_write(drv, di.base_lba + 1 + fc.found_dsec, 1, s_sec)) { vga_shell_puts("\n?DEVICE NOT PRESENT ERROR"); return; }
    k_memset(s_slot_buf, 0, sizeof(s_slot_buf));
    blk_write(drv, di.data_lba + (uint32_t)(fc.found_slot - 1) * 32U, 32, s_slot_buf);
    blk_flush(drv);

    vga_shell_puts("DELETED ");
    vga_shell_puts(name);
    vga_shell_putchar('\n');
}
