/* SPDX-License-Identifier: GPL-2.0-only */
#include "host_audit.h"

#include <kaihen.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <switch.h>
#include <time.h>

#define AUDIT_OUT_PATH "sdmc:/vesper/host_npdm_audit.txt"
#define ERPT_MAX_LIST  50u

typedef struct {
    u8 id[20];
} AuditErptId;

typedef struct {
    u32 type;
    AuditErptId id;
    u8 meta_data[0x20];
    u32 flags;
    u32 pad;
    s64 timestamp_user;
    s64 timestamp_network;
    s64 report_size;
    u64 reserved[3];
} AuditRawReportInfo;

typedef struct {
    u32 report_count;
    u32 pad;
    AuditRawReportInfo reports[ERPT_MAX_LIST];
} AuditRawReportList;

_Static_assert(sizeof(AuditRawReportInfo) == 0x70, "AuditRawReportInfo size");
_Static_assert(sizeof(AuditRawReportList) == 0x15E8, "AuditRawReportList size");

static AuditRawReportList g_erpt_list;
static u8 g_erpt_read_chunk[0x2000];
static u8 g_erpt_msg[0x8000];

static Result open_service_from_sm(Service* sm_srv, const char* name, Service* out_srv) {
    u64 name64 = 0;
    for (size_t i = 0; i < 8 && name[i]; i++) {
        name64 |= ((u64)(u8)name[i]) << (8u * i);
    }
    Handle h = INVALID_HANDLE;
    Result rc = serviceDispatchIn(sm_srv, 1, name64,
        .out_handle_attrs = { SfOutHandleAttr_HipcMove },
        .out_handles = &h);
    if (R_FAILED(rc)) return rc;
    serviceCreate(out_srv, h);
    return 0;
}

/* --- Minimal read-only MessagePack scanner for erpt:r crash reports --- */

typedef struct {
    const u8* data;
    size_t len;
    size_t pos;
} MpR;

static bool mpr_u8(MpR* r, u8* v) {
    if (r->pos + 1 > r->len) return false;
    *v = r->data[r->pos++];
    return true;
}
static bool mpr_be16(MpR* r, u16* v) {
    if (r->pos + 2 > r->len) return false;
    *v = ((u16)r->data[r->pos] << 8) | r->data[r->pos + 1];
    r->pos += 2;
    return true;
}
static bool mpr_be32(MpR* r, u32* v) {
    if (r->pos + 4 > r->len) return false;
    *v = ((u32)r->data[r->pos] << 24) | ((u32)r->data[r->pos + 1] << 16) |
         ((u32)r->data[r->pos + 2] << 8) | r->data[r->pos + 3];
    r->pos += 4;
    return true;
}
static bool mpr_be64(MpR* r, u64* v) {
    u32 hi = 0, lo = 0;
    if (!mpr_be32(r, &hi) || !mpr_be32(r, &lo)) return false;
    *v = ((u64)hi << 32) | lo;
    return true;
}
static bool mpr_skip(MpR* r, size_t n) {
    if (n > r->len - r->pos) return false;
    r->pos += n;
    return true;
}

