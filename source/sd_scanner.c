/* SPDX-License-Identifier: GPL-2.0-only */
#include "sd_scanner.h"
#include "kaihen_lfs.h"
#include "pchtxt.h"
#include "tiny_jpeg.h"

#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define SD_ROOT_MOUNT "sdmc:/ns2jb-modloader"
#define SD_ROOT_REL   "/ns2jb-modloader"
#define SD_MAX_DEPTH  32

static bool is_title_id(const char* s) {
    if (!s || strlen(s) != 16) return false;
    if (s[0] != '0' || (s[1] != '1' && s[1] != '4')) return false;
    for (int i = 0; i < 16; i++) {
        if (!isxdigit((unsigned char)s[i])) return false;
    }
    return true;
}

static bool ends_with_ci(const char* str, const char* suffix) {
    size_t sl = strlen(str), fl = strlen(suffix);
    if (fl > sl) return false;
    for (size_t i = 0; i < fl; i++) {
        if (tolower((unsigned char)str[sl - fl + i]) != tolower((unsigned char)suffix[i])) return false;
    }
    return true;
}

static bool str_eq_ci(const char* a, const char* b) {
    while (*a && *b) {
        if (tolower((unsigned char)*a++) != tolower((unsigned char)*b++)) return false;
    }
    return *a == '\0' && *b == '\0';
}

static bool is_ignored(const char* name) {
    return !name || name[0] == '.' ||
           strcmp(name, ".gitkeep") == 0 ||
           strcmp(name, ".DS_Store") == 0 ||
           strcmp(name, "Thumbs.db") == 0;
}

static bool file_has_magic4(const char* path, const char* expected) {
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    uint8_t magic[4] = {0};
    bool ok = (fread(magic, 1, 4, f) == 4 && memcmp(magic, expected, 4) == 0);
    fclose(f);
    return ok;
}

static bool file_has_nso_magic(const char* path) {
    return file_has_magic4(path, "NSO0");
}

static bool dir_has_any_entry(const char* path) {
    DIR* d = opendir(path);
    if (!d) return false;
    struct dirent* ent;
    bool found = false;
    while ((ent = readdir(d)) != NULL) {
        if (strcmp(ent->d_name, ".") != 0 && strcmp(ent->d_name, "..") != 0) {
            found = true;
            break;
        }
    }
    closedir(d);
    return found;
}

static int cmp_profiles(const void* a, const void* b) {
    const VesperProfile* pa = (const VesperProfile*)a;
    const VesperProfile* pb = (const VesperProfile*)b;
    const unsigned char* sa = (const unsigned char*)(pa->display_name[0] ? pa->display_name : pa->name);
    const unsigned char* sb = (const unsigned char*)(pb->display_name[0] ? pb->display_name : pb->name);
    while (*sa && *sb) {
        int ca = tolower(*sa++);
        int cb = tolower(*sb++);
        if (ca != cb) return ca - cb;
    }
    return tolower(*sa) - tolower(*sb);
}

static void sanitize_ascii_line(const char* src, char* dst, size_t dst_len) {
    size_t out = 0;
    const unsigned char* p = (const unsigned char*)src;
    while (*p && out + 1 < dst_len) {
        if (*p >= 32 && *p <= 126) {
            dst[out++] = (char)*p++;
        } else if (p[0] == 0xC2 && (p[1] == 0xAE || p[1] == 0xA9)) {
            p += 2;
        } else if (p[0] == 0xE2 && p[1] == 0x84 && p[2] == 0xA2) {
            p += 3;
        } else if (p[0] == 0xE2 && p[1] == 0x80 && (p[2] == 0x99 || p[2] == 0x98)) {
            dst[out++] = '\'';
            p += 3;
        } else if (p[0] == 0xE2 && p[1] == 0x80 && (p[2] == 0x93 || p[2] == 0x94)) {
            dst[out++] = '-';
            p += 3;
        } else if (p[0] == 0xC3 && p[1] >= 0x80 && p[1] <= 0xBF) {
            static const char LATIN1[65] =
                "AAAAAAECEEEEIIIIDNOOOOOxOUUUUYPs"
                "aaaaaaeceeeeiiiionooooo/ouuuuypy";
            dst[out++] = LATIN1[p[1] - 0x80];
            p += 2;
        } else if ((*p & 0xE0) == 0xC0 && p[1]) {
            p += 2;
        } else if ((*p & 0xF0) == 0xE0 && p[1] && p[2]) {
            p += 3;
        } else if ((*p & 0xF8) == 0xF0 && p[1] && p[2] && p[3]) {
            p += 4;
        } else {
            p++;
        }
    }
    while (out > 0 && dst[out - 1] == ' ') out--;
    dst[out] = '\0';
}

