struct CachedBookCover {
    std::string fast_hash;
    std::string resource_id;
    ibitmap *cover_hero = nullptr;
    ibitmap *cover_thumb = nullptr;
    ibitmap *cover_gal = nullptr;
    bool cover_hero_tried = false;
    bool cover_thumb_tried = false;
    bool cover_gal_tried = false;
};

static void free_cached_book_cover(CachedBookCover &c) {
    if (c.cover_hero && c.cover_hero != c.cover_thumb && c.cover_hero != c.cover_gal) {
        std::free(c.cover_hero);
    }
    if (c.cover_gal && c.cover_gal != c.cover_thumb) {
        std::free(c.cover_gal);
    }
    if (c.cover_thumb) {
        std::free(c.cover_thumb);
    }
    c.cover_hero = nullptr;
    c.cover_thumb = nullptr;
    c.cover_gal = nullptr;
}

static void load_data() {
    long long prev_selected_id = -1;
    if (selected_book_idx >= 0 && selected_book_idx < static_cast<int>(all_books.size())) {
        prev_selected_id = all_books[selected_book_idx].id;
    }
    std::unordered_map<long long, CachedBookCover> prev_covers;
    prev_covers.reserve(all_books.size());
    for (auto &b : all_books) {
        if (b.id > 0 && (b.cover_hero || b.cover_thumb || b.cover_gal ||
                         b.cover_hero_tried || b.cover_thumb_tried || b.cover_gal_tried)) {
            CachedBookCover c;
            c.fast_hash = std::move(b.fast_hash);
            c.resource_id = std::move(b.resource_id);
            c.cover_hero = b.cover_hero;
            c.cover_thumb = b.cover_thumb;
            c.cover_gal = b.cover_gal;
            c.cover_hero_tried = b.cover_hero_tried;
            c.cover_thumb_tried = b.cover_thumb_tried;
            c.cover_gal_tried = b.cover_gal_tried;
            prev_covers[b.id] = std::move(c);
        }
        b.cover_hero = nullptr;
        b.cover_thumb = nullptr;
        b.cover_gal = nullptr;
    }
    g_detail_synopsis_id = -1;
    all_books.clear();
    g_book_hash_map.clear();
    g_book_id_map.clear();
    categories.clear();
    g_stats = GlobalStats{};

    // Prepare last-7-day labels and YYYY-MM-DD keys (DST-safe)
    std::time_t now_t = std::time(nullptr);
    std::tm now_local = *std::localtime(&now_t);
    now_local.tm_hour = 12;
    now_local.tm_min = 0;
    now_local.tm_sec = 0;
    now_local.tm_isdst = -1;
    std::time_t noon_today = std::mktime(&now_local);
    char day_keys[7][40];
    const char *wdays[7] = {"S", "M", "T", "W", "T", "F", "S"};
    for (int i = 0; i < 7; ++i) {
        std::time_t dt = noon_today - (6 - i) * 86400;
        std::tm *tmv = std::localtime(&dt);
        if (tmv) {
            std::snprintf(g_stats.daily_labels[i], 4, "%s", wdays[tmv->tm_wday]);
            std::snprintf(day_keys[i], sizeof(day_keys[i]), "%04d-%02d-%02d",
                          tmv->tm_year + 1900, tmv->tm_mon + 1, tmv->tm_mday);
        } else {
            day_keys[i][0] = '\0';
        }
    }

    sqlite3 *db = nullptr;
    if (sqlite3_open_v2("/mnt/ext1/system/explorer-3/explorer-3.db", &db, SQLITE_OPEN_READONLY, nullptr) == 0 && db) {
        sqlite3_busy_timeout(db, 2000);
        const char *sql =
            "SELECT b.id, IFNULL(b.title,''), IFNULL(b.author,''), "
            "'', "
            "IFNULL(b.series,''), IFNULL(b.numinseries,0), "
            "IFNULL((SELECT f2.ext FROM files f2 LEFT JOIN storages st2 ON st2.id = f2.storageid WHERE f2.book_id = b.id ORDER BY CASE WHEN st2.type = 1 THEN 0 ELSE 1 END, f2.id LIMIT 1),''), "
            "IFNULL(MIN(CASE WHEN st.type = 1 AND f.storageid IS NOT NULL THEN IFNULL(fo.name,'') || '/' || IFNULL(f.filename,'') ELSE NULL END),''), "
            "IFNULL(MIN(CASE WHEN st.type = 2 THEN IFNULL(fo.name,'') || '/' || IFNULL(f.filename,'') ELSE NULL END),''), "
            "IFNULL((SELECT CASE WHEN typeof(f2.fast_hash)='text' AND length(f2.fast_hash)=32 THEN lower(f2.fast_hash) ELSE IFNULL(lower(hex(f2.fast_hash)),'') END FROM files f2 LEFT JOIN storages st2 ON st2.id = f2.storageid WHERE f2.book_id = b.id AND f2.fast_hash IS NOT NULL ORDER BY CASE WHEN st2.type = 1 THEN 0 ELSE 1 END, f2.id LIMIT 1),''), "
            "IFNULL(b.resource_id,''), "
            "MAX(IFNULL(s.cpage,0)), MAX(IFNULL(s.npage,0)), MAX(IFNULL(s.completed,0)), MAX(MAX(IFNULL(s.position_ts,0), IFNULL(s.opentime,0))), "
            "SUM(CASE WHEN st.type = 2 THEN 1 ELSE 0 END), "
            "SUM(CASE WHEN st.type = 1 AND f.storageid IS NOT NULL THEN 1 ELSE 0 END), "
            "MAX(IFNULL(f.storageid, 1)), "
            "IFNULL(b.ts_added, 0), "
            "MAX(IFNULL(s.favorite, 0)), "
            "IFNULL(b.first_finished_ts, 0) "
            "FROM books_impl b "
            "LEFT JOIN files f ON f.book_id = b.id "
            "LEFT JOIN storages st ON st.id = f.storageid "
            "LEFT JOIN folders fo ON fo.id = f.folder_id "
            "LEFT JOIN books_settings s ON s.bookid = b.id AND s.profileid = 1 "
            "WHERE IFNULL(b.hidden, 0) = 0 "
            "GROUP BY b.id "
            "ORDER BY MAX(MAX(IFNULL(s.position_ts,0), IFNULL(s.opentime,0))) DESC, b.id DESC";

        sqlite3_stmt *stmt = nullptr;
        if (sqlite3_prepare_v2(db, sql, -1, &stmt, nullptr) == 0 && stmt) {
            std::map<std::string, int> genre_counts;
            std::map<std::string, int> series_counts;
            std::map<std::string, int> author_counts;
            while (sqlite3_step(stmt) == SQLITE_ROW) {
                BookItem item;
                item.id = sqlite3_column_int64(stmt, 0);
                const unsigned char *t = sqlite3_column_text(stmt, 1);
                const unsigned char *a = sqlite3_column_text(stmt, 2);
                const unsigned char *g = sqlite3_column_text(stmt, 3);
                const unsigned char *sr = sqlite3_column_text(stmt, 4);
                item.num_in_series = sqlite3_column_double(stmt, 5);
                const unsigned char *e = sqlite3_column_text(stmt, 6);
                const unsigned char *p = sqlite3_column_text(stmt, 7);
                const unsigned char *cp = sqlite3_column_text(stmt, 8);
                const unsigned char *fh = sqlite3_column_text(stmt, 9);
                const unsigned char *rid = sqlite3_column_text(stmt, 10);
                item.title = t ? reinterpret_cast<const char *>(t) : "Untitled";
                item.author = a ? reinterpret_cast<const char *>(a) : "";
                item.genre = g ? reinterpret_cast<const char *>(g) : "";
                item.series = sr ? reinterpret_cast<const char *>(sr) : "";
                item.ext = upper_str(e ? reinterpret_cast<const char *>(e) : "EPUB");
                if (item.ext.empty()) item.ext = "EPUB";
                item.full_path = p ? reinterpret_cast<const char *>(p) : "";
                item.cloud_path = cp ? reinterpret_cast<const char *>(cp) : "";
                item.fast_hash = fh ? reinterpret_cast<const char *>(fh) : "";
                item.resource_id = rid ? reinterpret_cast<const char *>(rid) : "";
                item.cpage = sqlite3_column_int(stmt, 11);
                item.npage = sqlite3_column_int(stmt, 12);
                item.completed = sqlite3_column_int(stmt, 13);
                item.opentime = sqlite3_column_int64(stmt, 14);
                item.is_cloud = sqlite3_column_int(stmt, 15);
                item.is_local = sqlite3_column_int(stmt, 16);
                item.storage_id = sqlite3_column_int(stmt, 17);
                item.ts_added = sqlite3_column_int64(stmt, 18);
                item.favorite = sqlite3_column_int(stmt, 19);
                item.first_finished_ts = sqlite3_column_int64(stmt, 20);
                {
                    std::string ct = item.title;
                    size_t up = ct.find('_');
                    if (up >= 10 && up <= 16 && up + 1 < ct.size()) {
                        bool digits = true;
                        for (size_t di = 0; di < up; ++di) {
                            if (!std::isdigit(static_cast<unsigned char>(ct[di]))) { digits = false; break; }
                        }
                        if (digits) ct = ct.substr(up + 1);
                    }
                    item.title_sort_key = trim_lower(ct);
                    item.author_sort_key = trim_lower(item.author);
                }

                g_stats.total_books++;
                if (item.first_finished_ts > 0) g_stats.finished_books++;
                if (!item.completed && (item.opentime > 0 || item.cpage > 0)) g_stats.reading_books++;
                if (item.cpage > 0) g_stats.total_pages += item.cpage;
                if (!item.genre.empty()) genre_counts[item.genre]++;
                if (!item.series.empty()) series_counts[item.series]++;
                if (!item.author.empty()) author_counts[item.author]++;

                if (item.id > 0) {
                    auto cit = prev_covers.find(item.id);
                    if (cit != prev_covers.end()) {
                        if (cit->second.fast_hash == item.fast_hash &&
                            cit->second.resource_id == item.resource_id) {
                            item.cover_hero = cit->second.cover_hero;
                            item.cover_thumb = cit->second.cover_thumb;
                            item.cover_gal = cit->second.cover_gal;
                            item.cover_hero_tried = cit->second.cover_hero_tried;
                            item.cover_thumb_tried = cit->second.cover_thumb_tried;
                            item.cover_gal_tried = cit->second.cover_gal_tried;
                            cit->second.cover_hero = nullptr;
                            cit->second.cover_thumb = nullptr;
                            cit->second.cover_gal = nullptr;
                        } else {
                            free_cached_book_cover(cit->second);
                            clear_mini_covers();
                        }
                        prev_covers.erase(cit);
                    }
                }
                all_books.push_back(std::move(item));
            }
            sqlite3_finalize(stmt);
            for (auto &kv : prev_covers) {
                free_cached_book_cover(kv.second);
            }
            if (!prev_covers.empty()) {
                clear_mini_covers();
            }
            prev_covers.clear();

            // Build O(1) lookup maps for collections, session stats, and Calendar/Year views
            std::unordered_map<long long, int> &id_to_idx = g_book_id_map;
            std::unordered_map<std::string, int> &hash_to_idx = g_book_hash_map;
            id_to_idx.reserve(all_books.size());
            hash_to_idx.reserve(all_books.size());
            for (int bi = 0; bi < static_cast<int>(all_books.size()); ++bi) {
                id_to_idx[all_books[bi].id] = bi;
                if (!all_books[bi].fast_hash.empty()) {
                    hash_to_idx[all_books[bi].fast_hash] = bi;
                }
            }

            // Populate genres via single join query (replaces correlated subquery)
            const char *sql_gen = "SELECT bg.bookid, g.name FROM booktogenre bg JOIN genres g ON g.id = bg.genreid";
            sqlite3_stmt *gstmt = nullptr;
            if (sqlite3_prepare_v2(db, sql_gen, -1, &gstmt, nullptr) == 0 && gstmt) {
                while (sqlite3_step(gstmt) == SQLITE_ROW) {
                    long long bid = sqlite3_column_int64(gstmt, 0);
                    const unsigned char *gn = sqlite3_column_text(gstmt, 1);
                    if (!gn || !*gn) continue;
                    auto it = id_to_idx.find(bid);
                    if (it != id_to_idx.end() && all_books[it->second].genre.empty()) {
                        std::string gname = reinterpret_cast<const char *>(gn);
                        all_books[it->second].genre = gname;
                        genre_counts[gname]++;
                    }
                }
                sqlite3_finalize(gstmt);
            }

            // Populate pending_fast_hash if column exists (non-fatal on stock DBs)
            const char *sql_pend = "SELECT id, pending_fast_hash FROM books_impl WHERE pending_fast_hash IS NOT NULL AND pending_fast_hash != ''";
            sqlite3_stmt *pstmt = nullptr;
            if (sqlite3_prepare_v2(db, sql_pend, -1, &pstmt, nullptr) == 0 && pstmt) {
                while (sqlite3_step(pstmt) == SQLITE_ROW) {
                    long long bid = sqlite3_column_int64(pstmt, 0);
                    const unsigned char *ph = sqlite3_column_text(pstmt, 1);
                    auto it = id_to_idx.find(bid);
                    if (it != id_to_idx.end() && ph && *ph) {
                        all_books[it->second].pending_fast_hash = reinterpret_cast<const char *>(ph);
                    }
                }
                sqlite3_finalize(pstmt);
            }

            // Load active collections (bookshelfs + bookshelfs_books)
            g_collections.clear();
            std::map<std::string, int> coll_counts;
            const char *sql_colls =
                "SELECT bs.name, bb.bookid FROM bookshelfs bs "
                "LEFT JOIN bookshelfs_books bb ON bb.bookshelfid = bs.id AND IFNULL(bb.is_deleted, 0) = 0 "
                "WHERE IFNULL(bs.is_deleted, 0) = 0 ORDER BY bs.name COLLATE NOCASE";
            sqlite3_stmt *cstmt = nullptr;
            if (sqlite3_prepare_v2(db, sql_colls, -1, &cstmt, nullptr) == 0 && cstmt) {
                while (sqlite3_step(cstmt) == SQLITE_ROW) {
                    const unsigned char *nm = sqlite3_column_text(cstmt, 0);
                    if (!nm || !*nm) continue;
                    std::string cname = reinterpret_cast<const char *>(nm);
                    if (coll_counts.find(cname) == coll_counts.end()) coll_counts[cname] = 0;
                    if (sqlite3_column_type(cstmt, 1) != SQLITE_NULL) {
                        long long bid = sqlite3_column_int64(cstmt, 1);
                        auto it = id_to_idx.find(bid);
                        if (it != id_to_idx.end()) {
                            all_books[it->second].collections.push_back(cname);
                            coll_counts[cname]++;
                        }
                    }
                }
                sqlite3_finalize(cstmt);
            }
            for (const auto &kv : coll_counts) {
                g_collections.push_back({"COLLECTION: " + upper_str(kv.first), kv.first, kv.second});
            }

            // Build structured category lists for 4-tab picker & header arrows
            g_cat_main.clear();
            g_cat_status.clear();
            g_cat_genre.clear();
            g_cat_series.clear();
            g_cat_authors.clear();
            categories.clear();

            int cnt_recent_read = 0, cnt_reading = 0, cnt_unread = 0, cnt_completed = 0, cnt_finished = 0, cnt_fav = 0;
            for (const auto &b : all_books) {
                if (b.opentime > 0) cnt_recent_read++;
                if (b.completed) cnt_completed++;
                else if (b.opentime > 0 || b.cpage > 0) cnt_reading++;
                else cnt_unread++;
                if (b.first_finished_ts > 0) cnt_finished++;
                if (b.favorite) cnt_fav++;
            }

            g_cat_status.push_back({"ALL BOOKS", "All Books", static_cast<int>(all_books.size())});
            g_cat_status.push_back({"RECENTLY READ", "Recently Read", cnt_recent_read});
            g_cat_status.push_back({"RECENTLY ADDED", "Recently Added", static_cast<int>(all_books.size())});
            g_cat_status.push_back({"READING", "Reading", cnt_reading});
            g_cat_status.push_back({"COMPLETED", "Completed", cnt_completed});
            g_cat_status.push_back({"FINISHED", "Finished", cnt_finished});
            g_cat_status.push_back({"UNREAD", "Unread", cnt_unread});
            g_cat_favs.clear();
            g_cat_favs.push_back({"FAVORITE", "Favorites", cnt_fav});

            for (const auto &e : g_cat_status) {
                categories.push_back(e.key);
                g_cat_main.push_back(e);
            }
            for (const auto &kv : genre_counts) {
                std::string k = upper_str(kv.first);
                categories.push_back(k);
                g_cat_main.push_back({k, kv.first, kv.second});
                g_cat_genre.push_back({k, kv.first, kv.second});
            }
            for (const auto &kv : series_counts) {
                g_cat_series.push_back({"SERIES: " + upper_str(kv.first), kv.first, kv.second});
            }
            for (const auto &kv : author_counts) {
                g_cat_authors.push_back({"AUTHOR: " + upper_str(kv.first), kv.first, kv.second});
            }
        }
    }
    if (db) sqlite3_close(db);
    if (!prev_covers.empty()) {
        for (auto &kv : prev_covers) {
            free_cached_book_cover(kv.second);
        }
        clear_mini_covers();
        prev_covers.clear();
    }

    sqlite3 *bsdb = nullptr;
    if (sqlite3_open_v2("/mnt/ext1/system/pbreadstats/readstat.db", &bsdb, SQLITE_OPEN_READONLY, nullptr) == 0 && bsdb) {
        sqlite3_busy_timeout(bsdb, 2000);
        // Exact better-stats pace & session totals (exclude recovered=1 estimates if column exists)
        const char *sql_sess =
            "SELECT lower(fast_hash), IFNULL(SUM(active_seconds),0), "
            "IFNULL(SUM(pages_read),0) "
            "FROM sessions GROUP BY lower(fast_hash) HAVING SUM(active_seconds) >= 60";
        sqlite3_stmt *stmt = nullptr;
        if (sqlite3_prepare_v2(bsdb, sql_sess, -1, &stmt, nullptr) == 0 && stmt) {
            long long sess_pages = 0;
            while (sqlite3_step(stmt) == SQLITE_ROW) {
                const unsigned char *fht = sqlite3_column_text(stmt, 0);
                std::string fh = fht ? reinterpret_cast<const char *>(fht) : "";
                long long secs = sqlite3_column_int64(stmt, 1);
                int pg = sqlite3_column_int(stmt, 2);
                g_stats.total_seconds += secs;
                sess_pages += pg;
                if (!fh.empty()) {
                    auto it = g_book_hash_map.find(fh);
                    if (it != g_book_hash_map.end()) {
                        all_books[it->second].read_seconds += secs;
                        all_books[it->second].pages_read_stat += pg;
                    }
                }
            }
            g_stats.timed_pages = sess_pages;
            if (sess_pages > g_stats.total_pages) g_stats.total_pages = sess_pages;
            sqlite3_finalize(stmt);
        }

        // Exact better-stats avg_session_min & pages_per_min (exclude recovered=1 estimates)
        const char *sql_avg =
            "SELECT AVG(active_seconds)/60.0 FROM sessions "
            "WHERE active_seconds >= 60 AND recovered = 0";
        if (sqlite3_prepare_v2(bsdb, sql_avg, -1, &stmt, nullptr) == 0 && stmt) {
            if (sqlite3_step(stmt) == SQLITE_ROW) {
                g_stats.avg_session_min = sqlite3_column_double(stmt, 0);
            }
            sqlite3_finalize(stmt);
        } else {
            const char *sql_avg_fb =
                "SELECT AVG(active_seconds)/60.0 FROM sessions WHERE active_seconds >= 60";
            if (sqlite3_prepare_v2(bsdb, sql_avg_fb, -1, &stmt, nullptr) == 0 && stmt) {
                if (sqlite3_step(stmt) == SQLITE_ROW) {
                    g_stats.avg_session_min = sqlite3_column_double(stmt, 0);
                }
                sqlite3_finalize(stmt);
            }
        }

        const char *sql_ppm =
            "SELECT IFNULL(SUM(s.pages_read),0), "
            "IFNULL(SUM(s.active_seconds)/60.0,0) "
            "FROM sessions s JOIN books b ON b.fast_hash=s.fast_hash "
            "WHERE b.npage > 0 AND s.active_seconds > 0 AND s.recovered = 0";
        if (sqlite3_prepare_v2(bsdb, sql_ppm, -1, &stmt, nullptr) == 0 && stmt) {
            if (sqlite3_step(stmt) == SQLITE_ROW) {
                double pg = sqlite3_column_double(stmt, 0);
                double mn = sqlite3_column_double(stmt, 1);
                if (mn > 0.0) g_stats.pages_per_min = pg / mn;
            }
            sqlite3_finalize(stmt);
        } else if (g_stats.total_seconds >= 30 && g_stats.timed_pages > 0) {
            g_stats.pages_per_min = static_cast<double>(g_stats.timed_pages) / (static_cast<double>(g_stats.total_seconds) / 60.0);
        }

        // Exact better-stats current streak (noon-to-noon consecutive days with >= 60s reading)
        const char *sql_streak =
            "SELECT date(end_time,'unixepoch','localtime') d FROM sessions "
            "GROUP BY d HAVING SUM(active_seconds) >= 60 ORDER BY d DESC";
        if (sqlite3_prepare_v2(bsdb, sql_streak, -1, &stmt, nullptr) == 0 && stmt) {
            std::tm tnow = *std::localtime(&now_t);
            tnow.tm_hour = 12;
            tnow.tm_min = 0;
            tnow.tm_sec = 0;
            tnow.tm_isdst = -1;
            std::time_t expect = std::mktime(&tnow);
            int streak = 0;
            while (sqlite3_step(stmt) == SQLITE_ROW) {
                const char *ds = reinterpret_cast<const char *>(sqlite3_column_text(stmt, 0));
                int yy = 0, mm = 0, dd = 0;
                if (!bs_parse_date(ds, yy, mm, dd)) break;
                std::tm dtm{};
                dtm.tm_year = yy - 1900;
                dtm.tm_mon = mm - 1;
                dtm.tm_mday = dd;
                dtm.tm_hour = 12;
                dtm.tm_isdst = -1;
                std::time_t day_t = std::mktime(&dtm);
                double diff = std::difftime(expect, day_t) / 86400.0;
                if (streak == 0 && diff > 1.6) break;
                if (streak > 0 && (diff < 0.4 || diff > 1.6)) break;
                ++streak;
                expect = day_t;
            }
            g_stats.streak_days = streak;
            sqlite3_finalize(stmt);
        }

        // Last 7 days breakdown (DST-safe via localtime date string)
        std::tm *today_tm = std::localtime(&now_t);
        std::tm midnight_tm = *today_tm;
        midnight_tm.tm_hour = 0;
        midnight_tm.tm_min = 0;
        midnight_tm.tm_sec = 0;
        midnight_tm.tm_isdst = -1;
        long long today_start = static_cast<long long>(std::mktime(&midnight_tm));
        long long win_start = today_start - 7 * 86400;
        char q7[384];
        std::snprintf(
            q7, sizeof(q7),
            "SELECT date(end_time,'unixepoch','localtime') d, SUM(active_seconds), "
            "IFNULL(SUM(pages_read),0) "
            "FROM sessions WHERE end_time >= %lld "
            "GROUP BY d, lower(fast_hash) HAVING SUM(active_seconds) >= 60",
            win_start);
        if (sqlite3_prepare_v2(bsdb, q7, -1, &stmt, nullptr) == 0 && stmt) {
            while (sqlite3_step(stmt) == SQLITE_ROW) {
                const char *ds = reinterpret_cast<const char *>(sqlite3_column_text(stmt, 0));
                long long sec = sqlite3_column_int64(stmt, 1);
                long long pg = sqlite3_column_int64(stmt, 2);
                if (!ds) continue;
                int day_diff = -1;
                for (int di = 0; di < 7; ++di) {
                    if (std::strcmp(ds, day_keys[di]) == 0) { day_diff = di; break; }
                }
                if (day_diff >= 0 && day_diff < 7) {
                    g_stats.daily_secs[day_diff] += sec;
                    g_stats.week_seconds += sec;
                    g_stats.week_pages += pg;
                    if (day_diff == 6) {
                        g_stats.today_seconds += sec;
                        g_stats.today_pages += pg;
                    }
                }
            }
            sqlite3_finalize(stmt);
        }
    }
    if (bsdb) sqlite3_close(bsdb);
    if (prev_selected_id >= 0) {
        for (size_t i = 0; i < all_books.size(); ++i) {
            if (all_books[i].id == prev_selected_id) {
                selected_book_idx = static_cast<int>(i);
                break;
            }
        }
    }
    if (selected_book_idx >= static_cast<int>(all_books.size())) {
        selected_book_idx = 0;
    }
    g_data_loaded = true;
}

