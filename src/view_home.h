static void draw_sync_options_modal(int W, int dock_y) {
    int pw = std::min(W - 88, 900);
    int row_h = 88;
    int ph = 186 + row_h * 4 + 38;
    int px = (W - pw) / 2;
    int py = (dock_y - ph) / 2;
    r_sync_box = {px, py, pw, ph};

    // Uniform minimalist E-Ink modal matching COLLECTIONS popup
    FillArea(px, py, pw, ph, WHITE);
    DrawRect(px, py, pw, ph, BLACK);
    DrawRect(px + 1, py + 1, pw - 2, ph - 2, BLACK);

    SetFont(f_med, BLACK);
    DrawTextRect(px + 38, py + 20, pw - 140, 48, "SYNC & MAINTENANCE", ALIGN_LEFT | VALIGN_MIDDLE);
    DrawLine(px + 38, py + 82, px + pw - 38, py + 82, LGRAY);

    const char *opt_labels[4] = {
        "Sync Metadata (Redis)",
        "Cleanup",
        "Fix Progress Read",
        "Download Missing Covers"
    };
    const char *opt_tags[4] = {"Online", "Local", "Local", "Online"};
    bool opt_vals[4] = {g_sync_opt_redis, g_sync_opt_cleanup, g_sync_opt_progress, g_sync_opt_covers};
    int ry0 = py + 96;
    for (int i = 0; i < 4; ++i) {
        r_sync_opts[i] = {px + 38, ry0 + i * row_h, pw - 76, row_h};
        if (opt_vals[i]) FillArea(r_sync_opts[i].x, r_sync_opts[i].y + 1, r_sync_opts[i].w, row_h - 2, 0xF5F5F5);
        DrawLine(r_sync_opts[i].x, r_sync_opts[i].y + row_h, r_sync_opts[i].x + r_sync_opts[i].w, r_sync_opts[i].y + row_h, 0xEAEAEA);
        int cb_sz = 44;
        int cb_x = r_sync_opts[i].x + 16;
        int cb_y = r_sync_opts[i].y + (row_h - cb_sz) / 2;
        draw_checkbox(cb_x, cb_y, cb_sz, opt_vals[i]);
        SetFont(f_small, BLACK);
        DrawTextRect(cb_x + cb_sz + 22, r_sync_opts[i].y, r_sync_opts[i].w - cb_sz - 170, row_h,
                     opt_labels[i], ALIGN_LEFT | VALIGN_MIDDLE | DOTS);
        SetFont(f_tiny, MGRAY);
        DrawTextRect(r_sync_opts[i].x + r_sync_opts[i].w - 130, r_sync_opts[i].y, 114, row_h,
                     opt_tags[i], ALIGN_RIGHT | VALIGN_MIDDLE);
    }

    int bw = 176, bh = 64, by = py + ph - 88;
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
}

static void draw_menu_check(int x, int cy, int color) {
    // Crisp vector checkmark (never uses missing Unicode glyph)
    DrawLine(x, cy, x + 6, cy + 6, color);
    DrawLine(x, cy + 1, x + 6, cy + 7, color);
    DrawLine(x + 6, cy + 6, x + 17, cy - 6, color);
    DrawLine(x + 6, cy + 7, x + 17, cy - 5, color);
}