static bool mpr_skip_val(MpR* r, int depth) {
    if (depth > 8) return false;
    u8 b = 0;
    if (!mpr_u8(r, &b)) return false;
    if (b <= 0x7Fu || b >= 0xE0u) return true;
    if (b >= 0x80u && b <= 0x8Fu) {
        for (u32 i = 0; i < (u32)(b & 0xFu); i++)
            if (!mpr_skip_val(r, depth + 1) || !mpr_skip_val(r, depth + 1)) return false;
        return true;
    }
    if (b >= 0x90u && b <= 0x9Fu) {
        for (u32 i = 0; i < (u32)(b & 0xFu); i++)
            if (!mpr_skip_val(r, depth + 1)) return false;
        return true;
    }
    if (b >= 0xA0u && b <= 0xBFu) return mpr_skip(r, b & 0x1Fu);
    switch (b) {
        case 0xC0: case 0xC2: case 0xC3: return true;
        case 0xC4: case 0xD9: { u8 n = 0; return mpr_u8(r, &n) && mpr_skip(r, n); }
        case 0xC5: case 0xDA: { u16 n = 0; return mpr_be16(r, &n) && mpr_skip(r, n); }
        case 0xC6: case 0xDB: { u32 n = 0; return mpr_be32(r, &n) && mpr_skip(r, n); }
        case 0xCA: case 0xCE: case 0xD2: return mpr_skip(r, 4);
        case 0xCB: case 0xCF: case 0xD3: return mpr_skip(r, 8);
        case 0xCC: case 0xD0: return mpr_skip(r, 1);
        case 0xCD: case 0xD1: return mpr_skip(r, 2);
        case 0xD4: return mpr_skip(r, 2);
        case 0xD5: return mpr_skip(r, 3);
        case 0xD6: return mpr_skip(r, 5);
        case 0xD7: return mpr_skip(r, 9);
        case 0xD8: return mpr_skip(r, 17);
        case 0xC7: { u8 n = 0; return mpr_u8(r, &n) && mpr_skip(r, (size_t)n + 1); }
        case 0xC8: { u16 n = 0; return mpr_be16(r, &n) && mpr_skip(r, (size_t)n + 1); }
        case 0xC9: { u32 n = 0; return mpr_be32(r, &n) && mpr_skip(r, (size_t)n + 1); }
        case 0xDC: {
            u16 n = 0; if (!mpr_be16(r, &n)) return false;
            for (u32 i = 0; i < n; i++) if (!mpr_skip_val(r, depth + 1)) return false;
            return true;
        }
        case 0xDD: {
            u32 n = 0; if (!mpr_be32(r, &n) || n > 65536u) return false;
            for (u32 i = 0; i < n; i++) if (!mpr_skip_val(r, depth + 1)) return false;
            return true;
        }
        case 0xDE: {
            u16 n = 0; if (!mpr_be16(r, &n)) return false;
            for (u32 i = 0; i < n; i++)
                if (!mpr_skip_val(r, depth + 1) || !mpr_skip_val(r, depth + 1)) return false;
            return true;
        }
        case 0xDF: {
            u32 n = 0; if (!mpr_be32(r, &n) || n > 65536u) return false;
            for (u32 i = 0; i < n; i++)
                if (!mpr_skip_val(r, depth + 1) || !mpr_skip_val(r, depth + 1)) return false;
            return true;
        }
        default: return false;
    }
}

static bool mpr_str(MpR* r, char* out, size_t cap) {
    u8 b = 0;
    if (!mpr_u8(r, &b)) return false;
    u32 slen = 0;
    if (b >= 0xA0u && b <= 0xBFu) slen = b & 0x1Fu;
    else if (b == 0xD9u) { u8 n = 0; if (!mpr_u8(r, &n)) return false; slen = n; }
    else if (b == 0xDAu) { u16 n = 0; if (!mpr_be16(r, &n)) return false; slen = n; }
    else if (b == 0xDBu) { if (!mpr_be32(r, &slen)) return false; }
    else { r->pos--; return false; }
    if (slen > r->len - r->pos) return false;
    size_t cpy = slen < cap - 1 ? slen : cap - 1;
    for (size_t i = 0; i < cpy; i++) {
        u8 ch = r->data[r->pos + i];
        out[i] = (ch >= 0x20 && ch < 0x7F) ? (char)ch : '?';
    }
    out[cpy] = '\0';
    r->pos += slen;
    return true;
}

static bool mpr_u64(MpR* r, u64* out) {
    u8 b = 0;
    if (!mpr_u8(r, &b)) return false;
    if (b <= 0x7Fu) { *out = b; return true; }
    if (b == 0xCCu) { u8 v = 0; if (!mpr_u8(r, &v)) return false; *out = v; return true; }
    if (b == 0xCDu) { u16 v = 0; if (!mpr_be16(r, &v)) return false; *out = v; return true; }
    if (b == 0xCEu) { u32 v = 0; if (!mpr_be32(r, &v)) return false; *out = v; return true; }
    if (b == 0xCFu || b == 0xD3u) return mpr_be64(r, out);
    r->pos--;
    return false;
}

static bool mpr_bool(MpR* r, bool* out) {
    u8 b = 0;
    if (!mpr_u8(r, &b)) return false;
    if (b == 0xC2u) { *out = false; return true; }
    if (b == 0xC3u) { *out = true; return true; }
    r->pos--;
    return false;
}