static long long bs_local_month_start(int year, int month) {
    std::tm tm{};
    tm.tm_year = year - 1900;
    tm.tm_mon = month - 1;
    tm.tm_mday = 1;
    tm.tm_isdst = -1;
    return static_cast<long long>(std::mktime(&tm));
}

static void load_betterstats_year(int year) {
    g_year_stats = BsYearStats{};
    g_year_stats.year = year;
    g_year_stats.days = bs_is_leap(year) ? 366 : 365;
    g_year_stats.start_weekday = bs_weekday_mon0(year, 1, 1);
    g_year_stats.current_streak = g_stats.streak_days;

    g_year_books = BsYearBooks{};
    g_year_books.year = year;

    sqlite3 *bsdb = nullptr;
    if (sqlite3_open_v2("/mnt/ext1/system/pbreadstats/readstat.db", &bsdb, SQLITE_OPEN_READONLY, nullptr) == 0 && bsdb) {
        sqlite3_busy_timeout(bsdb, 2000);
        long long y_start = bs_local_month_start(year, 1);
        long long y_end = bs_local_month_start(year + 1, 1);
        char sql[256];
        std::snprintf(sql, sizeof(sql),
                      "SELECT date(end_time,'unixepoch','localtime') FROM sessions "
                      "WHERE end_time >= %lld AND end_time < %lld "
                      "GROUP BY 1 HAVING SUM(active_seconds)>=60",
                      y_start, y_end);
        sqlite3_stmt *stmt = nullptr;
        if (sqlite3_prepare_v2(bsdb, sql, -1, &stmt, nullptr) == 0 && stmt) {
            while (sqlite3_step(stmt) == SQLITE_ROW) {
                const char *ds = reinterpret_cast<const char *>(sqlite3_column_text(stmt, 0));
                int yy = 0, mm = 0, dd = 0;
                if (bs_parse_date(ds, yy, mm, dd) && yy == year) {
                    int doy = bs_day_of_year(yy, mm, dd);
                    if (doy >= 1 && doy <= g_year_stats.days) g_year_stats.heat[doy - 1] = 1;
                }
            }
            sqlite3_finalize(stmt);
        }
    }
    if (bsdb) sqlite3_close(bsdb);

    // Finished books in explorer-3.db based on permanent books_impl.first_finished_ts
    sqlite3 *edb = nullptr;
    if (sqlite3_open_v2("/mnt/ext1/system/explorer-3/explorer-3.db", &edb, SQLITE_OPEN_READONLY, nullptr) == 0 && edb) {
        sqlite3_busy_timeout(edb, 2000);
        char esql[512];
        std::snprintf(esql, sizeof(esql),
            "SELECT date(b.first_finished_ts,'unixepoch','localtime'), IFNULL(b.title,'?'), b.id, "
            "IFNULL((SELECT CASE WHEN typeof(f.fast_hash)='text' AND length(f.fast_hash)=32 "
            "        THEN lower(f.fast_hash) ELSE lower(hex(f.fast_hash)) END "
            "        FROM files f WHERE f.book_id=b.id AND f.fast_hash IS NOT NULL LIMIT 1),'') "
            "FROM books_impl b "
            "WHERE IFNULL(b.first_finished_ts, 0) > 0 "
            "AND strftime('%%Y',b.first_finished_ts,'unixepoch','localtime')='%04d' ORDER BY b.first_finished_ts", year);
        sqlite3_stmt *stmt = nullptr;
        if (sqlite3_prepare_v2(edb, esql, -1, &stmt, nullptr) == 0 && stmt) {
            while (sqlite3_step(stmt) == SQLITE_ROW) {
                const char *ds = reinterpret_cast<const char *>(sqlite3_column_text(stmt, 0));
                const char *ts = reinterpret_cast<const char *>(sqlite3_column_text(stmt, 1));
                long long bid = sqlite3_column_int64(stmt, 2);
                const char *fht = reinterpret_cast<const char *>(sqlite3_column_text(stmt, 3));
                int yy = 0, mm = 0, dd = 0;
                if (bs_parse_date(ds, yy, mm, dd) && yy == year) {
                    std::string title = ts ? ts : "?";
                    std::string fh = fht ? fht : "";
                    int doy = bs_day_of_year(yy, mm, dd);
                    if (doy >= 1 && doy <= g_year_stats.days) g_year_stats.heat[doy - 1] = 2;
                    char dbuf[24];
                    std::snprintf(dbuf, sizeof(dbuf), "%s %d", kMonthShort[mm - 1], dd);
                    g_year_books.month_books[mm - 1].push_back({bid, fh, title, "", dbuf, 0, find_book_idx_by_id_or_title(bid, title, fh)});
                    g_year_books.total++;
                }
            }
            sqlite3_finalize(stmt);
        }
    }
    if (edb) sqlite3_close(edb);

    int run = 0;
    int best_start_doy = 0;
    for (int i = 0; i < g_year_stats.days; ++i) {
        if (g_year_stats.heat[i] > 0) {
            g_year_stats.days_read++;
            run++;
            if (run > g_year_stats.best_streak) {
                g_year_stats.best_streak = run;
                best_start_doy = i - run + 2;
            }
        } else {
            run = 0;
        }
    }
    if (best_start_doy > 0) {
        bs_date_from_day(year, best_start_doy, g_year_stats.best_start_month, g_year_stats.best_start_day);
    }
}

