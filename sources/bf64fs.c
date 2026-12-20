#include "bf64.h"

/* =========================================================================
 * BFFS v1 & Legacy BF64FS v2 (Read-Only + Migration) File System Engine
 *   - BFFS v1: 4 KB clusters (8 sectors), 24-char filenames, linked-list
 *     cluster allocation (Next-Cluster Table), Unified System + Data HDD
 *   - BF64FS v2: Read-only compatibility (DIR / LOAD / Probe) + in-place
 *     migration to BFFS (Setup Upgrade & Shell CONVERT X:)
 * ========================================================================= */

static uint8_t s_sec[512];
static uint8_t s_slot_buf[16384];
static uint8_t s_zero_chunk[512 * 32];

/* 1-sector Next-Cluster Table (FAT) cache for fast linked-list traversal */
static uint8_t  s_fat_sec[512];
static uint8_t  s_fat_dev   = 0xFF;
static uint32_t s_fat_lba   = 0xFFFFFFFFU;
static bool     s_fat_dirty = false;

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

/* --- Superblock & Media Signatures --- */

static bool is_bf64_superblock(const uint8_t *buf) {
    return buf[0] == 'B' && buf[1] == 'F' && buf[2] == '6' && buf[3] == '4' &&
           buf[4] == 2 && pak_rd16(buf + 16) > 0;
}

static bool is_bffs_superblock(const uint8_t *buf) {
    return buf[0] == 'B' && buf[1] == 'F' && buf[2] == 'F' && buf[3] == 'S' &&
           buf[4] == 1 && pak_rd32(buf + 0x28) > 0 &&
           pak_rd16(buf + 0x2E) == BFFS_CLUSTER_SECS;
}

static bool is_bf64exec_sector(const uint8_t *buf) {
    return k_memcmp(buf + 3, "bf64exec", 8) == 0 && pak_rd16(buf + 0x1FE) == 0xAA55;
}

static bool is_bf64app_sector(const uint8_t *buf) {
    return k_memcmp(buf + 3, BF64_APP_SIG, 8) == 0;
}

/* --- BFFS FAT (Next-Cluster Linked-List Table) Cache --- */

static void bffs_fat_invalidate(void) {
    s_fat_dev   = 0xFF;
    s_fat_lba   = 0xFFFFFFFFU;
    s_fat_dirty = false;
}

static bool bffs_fat_flush(void) {
    if (!s_fat_dirty || s_fat_dev == 0xFF) return true;
    if (!blk_write(s_fat_dev, s_fat_lba, 1, s_fat_sec)) return false;
    s_fat_dirty = false;
    return true;
}

static bool bffs_fat_load(uint8_t dev_id, uint32_t lba) {
    if (s_fat_dev == dev_id && s_fat_lba == lba) return true;
    if (!bffs_fat_flush()) return false;
    if (!fs_blk_read(dev_id, lba, 1, s_fat_sec)) {
        bffs_fat_invalidate();
        return false;
    }
    s_fat_dev = dev_id;
    s_fat_lba = lba;
    s_fat_dirty = false;
    return true;
}

static bool bffs_fat_get(uint8_t dev_id, uint32_t fat_lba, uint32_t cl, uint32_t *out) {
    if (!bffs_fat_load(dev_id, fat_lba + (cl >> 7))) return false;
    *out = pak_rd32(s_fat_sec + ((cl & 127U) << 2));
    return true;
}

static bool bffs_fat_set(uint8_t dev_id, uint32_t fat_lba, uint32_t cl, uint32_t val) {
    if (!bffs_fat_load(dev_id, fat_lba + (cl >> 7))) return false;
    pak_wr32(s_fat_sec + ((cl & 127U) << 2), val);
    s_fat_dirty = true;
    return true;
}

/* --- Volume Discovery & Probing --- */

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
    if (is_bffs_superblock(s_sec) || is_bf64_superblock(s_sec)) return 0;

    if (dev_id < MAX_ATA_DRIVES && pak_rd16(s_sec + 0x1FE) == 0xAA55) {
        /* Pure Unified BFFS Disk: Single Partition 1 (type 0xBF, no P2, SB @ p1) */
        if (s_sec[0x1BE + 4] == 0xBF && s_sec[0x1CE + 4] == 0) {
            uint32_t p1 = pak_rd32(s_sec + 0x1BE + 8);
            if (p1 > 0) return p1;
        }
        /* Legacy 2-Partition HDD: Partition 2 (type 0xBF) */
        if (s_sec[0x1CE + 4] == 0xBF) {
            uint32_t p2 = pak_rd32(s_sec + 0x1CE + 8);
            if (p2 > 0) return p2;
        }
    }
    return 0;
}

static bool probe_bf64_count_cb(uint16_t slot, const uint8_t *ent, uint32_t dsec,
                                const uint8_t *sec512, void *ctx) {
    (void)slot; (void)dsec; (void)sec512;
    uint16_t *used = (uint16_t *)ctx;
    if (ent[0] == 1) (*used)++;
    return true;
}

const char *fs_get_ext(const char *name) {
    if (!name || !name[0]) return NULL;
    const char *last_dot = NULL;
    for (const char *p = name; *p; p++) {
        if (*p == '.') last_dot = p;
    }
    if (!last_dot || last_dot == name || last_dot[1] == 0) return NULL;
    return last_dot + 1;
}

static bool fs_split_name_ext(const char *full, char out_base[25], char out_ext[9]) {
    if (!full || !full[0]) return false;
    const char *ext = fs_get_ext(full);
    size_t blen = 0, elen = 0;
    if (ext) {
        blen = (size_t)((ext - 1) - full);
        elen = k_strlen(ext);
    } else {
        blen = k_strlen(full);
        elen = 0;
    }
    if (blen == 0 || blen > BFFS_NAME_MAX || elen > BFFS_EXT_MAX) return false;
    for (size_t i = 0; i < blen; i++) out_base[i] = k_toupper(full[i]);
    out_base[blen] = 0;
    for (size_t i = 0; i < elen; i++) out_ext[i] = k_toupper(ext[i]);
    out_ext[elen] = 0;
    return true;
}

static bool is_sys_name_ext(const char *base, const char *ext) {
    return k_strcasecmp(base, BFFS_SYS_BASE) == 0 && k_strcasecmp(ext, BFFS_SYS_EXT) == 0;
}

static void bffs_extract_name_ext(const uint8_t *ent, char out_base[25], char out_ext[9]) {
    char raw_n[25], raw_e[9];
    k_memcpy(raw_n, ent + 0x10, BFFS_NAME_MAX);
    raw_n[BFFS_NAME_MAX] = 0;
    k_memcpy(raw_e, ent + 0x28, BFFS_EXT_MAX);
    raw_e[BFFS_EXT_MAX] = 0;
    for (int i = (int)BFFS_NAME_MAX - 1; i >= 0 && (raw_n[i] == 0 || raw_n[i] == ' '); i--) raw_n[i] = 0;
    for (int i = (int)BFFS_EXT_MAX  - 1; i >= 0 && (raw_e[i] == 0 || raw_e[i] == ' '); i--) raw_e[i] = 0;
    if (raw_e[0] == 0 && fs_get_ext(raw_n) != NULL) {
        if (fs_split_name_ext(raw_n, out_base, out_ext)) return;
    }
    k_memcpy(out_base, raw_n, 25);
    k_memcpy(out_ext, raw_e, 9);
}

static void bffs_store_name_ext(uint8_t *ent, const char *base, const char *ext) {
    k_memset(ent + 0x10, 0, BFFS_NAME_MAX);
    k_memset(ent + 0x28, 0, BFFS_EXT_MAX);
    size_t blen = k_strlen(base);
    if (blen > BFFS_NAME_MAX) blen = BFFS_NAME_MAX;
    k_memcpy(ent + 0x10, base, blen);
    if (ext && ext[0]) {
        size_t elen = k_strlen(ext);
        if (elen > BFFS_EXT_MAX) elen = BFFS_EXT_MAX;
        k_memcpy(ent + 0x28, ext, elen);
    }
}

static bool bffs_scan_counts(const DriveInfo *di, uint16_t *out_files, uint32_t *out_clusters) {
    uint16_t files = 0;
    uint32_t cl_used = 0;
    uint8_t *dbuf = pak_dir_buf();
    uint32_t dsec = 0;
    while (dsec < di->dir_secs) {
        uint32_t rem = di->dir_secs - dsec;
        uint8_t max_b = (di->ata_idx >= MAX_ATA_DRIVES) ? 8 : 32;
        uint8_t cnt = (rem > max_b) ? max_b : (uint8_t)rem;
        if (!fs_blk_read(di->ata_idx, di->dir_lba + dsec, cnt, dbuf)) return false;
        uint32_t ents = (uint32_t)cnt * 8U;
        for (uint32_t i = 0; i < ents; i++) {
            const uint8_t *ent = dbuf + i * BFFS_DIR_ENT_SIZE;
            if (ent[0] == 1) {
                files++;
                cl_used += pak_rd32(ent + 0x0C);
            }
        }
        dsec += cnt;
    }
    if (out_files) *out_files = files;
    if (out_clusters) *out_clusters = cl_used;
    return true;
}

bool fs_probe_drive(uint8_t dev_id, DriveInfo *out) {
    k_memset(out, 0, sizeof(*out));
    if (dev_id >= MAX_ALL_DRIVES) return false;
    out->ata_idx   = dev_id;
    out->letter    = fs_dev_id_to_letter(dev_id);
    out->is_floppy = (dev_id >= MAX_ATA_DRIVES);

    uint32_t secs = 0;
    if (!blk_identify(dev_id, &secs)) return false;
    out->present       = true;
    out->total_sectors = secs;

    bool is_exec = false, is_app = false;
    uint32_t base = find_volume_base_lba(dev_id, &is_exec, &is_app, out->app_title);
    if (base == 0xFFFFFFFFU) return true;
    out->base_lba    = base;
    out->is_bf64exec = is_exec;
    out->is_bf64app  = is_app;
    if (is_exec || is_app) return true;

    if (!fs_blk_read(dev_id, base, 1, s_sec)) return true;

    if (is_bffs_superblock(s_sec)) {
        out->formatted      = true;
        out->fs_type        = FS_BFFS;
        out->unified_sys    = (s_sec[7] & BFFS_FLAG_UNIFIED) != 0;
        out->fat_lba        = pak_rd32(s_sec + 0x14);
        out->fat_secs       = pak_rd32(s_sec + 0x18);
        out->dir_lba        = pak_rd32(s_sec + 0x1C);
        out->dir_secs       = pak_rd32(s_sec + 0x20);
        out->data_lba       = pak_rd32(s_sec + 0x24);
        out->total_clusters = pak_rd32(s_sec + 0x28);
        out->max_slots      = pak_rd16(s_sec + 0x2C);
        (void)bffs_scan_counts(out, &out->used_slots, &out->used_clusters);
        return true;
    }

    if (is_bf64_superblock(s_sec)) {
        out->formatted = true;
        out->fs_type   = FS_BF64FS;
        out->data_lba  = pak_rd32(s_sec + 12);
        out->max_slots = pak_rd16(s_sec + 16);
        uint16_t used = 0;
        (void)pak_dir_scan(dev_id, base, out->max_slots, false, probe_bf64_count_cb, &used);
        out->used_slots = used;
        return true;
    }

    return true;
}

