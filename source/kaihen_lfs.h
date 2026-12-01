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

/* Checks if ANY game is currently staged by KaiVesper inside sdmc:/kaihen/contents/. */
bool vesper_kaihen_lfs_has_any_active(char* out_name, size_t out_name_len);

/* Atomically hot-swaps `prof` into sdmc:/kaihen/contents/<HOST_FOLDER_ID>/ + exefs_patches
 * (zero-copy rename() on microSD, auto-generates *.stub for unused Host subsdk modules). */
bool vesper_kaihen_lfs_activate(uint64_t host_tid, const VesperProfile* prof,
                                bool* out_was_swap, char* err_buf, size_t err_len);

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