static void load_betterstats_month(int year, int month) {
    g_cal_stats = BsMonthStats{};
    g_cal_stats.year = year;
    g_cal_stats.month = month;
    g_cal_stats.days = bs_days_in_month(year, month);
    g_cal_stats.first_weekday = bs_weekday_mon0(year, month, 1);

    sqlite3 *bsdb = nullptr;
    if (sqlite3_open_v2("/mnt/ext1/system/pbreadstats/readstat.db", &bsdb, SQLITE_OPEN_READONLY, nullptr) == 0 && bsdb) {
        sqlite3_busy_timeout(bsdb, 2000);
        int next_y = (month == 12) ? (year + 1) : year;
        int next_m = (month == 12) ? 1 : (month + 1);
        long long m_start = bs_local_month_start(year, month);
        long long m_end = bs_local_month_start(next_y, next_m);
        char sql[512];
        std::snprintf(sql, sizeof(sql),
                      "SELECT CAST(strftime('%%d',s.end_time,'unixepoch','localtime') AS INTEGER), "
                      "MIN(IFNULL(b.title,'?')), SUM(s.active_seconds), s.fast_hash, MAX(IFNULL(b.cover,'')) "
                      "FROM sessions s LEFT JOIN books b ON b.fast_hash=s.fast_hash "
                      "WHERE s.end_time >= %lld AND s.end_time < %lld "
                      "GROUP BY 1, s.fast_hash "
                      "HAVING SUM(s.active_seconds)>=60 ORDER BY 1, 3 DESC",
                      m_start, m_end);
        sqlite3_stmt *stmt = nullptr;
        if (sqlite3_prepare_v2(bsdb, sql, -1, &stmt, nullptr) == 0 && stmt) {
            while (sqlite3_step(stmt) == SQLITE_ROW) {
                int day = sqlite3_column_int(stmt, 0);
                if (day < 1 || day > g_cal_stats.days) continue;
                const char *ts = reinterpret_cast<const char *>(sqlite3_column_text(stmt, 1));
                long long secs = sqlite3_column_int64(stmt, 2);
                const char *fht = reinterpret_cast<const char *>(sqlite3_column_text(stmt, 3));
                const char *ck = reinterpret_cast<const char *>(sqlite3_column_text(stmt, 4));
                std::string title = ts ? ts : "?";
                std::string fh = fht ? fht : "";
                std::string ckey = ck ? ck : "";
                g_cal_stats.day_books[day - 1].push_back({0, fh, title, ckey, "", secs, find_book_idx_by_id_or_title(0, title, fh)});
            }
            sqlite3_finalize(stmt);
        }
    }
    if (bsdb) sqlite3_close(bsdb);
}


