#ifndef MYLIB_UI_PRIMITIVES_H
#define MYLIB_UI_PRIMITIVES_H

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include "inkview_api.h"

static inline void draw_donut_ring(int cx, int cy, int r_outer, int r_inner, int pct, int bg_color) {
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    int size = r_outer * 2 + 4;
    int half = size / 2;
    size_t bytes = 8 + static_cast<size_t>(size) * static_cast<size_t>(size) + 16;
    ibitmap *bmp = static_cast<ibitmap *>(std::calloc(1, bytes));
    if (!bmp) return;
    bmp->width = static_cast<unsigned short>(size);
    bmp->height = static_cast<unsigned short>(size);
    bmp->depth = 8;
    bmp->scanline = static_cast<unsigned short>(size);

    unsigned char bg_g = static_cast<unsigned char>(bg_color & 0xFF);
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
                row[px] = (pct > 0 && ang <= sweep) ? 0x00 : 0xD4;
            } else {
                row[px] = bg_g;
            }
        }
    }
    DrawBitmap(cx - half, cy - half, bmp);
    std::free(bmp);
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

static inline void draw_pagination_footer(int x, int y, int w, int h,
                                          int cur_page, int total_pages,
                                          const ifont *font) {
    DrawLine(x, y, x + w, y, LGRAY);
    int c_prev = (cur_page > 0) ? BLACK : MGRAY;
    int c_next = (cur_page + 1 < total_pages) ? BLACK : MGRAY;
    SetFont(font, c_prev);
    DrawTextRect(x + 8, y + 6, 152, h - 12, "<  Prev", ALIGN_LEFT | VALIGN_MIDDLE);
    SetFont(font, c_next);
    DrawTextRect(x + w - 160, y + 6, 152, h - 12, "Next  >", ALIGN_RIGHT | VALIGN_MIDDLE);
    char pbuf[48];
    std::snprintf(pbuf, sizeof(pbuf), "Page %d of %d", cur_page + 1, total_pages);
    SetFont(font, BLACK);
    DrawTextRect(x + w / 2 - 120, y + 6, 240, h - 12, pbuf, ALIGN_CENTER | VALIGN_MIDDLE);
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

static inline void draw_reload_badge(int cx, int cy, int r) {
    DrawCircle(cx, cy, r, BLACK);
    DrawCircle(cx, cy, r - 2, WHITE);
    int ir = r - 7;
    if (ir < 4) ir = 4;
    const double pi = 3.14159265358979323846;
    const int steps = 18;
    int px = 0, py = 0;
    for (int i = 0; i <= steps; ++i) {
        double ang = (-40.0 + (290.0 * i) / steps) * pi / 180.0;
        int x = cx + static_cast<int>(std::lround(std::cos(ang) * ir));
        int y = cy + static_cast<int>(std::lround(std::sin(ang) * ir));
        if (i > 0) {
            DrawLine(px, py, x, y, BLACK);
            DrawLine(px + 1, py, x + 1, y, BLACK);
        }
        px = x;
        py = y;
    }
    /* Arrow head at end of arc */
    double end_a = -40.0 * pi / 180.0;
    int ax = cx + static_cast<int>(std::lround(std::cos(end_a) * ir));
    int ay = cy + static_cast<int>(std::lround(std::sin(end_a) * ir));
    DrawLine(ax, ay, ax - 6, ay - 2, BLACK);
    DrawLine(ax, ay, ax - 1, ay - 7, BLACK);
}

#endif /* MYLIB_UI_PRIMITIVES_H */
