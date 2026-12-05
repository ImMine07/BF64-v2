#ifndef BF64_PAK_ABI_H
#define BF64_PAK_ABI_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

/* =========================================================================
 * BF64 v2.0 Hybrid Static/Dynamic PAK & 32-bit App ABI
 *   - Shared by the BF64 kernel, dynamic .pak DLLs, and external BF64APP apps
 *   - Fixed registry address: 0x00000600 (initialized by kernel at boot)
 * ========================================================================= */

#define BF64_PAK_REG_ADDR   0x00000600U
#define BF64_PAK_REG_MAGIC  0x314B4150U /* "PAK1" */
#define BF64_PAK_ABI_VER    1U

#define PAK_FLAG_STATIC     0x00000001U /* Built into kernel, exported dynamically */
#define PAK_FLAG_DYNAMIC    0x00000002U /* Loaded at runtime from disk */

#define PAK_DYN_BASE        0x00058000U /* 64 KB dynamic .pak pool (0x58000..0x67FFF) */
#define PAK_DYN_MAX         0x00010000U
#define APP_LOAD_ADDR       0x00068000U /* 112 KB external 32-bit app area (0x68000..0x83FFF) */
#define APP_MAX_BYTES       0x0001C000U

#define BF64_APP_SIG        "bf64app1"

/* VGA color attributes (canonical BF64 XP-style TUI palette) */
#define SM_TEXT             0x17
#define SM_HDR              0x1F
#define SM_YEL              0x1E
#define SM_GRN              0x1A
#define SM_RED              0x1C
#define SM_BAR              0x70

/* Key codes returned by kbd.pak -> getkey() */
#define KEY_NONE            0x0000
#define KEY_BS              0x0008
#define KEY_TAB             0x0009
#define KEY_ENTER           0x000D
#define KEY_ESC             0x001B
#define KEY_F1              0x013B
#define KEY_F2              0x013C
#define KEY_F3              0x013D
#define KEY_F4              0x013E
#define KEY_HOME            0x0147
#define KEY_UP              0x0148
#define KEY_PGUP            0x0149
#define KEY_LEFT            0x014B
#define KEY_RIGHT           0x014D
#define KEY_END             0x014F
#define KEY_DOWN            0x0150
#define KEY_PGDN            0x0151
#define KEY_DEL             0x0153

/* --- On-Disk Dynamic .pak Binary Header (offset 0 of standalone .pak) --- */
typedef struct __attribute__((packed)) {
    uint32_t magic;         /* BF64_PAK_REG_MAGIC ("PAK1") */
    uint32_t abi_version;   /* 1 */
    char     name[16];      /* NUL-terminated pack name, e.g. "editstat.pak" */
    uint32_t load_addr;     /* Fixed target addr in [PAK_DYN_BASE..+64K), or 0 for auto-PIC */
    uint32_t image_size;    /* Total bytes in binary file */
    uint32_t bss_size;      /* Extra zeroed tail bytes */
    uint32_t init_off;      /* Offset of: const void *pak_init(const BF64PakRegistry *reg) */
} PakBinHeader;

/* --- On-Disk 32-bit External App Sector-0 Header ("bf64app1") --- */
typedef struct __attribute__((packed)) {
    uint8_t  jmp[3];        /* 0xEB, 0xFE, 0x90 (not a 16-bit boot sector) */
    char     sig[8];        /* "bf64app1" */
    uint32_t abi_version;   /* 1 */
    uint32_t load_addr;     /* APP_LOAD_ADDR (0x00068000) */
    uint32_t entry_off;     /* Offset of: int app_main(const BF64PakRegistry *reg, uint8_t dev_id) */
    uint32_t code_sectors;  /* 512B sectors of app binary starting at LBA 1 */
    uint32_t bss_size;      /* Extra zeroed .bss bytes after binary */
    char     title[32];     /* Display title (NUL-terminated) */
    uint32_t extra_pak_lba; /* Optional bundled dynamic .pak start LBA (0 = none) */
    uint32_t extra_pak_secs;/* Sector count of bundled dynamic .pak */
} Bf64AppHeader;

/* --- Core Registry Table placed at fixed physical address 0x00000600 --- */
typedef struct BF64PakRegistry_s {
    uint32_t magic;         /* BF64_PAK_REG_MAGIC */
    uint32_t abi_version;   /* BF64_PAK_ABI_VER */
    uint32_t os_version;    /* 0x020000 (v2.0) */
    uint32_t pak_count;
    const void *(*get)(const char *name);
    int         (*reg)(const char *name, const void *api, uint32_t abi_ver, uint32_t flags);
    const void *(*load_disk)(uint8_t dev_id, uint32_t lba, uint32_t max_secs);
    int         (*list)(uint32_t index, char name_out[16], uint32_t *flags_out, uint32_t *ver_out);
    int         (*unload)(const char *name);
} BF64PakRegistry;

