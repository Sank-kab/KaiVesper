/* SPDX-License-Identifier: GPL-2.0-only */
/* Native kaiHEN 20261128+ Built-in LayeredFS Backend (Zero-Copy Atomic Rename Hot-Swap) */
#include "kaihen_lfs.h"
#include "standin_data.h"
#include "../standin/standin_abi.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define KAIHEN_LFS_STATUS   "sdmc:/kaihen/layeredfs/status.txt"
#define KAIHEN_LFS_DISABLED "sdmc:/kaihen/layeredfs/disabled"
#define KAIHEN_CONTENTS     "sdmc:/kaihen/contents"
#define KAIHEN_PATCHES_ROOT "sdmc:/kaihen/exefs_patches"
#define VESPER_CFG_DIR      "sdmc:/vesper"
#define VESPER_OPT_PATH     "sdmc:/vesper/options.cfg"
#define VESPER_STANDIN_OVR  "sdmc:/vesper/standin.nso"
#define VESPER_SD_SAVES_REL "/vesper/sd_saves"
#define VESPER_SD_SAVES_MNT "sdmc:/vesper/sd_saves"
#define VESPER_FS_MAX_DEPTH 32

static bool path_exists(const char* p) {
    struct stat st;
    return stat(p, &st) == 0;
}

static bool dir_exists(const char* p) {
    struct stat st;
    return stat(p, &st) == 0 && S_ISDIR(st.st_mode);
}

static void mkdir_p(const char* path) {
    if (!path || !path[0]) return;
    char tmp[320];
    int n = snprintf(tmp, sizeof(tmp), "%s", path);
    if (n <= 0 || (size_t)n >= sizeof(tmp)) return;
    char* start = strstr(tmp, ":/");
    char* p = start ? (start + 2) : (tmp + 1);
    while (*p == '/') p++;
    for (; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            if (!dir_exists(tmp)) mkdir(tmp, 0777);
            *p = '/';
        }
    }
    if (!dir_exists(tmp)) mkdir(tmp, 0777);
}

static void rm_rf_small_depth(const char* path, int depth) {
    if (!path || !path[0] || depth >= VESPER_FS_MAX_DEPTH) return;
    struct stat st;
    if (stat(path, &st) != 0) return;
    if (!S_ISDIR(st.st_mode)) {
        unlink(path);
        return;
    }
    DIR* d = opendir(path);
    if (d) {
        struct dirent* ent;
        while ((ent = readdir(d)) != NULL) {
            if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
            char sub[384];
            int n = snprintf(sub, sizeof(sub), "%s/%s", path, ent->d_name);
            if (n <= 0 || (size_t)n >= sizeof(sub)) continue;
            rm_rf_small_depth(sub, depth + 1);
        }
        closedir(d);
    }
    rmdir(path);
}

static void rm_rf_small(const char* path) {
    rm_rf_small_depth(path, 0);
}

static bool copy_small_file(const char* src, const char* dst) {
    FILE* in = fopen(src, "rb");
    if (!in) return false;
    FILE* out = fopen(dst, "wb");
    if (!out) { fclose(in); return false; }
    uint8_t buf[4096];
    size_t n;
    bool ok = true;
    while ((n = fread(buf, 1, sizeof(buf), in)) > 0) {
        if (fwrite(buf, 1, n, out) != n) { ok = false; break; }
    }
    fclose(in);
    fclose(out);
    return ok;
}

static bool str_contains_ci(const char* hay, const char* needle) {
    size_t nlen = strlen(needle);
    if (nlen == 0) return true;
    for (const char* p = hay; *p; p++) {
        size_t i = 0;
        while (i < nlen && p[i] && tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) i++;
        if (i == nlen) return true;
    }
    return false;
}

void vesper_kaihen_lfs_probe(bool* out_lfs, bool* out_meta_merge, bool* out_direct_romfs) {
    if (out_lfs) *out_lfs = false;
    if (out_meta_merge) *out_meta_merge = false;
    if (out_direct_romfs) *out_direct_romfs = false;
    if (path_exists(KAIHEN_LFS_DISABLED)) return;
    FILE* f = fopen(KAIHEN_LFS_STATUS, "r");
    if (!f) return;
    char buf[1024];
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = '\0';
    bool lfs = str_contains_ci(buf, "LayeredFS: on");
    if (out_lfs) *out_lfs = lfs;
    if (lfs) {
        if (out_meta_merge) *out_meta_merge = str_contains_ci(buf, "MetaMerge: on");
        if (out_direct_romfs) *out_direct_romfs = str_contains_ci(buf, "DirectRomfs: on");
    }
}

bool vesper_kaihen_lfs_available(void) {
    bool lfs = false;
    vesper_kaihen_lfs_probe(&lfs, NULL, NULL);
    return lfs;
}

void vesper_kaihen_lfs_folder_id(uint64_t tid, char out_id[17]) {
    uint64_t masked = tid & ~0xFFFULL;
    snprintf(out_id, 17, "%016llx", (unsigned long long)masked);
}

static void cfg_path_for(const char* folder_id, char* out, size_t out_len) {
    snprintf(out, out_len, "%s/kaihen_lfs_%s.cfg", VESPER_CFG_DIR, folder_id);
}

static bool read_cfg(const char* cfg_file, char* out_src, size_t src_len, char* out_name, size_t name_len) {
    if (out_src && src_len) out_src[0] = '\0';
    if (out_name && name_len) out_name[0] = '\0';
    FILE* f = fopen(cfg_file, "r");
    if (!f) return false;
    char line[320];
    while (fgets(line, sizeof(line), f)) {
        size_t n = strlen(line);
        while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = '\0';
        if (strncmp(line, "src_dir=", 8) == 0 && out_src && src_len) {
            snprintf(out_src, src_len, "%s", line + 8);
        } else if (strncmp(line, "name=", 5) == 0 && out_name && name_len) {
            snprintf(out_name, name_len, "%s", line + 5);
        }
    }
    fclose(f);
    return (out_src && out_src[0] != '\0');
}

