/* SPDX-License-Identifier: GPL-2.0-only */
#include "gui.h"
#include "font_aa.h"
#include "kaihen_lfs.h"
#include "tiny_jpeg.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <switch.h>

/* RGBA8888 (little-endian: 0xAABBGGRR) */
#define RGBA(r, g, b, a) (((uint32_t)(a) << 24) | ((uint32_t)(b) << 16) | ((uint32_t)(g) << 8) | (uint32_t)(r))
#define RGB(r, g, b)     RGBA(r, g, b, 255)

/* KaiVesper Design System — Obsidian + Switch 2 Dual-Accent Palette */
#define COL_BG           RGB(8, 12, 21)
#define COL_SIDEBAR      RGB(13, 19, 34)
#define COL_CARD         RGB(18, 27, 46)
#define COL_CARD_HOVER   RGB(26, 40, 68)
#define COL_CARD_DEEP    RGB(10, 16, 29)
#define COL_CHIP_BG      RGB(24, 35, 58)
#define COL_SHADOW       RGB(4, 7, 13)
#define COL_BORDER       RGB(38, 51, 76)
#define COL_BORDER_HI    RGB(62, 83, 120)
#define COL_CYAN         RGB(0, 216, 255)
#define COL_CYAN_BG      RGB(10, 48, 68)
#define COL_CORAL        RGB(255, 78, 114)
#define COL_CORAL_BG     RGB(68, 20, 34)
#define COL_GREEN        RGB(52, 211, 153)
#define COL_GREEN_BG     RGB(12, 54, 42)
#define COL_AMBER        RGB(251, 191, 36)
#define COL_AMBER_BG     RGB(62, 44, 14)
#define COL_RED          RGB(248, 113, 113)
#define COL_RED_BG       RGB(74, 22, 30)
#define COL_PURPLE       RGB(167, 139, 250)
#define COL_PURPLE_BG    RGB(46, 28, 78)
#define COL_TEXT         RGB(244, 247, 254)
#define COL_TEXT2        RGB(203, 213, 225)
#define COL_MUTED        RGB(142, 158, 184)
#define COL_DIM          RGB(96, 112, 138)

static const uint32_t AVATAR_COLORS[6] = {
    RGB(14, 165, 233),
    RGB(244, 63, 94),
    RGB(16, 185, 129),
    RGB(139, 92, 246),
    RGB(245, 158, 11),
    RGB(6, 182, 212),
};

static Framebuffer g_fb;
static bool g_fb_ready = false;

static inline void put_px(uint32_t* fb, uint32_t sp, int x, int y, uint32_t col) {
    if ((unsigned)x < GUI_WIDTH && (unsigned)y < GUI_HEIGHT) fb[y * sp + x] = col;
}

static inline void blend_px(uint32_t* fb, uint32_t sp, int x, int y, uint32_t col, uint8_t a) {
    if ((unsigned)x >= GUI_WIDTH || (unsigned)y >= GUI_HEIGHT || a == 0) return;
    if (a == 255) { fb[y * sp + x] = col; return; }
    uint32_t dst = fb[y * sp + x];
    uint32_t sr = col & 0xFFu, sg = (col >> 8) & 0xFFu, sb = (col >> 16) & 0xFFu;
    uint32_t dr = dst & 0xFFu, dg = (dst >> 8) & 0xFFu, db = (dst >> 16) & 0xFFu;
    uint32_t ia = 255u - a;
    uint32_t rr = (sr * a + dr * ia) / 255u;
    uint32_t rg = (sg * a + dg * ia) / 255u;
    uint32_t rb = (sb * a + db * ia) / 255u;
    fb[y * sp + x] = RGB(rr, rg, rb);
}

static void fill_rect(uint32_t* fb, uint32_t sp, int x, int y, int w, int h, uint32_t col) {
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > GUI_WIDTH)  w = GUI_WIDTH - x;
    if (y + h > GUI_HEIGHT) h = GUI_HEIGHT - y;
    if (w <= 0 || h <= 0) return;
    for (int j = y; j < y + h; j++) {
        uint32_t* row = fb + j * sp + x;
        for (int i = 0; i < w; i++) row[i] = col;
    }
}

static void dim_rect(uint32_t* fb, uint32_t sp, int x, int y, int w, int h, uint8_t alpha) {
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > GUI_WIDTH)  w = GUI_WIDTH - x;
    if (y + h > GUI_HEIGHT) h = GUI_HEIGHT - y;
    if (w <= 0 || h <= 0) return;
    uint32_t keep = 255u - alpha;
    for (int j = y; j < y + h; j++) {
        uint32_t* row = fb + j * sp + x;
        for (int i = 0; i < w; i++) {
            uint32_t px = row[i];
            uint32_t r = ((px & 0xFFu) * keep) >> 8;
            uint32_t g = (((px >> 8) & 0xFFu) * keep) >> 8;
            uint32_t b = (((px >> 16) & 0xFFu) * keep) >> 8;
            row[i] = RGB(r, g, b);
        }
    }
}

static void fill_rounded_rect(uint32_t* fb, uint32_t sp, int x, int y, int w, int h, int r, uint32_t col) {
    if (w <= 0 || h <= 0) return;
    if (r <= 0) { fill_rect(fb, sp, x, y, w, h, col); return; }
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    fill_rect(fb, sp, x + r, y, w - 2 * r, h, col);
    fill_rect(fb, sp, x, y + r, r, h - 2 * r, col);
    fill_rect(fb, sp, x + w - r, y + r, r, h - 2 * r, col);
    int r2 = r * r;
    for (int dy = 0; dy < r; dy++) {
        for (int dx = 0; dx < r; dx++) {
            int d2 = (r - 1 - dx) * (r - 1 - dx) + (r - 1 - dy) * (r - 1 - dy);
            if (d2 <= r2) {
                put_px(fb, sp, x + dx,         y + dy,         col);
                put_px(fb, sp, x + w - 1 - dx, y + dy,         col);
                put_px(fb, sp, x + dx,         y + h - 1 - dy, col);
                put_px(fb, sp, x + w - 1 - dx, y + h - 1 - dy, col);
            }
        }
    }
}

static void draw_circle(uint32_t* fb, uint32_t sp, int cx, int cy, int r, uint32_t col) {
    int r2 = r * r;
    for (int dy = -r; dy <= r; dy++) {
        for (int dx = -r; dx <= r; dx++) {
            if (dx * dx + dy * dy <= r2) put_px(fb, sp, cx + dx, cy + dy, col);
        }
    }
}

static void blit_rounded_icon(uint32_t* fb, uint32_t sp, int x, int y, int w, int h, int r, const uint32_t* rgba) {
    if (!rgba) return;
    int r2 = r * r;
    for (int dy = 0; dy < h; dy++) {
        int py = y + dy;
        if ((unsigned)py >= GUI_HEIGHT) continue;
        int cy = (dy < r) ? (r - 1 - dy) : (dy >= h - r ? (dy - (h - r)) : 0);
        const uint32_t* src_row = rgba + (size_t)dy * (size_t)w;
        for (int dx = 0; dx < w; dx++) {
            int px = x + dx;
            if ((unsigned)px >= GUI_WIDTH) continue;
            if (cy > 0) {
                int cx = (dx < r) ? (r - 1 - dx) : (dx >= w - r ? (dx - (w - r)) : 0);
                if (cx > 0 && cx * cx + cy * cy > r2) continue;
            }
            fb[(size_t)py * sp + (size_t)px] = src_row[dx];
        }
    }
}

static void draw_card(uint32_t* fb, uint32_t sp, int x, int y, int w, int h, int r,
                      int border_px, uint32_t border_col, uint32_t fill_col, bool shadow) {
    if (shadow) fill_rounded_rect(fb, sp, x + 2, y + 4, w, h, r, COL_SHADOW);
    if (border_px > 0) {
        fill_rounded_rect(fb, sp, x, y, w, h, r, border_col);
        fill_rounded_rect(fb, sp, x + border_px, y + border_px,
                          w - 2 * border_px, h - 2 * border_px,
                          r > border_px ? r - border_px : 0, fill_col);
    } else {
        fill_rounded_rect(fb, sp, x, y, w, h, r, fill_col);
    }
}

/* Crisp 18x18 procedural vector icons for the 4 sidebar tabs */
static void draw_nav_icon(uint32_t* fb, uint32_t sp, int tab_idx, int x, int y, uint32_t col) {
    if (tab_idx == 0) {
        /* Games: compact Joy-Con gamepad silhouette */
        fill_rounded_rect(fb, sp, x + 1,  y + 3, 5, 13, 2, col);
        fill_rounded_rect(fb, sp, x + 13, y + 3, 5, 13, 2, col);
        fill_rect(fb, sp, x + 7, y + 5, 5, 9, col);
        fill_rect(fb, sp, x + 8, y + 6, 3, 7, COL_SIDEBAR);
    } else if (tab_idx == 1) {
        /* Hosts: Switch 2 dock/console frame */
        fill_rounded_rect(fb, sp, x + 1, y + 3, 17, 12, 3, col);
        fill_rect(fb, sp, x + 4, y + 5, 11, 8, COL_SIDEBAR);
        fill_rect(fb, sp, x + 6, y + 7, 7, 4, col);
        fill_rect(fb, sp, x + 5, y + 16, 9, 2, col);
    } else if (tab_idx == 2) {
        /* Saves & System: two sleek sliders */
        fill_rect(fb, sp, x + 1, y + 5,  17, 2, col);
        draw_circle(fb, sp, x + 6, y + 6, 3, col);
        fill_rect(fb, sp, x + 1, y + 12, 17, 2, col);
        draw_circle(fb, sp, x + 13, y + 13, 3, col);
    } else {
        /* Guide: clean info circle */
        draw_circle(fb, sp, x + 9, y + 9, 8, col);
        draw_circle(fb, sp, x + 9, y + 9, 6, COL_SIDEBAR);
        fill_rect(fb, sp, x + 8, y + 5, 2, 2, col);
        fill_rect(fb, sp, x + 8, y + 9, 2, 5, col);
    }
}

/* Pill toggle switch (44x22) for boolean controls */
static void draw_toggle(uint32_t* fb, uint32_t sp, int x, int y, bool on, uint32_t active_col) {
    const int w = 44, h = 22;
    uint32_t track_bg = on ? COL_CYAN_BG : COL_CARD;
    uint32_t track_br = on ? active_col : COL_BORDER_HI;
    if (on && active_col == COL_GREEN)  track_bg = COL_GREEN_BG;
    if (on && active_col == COL_PURPLE) track_bg = COL_PURPLE_BG;
    draw_card(fb, sp, x, y, w, h, h / 2, 1, track_br, track_bg, false);
    int kx = on ? (x + w - 11) : (x + 11);
    draw_circle(fb, sp, kx, y + h / 2, 7, on ? active_col : COL_MUTED);
}

