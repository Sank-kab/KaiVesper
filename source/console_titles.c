/* SPDX-License-Identifier: GPL-2.0-only */
#include "console_titles.h"
#include "raw_inflate.h"
#include "tiny_jpeg.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define HOSTS_CFG_DIR   "sdmc:/vesper"
#define HOSTS_CFG_PATH  "sdmc:/vesper/hosts.cfg"
#define SD_MOD_ROOT     "sdmc:/ns2jb-modloader"

static bool dir_exists_simple(const char* path) {
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

/* Creates every component after "sdmc:/" and verifies the target directory exists. */
static bool mkdir_p_verified(const char* path, char* err_buf, size_t err_len) {
    if (!path || !path[0]) {
        if (err_buf && err_len) snprintf(err_buf, err_len, "Empty directory path.");
        return false;
    }
    char tmp[512];
    int n = snprintf(tmp, sizeof(tmp), "%s", path);
    if (n <= 0 || (size_t)n >= sizeof(tmp)) {
        if (err_buf && err_len) snprintf(err_buf, err_len, "Directory path too long.");
        return false;
    }

    char* start = strstr(tmp, ":/");
    char* p = start ? (start + 2) : (tmp + 1);
    while (*p == '/') p++;

    for (; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            if (!dir_exists_simple(tmp)) {
                if (mkdir(tmp, 0777) != 0 && errno != EEXIST && !dir_exists_simple(tmp)) {
                    if (err_buf && err_len) snprintf(err_buf, err_len, "mkdir(%s) failed: %s", tmp, strerror(errno));
                    return false;
                }
            }
            *p = '/';
        }
    }
    if (!dir_exists_simple(tmp)) {
        if (mkdir(tmp, 0777) != 0 && errno != EEXIST && !dir_exists_simple(tmp)) {
            if (err_buf && err_len) snprintf(err_buf, err_len, "mkdir(%s) failed: %s", tmp, strerror(errno));
            return false;
        }
    }
    if (!dir_exists_simple(tmp)) {
        if (err_buf && err_len) snprintf(err_buf, err_len, "Directory not created: %s", tmp);
        return false;
    }
    return true;
}

/* Converts NACP UTF-8 title into clean printable ASCII for our AA bitmap renderer
 * (strips trademark/copyright symbols cleanly and folds common Latin accents). */