static bool ends_with_ci_local(const char* s, const char* suf) {
    size_t sl = strlen(s), fl = strlen(suf);
    if (fl > sl) return false;
    for (size_t i = 0; i < fl; i++) {
        if (tolower((unsigned char)s[sl - fl + i]) != tolower((unsigned char)suf[i])) return false;
    }
    return true;
}

static bool is_valid_modloader_src_dir(const char* p) {
    static const char PREFIX[] = "sdmc:/ns2jb-modloader/";
    if (!p || strncmp(p, PREFIX, sizeof(PREFIX) - 1) != 0) return false;
    const char* rest = p + (sizeof(PREFIX) - 1);
    if (!rest[0]) return false;
    const char* seg = rest;
    while (*seg) {
        const char* sl = strchr(seg, '/');
        size_t len = sl ? (size_t)(sl - seg) : strlen(seg);
        if ((len == 2 && seg[0] == '.' && seg[1] == '.') ||
            (len == 1 && seg[0] == '.')) {
            return false;
        }
        if (!sl) break;
        seg = sl + 1;
    }
    return true;
}

static bool has_any_staged_payload(const char* content_dir) {
    static const char* ITEMS[] = {"exefs", "exefs.nsp", "romfs.bin", "romfs", "romfs_p0.bin"};
    for (size_t i = 0; i < sizeof(ITEMS) / sizeof(ITEMS[0]); i++) {
        char p[340];
        int n = snprintf(p, sizeof(p), "%s/%s", content_dir, ITEMS[i]);
        if (n > 0 && (size_t)n < sizeof(p) && path_exists(p)) return true;
    }
    DIR* d = opendir(content_dir);
    if (d) {
        struct dirent* ent;
        bool found_aoc = false;
        while ((ent = readdir(d)) != NULL) {
            if (strncmp(ent->d_name, "aoc_", 4) == 0 && ends_with_ci_local(ent->d_name, ".romfs.bin")) {
                found_aoc = true;
                break;
            }
        }
        closedir(d);
        if (found_aoc) return true;
    }
    return false;
}

static bool exefs_is_64bit_eligible(const char* exefs_dir, bool is_switch1) {
    char main_p[340];
    snprintf(main_p, sizeof(main_p), "%s/main", exefs_dir);
    if (!path_exists(main_p)) return false;

    /* Switch 2 (04...) games are always 64-bit; only guard Switch 1 (01...) against 32-bit ARM32.
     * Note: synthetic meta.bin files have MainThreadPriority (0x0E) == 0, whereas real NPDMs never do. */
    if (is_switch1) {
        char meta_p[340];
        snprintf(meta_p, sizeof(meta_p), "%s/meta.bin", exefs_dir);
        FILE* mf = fopen(meta_p, "rb");
        if (mf) {
            uint8_t hdr[16] = {0};
            size_t got = fread(hdr, 1, sizeof(hdr), mf);
            fclose(mf);
            if (got >= 16 && memcmp(hdr, "META", 4) == 0 && (hdr[0x0C] & 1) == 0 && hdr[0x0E] != 0) {
                return false;
            }
        }
    }
    return true;
}

bool vesper_profile_can_use_standin(const VesperProfile* prof, bool is_switch1) {
    if (!prof || !prof->has_exefs_dir) return false;
    char base[VESPER_MAX_PATH];
    if (prof->kaihen_lfs_active && prof->kaihen_lfs_host_tid[0]) {
        snprintf(base, sizeof(base), "%s/%s/exefs", KAIHEN_CONTENTS, prof->kaihen_lfs_host_tid);
    } else {
        snprintf(base, sizeof(base), "%s/exefs", prof->dir_mount);
    }
    return exefs_is_64bit_eligible(base, is_switch1);
}

static uint8_t* find_blob_magic(uint8_t* buf, size_t len, const char* magic, size_t mlen) {
    if (!buf || len < mlen) return NULL;
    for (size_t i = 0; i + mlen <= len; i++) {
        if (buf[i] == (uint8_t)magic[0] && memcmp(buf + i, magic, mlen) == 0) {
            return buf + i;
        }
    }
    return NULL;
}

static void sanitize_save_slug(const char* src, char* dst, size_t dst_len) {
    if (!dst || dst_len == 0) return;
    size_t out = 0;
    if (src) {
        for (const unsigned char* p = (const unsigned char*)src; *p && out + 1 < dst_len; p++) {
            if (isalnum(*p) || *p == '_' || *p == '-' || *p == '.') {
                dst[out++] = (char)*p;
            } else if (*p == ' ' && out > 0 && dst[out - 1] != '_') {
                dst[out++] = '_';
            }
        }
    }
    dst[out] = '\0';
    if (out == 0 || strcmp(dst, ".") == 0 || strcmp(dst, "..") == 0) {
        snprintf(dst, dst_len, "game");
    }
}

/* Injects the embedded Service Stand-in NSO (+ optional SD Direct Saves + AOC/S2E) into the
 * first free subsdk0..subsdk9 slot. Writes the chosen slot name into `out_slot` (e.g. "subsdk2"). */
