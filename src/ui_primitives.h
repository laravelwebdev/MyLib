#ifndef MYLIB_UI_PRIMITIVES_H
#define MYLIB_UI_PRIMITIVES_H

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include "inkview_api.h"

struct DonutCacheEntry {
    int r_outer = 0, r_inner = 0, pct = -1, bg_color = 0;
    ibitmap *bmp = nullptr;
};
static constexpr int kDonutCacheSlots = 32;
static DonutCacheEntry g_donut_cache[kDonutCacheSlots];
static int g_donut_cache_next = 0;

static inline void clear_donut_ring_cache() {
    for (int i = 0; i < kDonutCacheSlots; ++i) {
        if (g_donut_cache[i].bmp) {
            std::free(g_donut_cache[i].bmp);
            g_donut_cache[i].bmp = nullptr;
        }
        g_donut_cache[i].pct = -1;
    }
    g_donut_cache_next = 0;
}

static inline void draw_donut_ring(int cx, int cy, int r_outer, int r_inner, int pct, int bg_color) {
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    int size = r_outer * 2 + 4;
    int half = size / 2;
    for (int i = 0; i < kDonutCacheSlots; ++i) {
        if (g_donut_cache[i].bmp &&
            g_donut_cache[i].r_outer == r_outer &&
            g_donut_cache[i].r_inner == r_inner &&
            g_donut_cache[i].pct == pct &&
            g_donut_cache[i].bg_color == bg_color) {
            DrawBitmap(cx - half, cy - half, g_donut_cache[i].bmp);
            return;
        }
    }
    size_t bytes = 8 + static_cast<size_t>(size) * static_cast<size_t>(size) + 16;
    ibitmap *bmp = static_cast<ibitmap *>(std::calloc(1, bytes));
    if (!bmp) return;
    bmp->width = static_cast<unsigned short>(size);
    bmp->height = static_cast<unsigned short>(size);
    bmp->depth = 8;
    bmp->scanline = static_cast<unsigned short>(size);

    unsigned char bg_g = static_cast<unsigned char>(bg_color & 0xFF);
    unsigned char fg_g = static_cast<unsigned char>(BLACK & 0xFF);
    unsigned char track_g = static_cast<unsigned char>(LGRAY & 0xFF);
    double sweep = (static_cast<double>(pct) / 100.0) * 2.0 * 3.14159265358979323846;
    double r_in2 = static_cast<double>(r_inner) * static_cast<double>(r_inner);
    double r_out2 = static_cast<double>(r_outer) * static_cast<double>(r_outer);
    const double two_pi = 2.0 * 3.14159265358979323846;

    for (int py = 0; py < size; ++py) {
        double dy = static_cast<double>(py - half) + 0.5;
        unsigned char *row = bmp->data + py * size;
        for (int px = 0; px < size; ++px) {
            double dx = static_cast<double>(px - half) + 0.5;
            double d2 = dx * dx + dy * dy;
            if (d2 >= r_in2 && d2 <= r_out2) {
                double ang = std::atan2(dx, -dy);
                if (ang < 0.0) ang += two_pi;
                row[px] = (pct > 0 && ang <= sweep) ? fg_g : track_g;
            } else {
                row[px] = bg_g;
            }
        }
    }
    DrawBitmap(cx - half, cy - half, bmp);
    DonutCacheEntry &slot = g_donut_cache[g_donut_cache_next];
    g_donut_cache_next = (g_donut_cache_next + 1) % kDonutCacheSlots;
    if (slot.bmp) std::free(slot.bmp);
    slot = {r_outer, r_inner, pct, bg_color, bmp};
}

static inline void fill_round_rect(int x, int y, int w, int h, int r, int color) {
    if (r <= 0 || w < 2 * r || h < 2 * r) {
        FillArea(x, y, w, h, color);
        return;
    }
    FillArea(x + r, y, w - 2 * r, h, color);
    FillArea(x, y + r, w, h - 2 * r, color);
    DrawCircle(x + r, y + r, r, color);
    DrawCircle(x + w - r - 1, y + r, r, color);
    DrawCircle(x + r, y + h - r - 1, r, color);
    DrawCircle(x + w - r - 1, y + h - r - 1, r, color);
}