static void sanitize_title_name(const char* src, char* dst, size_t dst_len) {
    size_t out = 0;
    const unsigned char* p = (const unsigned char*)src;
    while (*p && out + 1 < dst_len) {
        if (*p >= 32 && *p <= 126) {
            dst[out++] = (char)*p++;
        } else if (*p == '\n' || *p == '\r' || *p == '\t') {
            if (out > 0 && dst[out - 1] != ' ') dst[out++] = ' ';
            p++;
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

/* Picks the best readable title from an array of NacpLanguageEntry (16 for format 0, 32 for format 1). */
static bool pick_best_lang_name(const NacpLanguageEntry* entries, size_t count, int pref_idx,
                                char* out_name, size_t out_len) {
    /* Preferred readable Latin-script language indices first:
     * 0=AmericanEnglish, 1=BritishEnglish, 5=Italian, 2=French, 3=German, 4=Spanish,
     * 7=Dutch, 9=Portuguese, 13=LatinAmericanSpanish, 12=CanadianFrench, 17=BrazilianPortuguese */
    static const int PREF_ORDER[] = {0, 1, 5, 2, 3, 4, 7, 9, 13, 12, 17};

    if (pref_idx >= 0 && (size_t)pref_idx < count && entries[pref_idx].name[0]) {
        sanitize_title_name(entries[pref_idx].name, out_name, out_len);
        if (out_name[0]) return true;
    }
    for (size_t i = 0; i < sizeof(PREF_ORDER) / sizeof(PREF_ORDER[0]); i++) {
        size_t idx = (size_t)PREF_ORDER[i];
        if (idx < count && entries[idx].name[0]) {
            sanitize_title_name(entries[idx].name, out_name, out_len);
            if (out_name[0]) return true;
        }
    }
    for (size_t i = 0; i < count; i++) {
        if (entries[i].name[0]) {
            sanitize_title_name(entries[i].name, out_name, out_len);
            if (out_name[0]) return true;
        }
    }
    return false;
}

static bool extract_nacp_title(NacpStruct* nacp, int pref_lang, bool set_ok, NacpLanguageEntry* inflate_buf32,
                               char* out_name, size_t out_len) {
    out_name[0] = '\0';

    /* Switch 2 FW 21.0.0+: TitlesDataFormat == 1 stores raw DEFLATE-compressed NacpLanguageEntry[32] */
    if (nacp->titles_data_format == 1) {
        size_t csz = nacp->lang_data.compressed_data.buffer_size;
        if (csz > sizeof(nacp->lang_data.compressed_data.buffer)) {
            csz = sizeof(nacp->lang_data.compressed_data.buffer);
        }
        if (csz > 0 && inflate_buf32) {
            memset(inflate_buf32, 0, 32 * sizeof(NacpLanguageEntry));
            size_t out_bytes = 0;
            if (vesper_raw_inflate(nacp->lang_data.compressed_data.buffer, csz,
                                   (uint8_t*)inflate_buf32, 32 * sizeof(NacpLanguageEntry),
                                   &out_bytes)) {
                size_t nentries = out_bytes / sizeof(NacpLanguageEntry);
                if (nentries == 0 && out_bytes >= 0x200) nentries = 1;
                if (nentries > 32) nentries = 32;
                if (pick_best_lang_name(inflate_buf32, nentries, pref_lang, out_name, out_len)) {
                    return true;
                }
            }
        }
        return false;
    }

    /* Standard TitlesDataFormat == 0: uncompressed NacpLanguageEntry[16] */
    if (pref_lang >= 0) {
        return pick_best_lang_name(nacp->lang_data.lang, 16, pref_lang, out_name, out_len);
    }
    if (set_ok) {
        NacpLanguageEntry* lang = NULL;
        if (R_SUCCEEDED(nacpGetLanguageEntry(nacp, &lang)) && lang && lang->name[0]) {
            sanitize_title_name(lang->name, out_name, out_len);
            if (out_name[0]) return true;
        }
    }
    return pick_best_lang_name(nacp->lang_data.lang, 16, -1, out_name, out_len);
}

#define CTRL_BUF_SIZE (512u * 1024u) /* 512 KiB: fits Switch 2 >128KB 256x256 icons + 16KB NACP */

static bool fetch_control_data(u64 tid, NsApplicationControlData* ctrl, size_t ctrl_sz, u64* out_actual, FILE* logf) {
    u64 actual = 0;
    u32 unk = 0;
    if (out_actual) *out_actual = 0;
    Result r1 = nsGetApplicationControlData(NsApplicationControlSource_Storage, tid, ctrl, ctrl_sz, &actual);
    if (R_SUCCEEDED(r1) && actual >= sizeof(NacpStruct)) { if (out_actual) *out_actual = actual; return true; }

    Result r2 = nsGetApplicationControlData2(NsApplicationControlSource_Storage, tid, ctrl, ctrl_sz, 0, 0, &actual, &unk);
    if (R_SUCCEEDED(r2) && actual >= sizeof(NacpStruct)) { if (out_actual) *out_actual = actual; return true; }

    Result r2b = nsGetApplicationControlData2(NsApplicationControlSource_Storage, tid, ctrl, ctrl_sz, 1, 0, &actual, &unk);
    if (R_SUCCEEDED(r2b) && actual >= sizeof(NacpStruct)) { if (out_actual) *out_actual = actual; return true; }

    Result r3 = nsGetApplicationControlData2(NsApplicationControlSource_Storage, tid, ctrl, ctrl_sz, 0, 1, &actual, &unk);
    if (R_SUCCEEDED(r3) && actual >= sizeof(NacpStruct)) { if (out_actual) *out_actual = actual; return true; }

    Result r4 = nsGetApplicationControlData2(NsApplicationControlSource_Storage, tid, ctrl, ctrl_sz, 0xFF, 0, &actual, &unk);
    if (R_SUCCEEDED(r4) && actual >= sizeof(NacpStruct)) { if (out_actual) *out_actual = actual; return true; }

    Result r5 = nsGetApplicationControlData(NsApplicationControlSource_CacheOnly, tid, ctrl, ctrl_sz, &actual);
    if (R_SUCCEEDED(r5) && actual >= sizeof(NacpStruct)) { if (out_actual) *out_actual = actual; return true; }

    Result r6 = nsGetApplicationControlData2(NsApplicationControlSource_CacheOnly, tid, ctrl, ctrl_sz, 1, 0, &actual, &unk);
    if (R_SUCCEEDED(r6) && actual >= sizeof(NacpStruct)) { if (out_actual) *out_actual = actual; return true; }

    if (logf) {
        fprintf(logf, "  [MISS] %016llx: Data(S)=0x%x D2(S,0,0)=0x%x D2(S,1,0)=0x%x D2(S,0,1)=0x%x D2(S,FF,0)=0x%x Data(C)=0x%x D2(C,1,0)=0x%x actual=0x%llx\n",
                (unsigned long long)tid, r1, r2, r2b, r3, r4, r5, r6, (unsigned long long)actual);
    }
    return false;
}

/* Official Switch 2 (20.0.0+/21.0.0+) batch title lookup via nsListApplicationTitle2
 * (auto-decompresses TitlesDataFormat==1 and resolves Switch 2 Editions & cached titles). */
static void batch_resolve_titles_v2(VesperConsoleCatalog* out, bool* resolved,
                                    NsApplicationControlSource source, FILE* logf) {
    u64 tids[VESPER_MAX_CONSOLE_TITLES];
    size_t idx_map[VESPER_MAX_CONSOLE_TITLES];
    size_t n = 0;
    for (size_t i = 0; i < out->count; i++) {
        if (!resolved[i]) {
            tids[n] = out->titles[i].app_tid ? out->titles[i].app_tid : out->titles[i].title_id;
            idx_map[n] = i;
            n++;
        }
    }
    if (n == 0) return;

    size_t raw_sz = n * sizeof(NacpLanguageEntry) + n * sizeof(u64) + CTRL_BUF_SIZE + 0x10000;
    size_t buf_sz = (raw_sz + 0xFFFULL) & ~0xFFFULL;
    if (buf_sz < 0x100000) buf_sz = 0x100000; /* 1 MiB TransferMemory */
    void* buf = aligned_alloc(0x1000, buf_sz);
    if (!buf) return;
    memset(buf, 0, buf_sz);

    AsyncValue av;
    memset(&av, 0, sizeof(av));
    Result rc = nsListApplicationTitle2(&av, source, tids, (s32)n, buf, buf_sz);
    if (R_SUCCEEDED(rc)) {
        Result wrc = asyncValueWait(&av, 5000000000ULL);
        s32 off = -1;
        u64 val_sz = 0;
        Result grc = R_SUCCEEDED(wrc) ? asyncValueGet(&av, &off, sizeof(off)) : wrc;
        if (R_SUCCEEDED(grc)) asyncValueGetSize(&av, &val_sz);
        asyncValueClose(&av);

        size_t hits = 0;
        if (R_SUCCEEDED(grc) && off >= 0 && (size_t)off + n * sizeof(NacpLanguageEntry) <= buf_sz) {
            const NacpLanguageEntry* entries = (const NacpLanguageEntry*)((const uint8_t*)buf + off);
            for (size_t k = 0; k < n; k++) {
                if (entries[k].name[0]) {
                    VesperConsoleTitle* t = &out->titles[idx_map[k]];
                    sanitize_title_name(entries[k].name, t->name, sizeof(t->name));
                    if (t->name[0]) {
                        resolved[idx_map[k]] = true;
                        hits++;
                    }
                }
            }
        }
        if (logf) {
            fprintf(logf, "nsListApplicationTitle2(src=%d, n=%zu): wait=0x%x get=0x%x off=%d val_sz=%llu hits=%zu\n",
                    (int)source, n, wrc, grc, off, (unsigned long long)val_sz, hits);
        }
    } else if (logf) {
        fprintf(logf, "nsListApplicationTitle2(src=%d, n=%zu) failed: 0x%x\n", (int)source, n, rc);
    }

    free(buf);
}

static int cmp_titles_ci(const void* a, const void* b) {
    const VesperConsoleTitle* ta = (const VesperConsoleTitle*)a;
    const VesperConsoleTitle* tb = (const VesperConsoleTitle*)b;
    const unsigned char* pa = (const unsigned char*)ta->name;
    const unsigned char* pb = (const unsigned char*)tb->name;
    while (*pa && *pb) {
        int ca = tolower(*pa++);
        int cb = tolower(*pb++);
        if (ca != cb) return ca - cb;
    }
    return tolower(*pa) - tolower(*pb);
}

static void load_host_prefs(VesperConsoleCatalog* cat) {
    FILE* f = fopen(HOSTS_CFG_PATH, "r");
    if (!f) return;
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        size_t n = strlen(line);
        while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = '\0';
        if (strncmp(line, "sw1=", 4) == 0 && strlen(line + 4) >= 16) {
            memcpy(cat->selected_sw1_str, line + 4, 16);
            cat->selected_sw1_str[16] = '\0';
            cat->selected_sw1_tid = strtoull(cat->selected_sw1_str, NULL, 16);
            const char* sep = strchr(line + 4, '|');
            if (sep && sep[1]) snprintf(cat->selected_sw1_name, sizeof(cat->selected_sw1_name), "%s", sep + 1);
        } else if (strncmp(line, "sw2=", 4) == 0 && strlen(line + 4) >= 16) {
            memcpy(cat->selected_sw2_str, line + 4, 16);
            cat->selected_sw2_str[16] = '\0';
            cat->selected_sw2_tid = strtoull(cat->selected_sw2_str, NULL, 16);
            const char* sep = strchr(line + 4, '|');
            if (sep && sep[1]) snprintf(cat->selected_sw2_name, sizeof(cat->selected_sw2_name), "%s", sep + 1);
        } else if (strncmp(line, "s2e=", 4) == 0 && strlen(line + 4) >= 16) {
            memcpy(cat->selected_s2e_str, line + 4, 16);
            cat->selected_s2e_str[16] = '\0';
            cat->selected_s2e_tid = strtoull(cat->selected_s2e_str, NULL, 16);
            const char* sep = strchr(line + 4, '|');
            if (sep && sep[1]) snprintf(cat->selected_s2e_name, sizeof(cat->selected_s2e_name), "%s", sep + 1);
        }
    }
    fclose(f);
}

static bool save_host_prefs(const VesperConsoleCatalog* cat, char* err_buf, size_t err_len) {
    if (!mkdir_p_verified(HOSTS_CFG_DIR, err_buf, err_len)) return false;
    FILE* f = fopen(HOSTS_CFG_PATH, "w");
    if (!f) {
        if (err_buf && err_len) snprintf(err_buf, err_len, "Cannot write %s: %s", HOSTS_CFG_PATH, strerror(errno));
        return false;
    }
    if (cat->selected_sw1_str[0]) {
        fprintf(f, "sw1=%s|%s\n", cat->selected_sw1_str, cat->selected_sw1_name);
    }
    if (cat->selected_sw2_str[0]) {
        fprintf(f, "sw2=%s|%s\n", cat->selected_sw2_str, cat->selected_sw2_name);
    }
    if (cat->selected_s2e_str[0]) {
        fprintf(f, "s2e=%s|%s\n", cat->selected_s2e_str, cat->selected_s2e_name);
    }
    fclose(f);
    return true;
}

void vesper_console_free(VesperConsoleCatalog* cat) {
    if (!cat) return;
    for (size_t i = 0; i < cat->count && i < VESPER_MAX_CONSOLE_TITLES; i++) {
        free(cat->titles[i].icon_rgba);
        cat->titles[i].icon_rgba = NULL;
    }
}

void vesper_console_scan(VesperConsoleCatalog* out) {
    vesper_console_free(out);
    memset(out, 0, sizeof(*out));
    load_host_prefs(out);

    Result rc = nsInitialize();
    out->ns_rc = rc;
    if (R_FAILED(rc)) {
        out->ns_ok = false;
        return;
    }
    out->ns_ok = true;

    FILE* logf = fopen("sdmc:/vesper-hosts.log", "w");
    if (logf) fprintf(logf, "=== KaiVesper Console Title Scan ===\n");

    bool set_ok = R_SUCCEEDED(setInitialize());
    int pref_lang = -1;
    if (set_ok) {
        u64 sys_lang_code = 0;
        if (R_SUCCEEDED(setGetSystemLanguage(&sys_lang_code))) {
            out->system_lang_code = sys_lang_code;
            SetLanguage sys_lang = SetLanguage_ENUS;
            if (R_SUCCEEDED(setMakeLanguage(sys_lang_code, &sys_lang))) {
                pref_lang = (int)sys_lang;
            }
        }
    }
    NsApplicationRecord records[32];
    s32 offset = 0;

    /* Pass 1: enumerate all SW1 (01...) & SW2 (04...) application records */
    while (out->count < VESPER_MAX_CONSOLE_TITLES) {
        s32 got = 0;
        rc = nsListApplicationRecord(records, 32, offset, &got);
        if (R_FAILED(rc) || got <= 0) break;

        for (s32 i = 0; i < got && out->count < VESPER_MAX_CONSOLE_TITLES; i++) {
            uint64_t tid = records[i].application_id;
            uint64_t plat = tid >> 56;
            if (plat != 0x01ULL && plat != 0x04ULL) continue;

            VesperConsoleTitle* t = &out->titles[out->count];
            memset(t, 0, sizeof(*t));
            t->title_id = tid;
            t->app_tid = tid;
            t->is_switch1 = (plat == 0x01ULL);
            t->logo_handling = -1;
            snprintf(t->title_id_str, sizeof(t->title_id_str), "%016llx", (unsigned long long)tid);

            char sd_dir[256];
            snprintf(sd_dir, sizeof(sd_dir), "%s/contents/%s/games", SD_MOD_ROOT, t->title_id_str);
            t->has_sd_folder = dir_exists_simple(sd_dir);
            out->count++;
        }

        offset += got;
        if (got < 32) break;
    }

    if (logf) fprintf(logf, "Enumerated %zu SW1/SW2 application record(s)\n", out->count);

    /* Detect Switch 2 Edition titles in two ways:
     *  (A) Explicit 0100... + 0400... pair in nsListApplicationRecord sharing lower 56 bits.
     *  (B) Single 0100... record whose installed NCM content metas (Application, Patch, or Upgrade Pack AOC)
     *      carry a native Switch 2 platform (platform != 0), a Program with id_offset > 0, or a 0400... meta ID.
     *      On Switch 2, launching these titles runs program 0400...001, so kaiHEN mounts /kaihen/contents/0400...000/
     *      while NS launch & save ownership still use app_tid = 0100...000. */
    for (size_t i = 0; i < out->count; i++) {
        if (!out->titles[i].is_switch1) continue;
        uint64_t base_low = out->titles[i].title_id & 0x00FFFFFFFFFFF000ULL;
        for (size_t j = 0; j < out->count; j++) {
            if (out->titles[j].is_switch1) continue;
            if ((out->titles[j].title_id & 0x00FFFFFFFFFFF000ULL) == base_low) {
                out->titles[j].is_s2e = true;
                out->titles[j].app_tid = out->titles[i].title_id;
                out->titles[i].is_s2e_sw1_shadow = true;
                if (logf) {
                    fprintf(logf, "  [S2E PAIR] SW1 %s -> SW2 Edition %s\n",
                            out->titles[i].title_id_str, out->titles[j].title_id_str);
                }
                break;
            }
        }
    }

    bool ncm_ok = R_SUCCEEDED(ncmInitialize());
    if (logf) fprintf(logf, "ncmInitialize: %s\n", ncm_ok ? "OK" : "unavailable");

    if (ncm_ok) {
        typedef struct {
            u8 storage_id;
            bool tried;
            bool open;
            NcmContentMetaDatabase db;
        } CachedNcmDb;
        CachedNcmDb db_cache[8];
        memset(db_cache, 0, sizeof(db_cache));
        size_t db_cache_count = 0;

        NsApplicationContentMetaStatus metas[32];
        NcmContentInfo cinfos[32];
        for (size_t i = 0; i < out->count; i++) {
            VesperConsoleTitle* t = &out->titles[i];
            if (!t->is_switch1 || t->is_s2e_sw1_shadow) continue;

            s32 mcount = 0;
            Result mrc = nsListApplicationContentMetaStatus(t->app_tid, 0, metas, 32, &mcount);
            if (R_FAILED(mrc) || mcount <= 0) continue;

            bool has_base_s2e = false;
            bool has_patch_s2e = false;
            bool has_aoc_s2e = false;
            uint64_t s2e_prog = 0;
            for (s32 m = 0; m < mcount; m++) {
                if (metas[m].storageID == 0) continue;
                u8 platform = 0;
                bool has_prog1 = false;
                bool is_meta04 = ((metas[m].application_id >> 56) == 0x04ULL);
                if (is_meta04 && !s2e_prog) {
                    s2e_prog = metas[m].application_id & ~0xFFFULL;
                }

                /* Reuse cached open NcmContentMetaDatabase handle per storageID */
                CachedNcmDb* slot = NULL;
                for (size_t k = 0; k < db_cache_count; k++) {
                    if (db_cache[k].storage_id == metas[m].storageID) {
                        slot = &db_cache[k];
                        break;
                    }
                }
                if (!slot && db_cache_count < (sizeof(db_cache) / sizeof(db_cache[0]))) {
                    slot = &db_cache[db_cache_count++];
                    slot->storage_id = metas[m].storageID;
                    slot->tried = true;
                    slot->open = R_SUCCEEDED(ncmOpenContentMetaDatabase(&slot->db, (NcmStorageId)metas[m].storageID));
                }

                NcmContentMetaDatabase temp_db;
                NcmContentMetaDatabase* active_db = NULL;
                bool close_temp = false;
                if (slot && slot->open) {
                    active_db = &slot->db;
                } else if (!slot) {
                    memset(&temp_db, 0, sizeof(temp_db));
                    if (R_SUCCEEDED(ncmOpenContentMetaDatabase(&temp_db, (NcmStorageId)metas[m].storageID))) {
                        active_db = &temp_db;
                        close_temp = true;
                    }
                }

                if (active_db) {
                    NcmContentMetaKey key;
                    memset(&key, 0, sizeof(key));
                    key.id = metas[m].application_id;
                    key.version = metas[m].version;
                    key.type = metas[m].meta_type;
                    key.install_type = NcmContentInstallType_Full;

                    if (R_FAILED(ncmContentMetaDatabaseGetPlatform(active_db, &platform, &key))) platform = 0;
                    if (key.type == NcmContentMetaType_Application || key.type == NcmContentMetaType_Patch) {
                        s32 written = 0;
                        if (R_SUCCEEDED(ncmContentMetaDatabaseListContentInfo(active_db, &written, cinfos, 32, &key, 0))) {
                            for (s32 c = 0; c < written; c++) {
                                if (cinfos[c].content_type == NcmContentType_Program && cinfos[c].id_offset > 0) {
                                    has_prog1 = true;
                                    break;
                                }
                            }
                        }
                    }
                    if (close_temp) ncmContentMetaDatabaseClose(&temp_db);
                }

                bool meta_is_s2e = is_meta04 || (platform != 0) || has_prog1;
                if (logf && (meta_is_s2e || metas[m].meta_type == NcmContentMetaType_AddOnContent)) {
                    fprintf(logf, "  [NCM META] app=%016llx meta=%016llx type=0x%x st=%u plat=%u p1=%d\n",
                            (unsigned long long)t->app_tid, (unsigned long long)metas[m].application_id,
                            metas[m].meta_type, metas[m].storageID, (unsigned)platform, has_prog1 ? 1 : 0);
                }
                if (metas[m].meta_type == NcmContentMetaType_Application && meta_is_s2e) {
                    has_base_s2e = true;
                } else if (metas[m].meta_type == NcmContentMetaType_Patch && meta_is_s2e) {
                    has_patch_s2e = true;
                } else if (metas[m].meta_type == NcmContentMetaType_AddOnContent &&
                           (is_meta04 || platform != 0)) {
                    has_aoc_s2e = true;
                }
            }

            /* Universal SW2 patches (type=0x81, plat=1) ship to ALL SW2 consoles even without the Upgrade Pack!
             * Only promote to S2E (0400...) when the base Application itself is S2E (cartridge) OR an actual
             * S2E Upgrade Pack AddOnContent (type=0x82, plat!=0 / 0400...) is installed alongside it. */
            if (has_base_s2e || (has_patch_s2e && has_aoc_s2e)) {
                t->is_s2e = true;
                t->is_switch1 = false;
                t->title_id = s2e_prog ? s2e_prog : ((t->app_tid & 0x00FFFFFFFFFFF000ULL) | 0x0400000000000000ULL);
                snprintf(t->title_id_str, sizeof(t->title_id_str), "%016llx", (unsigned long long)t->title_id);
                char sd_dir[256];
                snprintf(sd_dir, sizeof(sd_dir), "%s/contents/%s/games", SD_MOD_ROOT, t->title_id_str);
                t->has_sd_folder = dir_exists_simple(sd_dir);
                if (logf) fprintf(logf, "  [S2E CONFIRMED] %016llx -> %s (base=%d patch=%d aoc=%d)\n",
                                  (unsigned long long)t->app_tid, t->title_id_str,
                                  has_base_s2e ? 1 : 0, has_patch_s2e ? 1 : 0, has_aoc_s2e ? 1 : 0);
            } else if (has_patch_s2e && logf) {
                fprintf(logf, "  [S2E PATCH ONLY - NO UPGRADE PACK] %016llx stays SW1\n",
                        (unsigned long long)t->app_tid);
            }
        }
        for (size_t k = 0; k < db_cache_count; k++) {
            if (db_cache[k].open) ncmContentMetaDatabaseClose(&db_cache[k].db);
        }
        ncmExit();
    }

    bool resolved[VESPER_MAX_CONSOLE_TITLES];
    memset(resolved, 0, sizeof(resolved));

    /* Pass 2: Official Switch 2 batch API (handles FW 20/21 compressed NACP, Switch 2 Editions & cache) */
    batch_resolve_titles_v2(out, resolved, NsApplicationControlSource_Storage, logf);
    batch_resolve_titles_v2(out, resolved, NsApplicationControlSource_CacheOnly, logf);

    /* Pass 3: Per-title ControlData fallback (512 KiB buffer + raw DEFLATE decoder for TitlesDataFormat==1) */
    NsApplicationControlData* ctrl = (NsApplicationControlData*)calloc(1, CTRL_BUF_SIZE);
    NsApplicationControlData* ctrl_s2e = (!ncm_ok) ? (NsApplicationControlData*)calloc(1, CTRL_BUF_SIZE) : NULL;
    NacpLanguageEntry* inflate_buf = (NacpLanguageEntry*)calloc(32, sizeof(NacpLanguageEntry));

    for (size_t i = 0; i < out->count; i++) {
        VesperConsoleTitle* t = &out->titles[i];
        u64 actual_sz = 0;
        u64 query_tid = t->app_tid ? t->app_tid : t->title_id;
        bool got_ctrl = false;

        /* Only use acd_idx=1 fallback when NCM was unavailable (universal patches include acd_idx=1 without Upgrade Pack!) */
        if (!ncm_ok && t->is_switch1 && !t->is_s2e_sw1_shadow && ctrl && ctrl_s2e) {
            u64 s2e_sz = 0;
            u32 unk = 0;
            Result r_s2e = nsGetApplicationControlData2(NsApplicationControlSource_Storage, query_tid,
                                                        ctrl_s2e, CTRL_BUF_SIZE, 0, 1, &s2e_sz, &unk);
            bool got_base = fetch_control_data(query_tid, ctrl, CTRL_BUF_SIZE, &actual_sz, resolved[i] ? NULL : logf);
            if (R_SUCCEEDED(r_s2e) && s2e_sz >= sizeof(NacpStruct) &&
                (!got_base || memcmp(&ctrl_s2e->nacp, &ctrl->nacp, sizeof(NacpStruct)) != 0)) {
                t->is_s2e = true;
                t->is_switch1 = false;
                t->title_id = (t->app_tid & 0x00FFFFFFFFFFF000ULL) | 0x0400000000000000ULL;
                snprintf(t->title_id_str, sizeof(t->title_id_str), "%016llx", (unsigned long long)t->title_id);
                char sd_dir[256];
                snprintf(sd_dir, sizeof(sd_dir), "%s/contents/%s/games", SD_MOD_ROOT, t->title_id_str);
                t->has_sd_folder = dir_exists_simple(sd_dir);
                memcpy(ctrl, ctrl_s2e, (size_t)(s2e_sz < CTRL_BUF_SIZE ? s2e_sz : CTRL_BUF_SIZE));
                actual_sz = s2e_sz;
                got_ctrl = true;
                resolved[i] = false; /* Prefer the Switch 2 Edition NACP title! */
                if (logf) fprintf(logf, "  [S2E ACD1] %016llx -> %s\n", (unsigned long long)t->app_tid, t->title_id_str);
            } else {
                got_ctrl = got_base;
            }
        } else if (t->is_s2e && ctrl) {
            u64 s2e_sz = 0;
            u32 unk = 0;
            if (R_SUCCEEDED(nsGetApplicationControlData2(NsApplicationControlSource_Storage, query_tid,
                                                         ctrl, CTRL_BUF_SIZE, 0, 1, &s2e_sz, &unk)) &&
                s2e_sz >= sizeof(NacpStruct)) {
                actual_sz = s2e_sz;
                got_ctrl = true;
                resolved[i] = false; /* Prefer the Switch 2 Edition NACP title! */
            } else {
                got_ctrl = fetch_control_data(query_tid, ctrl, CTRL_BUF_SIZE, &actual_sz, resolved[i] ? NULL : logf);
            }
        } else if (ctrl) {
            got_ctrl = fetch_control_data(query_tid, ctrl, CTRL_BUF_SIZE, &actual_sz, resolved[i] ? NULL : logf);
        }

        if (got_ctrl) {
            t->logo_handling = (int8_t)ctrl->nacp.logo_handling;
            uint64_t save_bytes = ctrl->nacp.user_account_save_data_size;
            if (ctrl->nacp.user_account_save_data_size_max > save_bytes) {
                save_bytes = ctrl->nacp.user_account_save_data_size_max;
            }
            t->save_mb  = (uint32_t)((save_bytes + (1024ULL * 1024ULL - 1)) / (1024ULL * 1024ULL));
            t->cache_mb = (uint32_t)((ctrl->nacp.cache_storage_size + (1024ULL * 1024ULL - 1)) / (1024ULL * 1024ULL));
            t->bcat_mb  = (uint32_t)((ctrl->nacp.bcat_delivery_cache_storage_size + (1024ULL * 1024ULL - 1)) / (1024ULL * 1024ULL));
            t->temp_mb  = (uint32_t)((ctrl->nacp.temporary_storage_size + (1024ULL * 1024ULL - 1)) / (1024ULL * 1024ULL));
            t->device_save_mb = (uint32_t)((ctrl->nacp.device_save_data_size + (1024ULL * 1024ULL - 1)) / (1024ULL * 1024ULL));
            t->startup_user_account = ctrl->nacp.startup_user_account;
            t->video_capture = ctrl->nacp.video_capture;
            t->supported_lang_flag = ctrl->nacp.supported_language_flag;
            t->has_local_comm = (ctrl->nacp.local_communication_id[0] != 0);

            if (t->logo_handling == 0 && t->save_mb >= 16) t->host_grade = 2;
            else if (t->save_mb >= 4) t->host_grade = 1;
            else t->host_grade = 0;

            if (actual_sz > sizeof(NacpStruct) + 32) {
                size_t icon_len = (size_t)(actual_sz - sizeof(NacpStruct));
                if (icon_len > CTRL_BUF_SIZE - sizeof(NacpStruct)) {
                    icon_len = CTRL_BUF_SIZE - sizeof(NacpStruct);
                }
                t->icon_rgba = vesper_jpeg_decode_thumb(ctrl->icon, icon_len, VESPER_ICON_SZ, VESPER_ICON_SZ);
            }

            if (!resolved[i]) {
                if (extract_nacp_title(&ctrl->nacp, pref_lang, set_ok, inflate_buf, t->name, sizeof(t->name))) {
                    resolved[i] = true;
                } else if (logf) {
                    fprintf(logf, "  [NACP_EMPTY] %s fmt=%u csz=%u\n",
                            t->title_id_str, ctrl->nacp.titles_data_format,
                            (unsigned)ctrl->nacp.lang_data.compressed_data.buffer_size);
                }
            }
        }
        if (!resolved[i]) {
            char tid_tmp[17];
            memcpy(tid_tmp, t->title_id_str, sizeof(tid_tmp));
            snprintf(t->name, sizeof(t->name), "%s Title %s",
                     t->is_switch1 ? "Switch 1" : "Switch 2", tid_tmp);
        }

        if (t->is_switch1 && strcmp(out->selected_sw1_str, t->title_id_str) == 0) {
            snprintf(out->selected_sw1_name, sizeof(out->selected_sw1_name), "%s", t->name);
        } else if (t->is_s2e && strcmp(out->selected_s2e_str, t->title_id_str) == 0) {
            snprintf(out->selected_s2e_name, sizeof(out->selected_s2e_name), "%s", t->name);
        } else if (t->is_s2e && out->selected_s2e_tid == 0 && strcmp(out->selected_sw2_str, t->title_id_str) == 0) {
            /* Migrate an S2E title previously saved in sw2= into the dedicated s2e= slot */
            out->selected_s2e_tid = t->title_id;
            snprintf(out->selected_s2e_str, sizeof(out->selected_s2e_str), "%s", t->title_id_str);
            snprintf(out->selected_s2e_name, sizeof(out->selected_s2e_name), "%s", t->name);
            out->selected_sw2_tid = 0;
            out->selected_sw2_str[0] = '\0';
            out->selected_sw2_name[0] = '\0';
        } else if (!t->is_switch1 && !t->is_s2e && strcmp(out->selected_sw2_str, t->title_id_str) == 0) {
            snprintf(out->selected_sw2_name, sizeof(out->selected_sw2_name), "%s", t->name);
        }
    }

    if (logf) {
        size_t ok_cnt = 0;
        for (size_t i = 0; i < out->count; i++) if (resolved[i]) ok_cnt++;
        fprintf(logf, "Resolved %zu / %zu title names.\n", ok_cnt, out->count);
        fclose(logf);
    }

    free(inflate_buf);
    free(ctrl_s2e);
    free(ctrl);
    if (set_ok) setExit();
    nsExit();

    if (out->count > 1) {
        qsort(out->titles, out->count, sizeof(VesperConsoleTitle), cmp_titles_ci);
    }
}

bool vesper_console_select_host(VesperConsoleCatalog* cat, const VesperConsoleTitle* title,
                                char* err_buf, size_t err_len) {
    if (!cat || !title) {
        snprintf(err_buf, err_len, "Invalid host selection.");
        return false;
    }

    char games_dir[256];
    snprintf(games_dir, sizeof(games_dir), "%s/contents/%s/games", SD_MOD_ROOT, title->title_id_str);
    if (!mkdir_p_verified(games_dir, err_buf, err_len)) {
        return false;
    }

    /* Write a small marker file inside games/ so the directory is flushed & visible in all FTP/file managers */
    char info_path[300];
    snprintf(info_path, sizeof(info_path), "%s/HOST_INFO.txt", games_dir);
    FILE* hf = fopen(info_path, "w");
    if (hf) {
        fprintf(hf, "KaiVesper %s Host\n", title->is_switch1 ? "Switch 1" : "Switch 2");
        fprintf(hf, "Name: %s\n", title->name);
        fprintf(hf, "Title ID: %s\n\n", title->title_id_str);
        fprintf(hf, "Put each game in its own subfolder here:\n");
        fprintf(hf, "  %s/<game_name>/exefs/\n", games_dir);
        fprintf(hf, "  %s/<game_name>/romfs/  (or romfs.bin)\n", games_dir);
        fflush(hf);
        fclose(hf);
    }

    /* Also create universal sw1/ or sw2/ drop-in folder */
    char univ_dir[256];
    snprintf(univ_dir, sizeof(univ_dir), "%s/%s", SD_MOD_ROOT, title->is_switch1 ? "sw1" : "sw2");
    mkdir_p_verified(univ_dir, NULL, 0);

    if (title->is_switch1) {
        cat->selected_sw1_tid = title->title_id;
        snprintf(cat->selected_sw1_str, sizeof(cat->selected_sw1_str), "%s", title->title_id_str);
        snprintf(cat->selected_sw1_name, sizeof(cat->selected_sw1_name), "%s", title->name);
    } else if (title->is_s2e) {
        cat->selected_s2e_tid = title->title_id;
        snprintf(cat->selected_s2e_str, sizeof(cat->selected_s2e_str), "%s", title->title_id_str);
        snprintf(cat->selected_s2e_name, sizeof(cat->selected_s2e_name), "%s", title->name);
    } else {
        cat->selected_sw2_tid = title->title_id;
        snprintf(cat->selected_sw2_str, sizeof(cat->selected_sw2_str), "%s", title->title_id_str);
        snprintf(cat->selected_sw2_name, sizeof(cat->selected_sw2_name), "%s", title->name);
    }

    if (!save_host_prefs(cat, err_buf, err_len)) {
        return false;
    }

    for (size_t i = 0; i < cat->count; i++) {
        if (cat->titles[i].title_id == title->title_id) {
            cat->titles[i].has_sd_folder = true;
            break;
        }
    }
    return true;
}

const VesperConsoleTitle* vesper_console_find(const VesperConsoleCatalog* cat, const char* title_id_str) {
    if (!cat || !title_id_str || !title_id_str[0]) return NULL;
    for (size_t i = 0; i < cat->count; i++) {
        if (strcmp(cat->titles[i].title_id_str, title_id_str) == 0) {
            return &cat->titles[i];
        }
    }
    return NULL;
}

uint64_t vesper_console_app_tid(const VesperConsoleCatalog* cat, uint64_t host_tid) {
    if (!cat || host_tid == 0) return host_tid;
    for (size_t i = 0; i < cat->count; i++) {
        if (cat->titles[i].title_id == host_tid && cat->titles[i].app_tid != 0) {
            return cat->titles[i].app_tid;
        }
    }
    return host_tid;
}

VesperCompatResult vesper_eval_host_compat(const VesperProfile* p, const VesperConsoleTitle* host,
                                           bool is_switch1, bool standin_on, bool sd_saves_on) {
    VesperCompatResult res;
    res.level = 2;
    snprintf(res.reason, sizeof(res.reason), "Host Ready");
    if (!p) return res;

    if (!host) {
        res.level = 1;
        snprintf(res.reason, sizeof(res.reason), p->is_s2e_game ? "Select S2E Host in Hosts tab" : "Select Host in Hosts tab");
        return res;
    }

    /* Hard red checks */
    if (host->is_switch1 != is_switch1) {
        res.level = 0;
        snprintf(res.reason, sizeof(res.reason), "Wrong Gen (%s vs %s)",
                 is_switch1 ? "SW1" : "SW2", host->is_switch1 ? "SW1" : "SW2");
        return res;
    }
    if (!is_switch1 && p->is_s2e_game && !host->is_s2e) {
        res.level = 0;
        snprintf(res.reason, sizeof(res.reason), "Needs S2E Host (Switch 2 Ed.)");
        return res;
    }
    if (!is_switch1 && !p->is_s2e_game && host->is_s2e) {
        if (standin_on && sd_saves_on) {
            res.level = 1;
            snprintf(res.reason, sizeof(res.reason), "S2E Host (AOC isolated by Stand-in)");
            return res;
        }
        res.level = 0;
        snprintf(res.reason, sizeof(res.reason), "Needs native SW2 Host (or Stand-in)");
        return res;
    }
    if (!sd_saves_on && p->req_save_mb > 0 && host->save_mb == 0 && host->logo_handling >= 0) {
        res.level = 0;
        snprintf(res.reason, sizeof(res.reason), "Host has no Save quota");
        return res;
    }
    if (!sd_saves_on && p->req_cache_mb > 0 && host->cache_mb == 0 && host->logo_handling >= 0) {
        res.level = 0;
        snprintf(res.reason, sizeof(res.reason), "Needs Cache (%uMB)", (unsigned)p->req_cache_mb);
        return res;
    }

    /* Amber checks (warnings / actionable notes) */
    if (!standin_on && host->logo_handling == 1 && p->enabled_patch_count == 0 && p->has_exefs_dir) {
        res.level = 1;
        snprintf(res.reason, sizeof(res.reason), "Manual Logo: enable Stand-in or Prep");
        return res;
    }
    if (!standin_on && host->startup_user_account == 0 && host->logo_handling >= 0 && p->req_save_mb > 0) {
        res.level = 1;
        snprintf(res.reason, sizeof(res.reason), "No User Selector: enable Stand-in");
        return res;
    }
    if (host->startup_user_account == 2 && host->logo_handling >= 0) {
        res.level = 1;
        snprintf(res.reason, sizeof(res.reason), "Host requires NSO/Online Auth");
        return res;
    }
    if (!is_switch1 && p->has_exefs_dir && !p->has_meta_bin) {
        res.level = 1;
        snprintf(res.reason, sizeof(res.reason), "No meta.bin: run Prep patch");
        return res;
    }
    if (!sd_saves_on && p->req_save_mb > 0 && host->save_mb > 0 && p->req_save_mb > host->save_mb) {
        res.level = 1;
        snprintf(res.reason, sizeof(res.reason), "Save %uMB > Host %uMB",
                 (unsigned)p->req_save_mb, (unsigned)host->save_mb);
        return res;
    }
    if (!standin_on && p->req_ldn && !host->has_local_comm && host->logo_handling >= 0) {
        res.level = 1;
        snprintf(res.reason, sizeof(res.reason), "SAC: ldn (no LocalComm)");
        return res;
    }
    if (!standin_on && p->req_bcat_mb > 0 && host->bcat_mb == 0 && host->logo_handling >= 0) {
        res.level = 1;
        snprintf(res.reason, sizeof(res.reason), "SAC: bcat not in Host");
        return res;
    }
    if (!standin_on && p->sac_special[0]) {
        res.level = 1;
        snprintf(res.reason, sizeof(res.reason), "SAC: %.44s", p->sac_special);
        return res;
    }

    /* Green! */
    if (standin_on && sd_saves_on) {
        snprintf(res.reason, sizeof(res.reason), p->aoc_count > 0 ? "Stand-in + SD-Save + AOC" : "Stand-in + SD-Save");
    } else if (standin_on) {
        snprintf(res.reason, sizeof(res.reason), "Compatible (Stand-in)");
    } else if (host->logo_handling == 0) {
        snprintf(res.reason, sizeof(res.reason), "Compatible (Auto Logo)");
    } else if (host->logo_handling == 1 && p->enabled_patch_count > 0) {
        snprintf(res.reason, sizeof(res.reason), "Compatible (Logo Patched)");
    } else {
        snprintf(res.reason, sizeof(res.reason), "Host Ready");
    }
    return res;
}

const char* vesper_console_lookup_name(const VesperConsoleCatalog* cat, const char* title_id_str) {
    if (!cat || !title_id_str || !title_id_str[0]) return NULL;
    for (size_t i = 0; i < cat->count; i++) {
        if (strcmp(cat->titles[i].title_id_str, title_id_str) == 0) {
            return cat->titles[i].name;
        }
    }
    if (strcmp(cat->selected_sw1_str, title_id_str) == 0 && cat->selected_sw1_name[0]) return cat->selected_sw1_name;
    if (strcmp(cat->selected_sw2_str, title_id_str) == 0 && cat->selected_sw2_name[0]) return cat->selected_sw2_name;
    if (strcmp(cat->selected_s2e_str, title_id_str) == 0 && cat->selected_s2e_name[0]) return cat->selected_s2e_name;
    return NULL;
}

size_t vesper_console_filter(const VesperConsoleCatalog* cat, HostFilterMode mode,
                             size_t* out_indices, size_t max_out) {
    if (!cat || !out_indices || max_out == 0) return 0;
    size_t n = 0;
    for (size_t i = 0; i < cat->count && n < max_out; i++) {
        /* Skip dead 0100... shadow when its 0400... Switch 2 Edition upgrade is installed */
        if (cat->titles[i].is_s2e_sw1_shadow) continue;
        if (mode == HOST_FILTER_SW1 && !cat->titles[i].is_switch1) continue;
        if (mode == HOST_FILTER_SW2 && (cat->titles[i].is_switch1 || cat->titles[i].is_s2e)) continue;
        if (mode == HOST_FILTER_S2E && !cat->titles[i].is_s2e) continue;
        out_indices[n++] = i;
    }
    return n;
}