static bool inject_standin_module(const char* fid, uint64_t host_tid,
                                  const char* content_dir, const char* exefs_dir,
                                  const VesperProfile* prof, const VesperStandinOpts* opts,
                                  char out_slot[16]) {
    out_slot[0] = '\0';
    bool is_sw1 = ((host_tid >> 56) == 0x01ULL);
    if (!opts || !opts->enable_standin) return false;
    if (!exefs_is_64bit_eligible(exefs_dir, is_sw1)) return false;

    /* Find first free contiguous subsdk0..subsdk9 slot */
    int free_idx = -1;
    for (int k = 0; k < 10; k++) {
        char mod_p[340];
        snprintf(mod_p, sizeof(mod_p), "%s/subsdk%d", exefs_dir, k);
        if (!path_exists(mod_p)) {
            free_idx = k;
            break;
        }
    }
    if (free_idx < 0) return false;

    /* Remove any stale .stub for the chosen slot */
    char stub_p[340];
    snprintf(stub_p, sizeof(stub_p), "%s/subsdk%d.stub", exefs_dir, free_idx);
    unlink(stub_p);

    /* Load standin NSO (prefer optional sdmc:/vesper/standin.nso override, else embedded binary) */
    uint8_t* buf = NULL;
    size_t sz = 0;
    FILE* ovr = fopen(VESPER_STANDIN_OVR, "rb");
    if (ovr) {
        fseek(ovr, 0, SEEK_END);
        long flen = ftell(ovr);
        fseek(ovr, 0, SEEK_SET);
        if (flen >= 0x200 && flen <= 512 * 1024) {
            buf = (uint8_t*)malloc((size_t)flen);
            if (buf && fread(buf, 1, (size_t)flen, ovr) == (size_t)flen && memcmp(buf, "NSO0", 4) == 0) {
                sz = (size_t)flen;
            } else {
                free(buf);
                buf = NULL;
            }
        }
        fclose(ovr);
    }
    if (!buf) {
        sz = VESPER_STANDIN_NSO_SIZE;
        buf = (uint8_t*)malloc(sz);
        if (!buf) return false;
        memcpy(buf, VESPER_STANDIN_NSO, sz);
    }

    /* Patch NX2STANDIN-SAV1 when SD Direct Saves is enabled */
    if (opts->enable_sd_saves) {
        uint8_t* sav_p = find_blob_magic(buf, sz, "NX2STANDIN-SAV1", 16);
        if (sav_p && (size_t)(sav_p - buf) + sizeof(StandinSaveBlob) <= sz) {
            StandinSaveBlob blob;
            memcpy(&blob, sav_p, sizeof(blob));
            char slug[80];
            sanitize_save_slug(prof ? prof->name : "game", slug, sizeof(slug));
            memset(blob.dir, 0, sizeof(blob.dir));
            snprintf(blob.dir, sizeof(blob.dir), "%s/%s", VESPER_SD_SAVES_REL, slug);
            /* 0 matches own saves regardless of whether the Host is native 0400..., SW1 0100..., or S2E (0100->0400) */
            blob.title = 0;
            memcpy(sav_p, &blob, sizeof(blob));

            /* Pre-create save folder on microSD so it is immediately ready */
            char mnt_save[320];
            snprintf(mnt_save, sizeof(mnt_save), "%s/%s", VESPER_SD_SAVES_MNT, slug);
            mkdir_p(mnt_save);
        }
    }

    /* Patch NX2STANDIN-AOC1 when any aoc_*.romfs.bin or romfs_p0.bin is present */
    if (opts->enable_aoc) {
        uint8_t* aoc_p = find_blob_magic(buf, sz, "NX2STANDIN-AOC1", 16);
        if (aoc_p && (size_t)(aoc_p - buf) + sizeof(StandinAocBlob) <= sz) {
            StandinAocBlob blob;
            memcpy(&blob, aoc_p, sizeof(blob));
            blob.active = 0;
            blob.count = 0;
            memset(blob.entries, 0, sizeof(blob.entries));
            memset(blob.p0_romfs, 0, sizeof(blob.p0_romfs));

            DIR* d = opendir(content_dir);
            if (d) {
                struct dirent* ent;
                while ((ent = readdir(d)) != NULL) {
                    if (ent->d_name[0] == '.') continue;
                    if (strcasecmp(ent->d_name, "romfs_p0.bin") == 0) {
                        snprintf(blob.p0_romfs, sizeof(blob.p0_romfs),
                                 "/kaihen/contents/%s/%s", fid, ent->d_name);
                    } else if (strncmp(ent->d_name, "aoc_", 4) == 0 &&
                               ends_with_ci_local(ent->d_name, ".romfs.bin") &&
                               blob.count < STANDIN_AOC_MAX) {
                        uint32_t idx = (uint32_t)strtoul(ent->d_name + 4, NULL, 16);
                        if (idx > 0 && idx <= 0xFFF) {
                            blob.entries[blob.count].index = idx;
                            snprintf(blob.entries[blob.count].path, sizeof(blob.entries[blob.count].path),
                                     "/kaihen/contents/%s/%s", fid, ent->d_name);
                            blob.count++;
                        }
                    }
                }
                closedir(d);
            }
            /* ALWAYS activate AOC virtualization when enabled (even with count==0) so
             * the Host title's own DLCs / Upgrade Packs never leak into the target game! */
            blob.active = 1;
            memcpy(aoc_p, &blob, sizeof(blob));
        }
    }

    /* Patch NX2STANDIN-HST1 with Host/Target profile for weak-Host virtualization */
    {
        uint8_t* hst_p = find_blob_magic(buf, sz, "NX2STANDIN-HST1", 16);
        if (hst_p && (size_t)(hst_p - buf) + sizeof(StandinHostBlob) <= sz) {
            StandinHostBlob blob;
            memcpy(&blob, hst_p, sizeof(blob));
            blob.active = 1u;
            uint32_t flags = STANDIN_HST_FLAG_HEN_SM;
            if (opts->has_uid && (opts->uid_lo != 0 || opts->uid_hi != 0)) flags |= STANDIN_HST_FLAG_HAS_UID;
            if (opts->host_manual_logo) flags |= STANDIN_HST_FLAG_AUTO_LOGO;
            if (opts->desired_lang_code != 0) flags |= STANDIN_HST_FLAG_SPOOF_LANG;
            if (opts->host_no_vidcap) flags |= STANDIN_HST_FLAG_NO_VIDCAP;
            if (opts->enable_sd_saves) flags |= STANDIN_HST_FLAG_VIRT_NACP;
            blob.flags = flags;
            blob.host_tid = opts->host_app_tid ? opts->host_app_tid : host_tid;
            blob.target_tid = opts->target_tid;
            blob.uid_lo = opts->uid_lo;
            blob.uid_hi = opts->uid_hi;
            blob.desired_lang_code = opts->desired_lang_code;
            blob.virtual_save_mb = opts->virtual_save_mb ? opts->virtual_save_mb : 64u;
            blob.virtual_cache_mb = opts->virtual_cache_mb ? opts->virtual_cache_mb : 64u;
            memcpy(hst_p, &blob, sizeof(blob));
        }
    }

    /* Patch NX2STANDIN-DBG1 for optional runtime diagnostic logging (sdmc:/vesper/standin.log) */
    {
        uint8_t* dbg_p = find_blob_magic(buf, sz, "NX2STANDIN-DBG1", 16);
        if (dbg_p && (size_t)(dbg_p - buf) + sizeof(StandinDebugBlob) <= sz) {
            StandinDebugBlob blob;
            memcpy(&blob, dbg_p, sizeof(blob));
            blob.debug_log = opts->enable_debug_log ? 1u : 0u;
            memset(blob.log_path, 0, sizeof(blob.log_path));
            snprintf(blob.log_path, sizeof(blob.log_path), "/vesper/standin.log");
            memcpy(dbg_p, &blob, sizeof(blob));
        }
    }

    char dst_p[340];
    snprintf(dst_p, sizeof(dst_p), "%s/subsdk%d", exefs_dir, free_idx);
    FILE* out = fopen(dst_p, "wb");
    bool ok = false;
    if (out) {
        ok = (fwrite(buf, 1, sz, out) == sz);
        fclose(out);
        if (!ok) unlink(dst_p);
    }
    free(buf);

    if (ok) {
        snprintf(out_slot, 16, "subsdk%d", free_idx);
    }
    return ok;
}

