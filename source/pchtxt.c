/* SPDX-License-Identifier: GPL-2.0-only */
/* IPSwitch .pchtxt -> IPS32 compiler for KaiVesper (runs natively on Switch 2). */
#include "pchtxt.h"

#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

typedef struct {
    uint32_t offset;
    uint8_t* data;
    uint16_t len;
} PchRec;

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static char* trim_ws(char* s) {
    while (*s && isspace((unsigned char)*s)) s++;
    size_t n = strlen(s);
    while (n > 0 && isspace((unsigned char)s[n - 1])) s[--n] = '\0';
    return s;
}

static void strip_comment(char* s) {
    bool in_str = false;
    for (char* p = s; *p; p++) {
        if (*p == '"' && (p == s || *(p - 1) != '\\')) {
            in_str = !in_str;
        } else if (!in_str && p[0] == '/' && p[1] == '/') {
            *p = '\0';
            break;
        }
    }
}

static void free_recs(PchRec* recs, size_t count) {
    for (size_t i = 0; i < count; i++) free(recs[i].data);
    free(recs);
}

static bool parse_u32_auto(const char* s, uint32_t* out) {
    if (!s || !*s) return false;
    char* end = NULL;
    int base = (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) ? 16 : 10;
    unsigned long v = strtoul(s, &end, base);
    if (end == s) return false;
    *out = (uint32_t)v;
    return true;
}

