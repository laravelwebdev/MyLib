static void draw_cover_action_menu(int W, int dock_y, int idx) {
    bool is_fav = (idx >= 0 && idx < static_cast<int>(all_books.size()) && all_books[idx].favorite != 0);
    int pw = std::min(W - 180, 560);
    int row_h = 88;
    int ph = row_h * 3;
    int px = (W - pw) / 2;
    int py = (dock_y - ph) / 2;
    r_menu_box = {px, py, pw, ph};
    r_menu_fav = {px, py, pw, row_h};
    r_menu_coll = {px, py + row_h, pw, row_h};
    r_menu_dl_cover = {px, py + row_h * 2, pw, row_h};

    FillArea(px, py, pw, ph, WHITE);
    DrawRect(px, py, pw, ph, BLACK);
    DrawRect(px + 1, py + 1, pw - 2, ph - 2, BLACK);

    DrawLine(px + 32, py + row_h, px + pw - 32, py + row_h, LGRAY);
    DrawLine(px + 32, py + row_h * 2, px + pw - 32, py + row_h * 2, LGRAY);
    SetFont(f_med, BLACK);
    DrawTextRect(r_menu_fav.x, r_menu_fav.y, r_menu_fav.w, r_menu_fav.h,
                 is_fav ? "Remove from Favorite" : "Add to Favorite", ALIGN_CENTER | VALIGN_MIDDLE);
    DrawTextRect(r_menu_coll.x, r_menu_coll.y, r_menu_coll.w, r_menu_coll.h,
                 "Add to Collection", ALIGN_CENTER | VALIGN_MIDDLE);
    DrawTextRect(r_menu_dl_cover.x, r_menu_dl_cover.y, r_menu_dl_cover.w, r_menu_dl_cover.h,
                 "Download Cover", ALIGN_CENTER | VALIGN_MIDDLE);
}

static void draw_cover_dl_popup(int W, int dock_y) {
    int pw = std::min(W - 180, 620);
    int ph = (g_cover_dl_state == 1) ? 180 : 250;
    int px = (W - pw) / 2;
    int py = (dock_y - ph) / 2;

    FillArea(px, py, pw, ph, WHITE);
    DrawRect(px, py, pw, ph, BLACK);
    DrawRect(px + 1, py + 1, pw - 2, ph - 2, BLACK);

    SetFont(f_med, BLACK);
    DrawTextRect(px + 36, py + 20, pw - 72, 46, "DOWNLOAD COVER", ALIGN_LEFT | VALIGN_MIDDLE);
    DrawLine(px + 36, py + 76, px + pw - 36, py + 76, LGRAY);

    if (g_cover_dl_state == 1) {
        SetFont(f_small, DGRAY);
        DrawTextRect(px + 36, py + 96, pw - 72, 48, "Downloading cover from Redis...", ALIGN_CENTER | VALIGN_MIDDLE);
        r_cover_dl_ok = {0, 0, 0, 0};
    } else {
        SetFont(f_small, BLACK);
        DrawTextRect(px + 36, py + 92, pw - 72, 44, g_cover_dl_ok ? "Success" : "Failed", ALIGN_LEFT | VALIGN_MIDDLE);
        SetFont(f_tiny, DGRAY);
        DrawTextRect(px + 36, py + 132, pw - 72, 36, g_cover_dl_msg.c_str(), ALIGN_LEFT | VALIGN_MIDDLE | DOTS);
        int bw = 148, bh = 54, by = py + ph - 74;
        r_cover_dl_ok = {px + pw - 36 - bw, by, bw, bh};
        FillArea(r_cover_dl_ok.x, by, bw, bh, BLACK);
        SetFont(f_small, WHITE);
        DrawTextRect(r_cover_dl_ok.x, by, bw, bh, "OK", ALIGN_CENTER | VALIGN_MIDDLE);
    }
}