static void toggle_book_favorite(int idx) {
    if (idx < 0 || idx >= static_cast<int>(all_books.size())) return;
    BookItem &bk = all_books[idx];
    int new_fav = bk.favorite ? 0 : 1;
    long long now_ts = static_cast<long long>(std::time(nullptr));

    bool db_ok = false;
    sqlite3 *db = nullptr;
    if (sqlite3_open_v2("/mnt/ext1/system/explorer-3/explorer-3.db", &db, SQLITE_OPEN_READWRITE, nullptr) == 0 && db) {
        sqlite3_busy_timeout(db, 3000);
        const char *sql =
            "INSERT INTO books_settings(bookid, profileid, favorite, favorite_ts) "
            "VALUES(?1, 1, ?2, ?3) "
            "ON CONFLICT(bookid, profileid) DO UPDATE SET favorite = excluded.favorite, favorite_ts = excluded.favorite_ts";
        sqlite3_stmt *st = nullptr;
        if (sqlite3_prepare_v2(db, sql, -1, &st, nullptr) == 0 && st) {
            sqlite3_bind_int64(st, 1, bk.id);
            sqlite3_bind_int(st, 2, new_fav);
            sqlite3_bind_int64(st, 3, now_ts);
            db_ok = (sqlite3_step(st) == SQLITE_DONE);
            sqlite3_finalize(st);
        }
    }
    if (db) sqlite3_close(db);
    if (!db_ok) {
        Message(ICON_WARNING, "Database Busy", "Could not update favorite. Please try again.", 2000);
        return;
    }
    bk.favorite = new_fav;
    int fav_cnt = 0;
    for (const auto &b : all_books) if (b.favorite) ++fav_cnt;
    for (auto &e : g_cat_favs) if (e.key == "FAVORITE") { e.count = fav_cnt; break; }
}