static void draw_filter_dropdown(int W, int dock_y) {
    int mx = 56;
    int px = mx;
    int py = 104;
    int pw = std::min(W - mx * 2, 540);
    int hdr_h = 56;
    int row_h = 72;
    int sep_h = 12;
    int st_count = std::min(static_cast<int>(g_cat_status.size()), 8);
    int total_rows = st_count + 5; // Favorites, Collections, Genre, Series, Author
    int ph = hdr_h + total_rows * row_h + sep_h * 2 + 12;
    if (py + ph > dock_y - 20) {
        row_h = std::max(54, (dock_y - py - 20 - hdr_h - sep_h * 2 - 12) / total_rows);
        ph = hdr_h + total_rows * row_h + sep_h * 2 + 12;
    }
    r_fmenu_box = {px, py, pw, ph};
    g_fmenu_count = 0;

    // Subtle E-Ink drop shadow + crisp white card with black border
    FillArea(px + 4, py + 4, pw, ph, 0xCCCCCC);
    FillArea(px, py, pw, ph, WHITE);
    DrawRect(px, py, pw, ph, BLACK);
    DrawRect(px + 1, py + 1, pw - 2, ph - 2, BLACK);

    SetFont(f_label, MGRAY);
    DrawTextRect(px + 28, py + 10, pw - 56, hdr_h - 10, "FILTER & BROWSE", ALIGN_LEFT | VALIGN_MIDDLE);

    int cy = py + hdr_h;
    auto add_row = [&](const char *label, int count, bool active, bool has_arrow, int action_id) {
        if (g_fmenu_count >= 16) return;
        Rect rr = {px + 2, cy, pw - 4, row_h};
        r_fmenu_rows[g_fmenu_count] = rr;
        g_fmenu_ids[g_fmenu_count] = action_id;
        g_fmenu_count++;

        if (active) {
            FillArea(rr.x, rr.y, rr.w, rr.h, 0xEFEFEF);
        }
        int right_x = px + pw - 26;
        if (has_arrow) {
            draw_chevron_right(right_x - 8, cy + row_h / 2, 8, DGRAY);
            right_x -= 30;
        }
        char cntb[24];
        std::snprintf(cntb, sizeof(cntb), "%d", count);
        SetFont(f_tiny, MGRAY);
        int cw = StringWidth(cntb);
        DrawTextRect(right_x - cw, cy, cw, row_h, cntb, ALIGN_RIGHT | VALIGN_MIDDLE);

        SetFont(active ? f_small : f_small, BLACK);
        int max_lw = (right_x - cw - 20) - (px + 28) - (active ? 28 : 0);
        if (max_lw < 80) max_lw = 80;
        int lw = std::min(max_lw, StringWidth(label));
        DrawTextRect(px + 28, cy, max_lw, row_h, label, ALIGN_LEFT | VALIGN_MIDDLE | DOTS);
        if (active) {
            draw_menu_check(px + 28 + lw + 12, cy + row_h / 2, BLACK);
        }
        cy += row_h;
    };

    for (int i = 0; i < st_count; ++i) {
        const CatEntry &ce = g_cat_status[i];
        add_row(ce.label.c_str(), ce.count, ce.key == g_active_cat_key, false, 100 + i);
    }

    DrawLine(px + 24, cy + sep_h / 2, px + pw - 24, cy + sep_h / 2, 0xDCDCDC);
    cy += sep_h;

    int fav_cnt = g_cat_favs.empty() ? 0 : g_cat_favs[0].count;
    add_row("Favorites", fav_cnt, g_active_cat_key == "FAVORITE", false, 200);
    add_row("Collections", static_cast<int>(g_collections.size()),
            g_active_cat_key.rfind("COLLECTION: ", 0) == 0, true, 201);

    DrawLine(px + 24, cy + sep_h / 2, px + pw - 24, cy + sep_h / 2, 0xDCDCDC);
    cy += sep_h;

    add_row("Genre", static_cast<int>(g_cat_genre.size()), false, true, 202);
    add_row("Series", static_cast<int>(g_cat_series.size()), false, true, 203);
    add_row("Author", static_cast<int>(g_cat_authors.size()), false, true, 204);
}

