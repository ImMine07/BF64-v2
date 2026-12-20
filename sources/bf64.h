#ifndef BF64_H
#define BF64_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "pak/pak_abi.h"

/* =========================================================================
 * BF64 v2.2 (32-bit Protected Mode) Core Definitions
 * ========================================================================= */

#define BF64_VER_MAJOR      2
#define BF64_VER_MINOR      2
#define BF64_BUILD_YEAR     2026
#define BF64_BUILD_SEQ      19
#define BF64_VERSION        "b2.2"
#define BF64_BUILD_STR      "2026.00019"
#define BF64_VER_FULL       "b2.2 (Build 2026.00019)"
#define BF64_VER_MAGIC      0x52564642U /* "BFVR" */

#define BFC_MAGIC           0x31434642U /* "BFC1" */
#define BFC_VERSION         1U

#define MAX_TARGET_SECTORS  2100000U
#define PROG_RAM_SIZE       16384U
#define PROG_LIMIT          16128U
#define EXEC_BUF_SIZE       32768U
#define TAPE_SIZE           32768U      /* 32 KB circular tape */
#define OPT_IR_MAX_OPS      8192U       /* 32 KB IR buffer (4 bytes/op) */
#define OPT_STK_MAX         1024U
#define OPT_MAP_MAX         512U

/* File system types & BFFS v1 geometry */
#define FS_NONE             0U
#define FS_BF64FS           1U          /* Legacy BF64FS v2 (read-only + migrate) */
#define FS_BFFS             2U          /* BFFS v1 (4 KB linked-list clusters, 24-char names) */

#define BFFS_CLUSTER_SECS   8U          /* 4096 bytes per cluster */
#define BFFS_CLUSTER_BYTES  4096U
#define BFFS_NAME_MAX       24U         /* Base filename max (excluding extension) */
#define BFFS_EXT_MAX        8U          /* Extension max (excluding dot, stored at +0x28) */
#define BFFS_DIR_ENT_SIZE   64U         /* 8 entries per 512 B sector */
#define BFFS_CLUST_FREE     0x00000000U
#define BFFS_CLUST_EOF      0xFFFFFFFFU
#define BFFS_FLAG_UNIFIED   0x01U       /* Unified bootable BFFS volume (BF64.SYS inside BFFS) */
#define BFFS_ATTR_BF        0x01U       /* User file */
#define BFFS_ATTR_SYS       0x02U       /* Protected OS system file (BF64.SYS) */
#define BFFS_SYS_BASE       "BF64"
#define BFFS_SYS_EXT        "SYS"
#define BFFS_SYS_FILENAME   "BF64.SYS"
#define BFFS_SYS_BYTES      (P1_SECTORS * 512U) /* 65536 B = 16 clusters (512B stage2 + kernel) */

/* Fixed physical workspace buffers (below 1MB, above kernel/bss) */
#define RM16_TRAMP_ADDR     0x00006000U
#define BOOTSEC_PHYS_ADDR   0x00007C00U
#define STAGE2_PHYS_ADDR    0x00007E00U
#define KERNEL_PHYS_ADDR    0x00010000U
#define KERNEL_MAX_SECTORS  127U        /* 63.5 KB max kernel binary */
#define P1_SECTORS          128U        /* 1 Stage2 + 127 Kernel = 64 KB */
#define P2_DEFAULT_LBA      129U
#define MAX_ATA_DRIVES      24U         /* C:..Z: */
#define DEV_FLOPPY_A        24U
#define DEV_FLOPPY_B        25U
#define MAX_ALL_DRIVES      26U         /* A:..Z: */

/* Kernel console & shell VGA attributes (TUI SM_* & KEY_* live in pak/pak_abi.h) */
#define CON_TEXT            0x07
#define CON_HDR             0x0F
#define CON_OK              0x0A
#define CON_FAIL            0x0C
#define CON_SKIP            0x0E

#define SHELL_CLASSIC_ATTR  0x19        /* Classic BF64: light blue on blue */
#define SHELL_EXT_ATTR      0x0F        /* Extended Console: bright white on black */

typedef struct __attribute__((packed)) {
    uint8_t  boot_drive;
    uint8_t  pad0;
    uint16_t pad1;
    uint32_t conv_ram_kb;
    uint32_t ext_ram_kb;
} BootInfo;