static void add_book_to_collection(int idx, const std::string &raw_name) {
    if (idx < 0 || idx >= static_cast<int>(all_books.size())) return;
    size_t s = raw_name.find_first_not_of(" \t\r\n");
    if (s == std::string::npos) return;
    size_t e = raw_name.find_last_not_of(" \t\r\n");
    std::string cname = raw_name.substr(s, e - s + 1);
    if (cname.empty()) return;

    BookItem &bk = all_books[idx];
    long long now_ts = static_cast<long long>(std::time(nullptr));
    long long shelf_id = -1;
    bool db_ok = false;

    sqlite3 *db = nullptr;
    if (sqlite3_open_v2("/mnt/ext1/system/explorer-3/explorer-3.db", &db, SQLITE_OPEN_READWRITE, nullptr) == 0 && db) {
        sqlite3_busy_timeout(db, 3000);
        if (sqlite3_exec(db, "BEGIN IMMEDIATE", nullptr, nullptr, nullptr) == 0) {
            sqlite3_stmt *st = nullptr;
            if (sqlite3_prepare_v2(db, "SELECT id FROM bookshelfs WHERE name = ?1 COLLATE NOCASE LIMIT 1", -1, &st, nullptr) == 0 && st) {
                sqlite3_bind_text(st, 1, cname.c_str(), -1, SQLITE_TRANSIENT);
                if (sqlite3_step(st) == SQLITE_ROW) shelf_id = sqlite3_column_int64(st, 0);
                sqlite3_finalize(st);
            }
            if (shelf_id > 0) {
                if (sqlite3_prepare_v2(db, "UPDATE bookshelfs SET is_deleted = 0, ts = ?1 WHERE id = ?2", -1, &st, nullptr) == 0 && st) {
                    sqlite3_bind_int64(st, 1, now_ts);
                    sqlite3_bind_int64(st, 2, shelf_id);
                    if (sqlite3_step(st) != SQLITE_DONE) shelf_id = -1;
                    sqlite3_finalize(st);
                } else {
                    shelf_id = -1;
                }
            } else {
                char uuid_buf[64];
                std::snprintf(uuid_buf, sizeof(uuid_buf), "%08lX-%04X-7%03X-A%03X-%012llX",
                              static_cast<unsigned long>(now_ts),
                              static_cast<unsigned int>(bk.id & 0xFFFF),
                              static_cast<unsigned int>((now_ts >> 4) & 0x0FFF),
                              static_cast<unsigned int>((bk.id * 31) & 0x0FFF),
                              static_cast<unsigned long long>(now_ts * 1000003ULL + bk.id));
                if (sqlite3_prepare_v2(db, "INSERT INTO bookshelfs(name, is_deleted, ts, uuid) VALUES(?1, 0, ?2, ?3)", -1, &st, nullptr) == 0 && st) {
                    sqlite3_bind_text(st, 1, cname.c_str(), -1, SQLITE_TRANSIENT);
                    sqlite3_bind_int64(st, 2, now_ts);
                    sqlite3_bind_text(st, 3, uuid_buf, -1, SQLITE_TRANSIENT);
                    if (sqlite3_step(st) == SQLITE_DONE) shelf_id = sqlite3_last_insert_rowid(db);
                    sqlite3_finalize(st);
                }
            }
            if (shelf_id > 0) {
                if (sqlite3_prepare_v2(db,
                        "INSERT INTO bookshelfs_books(bookshelfid, bookid, ts, is_deleted) VALUES(?1, ?2, ?3, 0) "
                        "ON CONFLICT(bookshelfid, bookid) DO UPDATE SET is_deleted = 0, ts = excluded.ts",
                        -1, &st, nullptr) == 0 && st) {
                    sqlite3_bind_int64(st, 1, shelf_id);
                    sqlite3_bind_int64(st, 2, bk.id);
                    sqlite3_bind_int64(st, 3, now_ts);
                    db_ok = (sqlite3_step(st) == SQLITE_DONE);
                    sqlite3_finalize(st);
                }
            }
            if (db_ok) {
                if (sqlite3_exec(db, "COMMIT", nullptr, nullptr, nullptr) != 0) {
                    sqlite3_exec(db, "ROLLBACK", nullptr, nullptr, nullptr);
                    db_ok = false;
                }
            } else {
                sqlite3_exec(db, "ROLLBACK", nullptr, nullptr, nullptr);
            }
        }
    }
    if (db) sqlite3_close(db);
    if (!db_ok) {
        Message(ICON_WARNING, "Database Busy", "Could not add to collection. Please try again.", 2000);
        return;
    }

    bool already = false;
    for (const auto &cn : bk.collections) {
        if (upper_str(cn) == upper_str(cname)) { already = true; break; }
    }
    if (!already) {
        bk.collections.push_back(cname);
        std::string key = "COLLECTION: " + upper_str(cname);
        bool found_col = false;
        for (auto &ce : g_collections) {
            if (ce.key == key) { ce.count++; found_col = true; break; }
        }
        if (!found_col) {
            g_collections.push_back({key, cname, 1});
        }
    }
}

