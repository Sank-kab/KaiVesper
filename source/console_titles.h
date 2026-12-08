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
    HOST_FILTER_SW2 = 2,
    HOST_FILTER_S2E = 3
} HostFilterMode;

typedef struct {
    int8_t level;      /* 2 = GREEN (Ready), 1 = AMBER (Check/Note), 0 = RED (Risk/Mismatch) */
    char reason[64];
} VesperCompatResult;

typedef struct {
    uint64_t title_id;    /* LayeredFS / Host Program ID (0400... for SW2 & S2E, 0100... for SW1) */
    uint64_t app_tid;     /* Registered NS Application ID (0100... for S2E launch & save ownership) */
    char title_id_str[17];
    char name[96];
    bool is_switch1;
    bool is_s2e;          /* true on 0400... Switch 2 Edition upgrade paired with an installed 0100... base */
    bool is_s2e_sw1_shadow; /* true on 0100... base whose 0400... S2E upgrade takes over launch */
    bool has_sd_folder;
    int8_t logo_handling; /* -1=unknown, 0=Auto Logo, 1=Manual Logo (auto-patched by KaiVesper-Prep) */
    uint32_t save_mb;
    uint32_t cache_mb;
    uint32_t bcat_mb;
    uint32_t temp_mb;
    uint32_t device_save_mb;
    uint8_t startup_user_account; /* 0=None (no user selector), 1=Required, 2=RequiredWithNetwork */
    uint8_t video_capture;        /* 0=Disabled, 1=Manual, 2=Enable */
    uint32_t supported_lang_flag;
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

    uint64_t selected_s2e_tid;
    char selected_s2e_str[17];
    char selected_s2e_name[96];

    uint64_t system_lang_code;    /* Console system language code from setGetSystemLanguage() */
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

/* Resolves the registered NS Application ID (for applet launch & save mount) from a Host/LFS Title ID.
 * For Switch 2 Editions (0400...), returns the underlying 0100... Application ID; otherwise returns host_tid. */
uint64_t vesper_console_app_tid(const VesperConsoleCatalog* cat, uint64_t host_tid);

/* Evaluates compatibility between a game profile and a Host title (2=Green, 1=Amber, 0=Red). */
VesperCompatResult vesper_eval_host_compat(const VesperProfile* p, const VesperConsoleTitle* host,
                                           bool is_switch1, bool standin_on, bool sd_saves_on);

/* Returns filtered indices matching HostFilterMode into out_indices (up to max_out). */
size_t vesper_console_filter(const VesperConsoleCatalog* cat, HostFilterMode mode,
                             size_t* out_indices, size_t max_out);