static void draw_collection_popup(int W, int dock_y) {
    int pw = std::min(W - 96, 860);
    int rows = std::min(8, static_cast<int>(g_collections.size()));
    int row_h = 72;
    int ph = 216 + (rows > 0 ? rows * row_h : row_h) + 28;
    if (ph > dock_y - 60) ph = dock_y - 60;
    int px = (W - pw) / 2;
    int py = (dock_y - ph) / 2;
    r_coll_box = {px, py, pw, ph};
    r_coll_close = {px + pw - 92, py + 14, 68, 60};

    FillArea(px, py, pw, ph, WHITE);
    DrawRect(px, py, pw, ph, BLACK);
    DrawRect(px + 1, py + 1, pw - 2, ph - 2, BLACK);

    SetFont(f_med, BLACK);
    DrawTextRect(px + 38, py + 20, pw - 140, 48, "COLLECTIONS", ALIGN_LEFT | VALIGN_MIDDLE);
    DrawTextRect(r_coll_close.x, r_coll_close.y, r_coll_close.w, r_coll_close.h, "X", ALIGN_CENTER | VALIGN_MIDDLE);

    int iy = py + 92;
    int ih = 68;
    int btn_w = 148;
    r_coll_input_box = {px + 38, iy, pw - 76 - btn_w - 16, ih};
    r_coll_add_btn = {px + pw - 38 - btn_w, iy, btn_w, ih};

    FillArea(r_coll_input_box.x, r_coll_input_box.y, r_coll_input_box.w, r_coll_input_box.h, WHITE);
    DrawRect(r_coll_input_box.x, r_coll_input_box.y, r_coll_input_box.w, r_coll_input_box.h, LGRAY);
    SetFont(f_small, g_coll_input[0] ? BLACK : MGRAY);
    DrawTextRect(r_coll_input_box.x + 20, r_coll_input_box.y, r_coll_input_box.w - 40, r_coll_input_box.h,
                 g_coll_input[0] ? g_coll_input : "Type new collection name...", ALIGN_LEFT | VALIGN_MIDDLE | DOTS);

    FillArea(r_coll_add_btn.x, r_coll_add_btn.y, r_coll_add_btn.w, r_coll_add_btn.h, BLACK);
    SetFont(f_small, WHITE);
    DrawTextRect(r_coll_add_btn.x, r_coll_add_btn.y, r_coll_add_btn.w, r_coll_add_btn.h,
                 "Add", ALIGN_CENTER | VALIGN_MIDDLE);

    int ry = iy + ih + 26;
    DrawLine(px + 38, ry - 1, px + pw - 38, ry - 1, LGRAY);
    for (int i = 0; i < 8; ++i) { r_coll_rows[i] = {0, 0, 0, 0}; r_coll_del[i] = {0, 0, 0, 0}; }
    if (rows == 0) {
        SetFont(f_small, MGRAY);
        DrawTextRect(px + 38, ry, pw - 76, row_h, "No existing collections", ALIGN_CENTER | VALIGN_MIDDLE);
    } else {
        const BookItem *cur_bk = (selected_book_idx >= 0 && selected_book_idx < static_cast<int>(all_books.size()))
            ? &all_books[selected_book_idx] : nullptr;
        for (int i = 0; i < rows; ++i) {
            bool in_coll = false;
            if (cur_bk) {
                std::string cup = upper_str(g_collections[i].label);
                for (const auto &cn : cur_bk->collections) {
                    if (upper_str(cn) == cup) { in_coll = true; break; }
                }
            }
            r_coll_rows[i] = {px + 38, ry + i * row_h, pw - 76, row_h};
            if (in_coll) FillArea(r_coll_rows[i].x, r_coll_rows[i].y + 1, r_coll_rows[i].w, row_h - 2, 0xF5F5F5);
            DrawLine(r_coll_rows[i].x, r_coll_rows[i].y + row_h, r_coll_rows[i].x + r_coll_rows[i].w, r_coll_rows[i].y + row_h, 0xEAEAEA);
            int cb_sz = 30;
            int cb_x = r_coll_rows[i].x + 14;
            int cb_y = r_coll_rows[i].y + (row_h - cb_sz) / 2;
            draw_checkbox(cb_x, cb_y, cb_sz, in_coll);
            SetFont(f_small, BLACK);
            DrawTextRect(cb_x + cb_sz + 16, r_coll_rows[i].y, r_coll_rows[i].w - cb_sz - 120, row_h,
                         g_collections[i].label.c_str(), ALIGN_LEFT | VALIGN_MIDDLE | DOTS);
            char cb[24];
            std::snprintf(cb, sizeof(cb), "%d", g_collections[i].count);
            SetFont(f_tiny, MGRAY);
            DrawTextRect(r_coll_rows[i].x + r_coll_rows[i].w - 80, r_coll_rows[i].y, 64, row_h,
                         cb, ALIGN_RIGHT | VALIGN_MIDDLE);
        }
    }
}

