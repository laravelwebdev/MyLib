static void draw_missing_mini_cover(int x, int y, int w, int h, const std::string &title) {
    // Deterministic 2-shade cover using only dynamic theme constants (light & dark safe)
    unsigned int hval = 0;
    for (unsigned char c : title) hval = hval * 31u + c;
    int bg = (hval & 1u) ? DGRAY : BLACK;
    FillArea(x, y, w, h, bg);
    DrawRect(x, y, w, h, BLACK);

    int spine_x = x + std::max(5, w / 9);
    DrawLine(spine_x, y + 1, spine_x, y + h - 2, MGRAY);

    char init[2] = {'?', '\0'};
    for (unsigned char c : title) {
        if (std::isalnum(c)) {
            init[0] = static_cast<char>(std::toupper(c));
            break;
        }
    }
    SetFont((h >= 80) ? f_small : f_label, WHITE);
    int tx = spine_x + 1;
    int tw = std::max(1, (x + w - 1) - tx);
    DrawTextRect(tx, y, tw, h, init, ALIGN_CENTER | VALIGN_MIDDLE);
}

static void draw_books_popup(int W, int dock_y, const char *title,
                             const std::vector<BsBookRef> &books, bool show_duration) {
    int pw = std::min(W - 112, 980);
    int cw = 180, ch = 270, cgap = 32;
    int per_row = std::max(1, (pw - 80 + cgap) / (cw + cgap));
    int total_rows = std::max(1, static_cast<int>((books.size() + per_row - 1) / per_row));
    int visible_rows = std::min(2, total_rows);
    g_popup_max_scroll = std::max(0, total_rows - visible_rows);
    if (g_popup_scroll > g_popup_max_scroll) g_popup_scroll = g_popup_max_scroll;
    if (g_popup_scroll < 0) g_popup_scroll = 0;

    int hdr_h = 84;
    int footer_h = (g_popup_max_scroll > 0) ? 58 : 0;
    int ph = hdr_h + 24 + visible_rows * (ch + 68) + 28 + footer_h;
    if (ph > dock_y - 60) ph = dock_y - 60;
    int px = (W - pw) / 2;
    int py = (dock_y - ph) / 2;
    r_popup_box = {px, py, pw, ph};
    r_popup_close = {px + pw - 96, py + 8, 84, 72};
    r_popup_prev = {0, 0, 0, 0};
    r_popup_next = {0, 0, 0, 0};

    draw_modal_frame(px, py, pw, ph);

    // Clean header matching exact better-stats popup: "19. DECEMBER  ·  2 MIN"   X
    SetFont(f_med, BLACK);
    DrawTextRect(px + 38, py + 22, pw - 130, 52, title, ALIGN_LEFT | VALIGN_MIDDLE | DOTS);
    SetFont(f_title, BLACK);
    DrawTextRect(px + pw - 86, py + 18, 56, 56, "X", ALIGN_CENTER | VALIGN_MIDDLE);

    // Covers centered horizontally so left and right margins match exactly
    int content_w = per_row * cw + (per_row - 1) * cgap;
    int x0 = px + (pw - content_w) / 2;
    int y0 = py + hdr_h + 18;
    int start_idx = g_popup_scroll * per_row;
    int end_idx = std::min(static_cast<int>(books.size()), start_idx + per_row * visible_rows);
    for (int i = start_idx; i < end_idx; ++i) {
        int rel = i - start_idx;
        int col = rel % per_row;
        int row = rel / per_row;
        int bx = x0 + col * (cw + cgap);
        int by = y0 + row * (ch + 68);
        const BsBookRef &ref = books[i];
        ibitmap *bmp = get_mini_cover_ref(ref, cw, ch);
        if (bmp) {
            DrawBitmap(bx, by, bmp);
            invert_bitmap_if_dark(bx, by, bmp->width, bmp->height);
            DrawRect(bx, by, cw, ch, LGRAY);
        } else {
            FillArea(bx, by, cw, ch, BG_COVER);
            DrawRect(bx, by, cw, ch, MGRAY);
            DrawLine(bx + 8, by, bx + 8, by + ch, LGRAY);
            DrawLine(bx + 11, by, bx + 11, by + ch, WHITE);
            std::string fb_title = ref.title;
            std::string fb_author;
            if (ref.book_idx >= 0 && ref.book_idx < static_cast<int>(all_books.size())) {
                if (fb_title.empty()) fb_title = all_books[ref.book_idx].title;
                fb_author = all_books[ref.book_idx].author;
            }
            std::string ct = clean_title(fb_title);
            if (ct.empty()) ct = "Untitled";
            SetFont(f_tiny, BLACK);
            DrawTextRect(bx + 16, by + 18, cw - 24, ch / 2 + 12, ct.c_str(), ALIGN_LEFT | DOTS);
            if (!fb_author.empty()) {
                SetFont(f_tiny, DGRAY);
                DrawTextRect(bx + 16, by + ch - 52, cw - 24, 38, fb_author.c_str(), ALIGN_LEFT | DOTS);
            }
        }
        std::string cap = show_duration ? fmt_hm_bs(ref.seconds) : ref.date_str;
        SetFont(f_small, DGRAY);
        DrawTextRect(bx, by + ch + 14, cw, 36, cap.c_str(), ALIGN_CENTER | VALIGN_MIDDLE);
    }

    if (g_popup_max_scroll > 0) {
        int fy = py + ph - footer_h - 14;
        DrawLine(px + 28, fy, px + pw - 28, fy, LGRAY);
        r_popup_prev = {px + 28, fy + 6, 170, footer_h - 12};
        r_popup_next = {px + pw - 198, fy + 6, 170, footer_h - 12};
        int c_prev = (g_popup_scroll > 0) ? BLACK : MGRAY;
        int c_next = (g_popup_scroll < g_popup_max_scroll) ? BLACK : MGRAY;
        SetFont(f_small, c_prev);
        DrawTextRect(r_popup_prev.x + 12, r_popup_prev.y, r_popup_prev.w - 12, r_popup_prev.h,
                     "<  Prev", ALIGN_LEFT | VALIGN_MIDDLE);
        char ind[32];
        std::snprintf(ind, sizeof(ind), "Page %d of %d", g_popup_scroll + 1, g_popup_max_scroll + 1);
        SetFont(f_small, BLACK);
        DrawTextRect(px + pw / 2 - 120, fy + 6, 240, footer_h - 12,
                     ind, ALIGN_CENTER | VALIGN_MIDDLE);
        SetFont(f_small, c_next);
        DrawTextRect(r_popup_next.x, r_popup_next.y, r_popup_next.w - 12, r_popup_next.h,
                     "Next  >", ALIGN_RIGHT | VALIGN_MIDDLE);
    }
}