static bool erpt_key_wanted(const char* k) {
    static const char* const KEYS[] = {
        "ErrorCode", "ProgramId", "RunningApplicationId", "RunningApplicationTitle",
        "ThreadName", "CrashReportFlag", "AbortFlag", "ApplicationAbortFlag",
        "ResultCode", "AbortReason", "ModuleName", "ExceptionType",
        "Category", "SubCategory", "FailureDesc", "OsVersion", "ProgramVersion"
    };
    for (size_t i = 0; i < sizeof(KEYS) / sizeof(KEYS[0]); i++) {
        if (strcmp(k, KEYS[i]) == 0) return true;
    }
    return false;
}

static void dump_recent_erpt(Service* sm_srv, FILE* f) {
    Service erpt = {0}, mgr = {0};
    Result rc = open_service_from_sm(sm_srv, "erpt:r", &erpt);
    fprintf(f, "\n=== Recent Crash Reports (erpt:r, read-only) ===\n");
    if (R_FAILED(rc)) {
        fprintf(f, "erpt:r open failed: 0x%08X\n", rc);
        return;
    }
    rc = serviceDispatch(&erpt, 1, .out_num_objects = 1, .out_objects = &mgr);
    if (R_FAILED(rc)) {
        fprintf(f, "erpt:r OpenManager failed: 0x%08X\n", rc);
        serviceClose(&erpt);
        return;
    }
    memset(&g_erpt_list, 0, sizeof(g_erpt_list));
    u32 filter = 2; /* ReportType_Any */
    rc = serviceDispatchIn(&mgr, 0, filter,
        .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_Out },
        .buffers = { { &g_erpt_list, sizeof(g_erpt_list) } });
    if (R_FAILED(rc)) {
        fprintf(f, "erpt:r GetReportList failed: 0x%08X\n", rc);
        serviceClose(&mgr);
        serviceClose(&erpt);
        return;
    }
    u32 cnt = g_erpt_list.report_count;
    if (cnt > ERPT_MAX_LIST) cnt = ERPT_MAX_LIST;
    fprintf(f, "Total reports on console: %u (showing up to 12 most recent)\n", cnt);

    u32 order[ERPT_MAX_LIST];
    for (u32 i = 0; i < cnt; i++) order[i] = i;
    for (u32 i = 0; i < cnt; i++) {
        for (u32 j = i + 1; j < cnt; j++) {
            if (g_erpt_list.reports[order[j]].timestamp_user >
                g_erpt_list.reports[order[i]].timestamp_user) {
                u32 tmp = order[i]; order[i] = order[j]; order[j] = tmp;
            }
        }
    }

    u32 show = cnt < 12u ? cnt : 12u;
    for (u32 k = 0; k < show; k++) {
        const AuditRawReportInfo* ri = &g_erpt_list.reports[order[k]];
        char ts[32] = "unknown";
        if (ri->timestamp_user > 0) {
            time_t t = (time_t)ri->timestamp_user;
            struct tm tmv;
            if (gmtime_r(&t, &tmv)) {
                snprintf(ts, sizeof(ts), "%04d-%02d-%02d %02d:%02d:%02d",
                         tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday,
                         tmv.tm_hour, tmv.tm_min, tmv.tm_sec);
            }
        }
        fprintf(f, "[#%u] ts=%s type=%u size=%lld", k + 1, ts, ri->type, (long long)ri->report_size);

        Service rpt = {0};
        if (R_SUCCEEDED(serviceDispatch(&erpt, 0, .out_num_objects = 1, .out_objects = &rpt))) {
            size_t total = 0;
            if (R_SUCCEEDED(serviceDispatchIn(&rpt, 0, ri->id))) {
                while (total < sizeof(g_erpt_msg)) {
                    size_t chunk = sizeof(g_erpt_msg) - total;
                    if (chunk > sizeof(g_erpt_read_chunk)) chunk = sizeof(g_erpt_read_chunk);
                    u32 got = 0;
                    Result rrc = serviceDispatchOut(&rpt, 1, got,
                        .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_Out },
                        .buffers = { { g_erpt_read_chunk, chunk } });
                    if (R_FAILED(rrc) || got == 0) break;
                    if (got > chunk) got = (u32)chunk;
                    memcpy(g_erpt_msg + total, g_erpt_read_chunk, got);
                    total += got;
                }
                serviceDispatch(&rpt, 4);
            }
            serviceClose(&rpt);

            MpR r = { g_erpt_msg, total, 0 };
            u8 tag = 0;
            u32 pairs = 0;
            if (mpr_u8(&r, &tag)) {
                if (tag >= 0x80u && tag <= 0x8Fu) pairs = tag & 0xFu;
                else if (tag == 0xDEu) { u16 n = 0; if (mpr_be16(&r, &n)) pairs = n; }
                else if (tag == 0xDFu) { mpr_be32(&r, &pairs); }
            }
            if (pairs > 2048u) pairs = 2048u;
            for (u32 p = 0; p < pairs && r.pos < r.len; p++) {
                char key[48];
                if (!mpr_str(&r, key, sizeof(key))) break;
                if (erpt_key_wanted(key)) {
                    char sval[80];
                    u64 uval = 0;
                    bool bval = false;
                    if (mpr_str(&r, sval, sizeof(sval))) {
                        fprintf(f, " %s=%s", key, sval);
                    } else if (mpr_bool(&r, &bval)) {
                        fprintf(f, " %s=%d", key, bval ? 1 : 0);
                    } else if (mpr_u64(&r, &uval)) {
                        fprintf(f, " %s=0x%llx", key, (unsigned long long)uval);
                    } else if (!mpr_skip_val(&r, 0)) {
                        break;
                    }
                } else {
                    if (!mpr_skip_val(&r, 0)) break;
                }
            }
        }
        fprintf(f, "\n");
    }

    serviceClose(&mgr);
    serviceClose(&erpt);
}