void fs_load_os_cfg(void) {
    g_vm_opt_mode    = 0;
    g_shell_mode     = 0;
    g_bfc_cache_mode = 0;
    uint32_t secs = 0;
    if (!ata_identify(0, &secs)) return;
    uint32_t base = find_volume_base_lba(0, NULL, NULL, NULL);
    if (base == 0xFFFFFFFFU) return;
    if (!ata_read_sectors(0, base, 1, s_sec)) return;
    if (!is_bffs_superblock(s_sec) && !is_bf64_superblock(s_sec)) return;
    if (s_sec[5] == 1) g_vm_opt_mode = 1;
    if (s_sec[6] == 1) g_shell_mode  = 1;
    if (is_bffs_superblock(s_sec)) {
        if (s_sec[0x48] == 1)      g_bfc_cache_mode = 0;
        else if (s_sec[0x48] == 2) g_bfc_cache_mode = 1;
        else                       g_bfc_cache_mode = g_vm_opt_mode;
    } else {
        g_bfc_cache_mode = g_vm_opt_mode;
    }
}

void fs_save_os_cfg(void) {
    uint32_t secs = 0;
    if (!ata_identify(0, &secs)) return;
    uint32_t base = find_volume_base_lba(0, NULL, NULL, NULL);
    if (base == 0xFFFFFFFFU) return;
    if (!ata_read_sectors(0, base, 1, s_sec)) return;
    if (!is_bffs_superblock(s_sec)) return; /* Legacy BF64FS is read-only */
    s_sec[5]    = g_vm_opt_mode;
    s_sec[6]    = g_shell_mode;
    s_sec[0x48] = g_bfc_cache_mode ? 2 : 1;
    if (ata_write_sectors(0, base, 1, s_sec)) ata_flush(0);
}

/* --- Low-Level Zero/Verify & Geometry Calculators --- */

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

void bffs_calc_geom(uint32_t vol_secs, uint32_t *out_clusters, uint32_t *out_fat_secs, uint32_t *out_dir_secs) {
    uint32_t dsecs = (vol_secs <= 4096U) ? 8U :
                     (vol_secs <= 65536U) ? 32U :
                     (vol_secs <= 262144U) ? 64U : 128U;
    if (vol_secs <= 1U + dsecs + BFFS_CLUSTER_SECS + 1U) {
        *out_clusters = 0; *out_fat_secs = 0; *out_dir_secs = 0;
        return;
    }
    uint32_t avail = vol_secs - 1U - dsecs;
    uint32_t c = avail / BFFS_CLUSTER_SECS;
    while (c > 0) {
        uint32_t fsecs = (c + 1U + 127U) >> 7;
        if (fsecs + c * BFFS_CLUSTER_SECS <= avail) {
            *out_clusters = c;
            *out_fat_secs = fsecs;
            *out_dir_secs = dsecs;
            return;
        }
        c--;
    }
    *out_clusters = 0; *out_fat_secs = 0; *out_dir_secs = 0;
}

/* --- BFFS Core File Operations (4 KB Linked-List Clusters, 24-char Names) --- */

static bool bffs_free_chain(const DriveInfo *di, uint32_t head) {
    uint32_t cur = head;
    uint32_t guard = 0;
    while (cur >= 1U && cur <= di->total_clusters && guard < di->total_clusters) {
        uint32_t nxt = 0;
        if (!bffs_fat_get(di->ata_idx, di->fat_lba, cur, &nxt)) return false;
        if (!bffs_fat_set(di->ata_idx, di->fat_lba, cur, BFFS_CLUST_FREE)) return false;
        if (nxt == BFFS_CLUST_EOF || nxt == BFFS_CLUST_FREE) break;
        cur = nxt;
        guard++;
    }
    return true;
}

static uint32_t bffs_count_free_clusters(const DriveInfo *di) {
    uint32_t free_cnt = 0;
    for (uint32_t c = 1; c <= di->total_clusters; c++) {
        uint32_t v = 0;
        if (!bffs_fat_get(di->ata_idx, di->fat_lba, c, &v)) return 0;
        if (v == BFFS_CLUST_FREE) free_cnt++;
    }
    return free_cnt;
}

static uint32_t bffs_alloc_cluster(const DriveInfo *di, uint32_t start_hint) {
    if (start_hint < 1U || start_hint > di->total_clusters) start_hint = 1U;
    for (uint32_t pass = 0; pass < 2; pass++) {
        uint32_t lo = (pass == 0) ? start_hint : 1U;
        uint32_t hi = (pass == 0) ? di->total_clusters : (start_hint - 1U);
        for (uint32_t c = lo; c <= hi; c++) {
            uint32_t v = 0;
            if (!bffs_fat_get(di->ata_idx, di->fat_lba, c, &v)) return 0;
            if (v == BFFS_CLUST_FREE) {
                if (!bffs_fat_set(di->ata_idx, di->fat_lba, c, BFFS_CLUST_EOF)) return 0;
                return c;
            }
        }
    }
    return 0;
}

/* Find a file in BFFS directory by (base, ext). Returns entry index (0..max_files-1) or -1 if not found. */
static int bffs_find_entry(const DriveInfo *di, const char *base, const char *ext, bool wildcard,
                           int *out_first_free, uint8_t out_ent64[BFFS_DIR_ENT_SIZE]) {
    if (out_first_free) *out_first_free = -1;
    uint8_t *dbuf = pak_dir_buf();
    uint32_t dsec = 0;
    int idx = 0;
    const char *want_ext = ext ? ext : "";
    while (dsec < di->dir_secs) {
        uint32_t rem = di->dir_secs - dsec;
        uint8_t max_b = (di->ata_idx >= MAX_ATA_DRIVES) ? 8 : 32;
        uint8_t cnt = (rem > max_b) ? max_b : (uint8_t)rem;
        if (!fs_blk_read(di->ata_idx, di->dir_lba + dsec, cnt, dbuf)) return -2;
        uint32_t ents = (uint32_t)cnt * 8U;
        for (uint32_t i = 0; i < ents; i++, idx++) {
            const uint8_t *ent = dbuf + i * BFFS_DIR_ENT_SIZE;
            if (ent[0] == 1) {
                char nm[25], ex[9];
                bffs_extract_name_ext(ent, nm, ex);
                if ((wildcard && !(ent[1] & BFFS_ATTR_SYS)) ||
                    (!wildcard && k_strcasecmp(nm, base) == 0 && k_strcasecmp(ex, want_ext) == 0)) {
                    if (out_ent64) k_memcpy(out_ent64, ent, BFFS_DIR_ENT_SIZE);
                    return idx;
                }
            } else if (out_first_free && *out_first_free < 0) {
                *out_first_free = idx;
            }
        }
        dsec += cnt;
    }
    return -1;
}

static bool bffs_write_dir_entry(const DriveInfo *di, int ent_idx, const uint8_t ent64[BFFS_DIR_ENT_SIZE]) {
    uint32_t sec_lba = di->dir_lba + (uint32_t)(ent_idx >> 3);
    if (!fs_blk_read(di->ata_idx, sec_lba, 1, s_sec)) return false;
    k_memcpy(s_sec + ((ent_idx & 7) * BFFS_DIR_ENT_SIZE), ent64, BFFS_DIR_ENT_SIZE);
    return blk_write(di->ata_idx, sec_lba, 1, s_sec);
}

static bool bffs_write_file(const DriveInfo *di, const char *base, const char *ext,
                            const uint8_t *data, uint32_t size_bytes) {
    bffs_fat_invalidate();
    int free_idx = -1;
    uint8_t old_ent[BFFS_DIR_ENT_SIZE];
    int found = bffs_find_entry(di, base, ext, false, &free_idx, old_ent);
    if (found == -2) return false;

    int target = (found >= 0) ? found : free_idx;
    if (target < 0) return false;

    uint32_t need = (size_bytes == 0) ? 1U : ((size_bytes + BFFS_CLUSTER_BYTES - 1U) >> 12);
    uint32_t old_clusters = (found >= 0) ? pak_rd32(old_ent + 0x0C) : 0U;
    uint32_t avail = bffs_count_free_clusters(di) + old_clusters;
    if (need > avail) return false;

    if (found >= 0) {
        if (!bffs_free_chain(di, pak_rd32(old_ent + 0x04))) return false;
    }

    uint32_t head = 0, prev = 0, hint = 1;
    for (uint32_t i = 0; i < need; i++) {
        uint32_t cl = bffs_alloc_cluster(di, hint);
        if (cl == 0) {
            if (head) bffs_free_chain(di, head);
            bffs_fat_flush();
            return false;
        }
        if (head == 0) head = cl;
        else if (!bffs_fat_set(di->ata_idx, di->fat_lba, prev, cl)) return false;
        prev = cl;
        hint = cl + 1U;

        uint32_t off = i * BFFS_CLUSTER_BYTES;
        uint32_t chunk = (off < size_bytes) ? (size_bytes - off) : 0U;
        if (chunk > BFFS_CLUSTER_BYTES) chunk = BFFS_CLUSTER_BYTES;
        k_memset(s_slot_buf, 0, BFFS_CLUSTER_BYTES);
        if (chunk > 0) k_memcpy(s_slot_buf, data + off, chunk);
        uint32_t cl_lba = di->data_lba + (cl - 1U) * BFFS_CLUSTER_SECS;
        if (!blk_write(di->ata_idx, cl_lba, BFFS_CLUSTER_SECS, s_slot_buf)) return false;
    }
    if (!bffs_fat_flush()) return false;

    uint8_t ent[BFFS_DIR_ENT_SIZE];
    k_memset(ent, 0, sizeof(ent));
    ent[0] = 1;
    ent[1] = BFFS_ATTR_BF;
    pak_wr32(ent + 0x04, head);
    pak_wr32(ent + 0x08, size_bytes);
    pak_wr32(ent + 0x0C, need);
    bffs_store_name_ext(ent, base, ext);
    if (!bffs_write_dir_entry(di, target, ent)) return false;
    blk_flush(di->ata_idx);
    return true;
}

