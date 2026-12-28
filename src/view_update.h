static void draw_update_modal(int W, int dock_y) {
    int pw = std::min(W - 88, 900);
    int ph = 340;
    if (g_update_state == 1) {
        ph = g_update_available ? 430 : 320;
    } else if (g_update_state == 4) {
        int cl_lines = std::max(1, g_update_info.changelog_count);
        ph = 370 + cl_lines * 42;
    } else if (g_update_state == 5) {
        ph = 360;
    } else if (g_update_state == 6 || g_update_state == 7) {
        ph = 360;
    }
    int px = (W - pw) / 2;
    int py = (dock_y - ph) / 2;
    r_update_box = {px, py, pw, ph};
    r_update_btn_left = {0, 0, 0, 0};
    r_update_btn_right = {0, 0, 0, 0};
    r_update_row_check = {0, 0, 0, 0};
    r_update_row_install = {0, 0, 0, 0};

    draw_modal_frame(px, py, pw, ph);

    const char *title = "APP UPDATE";
    const char *badge = MYLIB_VERSION;
    if (g_update_state == 3) badge = "LATEST";
    else if (g_update_state == 4) { title = "UPDATE AVAILABLE"; badge = g_update_info.version; }
    else if (g_update_state == 5) { title = (g_update_phase == 0) ? "DOWNLOADING UPDATE" : "INSTALLING UPDATE"; badge = g_update_info.version; }
    else if (g_update_state == 6) { title = "UPDATE INSTALLED"; badge = g_update_info.version; }
    else if (g_update_state == 7) { title = "UPDATE FAILED"; badge = "ERROR"; }

    SetFont(f_med, BLACK);
    DrawTextRect(px + 38, py + 20, pw - 240, 48, title, ALIGN_LEFT | VALIGN_MIDDLE);
    SetFont(f_tiny, DGRAY);
    DrawTextRect(px + pw - 220, py + 20, 182, 48, badge, ALIGN_RIGHT | VALIGN_MIDDLE);
    DrawLine(px + 38, py + 82, px + pw - 38, py + 82, LGRAY);

    int bw = 200, bh = 64, by = py + ph - 88;
    int inner_x = px + 38;
    int inner_w = pw - 76;

    if (g_update_state == 1) {
        // Entry modal: Check row + optional Install Update row when update found (live or cached)
        int row_h = 104;
        int ry0 = py + 98;
        r_update_row_check = {inner_x, ry0, inner_w, row_h};
        DrawLine(inner_x, ry0 + row_h, inner_x + inner_w, ry0 + row_h, DIVIDER_LIGHT);

        SetFont(f_small, BLACK);
        DrawTextRect(inner_x + 8, ry0 + 14, inner_w - 220, 38, "Check for Updates", ALIGN_LEFT | VALIGN_MIDDLE);
        char sub[128];
        if (g_update_available && g_update_info.version[0]) {
            std::snprintf(sub, sizeof(sub), "%s available%s",
                          g_update_info.version,
                          g_update_from_cache ? " (cached)" : "");
        } else if (g_update_last_checked[0]) {
            std::snprintf(sub, sizeof(sub), "Last checked: %s", g_update_last_checked);
        } else {
            std::snprintf(sub, sizeof(sub), "Current: %s", MYLIB_VERSION);
        }
        SetFont(f_tiny, MGRAY);
        DrawTextRect(inner_x + 8, ry0 + 54, inner_w - 220, 32, sub, ALIGN_LEFT | VALIGN_MIDDLE | DOTS);

        int cbx = inner_x + inner_w - 170;
        int cby = ry0 + (row_h - 56) / 2;
        FillArea(cbx, cby, 162, 56, WHITE);
        DrawRect(cbx, cby, 162, 56, BLACK);
        SetFont(f_small, BLACK);
        DrawTextRect(cbx, cby, 162, 56, "Check", ALIGN_CENTER | VALIGN_MIDDLE);

        if (g_update_available && g_update_info.valid) {
            int ry1 = ry0 + row_h + 10;
            r_update_row_install = {inner_x, ry1, inner_w, row_h};
            FillArea(inner_x, ry1, inner_w, row_h, BG_SUBTLE);
            DrawLine(inner_x, ry1, inner_x + inner_w, ry1, BLACK);
            DrawLine(inner_x, ry1 + 1, inner_x + inner_w, ry1 + 1, BLACK);

            char ready_lbl[96];
            std::snprintf(ready_lbl, sizeof(ready_lbl), "MyLib %s Ready", g_update_info.version);
            SetFont(f_small, BLACK);
            DrawTextRect(inner_x + 12, ry1 + 14, inner_w - 260, 38, ready_lbl, ALIGN_LEFT | VALIGN_MIDDLE | DOTS);

            char sz_lbl[96];
            if (g_update_info.size > 0) {
                std::snprintf(sz_lbl, sizeof(sz_lbl), "%lld KB  ·  Release Notes", g_update_info.size / 1024);
            } else {
                std::snprintf(sz_lbl, sizeof(sz_lbl), "Release Notes");
            }
            SetFont(f_tiny, DGRAY);
            DrawTextRect(inner_x + 12, ry1 + 54, inner_w - 260, 32, sz_lbl, ALIGN_LEFT | VALIGN_MIDDLE);

            int ibx = inner_x + inner_w - 236;
            int iby = ry1 + (row_h - 56) / 2;
            FillArea(ibx, iby, 224, 56, BLACK);
            SetFont(f_small, WHITE);
            DrawTextRect(ibx, iby, 224, 56, "Install Update", ALIGN_CENTER | VALIGN_MIDDLE);
        }

        r_update_btn_right = {inner_x + inner_w - bw, by, bw, bh};
        FillArea(r_update_btn_right.x, by, bw, bh, WHITE);
        DrawRect(r_update_btn_right.x, by, bw, bh, LGRAY);
        SetFont(f_small, BLACK);
        DrawTextRect(r_update_btn_right.x, by, bw, bh, "Close", ALIGN_CENTER | VALIGN_MIDDLE);
    } else if (g_update_state == 2) {
        SetFont(f_small, BLACK);
        DrawTextRect(inner_x, py + 122, inner_w, 46, "Checking for updates...", ALIGN_CENTER | VALIGN_MIDDLE);
        SetFont(f_tiny, MGRAY);
        DrawTextRect(inner_x, py + 170, inner_w, 36, "Contacting GitHub Releases", ALIGN_CENTER | VALIGN_MIDDLE);

        r_update_btn_right = {inner_x + inner_w - bw, by, bw, bh};
        FillArea(r_update_btn_right.x, by, bw, bh, WHITE);
        DrawRect(r_update_btn_right.x, by, bw, bh, LGRAY);
        SetFont(f_small, BLACK);
        DrawTextRect(r_update_btn_right.x, by, bw, bh, "Cancel", ALIGN_CENTER | VALIGN_MIDDLE);
    } else if (g_update_state == 3) {
        SetFont(f_small, BLACK);
        DrawTextRect(inner_x, py + 112, inner_w, 44, "MyLib is up to date", ALIGN_CENTER | VALIGN_MIDDLE);
        char vbuf[96];
        std::snprintf(vbuf, sizeof(vbuf), "Current version: %s", MYLIB_VERSION);
        SetFont(f_tiny, DGRAY);
        DrawTextRect(inner_x, py + 162, inner_w, 36, vbuf, ALIGN_CENTER | VALIGN_MIDDLE);
        if (g_update_last_checked[0]) {
            char cbuf[96];
            std::snprintf(cbuf, sizeof(cbuf), "Last checked: %s", g_update_last_checked);
            SetFont(f_tiny, MGRAY);
            DrawTextRect(inner_x, py + 198, inner_w, 32, cbuf, ALIGN_CENTER | VALIGN_MIDDLE);
        }

        r_update_btn_left = {inner_x + inner_w - bw * 2 - 18, by, bw, bh};
        r_update_btn_right = {inner_x + inner_w - bw, by, bw, bh};
        FillArea(r_update_btn_left.x, by, bw, bh, WHITE);
        DrawRect(r_update_btn_left.x, by, bw, bh, LGRAY);
        SetFont(f_small, BLACK);
        DrawTextRect(r_update_btn_left.x, by, bw, bh, "Check Again", ALIGN_CENTER | VALIGN_MIDDLE);
        FillArea(r_update_btn_right.x, by, bw, bh, BLACK);
        SetFont(f_small, WHITE);
        DrawTextRect(r_update_btn_right.x, by, bw, bh, "OK", ALIGN_CENTER | VALIGN_MIDDLE);
    } else if (g_update_state == 4) {
        int box_y = py + 100;
        FillArea(inner_x, box_y, inner_w, 72, BG_SUBTLE);
        DrawRect(inner_x, box_y, inner_w, 72, BLACK);
        char cmp_buf[128];
        if (g_update_info.size > 0) {
            std::snprintf(cmp_buf, sizeof(cmp_buf), "%s  ->  %s   (%lld KB)",
                          MYLIB_VERSION, g_update_info.version, g_update_info.size / 1024);
        } else {
            std::snprintf(cmp_buf, sizeof(cmp_buf), "%s  ->  %s",
                          MYLIB_VERSION, g_update_info.version);
        }
        SetFont(f_small, BLACK);
        DrawTextRect(inner_x + 20, box_y, inner_w - 40, 72, cmp_buf, ALIGN_CENTER | VALIGN_MIDDLE);

        int cl_y = box_y + 92;
        SetFont(f_label, MGRAY);
        DrawString(inner_x, cl_y, "WHAT'S NEW");
        cl_y += 38;
        SetFont(f_small, BLACK);
        if (g_update_info.changelog_count > 0) {
            for (int i = 0; i < g_update_info.changelog_count; ++i) {
                char line[180];
                std::snprintf(line, sizeof(line), "- %s", g_update_info.changelog[i]);
                DrawTextRect(inner_x + 8, cl_y + i * 42, inner_w - 16, 38, line, ALIGN_LEFT | VALIGN_MIDDLE | DOTS);
            }
        } else {
            DrawTextRect(inner_x + 8, cl_y, inner_w - 16, 38, "- Maintenance & stability improvements", ALIGN_LEFT | VALIGN_MIDDLE);
        }

        r_update_btn_left = {inner_x + inner_w - bw * 2 - 18, by, bw, bh};
        r_update_btn_right = {inner_x + inner_w - bw, by, bw, bh};
        FillArea(r_update_btn_left.x, by, bw, bh, WHITE);
        DrawRect(r_update_btn_left.x, by, bw, bh, LGRAY);
        SetFont(f_small, BLACK);
        DrawTextRect(r_update_btn_left.x, by, bw, bh, "Later", ALIGN_CENTER | VALIGN_MIDDLE);
        FillArea(r_update_btn_right.x, by, bw, bh, BLACK);
        SetFont(f_small, WHITE);
        DrawTextRect(r_update_btn_right.x, by, bw, bh, "Update Now", ALIGN_CENTER | VALIGN_MIDDLE);
    } else if (g_update_state == 5) {
        const char *step_txt = (g_update_phase == 0) ? "Downloading MyLib.app.new..."
                             : (g_update_phase == 1) ? "Verifying SHA-256 checksum..."
                                                     : "Backing up & installing...";
        SetFont(f_small, BLACK);
        DrawTextRect(inner_x, py + 110, inner_w - 110, 40, step_txt, ALIGN_LEFT | VALIGN_MIDDLE | DOTS);
        char pbuf[16];
        std::snprintf(pbuf, sizeof(pbuf), "%d%%", g_update_pct);
        DrawTextRect(inner_x + inner_w - 100, py + 110, 100, 40, pbuf, ALIGN_RIGHT | VALIGN_MIDDLE);

        draw_progress_bar(inner_x, py + 166, inner_w, 24, g_update_pct);

        char szbuf[96];
        if (g_update_dltotal > 0) {
            std::snprintf(szbuf, sizeof(szbuf), "%lld KB / %lld KB",
                          g_update_dlnow / 1024, g_update_dltotal / 1024);
        } else {
            std::snprintf(szbuf, sizeof(szbuf), "Please wait...");
        }
        SetFont(f_tiny, MGRAY);
        DrawTextRect(inner_x, py + 202, inner_w, 34, szbuf, ALIGN_LEFT | VALIGN_MIDDLE);

        r_update_btn_right = {inner_x + inner_w - bw, by, bw, bh};
        if (g_update_phase == 0) {
            FillArea(r_update_btn_right.x, by, bw, bh, WHITE);
            DrawRect(r_update_btn_right.x, by, bw, bh, LGRAY);
            SetFont(f_small, BLACK);
            DrawTextRect(r_update_btn_right.x, by, bw, bh, "Cancel", ALIGN_CENTER | VALIGN_MIDDLE);
        } else {
            FillArea(r_update_btn_right.x, by, bw, bh, LGRAY);
            SetFont(f_small, DGRAY);
            DrawTextRect(r_update_btn_right.x, by, bw, bh, "Please Wait", ALIGN_CENTER | VALIGN_MIDDLE);
        }
    } else if (g_update_state == 6) {
        SetFont(f_small, BLACK);
        DrawTextRect(inner_x, py + 114, inner_w, 46, "Ready to restart", ALIGN_CENTER | VALIGN_MIDDLE);
        char msg[128];
        std::snprintf(msg, sizeof(msg), "MyLib %s is installed. Restart now to apply.", g_update_info.version);
        SetFont(f_tiny, DGRAY);
        DrawTextRect(inner_x, py + 168, inner_w, 40, msg, ALIGN_CENTER | VALIGN_MIDDLE);
        SetFont(f_tiny, MGRAY);
        DrawTextRect(inner_x, py + 208, inner_w, 32, "Backup saved: MyLib.app.bak", ALIGN_CENTER | VALIGN_MIDDLE);

        r_update_btn_left = {inner_x + inner_w - bw * 2 - 18, by, bw, bh};
        r_update_btn_right = {inner_x + inner_w - bw, by, bw, bh};
        FillArea(r_update_btn_left.x, by, bw, bh, WHITE);
        DrawRect(r_update_btn_left.x, by, bw, bh, LGRAY);
        SetFont(f_small, BLACK);
        DrawTextRect(r_update_btn_left.x, by, bw, bh, "Later", ALIGN_CENTER | VALIGN_MIDDLE);
        FillArea(r_update_btn_right.x, by, bw, bh, BLACK);
        SetFont(f_small, WHITE);
        DrawTextRect(r_update_btn_right.x, by, bw, bh, "Restart Now", ALIGN_CENTER | VALIGN_MIDDLE);
    } else if (g_update_state == 7) {
        SetFont(f_small, BLACK);
        DrawTextRect(inner_x, py + 116, inner_w, 46,
                     g_update_error[0] ? g_update_error : "Unable to reach update server",
                     ALIGN_CENTER | VALIGN_MIDDLE | DOTS);
        char msg[128];
        std::snprintf(msg, sizeof(msg), "Current version (%s) was not modified.", MYLIB_VERSION);
        SetFont(f_tiny, MGRAY);
        DrawTextRect(inner_x, py + 172, inner_w, 36, msg, ALIGN_CENTER | VALIGN_MIDDLE);

        r_update_btn_left = {inner_x + inner_w - bw * 2 - 18, by, bw, bh};
        r_update_btn_right = {inner_x + inner_w - bw, by, bw, bh};
        FillArea(r_update_btn_left.x, by, bw, bh, WHITE);
        DrawRect(r_update_btn_left.x, by, bw, bh, LGRAY);
        SetFont(f_small, BLACK);
        DrawTextRect(r_update_btn_left.x, by, bw, bh, "Close", ALIGN_CENTER | VALIGN_MIDDLE);
        FillArea(r_update_btn_right.x, by, bw, bh, BLACK);
        SetFont(f_small, WHITE);
        DrawTextRect(r_update_btn_right.x, by, bw, bh, "Retry", ALIGN_CENTER | VALIGN_MIDDLE);
    }
}