static void parse_vesper_info(VesperProfile* prof, const char* info_path) {
    FILE* f = fopen(info_path, "r");
    if (!f) return;
    prof->has_vesper_info = true;
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        size_t n = strlen(line);
        while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r' || line[n - 1] == ' ')) line[--n] = '\0';
        char* eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        const char* k = line;
        const char* v = eq + 1;
        if (!v[0]) continue;
        if (strcmp(k, "title") == 0) {
            char clean[VESPER_MAX_NAME];
            sanitize_ascii_line(v, clean, sizeof(clean));
            if (clean[0]) snprintf(prof->display_name, sizeof(prof->display_name), "%s", clean);
        } else if (strcmp(k, "version") == 0) {
            sanitize_ascii_line(v, prof->version, sizeof(prof->version));
        } else if (strcmp(k, "title_id") == 0) {
            prof->game_tid = strtoull(v, NULL, 16);
            if (((prof->game_tid >> 56) == 0x04ULL) && ((prof->game_tid & 0xFFFULL) != 0)) {
                prof->is_s2e_game = true;
            }
        } else if (strcmp(k, "is_s2e") == 0) {
            if (atoi(v) != 0) prof->is_s2e_game = true;
        } else if (strcmp(k, "save_mb") == 0) {
            prof->req_save_mb = (uint32_t)strtoul(v, NULL, 10);
        } else if (strcmp(k, "cache_mb") == 0) {
            prof->req_cache_mb = (uint32_t)strtoul(v, NULL, 10);
        } else if (strcmp(k, "bcat_mb") == 0) {
            prof->req_bcat_mb = (uint32_t)strtoul(v, NULL, 10);
        } else if (strcmp(k, "sys_res_mb") == 0) {
            prof->req_sys_res_mb = (uint32_t)strtoul(v, NULL, 10);
        } else if (strcmp(k, "rem_mem_mb") == 0) {
            prof->req_rem_mem_mb = (uint32_t)strtoul(v, NULL, 10);
        } else if (strcmp(k, "ldn") == 0) {
            prof->req_ldn = (atoi(v) != 0);
        } else if (strcmp(k, "nfc") == 0) {
            prof->req_nfc = (atoi(v) != 0);
        } else if (strcmp(k, "device_save") == 0) {
            prof->req_device_save = (atoi(v) != 0);
        } else if (strcmp(k, "aoc_count") == 0) {
            uint8_t ac = (uint8_t)strtoul(v, NULL, 10);
            if (ac > prof->aoc_count) prof->aoc_count = ac;
        } else if (strcmp(k, "sac_special") == 0) {
            sanitize_ascii_line(v, prof->sac_special, sizeof(prof->sac_special));
        }
    }
    fclose(f);
}

static int host_sort_rank(const VesperHost* h) {
    if (h->is_switch1) return 2;
    if (h->is_s2e)     return 1;
    return 0;
}

static int cmp_hosts(const void* a, const void* b) {
    const VesperHost* ha = (const VesperHost*)a;
    const VesperHost* hb = (const VesperHost*)b;
    int ra = host_sort_rank(ha);
    int rb = host_sort_rank(hb);
    if (ra != rb) return ra - rb;
    return strcmp(ha->title_id_str, hb->title_id_str);
}

static int cmp_exefs(const void* a, const void* b) {
    const VesperExefsFile* ea = (const VesperExefsFile*)a;
    const VesperExefsFile* eb = (const VesperExefsFile*)b;
    return strcmp(ea->name, eb->name);
}

