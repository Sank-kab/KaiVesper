/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define VESPER_MAX_HOSTS       16
#define VESPER_MAX_PROFILES    32
#define VESPER_MAX_PATCHES     16
#define VESPER_MAX_EXEFS_FILES 16
#define VESPER_MAX_PATH        256
#define VESPER_MAX_NAME        96

typedef struct {
    char name[VESPER_MAX_NAME];       /* e.g. exefs_patches/<BUILD_ID>.ips32 */
    char sd_path[VESPER_MAX_PATH];    /* e.g. /ns2jb-modloader/.../exefs_patches/<ID>.ips32 */
    char mount_path[VESPER_MAX_PATH]; /* e.g. sdmc:/ns2jb-modloader/.../exefs_patches/<ID>.ips32 */
    uint64_t size;
    bool enabled;                     /* false when file ends with .disabled */
} VesperPatchFile;

typedef struct {
    char name[64];                    /* e.g. rtld, main, subsdk0, sdk */
    char sd_path[VESPER_MAX_PATH];    /* e.g. /ns2jb-modloader/contents/<TID>/games/<P>/exefs/main */
    uint64_t size;
} VesperExefsFile;

typedef struct {
    char name[VESPER_MAX_NAME];          /* profile folder name or "(direct)" */
    char display_name[VESPER_MAX_NAME];  /* clean display title from vesper.info, fallback to name */
    char version[24];                    /* optional display version from vesper.info */
    char dir_path[VESPER_MAX_PATH];      /* /ns2jb-modloader/contents/<TID>/games/<P> */
    char dir_mount[VESPER_MAX_PATH];     /* sdmc:/ns2jb-modloader/contents/<TID>/games/<P> */

    bool has_exefs_nsp;
    char exefs_nsp_path[VESPER_MAX_PATH];
    uint64_t exefs_nsp_size;

    bool has_exefs_dir;
    VesperExefsFile exefs_files[VESPER_MAX_EXEFS_FILES];
    size_t exefs_file_count;
    uint64_t exefs_dir_size;
    bool has_meta_bin;

    bool has_romfs_bin;
    bool romfs_is_split;                 /* true when romfs.bin is a FAT32 split folder (00, 01, ...) */
    char romfs_bin_path[VESPER_MAX_PATH];
    uint64_t romfs_bin_size;

    bool has_romfs_dir;
    char romfs_dir_mount[VESPER_MAX_PATH]; /* sdmc:/.../romfs */
    char romfs_dir_rel[VESPER_MAX_PATH];   /* /ns2jb-modloader/.../romfs */

    VesperPatchFile patches[VESPER_MAX_PATCHES];
    size_t patch_count;
    size_t enabled_patch_count;

    /* Optional metadata & Host compatibility info from vesper.info + icon.jpg */
    uint32_t* icon_rgba;                 /* heap-allocated VESPER_ICON_SZ^2 RGBA8888, or NULL */
    bool has_vesper_info;
    uint64_t game_tid;
    uint32_t req_save_mb;
    uint32_t req_cache_mb;
    uint32_t req_bcat_mb;
    uint32_t req_sys_res_mb;
    uint32_t req_rem_mem_mb;
    bool req_ldn;
    bool req_nfc;
    bool req_device_save;
    bool is_s2e_game;                    /* true for Switch 2 Edition (0400...001) titles needing an S2E Host */
    uint8_t aoc_count;
    bool has_p0_romfs;
    char sac_special[96];

    bool kaihen_lfs_active;              /* true when currently staged in sdmc:/kaihen/contents/<TID>/ */
    char kaihen_lfs_host_tid[17];        /* 16-hex lowercase Host folder ID where currently staged */
    bool ok;
} VesperProfile;

typedef struct {
    char title_id_str[17];            /* 16-hex lowercase (01... = SW1, 04... = SW2/S2E, or "" if Host unset) */
    uint64_t title_id;
    bool is_switch1;
    bool is_s2e;                      /* true for Switch 2 Edition section (bound to S2E Host) */
    VesperProfile profiles[VESPER_MAX_PROFILES];
    size_t profile_count;
} VesperHost;

typedef struct {
    VesperHost hosts[VESPER_MAX_HOSTS];
    size_t host_count;
} VesperCatalog;

/* Scans sdmc:/ns2jb-modloader/contents/<HOST_TITLE_ID>/games/<PROFILE>/
 * plus universal sdmc:/ns2jb-modloader/sw1/, sw2/, and s2e/ bound to selected hosts. */
int vesper_scan_sd(VesperCatalog* out, const char* sw1_host_tid, const char* sw2_host_tid, const char* s2e_host_tid);

/* Frees any heap-allocated icon thumbnails owned by the catalog. */
void vesper_catalog_free(VesperCatalog* cat);

/* Toggles an IPS/IPS32 patch ON <-> OFF on microSD by renaming (.ips32 <-> .ips32.disabled). */
bool vesper_toggle_patch(VesperProfile* prof, size_t patch_idx, char* err_buf, size_t err_len);

/* Formats a byte count into a human-readable string like "15.6 GB" or "4.2 MB". */
void vesper_fmt_size(uint64_t bytes, char* buf, size_t buf_len);