static inline void draw_progress_bar(int x, int y, int w, int h, int pct) {
    FillArea(x, y, w, h, LGRAY);
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    int fw = (w * pct) / 100;
    if (fw > 0) FillArea(x, y, fw, h, BLACK);
}

static inline void draw_chevron_left(int cx, int cy, int s, int color) {
    DrawLine(cx + s / 2, cy - s, cx - s / 2, cy, color);
    DrawLine(cx - s / 2, cy, cx + s / 2, cy + s, color);
    DrawLine(cx + s / 2 + 1, cy - s, cx - s / 2 + 1, cy, color);
    DrawLine(cx - s / 2 + 1, cy, cx + s / 2 + 1, cy + s, color);
}

static inline void draw_chevron_right(int cx, int cy, int s, int color) {
    DrawLine(cx - s / 2, cy - s, cx + s / 2, cy, color);
    DrawLine(cx + s / 2, cy, cx - s / 2, cy + s, color);
    DrawLine(cx - s / 2 - 1, cy - s, cx + s / 2 - 1, cy, color);
    DrawLine(cx + s / 2 - 1, cy, cx - s / 2 - 1, cy + s, color);
}

static inline void draw_modal_frame(int x, int y, int w, int h) {
    FillArea(x, y, w, h, WHITE);
    DrawRect(x, y, w, h, BLACK);
    DrawRect(x + 1, y + 1, w - 2, h - 2, BLACK);
}

static inline void draw_checkbox(int x, int y, int size, bool checked) {
    if (checked) {
        FillArea(x, y, size, size, BLACK);
        int x1 = x + size * 22 / 100;
        int y1 = y + size * 52 / 100;
        int x2 = x + size * 43 / 100;
        int y2 = y + size * 73 / 100;
        int x3 = x + size * 79 / 100;
        int y3 = y + size * 30 / 100;
        DrawLine(x1, y1, x2, y2, WHITE);
        DrawLine(x1, y1 + 1, x2, y2 + 1, WHITE);
        DrawLine(x1 + 1, y1, x2 + 1, y2, WHITE);
        DrawLine(x2, y2, x3, y3, WHITE);
        DrawLine(x2, y2 + 1, x3, y3 + 1, WHITE);
        DrawLine(x2 + 1, y2, x3 + 1, y3, WHITE);
    } else {
        FillArea(x, y, size, size, WHITE);
        DrawRect(x, y, size, size, DGRAY);
        DrawRect(x + 1, y + 1, size - 2, size - 2, DGRAY);
    }
}

static inline bool require_network() {
    int qn = QueryNetwork();
    bool wifi_up = false;
    if (FILE *fp = std::fopen("/sys/class/net/wlan0/operstate", "r")) {
        char buf[32] = "";
        if (std::fgets(buf, sizeof(buf), fp)) {
            wifi_up = (buf[0] == 'u' && buf[1] == 'p' && (buf[2] == '\n' || buf[2] == '\r' || buf[2] == '\0'));
        }
        std::fclose(fp);
    }
    if (qn <= 0 && !wifi_up) {
        Message(ICON_WARNING, "No Internet Connection",
                "Please connect to Wi-Fi and try again.", 3000);
        SoftUpdate();
        return false;
    }
    return true;
}

static inline double sdf_segment(double px, double py, double ax, double ay, double bx, double by) {
    double pax = px - ax, pay = py - ay;
    double bax = bx - ax, bay = by - ay;
    double denom = bax * bax + bay * bay;
    double h = (denom > 1e-9) ? (pax * bax + pay * bay) / denom : 0.0;
    if (h < 0.0) h = 0.0;
    if (h > 1.0) h = 1.0;
    double dx = pax - bax * h, dy = pay - bay * h;
    return std::sqrt(dx * dx + dy * dy);
}

static inline double sdf_triangle(double px, double py,
                                  double ax, double ay, double bx, double by, double cx, double cy) {
    double d0 = (px - bx) * (ay - by) - (ax - bx) * (py - by);
    double d1 = (px - cx) * (by - cy) - (bx - cx) * (py - cy);
    double d2 = (px - ax) * (cy - ay) - (cx - ax) * (py - ay);
    bool has_neg = (d0 < 0) || (d1 < 0) || (d2 < 0);
    bool has_pos = (d0 > 0) || (d1 > 0) || (d2 > 0);
    return !(has_neg && has_pos) ? -1.0 : 1.0;
}