static void toggle_book_collection(int idx, const std::string &cname) {
    if (idx < 0 || idx >= static_cast<int>(all_books.size())) return;
    BookItem &bk = all_books[idx];
    std::string target_up = upper_str(cname);
    int found_pos = -1;
    for (size_t i = 0; i < bk.collections.size(); ++i) {
        if (upper_str(bk.collections[i]) == target_up) {
            found_pos = static_cast<int>(i);
            break;
        }
    }
    if (found_pos < 0) {
        add_book_to_collection(idx, cname);
        return;
    }

    long long now_ts = static_cast<long long>(std::time(nullptr));
    bool db_ok = false;
    sqlite3 *db = nullptr;
    if (sqlite3_open_v2("/mnt/ext1/system/explorer-3/explorer-3.db", &db, SQLITE_OPEN_READWRITE, nullptr) == 0 && db) {
        sqlite3_busy_timeout(db, 3000);
        sqlite3_stmt *st = nullptr;
        long long shelf_id = -1;
        if (sqlite3_prepare_v2(db, "SELECT id FROM bookshelfs WHERE name = ?1 COLLATE NOCASE LIMIT 1", -1, &st, nullptr) == 0 && st) {
            sqlite3_bind_text(st, 1, cname.c_str(), -1, SQLITE_TRANSIENT);
            if (sqlite3_step(st) == SQLITE_ROW) shelf_id = sqlite3_column_int64(st, 0);
            sqlite3_finalize(st);
        }
        if (shelf_id > 0) {
            if (sqlite3_prepare_v2(db,
                    "UPDATE bookshelfs_books SET is_deleted = 1, ts = ?1 WHERE bookshelfid = ?2 AND bookid = ?3",
                    -1, &st, nullptr) == 0 && st) {
                sqlite3_bind_int64(st, 1, now_ts);
                sqlite3_bind_int64(st, 2, shelf_id);
                sqlite3_bind_int64(st, 3, bk.id);
                db_ok = (sqlite3_step(st) == SQLITE_DONE);
                sqlite3_finalize(st);
            }
        }
    }
    if (db) sqlite3_close(db);
    if (!db_ok) {
        Message(ICON_WARNING, "Database Busy", "Could not update collection. Please try again.", 2000);
        return;
    }

    bk.collections.erase(bk.collections.begin() + found_pos);
    std::string key = "COLLECTION: " + target_up;
    for (auto &ce : g_collections) {
        if (ce.key == key && ce.count > 0) { ce.count--; break; }
    }
}