static void draw_page_dots(int W, int dock_y, int active) {
    int dy = dock_y - 26;
    int start_x = W / 2 - 36;
    for (int i = 0; i < 4; ++i) {
        int dx = start_x + i * 24;
        DrawCircle(dx, dy, (i == active) ? 6 : 4, (i == active) ? BLACK : GRAY_BAR);
    }
}

static void draw_stats_home_btn(int W, int cy) {
    int btn_r = 36;
    int cx = W - 56 - btn_r;
    int pad = 10;
    r_stats_back = {cx - btn_r - pad, cy - btn_r - pad, (btn_r + pad) * 2, (btn_r + pad) * 2};
    draw_circle_icon_btn(cx, cy, btn_r, 3, false);
}

static void draw_streak_page(int W, int dock_y) {
    int mx = 56;
    int cw = W - mx * 2;
    int y = 40;

    // Editorial header: STREAK   2026  (Home)
    char ybuf[16];
    std::snprintf(ybuf, sizeof(ybuf), "%d", g_year_stats.year);
    SetFont(f_title, BLACK);
    DrawString(mx, y, "STREAK");
    SetFont(f_title, MGRAY);
    DrawTextRect(W - mx - 96 - 160, y, 148, 56, ybuf, ALIGN_RIGHT | VALIGN_MIDDLE);
    draw_stats_home_btn(W, y + 26);
    DrawLine(mx, y + 78, W - mx, y + 78, BLACK);

    // Elevated rounded 2-column KPI header card
    int cy = y + 92;
    int card_h = 164;
    fill_round_rect(mx, cy, cw, card_h, 12, BG_CARD);
    DrawRect(mx, cy, cw, card_h, BORDER_LIGHT);
    DrawLine(W / 2, cy + 28, W / 2, cy + card_h - 28, LGRAY);

    char cur_buf[16], best_buf[16], best_lbl[48];
    std::snprintf(cur_buf, sizeof(cur_buf), "%d", g_year_stats.current_streak);
    std::snprintf(best_buf, sizeof(best_buf), "%d", g_year_stats.best_streak);
    std::snprintf(best_lbl, sizeof(best_lbl), "Best streak (%d)", g_year_stats.year);

    SetFont(f_hdr, BLACK);
    DrawTextRect(mx + 44, cy + 26, cw / 2 - 64, 58, cur_buf, ALIGN_LEFT | VALIGN_MIDDLE);
    DrawTextRect(W / 2 + 44, cy + 26, cw / 2 - 64, 58, best_buf, ALIGN_LEFT | VALIGN_MIDDLE);

    SetFont(f_small, MGRAY);
    DrawString(mx + 44, cy + 96, "Current streak (days)");
    DrawString(W / 2 + 44, cy + 96, best_lbl);

    // Insight sentence + year reading-days summary row
    int iy = cy + card_h + 44;
    char ins[160];
    if (g_year_stats.best_streak > 0 && g_year_stats.best_start_month >= 1 && g_year_stats.best_start_month <= 12) {
        std::snprintf(ins, sizeof(ins), "Your longest streak began on %s %d and lasted %d day%s.",
                      kMonthFull[g_year_stats.best_start_month - 1], g_year_stats.best_start_day,
                      g_year_stats.best_streak, g_year_stats.best_streak == 1 ? "" : "s");
    } else {
        std::snprintf(ins, sizeof(ins), "Start reading today to build your %d streak.", g_year_stats.year);
    }
    SetFont(f_med, BLACK);
    DrawTextRect(mx, iy, cw, 46, ins, ALIGN_LEFT | VALIGN_MIDDLE | DOTS);

    char days_lbl[64];
    std::snprintf(days_lbl, sizeof(days_lbl), "%d READING DAYS IN %d", g_year_stats.days_read, g_year_stats.year);
    SetFont(f_label, MGRAY);
    DrawString(mx, iy + 64, days_lbl);

    // Subtle divider above heatmap
    int htop = iy + 112;
    DrawLine(mx, htop, W - mx, htop, LGRAY);

    // GitHub-style annual heatmap split into 2 airy blocks with rounded cells (Jan-Jul, Aug-Dec)
    int gap = 8;
    int cell = (cw - 26 * gap) / 27;
    if (cell > 38) cell = 38;
    if (cell < 24) cell = 24;
    int step = cell + gap;
    int grid_w = 27 * step - gap;
    int gx0 = (W - grid_w) / 2;
    int rad = std::max(4, cell / 6);
    int block_y[2] = {htop + 44, htop + 44 + 7 * step + 120};

    int month_first_col[12];
    for (int m = 0; m < 12; ++m) month_first_col[m] = -1;

    for (int doy = 1; doy <= g_year_stats.days; ++doy) {
        int slot = g_year_stats.start_weekday + (doy - 1);
        int col = slot / 7;
        int row = slot % 7;
        int blk = (col < 27) ? 0 : 1;
        int lcol = (blk == 0) ? col : (col - 27);
        int cx = gx0 + lcol * step;
        int cy = block_y[blk] + row * step;

        unsigned char st = g_year_stats.heat[doy - 1];
        if (st > 0) {
            fill_round_rect(cx, cy, cell, cell, rad, BLACK);
            if (st == 2) {
                DrawCircle(cx + cell / 2, cy + cell / 2, std::max(4, cell / 5), WHITE);
            }
        } else {
            fill_round_rect(cx, cy, cell, cell, rad, BORDER_LIGHT);
        }

        int mm = 1, dd = 1;
        bs_date_from_day(g_year_stats.year, doy, mm, dd);
        if (dd == 1 && mm >= 1 && mm <= 12) {
            month_first_col[mm - 1] = col;
        }
    }

    // Month labels beneath each block
    SetFont(f_tiny, MGRAY);
    for (int m = 0; m < 12; ++m) {
        int col = month_first_col[m];
        if (col < 0) continue;
        int blk = (col < 27) ? 0 : 1;
        int lcol = (blk == 0) ? col : (col - 27);
        int lx = gx0 + lcol * step;
        int ly = block_y[blk] + 7 * step + 14;
        DrawString(lx, ly, kMonthShort[m]);
    }

    // Clean centered legend bar above bottom dock
    int leg_y = dock_y - 76;
    DrawLine(mx, leg_y - 24, W - mx, leg_y - 24, LGRAY);
    int total_lw = 28 + 12 + 120 + 48 + 28 + 12 + 72 + 48 + 28 + 12 + 170;
    int lx = (W - total_lw) / 2;

    fill_round_rect(lx, leg_y + 4, 28, 28, 5, BORDER_LIGHT);
    SetFont(f_small, MGRAY);
    DrawString(lx + 40, leg_y + 2, "not read");

    lx += 208;
    fill_round_rect(lx, leg_y + 4, 28, 28, 5, BLACK);
    DrawString(lx + 40, leg_y + 2, "read");

    lx += 160;
    fill_round_rect(lx, leg_y + 4, 28, 28, 5, BLACK);
    DrawCircle(lx + 14, leg_y + 18, 6, WHITE);
    DrawString(lx + 40, leg_y + 2, "book finished");

    draw_page_dots(W, dock_y, 1);
}

