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

/* Sleek Dark Slate & Switch 2 Accent Palette */
#define COL_BG           RGB(11, 15, 25)
#define COL_SIDEBAR      RGB(16, 22, 35)
#define COL_CARD         RGB(22, 30, 47)
#define COL_CARD_HOVER   RGB(28, 42, 68)
#define COL_CARD_DEEP    RGB(14, 19, 31)
#define COL_SHADOW       RGB(6, 9, 16)
#define COL_BORDER       RGB(42, 55, 80)
#define COL_BORDER_HI    RGB(66, 86, 122)
#define COL_CYAN         RGB(0, 216, 255)
#define COL_CYAN_BG      RGB(11, 52, 72)
#define COL_CORAL        RGB(255, 78, 114)
#define COL_GREEN        RGB(52, 211, 153)
#define COL_GREEN_BG     RGB(14, 58, 43)
#define COL_AMBER        RGB(251, 191, 36)
#define COL_AMBER_BG     RGB(66, 46, 14)
#define COL_RED          RGB(248, 113, 113)
#define COL_RED_BG       RGB(76, 22, 30)
#define COL_PURPLE       RGB(192, 132, 252)
#define COL_PURPLE_BG    RGB(52, 26, 82)
#define COL_TEXT         RGB(244, 247, 254)
#define COL_MUTED        RGB(150, 166, 192)
#define COL_DIM          RGB(102, 118, 144)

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

