static void draw_update_modal(int W, int dock_y) {
    // Hybrid design: only Entry (state 1) and Changelog (state 4) use custom E-Ink modals.
    // Checking, Up-to-Date, Download/Install progress, Restart, and Error use native InkView dialogs.
    const int pw = std::min(W - 88, 900);
    const int pad = 38;
    const int inner_w = pw - pad * 2;
    const int row_h = 88;
    const int bw = 176;
    const int bh = 64;
    const int btn_gap = 18;

    int ph = 316;
    if (g_update_state == 1) {
        ph = (g_update_available && g_update_info.valid) ? (186 + row_h * 2 + 34) : (186 + row_h + 34);
    } else if (g_update_state == 4) {
        int cl_lines = std::max(1, g_update_info.changelog_count);
        ph = 340 + cl_lines * 46;
        if (ph > dock_y - 60) ph = dock_y - 60;
    } else {
        return;
    }

    const int px = (W - pw) / 2;
    const int py = (dock_y - ph) / 2;
    const int ix = px + pad;
    const int by = py + ph - 88;

    r_update_box = {px, py, pw, ph};
    r_update_row_check = {0, 0, 0, 0};
    r_update_row_install = {0, 0, 0, 0};
    r_update_btn_left = {0, 0, 0, 0};
    r_update_btn_right = {0, 0, 0, 0};

    draw_modal_frame(px, py, pw, ph);

    const char *title = (g_update_state == 4) ? "UPDATE AVAILABLE" : "APP UPDATE";
    const char *pill_txt = (g_update_state == 4) ? g_update_info.version : MYLIB_VERSION;

    SetFont(f_tiny, DGRAY);
    int pill_w = std::max(104, StringWidth(pill_txt) + 32);
    int pill_h = 40;
    int pill_x = ix + inner_w - pill_w;
    int pill_y = py + 24;
    FillArea(pill_x, pill_y, pill_w, pill_h, BG_SUBTLE);
    DrawRect(pill_x, pill_y, pill_w, pill_h, LGRAY);
    DrawTextRect(pill_x, pill_y, pill_w, pill_h, pill_txt, ALIGN_CENTER | VALIGN_MIDDLE);

    SetFont(f_med, BLACK);
    DrawTextRect(ix, py + 20, inner_w - pill_w - 20, 48, title, ALIGN_LEFT | VALIGN_MIDDLE | DOTS);
    DrawLine(ix, py + 82, ix + inner_w, py + 82, LGRAY);

    auto calc_btn_w = [&](const char *label, int min_w) {
        SetFont(f_small, BLACK);
        return std::max(min_w, StringWidth(label) + 52);
    };
    auto draw_outline_btn = [&](const Rect &r, const char *label) {
        FillArea(r.x, r.y, r.w, r.h, WHITE);
        DrawRect(r.x, r.y, r.w, r.h, LGRAY);
        SetFont(f_small, BLACK);
        DrawTextRect(r.x + 8, r.y, r.w - 16, r.h, label, ALIGN_CENTER | VALIGN_MIDDLE);
    };
    auto draw_solid_btn = [&](const Rect &r, const char *label) {
        FillArea(r.x, r.y, r.w, r.h, BLACK);
        SetFont(f_small, WHITE);
        DrawTextRect(r.x + 8, r.y, r.w - 16, r.h, label, ALIGN_CENTER | VALIGN_MIDDLE);
    };

    if (g_update_state == 1) {
        const int ry0 = py + 96;
        r_update_row_check = {ix, ry0, inner_w, row_h};
        DrawLine(ix, ry0 + row_h, ix + inner_w, ry0 + row_h, DIVIDER_LIGHT);

        char sub[128];
        if (g_update_available && g_update_info.version[0]) {
            std::snprintf(sub, sizeof(sub), "%s available%s",
                          g_update_info.version,
                          g_update_from_cache ? "  •  Cached" : "");
        } else if (g_update_last_checked[0]) {
            std::snprintf(sub, sizeof(sub), "Last checked %s", g_update_last_checked);
        } else {
            std::snprintf(sub, sizeof(sub), "Installed version %s", MYLIB_VERSION);
        }

        const int rbw = calc_btn_w("Check", 176);
        const int rbh = 56;
        const int rbx = ix + inner_w - rbw - 8;
        const int rby = ry0 + (row_h - rbh) / 2;

        SetFont(f_small, BLACK);
        DrawTextRect(ix + 12, ry0 + 12, inner_w - rbw - 40, 34, "Check for Updates", ALIGN_LEFT | VALIGN_MIDDLE | DOTS);
        SetFont(f_tiny, MGRAY);
        DrawTextRect(ix + 12, ry0 + 48, inner_w - rbw - 40, 28, sub, ALIGN_LEFT | VALIGN_MIDDLE | DOTS);

        Rect chk_btn = {rbx, rby, rbw, rbh};
        draw_outline_btn(chk_btn, "Check");

        if (g_update_available && g_update_info.valid) {
            const int ry1 = ry0 + row_h;
            r_update_row_install = {ix, ry1, inner_w, row_h};
            FillArea(ix, ry1 + 1, inner_w, row_h - 2, BG_SUBTLE);
            DrawLine(ix, ry1 + row_h, ix + inner_w, ry1 + row_h, DIVIDER_LIGHT);

            char ready_lbl[96];
            std::snprintf(ready_lbl, sizeof(ready_lbl), "MyLib %s available", g_update_info.version);
            char sz_lbl[96];
            if (g_update_info.size > 0) {
                std::snprintf(sz_lbl, sizeof(sz_lbl), "%lld KB  •  Tap to view changelog", g_update_info.size / 1024);
            } else {
                std::snprintf(sz_lbl, sizeof(sz_lbl), "Tap to view changelog");
            }

            const int ibw = calc_btn_w("Install Update", 240);
            const int ibx = ix + inner_w - ibw - 8;
            const int iby = ry1 + (row_h - rbh) / 2;

            SetFont(f_small, BLACK);
            DrawTextRect(ix + 12, ry1 + 12, inner_w - ibw - 40, 34, ready_lbl, ALIGN_LEFT | VALIGN_MIDDLE | DOTS);
            SetFont(f_tiny, DGRAY);
            DrawTextRect(ix + 12, ry1 + 48, inner_w - ibw - 40, 28, sz_lbl, ALIGN_LEFT | VALIGN_MIDDLE | DOTS);

            Rect inst_btn = {ibx, iby, ibw, rbh};
            draw_solid_btn(inst_btn, "Install Update");
        }

        const int cbw = calc_btn_w("Close", bw);
        r_update_btn_right = {ix + inner_w - cbw, by, cbw, bh};
        draw_outline_btn(r_update_btn_right, "Close");
    } else if (g_update_state == 4) {
        const int box_y = py + 100;
        const int box_h = 68;
        FillArea(ix, box_y, inner_w, box_h, BG_CARD);
        DrawRect(ix, box_y, inner_w, box_h, BORDER_LIGHT);

        char cmp_buf[128];
        std::snprintf(cmp_buf, sizeof(cmp_buf), "%s  ->  %s", MYLIB_VERSION, g_update_info.version);
        SetFont(f_small, BLACK);
        DrawTextRect(ix + 20, box_y, inner_w - 180, box_h, cmp_buf, ALIGN_LEFT | VALIGN_MIDDLE | DOTS);
        if (g_update_info.size > 0) {
            char szb[48];
            std::snprintf(szb, sizeof(szb), "%lld KB", g_update_info.size / 1024);
            SetFont(f_tiny, MGRAY);
            DrawTextRect(ix + inner_w - 160, box_y, 140, box_h, szb, ALIGN_RIGHT | VALIGN_MIDDLE);
        }

        int cl_y = box_y + box_h + 26;
        SetFont(f_label, MGRAY);
        DrawString(ix, cl_y, "WHAT'S NEW");
        cl_y += 38;

        SetFont(f_small, BLACK);
        int max_y = by - 22;
        if (g_update_info.changelog_count > 0) {
            for (int i = 0; i < g_update_info.changelog_count; ++i) {
                int ly = cl_y + i * 44;
                if (ly + 36 > max_y) break;
                DrawCircle(ix + 10, ly + 19, 4, DGRAY);
                DrawTextRect(ix + 26, ly, inner_w - 26, 38, g_update_info.changelog[i],
                             ALIGN_LEFT | VALIGN_MIDDLE | DOTS);
            }
        } else {
            DrawCircle(ix + 10, cl_y + 19, 4, DGRAY);
            DrawTextRect(ix + 26, cl_y, inner_w - 26, 38, "Fix Bugs and improve performance",
                         ALIGN_LEFT | VALIGN_MIDDLE | DOTS);
        }

        const int lw = calc_btn_w("Later", bw);
        const int rw = calc_btn_w("Install", bw);
        r_update_btn_right = {ix + inner_w - rw, by, rw, bh};
        r_update_btn_left  = {r_update_btn_right.x - btn_gap - lw, by, lw, bh};
        draw_outline_btn(r_update_btn_left, "Later");
        draw_solid_btn(r_update_btn_right, "Install");
    }
}