typedef struct DriveInfo_s {
    bool     present;
    char     letter;        /* 'A'..'Z' */
    uint8_t  ata_idx;       /* 0..23=C:..Z: (IDE/SATA), 24=A:, 25=B: (Floppy) */
    uint8_t  fs_type;       /* FS_NONE, FS_BF64FS, FS_BFFS */
    bool     is_floppy;
    bool     is_bf64exec;
    bool     is_bf64app;
    bool     unified_sys;   /* True for unified BFFS bootable system volume */
    char     app_title[33];
    uint32_t total_sectors;
    uint32_t base_lba;      /* Volume superblock LBA */
    bool     formatted;
    uint32_t fat_lba;       /* BFFS Next-Cluster Table LBA */
    uint32_t fat_secs;      /* BFFS Next-Cluster Table sectors */
    uint32_t dir_lba;       /* BFFS Root Directory LBA */
    uint32_t dir_secs;      /* BFFS Root Directory sectors */
    uint32_t data_lba;      /* Data start LBA (Cluster 1 / Slot 1) */
    uint32_t total_clusters;/* BFFS total 4 KB clusters */
    uint32_t used_clusters; /* BFFS used 4 KB clusters */
    uint16_t max_slots;     /* BF64FS max slots / BFFS max files */
    uint16_t used_slots;    /* BF64FS used slots / BFFS used files */
} DriveInfo;

typedef struct __attribute__((packed)) {
    uint32_t magic;         /* BF64_VER_MAGIC ("BFVR") */
    uint16_t major;
    uint16_t minor;
    uint16_t build_year;
    uint32_t build_seq;
    uint16_t reserved;
} Bf64VerStamp;

typedef struct __attribute__((packed)) {
    uint32_t magic;         /* BFC_MAGIC ("BFC1") */
    uint32_t version;       /* BFC_VERSION (1) */
    uint32_t src_size;
    uint32_t src_checksum;
    uint32_t op_count;
} BfcHeader;

/* Global OS state */
extern BootInfo g_boot_info;
extern uint8_t  g_vm_opt_mode;      /* 0 = Classic (default), 1 = Optimize */
extern uint8_t  g_bfc_cache_mode;   /* 0 = OFF, 1 = ON (default follows g_vm_opt_mode) */
extern uint8_t  g_shell_mode;       /* 0 = Classic Blue (default), 1 = Extended B/W */
extern char     g_cur_drive;        /* Current working drive ('A'..'Z', default 'C') */
extern uint8_t  g_prog_ram[PROG_RAM_SIZE];
extern uint8_t  g_exec_buf[EXEC_BUF_SIZE];
extern uint8_t  g_tape[TAPE_SIZE];
extern uint8_t  g_mbr_template[512]; /* Embedded HDD MBR from mbr.bin */
extern const uint8_t g_rm16_tramp[]; /* Embedded 32->16-bit Real Mode trampoline */
extern const uint32_t g_rm16_tramp_size;
extern const Bf64VerStamp g_bf64_ver_stamp;

/* Inline x86 port I/O */
static inline uint8_t inb(uint16_t port) {
    uint8_t v;
    __asm__ volatile("inb %1, %0" : "=a"(v) : "Nd"(port));
    return v;
}
static inline void outb(uint16_t port, uint8_t v) {
    __asm__ volatile("outb %0, %1" : : "a"(v), "Nd"(port));
}
static inline uint16_t inw(uint16_t port) {
    uint16_t v;
    __asm__ volatile("inw %1, %0" : "=a"(v) : "Nd"(port));
    return v;
}
static inline void outw(uint16_t port, uint16_t v) {
    __asm__ volatile("outw %0, %1" : : "a"(v), "Nd"(port));
}
static inline uint32_t inl(uint16_t port) {
    uint32_t v;
    __asm__ volatile("inl %1, %0" : "=a"(v) : "Nd"(port));
    return v;
}
static inline void outl(uint16_t port, uint32_t v) {
    __asm__ volatile("outl %0, %1" : : "a"(v), "Nd"(port));
}
static inline void io_wait(void) {
    outb(0x80, 0);
}

/* Reusable feature packs (pak/<feature>.pak) */
#include "pak/bf64_pak.h"

/* System control (kernel.c) */
void  sys_reboot(void);
void  sys_shutdown(void);
void  sys_chainload_rm16(uint8_t bios_dl);

/* vga.c */
void vga_cursor_enable(bool on);
void vga_cursor_set(int row, int col);
void vga_fill_rect(int r0, int c0, int r1, int c1, char ch, uint8_t attr);
void vga_draw_box(int r0, int c0, int r1, int c1, uint8_t border_attr, uint8_t fill_attr);
void vga_print_at(int row, int col, const char *s, uint8_t attr);
void vga_print_center(int row, const char *s, uint8_t attr);
void vga_init_console_black(void);
void vga_init_shell(void);
void vga_shell_putchar(char c);
void vga_shell_puts(const char *s);
void vga_shell_put_u32(uint32_t v);
void vga_shell_put_u32_pad(uint32_t v, int width);
void vga_shell_backspace(void);
void vga_print_shell_banner(void);

/* kbd.c */
uint16_t kbd_getkey(void);
bool     kbd_check_esc(void);
void     kbd_flush(void);