static void draw_category_list_view(int W, int dock_y) {
    int mx = 56;
    const auto &list = get_cat_list_by_kind(g_list_kind);
    const char *title = (g_list_kind == 1) ? "GENRES"
                      : (g_list_kind == 2) ? "SERIES"
                      : (g_list_kind == 3) ? "AUTHORS"
                      : "COLLECTIONS";

    r_view_close = {24, 8, 180, 82};
    draw_chevron_left(64, 49, 13, BLACK);
    SetFont(f_title, BLACK);
    DrawTextRect(112, 16, W - 224, 66, title, ALIGN_CENTER | VALIGN_MIDDLE);
    DrawLine(0, 96, W, 96, DGRAY);

    const int per_page = 12;
    int total_items = static_cast<int>(list.size());
    int total_pages = std::max(1, (total_items + per_page - 1) / per_page);
    if (g_catlist_page >= total_pages) g_catlist_page = total_pages - 1;
    if (g_catlist_page < 0) g_catlist_page = 0;

    int ftr_h = 84;
    int list_top = 98;
    int list_h = std::max(200, dock_y - list_top - ftr_h);
    int row_h = list_h / per_page;
    int start = g_catlist_page * per_page;

    for (int i = 0; i < per_page; ++i) {
        int ry = list_top + i * row_h;
        if (start + i < total_items) {
            const CatEntry &ce = list[start + i];
            r_catlist_rows[i] = {0, ry, W - 20, row_h};
            bool sel = (ce.key == g_active_cat_key);
            if (sel) {
                FillArea(0, ry + 1, W - 18, row_h - 2, 0xEAEAEA);
            }
            DrawLine(mx, ry + row_h - 1, W - mx, ry + row_h - 1, 0xDCDCDC);

            char cntb[32];
            std::snprintf(cntb, sizeof(cntb), "%d book%s", ce.count, ce.count == 1 ? "" : "s");
            SetFont(f_tiny, MGRAY);
            int cw = StringWidth(cntb);
            int right_x = W - mx;
            draw_chevron_right(right_x - 8, ry + row_h / 2, 9, MGRAY);
            DrawTextRect(right_x - 36 - cw, ry, cw, row_h, cntb, ALIGN_RIGHT | VALIGN_MIDDLE);

            SetFont(sel ? f_med : f_small, BLACK);
            DrawTextRect(mx, ry, (right_x - 56 - cw) - mx, row_h,
                         ce.label.c_str(), ALIGN_LEFT | VALIGN_MIDDLE | DOTS);
        } else {
            r_catlist_rows[i] = {0, 0, 0, 0};
        }
    }

    // Minimalist vertical scrollbar when multiple pages exist
    if (total_pages > 1) {
        int sb_x = W - 14;
        int sb_y = list_top + 12;
        int sb_h = list_h - 24;
        fill_round_rect(sb_x, sb_y, 6, sb_h, 3, 0xE2E2E2);
        int th_h = std::max(60, sb_h / total_pages);
        int th_y = sb_y + ((sb_h - th_h) * g_catlist_page) / (total_pages - 1);
        fill_round_rect(sb_x, th_y, 6, th_h, 3, DGRAY);
    }

    // Pagination footer
    int py = dock_y - ftr_h;
    r_gal_prev = {mx - 16, py + 8, 190, ftr_h - 16};
    r_gal_next = {W - mx - 174, py + 8, 190, ftr_h - 16};
    DrawLine(0, py, W, py, LGRAY);
    SetFont(f_small, (g_catlist_page > 0) ? BLACK : MGRAY);
    DrawTextRect(mx, py, 160, ftr_h, "<  Prev", ALIGN_LEFT | VALIGN_MIDDLE);
    SetFont(f_small, (g_catlist_page + 1 < total_pages) ? BLACK : MGRAY);
    DrawTextRect(W - mx - 160, py, 160, ftr_h, "Next  >", ALIGN_RIGHT | VALIGN_MIDDLE);
    char pbuf[48];
    std::snprintf(pbuf, sizeof(pbuf), "Page %d of %d", g_catlist_page + 1, total_pages);
    SetFont(f_small, BLACK);
    DrawTextRect(W / 2 - 140, py, 280, ftr_h, pbuf, ALIGN_CENTER | VALIGN_MIDDLE);
}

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

    if (g_list_kind != 0) {
        draw_category_list_view(W, dock_y);
        eink_flush(false);
        return;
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
    int hdr_y = 14;
    int btn_r = 36;
    int btn_gap = 22;
    int btn_cy = hdr_y + btn_r + 2;
    int sync_cx = W - mx - btn_r;
    int stats_cx = sync_cx - btn_r * 2 - btn_gap;
    int search_cx = stats_cx - btn_r * 2 - btn_gap;
    int hit_pad = 10;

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
    int pill_w = StringWidth(cbuf) + 34;
    int pill_h = 46;
    int pill_x = search_cx - btn_r - 22 - pill_w;
    int pill_y = btn_cy - pill_h / 2;
    FillArea(pill_x, pill_y, pill_w, pill_h, 0xF5F5F5);
    DrawRect(pill_x, pill_y, pill_w, pill_h, LGRAY);
    DrawTextRect(pill_x, pill_y, pill_w, pill_h, cbuf, ALIGN_CENTER | VALIGN_MIDDLE);

    // Left: <  ALL BOOKS ▾  >  (fixed large bold font, truncate with "..." instead of shrinking)
    int left_prev_x = mx - 12;
    r_cat_prev = {left_prev_x, hdr_y, 56, 74};
    draw_chevron_left(left_prev_x + 22, btn_cy, 10, BLACK);

    std::string cat_label = has_search
        ? ("SEARCH: " + upper_str(g_search_query))
        : upper_str(g_active_cat_label.empty() ? "ALL BOOKS" : g_active_cat_label);
    int lbl_x = mx + 46;
    int max_left_x = pill_x - 24;
    int max_cat_w = max_left_x - lbl_x - 36 - 48;
    if (max_cat_w < 140) max_cat_w = 140;
    SetFont(f_title, BLACK);
    int lw = std::min(max_cat_w, StringWidth(cat_label.c_str()));
    DrawTextRect(lbl_x, btn_cy - 28, max_cat_w, 56, cat_label.c_str(), ALIGN_LEFT | VALIGN_MIDDLE | DOTS);

    int caret_x = lbl_x + lw + 20;
    for (int r = 0; r < 8; ++r) {
        DrawLine(caret_x - (8 - r), btn_cy - 3 + r, caret_x + (8 - r), btn_cy - 3 + r, BLACK);
    }
    int next_x = caret_x + 26;
    r_cat_next = {next_x - 6, hdr_y, 56, 74};
    draw_chevron_right(next_x + 18, btn_cy, 10, BLACK);

    r_cat_label_btn = {lbl_x - 4, hdr_y, (caret_x + 14) - (lbl_x - 4), 74};

    DrawLine(mx, 102, W - mx, 102, LGRAY);

    // 4x3 Book Cover Grid — pure covers without titles underneath (Opsi 1, exact 2:3 ratio)
    int cols = 4;
    int gw = 248, gh = 372, row_gap = 38;
    int gx_gap = (W - mx * 2 - cols * gw) / (cols - 1);
    int gx0 = mx, gy0 = 124;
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

    if (show_filter_menu) {
        draw_filter_dropdown(W, dock_y);
    }

    if (g_sync_state == 1) {
        draw_sync_options_modal(W, dock_y);
    }

    draw_cover_popups(W, dock_y);

    eink_flush(false);
}

