/* SPDX-License-Identifier: GPL-2.0-only */
#include "save_manager.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define SAVE_DEV_NAME  "save"
#define SAVE_MOUNT     "save:/"
#define SD_SAVES_ROOT  "sdmc:/vesper/saves"

static void join_path(char* out, size_t out_len, const char* dir, const char* name) {
    size_t dlen = strlen(dir);
    if (dlen > 0 && dir[dlen - 1] == '/') {
        snprintf(out, out_len, "%s%s", dir, name);
    } else {
        snprintf(out, out_len, "%s/%s", dir, name);
    }
}

static void slog(FILE* f, const char* fmt, ...) {
    if (!f) return;
    va_list a;
    va_start(a, fmt);
    vfprintf(f, fmt, a);
    fprintf(f, "\n");
    fflush(f);
    va_end(a);
}

static void format_uid_hex(AccountUid uid, char out[33]) {
    snprintf(out, 33, "%016llx%016llx",
             (unsigned long long)uid.uid[0], (unsigned long long)uid.uid[1]);
}

static void set_err(char* err_buf, size_t err_len, const char* fmt, ...) {
    if (!err_buf || err_len == 0) return;
    va_list a;
    va_start(a, fmt);
    vsnprintf(err_buf, err_len, fmt, a);
    va_end(a);
}

static bool write_active_marker(const char* marker_path, const char* owner) {
    FILE* mf = fopen(marker_path, "w");
    if (!mf) return false;
    bool ok = (fprintf(mf, "%s\n", owner) > 0) && (fflush(mf) == 0);
    if (fclose(mf) != 0) ok = false;
    return ok;
}

static void mkdir_p(const char* path) {
    if (!path || !path[0]) return;
    char tmp[512];
    int n = snprintf(tmp, sizeof(tmp), "%s", path);
    if (n <= 0 || (size_t)n >= sizeof(tmp)) return;
    char* start = strstr(tmp, ":/");
    char* p = start ? (start + 2) : (tmp + 1);
    while (*p == '/') p++;
    for (; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            mkdir(tmp, 0777);
            *p = '/';
        }
    }
    mkdir(tmp, 0777);
}

static bool dir_exists(const char* p) {
    struct stat st;
    return stat(p, &st) == 0 && S_ISDIR(st.st_mode);
}