static void draw_calendar_page(int W, int dock_y) {
    int mx = 40;
    int hy = 24;
    int home_cx = W - 56 - 36;
    r_cal_prev = {mx, hy, 96, 80};
    r_cal_next = {home_cx - 36 - 88, hy, 76, 80};
    draw_chevron_left(mx + 40, hy + 40, 12, BLACK);
    draw_chevron_right(r_cal_next.x + r_cal_next.w / 2, hy + 40, 12, BLACK);
    draw_stats_home_btn(W, hy + 40);

    char mhdr[64];
    std::snprintf(mhdr, sizeof(mhdr), "%s %d", kMonthUpper[g_cal_stats.month - 1], g_cal_stats.year);
    SetFont(f_title, BLACK);
    DrawTextRect(mx + 96, hy, r_cal_next.x - (mx + 96) - 8, 80, mhdr, ALIGN_CENTER | VALIGN_MIDDLE | DOTS);

    // Weekday strip
    int wy = hy + 90;
    int cw = (W - mx * 2) / 7;
    SetFont(f_small, MGRAY);
    for (int i = 0; i < 7; ++i) {
        DrawTextRect(mx + i * cw, wy, cw, 44, kWdayShort[i], ALIGN_CENTER | VALIGN_MIDDLE);
    }

    // Bordered day grid
    int gy = wy + 52;
    int total_slots = g_cal_stats.first_weekday + g_cal_stats.days;
    int rows = (total_slots + 6) / 7;
    if (rows < 5) rows = 5;
    int ch = (dock_y - gy - 110) / rows;
    if (ch > 210) ch = 210;

    for (int d = 0; d < 31; ++d) r_cal_days[d] = {0, 0, 0, 0};

    int cal_days_read = 0;
    long long cal_total_secs = 0;
    for (int d = 1; d <= g_cal_stats.days; ++d) {
        int slot = g_cal_stats.first_weekday + (d - 1);
        int col = slot % 7;
        int row = slot / 7;
        int cx = mx + col * cw;
        int cy = gy + row * ch;
        r_cal_days[d - 1] = {cx, cy, cw, ch};
        DrawRect(cx, cy, cw, ch, LGRAY);

        char dbuf[16];
        std::snprintf(dbuf, sizeof(dbuf), "%d", d);
        SetFont(f_tiny, DGRAY);
        DrawString(cx + 10, cy + 8, dbuf);

        const auto &books = g_cal_stats.day_books[d - 1];
        if (!books.empty()) {
            cal_days_read++;
            for (const auto &bk : books) cal_total_secs += bk.seconds;
            int cov_w = cw - 52;
            int cov_h = ch - 12;
            int cov_x = cx + cw - cov_w - 6;
            int cov_y = cy + 6;
            ibitmap *bmp = get_mini_cover_ref(books[0], cov_w, cov_h);
            if (bmp) {
                DrawBitmap(cov_x, cov_y, bmp);
                invert_bitmap_if_dark(cov_x, cov_y, bmp->width, bmp->height);
            } else {
                draw_missing_mini_cover(cov_x, cov_y, cov_w, cov_h, books[0].title);
            }
            if (books.size() > 1) {
                size_t extra = books.size() - 1;
                char pbuf[12];
                std::snprintf(pbuf, sizeof(pbuf), "+%zu", extra);
                SetFont(f_label, WHITE);
                if (extra >= 10) {
                    int pw = 62, ph = 42;
                    int px = cx + cw - pw - 6;
                    int py = cy + ch - ph - 6;
                    fill_round_rect(px, py, pw, ph, ph / 2, BLACK);
                    DrawTextRect(px, py, pw, ph, pbuf, ALIGN_CENTER | VALIGN_MIDDLE);
                } else {
                    int bx = cx + cw - 28;
                    int by = cy + ch - 28;
                    DrawCircle(bx, by, 22, BLACK);
                    DrawTextRect(bx - 22, by - 22, 44, 44, pbuf, ALIGN_CENTER | VALIGN_MIDDLE);
                }
            }
        }
    }

    // Subtle summary footer below calendar grid (aligned bottom right above page dots)
    int sum_y = dock_y - 96;
    DrawLine(mx, sum_y, W - mx, sum_y, DIVIDER_LIGHT);
    char sbuf[96];
    std::snprintf(sbuf, sizeof(sbuf), "%d reading day%s  •  %s total",
                  cal_days_read, cal_days_read == 1 ? "" : "s", format_duration(cal_total_secs).c_str());
    SetFont(f_tiny, DGRAY);
    DrawTextRect(mx, sum_y + 14, W - mx * 2 - 310, 32, sbuf, ALIGN_LEFT | VALIGN_MIDDLE);
    SetFont(f_tiny, MGRAY);
    DrawTextRect(W - mx - 300, sum_y + 14, 300, 32, "Tap a day for details", ALIGN_RIGHT | VALIGN_MIDDLE);

    draw_page_dots(W, dock_y, 2);

    if (g_cal_popup_day >= 1 && g_cal_popup_day <= g_cal_stats.days) {
        const auto &books = g_cal_stats.day_books[g_cal_popup_day - 1];
        if (!books.empty()) {
            long long total_s = 0;
            for (const auto &b : books) total_s += b.seconds;
            std::string tot_up = upper_str(fmt_hm_bs(total_s));
            char tbuf[96];
            std::snprintf(tbuf, sizeof(tbuf), "%d. %s  ·  %s",
                          g_cal_popup_day, kMonthUpper[g_cal_stats.month - 1], tot_up.c_str());
            draw_books_popup(W, dock_y, tbuf, books, true);
        }
    }
}