void vesper_write_host_audit(const VesperConsoleCatalog* cc) {
    if (!cc) return;
    FILE* f = fopen(AUDIT_OUT_PATH, "w");
    if (!f) return;

    fprintf(f, "=== KaiVesper Host NACP + ERPT Diagnostic Audit ===\n");
    fprintf(f, "Console titles: %zu | sys_lang_code=0x%016llx\n",
            cc->count, (unsigned long long)cc->system_lang_code);

    for (size_t i = 0; i < cc->count; i++) {
        const VesperConsoleTitle* t = &cc->titles[i];
        fprintf(f, "\n[%02zu] %s (app=%016llx) [%s] %s\n",
                i + 1, t->title_id_str, (unsigned long long)t->app_tid,
                t->is_switch1 ? "SW1" : (t->is_s2e ? "S2E" : "SW2"), t->name);
        fprintf(f, "  NACP: save=%uMB dev=%uMB cache=%uMB bcat=%uMB temp=%uMB "
                   "logo=%d startAcc=%u vidCap=%u langFlag=0x%X localComm=%d\n",
                t->save_mb, t->device_save_mb, t->cache_mb, t->bcat_mb, t->temp_mb,
                (int)t->logo_handling, (unsigned)t->startup_user_account,
                (unsigned)t->video_capture, (unsigned)t->supported_lang_flag,
                t->has_local_comm ? 1 : 0);
    }

    Service ro = {0}, hen = {0}, sm_srv = {0};
    bool have_sm = false;
    Result rc = kaihenGetRoSession(&ro);
    if (R_SUCCEEDED(rc)) {
        rc = kaihenOpenHomebrewSession(&ro, &hen);
        if (R_SUCCEEDED(rc)) {
            Handle sm_h = INVALID_HANDLE;
            rc = henGetServiceManager(&hen, &sm_h);
            if (R_SUCCEEDED(rc) && sm_h != INVALID_HANDLE) {
                serviceCreate(&sm_srv, sm_h);
                have_sm = true;
            }
        }
    }
    if (have_sm) {
        dump_recent_erpt(&sm_srv, f);
        serviceClose(&sm_srv);
    }
    if (serviceIsActive(&hen)) serviceClose(&hen);
    if (serviceIsActive(&ro)) serviceClose(&ro);
    fclose(f);
}