static void scan_exefs_dir(VesperProfile* prof, const char* mount_dir, const char* rel_dir) {
    DIR* d = opendir(mount_dir);
    if (!d) return;
    struct dirent* ent;
    while ((ent = readdir(d)) != NULL && prof->exefs_file_count < VESPER_MAX_EXEFS_FILES) {
        if (is_ignored(ent->d_name)) continue;
        /* NEVER replace Host's signed main.npdm — keep Host's Program ID & ACID policy intact! */
        if (str_eq_ci(ent->d_name, "main.npdm")) continue;

        char full[VESPER_MAX_PATH];
        snprintf(full, sizeof(full), "%s/%s", mount_dir, ent->d_name);
        struct stat st;
        if (stat(full, &st) != 0 || !S_ISREG(st.st_mode)) continue;

        /* Optional 128-byte unsigned META header (meta.bin) for automatic SystemResourceSize / Stack merge */
        if (str_eq_ci(ent->d_name, "meta.bin")) {
            if (st.st_size >= 0x80 && file_has_magic4(full, "META")) {
                VesperExefsFile* ef = &prof->exefs_files[prof->exefs_file_count++];
                snprintf(ef->name, sizeof(ef->name), "__meta.bin");
                snprintf(ef->sd_path, sizeof(ef->sd_path), "%s/%s", rel_dir, ent->d_name);
                ef->size = (uint64_t)st.st_size;
                prof->has_meta_bin = true;
            }
            continue;
        }

        if (st.st_size < 0x100) continue;
        if (!file_has_nso_magic(full)) continue;

        VesperExefsFile* ef = &prof->exefs_files[prof->exefs_file_count++];
        snprintf(ef->name, sizeof(ef->name), "%s", ent->d_name);
        snprintf(ef->sd_path, sizeof(ef->sd_path), "%s/%s", rel_dir, ent->d_name);
        ef->size = (uint64_t)st.st_size;
        prof->exefs_dir_size += ef->size;
    }
    closedir(d);
    if (prof->exefs_file_count > 1) {
        qsort(prof->exefs_files, prof->exefs_file_count, sizeof(VesperExefsFile), cmp_exefs);
    }
    prof->has_exefs_dir = (prof->exefs_file_count > 0);
}