/* Vertical page scrollbar when content spans >1 page */
static void draw_scrollbar(uint32_t* fb, uint32_t sp, int x, int y, int h, size_t page, size_t total_pages) {
    if (total_pages <= 1 || h < 24) return;
    fill_rounded_rect(fb, sp, x, y, 5, h, 2, COL_CARD);
    int thumb_h = h / (int)total_pages;
    if (thumb_h < 28) thumb_h = 28;
    int max_off = h - thumb_h;
    int off = (total_pages > 1) ? (int)((page * (size_t)max_off) / (total_pages - 1)) : 0;
    fill_rounded_rect(fb, sp, x, y + off, 5, thumb_h, 2, COL_CYAN);
}

/* --- Anti-Aliased Proportional Segoe UI Text Renderer --- */

static int text_width(const VesperFont* f, const char* s) {
    int w = 0;
    for (const char* p = s; p && *p; p++) {
        unsigned char uc = (unsigned char)*p;
        if (uc < 32 || uc > 126) uc = '?';
        w += f->glyphs[uc - 32].adv;
    }
    return w;
}

static void draw_text_aa(uint32_t* fb, uint32_t sp, const VesperFont* f,
                         int x, int y, const char* s, uint32_t col) {
    int cx = x;
    for (const char* p = s; p && *p; p++) {
        unsigned char uc = (unsigned char)*p;
        if (uc < 32 || uc > 126) uc = '?';
        const VesperGlyph* g = &f->glyphs[uc - 32];
        if (g->w && g->h) {
            const uint8_t* a = f->alpha + g->off;
            int gx = cx + g->xoff;
            int gy = y + g->yoff;
            for (int r = 0; r < g->h; r++) {
                for (int c = 0; c < g->w; c++) {
                    uint8_t av = a[r * g->w + c];
                    if (av) blend_px(fb, sp, gx + c, gy + r, col, av);
                }
            }
        }
        cx += g->adv;
    }
}

static void draw_text_trunc(uint32_t* fb, uint32_t sp, const VesperFont* f,
                            int x, int y, const char* s, uint32_t col, int max_px) {
    if (!s || max_px <= 0) return;
    if (text_width(f, s) <= max_px) {
        draw_text_aa(fb, sp, f, x, y, s, col);
        return;
    }
    int ell_w = text_width(f, "...");
    int limit = max_px - ell_w;
    if (limit <= 0) return;
    char buf[192];
    int w = 0, n = 0;
    for (const char* p = s; *p && n < (int)sizeof(buf) - 5; p++) {
        unsigned char uc = (unsigned char)*p;
        if (uc < 32 || uc > 126) uc = '?';
        int adv = f->glyphs[uc - 32].adv;
        if (w + adv > limit) break;
        buf[n++] = *p;
        w += adv;
    }
    memcpy(buf + n, "...", 4);
    draw_text_aa(fb, sp, f, x, y, buf, col);
}

static void draw_text_wrapped(uint32_t* fb, uint32_t sp, const VesperFont* f,
                              int x, int y, const char* s, uint32_t col,
                              int max_w, int max_lines) {
    if (!s || max_w <= 0 || max_lines <= 0) return;
    const char* p = s;
    int line_step = f->line_h + 4;
    for (int ln = 0; ln < max_lines && *p; ln++) {
        while (*p == ' ') p++;
        if (!*p) break;
        if (ln == max_lines - 1) {
            draw_text_trunc(fb, sp, f, x, y + ln * line_step, p, col, max_w);
            return;
        }
        char buf[192];
        int n = 0, w = 0;
        int last_space = -1;
        const char* cur = p;
        while (*cur && n < (int)sizeof(buf) - 2) {
            unsigned char uc = (unsigned char)*cur;
            if (uc < 32 || uc > 126) uc = '?';
            int adv = f->glyphs[uc - 32].adv;
            if (w + adv > max_w) break;
            if (*cur == ' ') last_space = n;
            buf[n++] = *cur++;
            w += adv;
        }
        if (*cur && last_space > 0) {
            buf[last_space] = '\0';
            p += last_space + 1;
        } else {
            buf[n] = '\0';
            p = cur;
        }
        draw_text_aa(fb, sp, f, x, y + ln * line_step, buf, col);
    }
}

static int draw_pill(uint32_t* fb, uint32_t sp, const VesperFont* f, int x, int y,
                     const char* label, uint32_t bg, uint32_t border, uint32_t fg) {
    int pad_x = 13;
    int h = f->line_h + 8;
    int tw = text_width(f, label);
    int w = tw + pad_x * 2;
    draw_card(fb, sp, x, y, w, h, h / 2, border ? 1 : 0, border, bg, false);
    draw_text_aa(fb, sp, f, x + pad_x, y + 4, label, fg);
    return w;
}

static int draw_micro_chip(uint32_t* fb, uint32_t sp, int x, int y, const char* label,
                           uint32_t bg, uint32_t fg) {
    int pad_x = 8;
    int h = FONT_SM.line_h + 2;
    int w = text_width(&FONT_SM, label) + pad_x * 2;
    fill_rounded_rect(fb, sp, x, y, w, h, 6, bg);
    draw_text_aa(fb, sp, &FONT_SM, x + pad_x, y + 1, label, fg);
    return w;
}

static int draw_btn_hint(uint32_t* fb, uint32_t sp, int x, int y, const char* key,
                         uint32_t key_bg, uint32_t key_fg, const char* label, uint32_t lbl_col) {
    int kw = text_width(&FONT_SM, key) + 18;
    if (kw < 30) kw = 30;
    int kh = 28;
    fill_rounded_rect(fb, sp, x, y, kw, kh, 14, key_bg);
    draw_text_aa(fb, sp, &FONT_SM, x + (kw - text_width(&FONT_SM, key)) / 2, y + 2, key, key_fg);
    draw_text_aa(fb, sp, &FONT_SM, x + kw + 9, y + 2, label, lbl_col);
    return kw + 9 + text_width(&FONT_SM, label) + 24;
}

static uint32_t hash_name_color(const char* name) {
    uint32_t h = 2166136261u;
    for (const char* p = name; p && *p; p++) {
        h ^= (uint8_t)tolower((unsigned char)*p);
        h *= 16777619u;
    }
    return AVATAR_COLORS[h % 6];
}

static void make_monogram(const char* name, char out[3]) {
    out[0] = '?'; out[1] = '\0'; out[2] = '\0';
    if (!name || !*name) return;
    int idx = 0;
    for (const char* p = name; *p && idx < 2; p++) {
        if (isalnum((unsigned char)*p)) {
            if (idx == 0) out[idx++] = (char)toupper((unsigned char)*p);
            else if (p > name && (*(p - 1) == '-' || *(p - 1) == '_' || *(p - 1) == ' '))
                out[idx++] = (char)toupper((unsigned char)*p);
        }
    }
    if (idx == 1) {
        for (const char* p = name + 1; *p && idx < 2; p++) {
            if (isalnum((unsigned char)*p)) out[idx++] = (char)toupper((unsigned char)*p);
        }
    }
    out[idx] = '\0';
}

bool vesper_gui_init(void) {
    NWindow* win = nwindowGetDefault();
    if (!win) return false;
    Result rc = framebufferCreate(&g_fb, win, GUI_WIDTH, GUI_HEIGHT, PIXEL_FORMAT_RGBA_8888, 2);
    if (R_FAILED(rc)) return false;
    rc = framebufferMakeLinear(&g_fb);
    if (R_FAILED(rc)) { framebufferClose(&g_fb); return false; }
    g_fb_ready = true;
    return true;
}

void vesper_gui_exit(void) {
    if (g_fb_ready) { framebufferClose(&g_fb); g_fb_ready = false; }
}

bool vesper_profile_is_live(const VesperResidentState* rs, const VesperProfile* p, uint64_t eff_tid) {
    if (!p) return false;
    if (p->kaihen_lfs_active) {
        if (eff_tid == 0) return true;
        char cur_fid[17];
        vesper_kaihen_lfs_folder_id(eff_tid, cur_fid);
        return (p->kaihen_lfs_host_tid[0] != '\0' && strcmp(p->kaihen_lfs_host_tid, cur_fid) == 0);
    }
    if (!rs || !rs->installed || rs->active_count == 0 || !rs->active_sd_path[0]) return false;
    if (eff_tid != 0 && rs->active_title_id != 0 && (rs->active_title_id & ~0xFFFULL) != (eff_tid & ~0xFFFULL)) {
        return false;
    }
    if (p->has_romfs_bin && strcmp(rs->active_sd_path, p->romfs_bin_path) == 0) return true;
    if (p->has_exefs_nsp && strcmp(rs->active_sd_path, p->exefs_nsp_path) == 0) return true;
    for (size_t i = 0; i < p->exefs_file_count; i++) {
        if (strcmp(rs->active_sd_path, p->exefs_files[i].sd_path) == 0) return true;
    }
    if (p->has_romfs_dir) {
        size_t len = strlen(p->romfs_dir_rel);
        if (len > 0 && strncmp(rs->active_sd_path, p->romfs_dir_rel, len) == 0 &&
            (rs->active_sd_path[len] == '/' || rs->active_sd_path[len] == '\0')) return true;
    }
    for (size_t i = 0; i < p->patch_count; i++) {
        if (p->patches[i].enabled && strcmp(rs->active_sd_path, p->patches[i].sd_path) == 0) return true;
    }
    return false;
}

/* Shared Geometry Constants (synced between render & touch hit-tests) */
#define SB_W        264
#define NAV_X       18
#define NAV_Y       116
#define NAV_W       228
#define NAV_H       54
#define NAV_GAP     10

#define LIST_X      294
#define LIST_Y      92
#define ROW_W       952
#define ROW_H       86
#define ROW_GAP     11
#define LIST_PAGE   5

#define HOSTS_Y     172
#define HOSTS_ROW_H 88
#define HOSTS_GAP   11
#define HOSTS_PAGE  4

#define SYS_COL_W   ((ROW_W - 60) / 2)
#define SYS_COL0_X  (LIST_X + 24)
#define SYS_COL1_X  (LIST_X + 36 + SYS_COL_W)
#define SYS_ROW0_Y  120
#define SYS_ROW_H   46
#define SYS_ROW_GAP 8

#define MODAL_X     (LIST_X + 36)
#define MODAL_Y     84
#define MODAL_W     (ROW_W - 72)
#define MODAL_H     486
#define MODAL_ROW0  (MODAL_Y + 102)
#define MODAL_STEP  58

static void format_section_label(const VesperHost* sh, char* out, size_t cap) {
    const char* base = sh->is_switch1 ? "SW1" : (sh->is_s2e ? "S2E" : "SW2");
    snprintf(out, cap, "%s (%zu)", base, sh->profile_count);
}

int vesper_gui_hit_test_tab(int tx, int ty) {
    if (tx < NAV_X || tx >= NAV_X + NAV_W) return -1;
    for (int i = 0; i < TAB_COUNT; i++) {
        int y = NAV_Y + i * (NAV_H + NAV_GAP);
        if (ty >= y && ty < y + NAV_H) return i;
    }
    return -1;
}

