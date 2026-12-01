/* SPDX-License-Identifier: GPL-2.0-only */
/* Native kaiHEN 20261128+ Built-in LayeredFS Backend (Zero-Copy Atomic Rename Hot-Swap) */
#include "kaihen_lfs.h"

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

static bool path_exists(const char* p) {
    struct stat st;
    return stat(p, &st) == 0;
}

static bool dir_exists(const char* p) {
    struct stat st;
    return stat(p, &st) == 0 && S_ISDIR(st.st_mode);
}

static void mkdir_p(const char* path) {
    char tmp[320];
    snprintf(tmp, sizeof(tmp), "%s", path);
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

static void rm_rf_small(const char* path) {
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
            snprintf(sub, sizeof(sub), "%s/%s", path, ent->d_name);
            rm_rf_small(sub);
        }
        closedir(d);
    }
    rmdir(path);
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

static bool has_any_staged_payload(const char* content_dir) {
    static const char* ITEMS[] = {"exefs", "exefs.nsp", "romfs.bin", "romfs"};
    for (size_t i = 0; i < sizeof(ITEMS) / sizeof(ITEMS[0]); i++) {
        char p[340];
        snprintf(p, sizeof(p), "%s/%s", content_dir, ITEMS[i]);
        if (path_exists(p)) return true;
    }
    return false;
}

bool vesper_kaihen_lfs_find_staged(const char* src_mount_dir, char* out_staged_dir, size_t out_len, char out_host_tid[17]) {
    if (out_host_tid) out_host_tid[0] = '\0';
    if (!src_mount_dir || !src_mount_dir[0]) return false;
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
        char src[VESPER_MAX_PATH] = {0};
        if (read_cfg(full, src, sizeof(src), NULL, 0) && strcmp(src, src_mount_dir) == 0) {
            char tid[17];
            memcpy(tid, ent->d_name + 11, 16);
            tid[16] = '\0';
            for (int k = 0; k < 16; k++) tid[k] = (char)tolower((unsigned char)tid[k]);
            char content_dir[320];
            snprintf(content_dir, sizeof(content_dir), "%s/%s", KAIHEN_CONTENTS, tid);
            if (!has_any_staged_payload(content_dir)) {
                /* Stale/orphaned cfg (files already moved back or removed) — auto-clean! */
                unlink(full);
                continue;
            }
            if (out_staged_dir && out_len) {
                snprintf(out_staged_dir, out_len, "%s", content_dir);
            }
            if (out_host_tid) {
                memcpy(out_host_tid, tid, 17);
            }
            found = true;
            break;
        }
    }
    closedir(d);
    return found;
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
            if (!line[0]) continue;
            char sp[360];
            snprintf(sp, sizeof(sp), "%s/%s", exefs_dir, line);
            unlink(sp);
        }
        fclose(f);
        unlink(list_paths[p]);
    }
}

static void create_missing_stubs(const char* folder_id, const char* exefs_dir) {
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

static bool move_items(const char* src_dir, const char* dst_dir, char* err_buf, size_t err_len) {
    static const char* ITEMS[] = {"exefs", "exefs.nsp", "romfs.bin", "romfs"};
    for (size_t i = 0; i < sizeof(ITEMS) / sizeof(ITEMS[0]); i++) {
        char s[320], d[320];
        snprintf(s, sizeof(s), "%s/%s", src_dir, ITEMS[i]);
        snprintf(d, sizeof(d), "%s/%s", dst_dir, ITEMS[i]);
        if (!path_exists(s)) continue;
        if (path_exists(d)) {
            if (err_buf && err_len) snprintf(err_buf, err_len, "Target already exists: %s", d);
            return false;
        }
        if (rename(s, d) != 0) {
            if (err_buf && err_len) snprintf(err_buf, err_len, "rename(%s) failed: %s", ITEMS[i], strerror(errno));
            return false;
        }
    }
    return true;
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

    char content_dir[320], exefs_dir[340], replace_flag[340];
    snprintf(content_dir, sizeof(content_dir), "%s/%s", KAIHEN_CONTENTS, fid);
    snprintf(exefs_dir, sizeof(exefs_dir), "%s/exefs", content_dir);
    snprintf(replace_flag, sizeof(replace_flag), "%s/romfs.replace", content_dir);
    unlink(replace_flag);
    remove_generated_stubs(fid, exefs_dir);

    mkdir_p(src_dir);
    if (!move_items(content_dir, src_dir, err_buf, err_len)) {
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
                                bool* out_was_swap, char* err_buf, size_t err_len) {
    if (out_was_swap) *out_was_swap = false;
    if (!prof || host_tid == 0) {
        if (err_buf && err_len) snprintf(err_buf, err_len, "Invalid host or profile.");
        return false;
    }

    char fid[17];
    vesper_kaihen_lfs_folder_id(host_tid, fid);
    bool is_sw1 = (fid[0] == '0' && fid[1] == '1');
    char cfg[320], prev_src[VESPER_MAX_PATH] = {0};
    cfg_path_for(fid, cfg, sizeof(cfg));

    if (read_cfg(cfg, prev_src, sizeof(prev_src), NULL, 0) && strcmp(prev_src, prof->dir_mount) == 0) {
        /* Already staged on this exact Host — just resync IPS patches in case user toggled one */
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

    char content_dir[320], exefs_dir[340];
    snprintf(content_dir, sizeof(content_dir), "%s/%s", KAIHEN_CONTENTS, fid);
    snprintf(exefs_dir, sizeof(exefs_dir), "%s/exefs", content_dir);
    mkdir_p(content_dir);
    mkdir_p(VESPER_CFG_DIR);

    if (!move_items(prof->dir_mount, content_dir, err_buf, err_len)) {
        return false;
    }
    if (dir_exists(exefs_dir)) {
        create_missing_stubs(fid, exefs_dir);
    }

    /* Official kaiHEN 20261201+ native full-RomFS replacement flag:
     * An empty romfs.replace beside romfs.bin tells stock kaiHEN to replace the whole RomFS
     * directly (<1ms, unlimited files/GB, zero 6 MiB/10s composer limit!) for full-game profiles. */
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

    sync_vesper_kaihen_patches(fid, prof);

    FILE* f = fopen(cfg, "w");
    if (!f) {
        if (err_buf && err_len) snprintf(err_buf, err_len, "Could not save kaiHEN LFS state file.");
        return false;
    }
    fprintf(f, "src_dir=%s\nname=%s\n", prof->dir_mount, prof->name);
    fclose(f);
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