/* Write protected OS image BF64.SYS ([512B stage2] + [65024B kernel] = 16 clusters) into BFFS */
static bool bffs_write_sys_file(const DriveInfo *di, const uint8_t *stage2_512, const uint8_t *kernel_buf,
                                void (*progress_cb)(uint32_t cur, uint32_t tot)) {
    bffs_fat_invalidate();
    int free_idx = -1;
    uint8_t old_ent[BFFS_DIR_ENT_SIZE];
    int found = bffs_find_entry(di, BFFS_SYS_BASE, BFFS_SYS_EXT, false, &free_idx, old_ent);
    if (found == -2) return false;
    int target = (found >= 0) ? found : free_idx;
    if (target < 0) return false;

    uint32_t need = BFFS_SYS_BYTES >> 12; /* 16 clusters */
    uint32_t old_clusters = (found >= 0) ? pak_rd32(old_ent + 0x0C) : 0U;
    if (need > bffs_count_free_clusters(di) + old_clusters) return false;
    if (found >= 0 && !bffs_free_chain(di, pak_rd32(old_ent + 0x04))) return false;

    uint32_t head = 0, prev = 0, hint = 1;
    if (progress_cb) progress_cb(0, need);
    for (uint32_t i = 0; i < need; i++) {
        uint32_t cl = bffs_alloc_cluster(di, hint);
        if (cl == 0) {
            if (head) bffs_free_chain(di, head);
            bffs_fat_flush();
            return false;
        }
        if (head == 0) head = cl;
        else if (!bffs_fat_set(di->ata_idx, di->fat_lba, prev, cl)) return false;
        prev = cl;
        hint = cl + 1U;

        if (i == 0) {
            k_memcpy(s_slot_buf, stage2_512, 512);
            k_memcpy(s_slot_buf + 512, kernel_buf, BFFS_CLUSTER_BYTES - 512U);
        } else {
            k_memcpy(s_slot_buf, kernel_buf + (i * BFFS_CLUSTER_BYTES - 512U), BFFS_CLUSTER_BYTES);
        }
        uint32_t cl_lba = di->data_lba + (cl - 1U) * BFFS_CLUSTER_SECS;
        if (!blk_write(di->ata_idx, cl_lba, BFFS_CLUSTER_SECS, s_slot_buf)) return false;
        if (progress_cb) progress_cb(i + 1U, need);
    }
    if (!bffs_fat_flush()) return false;

    uint8_t ent[BFFS_DIR_ENT_SIZE];
    k_memset(ent, 0, sizeof(ent));
    ent[0] = 1;
    ent[1] = BFFS_ATTR_SYS;
    pak_wr32(ent + 0x04, head);
    pak_wr32(ent + 0x08, BFFS_SYS_BYTES);
    pak_wr32(ent + 0x0C, need);
    bffs_store_name_ext(ent, BFFS_SYS_BASE, BFFS_SYS_EXT);
    if (!bffs_write_dir_entry(di, target, ent)) return false;

    /* Record sys_first_cluster in BFFS Superblock so mbr.S boots BF64.SYS via FAT */
    if (!fs_blk_read(di->ata_idx, di->base_lba, 1, s_sec)) return false;
    s_sec[7] |= BFFS_FLAG_UNIFIED;
    pak_wr32(s_sec + 0x0C, head);
    pak_wr32(s_sec + 0x10, P1_SECTORS);
    if (!blk_write(di->ata_idx, di->base_lba, 1, s_sec)) return false;
    blk_flush(di->ata_idx);
    return true;
}

static bool bffs_read_file(const DriveInfo *di, const uint8_t ent[BFFS_DIR_ENT_SIZE],
                           uint8_t *dst, uint32_t max_bytes) {
    bffs_fat_invalidate();
    uint32_t cur = pak_rd32(ent + 0x04);
    uint32_t sz  = pak_rd32(ent + 0x08);
    if (sz > max_bytes) sz = max_bytes;
    uint32_t done = 0;
    uint32_t guard = 0;
    while (done < sz && cur >= 1U && cur <= di->total_clusters && guard < di->total_clusters) {
        uint32_t cl_lba = di->data_lba + (cur - 1U) * BFFS_CLUSTER_SECS;
        if (!fs_blk_read(di->ata_idx, cl_lba, BFFS_CLUSTER_SECS, s_slot_buf)) return false;
        uint32_t take = sz - done;
        if (take > BFFS_CLUSTER_BYTES) take = BFFS_CLUSTER_BYTES;
        k_memcpy(dst + done, s_slot_buf, take);
        done += take;
        uint32_t nxt = 0;
        if (!bffs_fat_get(di->ata_idx, di->fat_lba, cur, &nxt)) return false;
        if (nxt == BFFS_CLUST_EOF || nxt == BFFS_CLUST_FREE) break;
        cur = nxt;
        guard++;
    }
    return true;
}

bool fs_bfc_load(const DriveInfo *di, const char *bfc_base, BfcHeader *out_hdr,
                 void *ir_buf, uint32_t max_ir_bytes) {
    if (!di || di->fs_type != FS_BFFS || !bfc_base || !bfc_base[0] || !out_hdr || !ir_buf) return false;
    uint8_t ent[BFFS_DIR_ENT_SIZE];
    int idx = bffs_find_entry(di, bfc_base, "BFC", false, NULL, ent);
    if (idx < 0 || (ent[1] & BFFS_ATTR_SYS)) return false;

    uint32_t total_sz = pak_rd32(ent + 0x08);
    uint32_t hdr_sz = (uint32_t)sizeof(BfcHeader);
    if (total_sz <= hdr_sz || total_sz - hdr_sz > max_ir_bytes) return false;

    bffs_fat_invalidate();
    uint32_t cur = pak_rd32(ent + 0x04);
    uint32_t done = 0, guard = 0;
    uint8_t *hdr_p = (uint8_t *)out_hdr;
    uint8_t *ir_p  = (uint8_t *)ir_buf;

    while (done < total_sz && cur >= 1U && cur <= di->total_clusters && guard < di->total_clusters) {
        uint32_t cl_lba = di->data_lba + (cur - 1U) * BFFS_CLUSTER_SECS;
        if (!fs_blk_read(di->ata_idx, cl_lba, BFFS_CLUSTER_SECS, s_slot_buf)) return false;
        uint32_t take = total_sz - done;
        if (take > BFFS_CLUSTER_BYTES) take = BFFS_CLUSTER_BYTES;
        uint32_t pos = 0;
        if (done < hdr_sz) {
            uint32_t hrem = hdr_sz - done;
            uint32_t hcp  = (take < hrem) ? take : hrem;
            k_memcpy(hdr_p + done, s_slot_buf, hcp);
            pos  += hcp;
            done += hcp;
        }
        if (pos < take) {
            uint32_t bcp = take - pos;
            k_memcpy(ir_p + (done - hdr_sz), s_slot_buf + pos, bcp);
            done += bcp;
        }
        uint32_t nxt = 0;
        if (!bffs_fat_get(di->ata_idx, di->fat_lba, cur, &nxt)) return false;
        if (nxt == BFFS_CLUST_EOF || nxt == BFFS_CLUST_FREE) break;
        cur = nxt;
        guard++;
    }
    return (done == total_sz);
}

bool fs_bfc_save(const DriveInfo *di, const char *bfc_base, const BfcHeader *hdr,
                 const void *ir_buf, uint32_t ir_bytes) {
    if (!di || di->fs_type != FS_BFFS || !bfc_base || !bfc_base[0] || !hdr || !ir_buf || ir_bytes == 0) return false;

    bffs_fat_invalidate();
    int free_idx = -1;
    uint8_t old_ent[BFFS_DIR_ENT_SIZE];
    int found = bffs_find_entry(di, bfc_base, "BFC", false, &free_idx, old_ent);
    if (found == -2) return false;
    if (found >= 0 && (old_ent[1] & BFFS_ATTR_SYS)) return false;

    int target = (found >= 0) ? found : free_idx;
    if (target < 0) return false;

    uint32_t hdr_sz = (uint32_t)sizeof(BfcHeader);
    uint32_t total_sz = hdr_sz + ir_bytes;
    uint32_t need = (total_sz + BFFS_CLUSTER_BYTES - 1U) >> 12;
    uint32_t old_head = (found >= 0) ? pak_rd32(old_ent + 0x04) : 0U;
    uint32_t old_cnt  = (found >= 0) ? pak_rd32(old_ent + 0x0C) : 0U;
    if (bffs_count_free_clusters(di) + old_cnt < need) return false;

    if (old_head >= 1U) {
        if (!bffs_free_chain(di, old_head)) return false;
    }

    uint32_t head = 0, prev = 0;
    uint32_t written = 0;
    const uint8_t *hdr_p = (const uint8_t *)hdr;
    const uint8_t *ir_p  = (const uint8_t *)ir_buf;

    for (uint32_t i = 0; i < need; i++) {
        uint32_t cl = bffs_alloc_cluster(di, (prev ? prev + 1U : 1U));
        if (cl == 0) {
            if (head) (void)bffs_free_chain(di, head);
            (void)bffs_fat_flush();
            return false;
        }
        if (head == 0) head = cl;
        if (prev != 0 && !bffs_fat_set(di->ata_idx, di->fat_lba, prev, cl)) return false;
        prev = cl;

        k_memset(s_slot_buf, 0, BFFS_CLUSTER_BYTES);
        uint32_t chunk = total_sz - written;
        if (chunk > BFFS_CLUSTER_BYTES) chunk = BFFS_CLUSTER_BYTES;
        uint32_t pos = 0;
        if (written < hdr_sz) {
            uint32_t hrem = hdr_sz - written;
            uint32_t hcp  = (chunk < hrem) ? chunk : hrem;
            k_memcpy(s_slot_buf, hdr_p + written, hcp);
            pos     += hcp;
            written += hcp;
        }
        if (pos < chunk) {
            uint32_t bcp = chunk - pos;
            k_memcpy(s_slot_buf + pos, ir_p + (written - hdr_sz), bcp);
            written += bcp;
        }
        uint32_t cl_lba = di->data_lba + (cl - 1U) * BFFS_CLUSTER_SECS;
        if (!blk_write(di->ata_idx, cl_lba, BFFS_CLUSTER_SECS, s_slot_buf)) return false;
    }
    if (!bffs_fat_flush()) return false;

    uint8_t ent[BFFS_DIR_ENT_SIZE];
    k_memset(ent, 0, sizeof(ent));
    ent[0] = 1;
    ent[1] = BFFS_ATTR_BF; /* USER ownership */
    pak_wr32(ent + 0x04, head);
    pak_wr32(ent + 0x08, total_sz);
    pak_wr32(ent + 0x0C, need);
    bffs_store_name_ext(ent, bfc_base, "BFC");
    if (!bffs_write_dir_entry(di, target, ent)) return false;
    blk_flush(di->ata_idx);
    return true;
}

/* --- BFFS Format & Defragmenter --- */