static void fill_rounded_rect(uint32_t* fb, uint32_t sp, int x, int y, int w, int h, int r, uint32_t col) {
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
    if (!s) return;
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

static int draw_pill(uint32_t* fb, uint32_t sp, const VesperFont* f, int x, int y,
                     const char* label, uint32_t bg, uint32_t border, uint32_t fg) {
    int pad_x = 14;
    int h = f->line_h + 8;
    int tw = text_width(f, label);
    int w = tw + pad_x * 2;
    draw_card(fb, sp, x, y, w, h, h / 2, border ? 1 : 0, border, bg, false);
    draw_text_aa(fb, sp, f, x + pad_x, y + 4, label, fg);
    return w;
}

static int draw_btn_hint(uint32_t* fb, uint32_t sp, int x, int y, const char* key,
                         uint32_t key_bg, uint32_t key_fg, const char* label, uint32_t lbl_col) {
    int kw = text_width(&FONT_SM, key) + 18;
    if (kw < 32) kw = 32;
    int kh = 28;
    fill_rounded_rect(fb, sp, x, y, kw, kh, 14, key_bg);
    draw_text_aa(fb, sp, &FONT_SM, x + (kw - text_width(&FONT_SM, key)) / 2, y + 2, key, key_fg);
    draw_text_aa(fb, sp, &FONT_SM, x + kw + 10, y + 2, label, lbl_col);
    return kw + 10 + text_width(&FONT_SM, label) + 28;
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

/* Sidebar Navigation geometry */
#define SB_W        264
#define NAV_X       20
#define NAV_Y       126
#define NAV_W       224
#define NAV_H       54
#define NAV_GAP     12

/* Spacious Single-Column Games List geometry */
#define LIST_X      304
#define LIST_Y      98
#define ROW_W       940
#define ROW_H       84
#define ROW_GAP     12
#define LIST_PAGE   5

/* Hosts Tab list geometry */
#define HOSTS_Y     176
#define HOSTS_ROW_H 88
#define HOSTS_GAP   12
#define HOSTS_PAGE  4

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
    if (ty < 30 || ty >= 34 + h + 4) return -1;
    int px = LIST_X + 124;
    for (size_t hi = 0; hi < cat->host_count; hi++) {
        const VesperHost* sh = &cat->hosts[hi];
        const char* lbl = sh->is_switch1 ? "SW1" : (sh->is_s2e ? "S2E" : "SW2");
        int pw = text_width(&FONT_SM, lbl) + 28;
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

static void render_games_view(uint32_t* fb, uint32_t sp,
                              const VesperKaihenCtx* kh,
                              const VesperResidentState* rs,
                              const VesperCatalog* cat,
                              const VesperConsoleCatalog* cc,
                              size_t host_idx, size_t prof_idx) {
    draw_text_aa(fb, sp, &FONT_LG, LIST_X, 28, "Games", COL_TEXT);

    if (cat && cat->host_count > 0 && host_idx < cat->host_count) {
        const VesperHost* h = &cat->hosts[host_idx];
        int px = LIST_X + 124;
        for (size_t hi = 0; hi < cat->host_count; hi++) {
            const VesperHost* sh = &cat->hosts[hi];
            const char* lbl = sh->is_switch1 ? "SW1" : (sh->is_s2e ? "S2E" : "SW2");
            bool cur_sec = (hi == host_idx);
            uint32_t sbg = cur_sec ? (sh->is_switch1 ? COL_PURPLE_BG : (sh->is_s2e ? COL_GREEN_BG : COL_CYAN_BG)) : COL_CARD;
            uint32_t sbr = cur_sec ? (sh->is_switch1 ? COL_PURPLE    : (sh->is_s2e ? COL_GREEN    : COL_CYAN))    : COL_BORDER;
            uint32_t sfg = cur_sec ? sbr : COL_DIM;
            int pw = draw_pill(fb, sp, &FONT_SM, px, 34, lbl, sbg, sbr, sfg);
            px += pw + 8;
        }

        const char* hdr_tid = h->title_id_str;
        if (cc) {
            if (h->is_switch1 && cc->selected_sw1_str[0])      hdr_tid = cc->selected_sw1_str;
            else if (h->is_s2e && cc->selected_s2e_str[0])     hdr_tid = cc->selected_s2e_str;
            else if (!h->is_switch1 && !h->is_s2e && cc->selected_sw2_str[0]) hdr_tid = cc->selected_sw2_str;
        }
        const char* hname = (hdr_tid && hdr_tid[0]) ? vesper_console_lookup_name(cc, hdr_tid) : NULL;
        const char* hprefix = h->is_s2e ? "S2E Host" : "Host";
        char meta[128];
        size_t pages = (h->profile_count + LIST_PAGE - 1) / LIST_PAGE;
        if (hname) {
            snprintf(meta, sizeof(meta), "%s: %.24s  |  %zu game(s)  |  Pg %u/%u",
                     hprefix, hname, h->profile_count,
                     (unsigned)(prof_idx / LIST_PAGE + 1), (unsigned)(pages ? pages : 1));
        } else if (hdr_tid && hdr_tid[0]) {
            snprintf(meta, sizeof(meta), "%s %s  |  %zu game(s)  |  Pg %u/%u",
                     hprefix, hdr_tid, h->profile_count,
                     (unsigned)(prof_idx / LIST_PAGE + 1), (unsigned)(pages ? pages : 1));
        } else {
            snprintf(meta, sizeof(meta), "%s: Not set  |  %zu game(s)  |  Pg %u/%u",
                     hprefix, h->profile_count,
                     (unsigned)(prof_idx / LIST_PAGE + 1), (unsigned)(pages ? pages : 1));
        }
        int mw = text_width(&FONT_SM, meta);
        int mx = LIST_X + ROW_W - mw;
        if (mx < px + 8) mx = px + 8;
        draw_text_trunc(fb, sp, &FONT_SM, mx, 40, meta,
                        (hdr_tid && hdr_tid[0]) ? COL_MUTED : COL_AMBER, LIST_X + ROW_W - mx);
    }

    if (!cat || cat->host_count == 0 || host_idx >= cat->host_count || cat->hosts[host_idx].profile_count == 0) {
        draw_card(fb, sp, LIST_X, LIST_Y, ROW_W, 210, 16, 1, COL_BORDER, COL_CARD, true);
        draw_text_aa(fb, sp, &FONT_MD, LIST_X + 36, LIST_Y + 34, "No games ready yet", COL_AMBER);
        draw_text_aa(fb, sp, &FONT_SM, LIST_X + 36, LIST_Y + 78,
                     "1. Press [R] to open Hosts and pick your SW1 / SW2 Host title.", COL_TEXT);
        draw_text_aa(fb, sp, &FONT_SM, LIST_X + 36, LIST_Y + 110,
                     "2. Put games in /ns2jb-modloader/sw1/ or /sw2/ (or use KaiVesper Prep on Windows).", COL_MUTED);
        draw_text_aa(fb, sp, &FONT_SM, LIST_X + 36, LIST_Y + 144,
                     "Press [Y] after copying files to refresh the list.", COL_DIM);
        return;
    }

    const VesperHost* h = &cat->hosts[host_idx];
    size_t page_start = (prof_idx / LIST_PAGE) * LIST_PAGE;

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
        draw_card(fb, sp, LIST_X, y, ROW_W, ROW_H, 14, sel ? 3 : 1, border, bg, true);

        /* Left game cover art (icon.jpg) or color monogram fallback */
        if (p->icon_rgba) {
            blit_rounded_icon(fb, sp, LIST_X + 16, y + 14, VESPER_ICON_SZ, VESPER_ICON_SZ, 11, p->icon_rgba);
        } else {
            fill_rounded_rect(fb, sp, LIST_X + 16, y + 14, VESPER_ICON_SZ, VESPER_ICON_SZ, 11, hash_name_color(title));
            char mono[3];
            make_monogram(title, mono);
            draw_text_aa(fb, sp, &FONT_MD, LIST_X + 16 + (VESPER_ICON_SZ - text_width(&FONT_MD, mono)) / 2, y + 28, mono, COL_TEXT);
        }

        /* Clean Display Name + optional S2E badge & version */
        int tx = LIST_X + 86;
        char title_line[128];
        if (p->version[0]) {
            snprintf(title_line, sizeof(title_line), "%s  v%s", title, p->version);
        } else {
            snprintf(title_line, sizeof(title_line), "%s", title);
        }
        if (p->is_s2e_game && !h->is_switch1 && !h->is_s2e) {
            int bw = draw_pill(fb, sp, &FONT_SM, tx, y + 13, "S2E", COL_GREEN_BG, COL_GREEN, COL_GREEN);
            draw_text_trunc(fb, sp, &FONT_MD, tx + bw + 10, y + 14, title_line, COL_TEXT, 570 - bw);
        } else {
            draw_text_trunc(fb, sp, &FONT_MD, tx, y + 14, title_line, COL_TEXT, 580);
        }

        /* Specs + Host Compatibility Traffic Light */
        bool si_on = (kh && kh->has_native_lfs && kh->opts.standin_enabled && p->has_exefs_dir);
        bool sd_on = (si_on && kh->opts.sd_saves_enabled);
        VesperCompatResult compat = vesper_eval_host_compat(p, eff_host, h->is_switch1, si_on, sd_on);
        uint32_t dot_col = (compat.level >= 2) ? COL_GREEN : (compat.level == 1 ? COL_AMBER : COL_RED);
        draw_circle(fb, sp, tx + 6, y + 58, 5, dot_col);

        char ex_sz[20] = "", rm_sz[20] = "", sub[240] = "";
        char rom_part[48] = "", exe_part[48] = "", pat_part[24] = "", aoc_part[24] = "";
        if (p->has_romfs_bin) {
            vesper_fmt_size(p->romfs_bin_size, rm_sz, sizeof(rm_sz));
            snprintf(rom_part, sizeof(rom_part), p->romfs_is_split ? "%s (FAT32)" : "%s", rm_sz);
        } else if (p->has_romfs_dir) {
            snprintf(rom_part, sizeof(rom_part),
                     (p->has_exefs_nsp || p->has_exefs_dir) ? "romfs/ (pack)" : "romfs/ mod");
        }
        if (p->has_exefs_nsp) {
            vesper_fmt_size(p->exefs_nsp_size, ex_sz, sizeof(ex_sz));
            snprintf(exe_part, sizeof(exe_part), "%s NSP", ex_sz);
        } else if (p->has_exefs_dir) {
            vesper_fmt_size(p->exefs_dir_size, ex_sz, sizeof(ex_sz));
            snprintf(exe_part, sizeof(exe_part), "%zu NSO", p->exefs_file_count);
        }
        if (p->patch_count > 0) {
            if (p->enabled_patch_count == p->patch_count) {
                snprintf(pat_part, sizeof(pat_part), "%zu IPS", p->patch_count);
            } else {
                snprintf(pat_part, sizeof(pat_part), "%zu/%zu IPS", p->enabled_patch_count, p->patch_count);
            }
        }
        if (p->aoc_count > 0) {
            snprintf(aoc_part, sizeof(aoc_part), "%u AOC", (unsigned)p->aoc_count);
        }
        size_t slen = (size_t)snprintf(sub, sizeof(sub), "%s", compat.reason);
        if (rom_part[0]) slen += (size_t)snprintf(sub + slen, sizeof(sub) - slen, "  |  %s", rom_part);
        if (exe_part[0]) slen += (size_t)snprintf(sub + slen, sizeof(sub) - slen, "  |  %s", exe_part);
        if (pat_part[0]) slen += (size_t)snprintf(sub + slen, sizeof(sub) - slen, "  |  %s", pat_part);
        if (aoc_part[0]) snprintf(sub + slen, sizeof(sub) - slen, "  |  %s", aoc_part);
        draw_text_trunc(fb, sp, &FONT_SM, tx + 18, y + 48, sub, (compat.level == 0) ? COL_RED : (compat.level == 1 ? COL_AMBER : COL_MUTED), 548);

        /* Right clear action / status pill */
        if (active && sel) {
            const char* lbl = "ACTIVE  |  A Launch";
            int pw = text_width(&FONT_SM, lbl) + 28;
            draw_pill(fb, sp, &FONT_SM, LIST_X + ROW_W - pw - 22, y + 26, lbl, COL_GREEN_BG, COL_GREEN, COL_GREEN);
        } else if (active) {
            int pw = text_width(&FONT_SM, "ACTIVE") + 28;
            draw_pill(fb, sp, &FONT_SM, LIST_X + ROW_W - pw - 22, y + 26, "ACTIVE", COL_GREEN_BG, COL_GREEN, COL_GREEN);
        } else if (on_other_host && sel) {
            const char* lbl = "A  Move to Host";
            int pw = text_width(&FONT_SM, lbl) + 28;
            draw_pill(fb, sp, &FONT_SM, LIST_X + ROW_W - pw - 22, y + 26, lbl, COL_AMBER_BG, COL_AMBER, COL_AMBER);
        } else if (on_other_host) {
            const char* lbl = "OTHER HOST";
            int pw = text_width(&FONT_SM, lbl) + 28;
            draw_pill(fb, sp, &FONT_SM, LIST_X + ROW_W - pw - 22, y + 26, lbl, COL_AMBER_BG, COL_AMBER, COL_AMBER);
        } else if (sel) {
            const char* lbl = (rs && rs->installed) ? "A  Hot-Swap" : "A  Load Game";
            int pw = text_width(&FONT_SM, lbl) + 28;
            draw_pill(fb, sp, &FONT_SM, LIST_X + ROW_W - pw - 22, y + 26, lbl, COL_CYAN, 0, COL_BG);
        }
    }
}

static void render_hosts_view(uint32_t* fb, uint32_t sp,
                              const VesperConsoleCatalog* cc,
                              HostFilterMode filter_mode,
                              size_t ct_idx) {
    draw_text_aa(fb, sp, &FONT_LG, LIST_X, 28, "Console Hosts", COL_TEXT);

    const char* flbl = (filter_mode == HOST_FILTER_SW1) ? "Filter: SW1 Only"
                     : (filter_mode == HOST_FILTER_SW2) ? "Filter: SW2 Only"
                     : (filter_mode == HOST_FILTER_S2E) ? "Filter: S2E Only"
                     : "Filter: All (SW1/SW2/S2E)";
    uint32_t fbg = (filter_mode == HOST_FILTER_SW1) ? COL_PURPLE_BG
                 : (filter_mode == HOST_FILTER_SW2) ? COL_CYAN_BG
                 : (filter_mode == HOST_FILTER_S2E) ? COL_GREEN_BG : COL_CARD;
    uint32_t ffg = (filter_mode == HOST_FILTER_SW1) ? COL_PURPLE
                 : (filter_mode == HOST_FILTER_SW2) ? COL_CYAN
                 : (filter_mode == HOST_FILTER_S2E) ? COL_GREEN : COL_TEXT;
    draw_pill(fb, sp, &FONT_SM, LIST_X + 244, 34, flbl, fbg, ffg, ffg);

    /* Active Host Summary Bar (3 slots: SW1 | SW2 | S2E) */
    draw_card(fb, sp, LIST_X, 92, ROW_W, 66, 12, 1, COL_BORDER, COL_CARD_DEEP, false);
    fill_rect(fb, sp, LIST_X + 313, 104, 1, 42, COL_BORDER);
    fill_rect(fb, sp, LIST_X + 626, 104, 1, 42, COL_BORDER);

    char sw1_line[128], sw2_line[128], s2e_line[128];
    draw_circle(fb, sp, LIST_X + 20, 125, 6, COL_PURPLE);
    if (cc && cc->selected_sw1_str[0]) {
        snprintf(sw1_line, sizeof(sw1_line), "SW1: %s",
                 cc->selected_sw1_name[0] ? cc->selected_sw1_name : cc->selected_sw1_str);
    } else {
        snprintf(sw1_line, sizeof(sw1_line), "SW1: Not set");
    }
    draw_text_trunc(fb, sp, &FONT_SM, LIST_X + 34, 113, sw1_line,
                    (cc && cc->selected_sw1_str[0]) ? COL_TEXT : COL_MUTED, 270);

    draw_circle(fb, sp, LIST_X + 333, 125, 6, COL_CYAN);
    if (cc && cc->selected_sw2_str[0]) {
        snprintf(sw2_line, sizeof(sw2_line), "SW2: %s",
                 cc->selected_sw2_name[0] ? cc->selected_sw2_name : cc->selected_sw2_str);
    } else {
        snprintf(sw2_line, sizeof(sw2_line), "SW2: Not set");
    }
    draw_text_trunc(fb, sp, &FONT_SM, LIST_X + 347, 113, sw2_line,
                    (cc && cc->selected_sw2_str[0]) ? COL_TEXT : COL_MUTED, 270);

    draw_circle(fb, sp, LIST_X + 646, 125, 6, COL_GREEN);
    if (cc && cc->selected_s2e_str[0]) {
        snprintf(s2e_line, sizeof(s2e_line), "S2E: %s",
                 cc->selected_s2e_name[0] ? cc->selected_s2e_name : cc->selected_s2e_str);
    } else {
        snprintf(s2e_line, sizeof(s2e_line), "S2E: Not set");
    }
    draw_text_trunc(fb, sp, &FONT_SM, LIST_X + 660, 113, s2e_line,
                    (cc && cc->selected_s2e_str[0]) ? COL_TEXT : COL_MUTED, 268);

    size_t indices[VESPER_MAX_CONSOLE_TITLES];
    size_t fcount = vesper_console_filter(cc, filter_mode, indices, VESPER_MAX_CONSOLE_TITLES);

    char meta[64];
    size_t pages = (fcount + HOSTS_PAGE - 1) / HOSTS_PAGE;
    snprintf(meta, sizeof(meta), "%zu title(s)  |  Pg %u/%u",
             fcount, (unsigned)(fcount ? (ct_idx / HOSTS_PAGE + 1) : 1), (unsigned)(pages ? pages : 1));
    int mw = text_width(&FONT_SM, meta);
    draw_text_aa(fb, sp, &FONT_SM, LIST_X + ROW_W - mw, 40, meta, COL_MUTED);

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
                     "Press [X] to switch filter (All / SW1 / SW2 / S2E) or [Y] to rescan.", COL_MUTED);
        return;
    }

    if (ct_idx >= fcount) ct_idx = 0;
    size_t page_start = (ct_idx / HOSTS_PAGE) * HOSTS_PAGE;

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
        draw_card(fb, sp, LIST_X, y, ROW_W, HOSTS_ROW_H, 14, sel ? 3 : 1, border, bg, true);

        /* Left Host icon (from Switch 2 ns control data) or SW1/SW2/S2E tile fallback */
        uint32_t tbg = t->is_s2e ? COL_GREEN_BG : (t->is_switch1 ? COL_PURPLE_BG : COL_CYAN_BG);
        uint32_t tfg = t->is_s2e ? COL_GREEN : (t->is_switch1 ? COL_PURPLE : COL_CYAN);
        const char* tag = t->is_s2e ? "S2E" : (t->is_switch1 ? "SW1" : "SW2");
        if (t->icon_rgba) {
            blit_rounded_icon(fb, sp, LIST_X + 18, y + 16, VESPER_ICON_SZ, VESPER_ICON_SZ, 11, t->icon_rgba);
        } else {
            draw_card(fb, sp, LIST_X + 18, y + 16, VESPER_ICON_SZ, VESPER_ICON_SZ, 11, 1, tfg, tbg, false);
            draw_text_aa(fb, sp, &FONT_SM, LIST_X + 18 + (VESPER_ICON_SZ - text_width(&FONT_SM, tag)) / 2, y + 32, tag, tfg);
        }

        int tx = LIST_X + 90;
        if (t->icon_rgba) {
            int tag_w = draw_pill(fb, sp, &FONT_SM, tx, y + 14, tag, tbg, tfg, tfg);
            draw_text_trunc(fb, sp, &FONT_MD, tx + tag_w + 10, y + 15, t->name, COL_TEXT, 570 - tag_w);
        } else {
            draw_text_trunc(fb, sp, &FONT_MD, tx, y + 15, t->name, COL_TEXT, 580);
        }

        /* Host Quality Traffic Light + Real NACP capabilities */
        uint32_t hdot = (t->host_grade >= 2) ? COL_GREEN : (t->host_grade == 1 ? COL_AMBER : COL_RED);
        draw_circle(fb, sp, tx + 6, y + 60, 5, hdot);
        const char* grade_lbl = (t->host_grade >= 2) ? "Best Host"
                              : (t->host_grade == 1) ? (t->logo_handling == 1 ? "Manual Logo (Prep OK)" : "Good Host")
                              : (t->logo_handling < 0 ? "Info N/A" : "Limited (No Save)");

        char caps[180];
        size_t clen = (size_t)snprintf(caps, sizeof(caps), "%s", grade_lbl);
        if (t->is_s2e)             clen += (size_t)snprintf(caps + clen, sizeof(caps) - clen, "  |  Switch 2 Ed.");
        if (t->logo_handling == 0) clen += (size_t)snprintf(caps + clen, sizeof(caps) - clen, "  |  Auto Logo");
        if (t->save_mb > 0)        clen += (size_t)snprintf(caps + clen, sizeof(caps) - clen, "  |  %uMB Save", (unsigned)t->save_mb);
        if (t->cache_mb > 0)       clen += (size_t)snprintf(caps + clen, sizeof(caps) - clen, "  |  Cache");
        if (t->has_local_comm)     clen += (size_t)snprintf(caps + clen, sizeof(caps) - clen, "  |  LDN");
        if (t->bcat_mb > 0)        clen += (size_t)snprintf(caps + clen, sizeof(caps) - clen, "  |  BCAT");
        if (t->logo_handling < 0)  snprintf(caps + clen, sizeof(caps) - clen, "  |  ID: %s", t->title_id_str);
        draw_text_trunc(fb, sp, &FONT_SM, tx + 18, y + 50, caps,
                        (t->host_grade >= 2) ? COL_GREEN : (t->host_grade == 1 ? COL_AMBER : COL_MUTED), 566);

        if (is_active_host) {
            int pw = text_width(&FONT_SM, "ACTIVE HOST") + 28;
            draw_pill(fb, sp, &FONT_SM, LIST_X + ROW_W - pw - 22, y + 28,
                      "ACTIVE HOST", COL_GREEN_BG, COL_GREEN, COL_GREEN);
        } else if (sel) {
            int pw = text_width(&FONT_SM, "A  Set as Host") + 28;
            draw_pill(fb, sp, &FONT_SM, LIST_X + ROW_W - pw - 22, y + 28,
                      "A  Set as Host", COL_CYAN, 0, COL_BG);
        }
    }
}