int vesper_gui_hit_test_section(const VesperCatalog* cat, int tx, int ty) {
    if (!cat || cat->host_count == 0) return -1;
    int h = FONT_SM.line_h + 8;
    if (ty < 28 || ty >= 34 + h + 6) return -1;
    int px = LIST_X + 124;
    for (size_t hi = 0; hi < cat->host_count; hi++) {
        char lbl[24];
        format_section_label(&cat->hosts[hi], lbl, sizeof(lbl));
        int pw = text_width(&FONT_SM, lbl) + 26;
        if (tx >= px && tx < px + pw) return (int)hi;
        px += pw + 8;
    }
    return -1;
}

int vesper_gui_hit_test_card(const VesperCatalog* cat, size_t host_idx, size_t prof_idx, int tx, int ty) {
    if (!cat || cat->host_count == 0 || host_idx >= cat->host_count) return -1;
    if (tx < LIST_X || tx >= LIST_X + ROW_W) return -1;
    const VesperHost* h = &cat->hosts[host_idx];
    size_t page_start = (prof_idx / LIST_PAGE) * LIST_PAGE;
    for (size_t slot = 0; slot < LIST_PAGE; slot++) {
        size_t idx = page_start + slot;
        if (idx >= h->profile_count) break;
        int y = LIST_Y + (int)slot * (ROW_H + ROW_GAP);
        if (ty >= y && ty < y + ROW_H) return (int)idx;
    }
    return -1;
}

static const char* HOST_FILTER_LABELS[4] = {"All", "SW1", "SW2", "S2E"};
static const HostFilterMode HOST_FILTER_ORDER[4] = {
    HOST_FILTER_ALL, HOST_FILTER_SW1, HOST_FILTER_SW2, HOST_FILTER_S2E
};

int vesper_gui_hit_test_host_filter(int tx, int ty) {
    int h = FONT_SM.line_h + 8;
    if (ty < 28 || ty >= 34 + h + 6) return -1;
    int px = LIST_X + 232;
    for (int i = 0; i < 4; i++) {
        int pw = text_width(&FONT_SM, HOST_FILTER_LABELS[i]) + 26;
        if (tx >= px && tx < px + pw) return (int)HOST_FILTER_ORDER[i];
        px += pw + 8;
    }
    return -1;
}

int vesper_gui_hit_test_host_row(size_t filtered_count, size_t ct_idx, int tx, int ty) {
    if (filtered_count == 0) return -1;
    if (tx < LIST_X || tx >= LIST_X + ROW_W) return -1;
    size_t page_start = (ct_idx / HOSTS_PAGE) * HOSTS_PAGE;
    for (size_t slot = 0; slot < HOSTS_PAGE; slot++) {
        size_t idx = page_start + slot;
        if (idx >= filtered_count) break;
        int y = HOSTS_Y + (int)slot * (HOSTS_ROW_H + HOSTS_GAP);
        if (ty >= y && ty < y + HOSTS_ROW_H) return (int)idx;
    }
    return -1;
}

int vesper_gui_hit_test_system_item(int tx, int ty) {
    const int col_x[2] = {SYS_COL0_X, SYS_COL1_X};
    for (int i = 0; i < 8; i++) {
        int cx = col_x[i / 4];
        int cy = SYS_ROW0_Y + (i % 4) * (SYS_ROW_H + SYS_ROW_GAP);
        if (tx >= cx && tx < cx + SYS_COL_W && ty >= cy && ty < cy + SYS_ROW_H) {
            return i;
        }
    }
    return -1;
}

int vesper_gui_hit_test_patch_row(const VesperProfile* p, size_t sel_idx, int tx, int ty) {
    if (tx < MODAL_X || tx >= MODAL_X + MODAL_W || ty < MODAL_Y || ty >= MODAL_Y + MODAL_H) {
        return -2; /* outside modal -> dismiss */
    }
    if (!p || p->patch_count == 0) return -1;
    const size_t PAGE = 6;
    if (sel_idx >= p->patch_count) sel_idx = 0;
    size_t start = (sel_idx / PAGE) * PAGE;
    for (size_t slot = 0; slot < PAGE; slot++) {
        size_t i = start + slot;
        if (i >= p->patch_count) break;
        int ry = MODAL_ROW0 + (int)slot * MODAL_STEP;
        if (tx >= MODAL_X + 24 && tx < MODAL_X + MODAL_W - 24 && ty >= ry && ty < ry + 50) {
            return (int)i;
        }
    }
    return -1;
}