static void draw_year_page(int W, int dock_y) {
    int mx = 56;
    int hy = 40;
    char ybuf[16], sub[64];
    std::snprintf(ybuf, sizeof(ybuf), "%d", g_year_books.year);
    std::snprintf(sub, sizeof(sub), "%d book%s finished in %d",
                  g_year_books.total, g_year_books.total == 1 ? "" : "s", g_year_books.year);
    SetFont(f_title, BLACK);
    DrawString(mx, hy, "BOOKS FINISHED");
    SetFont(f_title, MGRAY);
    DrawTextRect(W - mx - 96 - 160, hy, 148, 56, ybuf, ALIGN_RIGHT | VALIGN_MIDDLE);
    draw_stats_home_btn(W, hy + 26);
    SetFont(f_small, MGRAY);
    DrawString(mx, hy + 60, sub);
    DrawLine(mx, hy + 106, W - mx, hy + 106, BLACK);

    // 12 horizontal month rows matching editorial mockup
    int ry0 = hy + 126;
    int avail_h = dock_y - ry0 - 62;
    int row_step = avail_h / 12;
    int bar_h = std::max(60, row_step - 18);
    int bar_x = mx + 104;
    int bar_w = W - mx - bar_x;

    for (int m = 0; m < 12; ++m) {
        int ry = ry0 + m * row_step;
        r_year_rows[m] = {mx, ry, W - mx * 2, bar_h};
        SetFont(f_small, DGRAY);
        DrawTextRect(mx, ry, 92, bar_h, kMonthShort[m], ALIGN_LEFT | VALIGN_MIDDLE);

        const auto &books = g_year_books.month_books[m];
        int bar_col = books.empty() ? BG_MUTED : GRAY_BAR;
        FillArea(bar_x, ry, bar_w, bar_h, bar_col);
        DrawRect(bar_x, ry, bar_w, bar_h, books.empty() ? BORDER_LIGHT : BORDER_BAR);

        int cov_h = bar_h - 10;
        int cov_w = (cov_h * 2) / 3;
        int cx = bar_x + 12;
        for (size_t i = 0; i < books.size(); ++i) {
            if (cx + cov_w > bar_x + bar_w - 64) break;
            ibitmap *bmp = get_mini_cover_ref(books[i], cov_w, cov_h);
            if (bmp) {
                DrawBitmap(cx, ry + 5, bmp);
                invert_bitmap_if_dark(cx, ry + 5, bmp->width, bmp->height);
            } else {
                draw_missing_mini_cover(cx, ry + 5, cov_w, cov_h, books[i].title);
            }
            cx += cov_w + 8;
        }
        if (!books.empty()) {
            char cntb[16];
            std::snprintf(cntb, sizeof(cntb), "%zu", books.size());
            SetFont(f_small, BLACK);
            DrawTextRect(bar_x + bar_w - 64, ry, 44, bar_h, cntb, ALIGN_RIGHT | VALIGN_MIDDLE);
        }
    }

    draw_page_dots(W, dock_y, 3);

    if (g_year_popup_month >= 1 && g_year_popup_month <= 12) {
        const auto &books = g_year_books.month_books[g_year_popup_month - 1];
        if (!books.empty()) {
            char tbuf[96];
            std::snprintf(tbuf, sizeof(tbuf), "%s %d  ·  %zu %s",
                          kMonthUpper[g_year_popup_month - 1], g_year_books.year,
                          books.size(), books.size() == 1 ? "BOOK" : "BOOKS");
            draw_books_popup(W, dock_y, tbuf, books, false);
        }
    }
}


