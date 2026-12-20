/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once
#include "sd_scanner.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Returns true if kaiHEN 20261128+ built-in LayeredFS is active
 * (sdmc:/kaihen/layeredfs/status.txt reports "LayeredFS: on" and disabled flag is absent). */
bool vesper_kaihen_lfs_available(void);

/* Probes sdmc:/kaihen/layeredfs/status.txt for Built-in LayeredFS and KaiVesper patches
 * (MetaMerge: on, DirectRomfs: on). Any output pointer may be NULL. */
void vesper_kaihen_lfs_probe(bool* out_lfs, bool* out_meta_merge, bool* out_direct_romfs);

/* Formats a 16-hex lowercase folder ID with low 12 bits masked to 000 (per kaiHEN LayeredFS spec). */
void vesper_kaihen_lfs_folder_id(uint64_t tid, char out_id[17]);

/* Checks if `src_mount_dir` (e.g. sdmc:/ns2jb-modloader/sw2/mygame) is currently staged
 * inside sdmc:/kaihen/contents/<TID>/ by KaiVesper. If so, writes the staged path to `out_staged_dir`
 * and (optionally) the 16-hex lowercase Host folder ID to `out_host_tid` (17 bytes). */
bool vesper_kaihen_lfs_find_staged(const char* src_mount_dir, char* out_staged_dir, size_t out_len, char out_host_tid[17]);

/* Pre-loaded snapshot of all active kaihen_lfs_*.cfg files for O(1) lookup during SD scans. */
#define VESPER_MAX_STAGED_ENTRIES 16
typedef struct {
    char host_tid[17];
    char src_dir[VESPER_MAX_PATH];
    char content_dir[VESPER_MAX_PATH];
} VesperLfsStagedEntry;

typedef struct {
    VesperLfsStagedEntry entries[VESPER_MAX_STAGED_ENTRIES];
    size_t count;
} VesperLfsStagedCache;

void vesper_kaihen_lfs_load_staged_cache(VesperLfsStagedCache* cache);
bool vesper_kaihen_lfs_lookup_staged(const VesperLfsStagedCache* cache,
                                     const char* src_mount_dir,
                                     char* out_staged_dir, size_t out_len,
                                     char out_host_tid[17]);

/* Checks if ANY game is currently staged by KaiVesper inside sdmc:/kaihen/contents/. */
bool vesper_kaihen_lfs_has_any_active(char* out_name, size_t out_name_len);

/* Stand-in runtime module options (Service Stand-in + SD Direct Saves + AOC/S2E + Host Virtualization) */
typedef struct {
    bool enable_standin;        /* Inject embedded Stand-in subsdk into free subsdk0..9 slot */
    bool enable_sd_saves;       /* Redirect Account/Device/Temp/Cache/BCAT saves to sdmc:/vesper/sd_saves/<slug> */
    bool enable_aoc;            /* Isolate Host DLCs + mount bundled aoc_*.romfs.bin / romfs_p0.bin via Stand-in */
    bool enable_debug_log;      /* Enable runtime diagnostic logging to sdmc:/vesper/standin.log */
    bool host_manual_logo;      /* Host NACP logo_handling == 1 -> auto NotifyRunning */
    bool host_no_vidcap;        /* Host NACP video_capture == 0 -> stub GamePlayRecording */
    bool has_uid;               /* Selected user AccountUid available for StartupUserAccount=0 fallback */
    uint64_t host_app_tid;      /* Host Application ID (for prequel/cross-game save filtering) */
    uint64_t target_tid;        /* Target Game Title ID from vesper.info (or 0) */
    uint64_t uid_lo;            /* AccountUid.uid[0] */
    uint64_t uid_hi;            /* AccountUid.uid[1] */
    uint64_t desired_lang_code; /* Console system language code from setGetSystemLanguage() */
    uint32_t virtual_save_mb;   /* Virtual save quota advertised via IApplicationFunctions */
    uint32_t virtual_cache_mb;  /* Virtual cache quota advertised via IApplicationFunctions */
} VesperStandinOpts;

/* Persistent KaiVesper experimental options (sdmc:/vesper/options.cfg) */
typedef struct {
    bool standin_enabled;
    bool sd_saves_enabled;
    bool standin_debug;
} VesperOptions;

void vesper_options_load(VesperOptions* out);
bool vesper_options_save(const VesperOptions* cfg);

/* Returns true if `prof` has a 64-bit exefs/main eligible for Stand-in injection. */
bool vesper_profile_can_use_standin(const VesperProfile* prof, bool is_switch1);

/* Atomically hot-swaps `prof` into sdmc:/kaihen/contents/<HOST_FOLDER_ID>/ + exefs_patches
 * (zero-copy rename() on microSD, auto-injects Stand-in when enabled, auto-generates *.stub).
 * If `out_standin_injected` is non-NULL, reports whether Stand-in subsdk was injected. */
bool vesper_kaihen_lfs_activate(uint64_t host_tid, const VesperProfile* prof,
                                const VesperStandinOpts* standin_opts,
                                bool* out_was_swap, bool* out_standin_injected,
                                char* err_buf, size_t err_len);

/* Restores staged game files from sdmc:/kaihen/contents/<HOST_FOLDER_ID>/ back to their original
 * folder and removes KaiVesper-managed stubs and exefs_patches. */
bool vesper_kaihen_lfs_deactivate(uint64_t host_tid, char* err_buf, size_t err_len);

/* Deactivates all KaiVesper-staged games of a given generation (SW1 01... or SW2 04...). */
bool vesper_kaihen_lfs_deactivate_gen(bool is_switch1, char* err_buf, size_t err_len);

/* kaiHEN 20261201+ configuration (sdmc:/kaihen/config/kaihen.ini) */
typedef struct {
    bool layeredfs_enabled;
    bool attach_enabled;
    char override_key[16];  /* R, ZR, L, ZL, PLUS, MINUS, etc. */
} VesperKaihenIni;

void vesper_kaihen_ini_load(VesperKaihenIni* out);
bool vesper_kaihen_ini_save(const VesperKaihenIni* cfg);