static void update_category_books();

static void delete_collection(const std::string &cname) {
    if (cname.empty()) return;
    long long now_ts = static_cast<long long>(std::time(nullptr));
    bool db_ok = false;
    sqlite3 *db = nullptr;
    if (sqlite3_open_v2("/mnt/ext1/system/explorer-3/explorer-3.db", &db, SQLITE_OPEN_READWRITE, nullptr) == 0 && db) {
        sqlite3_busy_timeout(db, 3000);
        sqlite3_stmt *st = nullptr;
        long long shelf_id = -1;
        if (sqlite3_prepare_v2(db, "SELECT id FROM bookshelfs WHERE name = ?1 COLLATE NOCASE LIMIT 1", -1, &st, nullptr) == 0 && st) {
            sqlite3_bind_text(st, 1, cname.c_str(), -1, SQLITE_TRANSIENT);
            if (sqlite3_step(st) == SQLITE_ROW) shelf_id = sqlite3_column_int64(st, 0);
            sqlite3_finalize(st);
        }
        if (shelf_id > 0 && sqlite3_exec(db, "BEGIN IMMEDIATE", nullptr, nullptr, nullptr) == 0) {
            bool ok1 = false, ok2 = false;
            if (sqlite3_prepare_v2(db, "UPDATE bookshelfs_books SET is_deleted = 1, ts = ?1 WHERE bookshelfid = ?2", -1, &st, nullptr) == 0 && st) {
                sqlite3_bind_int64(st, 1, now_ts);
                sqlite3_bind_int64(st, 2, shelf_id);
                ok1 = (sqlite3_step(st) == SQLITE_DONE);
                sqlite3_finalize(st);
            }
            if (sqlite3_prepare_v2(db, "UPDATE bookshelfs SET is_deleted = 1, ts = ?1 WHERE id = ?2", -1, &st, nullptr) == 0 && st) {
                sqlite3_bind_int64(st, 1, now_ts);
                sqlite3_bind_int64(st, 2, shelf_id);
                ok2 = (sqlite3_step(st) == SQLITE_DONE);
                sqlite3_finalize(st);
            }
            if (ok1 && ok2 && sqlite3_exec(db, "COMMIT", nullptr, nullptr, nullptr) == 0) {
                db_ok = true;
            } else {
                sqlite3_exec(db, "ROLLBACK", nullptr, nullptr, nullptr);
            }
        }
    }
    if (db) sqlite3_close(db);
    if (!db_ok) {
        Message(ICON_WARNING, "Database Busy", "Could not delete collection. Please try again.", 2000);
        return;
    }

    std::string target_up = upper_str(cname);
    for (auto &bk : all_books) {
        for (size_t i = 0; i < bk.collections.size(); ) {
            if (upper_str(bk.collections[i]) == target_up) {
                bk.collections.erase(bk.collections.begin() + i);
            } else {
                ++i;
            }
        }
    }
    std::string key = "COLLECTION: " + target_up;
    g_collections.erase(std::remove_if(g_collections.begin(), g_collections.end(),
                        [&key](const CatEntry &ce) { return ce.key == key; }), g_collections.end());
    if (g_active_cat_key == key) {
        g_active_cat_key = "ALL BOOKS";
        g_active_cat_label = "ALL BOOKS";
        update_category_books();
    }
}