static void render_patch_modal(uint32_t* fb, uint32_t sp,
                               const VesperProfile* p,
                               size_t sel_idx) {
    if (!p) return;
    /* Dim main content area softly by drawing a crisp elevated card */
    const int mx = LIST_X + 40;
    const int my = 88;
    const int mw = ROW_W - 80;
    const int mh = 486;
    draw_card(fb, sp, mx, my, mw, mh, 18, 2, COL_CYAN, COL_CARD_DEEP, true);

    const char* title = p->display_name[0] ? p->display_name : p->name;
    char hdr[140];
    snprintf(hdr, sizeof(hdr), "Mod & IPS Patch Manager  -  %s", title);
    draw_text_trunc(fb, sp, &FONT_MD, mx + 28, my + 22, hdr, COL_TEXT, mw - 56);

    char sub[128];
    snprintf(sub, sizeof(sub), "%zu enabled / %zu total in exefs_patches/  (Press [A] to toggle ON/OFF, [B] to close)",
             p->enabled_patch_count, p->patch_count);
    draw_text_trunc(fb, sp, &FONT_SM, mx + 28, my + 56, sub, COL_MUTED, mw - 56);
    fill_rect(fb, sp, mx + 24, my + 88, mw - 48, 1, COL_BORDER);

    if (p->patch_count == 0) {
        draw_text_aa(fb, sp, &FONT_MD, mx + 36, my + 132, "No IPS / IPS32 patches in this game folder", COL_AMBER);
        draw_text_aa(fb, sp, &FONT_SM, mx + 36, my + 174,
                     "Drop .ips or .ips32 files (60fps, mods, fixes) inside exefs_patches/", COL_TEXT);
        draw_text_aa(fb, sp, &FONT_SM, mx + 36, my + 206,
                     "or run 'Patch Existing SD Games' in KaiVesper-Prep to auto-generate SDK patches.", COL_MUTED);
        return;
    }

    const size_t PAGE = 6;
    if (sel_idx >= p->patch_count) sel_idx = 0;
    size_t start = (sel_idx / PAGE) * PAGE;
    for (size_t slot = 0; slot < PAGE; slot++) {
        size_t i = start + slot;
        if (i >= p->patch_count) break;
        const VesperPatchFile* pf = &p->patches[i];
        bool sel = (i == sel_idx);
        int ry = my + 104 + (int)slot * 60;
        draw_card(fb, sp, mx + 24, ry, mw - 48, 50, 10, sel ? 2 : 1,
                  sel ? COL_CYAN : COL_BORDER, sel ? COL_CARD_HOVER : COL_CARD, false);

        const char* disp = pf->name;
        if (strncmp(disp, "exefs_patches/", 14) == 0) disp += 14;
        char sz[24];
        vesper_fmt_size(pf->size, sz, sizeof(sz));
        char row_lbl[140];
        snprintf(row_lbl, sizeof(row_lbl), "%s  (%s)", disp, sz);
        draw_text_trunc(fb, sp, &FONT_SM, mx + 42, ry + 13, row_lbl,
                        pf->enabled ? COL_TEXT : COL_DIM, mw - 200);

        const char* st_lbl = pf->enabled ? "ON" : "OFF";
        int pw = text_width(&FONT_SM, st_lbl) + 28;
        draw_pill(fb, sp, &FONT_SM, mx + mw - 40 - pw, ry + 9, st_lbl,
                  pf->enabled ? COL_GREEN_BG : COL_CARD_DEEP,
                  pf->enabled ? COL_GREEN : COL_BORDER,
                  pf->enabled ? COL_GREEN : COL_DIM);
    }
}