static void draw_open_choice_popup(int W, int dock_y) {
    int pw = std::min(W - 140, 680);
    int ph = 264;
    int px = (W - pw) / 2;
    int py = (dock_y - ph) / 2;
    r_open_box = {px, py, pw, ph};

    draw_modal_frame(px, py, pw, ph);
    SetFont(f_med, BLACK);
    DrawTextRect(px + 38, py + 20, pw - 76, 46, "DOWNLOAD BOOK", ALIGN_LEFT | VALIGN_MIDDLE);
    DrawLine(px + 38, py + 78, px + pw - 38, py + 78, LGRAY);

    SetFont(f_small, DGRAY);
    DrawTextRect(px + 38, py + 98, pw - 76, 68,
                 "File is not on this device.\nDownload from Google Drive?", ALIGN_LEFT | VALIGN_MIDDLE);

    int bw = 170, bh = 56, by = py + ph - 78;
    r_open_cloud = {px + pw - 38 - bw * 2 - 18, by, bw, bh}; // Cancel
    r_open_gdrive = {px + pw - 38 - bw, by, bw, bh};          // Download

    FillArea(r_open_cloud.x, by, bw, bh, WHITE);
    DrawRect(r_open_cloud.x, by, bw, bh, LGRAY);
    SetFont(f_small, BLACK);
    DrawTextRect(r_open_cloud.x, by, bw, bh, "Cancel", ALIGN_CENTER | VALIGN_MIDDLE);

    FillArea(r_open_gdrive.x, by, bw, bh, BLACK);
    SetFont(f_small, WHITE);
    DrawTextRect(r_open_gdrive.x, by, bw, bh, "Download", ALIGN_CENTER | VALIGN_MIDDLE);
}

static void draw_book_dl_popup(int W, int dock_y) {
    int pw = std::min(W - 140, 680);
    int ph = (g_dl_book_state == 1) ? 236 : 256;
    int px = (W - pw) / 2;
    int py = (dock_y - ph) / 2;

    draw_modal_frame(px, py, pw, ph);
    SetFont(f_med, BLACK);
    DrawTextRect(px + 36, py + 20, pw - 72, 46, "DOWNLOAD BOOK", ALIGN_LEFT | VALIGN_MIDDLE);
    DrawLine(px + 36, py + 76, px + pw - 36, py + 76, LGRAY);

    if (g_dl_book_state == 1) {
        SetFont(f_small, DGRAY);
        DrawTextRect(px + 36, py + 98, pw - 160, 36, g_dl_book_msg.c_str(), ALIGN_LEFT | VALIGN_MIDDLE | DOTS);
        char ptxt[16];
        std::snprintf(ptxt, sizeof(ptxt), "%d%%", g_dl_book_pct);
        SetFont(f_small, BLACK);
        DrawTextRect(px + pw - 116, py + 98, 80, 36, ptxt, ALIGN_RIGHT | VALIGN_MIDDLE);
        draw_progress_bar(px + 36, py + 158, pw - 72, 12, g_dl_book_pct);
        r_dl_book_ok = {0, 0, 0, 0};
    } else {
        SetFont(f_small, BLACK);
        DrawTextRect(px + 36, py + 96, pw - 72, 44, "Download failed", ALIGN_LEFT | VALIGN_MIDDLE);
        SetFont(f_tiny, DGRAY);
        DrawTextRect(px + 36, py + 138, pw - 72, 36, g_dl_book_msg.c_str(), ALIGN_LEFT | VALIGN_MIDDLE | DOTS);
        int bw = 148, bh = 54, by = py + ph - 74;
        r_dl_book_ok = {px + pw - 36 - bw, by, bw, bh};
        FillArea(r_dl_book_ok.x, by, bw, bh, BLACK);
        SetFont(f_small, WHITE);
        DrawTextRect(r_dl_book_ok.x, by, bw, bh, "OK", ALIGN_CENTER | VALIGN_MIDDLE);
    }
}

static void draw_cover_popups(int W, int dock_y) {
    if (g_dl_book_state > 0) draw_book_dl_popup(W, dock_y);
    else if (show_open_choice) draw_open_choice_popup(W, dock_y);
    else if (g_cover_dl_state > 0) draw_cover_dl_popup(W, dock_y);
    else if (show_coll_popup) draw_collection_popup(W, dock_y);
    else if (show_cover_menu) draw_cover_action_menu(W, dock_y, selected_book_idx);
}

