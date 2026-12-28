static void draw_sync_options_modal(int W, int dock_y) {
    int pw = std::min(W - 88, 900);
    int row_h = 88;
    int ph = 186 + row_h * 3 + 38;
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

    const char *opt_labels[3] = {
        "Sync Metadata (Redis)",
        "Cleanup",
        "Download Missing Covers"
    };
    const char *opt_tags[3] = {"Online", "Local", "Online"};
    bool opt_vals[3] = {g_sync_opt_redis, g_sync_opt_cleanup, g_sync_opt_covers};
    int ry0 = py + 96;
    for (int i = 0; i < 3; ++i) {
        r_sync_opts[i] = {px + 38, ry0 + i * row_h, pw - 76, row_h};
        if (opt_vals[i]) FillArea(r_sync_opts[i].x, r_sync_opts[i].y + 1, r_sync_opts[i].w, row_h - 2, BG_SUBTLE);
        DrawLine(r_sync_opts[i].x, r_sync_opts[i].y + row_h, r_sync_opts[i].x + r_sync_opts[i].w, r_sync_opts[i].y + row_h, DIVIDER_LIGHT);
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

    bool any_sel = g_sync_opt_redis || g_sync_opt_cleanup || g_sync_opt_covers;
    FillArea(r_sync_primary.x, by, bw, bh, any_sel ? BLACK : LGRAY);
    SetFont(f_small, any_sel ? WHITE : DGRAY);
    DrawTextRect(r_sync_primary.x, by, bw, bh, "Sync", ALIGN_CENTER | VALIGN_MIDDLE);
}

static int get_cat_count_by_key(const std::string &key) {
    for (const auto &ce : g_cat_status) {
        if (ce.key == key) return ce.count;
    }
    for (const auto &ce : g_cat_favs) {
        if (ce.key == key) return ce.count;
    }
    if (key == "ALL BOOKS") return static_cast<int>(all_books.size());
    return 0;
}

static void draw_fhub_sort_row(int W, int sort_lbl_y) {
    int mx = 56;
    int cw = W - mx * 2;
    static const char *kSortLabels[4] = {"Last Read", "Added", "Title A-Z", "Author"};
    int chip_y = sort_lbl_y + 42;
    int chip_h = 66;
    int gap = 16;
    int chip_w = (cw - gap * 3) / 4;

    FillArea(mx - 4, sort_lbl_y, cw + 8, chip_h + 52, WHITE);
    SetFont(f_label, MGRAY);
    DrawString(mx, sort_lbl_y, "SORT BY");

    for (int i = 0; i < 4; ++i) {
        int cx = mx + i * (chip_w + gap);
        r_fhub_sort[i] = {cx, chip_y, chip_w, chip_h};
        bool active = (g_sort_mode == i);
        if (active) {
            fill_round_rect(cx, chip_y, chip_w, chip_h, chip_h / 2, BLACK);
            SetFont(f_small, WHITE);
        } else {
            fill_round_rect(cx, chip_y, chip_w, chip_h, chip_h / 2, LGRAY);
            fill_round_rect(cx + 2, chip_y + 2, chip_w - 4, chip_h - 4, chip_h / 2 - 2, WHITE);
            SetFont(f_small, BLACK);
        }
        DrawTextRect(cx, chip_y, chip_w, chip_h, kSortLabels[i], ALIGN_CENTER | VALIGN_MIDDLE);
    }
}

static void draw_filter_hub_view(int W, int dock_y) {
    int mx = 56;
    int cw = W - mx * 2;
    int y = 40;

    // Editorial header matching OVERVIEW / STREAK / BOOKS FINISHED
    int btn_r = 36;
    int close_cx = W - mx - btn_r;
    int close_cy = y + 32;
    r_fhub_close = {close_cx - btn_r - 10, close_cy - btn_r - 10, (btn_r + 10) * 2, (btn_r + 10) * 2};
    draw_circle_icon_btn(close_cx, close_cy, btn_r, 4, false);

    char sub[64];
    std::snprintf(sub, sizeof(sub), "%zu book%s in library",
                  all_books.size(), all_books.size() == 1 ? "" : "s");
    SetFont(f_title, BLACK);
    DrawString(mx, y, "FILTER & BROWSE");
    SetFont(f_small, MGRAY);
    DrawString(mx, y + 60, sub);
    DrawLine(mx, y + 112, W - mx, y + 112, BLACK);

    // Search bar
    int sy = y + 140;
    int sh = 80;
    r_fhub_search = {mx, sy, cw, sh};
    bool has_search = (g_search_query[0] != '\0');
    fill_round_rect(mx, sy, cw, sh, 12, has_search ? BLACK : LGRAY);
    fill_round_rect(mx + 2, sy + 2, cw - 4, sh - 4, 10, BG_CARD);

    // Minimalist magnifying glass icon
    int gx = mx + 36, gy = sy + sh / 2 - 2;
    DrawCircle(gx, gy, 11, DGRAY);
    DrawCircle(gx, gy, 8, BG_CARD);
    DrawLine(gx + 8, gy + 8, gx + 16, gy + 16, DGRAY);
    DrawLine(gx + 9, gy + 8, gx + 17, gy + 16, DGRAY);

    if (has_search) {
        r_fhub_search_clear = {mx + cw - 88, sy, 88, sh};
        SetFont(f_small, BLACK);
        DrawTextRect(mx + 68, sy, cw - 160, sh, g_search_query, ALIGN_LEFT | VALIGN_MIDDLE | DOTS);
        SetFont(f_med, DGRAY);
        DrawTextRect(r_fhub_search_clear.x, sy, r_fhub_search_clear.w, sh, "x", ALIGN_CENTER | VALIGN_MIDDLE);
    } else {
        r_fhub_search_clear = {0, 0, 0, 0};
        SetFont(f_small, MGRAY);
        DrawTextRect(mx + 68, sy, cw - 92, sh, "Search title or author...", ALIGN_LEFT | VALIGN_MIDDLE | DOTS);
    }

    // STATUS — 4x2 KPI cards (solid black when active)
    int st_lbl_y = sy + sh + 44;
    SetFont(f_label, MGRAY);
    DrawString(mx, st_lbl_y, "STATUS");

    static const char *kKeys[8] = {
        "ALL BOOKS", "READING", "COMPLETED", "FINISHED",
        "RECENTLY READ", "RECENTLY ADDED", "UNREAD", "FAVORITE"
    };
    static const char *kLabels[8] = {
        "All Books", "Reading", "Completed", "Finished",
        "Recent", "Added", "Unread", "Favorites"
    };
    int gap = 18;
    int card_w = (cw - gap * 3) / 4;
    int card_h = 156;
    int grid_y = st_lbl_y + 44;

    for (int i = 0; i < 8; ++i) {
        int col = i % 4, row = i / 4;
        int cx = mx + col * (card_w + gap);
        int cy = grid_y + row * (card_h + gap);
        r_fhub_status[i] = {cx, cy, card_w, card_h};
        bool active = (g_active_cat_key == kKeys[i]);
        int cnt = get_cat_count_by_key(kKeys[i]);
        char cbuf[24];
        std::snprintf(cbuf, sizeof(cbuf), "%d", cnt);

        if (active) {
            fill_round_rect(cx, cy, card_w, card_h, 14, BLACK);
            SetFont(f_hdr, WHITE);
            DrawTextRect(cx + 22, cy + 28, card_w - 44, 56, cbuf, ALIGN_LEFT | VALIGN_MIDDLE);
            SetFont(f_small, WHITE);
            DrawTextRect(cx + 22, cy + 92, card_w - 44, 40, kLabels[i], ALIGN_LEFT | VALIGN_MIDDLE | DOTS);
        } else {
            fill_round_rect(cx, cy, card_w, card_h, 14, BORDER_CARD);
            fill_round_rect(cx + 2, cy + 2, card_w - 4, card_h - 4, 12, BG_CARD);
            SetFont(f_hdr, BLACK);
            DrawTextRect(cx + 22, cy + 28, card_w - 44, 56, cbuf, ALIGN_LEFT | VALIGN_MIDDLE);
            SetFont(f_small, DGRAY);
            DrawTextRect(cx + 22, cy + 92, card_w - 44, 40, kLabels[i], ALIGN_LEFT | VALIGN_MIDDLE | DOTS);
        }
    }

    // LIBRARY — 4 tall bordered rows
    int lib_lbl_y = grid_y + card_h * 2 + gap + 50;
    SetFont(f_label, MGRAY);
    DrawString(mx, lib_lbl_y, "LIBRARY");

    static const char *kLibTitles[4] = {"Collections", "Genre", "Series", "Author"};
    static const char *kLibSubs[4] = {
        "Custom book shelves",
        "Browse by category",
        "Multi-volume sets",
        "Browse by writer"
    };
    const int lib_counts[4] = {
        static_cast<int>(g_collections.size()),
        static_cast<int>(g_cat_genre.size()),
        static_cast<int>(g_cat_series.size()),
        static_cast<int>(g_cat_authors.size())
    };
    const int lib_kinds[4] = {5, 1, 2, 3};

    int box_y = lib_lbl_y + 44;
    int row_h = 108;
    int box_h = row_h * 4;
    FillArea(mx, box_y, cw, box_h, WHITE);
    DrawRect(mx, box_y, cw, box_h, LGRAY);

    for (int i = 0; i < 4; ++i) {
        int ry = box_y + i * row_h;
        r_fhub_lib[i] = {mx, ry, cw, row_h};
        if (i > 0) DrawLine(mx + 28, ry, mx + cw - 28, ry, DIVIDER_SOFT);
        bool is_genre_cur = false;
        if (lib_kinds[i] == 1) {
            for (const auto &ge : g_cat_genre) {
                if (ge.key == g_active_cat_key) { is_genre_cur = true; break; }
            }
        }
        bool is_cur = (lib_kinds[i] == 5 && g_active_cat_key.rfind("COLLECTION: ", 0) == 0) ||
                      is_genre_cur ||
                      (lib_kinds[i] == 2 && g_active_cat_key.rfind("SERIES: ", 0) == 0) ||
                      (lib_kinds[i] == 3 && g_active_cat_key.rfind("AUTHOR: ", 0) == 0);
        if (is_cur) FillArea(mx + 1, ry + 1, cw - 2, row_h - 2, BG_ACTIVE);

        char cbuf[24];
        std::snprintf(cbuf, sizeof(cbuf), "%d", lib_counts[i]);
        SetFont(f_small, MGRAY);
        int cw_txt = StringWidth(cbuf);
        draw_chevron_right(mx + cw - 34, ry + row_h / 2, 10, DGRAY);
        DrawTextRect(mx + cw - 62 - cw_txt, ry, cw_txt, row_h, cbuf, ALIGN_RIGHT | VALIGN_MIDDLE);

        SetFont(f_med, BLACK);
        DrawTextRect(mx + 32, ry + 16, cw - 160 - cw_txt, 42, kLibTitles[i], ALIGN_LEFT | VALIGN_MIDDLE);
        SetFont(f_tiny, MGRAY);
        DrawTextRect(mx + 32, ry + 58, cw - 160 - cw_txt, 34, kLibSubs[i], ALIGN_LEFT | VALIGN_MIDDLE | DOTS);
    }

    // SORT BY row (anchored comfortably above bottom edge)
    int sort_lbl_y = std::min(dock_y - 128, box_y + box_h + 52);
    g_fhub_sort_lbl_y = sort_lbl_y;
    draw_fhub_sort_row(W, sort_lbl_y);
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
                FillArea(0, ry + 1, W - 18, row_h - 2, DIVIDER_LIGHT);
            }
            DrawLine(mx, ry + row_h - 1, W - mx, ry + row_h - 1, LGRAY);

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
        fill_round_rect(sb_x, sb_y, 6, sb_h, 3, BORDER_LIGHT);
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

static void draw_home_quote_section(int W, int q_top, int q_h) {
    int mx = 56;
    r_quote_box = {mx, q_top, W - mx * 2, q_h};
    FillArea(mx, q_top, W - mx * 2, q_h, WHITE);
    const BookQuote &q = kBookQuotes[g_quote_idx % kNumQuotes];
    std::string qt = std::string("\"") + q.text + "\"";
    std::string qa = std::string("— ") + q.author;
    int inner_h = 40 + 8 + 32;
    int y0 = q_top + std::max(0, (q_h - inner_h) / 2);
    SetFont(f_small, BLACK);
    DrawTextRect(mx + 24, y0, W - mx * 2 - 48, 40, qt.c_str(), ALIGN_CENTER | VALIGN_MIDDLE | DOTS);
    SetFont(f_tiny, MGRAY);
    DrawTextRect(mx + 24, y0 + 48, W - mx * 2 - 48, 32, qa.c_str(), ALIGN_CENTER | VALIGN_MIDDLE | DOTS);
}

static void draw_ui() {
    ClearScreen();
    int W = ScreenWidth();
    int H = ScreenHeight();
    if (W <= 0 || W > 2000) W = 1264;
    if (H <= 0 || H > 2000) H = 1680;
    if (g_dark_mode) FillArea(0, 0, W, H, WHITE);

    // Native PocketBook top panel (exact match to bookshelf.app: DrawPanel(0, 0, 0, -1))
    DrawPanel(nullptr, nullptr, nullptr, -1);
    int PH = PanelHeight();
    if (PH < 60 || PH > 140) PH = 96;
    int UH = H - PH;

    // Full-screen usable area (bottom dock removed)
    int dock_h = 0;
    int dock_y = UH - 16;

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

    if (g_list_kind != 0) {
        draw_category_list_view(W, dock_y);
        eink_flush(false);
        return;
    }

    if (show_filter_menu) {
        draw_filter_hub_view(W, dock_y);
        eink_flush(false);
        return;
    }

    // NEW HOME (g_page == 0): 4x3 Book Grid with fixed-size category title + grouped count pill & 4 circular icon buttons
    int mx = 56;
    int hdr_y = 14;
    int btn_r = 36;
    int btn_gap = 22;
    int btn_cy = hdr_y + btn_r + 2;
    int update_cx = W - mx - btn_r;
    int sync_cx   = update_cx - btn_r * 2 - btn_gap;
    int stats_cx  = sync_cx - btn_r * 2 - btn_gap;
    int search_cx = stats_cx - btn_r * 2 - btn_gap;
    int hit_pad = 10;

    r_update_btn  = {update_cx - btn_r - hit_pad, btn_cy - btn_r - hit_pad, (btn_r + hit_pad) * 2, (btn_r + hit_pad) * 2};
    r_books_badge = {sync_cx - btn_r - hit_pad, btn_cy - btn_r - hit_pad, (btn_r + hit_pad) * 2, (btn_r + hit_pad) * 2};
    r_stats_btn   = {stats_cx - btn_r - hit_pad, btn_cy - btn_r - hit_pad, (btn_r + hit_pad) * 2, (btn_r + hit_pad) * 2};
    r_search_btn  = {search_cx - btn_r - hit_pad, btn_cy - btn_r - hit_pad, (btn_r + hit_pad) * 2, (btn_r + hit_pad) * 2};

    bool has_search = (g_search_query[0] != '\0');
    draw_circle_icon_btn(search_cx, btn_cy, btn_r, 0, has_search);
    draw_circle_icon_btn(stats_cx, btn_cy, btn_r, 1, false);
    draw_circle_icon_btn(sync_cx, btn_cy, btn_r, 2, false);
    draw_circle_icon_btn(update_cx, btn_cy, btn_r, 7, g_update_state != 0);
    if (g_update_available) {
        int dx = update_cx + btn_r - 8;
        int dy = btn_cy - btn_r + 8;
        DrawCircle(dx, dy, 12, WHITE);
        DrawCircle(dx, dy, 9, BLACK);
    }

    // Count pill grouped directly beside the 3 circular icon buttons (matching Year page pill)
    int total_items = static_cast<int>(cat_book_indices.size());
    char cbuf[32];
    std::snprintf(cbuf, sizeof(cbuf), "%d book%s", total_items, total_items == 1 ? "" : "s");
    SetFont(f_tiny, DGRAY);
    int pill_w = StringWidth(cbuf) + 34;
    int pill_h = 46;
    int pill_x = search_cx - btn_r - 22 - pill_w;
    int pill_y = btn_cy - pill_h / 2;
    FillArea(pill_x, pill_y, pill_w, pill_h, BG_SUBTLE);
    DrawRect(pill_x, pill_y, pill_w, pill_h, LGRAY);
    DrawTextRect(pill_x, pill_y, pill_w, pill_h, cbuf, ALIGN_CENTER | VALIGN_MIDDLE);

    // Left: ALL BOOKS ▾  (fixed large bold font, truncate with "..." instead of shrinking)
    std::string cat_label = has_search
        ? ("SEARCH: " + upper_str(g_search_query))
        : upper_str(g_active_cat_label.empty() ? "ALL BOOKS" : g_active_cat_label);
    int lbl_x = mx;
    int max_left_x = pill_x - 24;
    int max_cat_w = max_left_x - lbl_x - 36;
    if (max_cat_w < 140) max_cat_w = 140;
    SetFont(f_title, BLACK);
    int lw = std::min(max_cat_w, StringWidth(cat_label.c_str()));
    DrawTextRect(lbl_x, btn_cy - 28, max_cat_w, 56, cat_label.c_str(), ALIGN_LEFT | VALIGN_MIDDLE | DOTS);

    int caret_x = lbl_x + lw + 20;
    for (int r = 0; r < 8; ++r) {
        DrawLine(caret_x - (8 - r), btn_cy - 3 + r, caret_x + (8 - r), btn_cy - 3 + r, BLACK);
    }

    r_cat_label_btn = {lbl_x - 4, hdr_y, (caret_x + 20) - (lbl_x - 4), 74};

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
    int grid_bot = gy0 + 3 * gh + 2 * row_gap;
    int pag_line_y = py - 12;
    int q_gap = pag_line_y - grid_bot;
    if (q_gap >= 96) {
        int q_h = std::min(108, std::max(84, q_gap - 24));
        int q_top = grid_bot + (q_gap - q_h) / 2;
        draw_home_quote_section(W, q_top, q_h);
    } else {
        r_quote_box = {0, 0, 0, 0};
    }

    r_gal_prev = {mx, py - 6, 170, 56};
    r_gal_next = {W - mx - 170, py - 6, 170, 56};
    int c_prev = (gallery_page > 0) ? BLACK : MGRAY;
    int c_next = (gallery_page + 1 < total_pages) ? BLACK : MGRAY;
    DrawLine(mx, pag_line_y, W - mx, pag_line_y, LGRAY);
    SetFont(f_small, c_prev);
    DrawTextRect(mx, py, 160, 44, "<  Prev", ALIGN_LEFT | VALIGN_MIDDLE);
    SetFont(f_small, c_next);
    DrawTextRect(W - mx - 160, py, 160, 44, "Next  >", ALIGN_RIGHT | VALIGN_MIDDLE);

    char pbuf[48];
    std::snprintf(pbuf, sizeof(pbuf), "Page %d of %d", gallery_page + 1, total_pages);
    SetFont(f_small, BLACK);
    DrawTextRect(W / 2 - 140, py, 280, 44, pbuf, ALIGN_CENTER | VALIGN_MIDDLE);

    if (g_sync_state == 1) {
        draw_sync_options_modal(W, dock_y);
    } else if (g_update_state != 0) {
        draw_update_modal(W, dock_y);
    }

    draw_cover_popups(W, dock_y);

    eink_flush(false);
}