static void render_games_view(uint32_t* fb, uint32_t sp,
                              const VesperKaihenCtx* kh,
                              const VesperResidentState* rs,
                              const VesperCatalog* cat,
                              const VesperConsoleCatalog* cc,
                              size_t host_idx, size_t prof_idx) {
    draw_text_aa(fb, sp, &FONT_LG, LIST_X, 26, "Games", COL_TEXT);

    if (cat && cat->host_count > 0 && host_idx < cat->host_count) {
        const VesperHost* h = &cat->hosts[host_idx];
        int px = LIST_X + 124;
        for (size_t hi = 0; hi < cat->host_count; hi++) {
            const VesperHost* sh = &cat->hosts[hi];
            char lbl[24];
            format_section_label(sh, lbl, sizeof(lbl));
            bool cur_sec = (hi == host_idx);
            uint32_t sbg = cur_sec ? (sh->is_switch1 ? COL_PURPLE_BG : (sh->is_s2e ? COL_GREEN_BG : COL_CYAN_BG)) : COL_CARD;
            uint32_t sbr = cur_sec ? (sh->is_switch1 ? COL_PURPLE    : (sh->is_s2e ? COL_GREEN    : COL_CYAN))    : COL_BORDER;
            uint32_t sfg = cur_sec ? sbr : COL_MUTED;
            int pw = draw_pill(fb, sp, &FONT_SM, px, 33, lbl, sbg, sbr, sfg);
            px += pw + 8;
        }

        const char* hdr_tid = h->title_id_str;
        if (cc) {
            if (h->is_switch1 && cc->selected_sw1_str[0])                    hdr_tid = cc->selected_sw1_str;
            else if (h->is_s2e && cc->selected_s2e_str[0])                   hdr_tid = cc->selected_s2e_str;
            else if (!h->is_switch1 && !h->is_s2e && cc->selected_sw2_str[0]) hdr_tid = cc->selected_sw2_str;
        }
        const char* hname = (hdr_tid && hdr_tid[0]) ? vesper_console_lookup_name(cc, hdr_tid) : NULL;
        const char* hprefix = h->is_s2e ? "S2E Host" : "Host";
        char meta[128];
        size_t pages = (h->profile_count + LIST_PAGE - 1) / LIST_PAGE;
        if (hname) {
            snprintf(meta, sizeof(meta), "%s: %.22s  |  Pg %u/%u",
                     hprefix, hname,
                     (unsigned)(prof_idx / LIST_PAGE + 1), (unsigned)(pages ? pages : 1));
        } else if (hdr_tid && hdr_tid[0]) {
            snprintf(meta, sizeof(meta), "%s: %s  |  Pg %u/%u",
                     hprefix, hdr_tid,
                     (unsigned)(prof_idx / LIST_PAGE + 1), (unsigned)(pages ? pages : 1));
        } else {
            snprintf(meta, sizeof(meta), "%s: Not set (Press R)", hprefix);
        }
        int mw = text_width(&FONT_SM, meta);
        int mx = LIST_X + ROW_W - mw;
        if (mx < px + 10) mx = px + 10;
        draw_text_trunc(fb, sp, &FONT_SM, mx, 39, meta,
                        (hdr_tid && hdr_tid[0]) ? COL_MUTED : COL_AMBER, LIST_X + ROW_W - mx);
    }

    if (!cat || cat->host_count == 0 || host_idx >= cat->host_count || cat->hosts[host_idx].profile_count == 0) {
        draw_card(fb, sp, LIST_X, LIST_Y + 8, ROW_W, 254, 16, 1, COL_BORDER_HI, COL_CARD, true);
        fill_rounded_rect(fb, sp, LIST_X + 24, LIST_Y + 34, 42, 42, 12, COL_AMBER_BG);
        draw_text_aa(fb, sp, &FONT_MD, LIST_X + 38, LIST_Y + 41, "!", COL_AMBER);
        draw_text_aa(fb, sp, &FONT_MD, LIST_X + 80, LIST_Y + 41, "No games ready on MicroSD yet", COL_TEXT);

        static const char* EMPTY_STEPS[3] = {
            "1. Open Hosts [R] and pick your SW2, S2E, or SW1 Host title.",
            "2. Use KaiVesper-Prep on Windows (or copy profiles to /ns2jb-modloader/sw2/ or /sw1/).",
            "3. Press [Y] anytime to rescan your MicroSD library."
        };
        for (int i = 0; i < 3; i++) {
            draw_text_trunc(fb, sp, &FONT_SM, LIST_X + 32, LIST_Y + 104 + i * 38,
                            EMPTY_STEPS[i], i == 2 ? COL_MUTED : COL_TEXT2, ROW_W - 64);
        }
        return;
    }

    const VesperHost* h = &cat->hosts[host_idx];
    size_t pages = (h->profile_count + LIST_PAGE - 1) / LIST_PAGE;
    size_t cur_page = prof_idx / LIST_PAGE;
    size_t page_start = cur_page * LIST_PAGE;

    for (size_t slot = 0; slot < LIST_PAGE; slot++) {
        size_t idx = page_start + slot;
        if (idx >= h->profile_count) break;
        const VesperProfile* p = &h->profiles[idx];
        bool sel = (idx == prof_idx);
        uint64_t eff_tid = h->title_id;
        const char* eff_tid_str = h->title_id_str;
        if (!p->has_exefs_nsp && cc) {
            if (h->is_switch1) {
                if (cc->selected_sw1_tid != 0) {
                    eff_tid = cc->selected_sw1_tid;
                    eff_tid_str = cc->selected_sw1_str;
                }
            } else if (p->is_s2e_game) {
                eff_tid = cc->selected_s2e_tid;
                eff_tid_str = cc->selected_s2e_str;
            } else {
                eff_tid = cc->selected_sw2_tid;
                eff_tid_str = cc->selected_sw2_str;
            }
        }
        const VesperConsoleTitle* eff_host = (eff_tid_str && eff_tid_str[0])
                                           ? vesper_console_find(cc, eff_tid_str) : NULL;
        bool active = (eff_tid != 0) && vesper_profile_is_live(rs, p, eff_tid);
        bool on_other_host = !active && vesper_profile_is_live(rs, p, 0);
        const char* title = p->display_name[0] ? p->display_name : p->name;

        int y = LIST_Y + (int)slot * (ROW_H + ROW_GAP);
        uint32_t border = sel ? COL_CYAN : (active ? COL_GREEN : (on_other_host ? COL_AMBER : COL_BORDER));
        uint32_t bg     = sel ? COL_CARD_HOVER : COL_CARD;
        draw_card(fb, sp, LIST_X, y, ROW_W, ROW_H, 14, sel ? 2 : 1, border, bg, true);

        /* Left focus / active stripe */
        if (sel || active) {
            fill_rounded_rect(fb, sp, LIST_X + 6, y + 14, 4, ROW_H - 28, 2, sel ? COL_CYAN : COL_GREEN);
        }

        /* Left game cover art (icon.jpg) or color monogram fallback */
        int ix = LIST_X + 18;
        int iy = y + (ROW_H - VESPER_ICON_SZ) / 2;
        if (p->icon_rgba) {
            draw_card(fb, sp, ix - 1, iy - 1, VESPER_ICON_SZ + 2, VESPER_ICON_SZ + 2, 12, 1,
                      sel ? COL_BORDER_HI : COL_BORDER, COL_CARD_DEEP, false);
            blit_rounded_icon(fb, sp, ix, iy, VESPER_ICON_SZ, VESPER_ICON_SZ, 11, p->icon_rgba);
        } else {
            fill_rounded_rect(fb, sp, ix, iy, VESPER_ICON_SZ, VESPER_ICON_SZ, 11, hash_name_color(title));
            char mono[3];
            make_monogram(title, mono);
            draw_text_aa(fb, sp, &FONT_MD, ix + (VESPER_ICON_SZ - text_width(&FONT_MD, mono)) / 2, iy + 15, mono, COL_TEXT);
        }

        /* Right action/status pill width reservation */
        const char* cta_lbl = NULL;
        uint32_t cta_bg = COL_CARD, cta_br = 0, cta_fg = COL_TEXT;
        if (active && sel) {
            cta_lbl = "A  Play Now";
            cta_bg = COL_GREEN; cta_br = 0; cta_fg = COL_BG;
        } else if (active) {
            cta_lbl = "ACTIVE";
            cta_bg = COL_GREEN_BG; cta_br = COL_GREEN; cta_fg = COL_GREEN;
        } else if (on_other_host && sel) {
            cta_lbl = "A  Move Host";
            cta_bg = COL_AMBER_BG; cta_br = COL_AMBER; cta_fg = COL_AMBER;
        } else if (on_other_host) {
            cta_lbl = "OTHER HOST";
            cta_bg = COL_AMBER_BG; cta_br = COL_AMBER; cta_fg = COL_AMBER;
        } else if (sel) {
            cta_lbl = (rs && rs->installed) ? "A  Hot-Swap" : "A  Load Game";
            cta_bg = COL_CYAN; cta_br = 0; cta_fg = COL_BG;
        }
        int cta_w = cta_lbl ? (text_width(&FONT_SM, cta_lbl) + 26) : 0;
        if (cta_lbl) {
            draw_pill(fb, sp, &FONT_SM, LIST_X + ROW_W - cta_w - 18, y + (ROW_H - (FONT_SM.line_h + 8)) / 2,
                      cta_lbl, cta_bg, cta_br, cta_fg);
        }

        int tx = LIST_X + 88;
        int avail_w = ROW_W - 116 - (cta_w ? (cta_w + 14) : 0);

        /* Top line: optional S2E chip + Display Name + Version */
        int cur_x = tx;
        if (p->is_s2e_game && !h->is_switch1 && !h->is_s2e) {
            cur_x += draw_micro_chip(fb, sp, cur_x, y + 14, "S2E", COL_GREEN_BG, COL_GREEN) + 8;
        }
        char title_line[128];
        if (p->version[0]) {
            snprintf(title_line, sizeof(title_line), "%s  v%s", title, p->version);
        } else {
            snprintf(title_line, sizeof(title_line), "%s", title);
        }
        draw_text_trunc(fb, sp, &FONT_MD, cur_x, y + 13, title_line, COL_TEXT, avail_w - (cur_x - tx));

        /* Bottom line: Host Compatibility Traffic Light + Structured Micro-Chips */
        bool si_on = (kh && kh->has_native_lfs && kh->opts.standin_enabled && p->has_exefs_dir);
        bool sd_on = (si_on && kh->opts.sd_saves_enabled);
        VesperCompatResult compat = vesper_eval_host_compat(p, eff_host, h->is_switch1, si_on, sd_on);
        uint32_t dot_col = (compat.level >= 2) ? COL_GREEN : (compat.level == 1 ? COL_AMBER : COL_RED);
        draw_circle(fb, sp, tx + 6, y + 61, 5, dot_col);

        int cx = tx + 18;
        int max_right = tx + avail_w;
        int rw = text_width(&FONT_SM, compat.reason);
        int reason_max = (max_right - cx > 210) ? 210 : (max_right - cx);
        if (rw > reason_max) rw = reason_max;
        draw_text_trunc(fb, sp, &FONT_SM, cx, y + 50, compat.reason,
                        (compat.level == 0) ? COL_RED : (compat.level == 1 ? COL_AMBER : COL_MUTED), reason_max);
        cx += rw + 10;

        char chip_buf[40];
        if (p->has_romfs_bin) {
            char rm_sz[20];
            vesper_fmt_size(p->romfs_bin_size, rm_sz, sizeof(rm_sz));
            snprintf(chip_buf, sizeof(chip_buf), p->romfs_is_split ? "%s FAT32" : "%s", rm_sz);
            int w = text_width(&FONT_SM, chip_buf) + 16;
            if (cx + w <= max_right) cx += draw_micro_chip(fb, sp, cx, y + 49, chip_buf, COL_CHIP_BG, COL_TEXT2) + 6;
        } else if (p->has_romfs_dir) {
            const char* rlbl = (p->has_exefs_nsp || p->has_exefs_dir) ? "romfs/ (pack)" : "romfs/ mod";
            int w = text_width(&FONT_SM, rlbl) + 16;
            if (cx + w <= max_right) cx += draw_micro_chip(fb, sp, cx, y + 49, rlbl, COL_AMBER_BG, COL_AMBER) + 6;
        }
        if (p->has_exefs_nsp) {
            char ex_sz[20];
            vesper_fmt_size(p->exefs_nsp_size, ex_sz, sizeof(ex_sz));
            snprintf(chip_buf, sizeof(chip_buf), "%s NSP", ex_sz);
            int w = text_width(&FONT_SM, chip_buf) + 16;
            if (cx + w <= max_right) cx += draw_micro_chip(fb, sp, cx, y + 49, chip_buf, COL_CHIP_BG, COL_MUTED) + 6;
        } else if (p->has_exefs_dir) {
            snprintf(chip_buf, sizeof(chip_buf), "%zu NSO", p->exefs_file_count);
            int w = text_width(&FONT_SM, chip_buf) + 16;
            if (cx + w <= max_right) cx += draw_micro_chip(fb, sp, cx, y + 49, chip_buf, COL_CHIP_BG, COL_MUTED) + 6;
        }
        if (p->patch_count > 0) {
            if (p->enabled_patch_count == p->patch_count) snprintf(chip_buf, sizeof(chip_buf), "%zu IPS", p->patch_count);
            else snprintf(chip_buf, sizeof(chip_buf), "%zu/%zu IPS", p->enabled_patch_count, p->patch_count);
            int w = text_width(&FONT_SM, chip_buf) + 16;
            if (cx + w <= max_right) cx += draw_micro_chip(fb, sp, cx, y + 49, chip_buf, COL_CYAN_BG, COL_CYAN) + 6;
        }
        if (p->aoc_count > 0) {
            snprintf(chip_buf, sizeof(chip_buf), "%u DLC", (unsigned)p->aoc_count);
            int w = text_width(&FONT_SM, chip_buf) + 16;
            if (cx + w <= max_right) cx += draw_micro_chip(fb, sp, cx, y + 49, chip_buf, COL_PURPLE_BG, COL_PURPLE) + 6;
        }
    }

    draw_scrollbar(fb, sp, LIST_X + ROW_W + 10, LIST_Y + 4, LIST_PAGE * (ROW_H + ROW_GAP) - ROW_GAP - 8, cur_page, pages);
}