static void render_saves_view(uint32_t* fb, uint32_t sp,
                              const VesperKaihenCtx* kh,
                              const VesperResidentState* rs,
                              const VesperSaveCtx* sv,
                              const VesperCatalog* cat,
                              const VesperConsoleCatalog* cc,
                              size_t host_idx,
                              const VesperSdSpace* sd_space) {
    draw_text_aa(fb, sp, &FONT_LG, LIST_X, 28, "Saves & System", COL_TEXT);

    const VesperHost* h = (cat && cat->host_count > 0 && host_idx < cat->host_count) ? &cat->hosts[host_idx] : NULL;
    const char* host_tid = h ? h->title_id_str : "";
    const char* host_name = (h && cc) ? vesper_console_lookup_name(cc, host_tid) : NULL;
    bool has_init_bak = (sv && h) ? vesper_save_has_initial_backup(sv, host_tid) : false;

    /* Card 1: Interactive Save Isolation & kaihen.ini Controls (y=86..364) */
    draw_card(fb, sp, LIST_X, 86, ROW_W, 278, 16, 1,
              (sv && sv->auto_swap_enabled) ? COL_PURPLE : COL_BORDER, COL_CARD, true);

    char hdr_line[160];
    if (sv && sv->user_count > 0) {
        snprintf(hdr_line, sizeof(hdr_line), "Host: %.26s (%s)  |  User: %.16s (%zu/%zu)  |  Slot: %.20s",
                 host_name ? host_name : (host_tid[0] ? host_tid : "None"),
                 h ? (h->is_switch1 ? "SW1" : (h->is_s2e ? "S2E" : "SW2")) : "-",
                 sv->users[sv->selected_user].nickname, sv->selected_user + 1, sv->user_count,
                 sv->active_owner);
    } else {
        snprintf(hdr_line, sizeof(hdr_line), "Host: %.28s  |  No Switch 2 account found (empty profile recommended)",
                 host_name ? host_name : (host_tid[0] ? host_tid : "None"));
    }
    draw_text_trunc(fb, sp, &FONT_SM, LIST_X + 24, 102, hdr_line, COL_CYAN, ROW_W - 48);

    size_t sel = kh ? (kh->sys_sel % 8) : 0;
    const int col_w = (ROW_W - 60) / 2;
    const int col_x[2] = { LIST_X + 24, LIST_X + 36 + col_w };
    const int row_y[4] = { 134, 190, 246, 302 };

    const char* titles[8] = {
        "Service Stand-in (SAC+AOC)",
        "SD Direct Saves (No Swap)",
        "Restore _stock NAND Save",
        "Restore Factory Backup",
        "Auto NAND Save-Swap",
        "kaihen.ini: LayeredFS",
        "kaihen.ini: Override Key",
        "kaihen.ini: Cheat Attach"
    };
    char vals[8][40];
    uint32_t vcol[8];

    bool si_en = (!kh || kh->opts.standin_enabled);
    bool si_dbg = (si_en && kh && kh->opts.standin_debug);
    bool sd_en = (si_en && (!kh || kh->opts.sd_saves_enabled));

    snprintf(vals[0], sizeof(vals[0]), "%s", !si_en ? "OFF" : (si_dbg ? "ON + Log" : "ON"));
    vcol[0] = !si_en ? COL_AMBER : (si_dbg ? COL_CYAN : COL_GREEN);

    snprintf(vals[1], sizeof(vals[1]), "%s", !si_en ? "Need Stand-in" : (sd_en ? "ON (SD)" : "OFF (NAND)"));
    vcol[1] = sd_en ? COL_CYAN : COL_AMBER;

    snprintf(vals[2], sizeof(vals[2]), "%s", (sv && strcmp(sv->active_owner, "_stock") == 0) ? "Already _stock" : "Press A");
    vcol[2] = (sv && strcmp(sv->active_owner, "_stock") == 0) ? COL_MUTED : COL_CYAN;

    snprintf(vals[3], sizeof(vals[3]), "%s", has_init_bak ? "Available (A)" : "None yet");
    vcol[3] = has_init_bak ? COL_AMBER : COL_DIM;

    snprintf(vals[4], sizeof(vals[4]), "%s", sd_en ? "Bypassed (SD)" : ((sv && sv->auto_swap_enabled) ? "ON" : "OFF"));
    vcol[4] = sd_en ? COL_CYAN : ((sv && sv->auto_swap_enabled) ? COL_GREEN : COL_AMBER);

    snprintf(vals[5], sizeof(vals[5]), "%s", (!kh || kh->ini.layeredfs_enabled) ? "ON" : "OFF");
    vcol[5] = (!kh || kh->ini.layeredfs_enabled) ? COL_GREEN : COL_RED;

    snprintf(vals[6], sizeof(vals[6]), "%s", (kh && kh->ini.override_key[0]) ? kh->ini.override_key : "R");
    vcol[6] = COL_CYAN;

    snprintf(vals[7], sizeof(vals[7]), "%s", (kh && kh->ini.attach_enabled) ? "ON" : "OFF");
    vcol[7] = (kh && kh->ini.attach_enabled) ? COL_PURPLE : COL_MUTED;

    for (size_t i = 0; i < 8; i++) {
        int cx = col_x[i / 4];
        int cy = row_y[i % 4];
        bool is_sel = (i == sel);
        draw_card(fb, sp, cx, cy, col_w, 48, 10, is_sel ? 2 : 1,
                  is_sel ? COL_CYAN : COL_BORDER,
                  is_sel ? COL_CARD_HOVER : COL_CARD_DEEP, false);
        draw_text_trunc(fb, sp, &FONT_SM, cx + 14, cy + 12, titles[i],
                        is_sel ? COL_TEXT : COL_MUTED, col_w - 150);
        int vw = text_width(&FONT_SM, vals[i]) + 20;
        draw_pill(fb, sp, &FONT_SM, cx + col_w - vw - 10, cy + 8, vals[i],
                  COL_CARD, vcol[i], vcol[i]);
    }

    /* Card 2: System Health & Diagnostics (y=376..578) */
    draw_card(fb, sp, LIST_X, 376, ROW_W, 202, 16, 1, COL_BORDER, COL_CARD, true);
    draw_text_aa(fb, sp, &FONT_MD, LIST_X + 28, 390, "System Health & Diagnostics", COL_TEXT);

    char ver_pill[32];
    snprintf(ver_pill, sizeof(ver_pill), "v%s", VESPER_VERSION_STR);
    int vpw = text_width(&FONT_SM, ver_pill) + 28;
    draw_pill(fb, sp, &FONT_SM, LIST_X + ROW_W - vpw - 24, 388, ver_pill, COL_CYAN_BG, COL_CYAN, COL_CYAN);

    bool kh_patched_28 = (kh && kh->has_native_lfs && kh->has_meta_merge && kh->has_direct_romfs);
    bool kh_partial_28 = (kh && kh->has_native_lfs && (kh->has_meta_merge || kh->has_direct_romfs));
    const char* kh_str = (kh && kh->open && kh->has_fs_helpers) ? "Patched kaiHEN Active (NS2LFS02 Ready)"
                       : kh_patched_28 ? "kaiHEN 20261201+ Patched (MetaMerge + DirectRomfs)"
                       : kh_partial_28 ? "kaiHEN 20261201+ Patched (MetaMerge)"
                       : (kh && kh->has_native_lfs) ? "kaiHEN 20261128+ Stock (romfs.replace OK / no meta.bin)"
                       : (kh && kh->open) ? "Stock kaiHEN (Update to 20261201+ or Patch)"
                       : "kaiHEN Not Detected";
    uint32_t kh_col = (kh && ((kh->open && kh->has_fs_helpers) || kh_partial_28)) ? COL_GREEN : COL_AMBER;
    draw_text_aa(fb, sp, &FONT_SM, LIST_X + 28, 428, "kaiHEN:", COL_MUTED);
    draw_text_trunc(fb, sp, &FONT_SM, LIST_X + 150, 428, kh_str, kh_col, ROW_W - 180);

    bool kh_lfs_active = (kh && kh->has_native_lfs && vesper_kaihen_lfs_has_any_active(NULL, 0));
    const char* fs_str = (rs && rs->installed && rs->active_count > 0) ? "Hot-Swap Active (Zero Reboot)"
                       : kh_lfs_active ? (kh_patched_28 ? "Patched Native LFS Active (DirectRomfs + MetaMerge)"
                                                        : "Stock Native LFS Active (romfs.replace enabled)")
                       : kh_patched_28 ? "Patched Native LFS Ready (DirectRomfs + MetaMerge)"
                       : (kh && kh->has_native_lfs) ? "Stock Native LFS Ready (romfs.replace enabled)"
                       : (rs && rs->installed) ? "Paused (Stock Unmodded Mode)"
                       : "Not Loaded Yet (Pick a game in Games tab)";
    uint32_t fs_col = ((rs && rs->installed && rs->active_count > 0) || (kh_lfs_active && kh_partial_28)) ? COL_CYAN
                    : kh_partial_28 ? COL_GREEN
                    : (kh && kh->has_native_lfs) ? COL_AMBER : COL_TEXT;
    draw_text_aa(fb, sp, &FONT_SM, LIST_X + 28, 456, "FS Engine:", COL_MUTED);
    draw_text_trunc(fb, sp, &FONT_SM, LIST_X + 150, 456, fs_str, fs_col, ROW_W - 180);

    /* MicroSD Free / Total space */
    char sd_str[96] = "Unavailable";
    uint32_t sd_col = COL_MUTED;
    if (sd_space && sd_space->ok && sd_space->total_bytes > 0) {
        char sfree[24], stot[24];
        vesper_fmt_size(sd_space->free_bytes, sfree, sizeof(sfree));
        vesper_fmt_size(sd_space->total_bytes, stot, sizeof(stot));
        snprintf(sd_str, sizeof(sd_str), "%s free  /  %s total", sfree, stot);
        sd_col = (sd_space->free_bytes < (2ULL << 30)) ? COL_RED
               : (sd_space->free_bytes < (10ULL << 30)) ? COL_AMBER : COL_GREEN;
    }
    draw_text_aa(fb, sp, &FONT_SM, LIST_X + 28, 484, "MicroSD:", COL_MUTED);
    draw_text_aa(fb, sp, &FONT_SM, LIST_X + 150, 484, sd_str, sd_col);

    /* Library Health Summary */
    size_t n_sw2 = 0, n_s2e = 0, n_sw1 = 0, n_meta = 0, n_ips = 0, n_icons = 0;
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
                if (pp->icon_rgba) n_icons++;
            }
        }
    }
    char lib_str[128];
    snprintf(lib_str, sizeof(lib_str), "%zu SW2  |  %zu S2E  |  %zu SW1  |  %zu meta  |  %zu IPS  |  %zu icons",
             n_sw2, n_s2e, n_sw1, n_meta, n_ips, n_icons);
    draw_text_aa(fb, sp, &FONT_SM, LIST_X + 28, 512, "Library:", COL_MUTED);
    draw_text_trunc(fb, sp, &FONT_SM, LIST_X + 150, 512, lib_str, COL_TEXT, ROW_W - 180);

    draw_text_aa(fb, sp, &FONT_SM, LIST_X + 28, 544,
                 "Tip: [D-Pad+A] Toggle/Restore  |  [ZR] Switch Host  |  [ZL] Account  |  [B] Safe Check  |  kaihen.ini applies next boot.", COL_DIM);
}