struct IconBtnCacheEntry {
    int r = 0, kind = -1;
    bool inverted = false;
    bool cover_badge = false;
    ibitmap *bmp = nullptr;
};
static IconBtnCacheEntry g_icon_btn_cache[16];
static int g_icon_btn_cache_next = 0;

static inline void clear_icon_btn_cache() {
    for (int i = 0; i < 16; ++i) {
        if (g_icon_btn_cache[i].bmp) {
            std::free(g_icon_btn_cache[i].bmp);
            g_icon_btn_cache[i].bmp = nullptr;
        }
        g_icon_btn_cache[i].kind = -1;
        g_icon_btn_cache[i].cover_badge = false;
    }
    g_icon_btn_cache_next = 0;
}

static inline ibitmap *get_circle_icon_bmp(int r, int kind, bool inverted, bool cover_badge = false) {
    // 4x4 supersampled 8-bit grayscale icon button (cached to avoid recomputing SDFs per frame)
    int size = r * 2 + 4;
    for (int i = 0; i < 16; ++i) {
        if (g_icon_btn_cache[i].bmp &&
            g_icon_btn_cache[i].r == r &&
            g_icon_btn_cache[i].kind == kind &&
            g_icon_btn_cache[i].inverted == inverted &&
            g_icon_btn_cache[i].cover_badge == cover_badge) {
            return g_icon_btn_cache[i].bmp;
        }
    }
    size_t bytes = 8 + static_cast<size_t>(size) * static_cast<size_t>(size) + 16;
    ibitmap *bmp = static_cast<ibitmap *>(std::calloc(1, bytes));
    if (!bmp) return nullptr;
    bmp->width = static_cast<unsigned short>(size);
    bmp->height = static_cast<unsigned short>(size);
    bmp->depth = 8;
    bmp->scanline = static_cast<unsigned short>(size);
    int half = size / 2;

    const double pi = 3.14159265358979323846;
    const double stroke_w = (r >= 24) ? 2.2 : 1.8;
    const double inv_r = 1.0 / static_cast<double>(r);

    // Precompute dual-arc sync arrowheads (kind == 2)
    auto arc_hit = [pi](double u, double v) -> bool {
        double rad = std::sqrt(u * u + v * v);
        double ang = std::atan2(v, u) * 180.0 / pi; // -180..180, 0=right, 90=down
        const double ar = 0.37, half_t = 0.056;
        bool on_top = (std::fabs(rad - ar) <= half_t) && (ang >= -158.0 && ang <= -28.0);
        bool on_bot = (std::fabs(rad - ar) <= half_t) && (ang >= 22.0 && ang <= 152.0);
        if (on_top || on_bot) return true;
        // Top arrowhead at -24 deg pointing clockwise
        double a1 = -24.0 * pi / 180.0;
        double tx1 = std::cos(a1) * ar, ty1 = std::sin(a1) * ar;
        double dx1 = -std::sin(a1), dy1 = std::cos(a1); // CW tangent
        double nx1 = std::cos(a1), ny1 = std::sin(a1);  // outward normal
        if (sdf_triangle(u, v,
                         tx1 + dx1 * 0.16, ty1 + dy1 * 0.16,
                         tx1 - dx1 * 0.08 + nx1 * 0.17, ty1 - dy1 * 0.08 + ny1 * 0.17,
                         tx1 - dx1 * 0.08 - nx1 * 0.17, ty1 - dy1 * 0.08 - ny1 * 0.17) < 0.0)
            return true;
        // Bottom arrowhead at +156 deg pointing clockwise
        double a2 = 156.0 * pi / 180.0;
        double tx2 = std::cos(a2) * ar, ty2 = std::sin(a2) * ar;
        double dx2 = -std::sin(a2), dy2 = std::cos(a2);
        double nx2 = std::cos(a2), ny2 = std::sin(a2);
        if (sdf_triangle(u, v,
                         tx2 + dx2 * 0.16, ty2 + dy2 * 0.16,
                         tx2 - dx2 * 0.08 + nx2 * 0.17, ty2 - dy2 * 0.08 + ny2 * 0.17,
                         tx2 - dx2 * 0.08 - nx2 * 0.17, ty2 - dy2 * 0.08 - ny2 * 0.17) < 0.0)
            return true;
        return false;
    };

    for (int py = 0; py < size; ++py) {
        unsigned char *row = bmp->data + py * size;
        for (int px = 0; px < size; ++px) {
            int ink_sum = 0;
            for (int sy = 0; sy < 4; ++sy) {
                double dy = (static_cast<double>(py - half) + (sy + 0.5) * 0.25);
                double v = dy * inv_r;
                for (int sx = 0; sx < 4; ++sx) {
                    double dx = (static_cast<double>(px - half) + (sx + 0.5) * 0.25);
                    double u = dx * inv_r;
                    double d = std::sqrt(dx * dx + dy * dy);
                    if (d > static_cast<double>(r)) {
                        ink_sum += 0; // outside circle = pure white background
                        continue;
                    }
                    bool on_icon = false;
                    if (kind == 0) {
                        if (inverted) {
                            // Clear "X" icon when search is active
                            on_icon = (sdf_segment(u, v, -0.26, -0.26, 0.26, 0.26) <= 0.068) ||
                                      (sdf_segment(u, v, -0.26, 0.26, 0.26, -0.26) <= 0.068);
                        } else {
                            // Classic magnifying glass
                            double ld = std::sqrt((u + 0.09) * (u + 0.09) + (v + 0.09) * (v + 0.09));
                            bool lens = (std::fabs(ld - 0.29) <= 0.056);
                            bool handle = (sdf_segment(u, v, 0.13, 0.13, 0.40, 0.40) <= 0.064);
                            on_icon = lens || handle;
                        }
                    } else if (kind == 1) {
                        // Crisp 3-bar stats icon (short-tall-medium)
                        bool b1 = (u >= -0.35 && u <= -0.18 && v >= -0.02 && v <= 0.34);
                        bool b2 = (u >= -0.085 && u <= 0.085 && v >= -0.34 && v <= 0.34);
                        bool b3 = (u >= 0.18 && u <= 0.35 && v >= -0.16 && v <= 0.34);
                        on_icon = b1 || b2 || b3;
                    } else if (kind == 2) {
                        on_icon = arc_hit(u, v);
                    } else if (kind == 3) {
                        // Crisp minimalist outline house (Home icon)
                        bool roof_l = (sdf_segment(u, v, 0.0, -0.36, -0.40, -0.02) <= 0.056);
                        bool roof_r = (sdf_segment(u, v, 0.0, -0.36,  0.40, -0.02) <= 0.056);
                        bool wall_l = (sdf_segment(u, v, -0.28, -0.06, -0.28, 0.34) <= 0.054);
                        bool wall_r = (sdf_segment(u, v,  0.28, -0.06,  0.28, 0.34) <= 0.054);
                        bool base   = (sdf_segment(u, v, -0.28,  0.34,  0.28, 0.34) <= 0.054);
                        bool door_l = (sdf_segment(u, v, -0.09,  0.34, -0.09, 0.11) <= 0.044);
                        bool door_r = (sdf_segment(u, v,  0.09,  0.34,  0.09, 0.11) <= 0.044);
                        bool door_t = (sdf_segment(u, v, -0.09,  0.11,  0.09, 0.11) <= 0.044);
                        on_icon = roof_l || roof_r || wall_l || wall_r || base || door_l || door_r || door_t;
                    } else if (kind == 4) {
                        // Crisp outline close "X" icon
                        on_icon = (sdf_segment(u, v, -0.25, -0.25, 0.25, 0.25) <= 0.062) ||
                                  (sdf_segment(u, v, -0.25,  0.25, 0.25, -0.25) <= 0.062);
                    } else if (kind == 5) {
                        // Crisp 5-point star icon for Favorite badge
                        double ang = std::atan2(v, u) + 1.5707963267948966; // 0 at top
                        double rad = std::sqrt(u * u + v * v);
                        double sector = std::fmod(ang + 3.1415926535897932, 1.2566370614359172) - 0.6283185307179586;
                        double r_star = 0.21 / std::cos(0.6283185307179586) * std::cos(0.6283185307179586) /
                                        std::cos(std::fabs(sector) * 0.55);
                        // Exact 5-point star via 5 triangles from center
                        double r_out = 0.44, r_in = 0.19;
                        bool hit_star = false;
                        for (int k = 0; k < 5; ++k) {
                            double a0 = -1.5707963267948966 + k * 1.2566370614359172;
                            double a1 = a0 + 0.6283185307179586;
                            double a2 = a0 - 0.6283185307179586;
                            if (sdf_triangle(u, v,
                                             0.0, 0.0,
                                             std::cos(a0) * r_out, std::sin(a0) * r_out,
                                             std::cos(a1) * r_in,  std::sin(a1) * r_in) <= 0.0 ||
                                sdf_triangle(u, v,
                                             0.0, 0.0,
                                             std::cos(a0) * r_out, std::sin(a0) * r_out,
                                             std::cos(a2) * r_in,  std::sin(a2) * r_in) <= 0.0) {
                                hit_star = true;
                                break;
                            }
                        }
                        (void)rad; (void)r_star;
                        on_icon = hit_star;
                    } else if (kind == 6) {
                        // Crisp outline cloud icon for Cloud-only badge
                        auto seg_c = [&](double x1, double y1, double x2, double y2) {
                            return sdf_segment(u, v, x1, y1, x2, y2) <= 0.052;
                        };
                        auto arc_c = [&](double cx0, double cy0, double cr, double a_min, double a_max) {
                            double d0 = std::sqrt((u - cx0) * (u - cx0) + (v - cy0) * (v - cy0));
                            if (std::fabs(d0 - cr) > 0.052) return false;
                            double ang = std::atan2(v - cy0, u - cx0);
                            return (ang >= a_min && ang <= a_max);
                        };
                        bool base_l = seg_c(-0.28, 0.22, 0.28, 0.22);
                        bool l_puff = arc_c(-0.26, 0.07, 0.15, 1.57, 4.10) ||
                                      arc_c(-0.26, 0.07, 0.15, -3.1416, -2.18);
                        bool t_puff = arc_c(-0.02, -0.05, 0.22, -3.00, -0.15);
                        bool r_puff = arc_c( 0.26,  0.06, 0.16, -1.65, 1.57);
                        on_icon = base_l || l_puff || t_puff || r_puff;
                    } else if (kind == 7) {
                        // Crisp minimalist outline download / update arrow icon
                        bool stem   = (sdf_segment(u, v,  0.00, -0.34,  0.00,  0.14) <= 0.058);
                        bool head_l = (sdf_segment(u, v, -0.22, -0.06,  0.00,  0.16) <= 0.058);
                        bool head_r = (sdf_segment(u, v,  0.22, -0.06,  0.00,  0.16) <= 0.058);
                        bool tray   = (sdf_segment(u, v, -0.30,  0.30,  0.30,  0.30) <= 0.058);
                        on_icon = stem || head_l || head_r || tray;
                    }

                    bool is_black = false;
                    if (inverted) {
                        is_black = !on_icon;
                    } else {
                        bool on_ring = (d >= static_cast<double>(r) - stroke_w);
                        is_black = on_ring || on_icon;
                    }
                    if (is_black) ink_sum += 255;
                }
            }
            int fg_g = cover_badge ? 0x00 : (BLACK & 0xFF);
            int bg_g = cover_badge ? 0xFF : (WHITE & 0xFF);
            int shade = bg_g + ((fg_g - bg_g) * (ink_sum / 16)) / 255;
            if (shade < 0) shade = 0;
            if (shade > 255) shade = 255;
            row[px] = static_cast<unsigned char>(shade);
        }
    }
    IconBtnCacheEntry &slot = g_icon_btn_cache[g_icon_btn_cache_next];
    g_icon_btn_cache_next = (g_icon_btn_cache_next + 1) % 16;
    if (slot.bmp) std::free(slot.bmp);
    slot = {r, kind, inverted, cover_badge, bmp};
    return bmp;
}

