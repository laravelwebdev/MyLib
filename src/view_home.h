static void draw_ui() {
    ClearScreen();
    int W = ScreenWidth();
    int H = ScreenHeight();
    if (W <= 0 || W > 2000) W = 1264;
    if (H <= 0 || H > 2000) H = 1680;

    // Native PocketBook top panel (exact match to bookshelf.app: DrawPanel(0, 0, 0, -1))
    DrawPanel(nullptr, nullptr, nullptr, -1);
    int PH = PanelHeight();
    if (PH < 60 || PH > 140) PH = 96;
    int UH = H - PH;

    // Full-screen usable area (bottom dock removed)
    int dock_h = 0;
    int dock_y = UH - 16;

    if (!show_gallery_view) {
        if (show_detail_view) {
            draw_book_detail_view(W, dock_y, dock_h, selected_book_idx);
            draw_cover_popups(W, dock_y);
            eink_flush(false);
            return;
        }
        if (g_page == 1) {
            draw_overview_page(W, dock_y);
            eink_flush(false);
            return;
        }
        if (g_page == 2) {
            draw_streak_page(W, dock_y);
            eink_flush(false);
            return;
        }
        if (g_page == 3) {
            draw_calendar_page(W, dock_y);
            eink_flush(false);
            return;
        }
        if (g_page == 4) {
            draw_year_page(W, dock_y);
            eink_flush(false);
            return;
        }
    }

    if (show_apps_view) {
        r_view_close = {24, 8, 220, 80};
        draw_chevron_left(64, 48, 12, BLACK);
        SetFont(f_med, BLACK);
        DrawTextRect(88, 18, 160, 60, "Back", ALIGN_LEFT | VALIGN_MIDDLE);
        SetFont(f_title, BLACK);
        DrawTextRect(230, 18, W - 460, 60, "Applications", ALIGN_CENTER | VALIGN_MIDDLE);
        DrawLine(56, 94, W - 56, 94, LGRAY);

        int cols = 4, cell_w = (W - 112) / cols, cell_h = 230;
        for (int i = 0; i < 15; ++i) {
            int col = i % cols, row = i / cols;
            int ax = 56 + col * cell_w;
            int ay = 130 + row * cell_h;
            r_app_slots[i] = {ax, ay, cell_w, cell_h};
            ibitmap *ic = nullptr;
            if (ic) {
                DrawBitmap(ax + (cell_w - ic->width) / 2, ay + 24, ic);
            }
            SetFont(f_small, BLACK);
            DrawTextRect(ax + 8, ay + 146, cell_w - 16, 44, "", ALIGN_CENTER | VALIGN_MIDDLE | DOTS);
        }
        eink_flush(false);
        return;
    }

    if (show_gallery_view) {
        std::string cat_label = categories.empty() ? "ALL BOOKS" : categories[cat_index];
        r_view_close = {24, 8, 220, 80};
        draw_chevron_left(64, 48, 12, BLACK);
        SetFont(f_med, BLACK);
        DrawTextRect(88, 18, 160, 60, "Back", ALIGN_LEFT | VALIGN_MIDDLE);
        SetFont(f_title, BLACK);
        DrawTextRect(230, 18, W - 460, 60, cat_label.c_str(), ALIGN_CENTER | VALIGN_MIDDLE | DOTS);
        DrawLine(56, 94, W - 56, 94, LGRAY);

        int cols = 4;
        int gw = 236, gh = 420, gx_gap = 69, gy_gap = 16;
        int gx0 = 56, gy0 = 112;
        int total_items = static_cast<int>(cat_book_indices.size());
        int total_pages = std::max(1, (total_items + 11) / 12);
        if (gallery_page >= total_pages) gallery_page = total_pages - 1;
        int start = gallery_page * 12;

        for (int i = 0; i < 12; ++i) {
            int col = i % cols, row = i / cols;
            int bx = gx0 + col * (gw + gx_gap);
            int by = gy0 + row * (gh + gy_gap);
            r_gal_slots[i] = {bx, by, gw, gh};
            if (start + i < total_items) {
                BookItem &b = all_books[cat_book_indices[start + i]];
                draw_cover(bx, by, gw, 354, b, 2);
                SetFont(f_tiny, BLACK);
                DrawTextRect(bx, by + 360, gw, 56, clean_title(b.title).c_str(), ALIGN_LEFT | DOTS);
            }
        }

        int py = UH - 88;
        r_gal_prev = {40, py - 8, 180, 68};
        r_gal_next = {W - 220, py - 8, 180, 68};
        int c_prev = (gallery_page > 0) ? BLACK : MGRAY;
        int c_next = (gallery_page + 1 < total_pages) ? BLACK : MGRAY;
        DrawLine(56, py - 14, W - 56, py - 14, LGRAY);
        SetFont(f_small, c_prev);
        DrawTextRect(56, py, 160, 52, "<  Prev", ALIGN_LEFT | VALIGN_MIDDLE);
        SetFont(f_small, c_next);
        DrawTextRect(W - 216, py, 160, 52, "Next  >", ALIGN_RIGHT | VALIGN_MIDDLE);
        char pbuf[48];
        std::snprintf(pbuf, sizeof(pbuf), "Page %d of %d", gallery_page + 1, total_pages);
        SetFont(f_small, BLACK);
        DrawTextRect(230, py, W - 460, 52, pbuf, ALIGN_CENTER | VALIGN_MIDDLE);
        eink_flush(false);
        return;
    }

    // NEW HOME (g_page == 0): 4x3 Book Grid with fixed-size category title + grouped count pill & 3 circular icon buttons
    int mx = 56;
    int hdr_y = 18;
    int btn_r = 28;
    int btn_gap = 20;
    int btn_cy = hdr_y + 32;
    int sync_cx = W - mx - btn_r;
    int stats_cx = sync_cx - btn_r * 2 - btn_gap;
    int search_cx = stats_cx - btn_r * 2 - btn_gap;
    int hit_pad = 8;

    r_books_badge = {sync_cx - btn_r - hit_pad, btn_cy - btn_r - hit_pad, (btn_r + hit_pad) * 2, (btn_r + hit_pad) * 2};
    r_stats_btn   = {stats_cx - btn_r - hit_pad, btn_cy - btn_r - hit_pad, (btn_r + hit_pad) * 2, (btn_r + hit_pad) * 2};
    r_search_btn  = {search_cx - btn_r - hit_pad, btn_cy - btn_r - hit_pad, (btn_r + hit_pad) * 2, (btn_r + hit_pad) * 2};
    r_more_btn = {0, 0, 0, 0};

    bool has_search = (g_search_query[0] != '\0');
    draw_circle_icon_btn(search_cx, btn_cy, btn_r, 0, has_search);
    draw_circle_icon_btn(stats_cx, btn_cy, btn_r, 1, false);
    draw_circle_icon_btn(sync_cx, btn_cy, btn_r, 2, false);

    // Count pill grouped directly beside the 3 circular icon buttons (matching Year page pill)
    int total_items = static_cast<int>(cat_book_indices.size());
    char cbuf[32];
    std::snprintf(cbuf, sizeof(cbuf), "%d book%s", total_items, total_items == 1 ? "" : "s");
    SetFont(f_tiny, DGRAY);
    int pill_w = StringWidth(cbuf) + 32;
    int pill_h = 40;
    int pill_x = search_cx - btn_r - 22 - pill_w;
    int pill_y = btn_cy - pill_h / 2;
    FillArea(pill_x, pill_y, pill_w, pill_h, 0xF5F5F5);
    DrawRect(pill_x, pill_y, pill_w, pill_h, LGRAY);
    DrawTextRect(pill_x, pill_y, pill_w, pill_h, cbuf, ALIGN_CENTER | VALIGN_MIDDLE);

    // Left: <  ALL BOOKS ▾  >  (fixed large bold font, truncate with "..." instead of shrinking)
    int left_prev_x = mx - 12;
    r_cat_prev = {left_prev_x, hdr_y, 52, 64};
    draw_chevron_left(left_prev_x + 22, btn_cy, 10, BLACK);

    std::string cat_label = has_search
        ? ("SEARCH: " + upper_str(g_search_query))
        : upper_str(g_active_cat_label.empty() ? "ALL BOOKS" : g_active_cat_label);
    int lbl_x = mx + 46;
    int max_left_x = pill_x - 28;
    int max_cat_w = max_left_x - lbl_x - 36 - 48;
    if (max_cat_w < 140) max_cat_w = 140;
    SetFont(f_title, BLACK);
    int lw = std::min(max_cat_w, StringWidth(cat_label.c_str()));
    DrawTextRect(lbl_x, hdr_y + 4, max_cat_w, 56, cat_label.c_str(), ALIGN_LEFT | VALIGN_MIDDLE | DOTS);

    int caret_x = lbl_x + lw + 20;
    for (int r = 0; r < 8; ++r) {
        DrawLine(caret_x - (8 - r), btn_cy - 3 + r, caret_x + (8 - r), btn_cy - 3 + r, BLACK);
    }
    int next_x = caret_x + 26;
    r_cat_next = {next_x - 6, hdr_y, 52, 64};
    draw_chevron_right(next_x + 18, btn_cy, 10, BLACK);

    r_cat_label_btn = {lbl_x - 4, hdr_y, (caret_x + 14) - (lbl_x - 4), 64};

    DrawLine(mx, 96, W - mx, 96, LGRAY);

    // 4x3 Book Cover Grid — pure covers without titles underneath (Opsi 1, exact 2:3 ratio)
    int cols = 4;
    int gw = 248, gh = 372, row_gap = 38;
    int gx_gap = (W - mx * 2 - cols * gw) / (cols - 1);
    int gx0 = mx, gy0 = 122;
    int total_pages = std::max(1, (total_items + 11) / 12);
    if (gallery_page >= total_pages) gallery_page = total_pages - 1;
    int start = gallery_page * 12;

    if (total_items == 0) {
        SetFont(f_med, MGRAY);
        DrawTextRect(mx, gy0 + 260, W - mx * 2, 64,
                     has_search ? "No books match your search." : "No books in this category.",
                     ALIGN_CENTER | VALIGN_MIDDLE);
    } else {
        for (int i = 0; i < 12; ++i) {
            int col = i % cols, row = i / cols;
            int bx = gx0 + col * (gw + gx_gap);
            int by = gy0 + row * (gh + row_gap);
            r_gal_slots[i] = {bx, by, gw, gh};
            if (start + i < total_items) {
                BookItem &b = all_books[cat_book_indices[start + i]];
                draw_cover(bx, by, gw, gh, b, 2);
            }
        }
    }

    // Minimal pagination bar matching the unified design: < Prev | Page X of Y | Next >
    int py = dock_y - 68;
    r_gal_prev = {mx, py - 6, 170, 56};
    r_gal_next = {W - mx - 170, py - 6, 170, 56};
    int c_prev = (gallery_page > 0) ? BLACK : MGRAY;
    int c_next = (gallery_page + 1 < total_pages) ? BLACK : MGRAY;
    DrawLine(mx, py - 12, W - mx, py - 12, LGRAY);
    SetFont(f_small, c_prev);
    DrawTextRect(mx, py, 160, 44, "<  Prev", ALIGN_LEFT | VALIGN_MIDDLE);
    SetFont(f_small, c_next);
    DrawTextRect(W - mx - 160, py, 160, 44, "Next  >", ALIGN_RIGHT | VALIGN_MIDDLE);

    char pbuf[48];
    std::snprintf(pbuf, sizeof(pbuf), "Page %d of %d", gallery_page + 1, total_pages);
    SetFont(f_small, BLACK);
    DrawTextRect(W / 2 - 140, py, 280, 44, pbuf, ALIGN_CENTER | VALIGN_MIDDLE);

    if (g_sync_state > 0) {
        int pw = std::min(W - 96, 860);
        int ph = (g_sync_state == 1) ? 502 : ((g_sync_state == 2) ? 268 : 304);
        int px = (W - pw) / 2;
        int py = (dock_y - ph) / 2;

        // Uniform minimalist E-Ink modal matching COLLECTIONS popup
        FillArea(px, py, pw, ph, WHITE);
        DrawRect(px, py, pw, ph, BLACK);
        DrawRect(px + 1, py + 1, pw - 2, ph - 2, BLACK);

        SetFont(f_med, BLACK);
        DrawTextRect(px + 38, py + 20, pw - 140, 48, "SYNC & MAINTENANCE", ALIGN_LEFT | VALIGN_MIDDLE);
        DrawLine(px + 38, py + 82, px + pw - 38, py + 82, LGRAY);

        if (g_sync_state == 1) {
            const char *opt_labels[4] = {
                "Sync Metadata (Redis)",
                "Cleanup",
                "Fix Progress Read",
                "Download Missing Covers"
            };
            const char *opt_tags[4] = {"Online", "Local", "Local", "Online"};
            bool opt_vals[4] = {g_sync_opt_redis, g_sync_opt_cleanup, g_sync_opt_progress, g_sync_opt_covers};
            int row_h = 72;
            int ry0 = py + 96;
            for (int i = 0; i < 4; ++i) {
                r_sync_opts[i] = {px + 38, ry0 + i * row_h, pw - 76, row_h};
                if (opt_vals[i]) FillArea(r_sync_opts[i].x, r_sync_opts[i].y + 1, r_sync_opts[i].w, row_h - 2, 0xF5F5F5);
                DrawLine(r_sync_opts[i].x, r_sync_opts[i].y + row_h, r_sync_opts[i].x + r_sync_opts[i].w, r_sync_opts[i].y + row_h, 0xEAEAEA);
                int cb_sz = 32;
                int cb_x = r_sync_opts[i].x + 16;
                int cb_y = r_sync_opts[i].y + (row_h - cb_sz) / 2;
                draw_checkbox(cb_x, cb_y, cb_sz, opt_vals[i]);
                SetFont(f_small, BLACK);
                DrawTextRect(cb_x + cb_sz + 18, r_sync_opts[i].y, r_sync_opts[i].w - cb_sz - 148, row_h,
                             opt_labels[i], ALIGN_LEFT | VALIGN_MIDDLE | DOTS);
                SetFont(f_tiny, MGRAY);
                DrawTextRect(r_sync_opts[i].x + r_sync_opts[i].w - 110, r_sync_opts[i].y, 94, row_h,
                             opt_tags[i], ALIGN_RIGHT | VALIGN_MIDDLE);
            }

            int bw = 160, bh = 58, by = py + ph - 82;
            r_sync_cancel = {px + pw - 38 - bw * 2 - 18, by, bw, bh};
            r_sync_primary = {px + pw - 38 - bw, by, bw, bh};
            FillArea(r_sync_cancel.x, by, bw, bh, WHITE);
            DrawRect(r_sync_cancel.x, by, bw, bh, LGRAY);
            SetFont(f_small, BLACK);
            DrawTextRect(r_sync_cancel.x, by, bw, bh, "Cancel", ALIGN_CENTER | VALIGN_MIDDLE);

            bool any_sel = g_sync_opt_redis || g_sync_opt_cleanup || g_sync_opt_progress || g_sync_opt_covers;
            FillArea(r_sync_primary.x, by, bw, bh, any_sel ? BLACK : LGRAY);
            SetFont(f_small, any_sel ? WHITE : DGRAY);
            DrawTextRect(r_sync_primary.x, by, bw, bh, "Sync", ALIGN_CENTER | VALIGN_MIDDLE);
        } else if (g_sync_state == 2) {
            SetFont(f_small, DGRAY);
            DrawTextRect(px + 44, py + 118, pw - 170, 36, g_sync_step.c_str(), ALIGN_LEFT | VALIGN_MIDDLE | DOTS);
            char ptxt[16];
            std::snprintf(ptxt, sizeof(ptxt), "%d%%", g_sync_pct);
            SetFont(f_small, BLACK);
            DrawTextRect(px + pw - 124, py + 118, 80, 36, ptxt, ALIGN_RIGHT | VALIGN_MIDDLE);

            int bar_x = px + 44, bar_y = py + 178, bar_w = pw - 88, bar_h = 10;
            FillArea(bar_x, bar_y, bar_w, bar_h, 0xE5E5E5);
            if (g_sync_pct > 0) {
                int fw = std::max(10, (bar_w * std::min(100, g_sync_pct)) / 100);
                FillArea(bar_x, bar_y, fw, bar_h, BLACK);
            }
            r_sync_primary = {0, 0, 0, 0};
            r_sync_cancel = {0, 0, 0, 0};
        } else if (g_sync_state == 3) {
            SetFont(f_small, BLACK);
            DrawTextRect(px + 44, py + 112, pw - 88, 38, g_sync_ok ? "Sync complete." : "Sync failed.", ALIGN_LEFT | VALIGN_MIDDLE);
            SetFont(f_tiny, DGRAY);
            DrawTextRect(px + 44, py + 154, pw - 88, 46, g_sync_msg.c_str(), ALIGN_LEFT | DOTS);

            int bw = 160, bh = 58, by = py + ph - 88;
            r_sync_primary = {px + pw - 44 - bw, by, bw, bh};
            r_sync_cancel = {0, 0, 0, 0};
            FillArea(r_sync_primary.x, by, bw, bh, BLACK);
            SetFont(f_small, WHITE);
            DrawTextRect(r_sync_primary.x, by, bw, bh, "OK", ALIGN_CENTER | VALIGN_MIDDLE);
        }
    }

    draw_cover_popups(W, dock_y);

    if (show_cat_picker) {
        int pw = W - 112;
        int ph = std::min(dock_y - 160, 1180);
        int px = (W - pw) / 2;
        int py = (dock_y - ph) / 2;
        r_picker_close = {px + pw - 96, py + 12, 84, 72};

        draw_modal_frame(px, py, pw, ph);

        SetFont(f_title, BLACK);
        DrawTextRect(px + 38, py + 24, pw - 150, 52, "FILTER & BROWSE", ALIGN_LEFT | VALIGN_MIDDLE);
        DrawTextRect(px + pw - 86, py + 20, 56, 56, "X", ALIGN_CENTER | VALIGN_MIDDLE);

        // 2-row Pill Selector:
        // Row 1: All & Status (0) | Favorites (4) | Collections (5)
        // Row 2: Genre (1)        | Series (2)    | Author (3)
        static const int tab_ids[6] = {0, 4, 5, 1, 2, 3};
        static const char *tab_names[6] = {"All & Status", "Favorites", "Collections", "Genre", "Series", "Author"};
        int pill_y0 = py + 104;
        int pill_gap_x = 18;
        int pill_gap_y = 16;
        int pill_h = 56;
        int pill_w = (pw - 76 - pill_gap_x * 2) / 3;
        DrawLine(px + 38, py + 84, px + pw - 38, py + 84, LGRAY);
        for (int s = 0; s < 6; ++s) {
            int row = s / 3;
            int col = s % 3;
            int tx = px + 38 + col * (pill_w + pill_gap_x);
            int ty = pill_y0 + row * (pill_h + pill_gap_y);
            int tid = tab_ids[s];
            r_picker_tabs[tid] = {tx, ty, pill_w, pill_h};
            bool active = (g_picker_tab == tid);
            int rad = pill_h / 2;
            if (active) {
                FillArea(tx + rad, ty, pill_w - rad * 2, pill_h, BLACK);
                DrawCircle(tx + rad, ty + rad, rad, BLACK);
                DrawCircle(tx + pill_w - rad, ty + rad, rad, BLACK);
            } else {
                FillArea(tx, ty, pill_w, pill_h, WHITE);
                DrawRect(tx, ty, pill_w, pill_h, LGRAY);
            }
            SetFont(f_small, active ? WHITE : BLACK);
            DrawTextRect(tx, ty, pill_w, pill_h, tab_names[s], ALIGN_CENTER | VALIGN_MIDDLE);
        }
        int tab_y = pill_y0 + pill_h * 2 + pill_gap_y + 18;
        DrawLine(px + 38, tab_y, px + pw - 38, tab_y, LGRAY);

        const auto &list = (g_picker_tab == 1) ? g_cat_genre
                         : ((g_picker_tab == 2) ? g_cat_series
                         : ((g_picker_tab == 3) ? g_cat_authors
                         : ((g_picker_tab == 4) ? g_cat_favs
                         : ((g_picker_tab == 5) ? g_collections : g_cat_status))));
        int per_page = 10;
        int tp = std::max(1, static_cast<int>((list.size() + per_page - 1) / per_page));
        if (g_picker_page >= tp) g_picker_page = tp - 1;
        int st_idx = g_picker_page * per_page;

        int ry0 = tab_y + 16;
        int ftr_h = 84;
        int rh = (ph - (ry0 - py) - ftr_h) / per_page;
        for (int i = 0; i < per_page; ++i) {
            int ry = ry0 + i * rh;
            r_picker_del[i] = {0, 0, 0, 0};
            if (st_idx + i < static_cast<int>(list.size())) {
                const CatEntry &ce = list[st_idx + i];
                int del_w = (g_picker_tab == 5) ? 74 : 0;
                r_picker_rows[i] = {px + 20, ry, pw - 40 - del_w - (del_w ? 12 : 0), rh};
                bool sel = (ce.key == g_active_cat_key);
                if (sel) FillArea(px + 20, ry + 2, pw - 40 - del_w, rh - 4, 0xF0F0F0);
                SetFont(sel ? f_med : f_small, BLACK);
                int label_h = sel ? 32 : 28;
                DrawTextRect(px + 42, ry + (rh - label_h) / 2, pw - 260 - del_w, label_h + 8,
                             ce.label.c_str(), ALIGN_LEFT | DOTS);
                char cntb[32];
                std::snprintf(cntb, sizeof(cntb), "%d book%s", ce.count, ce.count == 1 ? "" : "s");
                SetFont(f_tiny, MGRAY);
                int cw = StringWidth(cntb);
                DrawTextRect(px + pw - 42 - del_w - (del_w ? 12 : 0) - cw, ry, cw, rh,
                             cntb, ALIGN_RIGHT | VALIGN_MIDDLE);
                if (g_picker_tab == 5) {
                    int btn_h = 44;
                    r_picker_del[i] = {px + pw - 38 - del_w, ry + (rh - btn_h) / 2, del_w, btn_h};
                    DrawRect(r_picker_del[i].x, r_picker_del[i].y, r_picker_del[i].w, r_picker_del[i].h, LGRAY);
                    SetFont(f_small, MGRAY);
                    DrawTextRect(r_picker_del[i].x, r_picker_del[i].y, r_picker_del[i].w, r_picker_del[i].h,
                                 "x", ALIGN_CENTER | VALIGN_MIDDLE);
                }
                if (i < per_page - 1) DrawLine(px + 38, ry + rh, px + pw - 38, ry + rh, 0xEAEAEA);
            } else {
                r_picker_rows[i] = {0, 0, 0, 0};
            }
        }

        // Pagination footer
        int ftr_y = py + ph - ftr_h;
        DrawLine(px + 30, ftr_y, px + pw - 30, ftr_y, LGRAY);
        r_picker_prev = {px + 30, ftr_y + 10, 170, ftr_h - 20};
        r_picker_next = {px + pw - 200, ftr_y + 10, 170, ftr_h - 20};
        int cp = (g_picker_page > 0) ? BLACK : MGRAY;
        int cn = (g_picker_page + 1 < tp) ? BLACK : MGRAY;
        SetFont(f_small, cp);
        DrawTextRect(px + 42, ftr_y + 10, 150, ftr_h - 20, "<  Prev", ALIGN_LEFT | VALIGN_MIDDLE);
        SetFont(f_small, cn);
        DrawTextRect(px + pw - 192, ftr_y + 10, 150, ftr_h - 20, "Next  >", ALIGN_RIGHT | VALIGN_MIDDLE);
        char pb[32];
        std::snprintf(pb, sizeof(pb), "Page %d of %d", g_picker_page + 1, tp);
        SetFont(f_small, BLACK);
        DrawTextRect(px + pw / 2 - 120, ftr_y + 10, 240, ftr_h - 20, pb, ALIGN_CENTER | VALIGN_MIDDLE);
    }

    eink_flush(false);
}

