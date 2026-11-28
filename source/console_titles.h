/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once
#include "sd_scanner.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <switch.h>

#define VESPER_MAX_CONSOLE_TITLES 128

typedef enum {
    HOST_FILTER_ALL = 0,
    HOST_FILTER_SW1 = 1,
    HOST_FILTER_SW2 = 2
} HostFilterMode;

typedef struct {
    int8_t level;      /* 2 = GREEN (Ready), 1 = AMBER (Check/Note), 0 = RED (Risk/Mismatch) */
    char reason[64];
} VesperCompatResult;

typedef struct {
    uint64_t title_id;
    char title_id_str[17];
    char name[96];
    bool is_switch1;
    bool has_sd_folder;
    int8_t logo_handling; /* -1=unknown, 0=Auto Logo, 1=Manual Logo (auto-patched by KaiVesper-Prep) */
    uint32_t save_mb;
    uint32_t cache_mb;
    uint32_t bcat_mb;
    uint32_t temp_mb;
    bool has_local_comm;
    int8_t host_grade;    /* 2=GREEN Great Host, 1=AMBER Good/Manual Logo, 0=RED Limited/No Save */
    uint32_t* icon_rgba;  /* heap-allocated VESPER_ICON_SZ^2 RGBA8888 from ctrl->icon, or NULL */
} VesperConsoleTitle;

typedef struct {
    bool ns_ok;
    Result ns_rc;
    VesperConsoleTitle titles[VESPER_MAX_CONSOLE_TITLES];
    size_t count;

    uint64_t selected_sw1_tid;
    char selected_sw1_str[17];
    char selected_sw1_name[96];

    uint64_t selected_sw2_tid;
    char selected_sw2_str[17];
    char selected_sw2_name[96];
} VesperConsoleCatalog;

/* Scans installed Switch 1 & Switch 2 applications via ns:am and loads saved Host preferences. */
void vesper_console_scan(VesperConsoleCatalog* out);

/* Frees any heap-allocated Host icon thumbnails owned by the catalog. */
void vesper_console_free(VesperConsoleCatalog* cat);

/* Sets the chosen installed title as the active SW1 or SW2 Host, saves to sdmc:/vesper/hosts.cfg,
 * and creates sdmc:/ns2jb-modloader/contents/<TID>/games/ on the microSD. */
bool vesper_console_select_host(VesperConsoleCatalog* cat, const VesperConsoleTitle* title,
                                char* err_buf, size_t err_len);

/* Looks up a human-readable title name for a 16-hex Title ID (returns NULL if unknown). */
const char* vesper_console_lookup_name(const VesperConsoleCatalog* cat, const char* title_id_str);

/* Looks up full console title struct by 16-hex Title ID (returns NULL if not found). */
const VesperConsoleTitle* vesper_console_find(const VesperConsoleCatalog* cat, const char* title_id_str);

/* Evaluates compatibility between a game profile and a Host title (2=Green, 1=Amber, 0=Red). */
VesperCompatResult vesper_eval_host_compat(const VesperProfile* p, const VesperConsoleTitle* host, bool is_switch1);

/* Returns filtered indices matching HostFilterMode into out_indices (up to max_out). */
size_t vesper_console_filter(const VesperConsoleCatalog* cat, HostFilterMode mode,
                             size_t* out_indices, size_t max_out);