bool vesper_pchtxt_convert_to_ips32(const char* pchtxt_path, const char* out_dir,
                                    char* out_ips_path, size_t out_ips_len) {
    if (!pchtxt_path || !out_dir) return false;
    struct stat src_st;
    if (stat(pchtxt_path, &src_st) != 0 || !S_ISREG(src_st.st_mode)) return false;

    FILE* f = fopen(pchtxt_path, "r");
    if (!f) return false;

    char nsobid[65] = {0};
    uint32_t offset_shift = 0;
    bool enabled = false;

    PchRec* recs = NULL;
    size_t rec_count = 0;
    size_t rec_cap = 0;

    char line[1024];
    while (fgets(line, sizeof(line), f)) {
        size_t raw_len = strlen(line);
        if (raw_len == sizeof(line) - 1 && line[raw_len - 1] != '\n' && !feof(f)) {
            /* Line exceeded 1023 bytes — reject truncated .pchtxt line rather than splicing */
            fclose(f);
            free_recs(recs, rec_count);
            return false;
        }
        strip_comment(line);
        char* s = trim_ws(line);
        if (!*s) continue;

        if (strncmp(s, "@nsobid-", 8) == 0) {
            const char* id = s + 8;
            size_t len = 0;
            while (id[len] && !isspace((unsigned char)id[len]) && len < 64) {
                if (hex_val(id[len]) < 0) break;
                nsobid[len] = (char)tolower((unsigned char)id[len]);
                len++;
            }
            nsobid[len] = '\0';
            /* Fast early-exit BEFORE parsing the rest of the file if .disabled or up-to-date .ips32 exists */
            if (len >= 16 && (len & 1) == 0) {
                char early_ips[512];
                char early_dis[528];
                snprintf(early_ips, sizeof(early_ips), "%s/%s.ips32", out_dir, nsobid);
                snprintf(early_dis, sizeof(early_dis), "%s/%s.ips32.disabled", out_dir, nsobid);
                struct stat st_chk;
                if (stat(early_dis, &st_chk) == 0 && S_ISREG(st_chk.st_mode)) {
                    if (out_ips_path && out_ips_len) snprintf(out_ips_path, out_ips_len, "%s", early_ips);
                    fclose(f);
                    free_recs(recs, rec_count);
                    return true;
                }
                if (stat(early_ips, &st_chk) == 0 && S_ISREG(st_chk.st_mode) &&
                    st_chk.st_size >= 9 && st_chk.st_mtime >= src_st.st_mtime) {
                    if (out_ips_path && out_ips_len) snprintf(out_ips_path, out_ips_len, "%s", early_ips);
                    fclose(f);
                    free_recs(recs, rec_count);
                    return true;
                }
            }
            continue;
        }
        if (strcmp(s, "@enabled") == 0) { enabled = true; continue; }
        if (strcmp(s, "@disabled") == 0) { enabled = false; continue; }
        if (strcmp(s, "@stop") == 0) break;
        if (strncmp(s, "@flag", 5) == 0 && isspace((unsigned char)s[5])) {
            char* p = trim_ws(s + 5);
            if (strncmp(p, "offset_shift", 12) == 0 && isspace((unsigned char)p[12])) {
                uint32_t sh = 0;
                if (parse_u32_auto(trim_ws(p + 12), &sh)) offset_shift = sh;
            }
            continue;
        }
        if (s[0] == '@' || !enabled) continue;

        /* Parse "<hex_offset> <hex_bytes | \"string\">" */
        char* sp = s;
        while (*sp && !isspace((unsigned char)*sp)) sp++;
        if (!*sp) continue;
        *sp = '\0';
        char* val_str = trim_ws(sp + 1);
        if (!*val_str) continue;

        /* Offset is always hex in IPSwitch .pchtxt (optionally prefixed with 0x) */
        const char* off_s = s;
        if (off_s[0] == '0' && (off_s[1] == 'x' || off_s[1] == 'X')) off_s += 2;
        if (!*off_s) continue;
        bool valid_off = true;
        for (const char* q = off_s; *q; q++) {
            if (hex_val(*q) < 0) { valid_off = false; break; }
        }
        if (!valid_off) continue;
        uint32_t off = (uint32_t)strtoul(off_s, NULL, 16) + offset_shift;
        /* IPS32 reserves 0x45454F46 ("EEOF") as the end-of-file sentinel */
        if (off == 0x45454F46u) {
            fclose(f);
            free_recs(recs, rec_count);
            return false;
        }

        uint8_t payload[512];
        size_t plen = 0;
        if (val_str[0] == '"') {
            const char* p = val_str + 1;
            for (; *p && *p != '"'; p++) {
                if (plen >= sizeof(payload)) {
                    fclose(f);
                    free_recs(recs, rec_count);
                    return false;
                }
                if (*p == '\\' && p[1]) {
                    p++;
                    if (*p == 'n') payload[plen++] = '\n';
                    else if (*p == 'r') payload[plen++] = '\r';
                    else if (*p == 't') payload[plen++] = '\t';
                    else if (*p == '0') payload[plen++] = '\0';
                    else payload[plen++] = (uint8_t)*p;
                } else {
                    payload[plen++] = (uint8_t)*p;
                }
            }
            if (*p != '"') {
                fclose(f);
                free_recs(recs, rec_count);
                return false;
            }
        } else {
            /* Strip optional 0x prefix and any internal spaces */
            const char* p = val_str;
            if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) p += 2;
            int hi = -1;
            bool ok_hex = true;
            for (; *p; p++) {
                if (isspace((unsigned char)*p)) continue;
                int v = hex_val(*p);
                if (v < 0) { ok_hex = false; break; }
                if (hi < 0) {
                    hi = v;
                } else {
                    if (plen >= sizeof(payload)) {
                        fclose(f);
                        free_recs(recs, rec_count);
                        return false;
                    }
                    payload[plen++] = (uint8_t)((hi << 4) | v);
                    hi = -1;
                }
            }
            if (!ok_hex || hi >= 0 || plen == 0) continue;
        }

        if (plen == 0 || plen > 0xFFFFu) continue;
        if (rec_count == rec_cap) {
            size_t ncap = rec_cap ? rec_cap * 2 : 32;
            PchRec* nr = (PchRec*)realloc(recs, ncap * sizeof(PchRec));
            if (!nr) { fclose(f); free_recs(recs, rec_count); return false; }
            recs = nr;
            rec_cap = ncap;
        }
        uint8_t* copy = (uint8_t*)malloc(plen);
        if (!copy) { fclose(f); free_recs(recs, rec_count); return false; }
        memcpy(copy, payload, plen);
        recs[rec_count].offset = off;
        recs[rec_count].data = copy;
        recs[rec_count].len = (uint16_t)plen;
        rec_count++;
    }
    fclose(f);

    size_t bid_len = strlen(nsobid);
    if (bid_len < 16 || (bid_len & 1) != 0 || rec_count == 0) {
        free_recs(recs, rec_count);
        return false;
    }

    /* Ensure out_dir exists */
    mkdir(out_dir, 0777);

    char ips_path[512];
    char dis_path[528];
    snprintf(ips_path, sizeof(ips_path), "%s/%s.ips32", out_dir, nsobid);
    snprintf(dis_path, sizeof(dis_path), "%s/%s.ips32.disabled", out_dir, nsobid);

    if (out_ips_path && out_ips_len) snprintf(out_ips_path, out_ips_len, "%s", ips_path);

    /* Respect user's OFF toggle if .ips32.disabled already exists */
    struct stat st_dis;
    if (stat(dis_path, &st_dis) == 0 && S_ISREG(st_dis.st_mode)) {
        free_recs(recs, rec_count);
        return true;
    }

    /* Skip rewrite if .ips32 already exists and is at least as new as .pchtxt */
    struct stat st_ips;
    if (stat(ips_path, &st_ips) == 0 && S_ISREG(st_ips.st_mode) &&
        st_ips.st_size >= 9 && st_ips.st_mtime >= src_st.st_mtime) {
        free_recs(recs, rec_count);
        return true;
    }

    char tmp_path[528];
    char old_path[528];
    snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", ips_path);
    snprintf(old_path, sizeof(old_path), "%s.old", ips_path);
    unlink(tmp_path);

    FILE* out = fopen(tmp_path, "wb");
    if (!out) {
        free_recs(recs, rec_count);
        return false;
    }
    bool wok = (fwrite("IPS32", 1, 5, out) == 5);
    for (size_t i = 0; i < rec_count && wok; i++) {
        uint8_t hdr[6];
        hdr[0] = (uint8_t)((recs[i].offset >> 24) & 0xFF);
        hdr[1] = (uint8_t)((recs[i].offset >> 16) & 0xFF);
        hdr[2] = (uint8_t)((recs[i].offset >> 8) & 0xFF);
        hdr[3] = (uint8_t)(recs[i].offset & 0xFF);
        hdr[4] = (uint8_t)((recs[i].len >> 8) & 0xFF);
        hdr[5] = (uint8_t)(recs[i].len & 0xFF);
        if (fwrite(hdr, 1, 6, out) != 6 ||
            fwrite(recs[i].data, 1, recs[i].len, out) != recs[i].len) {
            wok = false;
        }
    }
    if (wok && fwrite("EEOF", 1, 4, out) != 4) wok = false;
    if (wok && fflush(out) != 0) wok = false;
    if (fclose(out) != 0) wok = false;
    free_recs(recs, rec_count);

    if (!wok) {
        unlink(tmp_path);
        return false;
    }

    struct stat exist_st;
    bool had_old = false;
    if (stat(ips_path, &exist_st) == 0) {
        unlink(old_path);
        if (rename(ips_path, old_path) == 0) {
            had_old = true;
        } else {
            unlink(tmp_path);
            return false;
        }
    }
    if (rename(tmp_path, ips_path) != 0) {
        unlink(tmp_path);
        if (had_old) rename(old_path, ips_path);
        return false;
    }
    if (had_old) unlink(old_path);
    return true;
}