static inline void draw_circle_icon_btn(int cx, int cy, int r, int kind, bool inverted) {
    ibitmap *bmp = get_circle_icon_bmp(r, kind, inverted, false);
    if (!bmp) return;
    int half = static_cast<int>(bmp->width) / 2;
    DrawBitmap(cx - half, cy - half, bmp);
}

static inline void draw_circle_badge_masked(int cx, int cy, int r, int kind) {
    ibitmap *bmp = get_circle_icon_bmp(r, kind, false, true);
    if (!bmp) return;
    DrawCircle(cx, cy, r + 2, COVER_WHITE);
    int size = static_cast<int>(bmp->width);
    int half = size / 2;
    int r_lim2 = r * r + r; /* matches (r + 0.5)^2 - 0.25 */
    for (int py = 0; py < size; ++py) {
        const unsigned char *row = bmp->data + py * size;
        int dy = py - half;
        int rem2 = r_lim2 - dy * dy;
        if (rem2 < 0) continue;
        int span = static_cast<int>(std::sqrt(static_cast<double>(rem2)));
        int x0 = half - span;
        int x1 = half + span;
        if (x0 < 0) x0 = 0;
        if (x1 >= size) x1 = size - 1;
        int px = x0;
        while (px <= x1) {
            unsigned char sh = row[px];
            int run_start = px++;
            while (px <= x1 && row[px] == sh) ++px;
            int col = (static_cast<int>(sh) << 16) | (static_cast<int>(sh) << 8) | static_cast<int>(sh);
            FillArea(cx - half + run_start, cy - half + py, px - run_start, 1, col);
        }
    }
}