static void render_guide_view(uint32_t* fb, uint32_t sp) {
    draw_text_aa(fb, sp, &FONT_LG, LIST_X, 28, "Quick Guide", COL_TEXT);

    static const char* STEPS_T[4] = {
        "1.  Choose a Game & Press [A]",
        "2.  Exit & Open Your Host Game",
        "3.  Switch 1 Games (Unencrypted exefs/ + romfs/)",
        "4.  Zero-Reboot Hot-Swap & Save Isolation"
    };
    static const char* STEPS_D[4] = {
        "Highlight any game in Games and press [A]. Loose romfs/ folders auto-pack to romfs.bin once!",
        "Press [+] to leave KaiVesper, go to the Home Menu, and start your Host title normally.",
        "Put Switch 1 exefs/ + romfs/ (or romfs.bin) under a 0100... SW1 Host! Use [ZR] to switch Host.",
        "Close the Host game (X -> Close), reopen KaiVesper & press [A] on the next game. Saves auto-swap!"
    };
    static const uint32_t COLS[4] = {COL_CYAN, COL_GREEN, COL_CORAL, COL_PURPLE};

    for (int i = 0; i < 4; i++) {
        int y = 98 + i * 118;
        draw_card(fb, sp, LIST_X, y, ROW_W, 102, 14, 1, COL_BORDER, COL_CARD, true);
        fill_rounded_rect(fb, sp, LIST_X + 16, y + 18, 6, 66, 3, COLS[i]);
        draw_text_aa(fb, sp, &FONT_MD, LIST_X + 38, y + 18, STEPS_T[i], COLS[i]);
        draw_text_aa(fb, sp, &FONT_SM, LIST_X + 38, y + 54, STEPS_D[i], COL_TEXT);
    }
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

    /* Clean solid dark canvas + left sidebar */
    fill_rect(fb, sp, 0, 0, GUI_WIDTH, GUI_HEIGHT, COL_BG);
    fill_rect(fb, sp, 0, 0, SB_W, GUI_HEIGHT, COL_SIDEBAR);
    fill_rect(fb, sp, SB_W, 0, 1, GUI_HEIGHT, COL_BORDER);
    fill_rect(fb, sp, 0, 0, SB_W / 2, 4, COL_CYAN);
    fill_rect(fb, sp, SB_W / 2, 0, SB_W / 2, 4, COL_CORAL);

    /* Sidebar Brand */
    fill_rounded_rect(fb, sp, 22, 28, 16, 38, 7, COL_CYAN);
    fill_rounded_rect(fb, sp, 42, 28, 16, 38, 7, COL_CORAL);
    draw_circle(fb, sp, 30, 39, 3, COL_SIDEBAR);
    draw_circle(fb, sp, 50, 53, 3, COL_SIDEBAR);
    draw_text_aa(fb, sp, &FONT_LG, 70, 22, "KaiVesper", COL_TEXT);
    draw_text_aa(fb, sp, &FONT_SM, 72, 58, "by sank-kab", COL_DIM);

    /* Sidebar 4 Big Navigation Buttons */
    static const char* NAV_LABELS[TAB_COUNT] = {"Games", "Hosts", "Saves & System", "Guide"};
    for (int i = 0; i < TAB_COUNT; i++) {
        int y = NAV_Y + i * (NAV_H + NAV_GAP);
        bool cur = ((int)active_tab == i);
        draw_card(fb, sp, NAV_X, y, NAV_W, NAV_H, 12, cur ? 2 : 0,
                  cur ? COL_CYAN : 0, cur ? COL_CYAN_BG : COL_SIDEBAR, false);
        if (cur) fill_rounded_rect(fb, sp, NAV_X + 8, y + 12, 5, NAV_H - 24, 2, COL_CYAN);
        draw_text_aa(fb, sp, &FONT_MD, NAV_X + 26, y + 13, NAV_LABELS[i], cur ? COL_TEXT : COL_MUTED);
    }

    /* Sidebar Bottom Live Status Card */
    draw_card(fb, sp, 20, 520, 224, 122, 14, 1, COL_BORDER, COL_CARD_DEEP, false);
    bool hot = (rs && rs->installed && rs->active_count > 0) ||
               (kh && kh->has_native_lfs && vesper_kaihen_lfs_has_any_active(NULL, 0));
    bool lfs_patched = kh && kh->has_native_lfs && (kh->has_meta_merge || kh->has_direct_romfs);
    bool lfs_stock   = kh && kh->has_native_lfs && !lfs_patched;
    bool ok  = kh && ((kh->open && kh->has_fs_helpers) || lfs_patched);
    uint32_t st_col = hot ? (lfs_stock ? COL_AMBER : COL_GREEN) : (ok ? COL_CYAN : COL_AMBER);
    const char* st_lbl = hot ? (lfs_stock ? "Stock LFS Active" : "Hot-Swap Active")
                       : lfs_patched ? "Patched LFS Ready"
                       : lfs_stock ? "Stock LFS (Limited)"
                       : (ok ? "FS Ready" : "Old Stock kaiHEN");
    draw_circle(fb, sp, 38, 546, 6, st_col);
    draw_text_aa(fb, sp, &FONT_SM, 54, 535, st_lbl, st_col);

    if (sv && sv->user_count > 0) {
        char uline[48];
        snprintf(uline, sizeof(uline), "User: %.14s", sv->users[sv->selected_user].nickname);
        draw_text_trunc(fb, sp, &FONT_SM, 32, 570, uline, COL_TEXT, 200);
        char sline[48];
        if (kh && kh->has_native_lfs && kh->opts.standin_enabled && kh->opts.sd_saves_enabled) {
            snprintf(sline, sizeof(sline), "Saves: SD Direct");
            draw_text_aa(fb, sp, &FONT_SM, 32, 600, sline, COL_CYAN);
        } else {
            snprintf(sline, sizeof(sline), "Auto-Save: %s", sv->auto_swap_enabled ? "ON" : "OFF");
            draw_text_aa(fb, sp, &FONT_SM, 32, 600, sline, sv->auto_swap_enabled ? COL_PURPLE : COL_DIM);
        }
    } else {
        draw_text_aa(fb, sp, &FONT_SM, 32, 576, "Empty profile", COL_MUTED);
        draw_text_aa(fb, sp, &FONT_SM, 32, 602, "recommended", COL_MUTED);
    }

    /* Main Right View */
    if (active_tab == TAB_LIBRARY)      render_games_view(fb, sp, kh, rs, cat, cc, host_idx, prof_idx);
    else if (active_tab == TAB_HOSTS)   render_hosts_view(fb, sp, cc, host_filter, ct_idx);
    else if (active_tab == TAB_SYSTEM)  render_saves_view(fb, sp, kh, rs, sv, cat, cc, host_idx, sd_space);
    else                                render_guide_view(fb, sp);

    if (active_tab == TAB_LIBRARY && patch_modal && patch_modal->open &&
        cat && host_idx < cat->host_count && prof_idx < cat->hosts[host_idx].profile_count) {
        render_patch_modal(fb, sp, &cat->hosts[host_idx].profiles[prof_idx], patch_modal->selected_idx);
    }

    /* Status Toast Bar (right area, y=592..644) */
    uint32_t t_bg = COL_CARD, t_br = COL_BORDER_HI, t_fg = COL_TEXT;
    if (busy)                          { t_bg = COL_CYAN_BG;  t_br = COL_CYAN;  t_fg = COL_CYAN; }
    else if (toast_kind == TOAST_OK)   { t_bg = COL_GREEN_BG; t_br = COL_GREEN; t_fg = COL_GREEN; }
    else if (toast_kind == TOAST_WARN) { t_bg = COL_AMBER_BG; t_br = COL_AMBER; t_fg = COL_AMBER; }
    else if (toast_kind == TOAST_ERR)  { t_bg = COL_RED_BG;   t_br = COL_RED;   t_fg = COL_RED; }

    draw_card(fb, sp, LIST_X, 590, ROW_W, 52, 12, 2, t_br, t_bg, true);
    draw_circle(fb, sp, LIST_X + 24, 616, 6, t_fg);
    draw_text_trunc(fb, sp, &FONT_SM, LIST_X + 42, 604,
                    toast_msg && toast_msg[0] ? toast_msg : "Ready.", t_fg, ROW_W - 64);

    /* Clean Bottom Action Bar */
    fill_rect(fb, sp, SB_W + 1, 660, GUI_WIDTH - SB_W - 1, 60, COL_SIDEBAR);
    fill_rect(fb, sp, 0, 659, GUI_WIDTH, 1, COL_BORDER);

    int bx = 24;
    const int by = 676;
    bx += draw_btn_hint(fb, sp, bx, by, "L/R", COL_CARD, COL_CYAN, "Menu", COL_TEXT);
    if (active_tab == TAB_LIBRARY && patch_modal && patch_modal->open) {
        bx += draw_btn_hint(fb, sp, bx, by, "A", COL_CYAN, COL_BG, "Toggle Patch ON/OFF", COL_TEXT);
        bx += draw_btn_hint(fb, sp, bx, by, "B / <", COL_CARD, COL_TEXT, "Close Patches", COL_TEXT);
    } else if (active_tab == TAB_LIBRARY) {
        bx += draw_btn_hint(fb, sp, bx, by, "A", COL_CYAN, COL_BG,
                            (rs && rs->installed) ? "Hot-Swap / Launch" : "Load Game", COL_TEXT);
        bx += draw_btn_hint(fb, sp, bx, by, ">", COL_CARD, COL_CYAN, "Mods/IPS", COL_TEXT);
        bx += draw_btn_hint(fb, sp, bx, by, "X", COL_CORAL, COL_BG, "Stock", COL_TEXT);
        if (cat && cat->host_count > 1) {
            bx += draw_btn_hint(fb, sp, bx, by, "ZR", COL_PURPLE_BG, COL_PURPLE, "SW2/S2E/SW1", COL_TEXT);
        }
        bx += draw_btn_hint(fb, sp, bx, by, "Y", COL_CARD, COL_TEXT, "Refresh", COL_MUTED);
    } else if (active_tab == TAB_HOSTS) {
        bx += draw_btn_hint(fb, sp, bx, by, "A", COL_CYAN, COL_BG, "Set as Host", COL_TEXT);
        bx += draw_btn_hint(fb, sp, bx, by, "X", COL_PURPLE_BG, COL_PURPLE, "Filter SW1/SW2/S2E", COL_TEXT);
        bx += draw_btn_hint(fb, sp, bx, by, "Y", COL_CARD, COL_TEXT, "Rescan Console", COL_MUTED);
    } else if (active_tab == TAB_SYSTEM) {
        bx += draw_btn_hint(fb, sp, bx, by, "A", COL_CYAN, COL_BG, "Select / Toggle", COL_TEXT);
        if (cat && cat->host_count > 1) {
            bx += draw_btn_hint(fb, sp, bx, by, "ZR", COL_PURPLE_BG, COL_PURPLE, "SW2/S2E/SW1", COL_TEXT);
        }
        bx += draw_btn_hint(fb, sp, bx, by, "ZL", COL_CARD, COL_TEXT, "Account", COL_TEXT);
        bx += draw_btn_hint(fb, sp, bx, by, "B", COL_CARD, COL_TEXT, "Safe Check", COL_TEXT);
    }
    draw_btn_hint(fb, sp, GUI_WIDTH - 134, by, "+", COL_CARD, COL_TEXT, "Exit", COL_TEXT);

    framebufferEnd(&g_fb);
}