static void draw_overview_page(int W, int dock_y) {
    int mx = 56;
    int cw = W - mx * 2;
    int y = 40;

    // Editorial Header: OVERVIEW  (Home) — all-time summary, no year label
    SetFont(f_title, BLACK);
    DrawString(mx, y, "OVERVIEW");
    draw_stats_home_btn(W, y + 26);
    SetFont(f_small, MGRAY);
    DrawString(mx, y + 60, "All-time reading summary at a glance");
    DrawLine(mx, y + 106, W - mx, y + 106, BLACK);

    // Minimal borderless 3-KPI strip with vertical hairline dividers
    int ky = y + 132;
    int col_w = cw / 3;
    char min_sess_buf[24], ppm_buf[24];
    std::snprintf(min_sess_buf, sizeof(min_sess_buf), "%d", static_cast<int>(g_stats.avg_session_min + 0.5));
    std::snprintf(ppm_buf, sizeof(ppm_buf), "%.0f", g_stats.pages_per_min * 60.0);

    std::string kpi_vals[3] = {format_duration(g_stats.today_seconds), min_sess_buf, ppm_buf};
    const char *kpi_lbls[3] = {"Read today", "Min / session", "Pages / h"};
    for (int i = 0; i < 3; ++i) {
        int kx = mx + i * col_w;
        if (i > 0) DrawLine(kx - 16, ky + 10, kx - 16, ky + 114, BORDER_LIGHT);
        SetFont(f_hdr, BLACK);
        DrawString(kx + (i > 0 ? 18 : 0), ky + 12, kpi_vals[i].c_str());
        SetFont(f_small, MGRAY);
        DrawString(kx + (i > 0 ? 18 : 0), ky + 76, kpi_lbls[i]);
    }

    // Card: LIBRARY PROGRESS with donut ring
    int c2_y = ky + 156;
    int c2_h = 330;
    fill_round_rect(mx, c2_y, cw, c2_h, 14, BG_CARD);
    DrawRect(mx, c2_y, cw, c2_h, BORDER_LIGHT);

    SetFont(f_label, MGRAY);
    DrawString(mx + 44, c2_y + 28, "LIBRARY PROGRESS");

    int fin_pct = (g_stats.total_books > 0) ? ((g_stats.finished_books * 100) / g_stats.total_books) : 0;
    int r_out = 86, r_in = 60;
    int donut_cx = mx + 174;
    int donut_cy = c2_y + 186;
    draw_donut_ring(donut_cx, donut_cy, r_out, r_in, fin_pct, BG_CARD);

    char dpct_buf[16];
    std::snprintf(dpct_buf, sizeof(dpct_buf), "%d%%", fin_pct);
    SetFont((fin_pct >= 100) ? f_small : f_title, BLACK);
    DrawTextRect(donut_cx - r_in, donut_cy - r_in, r_in * 2, r_in * 2, dpct_buf, ALIGN_CENTER | VALIGN_MIDDLE);

    char fin_buf[24], hrs_buf[24], lib_sub[64];
    std::snprintf(fin_buf, sizeof(fin_buf), "%d", g_stats.finished_books);
    std::snprintf(hrs_buf, sizeof(hrs_buf), "%.1f", static_cast<double>(g_stats.total_seconds) / 3600.0);
    std::snprintf(lib_sub, sizeof(lib_sub), "of %d books in library", g_stats.total_books);

    int col1_x = mx + col_w + 36;
    int col2_x = mx + col_w * 2 + 24;
    SetFont(f_hdr, BLACK);
    DrawString(col1_x, donut_cy - 44, fin_buf);
    DrawString(col2_x, donut_cy - 44, hrs_buf);
    SetFont(f_small, DGRAY);
    DrawString(col1_x, donut_cy + 18, "Books finished");
    DrawString(col2_x, donut_cy + 18, "Total hours");
    SetFont(f_tiny, MGRAY);
    DrawString(col1_x, donut_cy + 62, lib_sub);

    // LAST 7 DAYS rounded bar chart with Avg/day & peak/today labels
    int c3_y = c2_y + c2_h + 56;
    long long sum7 = 0, max_sec = 1;
    int peak_i = 0;
    for (int i = 0; i < 7; ++i) {
        sum7 += g_stats.daily_secs[i];
        if (g_stats.daily_secs[i] > max_sec) { max_sec = g_stats.daily_secs[i]; peak_i = i; }
    }
    char avg_buf[48];
    std::snprintf(avg_buf, sizeof(avg_buf), "Avg %s / day", format_duration(sum7 / 7).c_str());
    SetFont(f_label, MGRAY);
    DrawString(mx, c3_y, "LAST 7 DAYS");
    SetFont(f_tiny, MGRAY);
    DrawTextRect(W - mx - 260, c3_y - 4, 260, 32, avg_buf, ALIGN_RIGHT | VALIGN_MIDDLE);
    DrawLine(mx, c3_y + 36, W - mx, c3_y + 36, DIVIDER_LIGHT);

    int bar_w = 104;
    int bar_gap = (cw - bar_w * 7) / 6;
    int bar_base = dock_y - 210;
    int max_bh = std::max(140, bar_base - (c3_y + 92));
    for (int i = 0; i < 7; ++i) {
        int bx = mx + i * (bar_w + bar_gap);
        int bh = static_cast<int>((g_stats.daily_secs[i] * max_bh) / max_sec);
        if (bh < 12) bh = 12;
        fill_round_rect(bx, bar_base - bh, bar_w, bh, 8, (i == 6) ? BLACK : GRAY_BAR_ALT);
        SetFont(f_small, (i == 6) ? BLACK : MGRAY);
        DrawTextRect(bx, bar_base + 16, bar_w, 34, g_stats.daily_labels[i], ALIGN_CENTER | VALIGN_MIDDLE);
        if ((i == peak_i || i == 6) && g_stats.daily_secs[i] > 0) {
            std::string dl = format_duration(g_stats.daily_secs[i]);
            SetFont(f_tiny, DGRAY);
            DrawTextRect(bx - 14, bar_base - bh - 36, bar_w + 28, 30, dl.c_str(), ALIGN_CENTER | VALIGN_MIDDLE);
        }
    }

    // Bottom streak highlight pill
    int sp_y = dock_y - 126;
    fill_round_rect(mx, sp_y, cw, 76, 10, BG_CARD);
    DrawRect(mx, sp_y, cw, 76, BORDER_LIGHT);
    char sl[64], sr[64];
    std::snprintf(sl, sizeof(sl), "Current streak: %d day%s", g_year_stats.current_streak, g_year_stats.current_streak == 1 ? "" : "s");
    std::snprintf(sr, sizeof(sr), "Best: %d day%s", g_year_stats.best_streak, g_year_stats.best_streak == 1 ? "" : "s");
    SetFont(f_small, BLACK);
    DrawTextRect(mx + 32, sp_y, cw / 2, 76, sl, ALIGN_LEFT | VALIGN_MIDDLE);
    SetFont(f_small, DGRAY);
    DrawTextRect(W - mx - 300, sp_y, 268, 76, sr, ALIGN_RIGHT | VALIGN_MIDDLE);

    draw_page_dots(W, dock_y, 0);
}