void vesper_kaihen_lfs_load_staged_cache(VesperLfsStagedCache* cache) {
    if (!cache) return;
    memset(cache, 0, sizeof(*cache));
    DIR* d = opendir(VESPER_CFG_DIR);
    if (!d) return;
    struct dirent* ent;
    while ((ent = readdir(d)) != NULL && cache->count < VESPER_MAX_STAGED_ENTRIES) {
        if (strncmp(ent->d_name, "kaihen_lfs_", 11) != 0) continue;
        size_t nl = strlen(ent->d_name);
        if (nl != 11 + 16 + 4 || strcmp(ent->d_name + 11 + 16, ".cfg") != 0) continue;
        char full[320];
        snprintf(full, sizeof(full), "%s/%s", VESPER_CFG_DIR, ent->d_name);
        char src[VESPER_MAX_PATH] = {0};
        if (!read_cfg(full, src, sizeof(src), NULL, 0)) continue;

        char tid[17];
        memcpy(tid, ent->d_name + 11, 16);
        tid[16] = '\0';
        for (int k = 0; k < 16; k++) tid[k] = (char)tolower((unsigned char)tid[k]);
        char content_dir[VESPER_MAX_PATH];
        snprintf(content_dir, sizeof(content_dir), "%s/%s", KAIHEN_CONTENTS, tid);
        if (!has_any_staged_payload(content_dir)) {
            /* Stale/orphaned cfg (files already moved back or removed) — auto-clean! */
            unlink(full);
            continue;
        }
        VesperLfsStagedEntry* e = &cache->entries[cache->count++];
        memcpy(e->host_tid, tid, 17);
        snprintf(e->src_dir, sizeof(e->src_dir), "%s", src);
        snprintf(e->content_dir, sizeof(e->content_dir), "%s", content_dir);
    }
    closedir(d);
}

bool vesper_kaihen_lfs_lookup_staged(const VesperLfsStagedCache* cache,
                                     const char* src_mount_dir,
                                     char* out_staged_dir, size_t out_len,
                                     char out_host_tid[17]) {
    if (out_host_tid) out_host_tid[0] = '\0';
    if (!cache || !src_mount_dir || !src_mount_dir[0]) return false;
    for (size_t i = 0; i < cache->count; i++) {
        if (strcmp(cache->entries[i].src_dir, src_mount_dir) == 0) {
            if (out_staged_dir && out_len) {
                snprintf(out_staged_dir, out_len, "%s", cache->entries[i].content_dir);
            }
            if (out_host_tid) {
                memcpy(out_host_tid, cache->entries[i].host_tid, 17);
            }
            return true;
        }
    }
    return false;
}

bool vesper_kaihen_lfs_find_staged(const char* src_mount_dir, char* out_staged_dir, size_t out_len, char out_host_tid[17]) {
    VesperLfsStagedCache cache;
    vesper_kaihen_lfs_load_staged_cache(&cache);
    return vesper_kaihen_lfs_lookup_staged(&cache, src_mount_dir, out_staged_dir, out_len, out_host_tid);
}

bool vesper_kaihen_lfs_has_any_active(char* out_name, size_t out_name_len) {
    if (out_name && out_name_len) out_name[0] = '\0';
    DIR* d = opendir(VESPER_CFG_DIR);
    if (!d) return false;
    struct dirent* ent;
    bool found = false;
    while ((ent = readdir(d)) != NULL) {
        if (strncmp(ent->d_name, "kaihen_lfs_", 11) != 0) continue;
        size_t nl = strlen(ent->d_name);
        if (nl != 11 + 16 + 4 || strcmp(ent->d_name + 11 + 16, ".cfg") != 0) continue;
        char full[320];
        snprintf(full, sizeof(full), "%s/%s", VESPER_CFG_DIR, ent->d_name);
        char src[VESPER_MAX_PATH] = {0}, name[VESPER_MAX_NAME] = {0};
        if (read_cfg(full, src, sizeof(src), name, sizeof(name))) {
            char tid[17];
            memcpy(tid, ent->d_name + 11, 16);
            tid[16] = '\0';
            for (int k = 0; k < 16; k++) tid[k] = (char)tolower((unsigned char)tid[k]);
            char content_dir[320];
            snprintf(content_dir, sizeof(content_dir), "%s/%s", KAIHEN_CONTENTS, tid);
            if (!has_any_staged_payload(content_dir)) {
                unlink(full);
                continue;
            }
            if (out_name && out_name_len) snprintf(out_name, out_name_len, "%s", name);
            found = true;
            break;
        }
    }
    closedir(d);
    return found;
}

static void clean_vesper_kaihen_patches(const char* folder_id) {
    char prefix[40];
    snprintf(prefix, sizeof(prefix), "vesper_%s", folder_id);
    size_t plen = strlen(prefix);
    DIR* d = opendir(KAIHEN_PATCHES_ROOT);
    if (!d) return;
    struct dirent* ent;
    while ((ent = readdir(d)) != NULL) {
        if (strncmp(ent->d_name, prefix, plen) == 0) {
            char full[360];
            snprintf(full, sizeof(full), "%s/%s", KAIHEN_PATCHES_ROOT, ent->d_name);
            rm_rf_small(full);
        }
    }
    closedir(d);
}