static bool bffs_format_internal(uint8_t dev_id, uint32_t sb_lba, uint32_t total_secs,
                                 bool full_mode, bool unified_sys,
                                 uint8_t vm_cfg, uint8_t shell_cfg,
                                 uint16_t *files_out,
                                 void (*phase_cb)(const char *msg),
                                 void (*progress_cb)(uint32_t cur, uint32_t tot)) {
    bffs_fat_invalidate();
    if (total_secs > MAX_TARGET_SECTORS) total_secs = MAX_TARGET_SECTORS;
    if (total_secs <= sb_lba + 20U) return false;
    uint32_t vol_secs = total_secs - sb_lba;
    uint32_t total_clusters = 0, fat_secs = 0, dir_secs = 0;
    bffs_calc_geom(vol_secs, &total_clusters, &fat_secs, &dir_secs);
    if (total_clusters == 0) return false;

    uint32_t meta_secs = 1U + fat_secs + dir_secs;
    uint32_t wipe_cnt = full_mode ? vol_secs : meta_secs;
    if (phase_cb) phase_cb(full_mode ? "Erasing all sectors (Full Format)..."
                                     : "Initializing BFFS metadata (Quick Format)...");
    if (!zero_and_verify_range(dev_id, sb_lba, wipe_cnt, progress_cb, false)) return false;

    if (phase_cb) phase_cb(full_mode ? "Verifying disk surface..."
                                     : "Verifying BFFS metadata...");
    if (!zero_and_verify_range(dev_id, sb_lba, wipe_cnt, progress_cb, true)) return false;

    k_memset(s_sec, 0, 512);
    s_sec[0] = 'B'; s_sec[1] = 'F'; s_sec[2] = 'F'; s_sec[3] = 'S';
    s_sec[4] = 1;
    s_sec[5] = vm_cfg;
    s_sec[6] = shell_cfg;
    s_sec[7] = unified_sys ? BFFS_FLAG_UNIFIED : 0;
    pak_wr32(s_sec + 0x08, sb_lba);
    pak_wr32(s_sec + 0x0C, 0U); /* sys_first_cluster (set by bffs_write_sys_file) */
    pak_wr32(s_sec + 0x10, 0U);
    pak_wr32(s_sec + 0x14, sb_lba + 1U);
    pak_wr32(s_sec + 0x18, fat_secs);
    pak_wr32(s_sec + 0x1C, sb_lba + 1U + fat_secs);
    pak_wr32(s_sec + 0x20, dir_secs);
    pak_wr32(s_sec + 0x24, sb_lba + 1U + fat_secs + dir_secs);
    pak_wr32(s_sec + 0x28, total_clusters);
    pak_wr16(s_sec + 0x2C, (uint16_t)(dir_secs * 8U));
    pak_wr16(s_sec + 0x2E, BFFS_CLUSTER_SECS);
    {
        const char *lbl = "BF64 " BF64_VERSION " BFFS VOLUME";
        size_t llen = k_strlen(lbl);
        if (llen > 24U) llen = 24U;
        k_memcpy(s_sec + 0x30, lbl, llen);
    }
    s_sec[0x48] = g_bfc_cache_mode ? 2 : 1;

    if (!blk_write(dev_id, sb_lba, 1, s_sec)) return false;
    blk_flush(dev_id);

    if (files_out) *files_out = (uint16_t)(dir_secs * 8U);
    return true;
}

bool fs_format_drive(uint8_t dev_id, uint32_t base_lba, uint32_t total_secs, bool full_mode,
                     uint16_t *slots_out, void (*phase_cb)(const char *msg),
                     void (*progress_cb)(uint32_t cur, uint32_t tot)) {
    return bffs_format_internal(dev_id, base_lba, total_secs, full_mode, false,
                                0, 0, slots_out, phase_cb, progress_cb);
}

/* Permutation swap (a <-> b) of two 4 KB clusters in BFFS (handles 100% full disks cleanly) */
static bool bffs_swap_clusters(const DriveInfo *di, uint32_t a, uint32_t b) {
    uint32_t val_a = 0, val_b = 0;
    if (!bffs_fat_get(di->ata_idx, di->fat_lba, a, &val_a)) return false;
    if (!bffs_fat_get(di->ata_idx, di->fat_lba, b, &val_b)) return false;

    uint32_t lba_a = di->data_lba + (a - 1U) * BFFS_CLUSTER_SECS;
    uint32_t lba_b = di->data_lba + (b - 1U) * BFFS_CLUSTER_SECS;
    if (val_a != BFFS_CLUST_FREE) {
        if (!fs_blk_read(di->ata_idx, lba_a, BFFS_CLUSTER_SECS, s_slot_buf)) return false;
    }
    if (!fs_blk_read(di->ata_idx, lba_b, BFFS_CLUSTER_SECS, s_slot_buf + BFFS_CLUSTER_BYTES)) return false;
    if (!blk_write(di->ata_idx, lba_a, BFFS_CLUSTER_SECS, s_slot_buf + BFFS_CLUSTER_BYTES)) return false;
    if (val_a != BFFS_CLUST_FREE) {
        if (!blk_write(di->ata_idx, lba_b, BFFS_CLUSTER_SECS, s_slot_buf)) return false;
    }

    /* Relabel all directory heads pointing to a or b */
    for (uint32_t ds = 0; ds < di->dir_secs; ds++) {
        if (!fs_blk_read(di->ata_idx, di->dir_lba + ds, 1, s_sec)) return false;
        bool dirty = false;
        for (int i = 0; i < 8; i++) {
            uint8_t *ent = s_sec + i * BFFS_DIR_ENT_SIZE;
            if (ent[0] == 1) {
                uint32_t fc = pak_rd32(ent + 0x04);
                if (fc == a)      { pak_wr32(ent + 0x04, b); dirty = true; }
                else if (fc == b) { pak_wr32(ent + 0x04, a); dirty = true; }
            }
        }
        if (dirty && !blk_write(di->ata_idx, di->dir_lba + ds, 1, s_sec)) return false;
    }

    /* Keep Superblock sys_first_cluster in sync if BF64.SYS head moved */
    if (di->unified_sys) {
        if (!fs_blk_read(di->ata_idx, di->base_lba, 1, s_sec)) return false;
        uint32_t sc = pak_rd32(s_sec + 0x0C);
        if (sc == a || sc == b) {
            pak_wr32(s_sec + 0x0C, (sc == a) ? b : a);
            if (!blk_write(di->ata_idx, di->base_lba, 1, s_sec)) return false;
        }
    }

    /* Relabel all FAT next-pointers pointing to a or b */
    for (uint32_t c = 1; c <= di->total_clusters; c++) {
        uint32_t v = 0;
        if (!bffs_fat_get(di->ata_idx, di->fat_lba, c, &v)) return false;
        if (v == a)      { if (!bffs_fat_set(di->ata_idx, di->fat_lba, c, b)) return false; }
        else if (v == b) { if (!bffs_fat_set(di->ata_idx, di->fat_lba, c, a)) return false; }
    }

    /* Swap FAT[a] and FAT[b] */
    uint32_t new_a = 0, new_b = 0;
    if (!bffs_fat_get(di->ata_idx, di->fat_lba, a, &new_a)) return false;
    if (!bffs_fat_get(di->ata_idx, di->fat_lba, b, &new_b)) return false;
    if (!bffs_fat_set(di->ata_idx, di->fat_lba, a, new_b)) return false;
    if (!bffs_fat_set(di->ata_idx, di->fat_lba, b, new_a)) return false;
    return bffs_fat_flush();
}

bool fs_defrag_drive(uint8_t dev_id, uint32_t base_lba, uint16_t *moved_out, uint16_t *cleaned_out,
                     void (*progress_cb)(uint32_t cur, uint32_t tot)) {
    (void)base_lba;
    DriveInfo di;
    if (!fs_probe_drive(dev_id, &di) || !di.formatted || di.fs_type != FS_BFFS) return false;

    bffs_fat_invalidate();
    uint32_t next_target = 1;
    uint16_t moved = 0;
    uint32_t tot = di.used_clusters ? di.used_clusters : 1U;
    uint32_t done = 0;
    if (progress_cb) progress_cb(0, tot);

    for (uint32_t idx = 0; idx < di.max_slots; idx++) {
        uint32_t sec_lba = di.dir_lba + (idx >> 3);
        if (!fs_blk_read(dev_id, sec_lba, 1, s_sec)) return false;
        uint8_t ent[BFFS_DIR_ENT_SIZE];
        k_memcpy(ent, s_sec + ((idx & 7U) * BFFS_DIR_ENT_SIZE), BFFS_DIR_ENT_SIZE);
        if (ent[0] != 1) continue;

        uint32_t cur = pak_rd32(ent + 0x04);
        uint32_t guard = 0;
        while (cur >= 1U && cur <= di.total_clusters && guard < di.total_clusters) {
            if (cur != next_target) {
                if (!bffs_swap_clusters(&di, next_target, cur)) return false;
                cur = next_target;
                moved++;
            }
            uint32_t nxt = 0;
            if (!bffs_fat_get(dev_id, di.fat_lba, cur, &nxt)) return false;
            next_target++;
            done++;
            if (progress_cb) progress_cb(done, tot);
            if (nxt == BFFS_CLUST_EOF || nxt == BFFS_CLUST_FREE) break;
            cur = nxt;
            guard++;
        }
    }
    bffs_fat_flush();
    if (moved > 0) blk_flush(dev_id);
    if (moved_out) *moved_out = moved;
    if (cleaned_out) *cleaned_out = 0;
    return true;
}

/* --- BF64FS -> BFFS In-Place Migration (RAM-Staged, Zero Data Loss) --- */

typedef struct {
    char     name[13];
    uint16_t bytes;
    uint8_t  pad;
} MigRec;

typedef struct {
    uint8_t  dev_id;
    uint32_t data_lba;
    uint8_t *buf;
    uint32_t cap;
    uint32_t used;
    uint16_t count;
    bool     err;
    void (*progress_cb)(uint32_t cur, uint32_t tot);
    uint16_t total_files;
} MigStageCtx;

static bool mig_stage_cb(uint16_t slot, const uint8_t *ent, uint32_t dsec,
                         const uint8_t *sec512, void *ctx) {
    (void)dsec; (void)sec512;
    MigStageCtx *m = (MigStageCtx *)ctx;
    if (ent[0] != 1) return true;

    uint16_t bytes = pak_rd16(ent + 14);
    if (bytes > PROG_RAM_SIZE) bytes = PROG_RAM_SIZE;
    uint32_t need = (uint32_t)sizeof(MigRec) + bytes;
    if (m->used + need > m->cap) { m->err = true; return false; }

    MigRec rec;
    k_memset(&rec, 0, sizeof(rec));
    pak_extract_entry_name(ent, rec.name);
    rec.bytes = bytes;
    k_memcpy(m->buf + m->used, &rec, sizeof(rec));
    m->used += (uint32_t)sizeof(rec);

    if (bytes > 0) {
        uint8_t secs = (uint8_t)((bytes + 511U) >> 9);
        uint32_t slot_lba = m->data_lba + (uint32_t)(slot - 1U) * 32U;
        if (!fs_blk_read(m->dev_id, slot_lba, secs, s_slot_buf)) { m->err = true; return false; }
        k_memcpy(m->buf + m->used, s_slot_buf, bytes);
        m->used += bytes;
    }
    m->count++;
    if (m->progress_cb && m->total_files > 0) m->progress_cb(m->count, m->total_files);
    return true;
}

static void build_unified_bffs_ptbl(uint8_t ptbl[64], uint32_t total_secs) {
    k_memset(ptbl, 0, 64);
    ptbl[0] = 0x80; ptbl[2] = 0x02; ptbl[4] = 0xBF;
    ptbl[5] = 0xFE; ptbl[6] = 0xFF; ptbl[7] = 0xFF;
    pak_wr32(ptbl + 8,  1U);
    pak_wr32(ptbl + 12, total_secs - 1U);
}