static void render_hosts_view(uint32_t* fb, uint32_t sp,
                              const VesperConsoleCatalog* cc,
                              HostFilterMode filter_mode,
                              size_t ct_idx) {
    draw_text_aa(fb, sp, &FONT_LG, LIST_X, 26, "Console Hosts", COL_TEXT);

    /* Touch-clickable segmented filter pills: All | SW1 | SW2 | S2E */
    int px = LIST_X + 232;
    for (int i = 0; i < 4; i++) {
        HostFilterMode fm = HOST_FILTER_ORDER[i];
        bool cur = (fm == filter_mode);
        uint32_t accent = (fm == HOST_FILTER_SW1) ? COL_PURPLE
                        : (fm == HOST_FILTER_SW2) ? COL_CYAN
                        : (fm == HOST_FILTER_S2E) ? COL_GREEN : COL_CYAN;
        uint32_t bg = cur ? ((fm == HOST_FILTER_SW1) ? COL_PURPLE_BG
                           : (fm == HOST_FILTER_S2E) ? COL_GREEN_BG : COL_CYAN_BG)
                          : COL_CARD;
        int pw = draw_pill(fb, sp, &FONT_SM, px, 33, HOST_FILTER_LABELS[i],
                           bg, cur ? accent : COL_BORDER, cur ? accent : COL_MUTED);
        px += pw + 8;
    }
    draw_text_aa(fb, sp, &FONT_SM, px + 4, 38, "[X / </>]", COL_DIM);

    /* 3 Active Host Slot Mini-Cards (SW1 | SW2 | S2E) */
    const int gap = 12;
    const int sw = (ROW_W - gap * 2) / 3;
    const char* slot_tags[3] = {"SW1 HOST", "SW2 HOST", "S2E HOST"};
    const uint32_t slot_cols[3] = {COL_PURPLE, COL_CYAN, COL_GREEN};
    const char* slot_tids[3] = {
        cc ? cc->selected_sw1_str : "",
        cc ? cc->selected_sw2_str : "",
        cc ? cc->selected_s2e_str : ""
    };
    const char* slot_names[3] = {
        cc ? cc->selected_sw1_name : "",
        cc ? cc->selected_sw2_name : "",
        cc ? cc->selected_s2e_name : ""
    };
    for (int i = 0; i < 3; i++) {
        int sx = LIST_X + i * (sw + gap);
        bool set = (slot_tids[i][0] != '\0');
        draw_card(fb, sp, sx, 86, sw, 72, 12, 1, set ? COL_BORDER_HI : COL_BORDER, COL_CARD_DEEP, false);
        fill_rounded_rect(fb, sp, sx + 14, 87, sw - 28, 3, 1, slot_cols[i]);
        draw_text_aa(fb, sp, &FONT_SM, sx + 16, 95, slot_tags[i], slot_cols[i]);
        const char* val = set ? (slot_names[i][0] ? slot_names[i] : slot_tids[i]) : "Not set (pick below)";
        draw_text_trunc(fb, sp, &FONT_SM, sx + 16, 122, val, set ? COL_TEXT : COL_DIM, sw - 32);
    }

    size_t indices[VESPER_MAX_CONSOLE_TITLES];
    size_t fcount = vesper_console_filter(cc, filter_mode, indices, VESPER_MAX_CONSOLE_TITLES);

    char meta[64];
    size_t pages = (fcount + HOSTS_PAGE - 1) / HOSTS_PAGE;
    size_t cur_page = fcount ? (ct_idx / HOSTS_PAGE) : 0;
    snprintf(meta, sizeof(meta), "%zu title(s)  |  Pg %u/%u",
             fcount, (unsigned)(cur_page + 1), (unsigned)(pages ? pages : 1));
    int mw = text_width(&FONT_SM, meta);
    draw_text_aa(fb, sp, &FONT_SM, LIST_X + ROW_W - mw, 39, meta, COL_MUTED);

    if (!cc || !cc->ns_ok) {
        draw_card(fb, sp, LIST_X, HOSTS_Y, ROW_W, 180, 16, 1, COL_AMBER, COL_CARD, true);
        draw_text_aa(fb, sp, &FONT_MD, LIST_X + 32, HOSTS_Y + 34, "Console title scanner unavailable", COL_AMBER);
        char emsg[128];
        snprintf(emsg, sizeof(emsg), "nsInitialize returned 0x%x. You can still place games in /ns2jb-modloader/contents/<TID>/games/",
                 cc ? cc->ns_rc : 0u);
        draw_text_trunc(fb, sp, &FONT_SM, LIST_X + 32, HOSTS_Y + 82, emsg, COL_MUTED, ROW_W - 64);
        return;
    }
    if (fcount == 0) {
        draw_card(fb, sp, LIST_X, HOSTS_Y, ROW_W, 160, 16, 1, COL_BORDER, COL_CARD, true);
        draw_text_aa(fb, sp, &FONT_MD, LIST_X + 32, HOSTS_Y + 36, "No installed titles match this filter", COL_AMBER);
        draw_text_aa(fb, sp, &FONT_SM, LIST_X + 32, HOSTS_Y + 82,
                     "Press [X], [</>] or [ZR], or tap a filter pill above (All / SW1 / SW2 / S2E).", COL_MUTED);
        return;
    }

    if (ct_idx >= fcount) ct_idx = 0;
    cur_page = ct_idx / HOSTS_PAGE;
    size_t page_start = cur_page * HOSTS_PAGE;

    for (size_t slot = 0; slot < HOSTS_PAGE; slot++) {
        size_t pos = page_start + slot;
        if (pos >= fcount) break;
        const VesperConsoleTitle* t = &cc->titles[indices[pos]];
        bool sel = (pos == ct_idx);
        bool is_active_host = t->is_switch1
            ? (strcmp(cc->selected_sw1_str, t->title_id_str) == 0)
            : (t->is_s2e ? (strcmp(cc->selected_s2e_str, t->title_id_str) == 0)
                         : (strcmp(cc->selected_sw2_str, t->title_id_str) == 0));

        int y = HOSTS_Y + (int)slot * (HOSTS_ROW_H + HOSTS_GAP);
        uint32_t border = sel ? COL_CYAN : (is_active_host ? COL_GREEN : COL_BORDER);
        uint32_t bg     = sel ? COL_CARD_HOVER : COL_CARD;
        draw_card(fb, sp, LIST_X, y, ROW_W, HOSTS_ROW_H, 14, sel ? 2 : 1, border, bg, true);

        if (sel || is_active_host) {
            fill_rounded_rect(fb, sp, LIST_X + 6, y + 14, 4, HOSTS_ROW_H - 28, 2, sel ? COL_CYAN : COL_GREEN);
        }

        uint32_t tbg = t->is_s2e ? COL_GREEN_BG : (t->is_switch1 ? COL_PURPLE_BG : COL_CYAN_BG);
        uint32_t tfg = t->is_s2e ? COL_GREEN : (t->is_switch1 ? COL_PURPLE : COL_CYAN);
        const char* tag = t->is_s2e ? "S2E" : (t->is_switch1 ? "SW1" : "SW2");
        int ix = LIST_X + 18;
        int iy = y + (HOSTS_ROW_H - VESPER_ICON_SZ) / 2;
        if (t->icon_rgba) {
            draw_card(fb, sp, ix - 1, iy - 1, VESPER_ICON_SZ + 2, VESPER_ICON_SZ + 2, 12, 1,
                      sel ? COL_BORDER_HI : COL_BORDER, COL_CARD_DEEP, false);
            blit_rounded_icon(fb, sp, ix, iy, VESPER_ICON_SZ, VESPER_ICON_SZ, 11, t->icon_rgba);
        } else {
            draw_card(fb, sp, ix, iy, VESPER_ICON_SZ, VESPER_ICON_SZ, 11, 1, tfg, tbg, false);
            draw_text_aa(fb, sp, &FONT_SM, ix + (VESPER_ICON_SZ - text_width(&FONT_SM, tag)) / 2, iy + 16, tag, tfg);
        }

        const char* cta_lbl = is_active_host ? "ACTIVE HOST" : (sel ? "A  Set as Host" : NULL);
        int cta_w = cta_lbl ? (text_width(&FONT_SM, cta_lbl) + 26) : 0;
        if (is_active_host) {
            draw_pill(fb, sp, &FONT_SM, LIST_X + ROW_W - cta_w - 18, y + (HOSTS_ROW_H - (FONT_SM.line_h + 8)) / 2,
                      cta_lbl, COL_GREEN_BG, COL_GREEN, COL_GREEN);
        } else if (sel) {
            draw_pill(fb, sp, &FONT_SM, LIST_X + ROW_W - cta_w - 18, y + (HOSTS_ROW_H - (FONT_SM.line_h + 8)) / 2,
                      cta_lbl, COL_CYAN, 0, COL_BG);
        }

        int tx = LIST_X + 88;
        int max_right = LIST_X + ROW_W - 28 - (cta_w ? (cta_w + 14) : 0);
        int cur_x = tx;
        if (t->icon_rgba) {
            cur_x += draw_micro_chip(fb, sp, cur_x, y + 15, tag, tbg, tfg) + 8;
        }
        draw_text_trunc(fb, sp, &FONT_MD, cur_x, y + 14, t->name, COL_TEXT, max_right - cur_x);

        /* Host Quality Pill + Capability Micro-Chips */
        uint32_t gbg = (t->host_grade >= 2) ? COL_GREEN_BG : (t->host_grade == 1 ? COL_AMBER_BG : COL_RED_BG);
        uint32_t gfg = (t->host_grade >= 2) ? COL_GREEN    : (t->host_grade == 1 ? COL_AMBER    : COL_RED);
        const char* grade_lbl = (t->host_grade >= 2) ? "Best Host"
                              : (t->host_grade == 1) ? (t->logo_handling == 1 ? "Manual Logo" : "Good Host")
                              : (t->logo_handling < 0 ? "Info N/A" : "Limited");
        int cx = tx;
        cx += draw_micro_chip(fb, sp, cx, y + 51, grade_lbl, gbg, gfg) + 6;
        if (t->logo_handling == 0 && cx + 88 <= max_right) {
            cx += draw_micro_chip(fb, sp, cx, y + 51, "Auto Logo", COL_CHIP_BG, COL_TEXT2) + 6;
        }
        if (t->save_mb > 0) {
            char sb[24];
            snprintf(sb, sizeof(sb), "%uMB Save", (unsigned)t->save_mb);
            int w = text_width(&FONT_SM, sb) + 16;
            if (cx + w <= max_right) cx += draw_micro_chip(fb, sp, cx, y + 51, sb, COL_CHIP_BG, COL_TEXT2) + 6;
        }
        if (t->cache_mb > 0 && cx + 66 <= max_right) {
            cx += draw_micro_chip(fb, sp, cx, y + 51, "Cache", COL_CHIP_BG, COL_MUTED) + 6;
        }
        if (t->has_local_comm && cx + 52 <= max_right) {
            cx += draw_micro_chip(fb, sp, cx, y + 51, "LDN", COL_CHIP_BG, COL_MUTED) + 6;
        }
        if (t->bcat_mb > 0 && cx + 58 <= max_right) {
            cx += draw_micro_chip(fb, sp, cx, y + 51, "BCAT", COL_CHIP_BG, COL_MUTED) + 6;
        }
        if (t->logo_handling < 0 && cx + 140 <= max_right) {
            draw_text_trunc(fb, sp, &FONT_SM, cx + 4, y + 52, t->title_id_str, COL_DIM, max_right - cx - 4);
        }
    }

    draw_scrollbar(fb, sp, LIST_X + ROW_W + 10, HOSTS_Y + 4, HOSTS_PAGE * (HOSTS_ROW_H + HOSTS_GAP) - HOSTS_GAP - 8, cur_page, pages);
}

static void render_patch_modal(uint32_t* fb, uint32_t sp,
                               const VesperProfile* p,
                               size_t sel_idx) {
    if (!p) return;
    /* Real alpha-dimmed scrim across the full 720p viewport */
    dim_rect(fb, sp, 0, 0, GUI_WIDTH, GUI_HEIGHT, 165);

    draw_card(fb, sp, MODAL_X, MODAL_Y, MODAL_W, MODAL_H, 18, 2, COL_CYAN, COL_CARD_DEEP, true);

    const char* title = p->display_name[0] ? p->display_name : p->name;
    char hdr[140];
    snprintf(hdr, sizeof(hdr), "Mods & IPS Patches  -  %s", title);
    draw_text_trunc(fb, sp, &FONT_MD, MODAL_X + 28, MODAL_Y + 22, hdr, COL_TEXT, MODAL_W - 180);

    char cnt_pill[32];
    snprintf(cnt_pill, sizeof(cnt_pill), "%zu / %zu ON", p->enabled_patch_count, p->patch_count);
    int cpw = text_width(&FONT_SM, cnt_pill) + 26;
    draw_pill(fb, sp, &FONT_SM, MODAL_X + MODAL_W - cpw - 24, MODAL_Y + 20, cnt_pill,
              p->enabled_patch_count ? COL_GREEN_BG : COL_CARD,
              p->enabled_patch_count ? COL_GREEN : COL_BORDER,
              p->enabled_patch_count ? COL_GREEN : COL_MUTED);

    draw_text_trunc(fb, sp, &FONT_SM, MODAL_X + 28, MODAL_Y + 56,
                    "Tap or press [A] to toggle any .ips / .ips32 / .pchtxt mod ON or OFF. Press [B] when done.",
                    COL_MUTED, MODAL_W - 56);
    fill_rect(fb, sp, MODAL_X + 24, MODAL_Y + 86, MODAL_W - 48, 1, COL_BORDER);

    if (p->patch_count == 0) {
        draw_text_aa(fb, sp, &FONT_MD, MODAL_X + 36, MODAL_Y + 132, "No IPS / pchtxt patches found for this game", COL_AMBER);
        draw_text_wrapped(fb, sp, &FONT_SM, MODAL_X + 36, MODAL_Y + 174,
                          "Drop .ips, .ips32, or .pchtxt files (60fps, cheats, SDK fixes) into exefs_patches/ or run 'Patch Existing SD Games' in KaiVesper-Prep.",
                          COL_TEXT2, MODAL_W - 72, 3);
        return;
    }

    const size_t PAGE = 6;
    if (sel_idx >= p->patch_count) sel_idx = 0;
    size_t pages = (p->patch_count + PAGE - 1) / PAGE;
    size_t cur_page = sel_idx / PAGE;
    size_t start = cur_page * PAGE;
    for (size_t slot = 0; slot < PAGE; slot++) {
        size_t i = start + slot;
        if (i >= p->patch_count) break;
        const VesperPatchFile* pf = &p->patches[i];
        bool sel = (i == sel_idx);
        int ry = MODAL_ROW0 + (int)slot * MODAL_STEP;
        draw_card(fb, sp, MODAL_X + 24, ry, MODAL_W - 56, 50, 10, sel ? 2 : 1,
                  sel ? COL_CYAN : COL_BORDER, sel ? COL_CARD_HOVER : COL_CARD, false);

        const char* disp = pf->name;
        if (strncmp(disp, "exefs_patches/", 14) == 0) disp += 14;
        char sz[24];
        vesper_fmt_size(pf->size, sz, sizeof(sz));
        char row_lbl[140];
        snprintf(row_lbl, sizeof(row_lbl), "%s  (%s)", disp, sz);
        draw_text_trunc(fb, sp, &FONT_SM, MODAL_X + 42, ry + 13, row_lbl,
                        pf->enabled ? COL_TEXT : COL_DIM, MODAL_W - 180);

        draw_toggle(fb, sp, MODAL_X + MODAL_W - 92, ry + 14, pf->enabled, COL_GREEN);
    }

    draw_scrollbar(fb, sp, MODAL_X + MODAL_W - 22, MODAL_ROW0, (int)(PAGE * MODAL_STEP) - 10, cur_page, pages);
}