static void sync_vesper_kaihen_patches(const char* folder_id, const VesperProfile* prof) {
    clean_vesper_kaihen_patches(folder_id);
    if (!prof || prof->enabled_patch_count == 0) return;
    mkdir_p(KAIHEN_PATCHES_ROOT);
    size_t idx = 0;
    for (size_t i = 0; i < prof->patch_count; i++) {
        const VesperPatchFile* pf = &prof->patches[i];
        if (!pf->enabled) continue;
        const char* base = strrchr(pf->mount_path, '/');
        base = base ? (base + 1) : pf->mount_path;
        char pdir[320], dst[384];
        snprintf(pdir, sizeof(pdir), "%s/vesper_%s_%zu", KAIHEN_PATCHES_ROOT, folder_id, idx++);
        mkdir_p(pdir);
        snprintf(dst, sizeof(dst), "%s/%s", pdir, base);
        copy_small_file(pf->mount_path, dst);
    }
}

/* Strictly matches ^subsdk[0-9](\.stub)?$ so a tampered .vesper_stubs file can never delete arbitrary files. */
static bool is_valid_stub_entry(const char* s) {
    if (!s) return false;
    if (strncmp(s, "subsdk", 6) != 0) return false;
    if (s[6] < '0' || s[6] > '9') return false;
    if (s[7] == '\0') return true;
    return strcmp(s + 7, ".stub") == 0;
}

static void remove_generated_stubs(const char* folder_id, const char* exefs_dir) {
    /* Clean both new location (sdmc:/vesper/kaihen_lfs_<TID>.stubs) and legacy exefs/.vesper_stubs */
    char list_paths[2][340];
    snprintf(list_paths[0], sizeof(list_paths[0]), "%s/kaihen_lfs_%s.stubs", VESPER_CFG_DIR, folder_id);
    snprintf(list_paths[1], sizeof(list_paths[1]), "%s/.vesper_stubs", exefs_dir);
    for (int p = 0; p < 2; p++) {
        FILE* f = fopen(list_paths[p], "r");
        if (!f) continue;
        char line[96];
        while (fgets(line, sizeof(line), f)) {
            size_t n = strlen(line);
            while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = '\0';
            if (!is_valid_stub_entry(line)) continue;
            char sp[360];
            int sn = snprintf(sp, sizeof(sp), "%s/%s", exefs_dir, line);
            if (sn > 0 && (size_t)sn < sizeof(sp)) unlink(sp);
        }
        fclose(f);
        unlink(list_paths[p]);
    }
}

static void create_missing_stubs(const char* folder_id, const char* exefs_dir, const char* injected_mod) {
    char main_p[320];
    snprintf(main_p, sizeof(main_p), "%s/main", exefs_dir);
    if (!path_exists(main_p)) return; /* Only stub Host subsdk* when replacing main */

    /* Never stub rtld/sdk: only hide unused Host subsdk0..subsdk9 so Host extra modules don't collide */
    static const char* STD_MODS[] = {
        "subsdk0", "subsdk1", "subsdk2", "subsdk3", "subsdk4",
        "subsdk5", "subsdk6", "subsdk7", "subsdk8", "subsdk9"
    };
    char list_path[340];
    snprintf(list_path, sizeof(list_path), "%s/kaihen_lfs_%s.stubs", VESPER_CFG_DIR, folder_id);
    FILE* lf = fopen(list_path, "w");
    if (lf && injected_mod && injected_mod[0]) {
        /* Record injected Stand-in module so deactivate deletes it cleanly! */
        fprintf(lf, "%s\n", injected_mod);
    }
    for (size_t i = 0; i < sizeof(STD_MODS) / sizeof(STD_MODS[0]); i++) {
        char mod_p[320], stub_p[320];
        snprintf(mod_p, sizeof(mod_p), "%s/%s", exefs_dir, STD_MODS[i]);
        snprintf(stub_p, sizeof(stub_p), "%s/%s.stub", exefs_dir, STD_MODS[i]);
        if (!path_exists(mod_p) && !path_exists(stub_p)) {
            FILE* sf = fopen(stub_p, "wb");
            if (sf) {
                fclose(sf);
                if (lf) fprintf(lf, "%s.stub\n", STD_MODS[i]);
            }
        }
    }
    if (lf) fclose(lf);
}

static bool move_path_safe_depth(const char* src, const char* dst, bool overwrite_ok,
                                 int depth, char* err_buf, size_t err_len) {
    if (depth >= VESPER_FS_MAX_DEPTH) {
        if (err_buf && err_len) snprintf(err_buf, err_len, "Directory nesting too deep.");
        return false;
    }
    if (!path_exists(src)) return true;
    if (!path_exists(dst)) {
        if (rename(src, dst) == 0) return true;
        if (err_buf && err_len) snprintf(err_buf, err_len, "rename failed: %s", strerror(errno));
        return false;
    }

    /* Destination already exists: merge directories cleanly or overwrite when restoring */
    bool src_is_dir = dir_exists(src);
    bool dst_is_dir = dir_exists(dst);
    if (src_is_dir && dst_is_dir) {
        /* Try quick rmdir if dst is empty (e.g. leftover from interrupted run) */
        if (rmdir(dst) == 0 && rename(src, dst) == 0) return true;

        DIR* d = opendir(src);
        if (!d) {
            if (err_buf && err_len) snprintf(err_buf, err_len, "opendir(%s) failed", src);
            return false;
        }
        struct dirent* ent;
        bool ok = true;
        while ((ent = readdir(d)) != NULL) {
            if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
            char cs[384], cd[384];
            int sn = snprintf(cs, sizeof(cs), "%s/%s", src, ent->d_name);
            int dn = snprintf(cd, sizeof(cd), "%s/%s", dst, ent->d_name);
            if (sn <= 0 || (size_t)sn >= sizeof(cs) || dn <= 0 || (size_t)dn >= sizeof(cd)) {
                if (err_buf && err_len) snprintf(err_buf, err_len, "Path too long moving %s", ent->d_name);
                ok = false;
                break;
            }
            if (overwrite_ok && ends_with_ci_local(ent->d_name, ".stub")) {
                unlink(cs);
                continue;
            }
            if (path_exists(cd)) {
                if (dir_exists(cs) && dir_exists(cd)) {
                    if (!move_path_safe_depth(cs, cd, overwrite_ok, depth + 1, err_buf, err_len)) { ok = false; break; }
                    continue;
                }
                if (overwrite_ok) {
                    rm_rf_small(cd);
                } else {
                    if (err_buf && err_len) snprintf(err_buf, err_len, "Target already exists: %s", cd);
                    ok = false;
                    break;
                }
            }
            if (rename(cs, cd) != 0) {
                if (err_buf && err_len) snprintf(err_buf, err_len, "rename(%s) failed: %s", ent->d_name, strerror(errno));
                ok = false;
                break;
            }
        }
        closedir(d);
        if (ok) rmdir(src);
        return ok;
    }

    if (overwrite_ok) {
        rm_rf_small(dst);
        if (rename(src, dst) == 0) return true;
        if (err_buf && err_len) snprintf(err_buf, err_len, "rename failed: %s", strerror(errno));
        return false;
    }
    if (err_buf && err_len) snprintf(err_buf, err_len, "Target already exists: %s", dst);
    return false;
}