/* ata.c */
void ata_init(void);
void ata_rescan(void);
bool ata_identify(uint8_t drv, uint32_t *out_sectors);
bool ata_read_sectors(uint8_t drv, uint32_t lba, uint8_t count, void *buf);
bool ata_write_sectors(uint8_t drv, uint32_t lba, uint8_t count, const void *buf);
void ata_flush(uint8_t drv);

/* fdc.c */
bool fdc_probe(uint8_t drv, uint32_t *out_sectors);
bool fdc_read_sectors(uint8_t drv, uint32_t lba, uint8_t count, void *buf);
bool fdc_write_sectors(uint8_t drv, uint32_t lba, uint8_t count, const void *buf);

/* bf64fs.c (BFFS v1 + Read-Only Legacy BF64FS v2 + Migration) */
bool fs_blk_read(uint8_t dev_id, uint32_t lba, uint8_t cnt, void *buf);
bool fs_letter_to_dev_id(char ltr, uint8_t *out_dev);
char fs_dev_id_to_letter(uint8_t dev_id);
bool fs_read_raw_sector(uint8_t dev_id, uint32_t lba, void *buf);
const char *fs_get_ext(const char *name);
void fs_calc_geom(uint32_t vol_secs, uint16_t *out_slots, uint16_t *out_dir_secs);
void bffs_calc_geom(uint32_t vol_secs, uint32_t *out_clusters, uint32_t *out_fat_secs, uint32_t *out_dir_secs);
bool fs_probe_drive(uint8_t dev_id, DriveInfo *out);
void fs_load_os_cfg(void);
void fs_save_os_cfg(void);
bool fs_defrag_drive(uint8_t dev_id, uint32_t base_lba, uint16_t *moved_out, uint16_t *cleaned_out,
                     void (*progress_cb)(uint32_t cur, uint32_t tot));
bool fs_format_drive(uint8_t dev_id, uint32_t base_lba, uint32_t total_secs, bool full_mode,
                     uint16_t *slots_out, void (*phase_cb)(const char *msg),
                     void (*progress_cb)(uint32_t cur, uint32_t tot));
bool fs_migrate_bf64fs_to_bffs(uint8_t dev_id, bool unify_sys_hdd, uint16_t *migrated_out,
                               void (*phase_cb)(const char *msg),
                               void (*progress_cb)(uint32_t cur, uint32_t tot));
bool fs_install_hdd(bool full_mode, bool upgrade_only, bool migrate_to_bffs,
                    void (*phase_cb)(const char *msg),
                    void (*progress_cb)(uint32_t cur, uint32_t tot));
bool fs_uninstall_hdd(void (*phase_cb)(const char *msg));
int  fs_detect_existing_c(uint32_t *p1_lba, uint32_t *p1_cnt, uint32_t *p2_lba, uint8_t *out_fs_type);
bool fs_detect_installed_ver(int exist, uint32_t p1_lba, Bf64VerStamp *out_ver);
int  bf64_ver_cmp(const Bf64VerStamp *a, const Bf64VerStamp *b);
bool fs_bfc_load(const DriveInfo *di, const char *bfc_base, BfcHeader *out_hdr,
                 void *ir_buf, uint32_t max_ir_bytes);
bool fs_bfc_save(const DriveInfo *di, const char *bfc_base, const BfcHeader *hdr,
                 const void *ir_buf, uint32_t ir_bytes);
void cmd_dir_all(void);
void cmd_dir_drive(char ltr);
void cmd_save_file(const char *arg);
void cmd_load_file(const char *arg);
void cmd_del_file(const char *arg);
void cmd_rename_file(const char *arg);
void cmd_run_file(const char *arg);
void cmd_cd_drive(char ltr);
bool fs_try_exec_direct(const char *line);

/* bf_vm.c */
void exec_bf(const char *src);
void exec_bf_cached(const char *src, uint32_t src_size, uint32_t src_checksum,
                    const DriveInfo *di, const char *bfc_base);

/* tui.c */
void tui_draw_base(const char *win_title, const char *status);
void tui_draw_dialog(const char *box_title);
void tui_clear_dialog(void);
void tui_draw_status(const char *status);
void tui_draw_2opt(int sel, const char *opt0, const char *opt1);
void tui_draw_bar_frame(void);
void tui_update_bar(uint32_t cur, uint32_t tot);
bool tui_confirm_window(const char *win_title, const char *box_title,
                        const char *warn1, const char *warn2,
                        const char *ask, const char *status);
void tui_launch_help(void);
void tui_launch_settings(void);
void tui_launch_format(char target_letter);
void tui_launch_defrag(char target_letter);
void tui_launch_convert(char target_letter);
void tui_launch_exec(char target_letter);
void tui_run_installer(void);
void tui_reboot(void);
void tui_shutdown(void);

#endif