bool fs_migrate_bf64fs_to_bffs(uint8_t dev_id, bool unify_sys_hdd, uint16_t *migrated_out,
                               void (*phase_cb)(const char *msg),
                               void (*progress_cb)(uint32_t cur, uint32_t tot)) {
    DriveInfo di;
    if (!fs_probe_drive(dev_id, &di) || !di.formatted || di.fs_type != FS_BF64FS) return false;

    /* Preserve OS settings from legacy BF64FS superblock */
    uint8_t vm_cfg = 0, shell_cfg = 0;
    if (!fs_blk_read(dev_id, di.base_lba, 1, s_sec)) return false;
    vm_cfg    = (s_sec[5] == 1) ? 1 : 0;
    shell_cfg = (s_sec[6] == 1) ? 1 : 0;

    /* Select RAM staging buffer: extended RAM @ 2MB if available, else low 176KB pool */
    uint8_t *stage_buf = NULL;
    uint32_t stage_cap = 0;
#ifdef BF64_HOST_TEST
    extern uint8_t *host_mig_stage_buf(uint32_t *out_cap);
    stage_buf = host_mig_stage_buf(&stage_cap);
#else
    if (g_boot_info.ext_ram_kb > 1024U) {
        volatile uintptr_t ext_addr = 0x00200000U;
        stage_buf = (uint8_t *)ext_addr;
        uint32_t avail_kb = g_boot_info.ext_ram_kb - 1024U;
        if (avail_kb > 8192U) avail_kb = 8192U;
        stage_cap = avail_kb * 1024U;
    } else {
        volatile uintptr_t low_addr = PAK_DYN_BASE;
        stage_buf = (uint8_t *)low_addr;
        stage_cap = PAK_DYN_MAX + APP_MAX_BYTES;
    }
#endif

    bool do_unify = (unify_sys_hdd && dev_id == 0 && di.base_lba == P2_DEFAULT_LBA);
    uint8_t *sys_img = NULL;
    uint8_t *file_buf = stage_buf;
    uint32_t file_cap = stage_cap;

    if (do_unify) {
        if (stage_cap < BFFS_SYS_BYTES + 16384U) return false;
        sys_img  = stage_buf;
        file_buf = stage_buf + BFFS_SYS_BYTES;
        file_cap = stage_cap - BFFS_SYS_BYTES;

        /* Capture clean 64 KB OS image (stage2 + kernel) for BF64.SYS */
#ifndef BF64_HOST_TEST
        if (g_boot_info.boot_drive < 0x80) {
            /* Booted from Setup floppy: stage2 @ 0x7E00 & kernel @ 0x10000 are clean */
            k_memcpy(sys_img, (const void *)STAGE2_PHYS_ADDR, 512);
            k_memcpy(sys_img + 512, (const void *)KERNEL_PHYS_ADDR, KERNEL_MAX_SECTORS * 512U);
        } else
#endif
        {
            /* Booted from HDD (CONVERT C:) or host test: back up clean LBA 1..128 from disk */
            for (uint32_t s = 0; s < P1_SECTORS; s += 32U) {
                uint8_t cnt = (P1_SECTORS - s > 32U) ? 32 : (uint8_t)(P1_SECTORS - s);
                if (!ata_read_sectors(0, 1U + s, cnt, sys_img + s * 512U)) return false;
            }
        }
    }

    /* Phase 1: Read & stage all BF64FS files into RAM before touching disk */
    if (phase_cb) phase_cb("Reading existing BF64FS files into memory...");
    MigStageCtx m = { dev_id, di.data_lba, file_buf, file_cap, 0, 0, false, progress_cb, di.used_slots };
    int rc = pak_dir_scan(dev_id, di.base_lba, di.max_slots, false, mig_stage_cb, &m);
    if (rc == PAK_DIR_IOERR || m.err) return false;

    /* Phase 2: Quick-format target volume as pure BFFS v1 (SB @ LBA 1 if unified C:) */
    uint32_t target_sb_lba = do_unify ? 1U : di.base_lba;
    if (!bffs_format_internal(dev_id, target_sb_lba, di.total_sectors, false, do_unify,
                              vm_cfg, shell_cfg, NULL, phase_cb, progress_cb)) {
        return false;
    }

    /* If unifying C:, install BFFS-aware MBR + single active 0xBF partition (LBA 1..End) */
    if (do_unify) {
        uint32_t eff_secs = (di.total_sectors > MAX_TARGET_SECTORS) ? MAX_TARGET_SECTORS : di.total_sectors;
        uint8_t ptbl[64];
        build_unified_bffs_ptbl(ptbl, eff_secs);
        k_memcpy(s_sec, g_mbr_template, 512);
        k_memcpy(s_sec + 0x1BE, ptbl, 64);
        pak_wr16(s_sec + 0x1FE, 0xAA55);
        if (!ata_write_sectors(0, 0, 1, s_sec)) return false;
        ata_flush(0);
    }

    /* Phase 3: Write BF64.SYS (if unified C:) + all staged user files into pure BFFS */
    DriveInfo new_di;
    if (!fs_probe_drive(dev_id, &new_di) || new_di.fs_type != FS_BFFS) return false;

    if (do_unify) {
        if (phase_cb) phase_cb("Writing BF64.SYS into unified BFFS...");
        if (!bffs_write_sys_file(&new_di, sys_img, sys_img + 512, progress_cb)) return false;
    }

    if (phase_cb) phase_cb("Writing migrated files to BFFS (4 KB clusters)...");
    if (progress_cb) progress_cb(0, m.count ? m.count : 1U);
    uint32_t off = 0;
    for (uint16_t i = 0; i < m.count; i++) {
        MigRec rec;
        k_memcpy(&rec, file_buf + off, sizeof(rec));
        off += (uint32_t)sizeof(rec);
        char mbase[25], mext[9];
        if (!fs_split_name_ext(rec.name, mbase, mext)) {
            k_memcpy(mbase, rec.name, 13);
            mext[0] = 0;
        }
        if (!bffs_write_file(&new_di, mbase, mext, file_buf + off, rec.bytes)) return false;
        off += rec.bytes;
        if (progress_cb) progress_cb(i + 1U, m.count);
    }
    blk_flush(dev_id);
    if (migrated_out) *migrated_out = m.count;
    return true;
}

/* --- HDD Detection, Installer (Pure Unified BFFS) & Uninstaller --- */

/* Returns:
 *   0 = none
 *   1 = BF64FS found (P1 < 128 sectors, upgrade unavailable)
 *   2 = Legacy BF64FS found (P1 >= 128 sectors, upgrade + BFFS migration OK)
 *   3 = Pure Unified BFFS found (single P1 0xBF, SB @ LBA 1, upgrade OK)
 */
int fs_detect_existing_c(uint32_t *p1_lba, uint32_t *p1_cnt, uint32_t *p2_lba, uint8_t *out_fs_type) {
    if (out_fs_type) *out_fs_type = FS_NONE;
    uint32_t secs = 0;
    if (!ata_identify(0, &secs)) return 0;
    if (!ata_read_sectors(0, 0, 1, s_sec)) return 0;

    if (is_bf64_superblock(s_sec)) {
        if (p1_lba) *p1_lba = 0;
        if (p1_cnt) *p1_cnt = 0;
        if (p2_lba) *p2_lba = 0;
        if (out_fs_type) *out_fs_type = FS_BF64FS;
        return 1;
    }
    if (pak_rd16(s_sec + 0x1FE) != 0xAA55) return 0;

    /* Check Pure Unified BFFS Disk: single active Partition 1 (type 0xBF, P2 empty, SB @ l1) */
    if (s_sec[0x1BE + 4] == 0xBF && s_sec[0x1CE + 4] == 0) {
        uint32_t l1 = pak_rd32(s_sec + 0x1BE + 8);
        uint32_t c1 = pak_rd32(s_sec + 0x1BE + 12);
        if (l1 >= 1U && c1 > P1_SECTORS + 20U) {
            if (ata_read_sectors(0, l1, 1, s_sec) && is_bffs_superblock(s_sec)) {
                if (p1_lba) *p1_lba = l1;
                if (p1_cnt) *p1_cnt = c1;
                if (p2_lba) *p2_lba = l1;
                if (out_fs_type) *out_fs_type = FS_BFFS;
                return 3;
            }
        }
        return 0;
    }

    /* Check Legacy 2-Partition BF64FS Disk */
    if (s_sec[0x1BE + 4] != 0xDA || s_sec[0x1CE + 4] != 0xBF) return 0;
    uint32_t l1 = pak_rd32(s_sec + 0x1BE + 8);
    uint32_t c1 = pak_rd32(s_sec + 0x1BE + 12);
    uint32_t l2 = pak_rd32(s_sec + 0x1CE + 8);
    if (l2 == 0) return 0;
    if (!ata_read_sectors(0, l2, 1, s_sec)) return 0;
    if (!is_bf64_superblock(s_sec)) return 0;

    if (p1_lba) *p1_lba = l1;
    if (p1_cnt) *p1_cnt = c1;
    if (p2_lba) *p2_lba = l2;
    if (out_fs_type) *out_fs_type = FS_BF64FS;
    if (l1 >= 1U && c1 >= P1_SECTORS && l1 + P1_SECTORS <= l2) return 2;
    return 1;
}

int bf64_ver_cmp(const Bf64VerStamp *a, const Bf64VerStamp *b) {
    if (a->major != b->major) return (a->major < b->major) ? -1 : 1;
    if (a->minor != b->minor) return (a->minor < b->minor) ? -1 : 1;
    if (a->build_year != b->build_year) return (a->build_year < b->build_year) ? -1 : 1;
    if (a->build_seq != b->build_seq) return (a->build_seq < b->build_seq) ? -1 : 1;
    return 0;
}

bool fs_detect_installed_ver(int exist, uint32_t p1_lba, Bf64VerStamp *out_ver) {
    if (!out_ver || exist <= 0) return false;
    uint32_t kernel_lba = 0;

    if (exist == 3) {
        /* Unified BFFS: read superblock -> sys_first_cluster -> sector 1 of BF64.SYS (kernel sector 0) */
        if (!ata_read_sectors(0, p1_lba, 1, s_sec)) return false;
        if (!is_bffs_superblock(s_sec)) return false;
        uint32_t sys_cl   = pak_rd32(s_sec + 0x0C);
        uint32_t data_lba = pak_rd32(s_sec + 0x24);
        uint32_t tot_cl   = pak_rd32(s_sec + 0x28);
        if (sys_cl < 1U || sys_cl > tot_cl) return false;
        kernel_lba = data_lba + (sys_cl - 1U) * BFFS_CLUSTER_SECS + 1U;
    } else {
        /* Legacy 2-Partition HDD: p1_lba + 0 = stage2, p1_lba + 1 = kernel sector 0 */
        if (p1_lba == 0) return false;
        kernel_lba = p1_lba + 1U;
    }

    if (!ata_read_sectors(0, kernel_lba, 1, s_sec)) return false;
    for (uint32_t off = 0; off + (uint32_t)sizeof(Bf64VerStamp) <= 512U; off += 4U) {
        if (pak_rd32(s_sec + off) == BF64_VER_MAGIC) {
            Bf64VerStamp tmp;
            k_memcpy(&tmp, s_sec + off, sizeof(tmp));
            if (tmp.major > 0 && tmp.major < 100 && tmp.build_year >= 2020 && tmp.build_year <= 2100) {
                *out_ver = tmp;
                return true;
            }
        }
    }
    return false;
}