static bool move_path_safe(const char* src, const char* dst, bool overwrite_ok, char* err_buf, size_t err_len) {
    return move_path_safe_depth(src, dst, overwrite_ok, 0, err_buf, err_len);
}

static bool move_items(const char* src_dir, const char* dst_dir, bool overwrite_ok, char* err_buf, size_t err_len) {
    static const char* ITEMS[] = {"exefs", "exefs.nsp", "romfs.bin", "romfs", "romfs_p0.bin"};
    char moved_names[24][64];
    size_t moved_count = 0;

    for (size_t i = 0; i < sizeof(ITEMS) / sizeof(ITEMS[0]); i++) {
        char s[340], d[340];
        snprintf(s, sizeof(s), "%s/%s", src_dir, ITEMS[i]);
        snprintf(d, sizeof(d), "%s/%s", dst_dir, ITEMS[i]);
        if (!path_exists(s)) continue;
        if (!move_path_safe(s, d, overwrite_ok, err_buf, err_len)) {
            if (!overwrite_ok) {
                for (size_t r = moved_count; r-- > 0; ) {
                    char rs[340], rd[340];
                    snprintf(rs, sizeof(rs), "%s/%s", dst_dir, moved_names[r]);
                    snprintf(rd, sizeof(rd), "%s/%s", src_dir, moved_names[r]);
                    move_path_safe(rs, rd, true, NULL, 0);
                }
            }
            return false;
        }
        if (moved_count < 24) snprintf(moved_names[moved_count++], 64, "%s", ITEMS[i]);
    }
    /* Also move any bundled aoc_*.romfs.bin Upgrade Pack / DLC images */
    DIR* dir = opendir(src_dir);
    if (dir) {
        char aoc_names[16][64];
        size_t aoc_n = 0;
        struct dirent* ent;
        while ((ent = readdir(dir)) != NULL && aoc_n < 16) {
            if (strncmp(ent->d_name, "aoc_", 4) == 0 && ends_with_ci_local(ent->d_name, ".romfs.bin")) {
                snprintf(aoc_names[aoc_n++], 64, "%s", ent->d_name);
            }
        }
        closedir(dir);
        for (size_t i = 0; i < aoc_n; i++) {
            char s[340], d[340];
            snprintf(s, sizeof(s), "%s/%s", src_dir, aoc_names[i]);
            snprintf(d, sizeof(d), "%s/%s", dst_dir, aoc_names[i]);
            if (!move_path_safe(s, d, overwrite_ok, err_buf, err_len)) {
                if (!overwrite_ok) {
                    for (size_t r = moved_count; r-- > 0; ) {
                        char rs[340], rd[340];
                        snprintf(rs, sizeof(rs), "%s/%s", dst_dir, moved_names[r]);
                        snprintf(rd, sizeof(rd), "%s/%s", src_dir, moved_names[r]);
                        move_path_safe(rs, rd, true, NULL, 0);
                    }
                }
                return false;
            }
            if (moved_count < 24) snprintf(moved_names[moved_count++], 64, "%s", aoc_names[i]);
        }
    }
    return true;
}

/* Official kaiHEN 20261201+ native full-RomFS replacement flag:
 * An empty romfs.replace beside romfs.bin tells stock kaiHEN to replace the whole RomFS
 * directly (<1ms, unlimited files/GB, zero 6 MiB/10s composer limit!) for full-game profiles. */
static void sync_romfs_replace_flag(const char* content_dir, const char* exefs_dir) {
    char romfs_bin_p[340], romfs_dir_p[340], main_p[360], nsp_p[340], replace_p[340];
    snprintf(romfs_bin_p, sizeof(romfs_bin_p), "%s/romfs.bin", content_dir);
    snprintf(romfs_dir_p, sizeof(romfs_dir_p), "%s/romfs", content_dir);
    snprintf(main_p, sizeof(main_p), "%s/main", exefs_dir);
    snprintf(nsp_p, sizeof(nsp_p), "%s/exefs.nsp", content_dir);
    snprintf(replace_p, sizeof(replace_p), "%s/romfs.replace", content_dir);
    if (path_exists(romfs_bin_p) && !dir_exists(romfs_dir_p) && (path_exists(main_p) || path_exists(nsp_p))) {
        FILE* rf = fopen(replace_p, "wb");
        if (rf) fclose(rf);
    } else {
        unlink(replace_p);
    }
}