static void draw_book_detail_view(int W, int dock_y, int dock_h, int idx) {
    int mx = 56;
    // Header: < Back    Tap cover to read
    r_detail_back = {24, 8, 220, 76};
    draw_chevron_left(64, 46, 12, BLACK);
    SetFont(f_med, BLACK);
    DrawTextRect(88, 16, 160, 60, "Back", ALIGN_LEFT | VALIGN_MIDDLE);
    bool local_file = false;
    if (idx >= 0 && idx < static_cast<int>(all_books.size())) {
        const BookItem &hb = all_books[idx];
        if (hb.is_local && !hb.full_path.empty()) {
            std::string cp = hb.full_path;
            size_t p = 0;
            while ((p = cp.find("//", p)) != std::string::npos) cp.erase(p, 1);
            struct stat st{};
            local_file = (stat(cp.c_str(), &st) == 0);
        }
    }
    SetFont(f_tiny, MGRAY);
    DrawTextRect(W - 380, 22, 324, 48,
                 local_file ? "Tap cover to read" : "Tap cover to download",
                 ALIGN_RIGHT | VALIGN_MIDDLE);
    DrawLine(mx, 90, W - mx, 90, LGRAY);

    // Upper section: Big Hero Cover (left, pure cover without button overlay) + Reading Overview Card (right)
    int hx = mx, hy = 114, hw = 456, hh = 688;
    r_hero_cover = {hx, hy, hw, hh};
    if (idx >= 0 && idx < static_cast<int>(all_books.size())) {
        draw_cover(hx, hy, hw, hh, all_books[idx], 1);
    } else {
        DrawRect(hx, hy, hw, hh, MGRAY);
    }

    int sx = 544, sy = hy, sw = W - mx - sx, sh = hh;
    FillArea(sx, sy, sw, sh, BG_CARD);
    DrawRect(sx, sy, sw, sh, LGRAY);

    SetFont(f_label, DGRAY);
    DrawTextRect(sx + 32, sy + 14, sw - 64, 48, "BOOK STATS", ALIGN_LEFT | VALIGN_MIDDLE);
    r_detail_stats_btn = {0, 0, 0, 0};

    DrawLine(sx + 32, sy + 72, sx + sw - 32, sy + 72, LGRAY);

    int b_cpage = 0, b_npage = 0, b_pct = 0;
    long long b_secs = 0;
    int b_left = 0;
    bool b_done = false;
    double b_ppm = 0.0;

    if (idx >= 0 && idx < static_cast<int>(all_books.size())) {
        const BookItem &hb = all_books[idx];
        b_cpage = hb.cpage;
        b_npage = hb.npage;
        b_done = (hb.completed != 0);
        b_pct = (hb.npage > 0) ? std::min(100, (hb.cpage * 100) / hb.npage) : (b_done ? 100 : 0);
        b_left = (hb.npage > hb.cpage) ? (hb.npage - hb.cpage) : 0;
        b_secs = hb.read_seconds;

        if (hb.read_seconds >= 60 && hb.pages_read_stat > 0) {
            double cand = static_cast<double>(hb.pages_read_stat) / (static_cast<double>(hb.read_seconds) / 60.0);
            if (cand <= 2.0) b_ppm = cand;
        }
        if (b_ppm <= 0.0 && g_stats.pages_per_min > 0.0) {
            b_ppm = g_stats.pages_per_min;
        }

        std::string htitle = clean_title(hb.title);
        int title_w = sw - 64;
        SetFont(f_title, BLACK);
        auto tlines = wrap_words_into_lines(htitle, title_w);
        int tlh = 44;
        if (tlines.size() > 1) {
            SetFont(f_med, BLACK);
            tlines = wrap_words_into_lines(htitle, title_w);
            tlh = 38;
        }
        if (tlines.size() > 2) {
            SetFont(f_small, BLACK);
            tlines = wrap_words_into_lines(htitle, title_w);
            tlh = 32;
        }
        int max_tl = std::min(static_cast<int>(tlines.size()), 3);
        int ty = sy + 78;
        for (int li = 0; li < max_tl; ++li) {
            std::string line_str;
            for (size_t wi = 0; wi < tlines[li].size(); ++wi) {
                if (wi > 0) line_str.push_back(' ');
                line_str += tlines[li][wi];
            }
            if (li == 2 && tlines.size() > 3) line_str += "...";
            DrawTextRect(sx + 32, ty + li * tlh, title_w, tlh, line_str.c_str(), ALIGN_LEFT | VALIGN_MIDDLE | DOTS);
        }

        SetFont(f_tiny, DGRAY);
        std::string sub = hb.author.empty() ? "Unknown Author" : hb.author;
        if (hb.opentime > 0) {
            std::time_t ot = static_cast<std::time_t>(hb.opentime);
            std::tm *lt = std::localtime(&ot);
            if (lt) {
                char lrb[48];
                std::snprintf(lrb, sizeof(lrb), "  •  Last read %s %d", kMonthShort[lt->tm_mon], lt->tm_mday);
                sub += lrb;
            }
        }
        int sub_y = std::max(sy + 162, ty + max_tl * tlh + 6);
        DrawTextRect(sx + 32, sub_y, sw - 64, 30, sub.c_str(), ALIGN_LEFT | DOTS);
        draw_progress_bar(sx + 32, sub_y + 38, sw - 64, 12, b_pct);
    }

    // 3-Column Per-Book KPI Row: Time read | Time left | Pages / min
    int div1_y = sy + 240;
    DrawLine(sx + 32, div1_y, sx + sw - 32, div1_y, LGRAY);
    int kpi_y = div1_y + 30;
    int col_w = (sw - 64) / 3;

    std::string time_left_str = "—";
    if (b_done || (b_npage > 0 && b_left == 0)) {
        time_left_str = "Done";
    } else if (b_left > 0 && b_ppm > 0.05) {
        long long est_secs = static_cast<long long>((static_cast<double>(b_left) / b_ppm) * 60.0);
        time_left_str = "~" + format_duration(est_secs);
    }
    char ppm_buf[24];
    std::snprintf(ppm_buf, sizeof(ppm_buf), "%.0f", b_ppm * 60.0);

    std::string kpi_vals[3] = {format_duration(b_secs), time_left_str, ppm_buf};
    const char *kpi_lbls[3] = {"Time read", "Time left", "Pages / h"};
    const int kpi_x_off[3] = {0, -20, 20};
    SetFont(f_title, BLACK);
    for (int i = 0; i < 3; ++i) {
        int kx = sx + 32 + i * col_w + kpi_x_off[i];
        SetFont(f_title, BLACK);
        DrawString(kx, kpi_y, kpi_vals[i].c_str());
        SetFont(f_label, MGRAY);
        DrawString(kx, kpi_y + 60, kpi_lbls[i]);
    }

    // Bottom THIS BOOK PROGRESS Donut section
    int div2_y = kpi_y + 114;
    DrawLine(sx + 32, div2_y, sx + sw - 32, div2_y, LGRAY);
    SetFont(f_label, MGRAY);
    DrawString(sx + 32, div2_y + 22, "THIS BOOK PROGRESS");

    int r_out = 70, r_in = 50;
    int donut_cx = sx + 32 + r_out + 4;
    int donut_cy = div2_y + 144;
    draw_donut_ring(donut_cx, donut_cy, r_out, r_in, b_pct, BG_CARD);

    char dpct_buf[16];
    std::snprintf(dpct_buf, sizeof(dpct_buf), "%d%%", b_pct);
    SetFont((b_pct >= 100) ? f_small : f_med, BLACK);
    DrawTextRect(donut_cx - r_in, donut_cy - r_in, r_in * 2, r_in * 2, dpct_buf, ALIGN_CENTER | VALIGN_MIDDLE);

    SetFont(f_label, MGRAY);
    int sub_w = r_out * 2 + 12;
    DrawTextRect(donut_cx - sub_w / 2, donut_cy + r_out + 18, sub_w, 30, "Read", ALIGN_CENTER | VALIGN_MIDDLE);

    char read_buf[24], left_buf[24];
    std::snprintf(read_buf, sizeof(read_buf), "%d", b_cpage);
    if (b_npage > 0) std::snprintf(left_buf, sizeof(left_buf), "%d", b_left);
    else std::snprintf(left_buf, sizeof(left_buf), "—");

    int col1_x = sx + 32 + col_w;
    int col2_x = sx + 32 + col_w * 2;
    SetFont(f_title, BLACK);
    DrawString(col1_x, donut_cy - 22, read_buf);
    DrawString(col2_x, donut_cy - 22, left_buf);

    SetFont(f_label, MGRAY);
    DrawString(col1_x, donut_cy + r_out + 18, "Pages read");
    DrawString(col2_x, donut_cy + r_out + 18, "Pages left");

    // Clean borderless random quote strip above DESCRIPTION (tap to cycle)
    int q_top = hy + hh + 12;
    int q_h = 116;
    r_quote_box = {mx, q_top, W - mx * 2, q_h};
    {
        const BookQuote &q = kBookQuotes[g_quote_idx % kNumQuotes];
        std::string qt = std::string("\"") + q.text + "\"";
        std::string qa = std::string("— ") + q.author;
        SetFont(f_small, BLACK);
        DrawTextRect(mx + 24, q_top + 16, W - mx * 2 - 48, 40, qt.c_str(), ALIGN_CENTER | VALIGN_MIDDLE | DOTS);
        SetFont(f_tiny, MGRAY);
        DrawTextRect(mx + 24, q_top + 64, W - mx * 2 - 48, 32, qa.c_str(), ALIGN_CENTER | VALIGN_MIDDLE | DOTS);
    }

    // Lower section: Justified scrollable DESCRIPTION
    int syn_y = q_top + q_h + 12;
    DrawLine(mx, syn_y, W - mx, syn_y, BLACK);
    SetFont(f_label, DGRAY);
    DrawString(mx, syn_y + 20, "DESCRIPTION");

    const std::string &syn_txt = get_book_synopsis(idx);
    int syn_top = syn_y + 62;
    int syn_h = dock_y - syn_top - 56;
    int syn_w = W - mx * 2;
    r_desc_box = {mx, syn_top, syn_w, std::max(0, syn_h)};
    if (syn_h > 60) {
        SetFont(f_small, BLACK);
        int line_h = 44;
        auto dlines = wrap_words_into_lines(syn_txt, syn_w - 20);
        int vis_lines = std::max(1, syn_h / line_h);
        int total_lines = static_cast<int>(dlines.size());
        g_desc_max_scroll = std::max(0, total_lines - vis_lines);
        if (g_desc_scroll_line > g_desc_max_scroll) g_desc_scroll_line = g_desc_max_scroll;
        if (g_desc_scroll_line < 0) g_desc_scroll_line = 0;

        draw_justified_lines(mx, syn_top, syn_w - 20, line_h, dlines, g_desc_scroll_line, vis_lines);

        // Subtle scrollbar indicator & scroll hint when description overflows
        if (g_desc_max_scroll > 0) {
            int sb_x = W - mx + 10;
            int sb_h = vis_lines * line_h;
            fill_round_rect(sb_x, syn_top, 6, sb_h, 3, 0xE2E2E2);
            int th_h = std::max(44, (sb_h * vis_lines) / total_lines);
            int th_y = syn_top + ((sb_h - th_h) * g_desc_scroll_line) / g_desc_max_scroll;
            fill_round_rect(sb_x, th_y, 6, th_h, 3, BLACK);

            char scb[32];
            std::snprintf(scb, sizeof(scb), "%d/%d", g_desc_scroll_line + vis_lines, total_lines);
            SetFont(f_tiny, MGRAY);
            DrawTextRect(W - mx - 140, syn_y + 12, 140, 32, scb, ALIGN_RIGHT | VALIGN_MIDDLE);
        }
    }

    // Subtle metadata footer line above dock
    if (idx >= 0 && idx < static_cast<int>(all_books.size())) {
        const BookItem &hb = all_books[idx];
        std::string meta;
        if (!hb.series.empty()) {
            meta += "Series: " + hb.series;
            if (hb.num_in_series > 0) meta += " #" + std::to_string(hb.num_in_series);
            meta += "   •   ";
        }
        if (!hb.genre.empty()) {
            meta += "Genre: " + hb.genre + "   •   ";
        }
        meta += hb.ext;
        SetFont(f_tiny, MGRAY);
        DrawTextRect(mx, dock_y - 46, W - mx * 2, 34, meta.c_str(), ALIGN_LEFT | VALIGN_MIDDLE | DOTS);
    }
}