bool fs_install_hdd(bool full_mode, bool upgrade_only, bool migrate_to_bffs,
                    void (*phase_cb)(const char *msg),
                    void (*progress_cb)(uint32_t cur, uint32_t tot)) {
    uint32_t total_secs = 0;
    if (!ata_identify(0, &total_secs)) return false;
    if (total_secs > MAX_TARGET_SECTORS) total_secs = MAX_TARGET_SECTORS;
    if (total_secs < P2_DEFAULT_LBA + 35U) return false;

    uint8_t saved_ptbl[64];
    uint32_t p1_lba = 1;

    if (upgrade_only) {
        uint32_t det_p1 = 0, det_cnt = 0, det_p2 = 0;
        uint8_t fs_t = FS_NONE;
        int exist = fs_detect_existing_c(&det_p1, &det_cnt, &det_p2, &fs_t);
        if (exist < 2) return false;
        p1_lba = det_p1;

        /* Case A: Legacy BF64FS + user opted to migrate -> full unified BFFS migration */
        if (exist == 2 && migrate_to_bffs) {
            return fs_migrate_bf64fs_to_bffs(0, true, NULL, phase_cb, progress_cb);
        }

        /* Case B: Already Pure Unified BFFS -> update MBR + overwrite BF64.SYS in-place */
        if (exist == 3) {
            if (!ata_read_sectors(0, 0, 1, s_sec)) return false;
            k_memcpy(saved_ptbl, s_sec + 0x1BE, 64);
            k_memcpy(s_sec, g_mbr_template, 512);
            k_memcpy(s_sec + 0x1BE, saved_ptbl, 64);
            pak_wr16(s_sec + 0x1FE, 0xAA55);
            if (!ata_write_sectors(0, 0, 1, s_sec)) return false;

            DriveInfo di;
            if (!fs_probe_drive(0, &di) || di.fs_type != FS_BFFS) return false;
            if (phase_cb) phase_cb("Updating BF64.SYS inside BFFS...");
            return bffs_write_sys_file(&di, (const uint8_t *)STAGE2_PHYS_ADDR,
                                       (const uint8_t *)KERNEL_PHYS_ADDR, progress_cb);
        }

        /* Case C: Legacy BF64FS, user declined migration -> update raw P1 (LBA 1..128) only */
        if (!ata_read_sectors(0, 0, 1, s_sec)) return false;
        k_memcpy(saved_ptbl, s_sec + 0x1BE, 64);
        if (phase_cb) phase_cb("Updating legacy Partition 1 (64 KB)...");
        if (!zero_and_verify_range(0, p1_lba, P1_SECTORS, progress_cb, false)) return false;
        if (phase_cb) phase_cb("Verifying legacy Partition 1...");
        if (!zero_and_verify_range(0, p1_lba, P1_SECTORS, progress_cb, true)) return false;

        if (phase_cb) phase_cb("Copying BF64 " BF64_VERSION " operating system files...");
        k_memcpy(s_sec, g_mbr_template, 512);
        k_memcpy(s_sec + 0x1BE, saved_ptbl, 64);
        pak_wr16(s_sec + 0x1FE, 0xAA55);
        if (!ata_write_sectors(0, 0, 1, s_sec)) return false;
        if (!ata_write_sectors(0, p1_lba, 1, (const void *)STAGE2_PHYS_ADDR)) return false;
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

    /* Clean Install: Pure Unified BFFS (LBA 0 = MBR, LBA 1..End = BFFS with BF64.SYS) */
    if (!bffs_format_internal(0, 1U, total_secs, full_mode, true,
                              g_vm_opt_mode, g_shell_mode, NULL, phase_cb, progress_cb)) {
        return false;
    }
    build_unified_bffs_ptbl(saved_ptbl, total_secs);
    k_memcpy(s_sec, g_mbr_template, 512);
    k_memcpy(s_sec + 0x1BE, saved_ptbl, 64);
    pak_wr16(s_sec + 0x1FE, 0xAA55);
    if (!ata_write_sectors(0, 0, 1, s_sec)) return false;
    ata_flush(0);

    DriveInfo di;
    if (!fs_probe_drive(0, &di) || di.fs_type != FS_BFFS) return false;
    if (phase_cb) phase_cb("Installing BF64.SYS into unified BFFS...");
    return bffs_write_sys_file(&di, (const uint8_t *)STAGE2_PHYS_ADDR,
                               (const uint8_t *)KERNEL_PHYS_ADDR, progress_cb);
}

bool fs_uninstall_hdd(void (*phase_cb)(const char *msg)) {
    uint32_t p1_lba = 0, p1_cnt = 0, p2_lba = 0;
    int st = fs_detect_existing_c(&p1_lba, &p1_cnt, &p2_lba, NULL);
    if (st == 0) return false;

    if (phase_cb) phase_cb("Removing boot loader, BF64.SYS & BFFS/BF64FS metadata...");
    if (!zero_and_verify_range(0, 0, 1, NULL, false)) return false;
    if (!zero_and_verify_range(0, 0, 1, NULL, true)) return false;

    if (st == 3) {
        if (!zero_and_verify_range(0, p1_lba, 1, NULL, false)) return false;
        if (!zero_and_verify_range(0, p1_lba, 1, NULL, true)) return false;
    } else {
        if (p1_lba > 0) {
            if (!zero_and_verify_range(0, p1_lba, P1_SECTORS, NULL, false)) return false;
            if (!zero_and_verify_range(0, p1_lba, P1_SECTORS, NULL, true)) return false;
        }
        if (p2_lba > 0) {
            if (!zero_and_verify_range(0, p2_lba, 1, NULL, false)) return false;
            if (!zero_and_verify_range(0, p2_lba, 1, NULL, true)) return false;
        }
    }
    ata_flush(0);
    return true;
}

/* --- Shell Disk Commands: DIR, SAVE, LOAD, DEL, RENAME, RUN --- */

static void print_name_ext(const char *base, const char *ext) {
    vga_shell_puts(base);
    if (ext && ext[0]) {
        vga_shell_putchar('.');
        vga_shell_puts(ext);
    }
}

static bool parse_drive_name_ext(const char *arg, uint8_t *out_dev,
                                 char out_base[25], char out_ext[9], char out_full[36]) {
    arg = pak_skip_spaces(arg);
    bool quoted = false;
    if (*arg == '"') { quoted = true; arg++; }

    if (arg[0] && arg[1] == ':') {
        if (!fs_letter_to_dev_id(arg[0], out_dev)) return false;
        arg += 2;
    } else {
        if (!fs_letter_to_dev_id(g_cur_drive, out_dev)) return false;
    }

    char raw[40];
    int len = 0;
    while (*arg) {
        if (quoted && *arg == '"') { arg++; quoted = false; break; }
        if (!quoted && (*arg == ' ' || *arg == ',')) break;
        if (len < 38) raw[len++] = k_toupper(*arg);
        else return false;
        arg++;
    }
    if (quoted || len == 0) return false;
    raw[len] = 0;

    arg = pak_skip_spaces(arg);
    if (*arg == ',') {
        arg++;
        while (*arg == ' ' || (*arg >= '0' && *arg <= '9')) arg++;
    }
    if (*arg != 0) return false;
    if (!fs_split_name_ext(raw, out_base, out_ext)) return false;
    if (out_full) {
        size_t flen = k_strlen(raw);
        if (flen > 35U) flen = 35U;
        k_memcpy(out_full, raw, flen);
        out_full[flen] = 0;
    }
    return true;
}

void cmd_dir_all(void) {
    ata_init();
    vga_shell_puts("DRIVES (FS, USED/TOTAL KB):\n");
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
    if (found == 0) vga_shell_puts("NO DRIVES DETECTED.\n");
}

typedef struct {
    uint16_t used;
    bool     brk;
} DirListCtx;

static bool bf64_dir_list_cb(uint16_t slot, const uint8_t *ent, uint32_t dsec,
                             const uint8_t *sec512, void *ctx) {
    (void)slot; (void)dsec; (void)sec512;
    DirListCtx *c = (DirListCtx *)ctx;
    if (ent[0] == 1) {
        if (kbd_check_esc()) { c->brk = true; return false; }
        c->used++;
        vga_shell_put_u32_pad(pak_rd16(ent + 14), 6);
        vga_shell_putchar('"');
        char nm[13], base[25], ext[9];
        pak_extract_entry_name(ent, nm);
        if (fs_split_name_ext(nm, base, ext)) {
            vga_shell_puts(base);
            if (ext[0]) {
                vga_shell_puts("\" ");
                vga_shell_puts(ext);
                vga_shell_putchar('\n');
            } else {
                vga_shell_puts("\"\n");
            }
        } else {
            vga_shell_puts(nm);
            vga_shell_puts("\"\n");
        }
    }
    return true;
}

void cmd_dir_drive(char ltr) {
    uint8_t dev_id = 0;
    if (!fs_letter_to_dev_id(ltr, &dev_id)) { vga_shell_puts("\n?DEVICE NOT PRESENT ERROR"); return; }
    DriveInfo di;
    if (!fs_probe_drive(dev_id, &di)) { vga_shell_puts("\n?DEVICE NOT PRESENT ERROR"); return; }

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

    if (di.fs_type == FS_BFFS) {
        vga_shell_puts(di.unified_sys ? "0 \"BF64 " BF64_VERSION " BFFS SYSTEM\" 01 BF\n"
                                      : "0 \"BF64 " BF64_VERSION " BFFS VOLUME\" 01 BF\n");
        uint8_t *dbuf = pak_dir_buf();
        uint32_t dsec = 0;
        while (dsec < di.dir_secs) {
            if (kbd_check_esc()) { vga_shell_puts("\nBREAK"); return; }
            uint32_t rem = di.dir_secs - dsec;
            uint8_t max_b = (di.ata_idx >= MAX_ATA_DRIVES) ? 8 : 32;
            uint8_t cnt = (rem > max_b) ? max_b : (uint8_t)rem;
            if (!fs_blk_read(di.ata_idx, di.dir_lba + dsec, cnt, dbuf)) {
                vga_shell_puts("\n?DEVICE NOT PRESENT ERROR");
                return;
            }
            uint32_t ents = (uint32_t)cnt * 8U;
            for (uint32_t i = 0; i < ents; i++) {
                const uint8_t *ent = dbuf + i * BFFS_DIR_ENT_SIZE;
                if (ent[0] == 1) {
                    if (kbd_check_esc()) { vga_shell_puts("\nBREAK"); return; }
                    vga_shell_put_u32_pad(pak_rd32(ent + 0x08), 6);
                    vga_shell_putchar('"');
                    char nm[25], ex[9];
                    bffs_extract_name_ext(ent, nm, ex);
                    vga_shell_puts(nm);
                    if (ent[1] & BFFS_ATTR_SYS) {
                        vga_shell_puts("\" SYS\n");
                    } else if (ex[0]) {
                        vga_shell_puts("\" ");
                        vga_shell_puts(ex);
                        vga_shell_putchar('\n');
                    } else {
                        vga_shell_puts("\"\n");
                    }
                }
            }
            dsec += cnt;
        }
        vga_shell_put_u32((di.total_clusters - di.used_clusters) << 2);
        vga_shell_puts(" KB FREE.\n");
        return;
    }

    /* Legacy BF64FS (Read-Only) */
    vga_shell_puts("0 \"BF64FS LEGACY [READ-ONLY]\" 01 2A\n");
    DirListCtx ctx = { 0, false };
    int rc = pak_dir_scan(di.ata_idx, di.base_lba, di.max_slots, true, bf64_dir_list_cb, &ctx);
    if (rc == PAK_DIR_BREAK || ctx.brk) { vga_shell_puts("\nBREAK"); return; }
    if (rc == PAK_DIR_IOERR) { vga_shell_puts("\n?DEVICE NOT PRESENT ERROR"); return; }
    vga_shell_put_u32(di.max_slots - ctx.used);
    vga_shell_puts(" SLOTS FREE (READ-ONLY; RUN CONVERT TO UPGRADE).\n");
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
    uint16_t    found_slot;
    uint16_t    found_size;
} Bf64FindCtx;

static bool bf64_find_cb(uint16_t slot, const uint8_t *ent, uint32_t dsec,
                         const uint8_t *sec512, void *ctx) {
    (void)dsec; (void)sec512;
    Bf64FindCtx *c = (Bf64FindCtx *)ctx;
    if (ent[0] == 1) {
        char en[13];
        pak_extract_entry_name(ent, en);
        if (c->wildcard || k_strcasecmp(en, c->name) == 0) {
            c->found_slot = slot;
            c->found_size = pak_rd16(ent + 14);
            return false;
        }
    }
    return true;
}

void cmd_save_file(const char *arg) {
    uint8_t drv = 0;
    char base[25], ext[9];
    if (!parse_drive_name_ext(arg, &drv, base, ext, NULL)) { vga_shell_puts("\n?SYNTAX ERROR"); return; }
    DriveInfo di;
    if (!fs_probe_drive(drv, &di) || !di.formatted) { vga_shell_puts("\n?DEVICE NOT PRESENT ERROR"); return; }
    if (di.fs_type != FS_BFFS) {
        vga_shell_puts("\n?READ-ONLY BF64FS (USE CONVERT ");
        vga_shell_putchar(di.letter);
        vga_shell_puts(":)");
        return;
    }
    if (is_sys_name_ext(base, ext)) {
        vga_shell_puts("\n?ACCESS DENIED (SYSTEM FILE)");
        return;
    }
    uint8_t chk_ent[BFFS_DIR_ENT_SIZE];
    if (bffs_find_entry(&di, base, ext, false, NULL, chk_ent) >= 0 && (chk_ent[1] & BFFS_ATTR_SYS)) {
        vga_shell_puts("\n?ACCESS DENIED (SYSTEM FILE)");
        return;
    }

    vga_shell_puts("SAVING ");
    print_name_ext(base, ext);
    vga_shell_putchar('\n');

    uint16_t bytes = find_prog_bytes();
    if (!bffs_write_file(&di, base, ext, g_prog_ram, bytes)) {
        vga_shell_puts("\n?DISK FULL OR WRITE ERROR");
    }
}

void cmd_load_file(const char *arg) {
    uint8_t drv = 0;
    char base[25], ext[9], full[36];
    if (!parse_drive_name_ext(arg, &drv, base, ext, full)) { vga_shell_puts("\n?SYNTAX ERROR"); return; }
    if (base[0] == '$' && base[1] == 0 && ext[0] == 0) {
        cmd_dir_drive(fs_dev_id_to_letter(drv));
        return;
    }
    DriveInfo di;
    if (!fs_probe_drive(drv, &di) || !di.formatted) { vga_shell_puts("\n?DEVICE NOT PRESENT ERROR"); return; }

    vga_shell_puts("SEARCHING FOR ");
    print_name_ext(base, ext);
    vga_shell_putchar('\n');

    bool wild = (base[0] == '*' && base[1] == 0 && ext[0] == 0);
    if (di.fs_type == FS_BFFS) {
        uint8_t ent[BFFS_DIR_ENT_SIZE];
        int idx = bffs_find_entry(&di, base, ext, wild, NULL, ent);
        if (idx == -2) { vga_shell_puts("\n?DEVICE NOT PRESENT ERROR"); return; }
        if (idx < 0)   { vga_shell_puts("\n?FILE NOT FOUND ERROR"); return; }
        if (ent[1] & BFFS_ATTR_SYS) { vga_shell_puts("\n?ACCESS DENIED (SYSTEM FILE)"); return; }
        vga_shell_puts("LOADING\n");
        k_memset(g_prog_ram, 0, sizeof(g_prog_ram));
        if (!bffs_read_file(&di, ent, g_prog_ram, PROG_LIMIT)) {
            vga_shell_puts("\n?DEVICE NOT PRESENT ERROR");
            return;
        }
        g_prog_ram[PROG_LIMIT] = 0;
        return;
    }

    /* Legacy BF64FS (Read-Only Load) */
    Bf64FindCtx fc = { full, wild, 0, 0 };
    if (pak_dir_scan(drv, di.base_lba, di.max_slots, false, bf64_find_cb, &fc) == PAK_DIR_IOERR) {
        vga_shell_puts("\n?DEVICE NOT PRESENT ERROR");
        return;
    }
    if (fc.found_slot == 0) { vga_shell_puts("\n?FILE NOT FOUND ERROR"); return; }

    vga_shell_puts("LOADING\n");
    uint32_t slot_lba = di.data_lba + (uint32_t)(fc.found_slot - 1U) * 32U;
    if (!fs_blk_read(drv, slot_lba, 32, g_prog_ram)) { vga_shell_puts("\n?DEVICE NOT PRESENT ERROR"); return; }
    g_prog_ram[PROG_LIMIT] = 0;
}

void cmd_del_file(const char *arg) {
    uint8_t drv = 0;
    char base[25], ext[9];
    if (!parse_drive_name_ext(arg, &drv, base, ext, NULL)) { vga_shell_puts("\n?SYNTAX ERROR"); return; }
    DriveInfo di;
    if (!fs_probe_drive(drv, &di) || !di.formatted) { vga_shell_puts("\n?DEVICE NOT PRESENT ERROR"); return; }
    if (di.fs_type != FS_BFFS) {
        vga_shell_puts("\n?READ-ONLY BF64FS (USE CONVERT ");
        vga_shell_putchar(di.letter);
        vga_shell_puts(":)");
        return;
    }

    bffs_fat_invalidate();
    uint8_t ent[BFFS_DIR_ENT_SIZE];
    int idx = bffs_find_entry(&di, base, ext, false, NULL, ent);
    if (idx == -2) { vga_shell_puts("\n?DEVICE NOT PRESENT ERROR"); return; }
    if (idx < 0)   { vga_shell_puts("\n?FILE NOT FOUND ERROR"); return; }
    if (ent[1] & BFFS_ATTR_SYS) {
        vga_shell_puts("\n?ACCESS DENIED (SYSTEM FILE)");
        return;
    }

    if (!bffs_free_chain(&di, pak_rd32(ent + 0x04)) || !bffs_fat_flush()) {
        vga_shell_puts("\n?DEVICE NOT PRESENT ERROR");
        return;
    }
    k_memset(ent, 0, sizeof(ent));
    if (!bffs_write_dir_entry(&di, idx, ent)) {
        vga_shell_puts("\n?DEVICE NOT PRESENT ERROR");
        return;
    }
    blk_flush(drv);

    vga_shell_puts("DELETED ");
    print_name_ext(base, ext);
    vga_shell_putchar('\n');
}

/* Parse a single shell token (quoted or unquoted), returning updated pointer */
static bool parse_token(const char **pp, char *out, int max_len) {
    const char *p = pak_skip_spaces(*pp);
    if (*p == 0) return false;
    bool quoted = false;
    if (*p == '"') { quoted = true; p++; }
    int len = 0;
    while (*p) {
        if (quoted && *p == '"') { p++; quoted = false; break; }
        if (!quoted && (*p == ' ' || *p == ',')) break;
        if (len < max_len) out[len++] = k_toupper(*p);
        else return false;
        p++;
    }
    if (quoted || len == 0) return false;
    out[len] = 0;
    *pp = p;
    return true;
}

void cmd_rename_file(const char *arg) {
    char tok1[40], tok2[40];
    const char *p = arg;
    if (!parse_token(&p, tok1, 38) || !parse_token(&p, tok2, 38)) {
        vga_shell_puts("\n?SYNTAX ERROR");
        return;
    }
    p = pak_skip_spaces(p);
    if (*p != 0) { vga_shell_puts("\n?SYNTAX ERROR"); return; }

    uint8_t drv1 = 0;
    const char *old_raw = tok1;
    if (tok1[0] && tok1[1] == ':') {
        if (!fs_letter_to_dev_id(tok1[0], &drv1) || tok1[2] == 0) {
            vga_shell_puts("\n?SYNTAX ERROR");
            return;
        }
        old_raw = tok1 + 2;
    } else {
        if (!fs_letter_to_dev_id(g_cur_drive, &drv1)) {
            vga_shell_puts("\n?SYNTAX ERROR");
            return;
        }
    }
    const char *new_raw = tok2;
    if (tok2[0] && tok2[1] == ':') {
        uint8_t drv2 = 0;
        if (!fs_letter_to_dev_id(tok2[0], &drv2) || drv2 != drv1 || tok2[2] == 0) {
            vga_shell_puts("\n?SYNTAX ERROR");
            return;
        }
        new_raw = tok2 + 2;
    }

    char old_base[25], old_ext[9], new_base[25], new_ext[9];
    if (!fs_split_name_ext(old_raw, old_base, old_ext) ||
        !fs_split_name_ext(new_raw, new_base, new_ext)) {
        vga_shell_puts("\n?SYNTAX ERROR");
        return;
    }

    DriveInfo di;
    if (!fs_probe_drive(drv1, &di) || !di.formatted) {
        vga_shell_puts("\n?DEVICE NOT PRESENT ERROR");
        return;
    }
    if (di.fs_type != FS_BFFS) {
        vga_shell_puts("\n?READ-ONLY BF64FS (USE CONVERT ");
        vga_shell_putchar(di.letter);
        vga_shell_puts(":)");
        return;
    }

    if (is_sys_name_ext(old_base, old_ext) || is_sys_name_ext(new_base, new_ext)) {
        vga_shell_puts("\n?ACCESS DENIED (SYSTEM FILE)");
        return;
    }

    uint8_t old_ent[BFFS_DIR_ENT_SIZE];
    int old_idx = bffs_find_entry(&di, old_base, old_ext, false, NULL, old_ent);
    if (old_idx == -2) { vga_shell_puts("\n?DEVICE NOT PRESENT ERROR"); return; }
    if (old_idx < 0)   { vga_shell_puts("\n?FILE NOT FOUND ERROR"); return; }
    if (old_ent[1] & BFFS_ATTR_SYS) {
        vga_shell_puts("\n?ACCESS DENIED (SYSTEM FILE)");
        return;
    }

    uint8_t new_ent[BFFS_DIR_ENT_SIZE];
    int new_idx = bffs_find_entry(&di, new_base, new_ext, false, NULL, new_ent);
    if (new_idx == -2) { vga_shell_puts("\n?DEVICE NOT PRESENT ERROR"); return; }
    if (new_idx >= 0) {
        if (new_ent[1] & BFFS_ATTR_SYS) vga_shell_puts("\n?ACCESS DENIED (SYSTEM FILE)");
        else                            vga_shell_puts("\n?FILE EXISTS ERROR");
        return;
    }

    bffs_store_name_ext(old_ent, new_base, new_ext);
    if (!bffs_write_dir_entry(&di, old_idx, old_ent)) {
        vga_shell_puts("\n?DEVICE NOT PRESENT ERROR");
        return;
    }
    blk_flush(drv1);

    vga_shell_puts("RENAMED ");
    print_name_ext(old_base, old_ext);
    vga_shell_puts(" -> ");
    print_name_ext(new_base, new_ext);
    vga_shell_putchar('\n');
}

static uint32_t fnv1a_32(const uint8_t *buf, uint32_t len) {
    uint32_t h = 2166136261U;
    for (uint32_t i = 0; i < len; i++) {
        h ^= buf[i];
        h *= 16777619U;
    }
    return h;
}

static void extract_bf_from_buf(const uint8_t *raw, uint32_t raw_sz, uint8_t *dst, uint32_t max_dst) {
    /* Detect line-numbered binary record format ([len][lo][hi][text][0]...0) */
    bool is_rec = false;
    if (raw_sz >= 5U && raw[0] >= 4U) {
        uint32_t p = 0;
        is_rec = true;
        while (p < raw_sz && raw[p] != 0) {
            uint8_t rlen = raw[p];
            if (rlen < 4U || p + rlen > raw_sz || raw[p + rlen - 1U] != 0) {
                is_rec = false;
                break;
            }
            p += rlen;
        }
        if (is_rec && p == 0) is_rec = false;
    }

    uint32_t out = 0;
    if (is_rec) {
        uint32_t p = 0;
        while (p < raw_sz && raw[p] != 0) {
            uint8_t rlen = raw[p];
            const char *s = (const char *)(raw + p + 3U);
            while (*s && out + 1U < max_dst) {
                char c = *s++;
                if (pak_is_bf_op(c)) dst[out++] = (uint8_t)c;
            }
            p += rlen;
        }
    } else {
        for (uint32_t i = 0; i < raw_sz && out + 1U < max_dst; i++) {
            char c = (char)raw[i];
            if (pak_is_bf_op(c)) dst[out++] = (uint8_t)c;
        }
    }
    dst[out] = 0;
}

static void run_bf_from_drive(const DriveInfo *di, const char *base, const char *full,
                              int bffs_idx, const uint8_t ent[BFFS_DIR_ENT_SIZE],
                              uint16_t legacy_slot, uint16_t legacy_sz) {
    uint8_t *raw_buf = g_exec_buf + 16384U;
    uint32_t raw_sz = 0;
    k_memset(raw_buf, 0, PROG_RAM_SIZE);

    if (di->fs_type == FS_BFFS) {
        if (bffs_idx < 0) { vga_shell_puts("\n?FILE NOT FOUND ERROR"); return; }
        raw_sz = pak_rd32(ent + 0x08);
        if (raw_sz > PROG_LIMIT) raw_sz = PROG_LIMIT;
        if (!bffs_read_file(di, ent, raw_buf, raw_sz)) {
            vga_shell_puts("\n?DEVICE NOT PRESENT ERROR");
            return;
        }
    } else {
        uint16_t slot = legacy_slot;
        raw_sz = legacy_sz;
        if (slot == 0) {
            Bf64FindCtx fc = { full, false, 0, 0 };
            if (pak_dir_scan(di->ata_idx, di->base_lba, di->max_slots, false, bf64_find_cb, &fc) == PAK_DIR_IOERR) {
                vga_shell_puts("\n?DEVICE NOT PRESENT ERROR");
                return;
            }
            if (fc.found_slot == 0) { vga_shell_puts("\n?FILE NOT FOUND ERROR"); return; }
            slot = fc.found_slot;
            raw_sz = fc.found_size;
        }
        if (raw_sz > PROG_LIMIT) raw_sz = PROG_LIMIT;
        uint32_t slot_lba = di->data_lba + (uint32_t)(slot - 1U) * 32U;
        if (!fs_blk_read(di->ata_idx, slot_lba, 32, raw_buf)) {
            vga_shell_puts("\n?DEVICE NOT PRESENT ERROR");
            return;
        }
    }

    uint32_t csum = fnv1a_32(raw_buf, raw_sz);
    extract_bf_from_buf(raw_buf, raw_sz, g_exec_buf, 16384U);
    exec_bf_cached((const char *)g_exec_buf, raw_sz, csum, di, base);
}

void cmd_run_file(const char *arg) {
    uint8_t drv = 0;
    char base[25], ext[9], full[36];
    if (!parse_drive_name_ext(arg, &drv, base, ext, full)) { vga_shell_puts("\n?SYNTAX ERROR"); return; }

    DriveInfo di;
    if (!fs_probe_drive(drv, &di) || !di.formatted) {
        vga_shell_puts("\n?DEVICE NOT PRESENT ERROR");
        return;
    }

    if (is_sys_name_ext(base, ext)) {
        vga_shell_puts("\n?ACCESS DENIED (SYSTEM FILE)");
        return;
    }

    uint8_t ent[BFFS_DIR_ENT_SIZE];
    int bffs_idx = -1;
    if (di.fs_type == FS_BFFS) {
        bffs_idx = bffs_find_entry(&di, base, ext, false, NULL, ent);
        if (bffs_idx == -2) { vga_shell_puts("\n?DEVICE NOT PRESENT ERROR"); return; }
        if (bffs_idx >= 0 && (ent[1] & BFFS_ATTR_SYS)) {
            vga_shell_puts("\n?ACCESS DENIED (SYSTEM FILE)");
            return;
        }
    }

    if (ext[0] == 0) {
        vga_shell_puts("\n?EXTENSION REQUIRED");
        return;
    }
    if (k_strcasecmp(ext, "BF") != 0) {
        vga_shell_puts("\n?UNSUPPORTED FILE TYPE");
        return;
    }

    run_bf_from_drive(&di, base, full, bffs_idx, ent, 0, 0);
}

void cmd_cd_drive(char ltr) {
    ltr = k_toupper(ltr);
    uint8_t dev_id = 0;
    DriveInfo di;
    if (!fs_letter_to_dev_id(ltr, &dev_id) || !fs_probe_drive(dev_id, &di)) {
        vga_shell_puts("\n?DEVICE NOT PRESENT ERROR");
        return;
    }
    g_cur_drive = ltr;
}

bool fs_try_exec_direct(const char *line) {
    uint8_t drv = 0;
    char base[25], ext[9], full[36];
    if (!parse_drive_name_ext(line, &drv, base, ext, full)) return false;

    DriveInfo di;
    if (!fs_probe_drive(drv, &di) || !di.formatted) return false;

    if (is_sys_name_ext(base, ext)) {
        vga_shell_puts("\n?ACCESS DENIED (SYSTEM FILE)");
        return true;
    }

    if (di.fs_type == FS_BFFS) {
        uint8_t ent[BFFS_DIR_ENT_SIZE];
        if (ext[0] != 0) {
            int idx = bffs_find_entry(&di, base, ext, false, NULL, ent);
            if (idx < 0) return false;
            if (ent[1] & BFFS_ATTR_SYS) {
                vga_shell_puts("\n?ACCESS DENIED (SYSTEM FILE)");
                return true;
            }
            if (k_strcasecmp(ext, "BF") != 0) {
                vga_shell_puts("\n?UNSUPPORTED FILE TYPE");
                return true;
            }
            run_bf_from_drive(&di, base, full, idx, ent, 0, 0);
            return true;
        } else {
            /* No extension typed: auto-lookup BASE.BF first */
            int idx = bffs_find_entry(&di, base, "BF", false, NULL, ent);
            if (idx >= 0) {
                if (ent[1] & BFFS_ATTR_SYS) {
                    vga_shell_puts("\n?ACCESS DENIED (SYSTEM FILE)");
                    return true;
                }
                run_bf_from_drive(&di, base, full, idx, ent, 0, 0);
                return true;
            }
            /* Check if an extensionless file with that exact name exists */
            idx = bffs_find_entry(&di, base, "", false, NULL, ent);
            if (idx >= 0) {
                if (ent[1] & BFFS_ATTR_SYS) vga_shell_puts("\n?ACCESS DENIED (SYSTEM FILE)");
                else                        vga_shell_puts("\n?EXTENSION REQUIRED");
                return true;
            }
            return false;
        }
    }

    /* Legacy BF64FS read-only direct execution */
    if (ext[0] != 0) {
        Bf64FindCtx fc = { full, false, 0, 0 };
        if (pak_dir_scan(drv, di.base_lba, di.max_slots, false, bf64_find_cb, &fc) == PAK_DIR_IOERR) return false;
        if (fc.found_slot == 0) return false;
        if (k_strcasecmp(ext, "BF") != 0) {
            vga_shell_puts("\n?UNSUPPORTED FILE TYPE");
            return true;
        }
        run_bf_from_drive(&di, base, full, -1, NULL, fc.found_slot, fc.found_size);
        return true;
    } else {
        char bf_full[36];
        size_t blen = k_strlen(base);
        if (blen + 3U < sizeof(bf_full)) {
            k_memcpy(bf_full, base, blen);
            bf_full[blen] = '.'; bf_full[blen + 1] = 'B'; bf_full[blen + 2] = 'F'; bf_full[blen + 3] = 0;
            Bf64FindCtx fc = { bf_full, false, 0, 0 };
            if (pak_dir_scan(drv, di.base_lba, di.max_slots, false, bf64_find_cb, &fc) != PAK_DIR_IOERR &&
                fc.found_slot > 0) {
                run_bf_from_drive(&di, base, bf_full, -1, NULL, fc.found_slot, fc.found_size);
                return true;
            }
        }
        return false;
    }
}