static void convert_pchtxt_tree(const char* mount_dir, int depth) {
    DIR* d = opendir(mount_dir);
    if (!d) return;
    struct dirent* ent;
    while ((ent = readdir(d)) != NULL) {
        if (is_ignored(ent->d_name)) continue;
        char full[VESPER_MAX_PATH];
        snprintf(full, sizeof(full), "%s/%s", mount_dir, ent->d_name);
        struct stat st;
        if (stat(full, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            if (depth < 2) convert_pchtxt_tree(full, depth + 1);
        } else if (S_ISREG(st.st_mode) && ends_with_ci(ent->d_name, ".pchtxt")) {
            if (depth == 0) {
                /* Loose exefs_patches/MyMod.pchtxt -> exefs_patches/MyMod/<nsobid>.ips32
                 * so multiple .pchtxt mods for the same Build ID never overwrite each other! */
                size_t nl = strlen(ent->d_name);
                size_t stem_len = (nl > 7) ? (nl - 7) : nl;
                char sub_dir[VESPER_MAX_PATH];
                snprintf(sub_dir, sizeof(sub_dir), "%s/%.*s", mount_dir, (int)stem_len, ent->d_name);
                vesper_pchtxt_convert_to_ips32(full, sub_dir, NULL, 0);
            } else {
                /* Already inside a mod subfolder (e.g. exefs_patches/60fps/1.6.0.pchtxt) -> output right there */
                vesper_pchtxt_convert_to_ips32(full, mount_dir, NULL, 0);
            }
        }
    }
    closedir(d);
}

static void scan_patches_dir(VesperProfile* prof, const char* mount_dir, const char* rel_dir, const char* prefix, int depth) {
    if (depth >= SD_MAX_DEPTH) return;
    DIR* d = opendir(mount_dir);
    if (!d) return;
    struct dirent* ent;
    while ((ent = readdir(d)) != NULL && prof->patch_count < VESPER_MAX_PATCHES) {
        if (is_ignored(ent->d_name)) continue;
        char full[VESPER_MAX_PATH];
        int fn = snprintf(full, sizeof(full), "%s/%s", mount_dir, ent->d_name);
        if (fn <= 0 || (size_t)fn >= sizeof(full)) continue;
        struct stat st;
        if (stat(full, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            char sub_rel[VESPER_MAX_PATH];
            char sub_pre[VESPER_MAX_NAME];
            int rn = snprintf(sub_rel, sizeof(sub_rel), "%s/%s", rel_dir, ent->d_name);
            int pn = snprintf(sub_pre, sizeof(sub_pre), "%s/%s", prefix, ent->d_name);
            if (rn > 0 && (size_t)rn < sizeof(sub_rel) && pn > 0 && (size_t)pn < sizeof(sub_pre)) {
                scan_patches_dir(prof, full, sub_rel, sub_pre, depth + 1);
            }
        } else if (S_ISREG(st.st_mode)) {
            bool is_en = ends_with_ci(ent->d_name, ".ips") || ends_with_ci(ent->d_name, ".ips32");
            bool is_dis = ends_with_ci(ent->d_name, ".ips.disabled") || ends_with_ci(ent->d_name, ".ips32.disabled");
            if (is_en || is_dis) {
                VesperPatchFile* pf = &prof->patches[prof->patch_count++];
                snprintf(pf->name, sizeof(pf->name), "%s/%s", prefix, ent->d_name);
                snprintf(pf->sd_path, sizeof(pf->sd_path), "%s/%s", rel_dir, ent->d_name);
                snprintf(pf->mount_path, sizeof(pf->mount_path), "%s", full);
                pf->size = (uint64_t)st.st_size;
                pf->enabled = is_en;
                if (is_en) prof->enabled_patch_count++;
            }
        }
    }
    closedir(d);
}

static bool scan_profile_dir(VesperProfile* prof, const char* name, const char* mount_dir, const char* rel_dir,
                             const VesperLfsStagedCache* staged_cache) {
    memset(prof, 0, sizeof(*prof));
    snprintf(prof->name, sizeof(prof->name), "%s", name);
    snprintf(prof->display_name, sizeof(prof->display_name), "%s", name);
    snprintf(prof->dir_path, sizeof(prof->dir_path), "%s", rel_dir);
    snprintf(prof->dir_mount, sizeof(prof->dir_mount), "%s", mount_dir);

    char p[VESPER_MAX_PATH];
    struct stat st;

    /* If currently staged into sdmc:/kaihen/contents/<TID>/ by KaiVesper (kaiHEN 20261128+ mode),
     * scan its payload files from the staged location so the profile stays visible & marked ACTIVE! */
    char payload_mount[VESPER_MAX_PATH];
    if (vesper_kaihen_lfs_lookup_staged(staged_cache, mount_dir, payload_mount, sizeof(payload_mount), prof->kaihen_lfs_host_tid)) {
        prof->kaihen_lfs_active = true;
    } else {
        prof->kaihen_lfs_active = false;
        prof->kaihen_lfs_host_tid[0] = '\0';
        snprintf(payload_mount, sizeof(payload_mount), "%s", mount_dir);
    }

    snprintf(p, sizeof(p), "%s/exefs.nsp", payload_mount);
    if (stat(p, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0) {
        prof->has_exefs_nsp = true;
        prof->exefs_nsp_size = (uint64_t)st.st_size;
        snprintf(prof->exefs_nsp_path, sizeof(prof->exefs_nsp_path), "%s/exefs.nsp", rel_dir);
    }

    char exefs_mount[VESPER_MAX_PATH], exefs_rel[VESPER_MAX_PATH];
    snprintf(exefs_mount, sizeof(exefs_mount), "%s/exefs", payload_mount);
    snprintf(exefs_rel, sizeof(exefs_rel), "%s/exefs", rel_dir);
    if (stat(exefs_mount, &st) == 0 && S_ISDIR(st.st_mode)) {
        scan_exefs_dir(prof, exefs_mount, exefs_rel);
    }

    snprintf(p, sizeof(p), "%s/romfs.bin", payload_mount);
    if (stat(p, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0) {
        prof->has_romfs_bin = true;
        prof->romfs_is_split = false;
        prof->romfs_bin_size = (uint64_t)st.st_size;
        snprintf(prof->romfs_bin_path, sizeof(prof->romfs_bin_path), "%s/romfs.bin", rel_dir);
    } else if (stat(p, &st) == 0 && S_ISDIR(st.st_mode)) {
        /* kaiHEN 20261201+ FAT32 split romfs.bin/ folder containing parts 00, 01, ... up to 63 */
        uint64_t total_sz = 0;
        int parts = 0;
        for (int idx = 0; idx < 64; idx++) {
            char part_p[VESPER_MAX_PATH + 8];
            snprintf(part_p, sizeof(part_p), "%s/%02d", p, idx);
            struct stat pst;
            if (stat(part_p, &pst) == 0 && S_ISREG(pst.st_mode) && pst.st_size > 0) {
                total_sz += (uint64_t)pst.st_size;
                parts++;
            } else {
                break;
            }
        }
        if (parts > 0 && total_sz > 0) {
            prof->has_romfs_bin = true;
            prof->romfs_is_split = true;
            prof->romfs_bin_size = total_sz;
            snprintf(prof->romfs_bin_path, sizeof(prof->romfs_bin_path), "%s/romfs.bin", rel_dir);
        }
    }

    char romfs_mount[VESPER_MAX_PATH], romfs_rel[VESPER_MAX_PATH];
    snprintf(romfs_mount, sizeof(romfs_mount), "%s/romfs", payload_mount);
    snprintf(romfs_rel, sizeof(romfs_rel), "%s/romfs", rel_dir);
    if (stat(romfs_mount, &st) == 0 && S_ISDIR(st.st_mode) && dir_has_any_entry(romfs_mount)) {
        prof->has_romfs_dir = true;
        snprintf(prof->romfs_dir_mount, sizeof(prof->romfs_dir_mount), "%s", romfs_mount);
        snprintf(prof->romfs_dir_rel, sizeof(prof->romfs_dir_rel), "%s", romfs_rel);
    }

    /* Scan for optional AOC / Upgrade Pack images (aoc_XXX.romfs.bin) & S2E program0 (romfs_p0.bin) */
    {
        DIR* pd = opendir(payload_mount);
        if (pd) {
            struct dirent* pe;
            while ((pe = readdir(pd)) != NULL) {
                if (is_ignored(pe->d_name)) continue;
                if (str_eq_ci(pe->d_name, "romfs_p0.bin")) {
                    prof->has_p0_romfs = true;
                } else if (strncmp(pe->d_name, "aoc_", 4) == 0 && ends_with_ci(pe->d_name, ".romfs.bin")) {
                    if (prof->aoc_count < 64) prof->aoc_count++;
                }
            }
            closedir(pd);
        }
    }

    char patch_mount[VESPER_MAX_PATH], patch_rel[VESPER_MAX_PATH];
    snprintf(patch_mount, sizeof(patch_mount), "%s/exefs_patches", mount_dir);
    snprintf(patch_rel, sizeof(patch_rel), "%s/exefs_patches", rel_dir);
    convert_pchtxt_tree(patch_mount, 0);
    scan_patches_dir(prof, patch_mount, patch_rel, "exefs_patches", 0);

    prof->ok = prof->has_exefs_nsp || prof->has_exefs_dir ||
               prof->has_romfs_bin || prof->has_romfs_dir ||
               prof->patch_count > 0;
    if (prof->ok) {
        snprintf(p, sizeof(p), "%s/vesper.info", mount_dir);
        parse_vesper_info(prof, p);
        snprintf(p, sizeof(p), "%s/icon.jpg", mount_dir);
        prof->icon_rgba = vesper_jpeg_load_file_thumb(p, VESPER_ICON_SZ, VESPER_ICON_SZ);
    }
    return prof->ok;
}

static VesperHost* find_or_add_host(VesperCatalog* out, const char* tid_str, bool is_switch1, bool is_s2e) {
    char low[17] = {0};
    if (tid_str && is_title_id(tid_str)) {
        for (int i = 0; i < 16; i++) low[i] = (char)tolower((unsigned char)tid_str[i]);
        low[16] = '\0';
    }
    for (size_t i = 0; i < out->host_count; i++) {
        if (out->hosts[i].is_switch1 == is_switch1 && out->hosts[i].is_s2e == is_s2e &&
            strcmp(out->hosts[i].title_id_str, low) == 0) {
            return &out->hosts[i];
        }
    }
    if (out->host_count >= VESPER_MAX_HOSTS) return NULL;
    VesperHost* h = &out->hosts[out->host_count++];
    memset(h, 0, sizeof(*h));
    memcpy(h->title_id_str, low, 17);
    h->title_id = low[0] ? strtoull(low, NULL, 16) : 0;
    h->is_switch1 = is_switch1;
    h->is_s2e = is_s2e;
    return h;
}

static void scan_universal_folder(VesperCatalog* out, const char* sub,
                                  const char* sw1_host_tid, const char* sw2_host_tid, const char* s2e_host_tid,
                                  bool is_sw1, bool force_s2e,
                                  const VesperLfsStagedCache* staged_cache) {
    char mount_dir[VESPER_MAX_PATH], rel_dir[VESPER_MAX_PATH];
    snprintf(mount_dir, sizeof(mount_dir), "%s/%s", SD_ROOT_MOUNT, sub);
    snprintf(rel_dir, sizeof(rel_dir), "%s/%s", SD_ROOT_REL, sub);

    DIR* d = opendir(mount_dir);
    if (!d) return;

    VesperProfile* tmp_prof = (VesperProfile*)calloc(1, sizeof(VesperProfile));
    if (!tmp_prof) { closedir(d); return; }

    struct dirent* ent;
    while ((ent = readdir(d)) != NULL) {
        if (is_ignored(ent->d_name)) continue;
        char pm[VESPER_MAX_PATH], pr[VESPER_MAX_PATH];
        snprintf(pm, sizeof(pm), "%s/%s", mount_dir, ent->d_name);
        snprintf(pr, sizeof(pr), "%s/%s", rel_dir, ent->d_name);
        struct stat st;
        if (stat(pm, &st) != 0 || !S_ISDIR(st.st_mode)) continue;

        if (!scan_profile_dir(tmp_prof, ent->d_name, pm, pr, staged_cache)) continue;
        if (force_s2e) tmp_prof->is_s2e_game = true;

        VesperHost* host = NULL;
        if (is_sw1) {
            host = find_or_add_host(out, sw1_host_tid, true, false);
        } else if (tmp_prof->is_s2e_game) {
            host = find_or_add_host(out, s2e_host_tid, false, true);
        } else {
            host = find_or_add_host(out, sw2_host_tid, false, false);
        }

        if (!host || host->profile_count >= VESPER_MAX_PROFILES) {
            free(tmp_prof->icon_rgba);
            tmp_prof->icon_rgba = NULL;
            continue;
        }
        host->profiles[host->profile_count++] = *tmp_prof;
        tmp_prof->icon_rgba = NULL;
    }
    free(tmp_prof);
    closedir(d);
}

void vesper_catalog_free(VesperCatalog* cat) {
    if (!cat) return;
    for (size_t hi = 0; hi < cat->host_count && hi < VESPER_MAX_HOSTS; hi++) {
        for (size_t pi = 0; pi < cat->hosts[hi].profile_count && pi < VESPER_MAX_PROFILES; pi++) {
            free(cat->hosts[hi].profiles[pi].icon_rgba);
            cat->hosts[hi].profiles[pi].icon_rgba = NULL;
        }
    }
}

int vesper_scan_sd(VesperCatalog* out, const char* sw1_host_tid, const char* sw2_host_tid, const char* s2e_host_tid) {
    vesper_catalog_free(out);
    memset(out, 0, sizeof(*out));
    VesperLfsStagedCache staged_cache;
    vesper_kaihen_lfs_load_staged_cache(&staged_cache);
    char contents_dir[VESPER_MAX_PATH];
    snprintf(contents_dir, sizeof(contents_dir), "%s/contents", SD_ROOT_MOUNT);

    DIR* cd = opendir(contents_dir);
    if (cd) {
        struct dirent* ent;
        while ((ent = readdir(cd)) != NULL && out->host_count < VESPER_MAX_HOSTS) {
            if (!is_title_id(ent->d_name)) continue;

            char host_mount[VESPER_MAX_PATH], host_rel[VESPER_MAX_PATH];
            snprintf(host_mount, sizeof(host_mount), "%s/%s", contents_dir, ent->d_name);
            snprintf(host_rel, sizeof(host_rel), "%s/contents/%s", SD_ROOT_REL, ent->d_name);

            struct stat st;
            if (stat(host_mount, &st) != 0 || !S_ISDIR(st.st_mode)) continue;

            VesperHost* host = &out->hosts[out->host_count];
            memset(host, 0, sizeof(*host));
            for (int i = 0; i < 16; i++) host->title_id_str[i] = (char)tolower((unsigned char)ent->d_name[i]);
            host->title_id_str[16] = '\0';
            host->title_id = strtoull(host->title_id_str, NULL, 16);
            host->is_switch1 = (host->title_id_str[0] == '0' && host->title_id_str[1] == '1');
            host->is_s2e = (!host->is_switch1 && s2e_host_tid && s2e_host_tid[0] &&
                            strcasecmp(host->title_id_str, s2e_host_tid) == 0);

            /* Scan games/<profile>/ folders */
            char games_mount[VESPER_MAX_PATH], games_rel[VESPER_MAX_PATH];
            snprintf(games_mount, sizeof(games_mount), "%s/games", host_mount);
            snprintf(games_rel, sizeof(games_rel), "%s/games", host_rel);
            DIR* gd = opendir(games_mount);
            if (gd) {
                struct dirent* gent;
                while ((gent = readdir(gd)) != NULL && host->profile_count < VESPER_MAX_PROFILES) {
                    if (is_ignored(gent->d_name)) continue;
                    char pm[VESPER_MAX_PATH], pr[VESPER_MAX_PATH];
                    snprintf(pm, sizeof(pm), "%s/%s", games_mount, gent->d_name);
                    snprintf(pr, sizeof(pr), "%s/%s", games_rel, gent->d_name);
                    struct stat pst;
                    if (stat(pm, &pst) != 0 || !S_ISDIR(pst.st_mode)) continue;
                    if (scan_profile_dir(&host->profiles[host->profile_count], gent->d_name, pm, pr, &staged_cache)) {
                        host->profile_count++;
                    }
                }
                closedir(gd);
            }

            /* Also check direct files at contents/<TID>/ (recover real name from .vesper_active if present) */
            if (host->profile_count < VESPER_MAX_PROFILES) {
                char direct_name[VESPER_MAX_NAME] = "Root Profile";
                char marker[VESPER_MAX_PATH];
                snprintf(marker, sizeof(marker), "%s/.vesper_active", host_mount);
                FILE* mf = fopen(marker, "r");
                if (mf) {
                    char line[VESPER_MAX_NAME] = {0};
                    if (fgets(line, sizeof(line), mf)) {
                        size_t n = strlen(line);
                        while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r' || line[n - 1] == ' ')) line[--n] = '\0';
                        if (line[0] && strcmp(line, ".") != 0 && strcmp(line, "..") != 0 &&
                            strchr(line, '/') == NULL && strchr(line, '\\') == NULL) {
                            snprintf(direct_name, sizeof(direct_name), "%s", line);
                        }
                    }
                    fclose(mf);
                }
                if (scan_profile_dir(&host->profiles[host->profile_count], direct_name, host_mount, host_rel, &staged_cache)) {
                    host->profile_count++;
                }
            }

            if (host->profile_count > 0) {
                qsort(host->profiles, host->profile_count, sizeof(VesperProfile), cmp_profiles);
                out->host_count++;
            }
        }
        closedir(cd);
    }

    /* Also scan universal drop-in folders into dedicated SW2, S2E, and SW1 sections */
    scan_universal_folder(out, "sw1", sw1_host_tid, sw2_host_tid, s2e_host_tid, true,  false, &staged_cache);
    scan_universal_folder(out, "sw2", sw1_host_tid, sw2_host_tid, s2e_host_tid, false, false, &staged_cache);
    scan_universal_folder(out, "s2e", sw1_host_tid, sw2_host_tid, s2e_host_tid, false, true,  &staged_cache);

    for (size_t hi = 0; hi < out->host_count; hi++) {
        if (out->hosts[hi].profile_count > 1) {
            qsort(out->hosts[hi].profiles, out->hosts[hi].profile_count, sizeof(VesperProfile), cmp_profiles);
        }
    }
    if (out->host_count > 1) {
        qsort(out->hosts, out->host_count, sizeof(VesperHost), cmp_hosts);
    }
    return 0;
}

bool vesper_toggle_patch(VesperProfile* prof, size_t patch_idx, char* err_buf, size_t err_len) {
    if (!prof || patch_idx >= prof->patch_count) {
        if (err_buf && err_len) snprintf(err_buf, err_len, "Invalid patch index.");
        return false;
    }
    VesperPatchFile* pf = &prof->patches[patch_idx];
    char new_mount[VESPER_MAX_PATH];
    char new_sd[VESPER_MAX_PATH];
    char new_name[VESPER_MAX_NAME];

    if (pf->enabled) {
        snprintf(new_mount, sizeof(new_mount), "%s.disabled", pf->mount_path);
        snprintf(new_sd, sizeof(new_sd), "%s.disabled", pf->sd_path);
        snprintf(new_name, sizeof(new_name), "%s.disabled", pf->name);
    } else {
        const size_t suf = 9; /* strlen(".disabled") */
        size_t ml = strlen(pf->mount_path);
        size_t sl = strlen(pf->sd_path);
        size_t nl = strlen(pf->name);
        if (ml <= suf || !ends_with_ci(pf->mount_path, ".disabled")) {
            if (err_buf && err_len) snprintf(err_buf, err_len, "Unexpected disabled patch filename.");
            return false;
        }
        snprintf(new_mount, sizeof(new_mount), "%.*s", (int)(ml - suf), pf->mount_path);
        snprintf(new_sd, sizeof(new_sd), "%.*s", (int)(sl > suf ? sl - suf : sl), pf->sd_path);
        snprintf(new_name, sizeof(new_name), "%.*s", (int)(nl > suf ? nl - suf : nl), pf->name);
    }

    if (rename(pf->mount_path, new_mount) != 0) {
        if (err_buf && err_len) snprintf(err_buf, err_len, "rename() failed on microSD.");
        return false;
    }

    snprintf(pf->mount_path, sizeof(pf->mount_path), "%s", new_mount);
    snprintf(pf->sd_path, sizeof(pf->sd_path), "%s", new_sd);
    snprintf(pf->name, sizeof(pf->name), "%s", new_name);
    pf->enabled = !pf->enabled;

    size_t en = 0;
    for (size_t i = 0; i < prof->patch_count; i++) {
        if (prof->patches[i].enabled) en++;
    }
    prof->enabled_patch_count = en;
    return true;
}

void vesper_fmt_size(uint64_t bytes, char* buf, size_t buf_len) {
    if (bytes >= (1024ULL * 1024ULL * 1024ULL)) {
        snprintf(buf, buf_len, "%.2f GB", (double)bytes / (1024.0 * 1024.0 * 1024.0));
    } else if (bytes >= (1024ULL * 1024ULL)) {
        snprintf(buf, buf_len, "%.1f MB", (double)bytes / (1024.0 * 1024.0));
    } else if (bytes >= 1024ULL) {
        snprintf(buf, buf_len, "%.1f KB", (double)bytes / 1024.0);
    } else {
        snprintf(buf, buf_len, "%llu B", (unsigned long long)bytes);
    }
}
