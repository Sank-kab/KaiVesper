/* SPDX-License-Identifier: GPL-2.0-only */
/* Shared binary-patched ABI between KaiVesper (nro/source/kaihen_lfs.c) and
 * the Service Stand-in NSO (nro/standin/source/standin.c).
 * All blobs live in the uncompressed .data segment of standin NSO. */
#pragma once

#include <stdint.h>

#define STANDIN_SAVE_MAGIC  "NX2STANDIN-SAV1"
#define STANDIN_AOC_MAGIC   "NX2STANDIN-AOC1"
#define STANDIN_DEBUG_MAGIC "NX2STANDIN-DBG1"
#define STANDIN_HOST_MAGIC  "NX2STANDIN-HST1"

#define STANDIN_MAGIC_LEN       16u
#define STANDIN_SAVE_DIR_LEN    0x200u
#define STANDIN_AOC_MAX         8u
#define STANDIN_AOC_PATH_LEN    128u
#define STANDIN_DEBUG_PATH_LEN  128u

#define STANDIN_HST_FLAG_HAS_UID     (1u << 0)
#define STANDIN_HST_FLAG_AUTO_LOGO   (1u << 1)
#define STANDIN_HST_FLAG_SPOOF_LANG  (1u << 2)
#define STANDIN_HST_FLAG_NO_VIDCAP   (1u << 3)
#define STANDIN_HST_FLAG_VIRT_NACP   (1u << 4)
#define STANDIN_HST_FLAG_HEN_SM      (1u << 5)

typedef struct {
    char magic[STANDIN_MAGIC_LEN];      /* "NX2STANDIN-SAV1" */
    char dir[STANDIN_SAVE_DIR_LEN];     /* SD path starting with '/' (no sdmc: prefix) */
    uint64_t title;                     /* Running Host application ID (or 0) */
} StandinSaveBlob;
_Static_assert(sizeof(StandinSaveBlob) == 536, "StandinSaveBlob layout mismatch");

typedef struct {
    uint32_t index;
    char path[STANDIN_AOC_PATH_LEN];
} StandinAocEntry;
_Static_assert(sizeof(StandinAocEntry) == 132, "StandinAocEntry layout mismatch");

typedef struct {
    char magic[STANDIN_MAGIC_LEN];      /* "NX2STANDIN-AOC1" */
    uint32_t active;
    uint32_t count;
    StandinAocEntry entries[STANDIN_AOC_MAX];
    char p0_romfs[STANDIN_AOC_PATH_LEN];
} StandinAocBlob;
_Static_assert(sizeof(StandinAocBlob) == 1208, "StandinAocBlob layout mismatch");

typedef struct {
    char magic[STANDIN_MAGIC_LEN];      /* "NX2STANDIN-DBG1" */
    uint32_t debug_log;                 /* 0 = fatal install() fail only, 1 = full trace */
    uint32_t reserved;
    char log_path[STANDIN_DEBUG_PATH_LEN];
} StandinDebugBlob;
_Static_assert(sizeof(StandinDebugBlob) == 152, "StandinDebugBlob layout mismatch");

typedef struct {
    char magic[STANDIN_MAGIC_LEN];      /* "NX2STANDIN-HST1" */
    uint32_t active;
    uint32_t flags;
    uint64_t host_tid;
    uint64_t target_tid;
    uint64_t uid_lo;
    uint64_t uid_hi;
    uint64_t desired_lang_code;
    uint32_t virtual_save_mb;
    uint32_t virtual_cache_mb;
} StandinHostBlob;
_Static_assert(sizeof(StandinHostBlob) == 72, "StandinHostBlob layout mismatch");