static inline void draw_reload_badge(int cx, int cy, int r) {
    draw_circle_badge_masked(cx, cy, r, 2);
}

static inline void draw_favorite_badge(int cx, int cy, int r) {
    draw_circle_badge_masked(cx, cy, r, 5);
}

static inline void draw_cloud_badge(int cx, int cy, int r) {
    draw_circle_badge_masked(cx, cy, r, 6);
}

static inline void draw_finished_bookmark(int bx, int by, bool hero) {
    int w = hero ? 48 : 34;
    int h = hero ? 68 : 48;
    int nh = hero ? 15 : 11;
    int body_h = h - nh;

    // Crisp white outer border so bookmark pops on dark covers
    FillArea(bx - 2, by, w + 4, body_h + 1, COVER_WHITE);
    for (int dy = 0; dy <= nh + 2; ++dy) {
        int span = (dy <= nh) ? ((w / 2) * (nh - dy) / nh) : 0;
        int lw = span + 2;
        FillArea(bx - 2, by + body_h + dy, lw, 1, COVER_WHITE);
        FillArea(bx + w - span, by + body_h + dy, lw, 1, COVER_WHITE);
    }

    // Solid black bookmark body + V-notch tails
    FillArea(bx, by, w, body_h, COVER_BLACK);
    for (int dy = 0; dy < nh; ++dy) {
        int span = (w / 2) * (nh - dy) / nh;
        if (span > 0) {
            FillArea(bx, by + body_h + dy, span, 1, COVER_BLACK);
            FillArea(bx + w - span, by + body_h + dy, span, 1, COVER_BLACK);
        }
    }

    // Crisp white checkmark inside upper body
    int x1 = bx + w * 23 / 100;
    int y1 = by + body_h * 52 / 100;
    int x2 = bx + w * 43 / 100;
    int y2 = by + body_h * 74 / 100;
    int x3 = bx + w * 78 / 100;
    int y3 = by + body_h * 28 / 100;
    int thick = hero ? 3 : 2;
    for (int t = 0; t <= thick; ++t) {
        DrawLine(x1, y1 + t, x2, y2 + t, COVER_WHITE);
        DrawLine(x2, y2 + t, x3, y3 + t, COVER_WHITE);
        if (t > 0) {
            DrawLine(x1 + t, y1, x2 + t, y2, COVER_WHITE);
            DrawLine(x2 + t, y2, x3 + t, y3, COVER_WHITE);
        }
    }
}

#endif /* MYLIB_UI_PRIMITIVES_H */