/* --- Exported API Structs for Kernel Built-in Static Packs --- */

/* "tui.pak" */
typedef struct {
    uint32_t abi_version;
    void (*draw_base)(const char *win_title, const char *status);
    void (*draw_dialog)(const char *box_title);
    void (*clear_dialog)(void);
    void (*draw_status)(const char *status);
    void (*draw_2opt)(int sel, const char *opt0, const char *opt1);
    void (*draw_menu_row)(int row, bool selected, const char *text);
    void (*draw_bar_frame)(void);
    void (*update_bar)(uint32_t cur, uint32_t tot);
    bool (*confirm_window)(const char *win_title, const char *box_title,
                           const char *warn1, const char *warn2,
                           const char *ask, const char *status);
    void (*notice)(const char *msg, uint8_t msg_attr, const char *sub_msg, uint8_t sub_attr);
    bool (*wait_yn)(void);
} TuiPakApi;

/* "vga.pak" */
typedef struct {
    uint32_t abi_version;
    void (*cursor_enable)(bool on);
    void (*cursor_set)(int row, int col);
    void (*fill_rect)(int r0, int c0, int r1, int c1, char ch, uint8_t attr);
    void (*draw_box)(int r0, int c0, int r1, int c1, uint8_t border_attr, uint8_t fill_attr);
    void (*print_at)(int row, int col, const char *s, uint8_t attr);
    void (*print_center)(int row, const char *s, uint8_t attr);
    void (*shell_putchar)(char c);
    void (*shell_puts)(const char *s);
} VgaPakApi;

/* "kbd.pak" */
typedef struct {
    uint32_t abi_version;
    uint16_t (*getkey)(void);
    bool     (*check_esc)(void);
    void     (*flush)(void);
} KbdPakApi;

/* "memstr.pak" */
typedef struct {
    uint32_t abi_version;
    void  *(*memset)(void *dst, int val, size_t n);
    void  *(*memcpy)(void *dst, const void *src, size_t n);
    int    (*memcmp)(const void *a, const void *b, size_t n);
    size_t (*strlen)(const char *s);
    char   (*toupper)(char c);
    int    (*strcasecmp)(const char *a, const char *b);
    void   (*u32_to_str)(uint32_t v, char *buf);
    const char *(*skip_spaces)(const char *s);
    void   (*sb_char)(char *dst, int *pos, int max_len, char ch);
    void   (*sb_append)(char *dst, int *pos, int max_len, const char *src);
    void   (*sb_u32)(char *dst, int *pos, int max_len, uint32_t v);
} MemStrPakApi;

/* "fs.pak" */
typedef struct {
    uint32_t abi_version;
    bool (*letter_to_dev_id)(char ltr, uint8_t *out_dev);
    char (*dev_id_to_letter)(uint8_t dev_id);
    bool (*blk_read)(uint8_t dev_id, uint32_t lba, uint8_t cnt, void *buf);
    bool (*read_raw_sector)(uint8_t dev_id, uint32_t lba, void *buf);
} FsPakApi;

/* "timing.pak" */
typedef struct {
    uint32_t abi_version;
    void (*delay_ms)(uint32_t ms);
} TimingPakApi;

/* "endian.pak" */
typedef struct {
    uint32_t abi_version;
    uint16_t (*rd16)(const uint8_t *p);
    uint32_t (*rd32)(const uint8_t *p);
    void     (*wr16)(uint8_t *p, uint16_t v);
    void     (*wr32)(uint8_t *p, uint32_t v);
} EndianPakApi;

/* "bfutil.pak" */
typedef struct {
    uint32_t abi_version;
    bool (*is_bf_op)(char c);
    bool (*has_bf_op)(const char *s);
    bool (*read_input_char)(uint8_t *out_ch);
    void (*exec_bf)(const char *src);
} BfUtilPakApi;

/* Convenience lookup helpers for external 32-bit apps */
static inline const BF64PakRegistry *bf64_pak_registry(void) {
    volatile uintptr_t addr = BF64_PAK_REG_ADDR;
    const BF64PakRegistry *r = (const BF64PakRegistry *)addr;
    return (r->magic == BF64_PAK_REG_MAGIC) ? r : (const BF64PakRegistry *)0;
}

static inline const void *bf64_pak_get(const char *name) {
    const BF64PakRegistry *r = bf64_pak_registry();
    return r ? r->get(name) : (const void *)0;
}

#endif
