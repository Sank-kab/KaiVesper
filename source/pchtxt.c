/* SPDX-License-Identifier: GPL-2.0-only */
/* IPSwitch .pchtxt -> IPS32 compiler for KaiVesper (runs natively on Switch 2). */
#include "pchtxt.h"

#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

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

        uint8_t payload[512];
        size_t plen = 0;
        if (val_str[0] == '"') {
            for (const char* p = val_str + 1; *p && *p != '"' && plen < sizeof(payload); p++) {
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
                    if (plen < sizeof(payload)) payload[plen++] = (uint8_t)((hi << 4) | v);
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

    FILE* out = fopen(ips_path, "wb");
    if (!out) {
        free_recs(recs, rec_count);
        return false;
    }
    fwrite("IPS32", 1, 5, out);
    for (size_t i = 0; i < rec_count; i++) {
        uint8_t hdr[6];
        hdr[0] = (uint8_t)((recs[i].offset >> 24) & 0xFF);
        hdr[1] = (uint8_t)((recs[i].offset >> 16) & 0xFF);
        hdr[2] = (uint8_t)((recs[i].offset >> 8) & 0xFF);
        hdr[3] = (uint8_t)(recs[i].offset & 0xFF);
        hdr[4] = (uint8_t)((recs[i].len >> 8) & 0xFF);
        hdr[5] = (uint8_t)(recs[i].len & 0xFF);
        fwrite(hdr, 1, 6, out);
        fwrite(recs[i].data, 1, recs[i].len, out);
    }
    fwrite("EEOF", 1, 4, out);
    fflush(out);
    fclose(out);
    free_recs(recs, rec_count);
    return true;
}
