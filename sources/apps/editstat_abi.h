#ifndef BF64_EDITSTAT_ABI_H
#define BF64_EDITSTAT_ABI_H

#include <stdint.h>

/* =========================================================================
 * editstat.pak - Standalone Dynamic .pak DLL ABI (loaded from disk at runtime)
 * ========================================================================= */

typedef struct {
    uint32_t lines;
    uint32_t words;
    uint32_t chars;
    uint32_t bf_ops;
} EditStats;

typedef struct {
    uint32_t abi_version;
    void (*analyze)(const char *buf, uint32_t len, EditStats *out);
} EditStatPakApi;

#endif