bool vesper_kaihen_lfs_deactivate(uint64_t host_tid, char* err_buf, size_t err_len) {
    char fid[17];
    vesper_kaihen_lfs_folder_id(host_tid, fid);
    clean_vesper_kaihen_patches(fid);

    char cfg[320], src_dir[VESPER_MAX_PATH] = {0};
    cfg_path_for(fid, cfg, sizeof(cfg));
    if (!read_cfg(cfg, src_dir, sizeof(src_dir), NULL, 0)) {
        return true; /* nothing staged by KaiVesper for this Host */
    }
    if (!is_valid_modloader_src_dir(src_dir)) {
        if (err_buf && err_len) snprintf(err_buf, err_len, "Refused unsafe src_dir in kaihen_lfs cfg.");
        return false;
    }

    char content_dir[320], exefs_dir[340], replace_flag[340];
    snprintf(content_dir, sizeof(content_dir), "%s/%s", KAIHEN_CONTENTS, fid);
    snprintf(exefs_dir, sizeof(exefs_dir), "%s/exefs", content_dir);
    snprintf(replace_flag, sizeof(replace_flag), "%s/romfs.replace", content_dir);
    unlink(replace_flag);
    remove_generated_stubs(fid, exefs_dir);

    mkdir_p(src_dir);
    if (!move_items(content_dir, src_dir, true, err_buf, err_len)) {
        return false;
    }
    unlink(cfg);
    return true;
}

bool vesper_kaihen_lfs_deactivate_gen(bool is_switch1, char* err_buf, size_t err_len) {
    DIR* d = opendir(VESPER_CFG_DIR);
    if (!d) return true;
    uint64_t tids[16];
    size_t count = 0;
    struct dirent* ent;
    while ((ent = readdir(d)) != NULL && count < 16) {
        if (strncmp(ent->d_name, "kaihen_lfs_", 11) != 0) continue;
        size_t nl = strlen(ent->d_name);
        if (nl != 11 + 16 + 4 || strcmp(ent->d_name + 11 + 16, ".cfg") != 0) continue;
        bool ent_sw1 = (ent->d_name[11] == '0' && ent->d_name[12] == '1');
        if (ent_sw1 != is_switch1) continue;
        char tid_s[17];
        memcpy(tid_s, ent->d_name + 11, 16);
        tid_s[16] = '\0';
        tids[count++] = strtoull(tid_s, NULL, 16);
    }
    closedir(d);

    for (size_t i = 0; i < count; i++) {
        if (!vesper_kaihen_lfs_deactivate(tids[i], err_buf, err_len)) return false;
    }
    return true;
}

bool vesper_kaihen_lfs_activate(uint64_t host_tid, const VesperProfile* prof,
                                const VesperStandinOpts* standin_opts,
                                bool* out_was_swap, bool* out_standin_injected,
                                char* err_buf, size_t err_len) {
    if (out_was_swap) *out_was_swap = false;
    if (out_standin_injected) *out_standin_injected = false;
    if (!prof || host_tid == 0 || !is_valid_modloader_src_dir(prof->dir_mount)) {
        if (err_buf && err_len) snprintf(err_buf, err_len, "Invalid host or profile path.");
        return false;
    }

    char fid[17];
    vesper_kaihen_lfs_folder_id(host_tid, fid);
    bool is_sw1 = (fid[0] == '0' && fid[1] == '1');
    char cfg[320], prev_src[VESPER_MAX_PATH] = {0};
    cfg_path_for(fid, cfg, sizeof(cfg));

    char content_dir[320], exefs_dir[340];
    snprintf(content_dir, sizeof(content_dir), "%s/%s", KAIHEN_CONTENTS, fid);
    snprintf(exefs_dir, sizeof(exefs_dir), "%s/exefs", content_dir);

    if (read_cfg(cfg, prev_src, sizeof(prev_src), NULL, 0) && strcmp(prev_src, prof->dir_mount) == 0) {
        /* Already staged on this exact Host — resync Stand-in, romfs.replace & IPS patches in place */
        if (dir_exists(exefs_dir)) {
            remove_generated_stubs(fid, exefs_dir);
            char slot[16] = {0};
            bool inj = inject_standin_module(fid, host_tid, content_dir, exefs_dir, prof, standin_opts, slot);
            if (out_standin_injected) *out_standin_injected = inj;
            create_missing_stubs(fid, exefs_dir, slot);
        }
        sync_romfs_replace_flag(content_dir, exefs_dir);
        sync_vesper_kaihen_patches(fid, prof);
        if (out_was_swap) *out_was_swap = true;
        return true;
    }

    /* Deactivate ANY previously active game of the same generation (even if staged on another Host!) */
    if (vesper_kaihen_lfs_has_any_active(NULL, 0)) {
        if (!vesper_kaihen_lfs_deactivate_gen(is_sw1, err_buf, err_len)) {
            return false;
        }
        if (out_was_swap) *out_was_swap = true;
    }

    mkdir_p(content_dir);
    mkdir_p(VESPER_CFG_DIR);

    if (!move_items(prof->dir_mount, content_dir, false, err_buf, err_len)) {
        return false;
    }
    if (dir_exists(exefs_dir)) {
        char slot[16] = {0};
        bool inj = inject_standin_module(fid, host_tid, content_dir, exefs_dir, prof, standin_opts, slot);
        if (out_standin_injected) *out_standin_injected = inj;
        create_missing_stubs(fid, exefs_dir, slot);
    }

    sync_romfs_replace_flag(content_dir, exefs_dir);
    sync_vesper_kaihen_patches(fid, prof);

    FILE* f = fopen(cfg, "w");
    bool cfg_ok = false;
    if (f) {
        cfg_ok = (fprintf(f, "src_dir=%s\nname=%s\n", prof->dir_mount, prof->name) > 0) &&
                 (fflush(f) == 0);
        if (fclose(f) != 0) cfg_ok = false;
    }
    if (!cfg_ok) {
        /* Roll back staged payload so no game files are orphaned in /kaihen/contents/<fid>/ */
        unlink(cfg);
        char replace_p[340];
        snprintf(replace_p, sizeof(replace_p), "%s/romfs.replace", content_dir);
        unlink(replace_p);
        remove_generated_stubs(fid, exefs_dir);
        clean_vesper_kaihen_patches(fid);
        move_items(content_dir, prof->dir_mount, true, NULL, 0);
        if (err_buf && err_len) snprintf(err_buf, err_len, "Could not save kaiHEN LFS state file (rolled back).");
        return false;
    }
    return true;
}