static void render_saves_view(uint32_t* fb, uint32_t sp,
                              const VesperKaihenCtx* kh,
                              const VesperResidentState* rs,
                              const VesperSaveCtx* sv,
                              const VesperCatalog* cat,
                              const VesperConsoleCatalog* cc,
                              size_t host_idx,
                              const VesperSdSpace* sd_space) {
    draw_text_aa(fb, sp, &FONT_LG, LIST_X, 26, "Saves & System", COL_TEXT);

    const VesperHost* h = (cat && cat->host_count > 0 && host_idx < cat->host_count) ? &cat->hosts[host_idx] : NULL;
    const char* host_tid = h ? h->title_id_str : "";
    const char* host_name = (h && cc) ? vesper_console_lookup_name(cc, host_tid) : NULL;
    bool has_init_bak = (sv && h && sv->has_initial_backup);

    char hdr_line[140];
    if (sv && sv->user_count > 0) {
        snprintf(hdr_line, sizeof(hdr_line), "Host: %.20s  |  User: %.14s (%zu/%zu)  |  Slot: %.16s",
                 host_name ? host_name : (host_tid[0] ? host_tid : "None"),
                 sv->users[sv->selected_user].nickname, sv->selected_user + 1, sv->user_count,
                 sv->active_owner);
    } else {
        snprintf(hdr_line, sizeof(hdr_line), "Host: %.26s  |  No Switch 2 account found",
                 host_name ? host_name : (host_tid[0] ? host_tid : "None"));
    }
    int hw = text_width(&FONT_SM, hdr_line);
    int hx = LIST_X + ROW_W - hw;
    if (hx < LIST_X + 240) hx = LIST_X + 240;
    draw_text_trunc(fb, sp, &FONT_SM, hx, 39, hdr_line, COL_CYAN, LIST_X + ROW_W - hx);

    /* Card 1: Interactive Settings Grid + Contextual Explanation (y=84..394) */
    draw_card(fb, sp, LIST_X, 84, ROW_W, 310, 16, 1, COL_BORDER, COL_CARD, true);
    draw_text_aa(fb, sp, &FONT_SM, SYS_COL0_X + 4, 94, "SAVE PROTECTION & STAND-IN", COL_CYAN);
    draw_text_aa(fb, sp, &FONT_SM, SYS_COL1_X + 4, 94, "KAIHEN & BOOT CONFIG", COL_PURPLE);

    size_t sel = kh ? (kh->sys_sel % 8) : 0;
    const int col_x[2] = {SYS_COL0_X, SYS_COL1_X};

    static const char* TITLES[8] = {
        "Service Stand-in (SAC+AOC)",
        "SD Direct Saves",
        "Restore _stock NAND Save",
        "Restore Factory Backup",
        "Auto NAND Save-Swap",
        "kaihen.ini: LayeredFS",
        "kaihen.ini: Override Key",
        "kaihen.ini: Cheat Attach"
    };
    static const char* HELP_TEXT[8] = {
        "Injects KaiVesper Service Stand-in for isolated SD saves, DLC (AOC), and missing service emulation. Press [A] to cycle ON / ON+Log / OFF.",
        "Redirects game saves directly to /vesper/sd_saves/ on MicroSD so your Host NAND save is never touched. Recommended ON.",
        "Flushes current profile save and restores the Host game's original _stock save back to NAND.",
        "Emergency recovery: restores the untouched initial factory backup (_stock_initial_backup) created on first swap.",
        "Fallback NAND save isolation when SD Direct Saves is OFF. Swaps Host NAND save automatically per game.",
        "Toggles kaiHEN's built-in LayeredFS engine in /kaihen/config/kaihen.ini (takes effect on next kaiHEN boot).",
        "Cycles the button held while launching a game to open hbmenu (R, ZR, L, ZL, PLUS, MINUS). Applies next boot.",
        "Enables kaiHEN's attach module for cheat/plugin NROs in /kaihen/config/kaihen.ini (applies next boot)."
    };

    bool si_en = (!kh || kh->opts.standin_enabled);
    bool si_dbg = (si_en && kh && kh->opts.standin_debug);
    bool sd_en = (si_en && (!kh || kh->opts.sd_saves_enabled));
    bool lfs_ini = (!kh || kh->ini.layeredfs_enabled);
    bool att_ini = (kh && kh->ini.attach_enabled);

    for (size_t i = 0; i < 8; i++) {
        int cx = col_x[i / 4];
        int cy = SYS_ROW0_Y + (int)(i % 4) * (SYS_ROW_H + SYS_ROW_GAP);
        bool is_sel = (i == sel);
        draw_card(fb, sp, cx, cy, SYS_COL_W, SYS_ROW_H, 10, is_sel ? 2 : 1,
                  is_sel ? COL_CYAN : COL_BORDER,
                  is_sel ? COL_CARD_HOVER : COL_CARD_DEEP, false);
        if (is_sel) {
            fill_rounded_rect(fb, sp, cx + 5, cy + 10, 3, SYS_ROW_H - 20, 1, COL_CYAN);
        }
        draw_text_trunc(fb, sp, &FONT_SM, cx + 16, cy + 11, TITLES[i],
                        is_sel ? COL_TEXT : COL_TEXT2, SYS_COL_W - 140);

        if (i == 0 && si_dbg) {
            int vw = text_width(&FONT_SM, "ON + Log") + 22;
            draw_pill(fb, sp, &FONT_SM, cx + SYS_COL_W - vw - 10, cy + 7, "ON + Log", COL_CYAN_BG, COL_CYAN, COL_CYAN);
        } else if (i == 0) {
            draw_toggle(fb, sp, cx + SYS_COL_W - 56, cy + 12, si_en, COL_GREEN);
        } else if (i == 1) {
            draw_toggle(fb, sp, cx + SYS_COL_W - 56, cy + 12, sd_en, COL_CYAN);
        } else if (i == 2) {
            bool is_stk = (sv && strcmp(sv->active_owner, "_stock") == 0);
            const char* lbl = is_stk ? "At _stock" : "Restore";
            int vw = text_width(&FONT_SM, lbl) + 22;
            draw_pill(fb, sp, &FONT_SM, cx + SYS_COL_W - vw - 10, cy + 7, lbl,
                      is_stk ? COL_CARD : COL_CYAN_BG, is_stk ? COL_BORDER : COL_CYAN, is_stk ? COL_DIM : COL_CYAN);
        } else if (i == 3) {
            const char* lbl = has_init_bak ? "Restore" : "None yet";
            int vw = text_width(&FONT_SM, lbl) + 22;
            draw_pill(fb, sp, &FONT_SM, cx + SYS_COL_W - vw - 10, cy + 7, lbl,
                      has_init_bak ? COL_AMBER_BG : COL_CARD, has_init_bak ? COL_AMBER : COL_BORDER, has_init_bak ? COL_AMBER : COL_DIM);
        } else if (i == 4) {
            if (sd_en) {
                int vw = text_width(&FONT_SM, "SD Direct") + 22;
                draw_pill(fb, sp, &FONT_SM, cx + SYS_COL_W - vw - 10, cy + 7, "SD Direct", COL_CYAN_BG, COL_CYAN, COL_CYAN);
            } else {
                draw_toggle(fb, sp, cx + SYS_COL_W - 56, cy + 12, (sv && sv->auto_swap_enabled), COL_GREEN);
            }
        } else if (i == 5) {
            draw_toggle(fb, sp, cx + SYS_COL_W - 56, cy + 12, lfs_ini, COL_GREEN);
        } else if (i == 6) {
            const char* kstr = (kh && kh->ini.override_key[0]) ? kh->ini.override_key : "R";
            int vw = text_width(&FONT_SM, kstr) + 26;
            draw_pill(fb, sp, &FONT_SM, cx + SYS_COL_W - vw - 10, cy + 7, kstr, COL_CYAN_BG, COL_CYAN, COL_CYAN);
        } else if (i == 7) {
            draw_toggle(fb, sp, cx + SYS_COL_W - 56, cy + 12, att_ini, COL_PURPLE);
        }
    }

    /* Live contextual help strip inside Card 1 */
    draw_card(fb, sp, LIST_X + 24, 342, ROW_W - 48, 38, 9, 1, COL_BORDER, COL_CARD_DEEP, false);
    draw_circle(fb, sp, LIST_X + 40, 361, 4, COL_CYAN);
    draw_text_trunc(fb, sp, &FONT_SM, LIST_X + 52, 349, HELP_TEXT[sel], COL_TEXT2, ROW_W - 88);

    /* Card 2: System Health & MicroSD Storage Bar (y=406..576) */
    draw_card(fb, sp, LIST_X, 406, ROW_W, 170, 16, 1, COL_BORDER, COL_CARD, true);
    draw_text_aa(fb, sp, &FONT_MD, LIST_X + 24, 418, "System Health & Storage", COL_TEXT);

    char ver_pill[32];
    snprintf(ver_pill, sizeof(ver_pill), "KaiVesper v%s", VESPER_VERSION_STR);
    int vpw = text_width(&FONT_SM, ver_pill) + 26;
    draw_pill(fb, sp, &FONT_SM, LIST_X + ROW_W - vpw - 24, 417, ver_pill, COL_CYAN_BG, COL_CYAN, COL_CYAN);

    bool kh_patched_28 = (kh && kh->has_native_lfs && kh->has_meta_merge && kh->has_direct_romfs);
    bool kh_partial_28 = (kh && kh->has_native_lfs && (kh->has_meta_merge || kh->has_direct_romfs));
    const char* kh_str = (kh && kh->open && kh->has_fs_helpers) ? "Patched kaiHEN (NS2LFS02 Ready)"
                       : kh_patched_28 ? "kaiHEN 20261201+ Patched (MetaMerge + DirectRomfs)"
                       : kh_partial_28 ? "kaiHEN 20261201+ Patched (MetaMerge)"
                       : (kh && kh->has_native_lfs) ? "Stock kaiHEN (romfs.replace / no meta.bin)"
                       : (kh && kh->open) ? "Old Stock kaiHEN (Update recommended)"
                       : "kaiHEN Not Detected";
    uint32_t kh_col = (kh && ((kh->open && kh->has_fs_helpers) || kh_partial_28)) ? COL_GREEN : COL_AMBER;

    bool kh_lfs_active = (kh && kh->has_native_lfs && kh->lfs_has_any_active);
    const char* fs_str = (rs && rs->installed && rs->active_count > 0) ? "Hot-Swap Active (Zero Reboot)"
                       : kh_lfs_active ? "Native LayeredFS Active"
                       : kh_patched_28 ? "Native LayeredFS Ready"
                       : (kh && kh->has_native_lfs) ? "Stock LayeredFS Ready"
                       : "Not Loaded Yet";
    uint32_t fs_col = ((rs && rs->installed && rs->active_count > 0) || kh_lfs_active) ? COL_CYAN
                    : kh_partial_28 ? COL_GREEN : COL_AMBER;

    draw_text_aa(fb, sp, &FONT_SM, LIST_X + 24, 456, "kaiHEN:", COL_MUTED);
    draw_text_trunc(fb, sp, &FONT_SM, LIST_X + 106, 456, kh_str, kh_col, 430);
    draw_text_aa(fb, sp, &FONT_SM, LIST_X + 554, 456, "Engine:", COL_MUTED);
    draw_text_trunc(fb, sp, &FONT_SM, LIST_X + 634, 456, fs_str, fs_col, ROW_W - 658);

    /* Library summary chips */
    size_t n_sw2 = 0, n_s2e = 0, n_sw1 = 0, n_meta = 0, n_ips = 0;
    if (cat) {
        for (size_t hi = 0; hi < cat->host_count; hi++) {
            const VesperHost* hh = &cat->hosts[hi];
            for (size_t pi = 0; pi < hh->profile_count; pi++) {
                const VesperProfile* pp = &hh->profiles[pi];
                if (hh->is_switch1) n_sw1++;
                else if (hh->is_s2e || pp->is_s2e_game) n_s2e++;
                else n_sw2++;
                if (pp->has_meta_bin) n_meta++;
                if (pp->enabled_patch_count > 0) n_ips++;
            }
        }
    }
    draw_text_aa(fb, sp, &FONT_SM, LIST_X + 24, 490, "Library:", COL_MUTED);
    int lcx = LIST_X + 106;
    char lbuf[32];
    snprintf(lbuf, sizeof(lbuf), "%zu SW2", n_sw2);
    lcx += draw_micro_chip(fb, sp, lcx, 489, lbuf, COL_CYAN_BG, COL_CYAN) + 8;
    snprintf(lbuf, sizeof(lbuf), "%zu S2E", n_s2e);
    lcx += draw_micro_chip(fb, sp, lcx, 489, lbuf, COL_GREEN_BG, COL_GREEN) + 8;
    snprintf(lbuf, sizeof(lbuf), "%zu SW1", n_sw1);
    lcx += draw_micro_chip(fb, sp, lcx, 489, lbuf, COL_PURPLE_BG, COL_PURPLE) + 8;
    snprintf(lbuf, sizeof(lbuf), "%zu meta.bin", n_meta);
    lcx += draw_micro_chip(fb, sp, lcx, 489, lbuf, COL_CHIP_BG, COL_TEXT2) + 8;
    snprintf(lbuf, sizeof(lbuf), "%zu IPS active", n_ips);
    draw_micro_chip(fb, sp, lcx, 489, lbuf, COL_CHIP_BG, COL_TEXT2);

    /* Visual MicroSD Storage Bar */
    draw_text_aa(fb, sp, &FONT_SM, LIST_X + 24, 530, "MicroSD:", COL_MUTED);
    const int bar_x = LIST_X + 106;
    const int bar_w = 520;
    const int bar_y = 537;
    const int bar_h = 12;
    fill_rounded_rect(fb, sp, bar_x, bar_y, bar_w, bar_h, 6, COL_CARD_DEEP);
    if (sd_space && sd_space->ok && sd_space->total_bytes > 0) {
        uint64_t used = (sd_space->total_bytes > sd_space->free_bytes)
                      ? (sd_space->total_bytes - sd_space->free_bytes) : 0;
        int fill_w = (int)((used * (uint64_t)bar_w) / sd_space->total_bytes);
        if (fill_w < 8 && used > 0) fill_w = 8;
        if (fill_w > bar_w) fill_w = bar_w;
        uint32_t sd_col = (sd_space->free_bytes < (2ULL << 30)) ? COL_RED
                        : (sd_space->free_bytes < (10ULL << 30)) ? COL_AMBER : COL_GREEN;
        fill_rounded_rect(fb, sp, bar_x, bar_y, fill_w, bar_h, 6, sd_col);
        char sfree[24], stot[24], sstr[80];
        vesper_fmt_size(sd_space->free_bytes, sfree, sizeof(sfree));
        vesper_fmt_size(sd_space->total_bytes, stot, sizeof(stot));
        snprintf(sstr, sizeof(sstr), "%s free  /  %s total", sfree, stot);
        draw_text_trunc(fb, sp, &FONT_SM, bar_x + bar_w + 16, 530, sstr, sd_col, ROW_W - (bar_x - LIST_X) - bar_w - 36);
    } else {
        draw_text_aa(fb, sp, &FONT_SM, bar_x + bar_w + 16, 530, "Unavailable", COL_DIM);
    }
}