static int count_tree(const char* dir, size_t* files, uint64_t* bytes) {
    DIR* d = opendir(dir);
    if (!d) return -1;
    struct dirent* ent;
    while ((ent = readdir(d)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
        char child[512];
        join_path(child, sizeof(child), dir, ent->d_name);
        struct stat st;
        if (stat(child, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            count_tree(child, files, bytes);
        } else if (S_ISREG(st.st_mode)) {
            if (files) (*files)++;
            if (bytes) (*bytes) += (uint64_t)st.st_size;
        }
    }
    closedir(d);
    return 0;
}

static int copy_file_verified(const char* src, const char* dst, FILE* logf) {
    FILE* in = fopen(src, "rb");
    if (!in) {
        slog(logf, "  [ERR] open src '%s': %s", src, strerror(errno));
        return -1;
    }
    FILE* out = fopen(dst, "wb");
    if (!out) {
        slog(logf, "  [ERR] open dst '%s': %s", dst, strerror(errno));
        fclose(in);
        return -1;
    }

    static uint8_t buf[0x20000]; /* 128 KiB copy buffer */
    size_t n;
    int rc = 0;
    while ((n = fread(buf, 1, sizeof(buf), in)) > 0) {
        if (fwrite(buf, 1, n, out) != n) {
            slog(logf, "  [ERR] write dst '%s': %s", dst, strerror(errno));
            rc = -1;
            break;
        }
    }
    if (ferror(in)) {
        slog(logf, "  [ERR] read src '%s'", src);
        rc = -1;
    }
    fclose(in);
    if (fclose(out) != 0) rc = -1;
    return rc;
}

static int copy_tree(const char* src_dir, const char* dst_dir, size_t* copied_files, FILE* logf) {
    if (strcmp(dst_dir, SAVE_MOUNT) != 0) mkdir_p(dst_dir);
    DIR* d = opendir(src_dir);
    if (!d) return -1;
    struct dirent* ent;
    int rc = 0;
    while ((ent = readdir(d)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
        char s[512], t[512];
        join_path(s, sizeof(s), src_dir, ent->d_name);
        join_path(t, sizeof(t), dst_dir, ent->d_name);
        struct stat st;
        if (stat(s, &st) != 0) { rc = -1; break; }
        if (S_ISDIR(st.st_mode)) {
            if (copy_tree(s, t, copied_files, logf) != 0) { rc = -1; break; }
        } else if (S_ISREG(st.st_mode)) {
            if (copy_file_verified(s, t, logf) != 0) { rc = -1; break; }
            if (copied_files) (*copied_files)++;
            /* Commit save:/ after each file so large multi-file saves (e.g. 64 MB+) never overflow the save journal! */
            if (strncmp(dst_dir, SAVE_MOUNT, strlen(SAVE_MOUNT)) == 0) {
                Result crc = fsdevCommitDevice(SAVE_DEV_NAME);
                if (R_FAILED(crc)) {
                    slog(logf, "  [ERR] commit save:/ after '%s': 0x%x", t, crc);
                    rc = -1;
                    break;
                }
            }
        }
    }
    closedir(d);
    return rc;
}

static int clear_dir_contents(const char* dir, bool remove_self) {
    DIR* d = opendir(dir);
    if (!d) return 0;
    struct dirent* ent;
    int rc = 0;
    while ((ent = readdir(d)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
        char child[512];
        join_path(child, sizeof(child), dir, ent->d_name);
        struct stat st;
        if (stat(child, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            if (clear_dir_contents(child, true) != 0) rc = -1;
        } else {
            if (unlink(child) != 0) rc = -1;
        }
    }
    closedir(d);
    if (remove_self) {
        if (rmdir(dir) != 0) rc = -1;
    }
    return rc;
}

bool vesper_save_init(VesperSaveCtx* ctx) {
    memset(ctx, 0, sizeof(*ctx));
    ctx->auto_swap_enabled = true;
    snprintf(ctx->active_owner, sizeof(ctx->active_owner), "_stock");

    Result rc = accountInitialize(AccountServiceType_Application);
    if (R_FAILED(rc)) return false;

    ctx->initialized = true;

    AccountUid uids[VESPER_MAX_USERS];
    s32 total = 0;
    rc = accountListAllUsers(uids, VESPER_MAX_USERS, &total);
    if (R_SUCCEEDED(rc) && total > 0) {
        AccountUid presel = {0};
        bool has_presel = R_SUCCEEDED(accountGetPreselectedUser(&presel)) && accountUidIsValid(&presel);

        for (s32 i = 0; i < total && ctx->user_count < VESPER_MAX_USERS; i++) {
            if (!accountUidIsValid(&uids[i])) continue;
            VesperUser* u = &ctx->users[ctx->user_count];
            u->uid = uids[i];
            format_uid_hex(u->uid, u->uid_hex);
            snprintf(u->nickname, sizeof(u->nickname), "User %zu", ctx->user_count + 1);

            AccountProfile prof;
            if (R_SUCCEEDED(accountGetProfile(&prof, u->uid))) {
                AccountProfileBase base = {0};
                if (R_SUCCEEDED(accountProfileGet(&prof, NULL, &base)) && base.nickname[0]) {
                    snprintf(u->nickname, sizeof(u->nickname), "%.32s", base.nickname);
                }
                accountProfileClose(&prof);
            }

            if (has_presel && memcmp(&u->uid, &presel, sizeof(AccountUid)) == 0) {
                ctx->selected_user = ctx->user_count;
            }
            ctx->user_count++;
        }
    }

    if (ctx->user_count == 0) {
        AccountUid presel = {0};
        if (R_SUCCEEDED(accountGetPreselectedUser(&presel)) && accountUidIsValid(&presel)) {
            VesperUser* u = &ctx->users[0];
            u->uid = presel;
            format_uid_hex(u->uid, u->uid_hex);
            snprintf(u->nickname, sizeof(u->nickname), "Current User");
            ctx->user_count = 1;
            ctx->selected_user = 0;
        }
    }

    return ctx->user_count > 0;
}

void vesper_save_exit(VesperSaveCtx* ctx) {
    if (ctx && ctx->initialized) {
        accountExit();
        ctx->initialized = false;
    }
}

static void build_user_save_root(const VesperSaveCtx* ctx, const char* host_tid_str, char* out, size_t out_len) {
    const char* uid_hex = (ctx->user_count > 0) ? ctx->users[ctx->selected_user].uid_hex : "default";
    snprintf(out, out_len, "%s/%s/%s", SD_SAVES_ROOT, host_tid_str, uid_hex);
}

void vesper_save_refresh_owner(VesperSaveCtx* ctx, const char* host_tid_str) {
    if (!ctx || !host_tid_str) return;
    snprintf(ctx->active_owner, sizeof(ctx->active_owner), "_stock");
    ctx->has_initial_backup = false;
    if (ctx->user_count == 0 || !host_tid_str[0]) return;

    char root[320], marker[384], init_bak[448];
    build_user_save_root(ctx, host_tid_str, root, sizeof(root));
    snprintf(init_bak, sizeof(init_bak), "%s/_stock_initial_backup", root);
    ctx->has_initial_backup = dir_exists(init_bak);
    snprintf(marker, sizeof(marker), "%s/.active_save", root);

    FILE* f = fopen(marker, "r");
    if (!f) return;
    char line[128] = {0};
    if (fgets(line, sizeof(line), f)) {
        size_t n = strlen(line);
        while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r' || line[n - 1] == ' ')) line[--n] = '\0';
        if (line[0]) snprintf(ctx->active_owner, sizeof(ctx->active_owner), "%s", line);
    }
    fclose(f);
}

bool vesper_save_probe_readonly(VesperSaveCtx* ctx, uint64_t host_tid, const char* host_tid_str,
                                size_t* out_files, uint64_t* out_bytes, char* err_buf, size_t err_len) {
    if (out_files) *out_files = 0;
    if (out_bytes) *out_bytes = 0;

    FILE* logf = fopen("sdmc:/vesper-save.log", "w");
    slog(logf, "=== Vesper Read-Only Save Probe ===");

    if (!ctx || ctx->user_count == 0) {
        set_err(err_buf, err_len, "No Switch 2 user account available.");
        slog(logf, "[ERR] No Switch 2 user account available.");
        if (logf) fclose(logf);
        return false;
    }

    const VesperUser* u = &ctx->users[ctx->selected_user];
    slog(logf, "Host=%s  User='%s' (%s)", host_tid_str ? host_tid_str : "", u->nickname, u->uid_hex);

    Result rc = fsdevMountSaveData(SAVE_DEV_NAME, host_tid, u->uid);
    if (R_FAILED(rc)) {
        set_err(err_buf, err_len, "Mount save:/ failed (0x%x). Launch host once on '%s' first.", rc, u->nickname);
        slog(logf, "[ERR] fsdevMountSaveData failed: 0x%x", rc);
        if (logf) fclose(logf);
        return false;
    }

    size_t files = 0;
    uint64_t bytes = 0;
    count_tree(SAVE_MOUNT, &files, &bytes);
    fsdevUnmountDevice(SAVE_DEV_NAME);

    if (out_files) *out_files = files;
    if (out_bytes) *out_bytes = bytes;
    slog(logf, "[OK] save:/ mounted cleanly: %zu file(s), %llu bytes (0 bytes written)",
         files, (unsigned long long)bytes);
    if (logf) fclose(logf);
    return true;
}

bool vesper_save_swap_profile(VesperSaveCtx* ctx, uint64_t host_tid, const char* host_tid_str,
                              const char* target_profile, char* err_buf, size_t err_len) {
    FILE* logf = fopen("sdmc:/vesper-save.log", "w");
    slog(logf, "=== Vesper Per-Profile Save Swap ===");

    if (!ctx || ctx->user_count == 0) {
        set_err(err_buf, err_len, "No Switch 2 account selected.");
        slog(logf, "[ERR] No Switch 2 account selected.");
        if (logf) fclose(logf);
        return false;
    }
    if (!host_tid_str || !host_tid_str[0] || !target_profile || !target_profile[0] ||
        strcmp(target_profile, ".") == 0 || strcmp(target_profile, "..") == 0 ||
        strchr(target_profile, '/') != NULL || strchr(target_profile, '\\') != NULL) {
        set_err(err_buf, err_len, "Invalid host or target profile name.");
        slog(logf, "[ERR] Invalid host or target profile name.");
        if (logf) fclose(logf);
        return false;
    }

    vesper_save_refresh_owner(ctx, host_tid_str);
    const VesperUser* u = &ctx->users[ctx->selected_user];
    slog(logf, "Host=%s  User='%s' (%s)  '%s' -> '%s'",
         host_tid_str, u->nickname, u->uid_hex, ctx->active_owner, target_profile);

    if (strcmp(ctx->active_owner, target_profile) == 0) {
        slog(logf, "[OK] Target '%s' already owns save:/ — keeping save intact.", target_profile);
        if (logf) fclose(logf);
        return true;
    }

    Result rc = fsdevMountSaveData(SAVE_DEV_NAME, host_tid, u->uid);
    if (R_FAILED(rc)) {
        set_err(err_buf, err_len, "Cannot mount save:/ (0x%x) for '%s'.", rc, u->nickname);
        slog(logf, "[ERR] fsdevMountSaveData failed: 0x%x", rc);
        if (logf) fclose(logf);
        return false;
    }

    char user_root[320];
    build_user_save_root(ctx, host_tid_str, user_root, sizeof(user_root));
    mkdir_p(user_root);

    char prev_owner[128];
    snprintf(prev_owner, sizeof(prev_owner), "%s", ctx->active_owner);

    /* 1. Permanent first-time _stock safety backup (never overwritten!) */
    if (strcmp(prev_owner, "_stock") == 0) {
        char init_bak[448];
        snprintf(init_bak, sizeof(init_bak), "%s/_stock_initial_backup", user_root);
        if (!dir_exists(init_bak)) {
            size_t n = 0;
            slog(logf, "Creating one-time permanent _stock_initial_backup...");
            if (copy_tree(SAVE_MOUNT, init_bak, &n, logf) != 0) {
                clear_dir_contents(init_bak, true);
                fsdevUnmountDevice(SAVE_DEV_NAME);
                set_err(err_buf, err_len, "Initial _stock backup failed — save:/ untouched!");
                if (logf) fclose(logf);
                return false;
            }
            ctx->has_initial_backup = true;
            slog(logf, "Saved %zu file(s) to _stock_initial_backup.", n);
        }
    }

    /* 2. Backup current save:/ into <prev_owner>.tmp, then atomic rename -> <prev_owner> */
    char cur_dir[448], tmp_dir[460], bak_dir[460];
    snprintf(cur_dir, sizeof(cur_dir), "%s/%s", user_root, prev_owner);
    snprintf(tmp_dir, sizeof(tmp_dir), "%s/%s.tmp", user_root, prev_owner);
    snprintf(bak_dir, sizeof(bak_dir), "%s/%s.bak", user_root, prev_owner);

    clear_dir_contents(tmp_dir, true);
    size_t backed_up = 0;
    if (copy_tree(SAVE_MOUNT, tmp_dir, &backed_up, logf) != 0) {
        clear_dir_contents(tmp_dir, true);
        fsdevUnmountDevice(SAVE_DEV_NAME);
        set_err(err_buf, err_len, "Backup of '%s' failed — save:/ was NOT modified!", prev_owner);
        slog(logf, "[ERR] Backup of '%s' failed — save:/ was NOT modified!", prev_owner);
        if (logf) fclose(logf);
        return false;
    }

    clear_dir_contents(bak_dir, true);
    if (dir_exists(cur_dir)) rename(cur_dir, bak_dir);
    if (rename(tmp_dir, cur_dir) != 0) {
        if (dir_exists(bak_dir)) rename(bak_dir, cur_dir);
        fsdevUnmountDevice(SAVE_DEV_NAME);
        set_err(err_buf, err_len, "Backup rename failed — save:/ was NOT modified!");
        slog(logf, "[ERR] Backup rename failed — save:/ was NOT modified!");
        if (logf) fclose(logf);
        return false;
    }
    clear_dir_contents(bak_dir, true);
    slog(logf, "[OK] Backed up %zu file(s) from save:/ -> %s", backed_up, cur_dir);

    /* 2b. Mark .active_save as "_incomplete" BEFORE mutating save:/ so an aborted restore
     * can never trick a future swap into overwriting prev_owner's intact SD backup! */
    char marker[384];
    snprintf(marker, sizeof(marker), "%s/.active_save", user_root);
    if (!write_active_marker(marker, "_incomplete")) {
        fsdevUnmountDevice(SAVE_DEV_NAME);
        set_err(err_buf, err_len, "Cannot write .active_save marker — save:/ untouched!");
        slog(logf, "[ERR] Cannot write .active_save marker.");
        if (logf) fclose(logf);
        return false;
    }
    snprintf(ctx->active_owner, sizeof(ctx->active_owner), "_incomplete");

    /* 3. Clear save:/ now that backup is 100% verified on SD, then commit so journal space is freed */
    bool swap_ok = true;
    if (clear_dir_contents(SAVE_MOUNT, false) != 0) {
        set_err(err_buf, err_len, "Failed clearing save:/ (backup is safe on SD!).");
        slog(logf, "[ERR] Failed clearing save:/.");
        swap_ok = false;
    } else {
        rc = fsdevCommitDevice(SAVE_DEV_NAME);
        if (R_FAILED(rc)) {
            set_err(err_buf, err_len, "Commit after clearing save:/ failed (0x%x).", rc);
            slog(logf, "[ERR] Commit after clear failed: 0x%x", rc);
            swap_ok = false;
        }
    }

    /* 4. Restore target profile's save from SD (if any exists yet) */
    if (swap_ok) {
        char tgt_dir[448];
        snprintf(tgt_dir, sizeof(tgt_dir), "%s/%s", user_root, target_profile);
        size_t restored = 0;
        if (dir_exists(tgt_dir)) {
            if (copy_tree(tgt_dir, SAVE_MOUNT, &restored, logf) != 0) {
                set_err(err_buf, err_len, "Failed restoring save for '%s' (backups safe on SD).", target_profile);
                slog(logf, "[ERR] Failed restoring save for '%s'.", target_profile);
                swap_ok = false;
            } else {
                slog(logf, "[OK] Restored %zu file(s) from %s -> save:/", restored, tgt_dir);
            }
        } else {
            slog(logf, "[OK] Fresh clean save:/ prepared for '%s' (no prior save on SD yet).", target_profile);
        }
    }

    /* 5. Commit save:/ (or roll back to prev_owner from cur_dir if anything failed) */
    if (swap_ok) {
        rc = fsdevCommitDevice(SAVE_DEV_NAME);
        if (R_FAILED(rc)) {
            set_err(err_buf, err_len, "fsdevCommitDevice(save) failed: 0x%x", rc);
            slog(logf, "[ERR] fsdevCommitDevice(save) failed: 0x%x", rc);
            swap_ok = false;
        }
    }

    if (!swap_ok) {
        bool rolled_back = false;
        if (strcmp(prev_owner, "_incomplete") != 0 && dir_exists(cur_dir)) {
            slog(logf, "[WARN] Attempting rollback of save:/ from '%s'...", cur_dir);
            if (clear_dir_contents(SAVE_MOUNT, false) == 0 &&
                R_SUCCEEDED(fsdevCommitDevice(SAVE_DEV_NAME))) {
                size_t rb_files = 0;
                if (copy_tree(cur_dir, SAVE_MOUNT, &rb_files, logf) == 0 &&
                    R_SUCCEEDED(fsdevCommitDevice(SAVE_DEV_NAME))) {
                    rolled_back = true;
                    slog(logf, "[OK] Rollback restored %zu file(s) for '%s'.", rb_files, prev_owner);
                }
            }
        }
        fsdevUnmountDevice(SAVE_DEV_NAME);
        if (rolled_back) {
            write_active_marker(marker, prev_owner);
            snprintf(ctx->active_owner, sizeof(ctx->active_owner), "%s", prev_owner);
        } else {
            slog(logf, "[WARN] Rollback did not complete; .active_save stays '_incomplete' to protect SD backups.");
        }
        if (logf) fclose(logf);
        return false;
    }

    fsdevUnmountDevice(SAVE_DEV_NAME);

    /* 6. Update .active_save marker to new owner */
    write_active_marker(marker, target_profile);
    snprintf(ctx->active_owner, sizeof(ctx->active_owner), "%s", target_profile);
    slog(logf, "=== SAVE SWAP COMPLETE: '%s' now owns save:/ ===", target_profile);
    if (logf) fclose(logf);
    return true;
}

bool vesper_save_has_initial_backup(const VesperSaveCtx* ctx, const char* host_tid_str) {
    if (!ctx || !host_tid_str || !host_tid_str[0] || ctx->user_count == 0) return false;
    char root[320], init_bak[448];
    build_user_save_root(ctx, host_tid_str, root, sizeof(root));
    snprintf(init_bak, sizeof(init_bak), "%s/_stock_initial_backup", root);
    return dir_exists(init_bak);
}

bool vesper_save_restore_initial_backup(VesperSaveCtx* ctx, uint64_t host_tid, const char* host_tid_str,
                                        char* err_buf, size_t err_len) {
    FILE* logf = fopen("sdmc:/vesper-save.log", "w");
    slog(logf, "=== Vesper Factory Backup (_stock_initial_backup) Restore ===");

    if (!ctx || ctx->user_count == 0 || !host_tid_str || !host_tid_str[0]) {
        set_err(err_buf, err_len, "No Switch 2 account selected.");
        if (logf) fclose(logf);
        return false;
    }
    char user_root[320], init_bak[448], stock_dir[448], marker[384];
    build_user_save_root(ctx, host_tid_str, user_root, sizeof(user_root));
    snprintf(init_bak, sizeof(init_bak), "%s/_stock_initial_backup", user_root);
    snprintf(stock_dir, sizeof(stock_dir), "%s/_stock", user_root);
    snprintf(marker, sizeof(marker), "%s/.active_save", user_root);
    if (!dir_exists(init_bak)) {
        set_err(err_buf, err_len, "No _stock_initial_backup exists yet for this Host & Account.");
        if (logf) fclose(logf);
        return false;
    }

    const VesperUser* u = &ctx->users[ctx->selected_user];
    Result rc = fsdevMountSaveData(SAVE_DEV_NAME, host_tid, u->uid);
    if (R_FAILED(rc)) {
        set_err(err_buf, err_len, "Cannot mount save:/ (0x%x) for '%s'.", rc, u->nickname);
        if (logf) fclose(logf);
        return false;
    }

    write_active_marker(marker, "_incomplete");
    snprintf(ctx->active_owner, sizeof(ctx->active_owner), "_incomplete");

    if (clear_dir_contents(SAVE_MOUNT, false) != 0) {
        fsdevUnmountDevice(SAVE_DEV_NAME);
        set_err(err_buf, err_len, "Failed clearing save:/ before restore.");
        if (logf) fclose(logf);
        return false;
    }
    fsdevCommitDevice(SAVE_DEV_NAME);

    size_t restored = 0;
    if (copy_tree(init_bak, SAVE_MOUNT, &restored, logf) != 0) {
        fsdevUnmountDevice(SAVE_DEV_NAME);
        set_err(err_buf, err_len, "Failed copying _stock_initial_backup -> save:/.");
        if (logf) fclose(logf);
        return false;
    }

    rc = fsdevCommitDevice(SAVE_DEV_NAME);
    fsdevUnmountDevice(SAVE_DEV_NAME);
    if (R_FAILED(rc)) {
        set_err(err_buf, err_len, "fsdevCommitDevice(save) failed: 0x%x", rc);
        if (logf) fclose(logf);
        return false;
    }

    /* Also sync _stock and .active_save to match */
    clear_dir_contents(stock_dir, true);
    size_t synced = 0;
    copy_tree(init_bak, stock_dir, &synced, logf);

    write_active_marker(marker, "_stock");
    snprintf(ctx->active_owner, sizeof(ctx->active_owner), "_stock");
    ctx->has_initial_backup = true;
    slog(logf, "[OK] Restored %zu file(s) from _stock_initial_backup -> save:/", restored);
    if (logf) fclose(logf);
    return true;
}

static void sanitize_sd_save_slug(const char* src, char* dst, size_t dst_len) {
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

static bool find_legacy_profile_save(const char* host_tid_str, const char* old_uid_hex,
                                     const char* profile_name, char* out_dir, size_t out_len) {
    /* 1) Check current Host first */
    if (host_tid_str && host_tid_str[0]) {
        char cand[384];
        snprintf(cand, sizeof(cand), "%s/%s/%s/%s", SD_SAVES_ROOT, host_tid_str, old_uid_hex, profile_name);
        size_t files = 0;
        if (dir_exists(cand) && count_tree(cand, &files, NULL) == 0 && files > 0) {
            snprintf(out_dir, out_len, "%s", cand);
            return true;
        }
    }
    /* 2) Fallback: scan any other Host folder inside sdmc:/vesper/saves/ */
    DIR* d = opendir(SD_SAVES_ROOT);
    if (!d) return false;
    struct dirent* ent;
    bool found = false;
    while ((ent = readdir(d)) != NULL) {
        if (ent->d_name[0] == '.') continue;
        if (host_tid_str && strcmp(ent->d_name, host_tid_str) == 0) continue;
        char cand[384];
        snprintf(cand, sizeof(cand), "%s/%s/%s/%s", SD_SAVES_ROOT, ent->d_name, old_uid_hex, profile_name);
        size_t files = 0;
        if (dir_exists(cand) && count_tree(cand, &files, NULL) == 0 && files > 0) {
            snprintf(out_dir, out_len, "%s", cand);
            found = true;
            break;
        }
    }
    closedir(d);
    return found;
}

size_t vesper_save_migrate_to_sd_direct(const VesperSaveCtx* ctx, const char* host_tid_str,
                                        const char* profile_name) {
    if (!ctx || ctx->user_count == 0 || !profile_name || !profile_name[0]) return 0;

    char slug[80];
    sanitize_sd_save_slug(profile_name, slug, sizeof(slug));

    size_t total_migrated = 0;
    FILE* logf = NULL;

    for (size_t i = 0; i < ctx->user_count; i++) {
        const VesperUser* u = &ctx->users[i];
        /* Stand-in formats UID as hi then lo (uid[1], uid[0]), whereas save_manager uses uid[0], uid[1] */
        char new_uid_hex[33];
        snprintf(new_uid_hex, sizeof(new_uid_hex), "%016llx%016llx",
                 (unsigned long long)u->uid.uid[1], (unsigned long long)u->uid.uid[0]);

        char dst_dir[384];
        snprintf(dst_dir, sizeof(dst_dir), "sdmc:/vesper/sd_saves/%s/%s", slug, new_uid_hex);

        /* Never overwrite an already-populated SD Direct Save folder! */
        size_t dst_files = 0;
        if (dir_exists(dst_dir) && count_tree(dst_dir, &dst_files, NULL) == 0 && dst_files > 0) {
            continue;
        }

        char src_dir[384];
        if (!find_legacy_profile_save(host_tid_str, u->uid_hex, profile_name, src_dir, sizeof(src_dir))) {
            continue;
        }

        if (!logf) {
            logf = fopen("sdmc:/vesper-save.log", "a");
            slog(logf, "=== Auto-Migrate Legacy Save -> SD Direct Saves (%s) ===", profile_name);
        }
        slog(logf, "Copying '%s' -> '%s' (user '%s')", src_dir, dst_dir, u->nickname);
        size_t copied = 0;
        if (copy_tree(src_dir, dst_dir, &copied, logf) == 0 && copied > 0) {
            total_migrated += copied;
            slog(logf, "[OK] Migrated %zu file(s) for '%s'", copied, u->nickname);
        }
    }

    if (logf) fclose(logf);
    return total_migrated;
}