#define KAIHEN_INI_DIR  "sdmc:/kaihen/config"
#define KAIHEN_INI_PATH "sdmc:/kaihen/config/kaihen.ini"

static char* trim_ws(char* s) {
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') s++;
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r' || s[n - 1] == '\n')) s[--n] = '\0';
    return s;
}

void vesper_kaihen_ini_load(VesperKaihenIni* out) {
    if (!out) return;
    out->layeredfs_enabled = true;
    out->attach_enabled = false;
    snprintf(out->override_key, sizeof(out->override_key), "R");

    FILE* f = fopen(KAIHEN_INI_PATH, "r");
    if (!f) return;

    char sec[64] = "";
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        /* Strip inline comments starting with ; or # */
        for (char* c = line; *c; c++) {
            if (*c == '#' || (*c == ';' && (c == line || c[-1] == ' ' || c[-1] == '\t'))) {
                *c = '\0';
                break;
            }
        }
        char* t = trim_ws(line);
        if (!t[0]) continue;
        if (t[0] == '[') {
            char* end = strchr(t, ']');
            if (end) {
                *end = '\0';
                snprintf(sec, sizeof(sec), "%s", trim_ws(t + 1));
                for (char* c = sec; *c; c++) *c = (char)tolower((unsigned char)*c);
            }
            continue;
        }
        char* eq = strchr(t, '=');
        if (!eq) continue;
        *eq = '\0';
        char* k = trim_ws(t);
        char* v = trim_ws(eq + 1);
        for (char* c = k; *c; c++) *c = (char)tolower((unsigned char)*c);

        if (strcmp(sec, "layeredfs") == 0 && strcmp(k, "enabled") == 0) {
            out->layeredfs_enabled = !(strcmp(v, "0") == 0 || str_contains_ci(v, "false"));
        } else if (strcmp(sec, "modules") == 0 && strcmp(k, "attach") == 0) {
            out->attach_enabled = (strcmp(v, "1") == 0 || str_contains_ci(v, "true"));
        } else if (strcmp(sec, "hbloader") == 0 && strcmp(k, "override_key") == 0 && v[0]) {
            snprintf(out->override_key, sizeof(out->override_key), "%.15s", v);
            for (char* c = out->override_key; *c; c++) *c = (char)toupper((unsigned char)*c);
        }
    }
    fclose(f);
}

bool vesper_kaihen_ini_save(const VesperKaihenIni* cfg) {
    if (!cfg) return false;
    mkdir_p(KAIHEN_INI_DIR);

    /* Preserve any extra custom sections ([game.*], [log], etc.) from existing kaihen.ini */
    char extra[4096];
    size_t extra_len = 0;
    extra[0] = '\0';
    FILE* in = fopen(KAIHEN_INI_PATH, "r");
    if (in) {
        char sec[64] = "";
        bool keep_sec = false;
        char line[256];
        while (fgets(line, sizeof(line), in)) {
            char copy[256];
            snprintf(copy, sizeof(copy), "%s", line);
            char* t = trim_ws(copy);
            if (t[0] == '[') {
                char* end = strchr(t, ']');
                if (end) {
                    *end = '\0';
                    snprintf(sec, sizeof(sec), "%s", trim_ws(t + 1));
                    for (char* c = sec; *c; c++) *c = (char)tolower((unsigned char)*c);
                    keep_sec = (strcmp(sec, "layeredfs") != 0 &&
                                strcmp(sec, "modules") != 0 &&
                                strcmp(sec, "hbloader") != 0);
                }
            }
            if (keep_sec) {
                size_t l = strlen(line);
                if (extra_len + l + 1 < sizeof(extra)) {
                    memcpy(extra + extra_len, line, l);
                    extra_len += l;
                    extra[extra_len] = '\0';
                }
            }
        }
        fclose(in);
    }

    FILE* out = fopen(KAIHEN_INI_PATH, "w");
    if (!out) return false;
    fprintf(out,
            "; Managed by KaiVesper (changes apply on next kaiHEN start)\n"
            "[layeredfs]\n"
            "enabled = %d\n\n"
            "[hbloader]\n"
            "override_key = %s\n\n"
            "[modules]\n"
            "attach = %d\n",
            cfg->layeredfs_enabled ? 1 : 0,
            cfg->override_key[0] ? cfg->override_key : "R",
            cfg->attach_enabled ? 1 : 0);
    if (extra_len > 0) {
        fprintf(out, "\n%s", extra);
    }
    fclose(out);
    return true;
}

void vesper_options_load(VesperOptions* out) {
    if (!out) return;
    /* Defaults: Stand-in + SD Direct Saves ON, Debug Log OFF (zero overhead) */
    out->standin_enabled = true;
    out->sd_saves_enabled = true;
    out->standin_debug = false;
    FILE* f = fopen(VESPER_OPT_PATH, "r");
    if (!f) return;
    char line[128];
    while (fgets(line, sizeof(line), f)) {
        char* t = trim_ws(line);
        char* eq = strchr(t, '=');
        if (!eq) continue;
        *eq = '\0';
        char* k = trim_ws(t);
        char* v = trim_ws(eq + 1);
        if (strcmp(k, "standin") == 0) {
            out->standin_enabled = (strcmp(v, "1") == 0 || str_contains_ci(v, "true"));
        } else if (strcmp(k, "sd_saves") == 0) {
            out->sd_saves_enabled = (strcmp(v, "1") == 0 || str_contains_ci(v, "true"));
        } else if (strcmp(k, "standin_debug") == 0) {
            out->standin_debug = (strcmp(v, "1") == 0 || str_contains_ci(v, "true"));
        }
    }
    fclose(f);
}

bool vesper_options_save(const VesperOptions* cfg) {
    if (!cfg) return false;
    mkdir_p(VESPER_CFG_DIR);
    FILE* f = fopen(VESPER_OPT_PATH, "w");
    if (!f) return false;
    fprintf(f, "standin=%d\nsd_saves=%d\nstandin_debug=%d\n",
            cfg->standin_enabled ? 1 : 0,
            cfg->sd_saves_enabled ? 1 : 0,
            cfg->standin_debug ? 1 : 0);
    fclose(f);
    return true;
}