static void render_guide_view(uint32_t* fb, uint32_t sp) {
    draw_text_aa(fb, sp, &FONT_LG, LIST_X, 26, "Quick Guide", COL_TEXT);
    draw_text_aa(fb, sp, &FONT_SM, LIST_X + 206, 39, "4 simple steps to load, hot-swap, and mod games on Switch 2", COL_MUTED);

    static const char* STEP_NUM[4] = {"1", "2", "3", "4"};
    static const char* STEPS_T[4] = {
        "Pick Your Console Hosts",
        "Load & Quick Launch",
        "SD Direct Saves & Stand-in",
        "Hot-Swap & Mods / IPS"
    };
    static const char* STEPS_D[4] = {
        "Open the Hosts tab [R] and press [A] to assign your SW2, S2E, and SW1 Host titles once. Every game auto-routes by generation.",
        "In Games, press [A] to load or hot-swap a game. Press [A] a second time for instant Quick Launch, or [+] to return Home.",
        "SD Direct Saves (default ON) store each game's saves safely in /vesper/sd_saves/ so your Host NAND save is never modified.",
        "Close the running game, reopen KaiVesper, and pick the next title with zero reboot. Press [Right] on any game to toggle IPS/.pchtxt mods."
    };
    static const uint32_t COLS[4]    = {COL_CYAN,    COL_GREEN,    COL_CORAL,    COL_PURPLE};
    static const uint32_t BG_COLS[4] = {COL_CYAN_BG, COL_GREEN_BG, COL_CORAL_BG, COL_PURPLE_BG};

    const int gap = 16;
    const int cw = (ROW_W - gap) / 2;
    const int ch = 172;
    for (int i = 0; i < 4; i++) {
        int col = i % 2;
        int row = i / 2;
        int x = LIST_X + col * (cw + gap);
        int y = 90 + row * (ch + gap);
        draw_card(fb, sp, x, y, cw, ch, 16, 1, COL_BORDER, COL_CARD, true);
        fill_rounded_rect(fb, sp, x + 16, y + 1, cw - 32, 3, 1, COLS[i]);
        draw_circle(fb, sp, x + 36, y + 38, 16, BG_COLS[i]);
        draw_text_aa(fb, sp, &FONT_MD, x + 36 - text_width(&FONT_MD, STEP_NUM[i]) / 2, y + 23, STEP_NUM[i], COLS[i]);
        draw_text_trunc(fb, sp, &FONT_MD, x + 64, y + 23, STEPS_T[i], COL_TEXT, cw - 82);
        draw_text_wrapped(fb, sp, &FONT_SM, x + 22, y + 72, STEPS_D[i], COL_TEXT2, cw - 44, 3);
    }

    /* Compact Controller Quick Reference Footer Card */
    draw_card(fb, sp, LIST_X, 474, ROW_W, 102, 16, 1, COL_BORDER, COL_CARD_DEEP, false);
    draw_text_aa(fb, sp, &FONT_SM, LIST_X + 24, 486, "CONTROLLER & TOUCH SHORTCUTS", COL_CYAN);
    int rx = LIST_X + 24;
    rx += draw_btn_hint(fb, sp, rx, 524, "A",  COL_CYAN,      COL_BG,     "Load / Launch", COL_TEXT2);
    rx += draw_btn_hint(fb, sp, rx, 524, ">",  COL_CARD,      COL_CYAN,   "Mods / IPS",    COL_TEXT2);
    rx += draw_btn_hint(fb, sp, rx, 524, "X",  COL_CORAL_BG,  COL_CORAL,  "Stock Mode",    COL_TEXT2);
    rx += draw_btn_hint(fb, sp, rx, 524, "ZR", COL_PURPLE_BG, COL_PURPLE, "SW2/S2E/SW1",   COL_TEXT2);
    rx += draw_btn_hint(fb, sp, rx, 524, "ZL", COL_CARD,      COL_TEXT,   "User",          COL_TEXT2);
    draw_btn_hint(fb, sp, rx, 524, "B",  COL_CARD,      COL_GREEN,  "Safe Check",    COL_TEXT2);
}

