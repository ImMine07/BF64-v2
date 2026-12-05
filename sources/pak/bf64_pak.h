#ifndef BF64_PAK_H
#define BF64_PAK_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "pak_abi.h"

/* =========================================================================
 * BF64 v2.0 Reusable Feature Packs (pak/<feature>.pak)
 * ========================================================================= */

/* --- memstr.pak: Memory, string & string-builder helpers --- */
void  *k_memset(void *dst, int val, size_t n);
void  *k_memcpy(void *dst, const void *src, size_t n);
int    k_memcmp(const void *a, const void *b, size_t n);
size_t k_strlen(const char *s);
char   k_toupper(char c);
int    k_strcasecmp(const char *a, const char *b);
void   k_u32_to_str(uint32_t v, char *buf);

const char *pak_skip_spaces(const char *s);
void pak_sb_char(char *dst, int *pos, int max_len, char ch);
void pak_sb_append(char *dst, int *pos, int max_len, const char *src);
void pak_sb_u32(char *dst, int *pos, int max_len, uint32_t v);

/* --- endian.pak: Little-endian 16/32-bit binary serializers --- */
uint16_t pak_rd16(const uint8_t *p);
uint32_t pak_rd32(const uint8_t *p);
void     pak_wr16(uint8_t *p, uint16_t v);
void     pak_wr32(uint8_t *p, uint32_t v);

/* --- timing.pak: PIT Ch2 calibrated millisecond delay --- */
void k_delay_ms(uint32_t ms);

/* --- bfutil.pak: Brainfuck operator & input helpers --- */
bool pak_is_bf_op(char c);
bool pak_has_bf_op(const char *s);
bool pak_bf_read_input_char(uint8_t *out_ch);

/* --- driveutil.pak: Drive slot mapping & summary formatting --- */
struct DriveInfo_s;
uint8_t pak_drive_slot_to_dev_id(int idx);
void    pak_format_drive_summary(const struct DriveInfo_s *di, char *out, int max_len);
void    pak_extract_entry_name(const uint8_t *ent, char out13[13]);

/* --- dirscan.pak: BF64FS chunked directory scanner & shared 16 KB buffer --- */
#define PAK_DIR_OK    0
#define PAK_DIR_STOP  1
#define PAK_DIR_BREAK 2
#define PAK_DIR_IOERR 3

/* Callback return: true = continue scanning, false = stop early (PAK_DIR_STOP) */
typedef bool (*pak_dir_cb_t)(uint16_t slot, const uint8_t *ent, uint32_t dsec,
                             const uint8_t *sec512, void *ctx);

uint8_t *pak_dir_buf(void);
bool     pak_dir_read_chunk(uint8_t dev_id, uint32_t base_lba, uint32_t dsec_start,
                            uint32_t total_dsecs, uint32_t *out_loaded);
int      pak_dir_scan(uint8_t dev_id, uint32_t base_lba, uint16_t max_slots,
                      bool check_esc, pak_dir_cb_t cb, void *ctx);

/* --- tuiutil.pak: Reusable TUI menu rows, notices & Y/N prompts --- */
void pak_tui_draw_menu_row(int row, bool selected, const char *text);
void pak_tui_notice(const char *msg, uint8_t msg_attr, const char *sub_msg, uint8_t sub_attr);
bool pak_tui_wait_yn(void);

/* --- pakreg.pak: Hybrid Static/Dynamic PAK Registry & 32-bit App Loader --- */
void pak_registry_init(void);
bool pak_run_app(uint8_t dev_id, int *out_rc);
void cmd_paks(const char *arg);

#endif