void vesper_gui_render(KaiVesperTab active_tab,
                       const VesperKaihenCtx* kh,
                       const VesperResidentState* rs,
                       const VesperSaveCtx* sv,
                       const VesperCatalog* cat,
                       const VesperConsoleCatalog* cc,
                       const VesperSdSpace* sd_space,
                       const VesperPatchModal* patch_modal,
                       size_t host_idx,
                       size_t prof_idx,
                       HostFilterMode host_filter,
                       size_t ct_idx,
                       const char* toast_msg,
                       VesperToastKind toast_kind,
                       bool busy) {
    if (!g_fb_ready) return;

    u32 stride_bytes = 0;
    uint32_t* fb = (uint32_t*)framebufferBegin(&g_fb, &stride_bytes);
    if (!fb) return;
    uint32_t sp = stride_bytes / 4;

    /* Clean Obsidian canvas + left navigation rail */
    fill_rect(fb, sp, 0, 0, GUI_WIDTH, GUI_HEIGHT, COL_BG);
    fill_rect(fb, sp, 0, 0, SB_W, GUI_HEIGHT, COL_SIDEBAR);
    fill_rect(fb, sp, SB_W, 0, 1, GUI_HEIGHT, COL_BORDER);
    fill_rect(fb, sp, 0, 0, SB_W / 2, 4, COL_CYAN);
    fill_rect(fb, sp, SB_W / 2, 0, SB_W / 2, 4, COL_CORAL);

    /* Sidebar Brand */
    fill_rounded_rect(fb, sp, 20, 26, 15, 38, 7, COL_CYAN);
    fill_rounded_rect(fb, sp, 39, 26, 15, 38, 7, COL_CORAL);
    draw_circle(fb, sp, 27, 36, 3, COL_SIDEBAR);
    draw_circle(fb, sp, 46, 52, 3, COL_SIDEBAR);
    draw_text_aa(fb, sp, &FONT_LG, 66, 20, "KaiVesper", COL_TEXT);
    char sub_ver[32];
    snprintf(sub_ver, sizeof(sub_ver), "v%s  |  Switch 2", VESPER_VERSION_STR);
    draw_text_aa(fb, sp, &FONT_SM, 68, 56, sub_ver, COL_DIM);

    /* Sidebar 4 Navigation Buttons with Vector Icons */
    static const char* NAV_LABELS[TAB_COUNT] = {"Games", "Hosts", "Saves & System", "Guide"};
    for (int i = 0; i < TAB_COUNT; i++) {
        int y = NAV_Y + i * (NAV_H + NAV_GAP);
        bool cur = ((int)active_tab == i);
        draw_card(fb, sp, NAV_X, y, NAV_W, NAV_H, 12, cur ? 1 : 0,
                  cur ? COL_CYAN : 0, cur ? COL_CYAN_BG : COL_SIDEBAR, false);
        if (cur) fill_rounded_rect(fb, sp, NAV_X + 5, y + 12, 4, NAV_H - 24, 2, COL_CYAN);
        draw_nav_icon(fb, sp, i, NAV_X + 18, y + 18, cur ? COL_CYAN : COL_MUTED);
        draw_text_aa(fb, sp, &FONT_MD, NAV_X + 46, y + 13, NAV_LABELS[i], cur ? COL_TEXT : COL_MUTED);
    }

    /* Sidebar Bottom Live Status & MicroSD Card */
    draw_card(fb, sp, 18, 488, 228, 158, 14, 1, COL_BORDER, COL_CARD_DEEP, false);
    bool hot = (rs && rs->installed && rs->active_count > 0) ||
               (kh && kh->has_native_lfs && kh->lfs_has_any_active);
    bool lfs_patched = kh && kh->has_native_lfs && (kh->has_meta_merge || kh->has_direct_romfs);
    bool lfs_stock   = kh && kh->has_native_lfs && !lfs_patched;
    bool ok  = kh && ((kh->open && kh->has_fs_helpers) || lfs_patched);
    uint32_t st_col = hot ? (lfs_stock ? COL_AMBER : COL_GREEN) : (ok ? COL_CYAN : COL_AMBER);
    const char* st_lbl = hot ? (lfs_stock ? "Stock LFS Active" : "Hot-Swap Active")
                       : lfs_patched ? "Patched LFS Ready"
                       : lfs_stock ? "Stock LFS (Limited)"
                       : (ok ? "FS Ready" : "Old Stock kaiHEN");
    draw_circle(fb, sp, 34, 511, 5, st_col);
    draw_text_trunc(fb, sp, &FONT_SM, 48, 500, st_lbl, st_col, 186);

    if (sv && sv->user_count > 0) {
        char uline[48];
        snprintf(uline, sizeof(uline), "User: %.14s", sv->users[sv->selected_user].nickname);
        draw_text_trunc(fb, sp, &FONT_SM, 30, 532, uline, COL_TEXT2, 204);
        if (kh && kh->has_native_lfs && kh->opts.standin_enabled && kh->opts.sd_saves_enabled) {
            draw_text_aa(fb, sp, &FONT_SM, 30, 560, "Saves: SD Direct", COL_CYAN);
        } else {
            char sline[48];
            snprintf(sline, sizeof(sline), "Auto-Save: %s", sv->auto_swap_enabled ? "ON" : "OFF");
            draw_text_aa(fb, sp, &FONT_SM, 30, 560, sline, sv->auto_swap_enabled ? COL_PURPLE : COL_DIM);
        }
    } else {
        draw_text_aa(fb, sp, &FONT_SM, 30, 536, "Empty profile", COL_MUTED);
        draw_text_aa(fb, sp, &FONT_SM, 30, 560, "recommended", COL_DIM);
    }

    /* Sidebar MicroSD mini storage bar */
    fill_rect(fb, sp, 30, 592, 204, 1, COL_BORDER);
    if (sd_space && sd_space->ok && sd_space->total_bytes > 0) {
        char sfree[24], smini[40];
        vesper_fmt_size(sd_space->free_bytes, sfree, sizeof(sfree));
        snprintf(smini, sizeof(smini), "SD: %s free", sfree);
        uint32_t sd_col = (sd_space->free_bytes < (2ULL << 30)) ? COL_RED
                        : (sd_space->free_bytes < (10ULL << 30)) ? COL_AMBER : COL_GREEN;
        draw_text_trunc(fb, sp, &FONT_SM, 30, 598, smini, sd_col, 204);
        fill_rounded_rect(fb, sp, 30, 628, 204, 7, 3, COL_CARD);
        uint64_t used = (sd_space->total_bytes > sd_space->free_bytes)
                      ? (sd_space->total_bytes - sd_space->free_bytes) : 0;
        int fw = (int)((used * 204ULL) / sd_space->total_bytes);
        if (fw < 6 && used > 0) fw = 6;
        if (fw > 204) fw = 204;
        fill_rounded_rect(fb, sp, 30, 628, fw, 7, 3, sd_col);
    } else {
        draw_text_aa(fb, sp, &FONT_SM, 30, 606, "SD space: N/A", COL_DIM);
    }

    /* Main Right View */
    if (active_tab == TAB_LIBRARY)      render_games_view(fb, sp, kh, rs, cat, cc, host_idx, prof_idx);
    else if (active_tab == TAB_HOSTS)   render_hosts_view(fb, sp, cc, host_filter, ct_idx);
    else if (active_tab == TAB_SYSTEM)  render_saves_view(fb, sp, kh, rs, sv, cat, cc, host_idx, sd_space);
    else                                render_guide_view(fb, sp);

    /* Status Toast Bar (right area, y=590..644) */
    uint32_t t_bg = COL_CARD, t_br = COL_BORDER_HI, t_fg = COL_TEXT;
    if (busy)                          { t_bg = COL_CYAN_BG;  t_br = COL_CYAN;  t_fg = COL_CYAN; }
    else if (toast_kind == TOAST_OK)   { t_bg = COL_GREEN_BG; t_br = COL_GREEN; t_fg = COL_GREEN; }
    else if (toast_kind == TOAST_WARN) { t_bg = COL_AMBER_BG; t_br = COL_AMBER; t_fg = COL_AMBER; }
    else if (toast_kind == TOAST_ERR)  { t_bg = COL_RED_BG;   t_br = COL_RED;   t_fg = COL_RED; }

    draw_card(fb, sp, LIST_X, 590, ROW_W, 54, 12, 1, t_br, t_bg, true);
    fill_rounded_rect(fb, sp, LIST_X + 6, 600, 4, 34, 2, t_fg);
    draw_circle(fb, sp, LIST_X + 26, 617, 5, t_fg);
    draw_text_trunc(fb, sp, &FONT_SM, LIST_X + 42, 605,
                    toast_msg && toast_msg[0] ? toast_msg : "Ready.", t_fg, ROW_W - 64);

    /* Modal Overlay rendered ABOVE main view + toast so dimmed scrim looks native */
    if (active_tab == TAB_LIBRARY && patch_modal && patch_modal->open &&
        cat && host_idx < cat->host_count && prof_idx < cat->hosts[host_idx].profile_count) {
        render_patch_modal(fb, sp, &cat->hosts[host_idx].profiles[prof_idx], patch_modal->selected_idx);
    }

    /* Clean Bottom Action Bar */
    fill_rect(fb, sp, 0, 659, GUI_WIDTH, 1, COL_BORDER);
    fill_rect(fb, sp, 0, 660, GUI_WIDTH, 60, COL_SIDEBAR);

    int bx = 22;
    const int by = 676;
    bx += draw_btn_hint(fb, sp, bx, by, "L/R", COL_CARD, COL_CYAN, "Tabs", COL_TEXT);
    if (active_tab == TAB_LIBRARY && patch_modal && patch_modal->open) {
        bx += draw_btn_hint(fb, sp, bx, by, "A", COL_CYAN, COL_BG, "Toggle Patch", COL_TEXT);
        bx += draw_btn_hint(fb, sp, bx, by, "B / <", COL_CARD, COL_TEXT, "Close Modal", COL_TEXT);
    } else if (active_tab == TAB_LIBRARY) {
        bx += draw_btn_hint(fb, sp, bx, by, "A", COL_CYAN, COL_BG,
                            (rs && rs->installed) ? "Hot-Swap / Play" : "Load / Play", COL_TEXT);
        bx += draw_btn_hint(fb, sp, bx, by, ">", COL_CARD, COL_CYAN, "Mods/IPS", COL_TEXT);
        bx += draw_btn_hint(fb, sp, bx, by, "X", COL_CORAL_BG, COL_CORAL, "Stock", COL_TEXT);
        if (cat && cat->host_count > 1) {
            bx += draw_btn_hint(fb, sp, bx, by, "ZR", COL_PURPLE_BG, COL_PURPLE, "SW2/S2E/SW1", COL_TEXT);
        }
        bx += draw_btn_hint(fb, sp, bx, by, "Y", COL_CARD, COL_TEXT, "Refresh", COL_MUTED);
    } else if (active_tab == TAB_HOSTS) {
        bx += draw_btn_hint(fb, sp, bx, by, "A", COL_CYAN, COL_BG, "Set as Host", COL_TEXT);
        bx += draw_btn_hint(fb, sp, bx, by, "X / </>", COL_PURPLE_BG, COL_PURPLE, "Filter", COL_TEXT);
        bx += draw_btn_hint(fb, sp, bx, by, "Y", COL_CARD, COL_TEXT, "Rescan", COL_MUTED);
    } else if (active_tab == TAB_SYSTEM) {
        bx += draw_btn_hint(fb, sp, bx, by, "A", COL_CYAN, COL_BG, "Toggle / Run", COL_TEXT);
        if (cat && cat->host_count > 1) {
            bx += draw_btn_hint(fb, sp, bx, by, "ZR", COL_PURPLE_BG, COL_PURPLE, "Section", COL_TEXT);
        }
        bx += draw_btn_hint(fb, sp, bx, by, "ZL", COL_CARD, COL_TEXT, "Account", COL_TEXT);
        bx += draw_btn_hint(fb, sp, bx, by, "B", COL_CARD, COL_GREEN, "Safe Check", COL_TEXT);
    }
    draw_btn_hint(fb, sp, GUI_WIDTH - 132, by, "+", COL_CARD, COL_TEXT, "Exit", COL_TEXT);

    framebufferEnd(&g_fb);
}
