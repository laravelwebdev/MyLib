#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <dlfcn.h>
#include <map>
#include <mutex>
#include <pthread.h>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <unordered_map>
#include <vector>
#include "app_updater.h"
#include "app_utils.h"
#include "autostart.h"
#include "config.h"
#include "cover_loader.h"
#include "db_fixer_online.h"
#include "inkview_api.h"
#include "synopsis.h"
#include "text_layout.h"
#include "ui_primitives.h"

struct BookItem {
    long long id = 0;
    std::string title;
    std::string author;
    std::string genre;
    std::string series;
    double num_in_series = 0.0;
    std::string ext;
    std::string full_path;
    std::string cloud_path;
    std::string fast_hash;
    std::string pending_fast_hash;
    std::string resource_id;
    std::string title_sort_key;
    std::string author_sort_key;
    int storage_id = 1;
    int is_cloud = 0;
    int is_local = 0;
    int cpage = 0;
    int npage = 0;
    int completed = 0;
    int favorite = 0;
    std::vector<std::string> collections;
    long long opentime = 0;
    long long ts_added = 0;
    long long first_finished_ts = 0;
    long long read_seconds = 0;
    int pages_read_stat = 0;
    ibitmap *cover_hero = nullptr;
    ibitmap *cover_thumb = nullptr;
    ibitmap *cover_gal = nullptr;
    bool cover_hero_tried = false;
    bool cover_thumb_tried = false;
    bool cover_gal_tried = false;
};

struct GlobalStats {
    int total_books = 0;
    int reading_books = 0;
    int finished_books = 0;
    long long total_seconds = 0;
    long long total_pages = 0;
    long long timed_pages = 0;
    long long today_seconds = 0;
    long long today_pages = 0;
    long long week_seconds = 0;
    long long week_pages = 0;
    int streak_days = 0;
    double avg_session_min = 0.0;
    double pages_per_min = 0.0;
    long long daily_secs[7] = {0, 0, 0, 0, 0, 0, 0}; // oldest..today
    char daily_labels[7][4] = {"M", "T", "W", "T", "F", "S", "S"};
};

struct Rect {
    int x = 0, y = 0, w = 0, h = 0;
    bool contains(int px, int py) const {
        return px >= x && px < x + w && py >= y && py < y + h;
    }
};

static ifont *f_hdr = nullptr;
static ifont *f_title = nullptr;
static ifont *f_med = nullptr;
static ifont *f_small = nullptr;
static ifont *f_tiny = nullptr;
static ifont *f_label = nullptr;

static std::vector<BookItem> all_books;
static std::vector<std::string> categories;
static std::vector<int> cat_book_indices;
static GlobalStats g_stats;

static int cat_index = 0;
static int gallery_page = 0;
static bool show_detail_view = false;
static int selected_book_idx = 0;
static std::string g_detail_synopsis;
static long long g_detail_synopsis_id = -1;
static int g_desc_scroll_line = 0;
static int g_desc_max_scroll = 0;
static Rect r_desc_box;
static bool g_data_loaded = false;
static bool g_year_dirty = true;
static bool g_month_dirty = true;
static int g_dbg_loads = 0;

static int g_quote_idx = 0;

// Multi-page swipe navigation (0=Home Bookshelf, 1=Streak, 2=Calendar, 3=Year)
static int g_page = 0;
static int g_stats_year = 2026;
static int g_cal_year = 2026;
static int g_cal_month = 12;
static int ptr_down_x = 0;
static int ptr_down_y = 0;
static int ptr_last_x = 0;
static int ptr_last_y = 0;

static Rect r_cal_prev, r_cal_next;
static Rect r_detail_back;
static Rect r_cal_days[31];
static Rect r_year_rows[12];
static Rect r_popup_box, r_popup_close, r_popup_prev, r_popup_next;
static int g_cal_popup_day = 0;      // 1..31, 0=closed
static int g_year_popup_month = 0;   // 1..12, 0=closed
static int g_popup_scroll = 0;
static int g_popup_max_scroll = 0;

struct BsYearStats {
    int year = 2026;
    int days = 365;
    int start_weekday = 0; // 0=Mon..6=Sun
    unsigned char heat[366] = {0}; // 0=none, 1=read, 2=finished
    int days_read = 0;
    int current_streak = 0;
    int best_streak = 0;
    int best_start_month = 0;
    int best_start_day = 0;
};

struct BsBookRef {
    long long book_id = 0;
    std::string fast_hash;
    std::string title;
    std::string cover_key;
    std::string date_str;
    long long seconds = 0;
    int book_idx = -1; // index into all_books, -1 if not found
};

struct BsMonthStats {
    int year = 2026;
    int month = 12;
    int days = 31;
    int first_weekday = 0; // 0=Mon..6=Sun
    std::vector<BsBookRef> day_books[31];
};

struct BsYearBooks {
    int year = 2026;
    int total = 0;
    std::vector<BsBookRef> month_books[12];
};

static BsYearStats g_year_stats;
static BsMonthStats g_cal_stats;
static BsYearBooks g_year_books;
static std::map<std::string, ibitmap *> g_mini_covers;

static void clear_mini_covers() {
    for (auto &kv : g_mini_covers) {
        if (kv.second) std::free(kv.second);
    }
    g_mini_covers.clear();
}

static const char *kMonthShort[12] = {"Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec"};
static const char *kMonthFull[12] = {"January","February","March","April","May","June","July","August","September","October","November","December"};
static const char *kMonthUpper[12] = {"JANUARY","FEBRUARY","MARCH","APRIL","MAY","JUNE","JULY","AUGUST","SEPTEMBER","OCTOBER","NOVEMBER","DECEMBER"};
static const char *kWdayShort[7] = {"Mon","Tue","Wed","Thu","Fri","Sat","Sun"};

static std::unordered_map<std::string, int> g_book_hash_map;
static std::unordered_map<long long, int> g_book_id_map;

static int find_book_idx_by_id_or_title(long long bid, const std::string &title, const std::string &fh = "") {
    if (!fh.empty()) {
        auto it = g_book_hash_map.find(trim_lower(fh));
        if (it != g_book_hash_map.end()) return it->second;
    }
    if (bid > 0) {
        auto it = g_book_id_map.find(bid);
        if (it != g_book_id_map.end()) return it->second;
    }
    std::string needle = trim_lower(title);
    if (needle.empty()) return -1;
    for (int i = 0; i < static_cast<int>(all_books.size()); ++i) {
        if (trim_lower(all_books[i].title) == needle) return i;
    }
    // Loose fallback: ignore ISBN prefixes
    std::string cneedle = trim_lower(title);
    size_t p = cneedle.find('_');
    if (p >= 10 && p <= 16 && p + 1 < cneedle.size()) cneedle = cneedle.substr(p + 1);
    for (int i = 0; i < static_cast<int>(all_books.size()); ++i) {
        std::string cand = trim_lower(all_books[i].title);
        size_t cp = cand.find('_');
        if (cp >= 10 && cp <= 16 && cp + 1 < cand.size()) cand = cand.substr(cp + 1);
        if (cand == cneedle) return i;
    }
    return -1;
}

static void dbg_log(const char *) {
    // Diagnostic file logging disabled for production performance & flash longevity
}

static std::vector<long long> g_lru_hero;
static std::vector<long long> g_lru_gal;
static std::vector<long long> g_lru_thumb;

static void free_all_covers() {
    for (auto &b : all_books) {
        if (b.cover_hero && b.cover_hero != b.cover_thumb && b.cover_hero != b.cover_gal) {
            std::free(b.cover_hero);
        }
        if (b.cover_gal && b.cover_gal != b.cover_thumb) {
            std::free(b.cover_gal);
        }
        if (b.cover_thumb) {
            std::free(b.cover_thumb);
        }
        b.cover_hero = nullptr;
        b.cover_thumb = nullptr;
        b.cover_gal = nullptr;
        b.cover_hero_tried = false;
        b.cover_thumb_tried = false;
        b.cover_gal_tried = false;
    }
    g_lru_hero.clear();
    g_lru_gal.clear();
    g_lru_thumb.clear();
    clear_mini_covers();
}

static long long ptr_down_ms = 0;

static Rect r_hero_cover;
static Rect r_hero_reload;
static Rect r_quote_box;
static Rect r_detail_rel[3];
static int g_detail_rel_count[3] = {0, 0, 0};
static int g_detail_syn_y = 964;
static Rect r_cat_label_btn;

// Category Picker Popup state (tap "ALL BOOKS v" in Home header)
struct CatEntry {
    std::string key;
    std::string label;
    int count = 0;
};
static std::vector<CatEntry> g_cat_main;
static std::vector<CatEntry> g_cat_status;
static std::vector<CatEntry> g_cat_genre;
static std::vector<CatEntry> g_cat_series;
static std::vector<CatEntry> g_cat_authors;
static std::vector<CatEntry> g_cat_favs;
static std::vector<CatEntry> g_collections;
static std::string g_active_cat_key = "ALL BOOKS";
static std::string g_active_cat_label = "ALL BOOKS";
static bool show_filter_menu = false;
static int g_sort_mode = 0;    // 0=Last Read, 1=Added, 2=Title A-Z, 3=Author
static int g_fhub_sort_lbl_y = 0;
static Rect r_fhub_close, r_fhub_search, r_fhub_search_clear;
static Rect r_fhub_status[6];
static Rect r_fhub_lib[4];
static Rect r_fhub_sort[4];
static int g_list_kind = 0;    // 0=closed, 1=Genre, 2=Series, 3=Author, 5=Collections
static int g_catlist_page = 0;
static Rect r_catlist_rows[12];

// Book detail / collection popup & search state
static bool show_coll_popup = false;
static char g_coll_input[128] = "";
static char g_search_query[128] = "";
static Rect r_search_btn;
static Rect r_stats_btn;
static Rect r_stats_back;
static Rect r_coll_box, r_coll_close, r_coll_input_box, r_coll_add_btn;
static Rect r_coll_rows[8];

// Sync & Maintenance options popup state (tap Sync icon button on Home)
static Rect r_books_badge;
static int g_sync_state = 0; // 0=closed, 1=options picker
static bool g_sync_opt_state = true;
static bool g_sync_opt_books = false;
static bool g_sync_opt_cleanup = true;
static bool g_sync_opt_covers = false;
static Rect r_sync_box, r_sync_opts[4];
static Rect r_sync_primary, r_sync_cancel;
static Rect r_update_btn;
static Rect r_update_box, r_update_row_check, r_update_row_install;
static Rect r_update_btn_left, r_update_btn_right;
// 0=closed, 1=entry (check / install row), 4=changelog (other states use native InkView dialogs)
static int g_update_state = 0;
static bool g_update_available = false;
static bool g_update_from_cache = false;
static mylib_update_info g_update_info{};
static char g_update_last_checked[64] = "";
static volatile int g_update_cancelled = 0;
static bool g_update_in_progress = false;
static int g_update_last_error_kind = 1; // 1=check, 2=install
static Rect r_view_close, r_gal_prev, r_gal_next;
static Rect r_gal_slots[12];

// Lightweight file signature for live DB auto-refresh
struct DbSig {
    long long mtime = 0;
    long long size = 0;
    bool operator!=(const DbSig &o) const { return mtime != o.mtime || size != o.size; }
};
static DbSig last_sigs[4];
static bool use_soft_update = false;
static int g_soft_refresh_count = 0;

static void eink_flush(bool force_full = false) {
    if (force_full || g_soft_refresh_count >= 20) {
        g_soft_refresh_count = 0;
        use_soft_update = false;
        FullUpdate();
    } else {
        g_soft_refresh_count++;
        use_soft_update = false;
        SoftUpdate();
    }
}

static DbSig get_file_sig(const char *path) {
    struct stat st{};
    if (stat(path, &st) == 0) {
        return {static_cast<long long>(st.st_mtime), static_cast<long long>(st.st_size)};
    }
    return {0, 0};
}

static int check_db_changed_mask() {
    static const char *paths[4] = {
        "/mnt/ext1/system/explorer-3/explorer-3.db",
        "/mnt/ext1/system/explorer-3/explorer-3.db-wal",
        "/mnt/ext1/system/pbreadstats/readstat.db",
        "/mnt/ext1/system/pbreadstats/readstat.db-wal",
    };
    int mask = 0;
    for (int i = 0; i < 4; ++i) {
        DbSig s = get_file_sig(paths[i]);
        if (s != last_sigs[i]) {
            last_sigs[i] = s;
            mask |= (i < 2) ? 1 : 2; // bit 0: explorer-3, bit 1: readstat
        }
    }
    return mask;
}

static bool check_db_changed() {
    return check_db_changed_mask() != 0;
}

static std::string format_duration(long long secs) {
    if (secs <= 0) return "0m";
    long long mins = secs / 60;
    long long hrs = mins / 60;
    mins %= 60;
    char buf[32];
    if (hrs > 0) std::snprintf(buf, sizeof(buf), "%lldh%02lldm", hrs, mins);
    else std::snprintf(buf, sizeof(buf), "%lld min", mins);
    return buf;
}

static std::string upper_str(std::string s) {
    for (char &c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

#include "db_library.h"
static void touch_cover_lru(std::vector<long long> &lru, long long book_id, size_t max_cap, int mode) {
    if (book_id <= 0) return;
    for (size_t i = 0; i < lru.size(); ++i) {
        if (lru[i] == book_id) {
            lru.erase(lru.begin() + static_cast<long>(i));
            break;
        }
    }
    lru.push_back(book_id);
    while (lru.size() > max_cap) {
        long long evict_id = lru.front();
        lru.erase(lru.begin());
        auto it = g_book_id_map.find(evict_id);
        if (it != g_book_id_map.end()) {
            BookItem &eb = all_books[it->second];
            ibitmap *&eslot = (mode == 1) ? eb.cover_hero : ((mode == 2) ? eb.cover_gal : eb.cover_thumb);
            bool &etried = (mode == 1) ? eb.cover_hero_tried : ((mode == 2) ? eb.cover_gal_tried : eb.cover_thumb_tried);
            if (eslot) {
                bool shared = (mode != 1 && eslot == eb.cover_hero) ||
                              (mode != 2 && eslot == eb.cover_gal) ||
                              (mode != 0 && eslot == eb.cover_thumb);
                if (!shared) std::free(eslot);
                eslot = nullptr;
            }
            etried = false;
        }
    }
}

static ibitmap *ensure_book_cover(BookItem &b, int mode, int tw, int th) {
    // mode: 0 = shelf thumb, 1 = hero, 2 = gallery
    ibitmap *&slot = (mode == 1) ? b.cover_hero : ((mode == 2) ? b.cover_gal : b.cover_thumb);
    bool &tried = (mode == 1) ? b.cover_hero_tried : ((mode == 2) ? b.cover_gal_tried : b.cover_thumb_tried);
    std::vector<long long> &lru = (mode == 1) ? g_lru_hero : ((mode == 2) ? g_lru_gal : g_lru_thumb);
    const size_t cap = (mode == 1) ? 4 : ((mode == 2) ? 48 : 64);
    if (tried) {
        if (slot) touch_cover_lru(lru, b.id, cap, mode);
        return slot;
    }
    tried = true;
    if (!b.fast_hash.empty() || !b.resource_id.empty()) {
        slot = find_cached_cover(b.fast_hash, b.resource_id, b.storage_id, tw, th);
        if (slot) touch_cover_lru(lru, b.id, cap, mode);
    }
    return slot;
}

static void update_category_books() {
    cat_book_indices.clear();
    if (g_active_cat_key.empty()) g_active_cat_key = "ALL BOOKS";
    const std::string &cat = g_active_cat_key;
    bool is_series = cat.rfind("SERIES: ", 0) == 0;
    bool is_author = cat.rfind("AUTHOR: ", 0) == 0;
    bool is_coll = cat.rfind("COLLECTION: ", 0) == 0;
    std::string target = is_series ? cat.substr(8) : (is_author ? cat.substr(8) : (is_coll ? cat.substr(12) : cat));

    for (int i = 0; i < static_cast<int>(all_books.size()); ++i) {
        const BookItem &b = all_books[i];
        if (cat == "ALL BOOKS" || cat == "RECENTLY ADDED") {
            cat_book_indices.push_back(i);
        } else if (cat == "FAVORITE") {
            if (b.favorite) cat_book_indices.push_back(i);
        } else if (is_coll) {
            for (const auto &cn : b.collections) {
                if (upper_str(cn) == target) {
                    cat_book_indices.push_back(i);
                    break;
                }
            }
        } else if (cat == "RECENTLY READ") {
            if (b.opentime > 0) cat_book_indices.push_back(i);
        } else if (cat == "READING") {
            if (b.cpage > 0 && !b.completed) cat_book_indices.push_back(i);
        } else if (cat == "UNREAD") {
            if (b.opentime == 0 && b.cpage == 0 && !b.completed) cat_book_indices.push_back(i);
        } else if (cat == "COMPLETED") {
            if (b.completed) cat_book_indices.push_back(i);
        } else if (cat == "FINISHED") {
            if (b.first_finished_ts > 0) cat_book_indices.push_back(i);
        } else if (is_series) {
            if (upper_str(b.series) == target) cat_book_indices.push_back(i);
        } else if (is_author) {
            if (upper_str(b.author) == target) cat_book_indices.push_back(i);
        } else if (upper_str(b.genre) == target) {
            cat_book_indices.push_back(i);
        }
    }
    if (is_series) {
        std::sort(cat_book_indices.begin(), cat_book_indices.end(), [](int a, int b) {
            return all_books[a].num_in_series < all_books[b].num_in_series;
        });
    } else if (g_sort_mode == 1 || (g_sort_mode == 0 && cat == "RECENTLY ADDED")) {
        std::sort(cat_book_indices.begin(), cat_book_indices.end(), [](int a, int b) {
            if (all_books[a].ts_added != all_books[b].ts_added) {
                return all_books[a].ts_added > all_books[b].ts_added;
            }
            return all_books[a].id > all_books[b].id;
        });
    } else if (g_sort_mode == 2) {
        std::sort(cat_book_indices.begin(), cat_book_indices.end(), [](int a, int b) {
            return all_books[a].title_sort_key < all_books[b].title_sort_key;
        });
    } else if (g_sort_mode == 3) {
        std::sort(cat_book_indices.begin(), cat_book_indices.end(), [](int a, int b) {
            if (all_books[a].author_sort_key != all_books[b].author_sort_key) {
                return all_books[a].author_sort_key < all_books[b].author_sort_key;
            }
            return all_books[a].title_sort_key < all_books[b].title_sort_key;
        });
    } else {
        std::sort(cat_book_indices.begin(), cat_book_indices.end(), [](int a, int b) {
            return all_books[a].opentime > all_books[b].opentime;
        });
    }
    if (g_search_query[0] != '\0') {
        std::string q = upper_str(g_search_query);
        std::vector<int> filtered;
        filtered.reserve(cat_book_indices.size());
        for (int bi : cat_book_indices) {
            const BookItem &bk = all_books[bi];
            if (upper_str(bk.title).find(q) != std::string::npos ||
                upper_str(bk.author).find(q) != std::string::npos) {
                filtered.push_back(bi);
            }
        }
        cat_book_indices.swap(filtered);
    }
}

static std::string clean_title(const std::string &s) {
    // Strip leading ISBN prefix like "9786230056062_" if present
    size_t pos = s.find('_');
    if (pos >= 10 && pos <= 16 && pos + 1 < s.size()) {
        bool all_digits = true;
        for (size_t i = 0; i < pos; ++i) {
            if (!std::isdigit(static_cast<unsigned char>(s[i]))) {
                all_digits = false;
                break;
            }
        }
        if (all_digits) return s.substr(pos + 1);
    }
    return s;
}

static std::string safe_local_book_path(const BookItem &bk) {
    if (bk.is_local && !bk.full_path.empty() && bk.full_path[0] == '/') {
        std::string clean_p = bk.full_path;
        size_t pos = 0;
        while ((pos = clean_p.find("//", pos)) != std::string::npos) {
            clean_p.erase(pos, 1);
        }
        return clean_p;
    }
    std::string fname = bk.cloud_path;
    size_t sl = fname.rfind('/');
    if (sl != std::string::npos) fname = fname.substr(sl + 1);
    if (fname.empty()) {
        std::string safe = clean_title(bk.title);
        for (char &c : safe) {
            if (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') c = '_';
        }
        std::string ext = bk.ext.empty() ? "epub" : trim_lower(bk.ext);
        fname = safe + "." + ext;
    }
    mkdir("/mnt/ext1/Books", 0755);
    return "/mnt/ext1/Books/" + fname;
}

static void invert_bitmap_if_dark(int x, int y, int w, int h) {
    typedef int (*inv_get_fn)(void);
    typedef void (*inv_area_fn)(int, int, int, int);
    static bool s_probed = false;
    static inv_get_fn s_is_inverted = nullptr;
    static inv_area_fn s_invert_area = nullptr;
    if (!s_probed) {
        s_probed = true;
        void *lib = dlopen("libinkview.so", RTLD_LAZY);
        if (lib) {
            s_is_inverted = reinterpret_cast<inv_get_fn>(dlsym(lib, "IvGetScreenModeInversion"));
            if (!s_is_inverted) {
                s_is_inverted = reinterpret_cast<inv_get_fn>(dlsym(lib, "hw_is_screen_mode_inverted"));
            }
            s_invert_area = reinterpret_cast<inv_area_fn>(dlsym(lib, "InvertArea"));
        }
    }
    if (w > 0 && h > 0 && s_is_inverted && s_invert_area && s_is_inverted() != 0) {
        s_invert_area(x, y, w, h);
    }
}

static void draw_cover(int x, int y, int w, int h, BookItem &b, int mode) {
    bool hero = (mode == 1);
    int pct = b.completed ? 100
            : ((b.npage > 0 && b.cpage >= b.npage) ? 0
            : ((b.npage > 0) ? std::min(100, b.cpage * 100 / b.npage) : 0));
    int bar_h = (pct > 0 || hero) ? (hero ? 12 : 8) : 0;
    int max_h = h - bar_h;
    ibitmap *bmp = ensure_book_cover(b, mode, w, max_h);

    // Always draw a strictly uniform card canvas so every book in a row has identical height & bottom edge
    FillArea(x, y, w, h, WHITE);
    if (bmp && bmp->width > 0 && bmp->height > 0) {
        int dx = x + (w - static_cast<int>(bmp->width)) / 2;
        int dy = y + (max_h - static_cast<int>(bmp->height)) / 2;
        if (g_dbg_loads < 12) {
            char dbuf[160];
            std::snprintf(dbuf, sizeof(dbuf), "DrawBitmap dx=%d dy=%d bmp=%ux%u d=%u box=%dx%d",
                          dx, dy, bmp->width, bmp->height, bmp->depth, w, max_h);
            dbg_log(dbuf);
        }
        DrawBitmap(dx, dy, bmp);
        invert_bitmap_if_dark(dx, dy, bmp->width, bmp->height);
        DrawRect(x, y, w, h, LGRAY);
    } else {
        FillArea(x, y, w, h, BG_COVER);
        DrawRect(x, y, w, h, MGRAY);
        DrawLine(x + 10, y, x + 10, y + h, LGRAY);
        DrawLine(x + 14, y, x + 14, y + h, WHITE);
        std::string ct = clean_title(b.title);
        SetFont(hero ? f_med : f_small, BLACK);
        DrawTextRect(x + 20, y + 24, w - 30, h / 2, ct.c_str(), ALIGN_LEFT | DOTS);
        if (!b.author.empty()) {
            SetFont(f_tiny, DGRAY);
            DrawTextRect(x + 20, y + h / 2 + 18, w - 30, 44, b.author.c_str(), ALIGN_LEFT | DOTS);
        }
        SetFont(f_tiny, BLACK);
        int ext_w = std::max(78, StringWidth(b.ext.c_str()) + 24);
        int ext_h = 34;
        DrawRect(x + 20, y + h - 56, ext_w, ext_h, DGRAY);
        DrawTextRect(x + 20, y + h - 56, ext_w, ext_h, b.ext.c_str(), ALIGN_CENTER | VALIGN_MIDDLE);
    }

    // Progress bar always anchored to the uniform bottom edge of the card
    if (bar_h > 0) {
        int by = y + h - bar_h - 1;
        FillArea(x + 1, by - 1, w - 2, bar_h + 1, WHITE);
        draw_progress_bar(x + 1, by, w - 2, bar_h, pct);
    }

    // Top-left bookmark with checkmark for permanently Finished books
    if (b.first_finished_ts > 0) {
        draw_finished_bookmark(x + (hero ? 18 : 10), y, hero);
    }

    // Favorite star badge in top-right corner (matching Home header button style)
    if (b.favorite != 0) {
        int r = hero ? 28 : 20;
        int sx = x + w - r - (hero ? 14 : 10);
        int sy = y + r + (hero ? 14 : 10);
        draw_favorite_badge(sx, sy, r);
    }

    // Bottom-right corner badge (above progress bar): Update (priority) or Cloud-only
    if (!b.pending_fast_hash.empty()) {
        int rr = hero ? 28 : 20;
        int rx = x + w - rr - (hero ? 14 : 10);
        int ry = y + h - bar_h - rr - (hero ? 14 : 10);
        draw_reload_badge(rx, ry, rr);
        if (hero) {
            r_hero_reload = {rx - rr - 14, ry - rr - 14, (rr + 14) * 2, (rr + 14) * 2};
        }
    } else {
        if (hero) {
            r_hero_reload = {0, 0, 0, 0};
        }
        if (b.is_local == 0) {
            int cr = hero ? 28 : 20;
            int cx_b = x + w - cr - (hero ? 14 : 10);
            int cy_b = y + h - bar_h - cr - (hero ? 14 : 10);
            draw_cloud_badge(cx_b, cy_b, cr);
        }
    }
}

static ibitmap *get_mini_cover_ref(const BsBookRef &ref, int tw, int th) {
    char key[128];
    if (ref.book_idx >= 0 && ref.book_idx < static_cast<int>(all_books.size())) {
        std::snprintf(key, sizeof(key), "i%lld_%dx%d", all_books[ref.book_idx].id, tw, th);
    } else if (!ref.cover_key.empty()) {
        std::snprintf(key, sizeof(key), "c%s_%dx%d", ref.cover_key.c_str(), tw, th);
    } else {
        std::snprintf(key, sizeof(key), "t%s_%dx%d", trim_lower(ref.title).substr(0, 32).c_str(), tw, th);
    }
    auto it = g_mini_covers.find(key);
    if (it != g_mini_covers.end()) return it->second;

    ibitmap *bmp = nullptr;
    if (ref.book_idx >= 0 && ref.book_idx < static_cast<int>(all_books.size())) {
        BookItem &b = all_books[ref.book_idx];
        // Fast path: reuse already-decoded cover bitmap from RAM (no disk I/O or PNG/JPEG decode)
        ibitmap *ram_src = b.cover_gal ? b.cover_gal : (b.cover_thumb ? b.cover_thumb : b.cover_hero);
        if (ram_src) {
            bmp = scale_cover_fill_8bit(ram_src, tw, th, false);
        }
        if (!bmp && (!b.fast_hash.empty() || !b.resource_id.empty())) {
            bmp = find_cached_cover(b.fast_hash, b.resource_id, b.storage_id, tw, th);
        }
    }
    // Fallback matching better-stats resolve_cover(): direct firmware cover_chache/hashed/<cover_key>.png
    if (!bmp && !ref.cover_key.empty()) {
        struct stat st{};
        char path[384];
        std::snprintf(path, sizeof(path), "/mnt/ext1/system/cover_chache/hashed/%s.png", ref.cover_key.c_str());
        if (stat(path, &st) == 0) {
            bmp = load_image_file(path, tw, th);
        }
        if (!bmp && ref.cover_key.size() > 1) {
            std::string h = ref.cover_key.substr(1);
            bmp = find_cached_cover(h, "", 1, tw, th);
        }
    }
    if (g_mini_covers.size() >= 192) {
        clear_mini_covers();
    }
    g_mini_covers[key] = bmp;
    return bmp;
}

static std::string fmt_hm_bs(long long secs) {
    if (secs <= 0) return "0 min";
    long long mins = secs / 60;
    if (mins < 1) mins = 1;
    long long hrs = mins / 60;
    mins %= 60;
    char buf[32];
    if (hrs > 0 && mins > 0) std::snprintf(buf, sizeof(buf), "%lldh %lldm", hrs, mins);
    else if (hrs > 0) std::snprintf(buf, sizeof(buf), "%lldh", hrs);
    else std::snprintf(buf, sizeof(buf), "%lld min", mins);
    return buf;
}

#include "view_stats.h"
static const std::string &get_book_synopsis(int idx) {
    if (idx < 0 || idx >= static_cast<int>(all_books.size())) {
        g_detail_synopsis.clear();
        g_detail_synopsis_id = -1;
        return g_detail_synopsis;
    }
    const BookItem &b = all_books[idx];
    if (b.id != g_detail_synopsis_id) {
        g_detail_synopsis_id = b.id;
        g_detail_synopsis.clear();
        // 1. Prefer books_impl.description column in explorer-3.db (if present)
        g_detail_synopsis = query_db_description(b.id);
        // 2. Fallback: extract <dc:description> from local EPUB
        if (g_detail_synopsis.empty() && b.is_local && !b.full_path.empty()) {
            g_detail_synopsis = extract_epub_synopsis(b.full_path);
        }
        if (g_detail_synopsis.empty()) {
            g_detail_synopsis = "No description available for this book yet.";
        }
    }
    return g_detail_synopsis;
}

static const std::vector<CatEntry> &get_cat_list_by_kind(int kind) {
    if (kind == 1) return g_cat_genre;
    if (kind == 2) return g_cat_series;
    if (kind == 3) return g_cat_authors;
    if (kind == 4) return g_cat_favs;
    if (kind == 5) return g_collections;
    return g_cat_status;
}

static int count_cat_entry_by_key(const std::vector<CatEntry> &list, const std::string &key) {
    if (key.empty()) return 0;
    int total = 0;
    for (const auto &ce : list) {
        if (ce.key == key) total += ce.count;
    }
    return total;
}

static void ensure_stats_loaded_for_page() {
    if ((g_page == 1 || g_page == 2 || g_page == 4) && g_year_dirty) {
        load_betterstats_year(g_stats_year);
        g_year_dirty = false;
    }
    if (g_page == 3 && g_month_dirty) {
        load_betterstats_month(g_cal_year, g_cal_month);
        g_month_dirty = false;
    }
}

#include "view_detail.h"
#include "view_update.h"
#include "view_home.h"
static bool g_app_visible = true;
static long long g_last_resume_draw_ms = 0;
static bool g_pending_sync_done = false;
static bool g_pending_sync_ok = false;
static bs_db_fix_result g_pending_sync_res{};
static bool g_pending_update_done = false;
static int g_pending_update_kind = 0;
static int g_pending_update_rc = -1;
static mylib_update_info g_pending_update_info{};
static char g_pending_update_err[160] = "";

static bool timed_join_worker(pthread_t thread, int timeout_ms) {
    struct timespec ts{};
    if (clock_gettime(CLOCK_REALTIME, &ts) == 0) {
        ts.tv_sec += timeout_ms / 1000;
        ts.tv_nsec += (timeout_ms % 1000) * 1000000L;
        if (ts.tv_nsec >= 1000000000L) {
            ts.tv_sec += 1;
            ts.tv_nsec -= 1000000000L;
        }
        return pthread_timedjoin_np(thread, nullptr, &ts) != ETIMEDOUT;
    }
    pthread_join(thread, nullptr);
    return true;
}

static void close_app_fonts() {
    if (f_hdr)   { CloseFont(f_hdr);   f_hdr = nullptr; }
    if (f_title) { CloseFont(f_title); f_title = nullptr; }
    if (f_med)   { CloseFont(f_med);   f_med = nullptr; }
    if (f_small) { CloseFont(f_small); f_small = nullptr; }
    if (f_tiny)  { CloseFont(f_tiny);  f_tiny = nullptr; }
    if (f_label) { CloseFont(f_label); f_label = nullptr; }
}

static void load_app_fonts() {
    close_app_fonts();
    f_hdr   = OpenFont("LiberationSans", 46, 1);
    f_title = OpenFont("LiberationSans-Bold", 48, 1);
    f_med   = OpenFont("LiberationSans", 38, 1);
    f_small = OpenFont("LiberationSans", 36, 1);
    f_tiny  = OpenFont("LiberationSans", 33, 1);
    f_label = OpenFont("LiberationSans-Bold", 31, 1);
}

static volatile int g_sync_cancelled = 0;
static bool g_sync_in_progress = false;

struct SyncWorkerState {
    std::mutex mu;
    pthread_t thread{};
    bool thread_started = false;
    bool done = false;
    int flags = 0;
    int pct = 0;
    std::string step;
    std::string last_drawn_step;
    int last_drawn_pct = -1;
    long long last_drawn_ms = 0;
    int rc = -1;
    bs_db_fix_result res{};
};

static SyncWorkerState g_sync_worker;

static void set_sync_cancelled(int v) {
    __atomic_store_n(&g_sync_cancelled, v, __ATOMIC_RELEASE);
}

static void on_sync_cancel_btn(int /*button*/) {
    set_sync_cancelled(1);
}

static void sync_worker_progress_cb(int pct, const char *step) {
    std::lock_guard<std::mutex> lk(g_sync_worker.mu);
    g_sync_worker.pct = pct;
    g_sync_worker.step = step ? step : "";
}

static void *sync_worker_thread_fn(void * /*arg*/) {
    bs_db_fix_result res{};
    int rc = bs_db_fix_run_with_flags(
        "/mnt/ext1/system/explorer-3/explorer-3.db",
        "/mnt/ext1/applications/config/pbdbfixer.json",
        "/mnt/ext1",
        g_sync_worker.flags,
        sync_worker_progress_cb,
        &res);
    {
        std::lock_guard<std::mutex> lk(g_sync_worker.mu);
        g_sync_worker.rc = rc;
        g_sync_worker.res = res;
        g_sync_worker.done = true;
    }
    return nullptr;
}

static void reload_db_views(bool clear_cover_cache = true);

static void reset_missing_cover_caches() {
    clear_cover_dir_cache();
    clear_mini_covers();
    for (auto &b : all_books) {
        if (!b.cover_hero)  b.cover_hero_tried  = false;
        if (!b.cover_thumb) b.cover_thumb_tried = false;
        if (!b.cover_gal)   b.cover_gal_tried   = false;
    }
}

static void poll_sync_worker() {
    if (!g_sync_in_progress) return;

    int pct = 0;
    std::string cur;
    bool done = false;
    int rc = -1;
    bs_db_fix_result res{};
    {
        std::lock_guard<std::mutex> lk(g_sync_worker.mu);
        pct = g_sync_worker.pct;
        cur = g_sync_worker.step;
        done = g_sync_worker.done;
        if (done) {
            rc = g_sync_worker.rc;
            res = g_sync_worker.res;
        }
    }

    if (!done) {
        if (g_app_visible && __atomic_load_n(&g_sync_cancelled, __ATOMIC_ACQUIRE) == 0) {
            bool is_cover = (cur.find("Download Missing Covers") != std::string::npos);
            long long now = now_ms();
            bool cover_tick = (is_cover && cur != g_sync_worker.last_drawn_step &&
                               (g_sync_worker.last_drawn_ms == 0 || now - g_sync_worker.last_drawn_ms >= 1200));
            bool step_changed = (!is_cover && cur != g_sync_worker.last_drawn_step);
            if (step_changed || cover_tick || pct <= 0 || pct >= 100 ||
                g_sync_worker.last_drawn_pct < 0 || pct < g_sync_worker.last_drawn_pct ||
                pct - g_sync_worker.last_drawn_pct >= 10) {
                g_sync_worker.last_drawn_step = cur;
                g_sync_worker.last_drawn_pct = pct;
                g_sync_worker.last_drawn_ms = now;
                UpdateProgressbar(cur.c_str(), pct);
            }
        }
        SetHardTimer("sync_poll", poll_sync_worker, g_app_visible ? 400 : 1500);
        return;
    }

    g_sync_worker.last_drawn_step.clear();
    g_sync_worker.last_drawn_pct = -1;
    g_sync_worker.last_drawn_ms = 0;
    if (g_sync_worker.thread_started) {
        pthread_join(g_sync_worker.thread, nullptr);
        g_sync_worker.thread_started = false;
    }
    CloseProgressbar();
    bs_db_fix_set_cancel_flag(nullptr);
    g_sync_in_progress = false;

    bool sync_ok = (rc == 0 && res.ok);
    if (!g_app_visible) {
        g_pending_sync_done = true;
        g_pending_sync_ok = sync_ok;
        g_pending_sync_res = res;
        return;
    }
    if (sync_ok) {
        g_detail_synopsis_id = -1;
        reload_db_views();
        if (res.covers_downloaded > 0) {
            reset_missing_cover_caches();
        }
        check_db_changed();
    }
    draw_ui();
    Message(sync_ok ? ICON_INFORMATION : ICON_ERROR,
            sync_ok ? "Sync Complete" : "Sync Failed",
            res.message[0] ? res.message : (sync_ok ? "Sync finished." : "Sync failed."),
            5000);
}

struct DlWorkerState {
    pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
    pthread_t thread{};
    bool thread_started = false;
    bool done = false;
    bool is_cover = false;
    bool is_update = false;
    int book_idx = -1;
    long long book_id = 0;
    std::string target_hash;
    std::string title;
    std::string out_path;
    int rc = -1;
    int pct = 0;
    std::string detail;
    char msg[128] = "";
};

static DlWorkerState g_dl_worker;
static bool g_dl_in_progress = false;
static volatile int g_dl_cancel_flag = 0;

static void on_dl_worker_progress(int pct, const char *detail) {
    pthread_mutex_lock(&g_dl_worker.mu);
    g_dl_worker.pct = pct;
    if (detail) g_dl_worker.detail = detail;
    pthread_mutex_unlock(&g_dl_worker.mu);
}

static void *dl_worker_thread_fn(void *arg) {
    (void)arg;
    std::string fhash, title, out_path;
    bool is_cover = false;
    pthread_mutex_lock(&g_dl_worker.mu);
    is_cover = g_dl_worker.is_cover;
    fhash = g_dl_worker.target_hash;
    title = g_dl_worker.title;
    out_path = g_dl_worker.out_path;
    pthread_mutex_unlock(&g_dl_worker.mu);

    char msg[128] = "";
    int rc = -1;
    if (is_cover) {
        rc = bs_download_cover_from_cloud(
            MYLIB_CONFIG_PATH, fhash.c_str(), title.c_str(),
            out_path.c_str(), msg, sizeof(msg));
    } else {
        rc = bs_download_book_from_gdrive(
            MYLIB_CONFIG_PATH, fhash.c_str(), title.c_str(),
            out_path.c_str(), on_dl_worker_progress, msg, sizeof(msg));
    }

    pthread_mutex_lock(&g_dl_worker.mu);
    g_dl_worker.rc = rc;
    std::snprintf(g_dl_worker.msg, sizeof(g_dl_worker.msg), "%s", msg);
    g_dl_worker.done = true;
    pthread_mutex_unlock(&g_dl_worker.mu);
    return nullptr;
}

static std::string compute_fast_hash_hex(const std::string &path, const std::string &fallback) {
    unsigned char digest[16] = {0};
    if (FastBookHash(path.c_str(), digest, 16) == 16) {
        static const char *kHex = "0123456789abcdef";
        std::string out(32, '0');
        for (int hi = 0; hi < 16; ++hi) {
            out[hi * 2]     = kHex[(digest[hi] >> 4) & 0xF];
            out[hi * 2 + 1] = kHex[digest[hi] & 0xF];
        }
        return out;
    }
    return fallback;
}

static std::string fix_downloaded_book_extension(const std::string &path) {
    FILE *fp = std::fopen(path.c_str(), "rb");
    if (!fp) return path;
    unsigned char hdr[5] = {0};
    size_t n = std::fread(hdr, 1, sizeof(hdr), fp);
    std::fclose(fp);
    if (n < 4) return path;

    size_t sl = path.rfind('/');
    size_t dot = path.rfind('.');
    if (dot == std::string::npos || (sl != std::string::npos && dot < sl)) return path;
    std::string cur_ext = trim_lower(path.substr(dot + 1));

    const char *want_ext = nullptr;
    if (n >= 5 && std::memcmp(hdr, "%PDF-", 5) == 0 && cur_ext != "pdf") {
        want_ext = "pdf";
    } else if (hdr[0] == 'P' && hdr[1] == 'K' && hdr[2] == 0x03 && hdr[3] == 0x04 && cur_ext == "pdf") {
        want_ext = "epub";
    }
    if (!want_ext) return path;

    std::string new_path = path.substr(0, dot + 1) + want_ext;
    if (new_path != path && std::rename(path.c_str(), new_path.c_str()) == 0) {
        return new_path;
    }
    return path;
}

static void poll_dl_worker() {
    if (!g_dl_in_progress) return;
    bool done = false;
    bool is_cover = false;
    bool is_update = false;
    int idx = -1;
    long long bid = 0;
    int rc = -1;
    int pct = 0;
    std::string detail, out_p, target_hash;
    char msg[128] = "";

    pthread_mutex_lock(&g_dl_worker.mu);
    done = g_dl_worker.done;
    is_cover = g_dl_worker.is_cover;
    is_update = g_dl_worker.is_update;
    idx = g_dl_worker.book_idx;
    bid = g_dl_worker.book_id;
    rc = g_dl_worker.rc;
    pct = g_dl_worker.pct;
    detail = g_dl_worker.detail;
    out_p = g_dl_worker.out_path;
    target_hash = g_dl_worker.target_hash;
    std::snprintf(msg, sizeof(msg), "%s", g_dl_worker.msg);
    pthread_mutex_unlock(&g_dl_worker.mu);

    if (!done) {
        if (g_app_visible && !is_cover && !detail.empty()) {
            UpdateProgressbar(detail.c_str(), pct);
        }
        SetHardTimer("dl_poll", poll_dl_worker, g_app_visible ? 150 : 1200);
        return;
    }

    if (g_dl_worker.thread_started) {
        pthread_join(g_dl_worker.thread, nullptr);
        g_dl_worker.thread_started = false;
    }
    CloseProgressbar();
    bs_db_fix_set_cancel_flag(nullptr);
    g_dl_in_progress = false;

    if (is_cover) {
        if (rc == 0 && idx >= 0 && idx < static_cast<int>(all_books.size()) && all_books[idx].id == bid) {
            BookItem &bk = all_books[idx];
            clear_cover_dir_cache();
            clear_mini_covers();
            if (bk.cover_hero && bk.cover_hero != bk.cover_thumb && bk.cover_hero != bk.cover_gal) std::free(bk.cover_hero);
            if (bk.cover_gal && bk.cover_gal != bk.cover_thumb) std::free(bk.cover_gal);
            if (bk.cover_thumb) std::free(bk.cover_thumb);
            bk.cover_hero = nullptr;
            bk.cover_thumb = nullptr;
            bk.cover_gal = nullptr;
            bk.cover_hero_tried = false;
            bk.cover_thumb_tried = false;
            bk.cover_gal_tried = false;
        }
        draw_ui();
        if (rc != 0) {
            Message(ICON_ERROR, "Download Cover", msg[0] ? msg : "Cover download failed", 3000);
        }
        return;
    }

    if (rc == 0 && idx >= 0 && idx < static_cast<int>(all_books.size()) && all_books[idx].id == bid) {
        BookItem &b = all_books[idx];
        out_p = fix_downloaded_book_extension(out_p);
        std::string real_hash = compute_fast_hash_hex(out_p, is_update ? target_hash : b.fast_hash);
        if (is_update && !target_hash.empty() && trim_lower(real_hash) != trim_lower(target_hash)) {
            draw_ui();
            Message(ICON_ERROR, "Update Mismatch",
                    "Downloaded file does not match synced book version. Run Sync Book Metadata and retry.", 4000);
            return;
        }
        if (bs_register_local_book_file(MYLIB_EXPLORER_DB, b.id, real_hash.c_str(), out_p.c_str()) != 0) {
            draw_ui();
            Message(ICON_ERROR, "Database Error", "Could not register downloaded book.", 3500);
            return;
        }
        bool hash_changed = (!real_hash.empty() && trim_lower(real_hash) != trim_lower(b.fast_hash));
        if (is_update || hash_changed) {
            if (bs_apply_book_file_update(MYLIB_EXPLORER_DB, b.id, b.fast_hash.c_str(), real_hash.c_str()) != 0) {
                reload_db_views();
                draw_ui();
                Message(ICON_ERROR, "Database Error", "Could not apply book file update.", 3500);
                return;
            }
            if (!b.fast_hash.empty()) g_book_hash_map.erase(trim_lower(b.fast_hash));
            b.fast_hash = real_hash;
            b.pending_fast_hash.clear();
            g_book_hash_map[trim_lower(b.fast_hash)] = idx;
            if (hash_changed && !is_update) {
                clear_cover_dir_cache();
                clear_mini_covers();
                if (b.cover_hero && b.cover_hero != b.cover_thumb && b.cover_hero != b.cover_gal) std::free(b.cover_hero);
                if (b.cover_gal && b.cover_gal != b.cover_thumb) std::free(b.cover_gal);
                if (b.cover_thumb) std::free(b.cover_thumb);
                b.cover_hero = nullptr;
                b.cover_thumb = nullptr;
                b.cover_gal = nullptr;
                b.cover_hero_tried = false;
                b.cover_thumb_tried = false;
                b.cover_gal_tried = false;
            }
        }
        b.full_path = out_p;
        b.is_local = 1;
        if (is_update) {
            reload_db_views();
            check_db_changed();
            draw_ui();
        } else {
            draw_ui();
            OpenBook(out_p.c_str(), "", 0);
        }
    } else {
        draw_ui();
        if (msg[0]) {
            Message(ICON_ERROR, is_update ? "Update Failed" : "Download Failed", msg, 3500);
        }
    }
}

static void on_dl_pb_cancel(int button) {
    (void)button;
    __atomic_store_n(&g_dl_cancel_flag, 1, __ATOMIC_RELEASE);
}

static void start_book_download_async(int idx, const char *target_hash,
                                      const char *dlg_title, const char *init_msg,
                                      bool is_update) {
    if (g_dl_in_progress || g_sync_in_progress || g_update_in_progress) return;
    if (idx < 0 || idx >= static_cast<int>(all_books.size())) return;
    if (!require_network()) {
        draw_ui();
        return;
    }
    BookItem &b = all_books[idx];
    std::string out_p = safe_local_book_path(b);
    __atomic_store_n(&g_dl_cancel_flag, 0, __ATOMIC_RELEASE);
    bs_db_fix_set_cancel_flag(&g_dl_cancel_flag);
    pthread_mutex_lock(&g_dl_worker.mu);
    g_dl_worker.done = false;
    g_dl_worker.is_cover = false;
    g_dl_worker.is_update = is_update;
    g_dl_worker.book_idx = idx;
    g_dl_worker.book_id = b.id;
    g_dl_worker.target_hash = (target_hash && *target_hash) ? target_hash : b.fast_hash;
    g_dl_worker.title = b.title;
    g_dl_worker.out_path = out_p;
    g_dl_worker.rc = -1;
    g_dl_worker.pct = 0;
    g_dl_worker.detail = init_msg ? init_msg : "Connecting to Google Drive...";
    g_dl_worker.msg[0] = '\0';
    pthread_mutex_unlock(&g_dl_worker.mu);

    g_dl_in_progress = true;
    OpenProgressbar(ICON_INFORMATION, dlg_title, init_msg ? init_msg : "Connecting to Google Drive...", 0, on_dl_pb_cancel);
    if (pthread_create(&g_dl_worker.thread, nullptr, dl_worker_thread_fn, nullptr) == 0) {
        g_dl_worker.thread_started = true;
        SetHardTimer("dl_poll", poll_dl_worker, 150);
    } else {
        g_dl_in_progress = false;
        bs_db_fix_set_cancel_flag(nullptr);
        CloseProgressbar();
        Message(ICON_ERROR, is_update ? "Update Failed" : "Download Failed", "Could not start download thread", 3000);
    }
}

static void open_book_idx(int idx) {
    if (g_dl_in_progress || g_sync_in_progress || g_update_in_progress) return;
    if (idx < 0 || idx >= static_cast<int>(all_books.size())) return;
    BookItem &b = all_books[idx];

    if (!b.pending_fast_hash.empty()) {
        start_book_download_async(idx, b.pending_fast_hash.c_str(),
                                  "UPDATE BOOK", "Updating book from Google Drive...", true);
        return;
    }

    std::string clean_path = b.full_path;
    size_t pos = 0;
    while ((pos = clean_path.find("//", pos)) != std::string::npos) {
        clean_path.erase(pos, 1);
    }

    struct stat st{};
    int local_ok = (!clean_path.empty() && stat(clean_path.c_str(), &st) == 0) ? 1 : 0;
    if (local_ok) {
        OpenBook(clean_path.c_str(), "", 0);
        return;
    }

    int choice = DialogSynchro(
        ICON_QUESTION,
        "DOWNLOAD BOOK",
        "File is not on this device.\nDownload from Google Drive?",
        "Download", "Cancel", nullptr);
    if (choice != 1) return;
    start_book_download_async(idx, b.fast_hash.c_str(), "DOWNLOAD BOOK",
                              "Connecting to Google Drive...", false);
}

static void run_cover_download_action() {
    if (g_dl_in_progress || g_sync_in_progress || g_update_in_progress) return;
    if (!require_network()) {
        draw_ui();
        return;
    }
    if (selected_book_idx < 0 || selected_book_idx >= static_cast<int>(all_books.size())) {
        Message(ICON_ERROR, "Download Cover", "No book selected", 2500);
        return;
    }
    BookItem &bk = all_books[selected_book_idx];
    if (bk.fast_hash.empty()) {
        Message(ICON_ERROR, "Download Cover", "Missing book fast_hash", 2500);
        return;
    }

    char out_p[384];
    std::snprintf(out_p, sizeof(out_p),
                  "/mnt/ext1/system/cover_chache/hashed/1%s.png",
                  bk.fast_hash.c_str());

    __atomic_store_n(&g_dl_cancel_flag, 0, __ATOMIC_RELEASE);
    bs_db_fix_set_cancel_flag(&g_dl_cancel_flag);
    pthread_mutex_lock(&g_dl_worker.mu);
    g_dl_worker.done = false;
    g_dl_worker.is_cover = true;
    g_dl_worker.book_idx = selected_book_idx;
    g_dl_worker.book_id = bk.id;
    g_dl_worker.target_hash = bk.fast_hash;
    g_dl_worker.title = bk.title;
    g_dl_worker.out_path = out_p;
    g_dl_worker.rc = -1;
    g_dl_worker.pct = 30;
    g_dl_worker.detail = "Downloading cover...";
    g_dl_worker.msg[0] = '\0';
    pthread_mutex_unlock(&g_dl_worker.mu);

    g_dl_in_progress = true;
    OpenProgressbar(ICON_INFORMATION, "DOWNLOAD COVER", "Downloading cover...", 30, on_dl_pb_cancel);
    if (pthread_create(&g_dl_worker.thread, nullptr, dl_worker_thread_fn, nullptr) == 0) {
        g_dl_worker.thread_started = true;
        SetHardTimer("dl_poll", poll_dl_worker, 150);
    } else {
        g_dl_in_progress = false;
        bs_db_fix_set_cancel_flag(nullptr);
        CloseProgressbar();
        Message(ICON_ERROR, "Download Cover", "Could not start download thread", 3000);
    }
}

static void cover_menu_handler(int index) {
    if (index == 1) {
        toggle_book_favorite(selected_book_idx);
        draw_ui();
    } else if (index == 2) {
        show_coll_popup = true;
        g_coll_input[0] = '\0';
        draw_ui();
    } else if (index == 4) {
        run_cover_download_action();
    }
}

static void open_native_cover_menu(int x, int y) {
    bool is_fav = (selected_book_idx >= 0 &&
                   selected_book_idx < static_cast<int>(all_books.size()) &&
                   all_books[selected_book_idx].favorite != 0);
    static char s_fav_label[48];
    static char s_hdr[] = "BOOK OPTIONS";
    static char s_coll[] = "Add to Collection";
    static char s_dl[] = "Download Cover";
    std::snprintf(s_fav_label, sizeof(s_fav_label), "%s",
                  is_fav ? "Remove from Favorite" : "Add to Favorite");
    static imenu menu[6];
    menu[0] = {ITEM_HEADER,    0, s_hdr,       nullptr};
    menu[1] = {ITEM_ACTIVE,    1, s_fav_label, nullptr};
    menu[2] = {ITEM_ACTIVE,    2, s_coll,      nullptr};
    menu[3] = {ITEM_SEPARATOR, 3, nullptr,     nullptr};
    menu[4] = {ITEM_ACTIVE,    4, s_dl,        nullptr};
    menu[5] = {0,              0, nullptr,     nullptr};
    OpenMenu(menu, 0, x, y, cover_menu_handler);
}

static void open_category_list_view(int kind) {
    const auto &list = get_cat_list_by_kind(kind);
    if (list.empty()) {
        Message(ICON_INFORMATION, "Filter & Browse", "No items available.", 2000);
        return;
    }
    g_list_kind = kind;
    g_catlist_page = 0;
    for (int i = 0; i < static_cast<int>(list.size()); ++i) {
        if (list[i].key == g_active_cat_key) {
            g_catlist_page = i / 12;
            break;
        }
    }
    draw_ui();
}

static void apply_quick_category(const std::string &key, const std::string &label) {
    g_active_cat_key = key;
    g_active_cat_label = label;
    for (size_t ci = 0; ci < categories.size(); ++ci) {
        if (categories[ci] == g_active_cat_key) { cat_index = static_cast<int>(ci); break; }
    }
    gallery_page = 0;
    update_category_books();
    draw_ui();
}

static void redraw_detail_desc_partial() {
    int W = ScreenWidth();
    int H = ScreenHeight();
    if (W <= 0 || W > 2000) W = 1264;
    if (H <= 0 || H > 2000) H = 1680;
    int PH = PanelHeight();
    if (PH < 60 || PH > 140) PH = 96;
    int dock_y = (H - PH) - 16;
    int syn_y = g_detail_syn_y;
    draw_detail_desc_section(W, dock_y, selected_book_idx, syn_y);
    PartialUpdate(52, syn_y, W - 88, std::max(0, dock_y - syn_y - 46));
}

static void redraw_home_quote_partial() {
    if (r_quote_box.w <= 0 || r_quote_box.h <= 0) return;
    int W = ScreenWidth();
    if (W <= 0 || W > 2000) W = 1264;
    draw_home_quote_section(W, r_quote_box.y, r_quote_box.h);
    PartialUpdate(r_quote_box.x, r_quote_box.y, r_quote_box.w, r_quote_box.h);
}

static void redraw_coll_popup_partial() {
    int W = ScreenWidth();
    int H = ScreenHeight();
    if (W <= 0 || W > 2000) W = 1264;
    if (H <= 0 || H > 2000) H = 1680;
    int PH = PanelHeight();
    if (PH < 60 || PH > 140) PH = 96;
    int dock_y = (H - PH) - 16;
    draw_collection_popup(W, dock_y);
    PartialUpdate(r_coll_box.x, r_coll_box.y, r_coll_box.w, r_coll_box.h);
}

static void redraw_sync_modal_partial() {
    int W = ScreenWidth();
    int H = ScreenHeight();
    if (W <= 0 || W > 2000) W = 1264;
    if (H <= 0 || H > 2000) H = 1680;
    int PH = PanelHeight();
    if (PH < 60 || PH > 140) PH = 96;
    int dock_y = (H - PH) - 16;
    draw_sync_options_modal(W, dock_y);
    PartialUpdate(r_sync_box.x, r_sync_box.y, r_sync_box.w, r_sync_box.h);
}

struct UpdateWorkerState {
    std::mutex mu;
    pthread_t thread{};
    bool thread_started = false;
    bool done = false;
    int kind = 0; // 1=check, 2=install
    int rc = -1;
    int phase = 0;
    int pct = 0;
    long long dlnow = 0;
    long long dltotal = 0;
    int last_drawn_phase = -1;
    int last_drawn_pct = -1;
    mylib_update_info info{};
    char err[160] = "";
};

static UpdateWorkerState g_update_worker;

static void set_update_cancelled(int v) {
    __atomic_store_n(&g_update_cancelled, v, __ATOMIC_RELEASE);
}

static void load_cached_update_on_startup() {
    mylib_update_info cached{};
    if (mylib_update_load_cache(&cached) == 0 && cached.valid) {
        g_update_info = cached;
        g_update_available = true;
        g_update_from_cache = true;
        std::snprintf(g_update_last_checked, sizeof(g_update_last_checked), "%s", cached.checked_at);
    }
}

static void on_update_cancel_btn(int /*button*/) {
    set_update_cancelled(1);
}

static void start_update_check();
static void start_update_install();
static void poll_update_worker();
static void resume_refresh_once();

static void show_update_error_dialog(const char *msg, int err_kind) {
    g_update_last_error_kind = err_kind;
    g_update_state = 0;
    draw_ui();
    char body[256];
    std::snprintf(body, sizeof(body), "%s\nCurrent version %s was not modified.",
                  (msg && msg[0]) ? msg : "Unable to reach update server.",
                  MYLIB_VERSION);
    int ans = DialogSynchro(ICON_ERROR, "UPDATE FAILED", body, "Retry", "Close", nullptr);
    if (ans == 1) {
        if (err_kind == 2 && g_update_available) start_update_install();
        else start_update_check();
    }
}

static void prompt_update_restart() {
    g_update_state = 0;
    draw_ui();
    char body[192];
    std::snprintf(body, sizeof(body), "MyLib %s has been installed.\nRestart now to apply?",
                  g_update_info.version);
    int ans = DialogSynchro(ICON_QUESTION, "UPDATE INSTALLED", body, "Restart", "Later", nullptr);
    if (ans == 1) {
        if (std::system("(sleep 1; \"" MYLIB_APP_PATH "\") </dev/null >/dev/null 2>&1 &") == 0) {
            CloseApp();
        } else {
            Message(ICON_ERROR, "UPDATE FAILED", "Restart failed. Please reopen MyLib.", 4000);
        }
    }
}

static void update_worker_progress_cb(int phase, int pct, long long dlnow, long long dltotal, void * /*ud*/) {
    std::lock_guard<std::mutex> lk(g_update_worker.mu);
    g_update_worker.phase = phase;
    g_update_worker.pct = pct;
    g_update_worker.dlnow = dlnow;
    g_update_worker.dltotal = dltotal;
}

static void *update_worker_thread_fn(void * /*arg*/) {
    int kind = 0;
    mylib_update_info req{};
    {
        std::lock_guard<std::mutex> lk(g_update_worker.mu);
        kind = g_update_worker.kind;
        req = g_update_worker.info;
    }
    char err[160] = "";
    int rc = -1;
    if (kind == 1) {
        mylib_update_info out{};
        rc = mylib_update_check(MYLIB_UPDATE_MANIFEST_URL, &out, &g_update_cancelled, err, sizeof(err));
        std::lock_guard<std::mutex> lk(g_update_worker.mu);
        g_update_worker.rc = rc;
        if (rc == 0) g_update_worker.info = out;
        std::snprintf(g_update_worker.err, sizeof(g_update_worker.err), "%s", err);
        g_update_worker.done = true;
    } else if (kind == 2) {
        rc = mylib_update_download_and_install(&req, update_worker_progress_cb, nullptr, &g_update_cancelled, err, sizeof(err));
        std::lock_guard<std::mutex> lk(g_update_worker.mu);
        g_update_worker.rc = rc;
        std::snprintf(g_update_worker.err, sizeof(g_update_worker.err), "%s", err);
        g_update_worker.done = true;
    }
    return nullptr;
}

static void poll_update_worker() {
    if (!g_update_in_progress) return;
    bool done = false;
    int kind = 0, rc = -1, phase = 0, pct = 0;
    long long dlnow = 0, dltotal = 0;
    mylib_update_info out{};
    char err[160] = "";
    {
        std::lock_guard<std::mutex> lk(g_update_worker.mu);
        done = g_update_worker.done;
        kind = g_update_worker.kind;
        rc = g_update_worker.rc;
        phase = g_update_worker.phase;
        pct = g_update_worker.pct;
        dlnow = g_update_worker.dlnow;
        dltotal = g_update_worker.dltotal;
        out = g_update_worker.info;
        std::snprintf(err, sizeof(err), "%s", g_update_worker.err);
    }

    if (!done) {
        if (g_app_visible && kind == 2 && __atomic_load_n(&g_update_cancelled, __ATOMIC_ACQUIRE) == 0) {
            bool changed = (phase != g_update_worker.last_drawn_phase) ||
                           (pct <= 0) || (pct >= 100) ||
                           (g_update_worker.last_drawn_pct < 0) ||
                           (pct - g_update_worker.last_drawn_pct >= 10);
            if (changed) {
                g_update_worker.last_drawn_phase = phase;
                g_update_worker.last_drawn_pct = pct;
                char step_buf[128];
                if (phase == 0) {
                    if (dltotal > 0) {
                        std::snprintf(step_buf, sizeof(step_buf), "Downloading %s\n%lld KB of %lld KB",
                                      g_update_info.version, dlnow / 1024, dltotal / 1024);
                    } else {
                        std::snprintf(step_buf, sizeof(step_buf), "Downloading %s\nPlease wait...",
                                      g_update_info.version);
                    }
                } else if (phase == 1) {
                    std::snprintf(step_buf, sizeof(step_buf), "Verifying SHA-256\nChecking integrity...");
                } else {
                    std::snprintf(step_buf, sizeof(step_buf), "Installing update\nReplacing MyLib.app...");
                }
                UpdateProgressbar(step_buf, pct);
            }
        }
        SetHardTimer("update_poll", poll_update_worker, g_app_visible ? 500 : 1500);
        return;
    }

    g_update_worker.last_drawn_phase = -1;
    g_update_worker.last_drawn_pct = -1;
    if (g_update_worker.thread_started) {
        pthread_join(g_update_worker.thread, nullptr);
        g_update_worker.thread_started = false;
    }
    CloseProgressbar();
    g_update_in_progress = false;

    if (!g_app_visible) {
        g_pending_update_done = true;
        g_pending_update_kind = kind;
        g_pending_update_rc = rc;
        g_pending_update_info = out;
        std::snprintf(g_pending_update_err, sizeof(g_pending_update_err), "%s", err);
        return;
    }

    if (rc == -2) {
        g_update_state = 1;
        draw_ui();
        return;
    }

    if (kind == 1) {
        if (rc == 0 && out.valid) {
            std::snprintf(g_update_last_checked, sizeof(g_update_last_checked), "%s", out.checked_at);
            if (mylib_update_is_newer(&out)) {
                g_update_info = out;
                g_update_available = true;
                g_update_from_cache = false;
                g_update_state = 1; // back to Entry modal with "Install Update" row
                draw_ui();
            } else {
                g_update_available = false;
                g_update_from_cache = false;
                g_update_state = 0;
                draw_ui();
                char msg[160];
                std::snprintf(msg, sizeof(msg), "You are on the latest version (%s).", MYLIB_VERSION);
                Message(ICON_INFORMATION, "App Update", msg, 3000);
            }
        } else {
            show_update_error_dialog(err, 1);
        }
    } else if (kind == 2) {
        if (rc == 0) {
            g_update_available = false;
            g_update_from_cache = false;
            prompt_update_restart();
        } else {
            show_update_error_dialog(err, 2);
        }
    }
}

static void start_update_check() {
    if (g_update_in_progress || g_sync_in_progress) return;
    if (!require_network()) return;
    set_update_cancelled(0);
    g_update_in_progress = true;
    g_update_state = 0;
    {
        std::lock_guard<std::mutex> lk(g_update_worker.mu);
        g_update_worker.done = false;
        g_update_worker.kind = 1;
        g_update_worker.rc = -1;
        g_update_worker.last_drawn_phase = -1;
        g_update_worker.last_drawn_pct = -1;
        g_update_worker.err[0] = '\0';
    }
    draw_ui();
    OpenProgressbar(ICON_INFORMATION, "APP UPDATE",
                    "Checking for updates...\nConnecting to GitHub Releases", 15, on_update_cancel_btn);
    if (pthread_create(&g_update_worker.thread, nullptr, update_worker_thread_fn, nullptr) == 0) {
        g_update_worker.thread_started = true;
        SetHardTimer("update_poll", poll_update_worker, 500);
    } else {
        CloseProgressbar();
        g_update_in_progress = false;
        show_update_error_dialog("Failed to start update thread.", 1);
    }
}

static void start_update_install() {
    if (g_update_in_progress || g_sync_in_progress || !g_update_available || !g_update_info.valid) return;
    if (!require_network()) return;
    set_update_cancelled(0);
    g_update_in_progress = true;
    g_update_state = 0;
    {
        std::lock_guard<std::mutex> lk(g_update_worker.mu);
        g_update_worker.done = false;
        g_update_worker.kind = 2;
        g_update_worker.rc = -1;
        g_update_worker.phase = 0;
        g_update_worker.pct = 0;
        g_update_worker.dlnow = 0;
        g_update_worker.dltotal = g_update_info.size;
        g_update_worker.last_drawn_phase = -1;
        g_update_worker.last_drawn_pct = -1;
        g_update_worker.info = g_update_info;
        g_update_worker.err[0] = '\0';
    }
    draw_ui();
    char init_txt[128];
    std::snprintf(init_txt, sizeof(init_txt), "Downloading %s\nConnecting...", g_update_info.version);
    OpenProgressbar(ICON_INFORMATION, "APP UPDATE", init_txt, 0, on_update_cancel_btn);
    if (pthread_create(&g_update_worker.thread, nullptr, update_worker_thread_fn, nullptr) == 0) {
        g_update_worker.thread_started = true;
        SetHardTimer("update_poll", poll_update_worker, 500);
    } else {
        CloseProgressbar();
        g_update_in_progress = false;
        show_update_error_dialog("Failed to start installer thread.", 2);
    }
}

static void redraw_fhub_sort_partial() {
    int W = ScreenWidth();
    if (W <= 0 || W > 2000) W = 1264;
    if (g_fhub_sort_lbl_y <= 0) return;
    draw_fhub_sort_row(W, g_fhub_sort_lbl_y);
    PartialUpdate(52, g_fhub_sort_lbl_y, W - 104, 118);
}

static void reload_db_views(bool clear_cover_cache) {
    if (clear_cover_cache) {
        clear_cover_dir_cache();
    }
    long long target_id = (selected_book_idx >= 0 && selected_book_idx < static_cast<int>(all_books.size()))
        ? all_books[selected_book_idx].id : -1;
    load_data();
    if (target_id > 0) {
        auto it = g_book_id_map.find(target_id);
        if (it != g_book_id_map.end()) {
            selected_book_idx = it->second;
        } else {
            selected_book_idx = all_books.empty() ? -1 : 0;
            if (show_detail_view) show_detail_view = false;
        }
    } else if (selected_book_idx >= static_cast<int>(all_books.size())) {
        selected_book_idx = all_books.empty() ? -1 : 0;
    }
    g_year_dirty = true;
    g_month_dirty = true;
    ensure_stats_loaded_for_page();
    update_category_books();
}

static void refresh_if_db_changed() {
    if (g_sync_in_progress || g_update_in_progress || g_dl_in_progress) return;
    int mask = g_data_loaded ? check_db_changed_mask() : 3;
    if (mask != 0) {
        if (!g_data_loaded) check_db_changed_mask();
        ShowHourglass();
        reload_db_views((mask & 1) != 0);
        HideHourglass();
    }
}

static void resume_refresh_once() {
    if (!g_app_visible || g_sync_in_progress || g_update_in_progress || g_dl_in_progress) return;
    if (g_sync_state == 0 && g_update_state == 0 && !show_coll_popup && !show_filter_menu &&
        g_list_kind == 0 && g_cal_popup_day == 0 && g_year_popup_month == 0) {
        int mask = check_db_changed_mask();
        if (mask != 0) {
            ShowHourglass();
            reload_db_views((mask & 1) != 0);
            HideHourglass();
            use_soft_update = true;
            draw_ui();
        }
    }
}

static void enable_native_screen_inversion() {
    typedef void (*set_cap_fn)(int);
    void *lib = dlopen("libinkview.so", RTLD_LAZY);
    if (!lib) return;
    set_cap_fn set_cap = reinterpret_cast<set_cap_fn>(dlsym(lib, "IvSetAppCapability"));
    if (set_cap) set_cap(1); // APP_CAPABILITY_SUPPORT_SCREEN_INVERSION
}

static int main_handler(int type, int par1, int par2) {
    if ((g_sync_in_progress || g_update_in_progress || g_dl_in_progress) &&
        (type == EVT_POINTERDOWN || type == EVT_POINTERUP ||
         type == EVT_POINTERMOVE || type == EVT_KEYPRESS)) {
        return 0;
    }
    switch (type) {
    case EVT_INIT: {
        std::remove("/mnt/ext1/applications/bookshelf_cover_debug.log");
        dbg_log("EVT_INIT start");
        enable_native_screen_inversion();
        SetPanelType(1);
        SetPanelSeparatorEnabled(0);
        load_app_fonts();

        std::srand(static_cast<unsigned int>(std::time(nullptr)) ^ static_cast<unsigned int>(getpid()));
        g_quote_idx = std::rand() % kNumQuotes;
        {
            std::time_t nt = std::time(nullptr);
            std::tm *lt = std::localtime(&nt);
            if (lt) {
                g_stats_year = lt->tm_year + 1900;
                g_cal_year = g_stats_year;
                g_cal_month = lt->tm_mon + 1;
            }
        }

        load_data();
        g_year_dirty = true;
        g_month_dirty = true;
        update_category_books();
        check_db_changed();
        char buf[128];
        std::snprintf(buf, sizeof(buf), "EVT_INIT done, books=%zu", all_books.size());
        dbg_log(buf);
        break;
    }
    case EVT_SHOW:
    case EVT_FOREGROUND: {
        dbg_log("EVT_SHOW/EVT_FOREGROUND");
        bool was_hidden = !g_app_visible;
        g_app_visible = true;
        long long resume_ms = now_ms();
        if (!was_hidden && !g_pending_sync_done && !g_pending_update_done &&
            g_last_resume_draw_ms > 0 && (resume_ms - g_last_resume_draw_ms) < 250) {
            break;
        }
        if (g_sync_state == 0 && g_update_state == 0 && !g_update_in_progress && !g_sync_in_progress) {
            refresh_if_db_changed();
        }
        if (g_pending_sync_done) {
            g_pending_sync_done = false;
            bool sync_ok = g_pending_sync_ok;
            bs_db_fix_result res = g_pending_sync_res;
            if (sync_ok) {
                g_detail_synopsis_id = -1;
                reload_db_views();
                if (res.covers_downloaded > 0) {
                    reset_missing_cover_caches();
                }
                check_db_changed();
            }
            draw_ui();
            Message(sync_ok ? ICON_INFORMATION : ICON_ERROR,
                    sync_ok ? "Sync Complete" : "Sync Failed",
                    res.message[0] ? res.message : (sync_ok ? "Sync finished." : "Sync failed."),
                    5000);
        } else if (g_pending_update_done) {
            g_pending_update_done = false;
            int kind = g_pending_update_kind;
            int rc = g_pending_update_rc;
            mylib_update_info out = g_pending_update_info;
            if (rc == -2) {
                g_update_state = 1;
                draw_ui();
            } else if (kind == 1) {
                if (rc == 0 && out.valid) {
                    std::snprintf(g_update_last_checked, sizeof(g_update_last_checked), "%s", out.checked_at);
                    if (mylib_update_is_newer(&out)) {
                        g_update_info = out;
                        g_update_available = true;
                        g_update_from_cache = false;
                        g_update_state = 1;
                        draw_ui();
                    } else {
                        g_update_available = false;
                        g_update_from_cache = false;
                        g_update_state = 0;
                        draw_ui();
                        char msg[160];
                        std::snprintf(msg, sizeof(msg), "You are on the latest version (%s).", MYLIB_VERSION);
                        Message(ICON_INFORMATION, "App Update", msg, 3000);
                    }
                } else {
                    show_update_error_dialog(g_pending_update_err, 1);
                }
            } else if (kind == 2) {
                if (rc == 0) {
                    g_update_available = false;
                    g_update_from_cache = false;
                    prompt_update_restart();
                } else {
                    show_update_error_dialog(g_pending_update_err, 2);
                }
            }
        } else {
            draw_ui();
        }
        g_last_resume_draw_ms = now_ms();
        SetHardTimer("resume_refresh", resume_refresh_once, 3000);
        dbg_log("EVT_SHOW/EVT_FOREGROUND draw_ui done");
        break;
    }
    case EVT_BACKGROUND:
        g_app_visible = false;
        ClearTimer(resume_refresh_once);
        break;
    case EVT_REPAINT:
        if (g_sync_state == 0 && g_update_state == 0 &&
            !g_sync_in_progress && !g_update_in_progress && !g_dl_in_progress) {
            refresh_if_db_changed();
        }
        draw_ui();
        break;
    case EVT_KEYPRESS:
        if (par1 == KEY_BACK || par1 == KEY_HOME) {
            if (g_sync_state == 1) {
                g_sync_state = 0;
                draw_ui();
            } else if (g_update_state != 0) {
                g_update_state = 0;
                draw_ui();
            } else if (g_list_kind != 0) {
                g_list_kind = 0;
                draw_ui();
            } else if (show_filter_menu) {
                show_filter_menu = false;
                draw_ui();
            } else if (g_cal_popup_day > 0 || g_year_popup_month > 0) {
                g_cal_popup_day = 0;
                g_year_popup_month = 0;
                draw_ui();
            } else if (show_detail_view) {
                show_detail_view = false;
                draw_ui();
            } else if (g_page != 0) {
                g_page = 0;
                draw_ui();
            } else {
                OpenBook("/ebrmain/bin/bookshelf.app", "", 0);
            }
        } else if (par1 == KEY_PREV || par1 == KEY_LEFT || par1 == KEY_NEXT || par1 == KEY_RIGHT) {
            bool is_next = (par1 == KEY_NEXT || par1 == KEY_RIGHT);
            if (g_sync_state != 0 || g_update_state != 0 || show_coll_popup) {
                // Ignore page keys while modal/popup is open
            } else if (show_detail_view) {
                if (g_desc_max_scroll > 0) {
                    int step = is_next ? 3 : -3;
                    int next = std::max(0, std::min(g_desc_max_scroll, g_desc_scroll_line + step));
                    if (next != g_desc_scroll_line) {
                        g_desc_scroll_line = next;
                        redraw_detail_desc_partial();
                    }
                }
            } else if (g_list_kind != 0) {
                const auto &list = get_cat_list_by_kind(g_list_kind);
                int tp = std::max(1, static_cast<int>((list.size() + 11) / 12));
                if (is_next && g_catlist_page + 1 < tp) {
                    ++g_catlist_page;
                    draw_ui();
                } else if (!is_next && g_catlist_page > 0) {
                    --g_catlist_page;
                    draw_ui();
                }
            } else if (show_filter_menu) {
                // Ignore page keys on Filter Hub (prevents moving Home grid behind it)
            } else if (g_cal_popup_day > 0 || g_year_popup_month > 0) {
                if (g_popup_max_scroll > 0) {
                    if (is_next && g_popup_scroll < g_popup_max_scroll) {
                        ++g_popup_scroll;
                        draw_ui();
                    } else if (!is_next && g_popup_scroll > 0) {
                        --g_popup_scroll;
                        draw_ui();
                    }
                }
            } else if (g_page >= 1 && g_page <= 4) {
                g_page = is_next ? ((g_page < 4) ? g_page + 1 : 1)
                                 : ((g_page > 1) ? g_page - 1 : 4);
                draw_ui();
            } else if (g_page == 0) {
                int total_pages = std::max(1, (static_cast<int>(cat_book_indices.size()) + 11) / 12);
                if (is_next && gallery_page + 1 < total_pages) {
                    ++gallery_page;
                    draw_ui();
                } else if (!is_next && gallery_page > 0) {
                    --gallery_page;
                    draw_ui();
                }
            }
        }
        break;
    case EVT_POINTERDOWN:
        ptr_down_x = par1;
        ptr_down_y = par2;
        ptr_last_x = par1;
        ptr_last_y = par2;
        ptr_down_ms = now_ms();
        break;
    case EVT_POINTERMOVE:
        ptr_last_x = par1;
        ptr_last_y = par2;
        break;
    case EVT_POINTERLONG:
        break;
    case EVT_POINTERUP:
        // Horizontal swipe navigation between Home (0), Overview (1), Streak (2), Calendar (3), Year (4)
        if (!show_detail_view && !show_filter_menu && !show_coll_popup && g_list_kind == 0 &&
            g_sync_state == 0 && g_update_state == 0 && g_cal_popup_day == 0 && g_year_popup_month == 0) {
            int end_x = par1;
            int end_y = par2;
            if (end_x == ptr_down_x && ptr_last_x != ptr_down_x) {
                end_x = ptr_last_x;
                end_y = ptr_last_y;
            }
            int sdx = end_x - ptr_down_x;
            int sdy = end_y - ptr_down_y;
            if (std::abs(sdx) >= 80 && std::abs(sdx) * 10 > std::abs(sdy) * 12) {
                ptr_down_ms = 0;
                if (g_page == 0) {
                    int total_pages = std::max(1, static_cast<int>((cat_book_indices.size() + 11) / 12));
                    if (sdx < 0 && gallery_page + 1 < total_pages) {
                        ++gallery_page;
                        draw_ui();
                    } else if (sdx > 0 && gallery_page > 0) {
                        --gallery_page;
                        draw_ui();
                    }
                } else {
                    if (sdx < 0) {
                        g_page = (g_page < 4) ? g_page + 1 : 1;
                    } else {
                        g_page = (g_page > 1) ? g_page - 1 : 4;
                    }
                    draw_ui();
                }
                break;
            }
        }
        if (show_detail_view) {
            if (show_coll_popup) {
                if (r_coll_close.contains(par1, par2) || !r_coll_box.contains(par1, par2)) {
                    show_coll_popup = false;
                    draw_ui();
                } else if (r_coll_input_box.contains(par1, par2)) {
                    OpenKeyboard("Collection name", g_coll_input, sizeof(g_coll_input) - 1, KBD_NORMAL,
                                 [](char *text) {
                                     if (text && text != g_coll_input) {
                                         std::strncpy(g_coll_input, text, sizeof(g_coll_input) - 1);
                                         g_coll_input[sizeof(g_coll_input) - 1] = '\0';
                                     }
                                     show_coll_popup = true;
                                     draw_ui();
                                 });
                } else if (r_coll_add_btn.contains(par1, par2)) {
                    if (g_coll_input[0]) {
                        add_book_to_collection(selected_book_idx, g_coll_input);
                        g_coll_input[0] = '\0';
                        show_coll_popup = false;
                        draw_ui();
                    }
                } else {
                    for (int i = 0; i < 8 && i < static_cast<int>(g_collections.size()); ++i) {
                        if (r_coll_rows[i].contains(par1, par2)) {
                            toggle_book_collection(selected_book_idx, g_collections[i].label);
                            redraw_coll_popup_partial();
                            break;
                        }
                    }
                }
                ptr_down_ms = 0;
                break;
            }
            // Vertical swipe or tap inside DESCRIPTION to scroll long synopses
            if (g_desc_max_scroll > 0) {
                int end_y = (par2 == ptr_down_y && ptr_last_y != ptr_down_y) ? ptr_last_y : par2;
                int sdy = end_y - ptr_down_y;
                if (std::abs(sdy) >= 60) {
                    int step = (sdy < 0) ? 3 : -3;
                    int next = std::max(0, std::min(g_desc_max_scroll, g_desc_scroll_line + step));
                    if (next != g_desc_scroll_line) {
                        g_desc_scroll_line = next;
                        redraw_detail_desc_partial();
                    }
                    ptr_down_ms = 0;
                    break;
                }
                if (r_desc_box.contains(par1, par2)) {
                    int mid_y = r_desc_box.y + r_desc_box.h / 2;
                    int step = (par2 >= mid_y) ? 3 : -3;
                    int next = std::max(0, std::min(g_desc_max_scroll, g_desc_scroll_line + step));
                    if (next != g_desc_scroll_line) {
                        g_desc_scroll_line = next;
                        redraw_detail_desc_partial();
                    }
                    ptr_down_ms = 0;
                    break;
                }
            }
            if (r_detail_back.contains(par1, par2)) {
                show_detail_view = false;
                draw_ui();
                ptr_down_ms = 0;
                break;
            }
            if (r_hero_cover.contains(par1, par2)) {
                bool is_long = (ptr_down_ms > 0 && (now_ms() - ptr_down_ms) >= 600);
                if (!is_long && r_hero_reload.contains(par1, par2) &&
                    selected_book_idx >= 0 && selected_book_idx < static_cast<int>(all_books.size()) &&
                    !all_books[selected_book_idx].pending_fast_hash.empty()) {
                    BookItem &bk = all_books[selected_book_idx];
                    start_book_download_async(selected_book_idx, bk.pending_fast_hash.c_str(),
                                              "UPDATE BOOK", "Updating book from Google Drive...", true);
                } else if (is_long) {
                    open_native_cover_menu(par1, par2);
                } else {
                    open_book_idx(selected_book_idx);
                }
                ptr_down_ms = 0;
                break;
            }
            for (int ri = 0; ri < 3; ++ri) {
                if (r_detail_rel[ri].contains(par1, par2)) {
                    if (g_detail_rel_count[ri] > 1 &&
                        selected_book_idx >= 0 && selected_book_idx < static_cast<int>(all_books.size())) {
                        const BookItem &hb = all_books[selected_book_idx];
                        std::string key, label;
                        if (ri == 0 && !hb.series.empty()) {
                            key = "SERIES: " + upper_str(hb.series);
                            label = hb.series;
                        } else if (ri == 1 && !hb.author.empty()) {
                            key = "AUTHOR: " + upper_str(hb.author);
                            label = hb.author;
                        } else if (ri == 2 && !hb.genre.empty()) {
                            key = upper_str(hb.genre);
                            label = hb.genre;
                        }
                        if (!key.empty()) {
                            g_search_query[0] = '\0';
                            show_detail_view = false;
                            apply_quick_category(key, label);
                        }
                    }
                    ptr_down_ms = 0;
                    break;
                }
            }
            ptr_down_ms = 0;
            break;
        }
        if (g_page != 0) {
            // Handle Calendar / Year popup (swipe/scroll or close)
            if (g_cal_popup_day > 0 || g_year_popup_month > 0) {
                int end_x = (par1 == ptr_down_x && ptr_last_x != ptr_down_x) ? ptr_last_x : par1;
                int end_y = (par2 == ptr_down_y && ptr_last_y != ptr_down_y) ? ptr_last_y : par2;
                int sdx = end_x - ptr_down_x;
                int sdy = end_y - ptr_down_y;
                if (g_popup_max_scroll > 0 && std::abs(sdx) >= 60 && std::abs(sdx) * 10 > std::abs(sdy) * 12) {
                    if (sdx < 0 && g_popup_scroll < g_popup_max_scroll) ++g_popup_scroll;
                    else if (sdx > 0 && g_popup_scroll > 0) --g_popup_scroll;
                    draw_ui();
                } else if (g_popup_max_scroll > 0 && r_popup_prev.contains(par1, par2)) {
                    if (g_popup_scroll > 0) --g_popup_scroll;
                    draw_ui();
                } else if (g_popup_max_scroll > 0 && r_popup_next.contains(par1, par2)) {
                    if (g_popup_scroll < g_popup_max_scroll) ++g_popup_scroll;
                    draw_ui();
                } else {
                    g_cal_popup_day = 0;
                    g_year_popup_month = 0;
                    g_popup_scroll = 0;
                    draw_ui();
                }
                ptr_down_ms = 0;
                break;
            }
            if (r_stats_back.contains(par1, par2)) {
                g_page = 0;
                draw_ui();
                ptr_down_ms = 0;
                break;
            }
            if (g_page == 3) {
                if (r_cal_prev.contains(par1, par2)) {
                    if (--g_cal_month < 1) { g_cal_month = 12; --g_cal_year; }
                    load_betterstats_month(g_cal_year, g_cal_month);
                    g_month_dirty = false;
                    draw_ui();
                    ptr_down_ms = 0;
                    break;
                } else if (r_cal_next.contains(par1, par2)) {
                    if (++g_cal_month > 12) { g_cal_month = 1; ++g_cal_year; }
                    load_betterstats_month(g_cal_year, g_cal_month);
                    g_month_dirty = false;
                    draw_ui();
                    ptr_down_ms = 0;
                    break;
                }
                for (int d = 1; d <= g_cal_stats.days; ++d) {
                    if (r_cal_days[d - 1].contains(par1, par2) && !g_cal_stats.day_books[d - 1].empty()) {
                        g_cal_popup_day = d;
                        g_popup_scroll = 0;
                        draw_ui();
                        break;
                    }
                }
            } else if (g_page == 4) {
                for (int m = 0; m < 12; ++m) {
                    if (r_year_rows[m].contains(par1, par2) && !g_year_books.month_books[m].empty()) {
                        g_year_popup_month = m + 1;
                        g_popup_scroll = 0;
                        draw_ui();
                        break;
                    }
                }
            }
            ptr_down_ms = 0;
            break;
        }
        // App Update custom modals (Entry & Changelog; other states use native InkView dialogs)
        if (g_update_state != 0) {
            if (g_update_state == 1) {
                if (r_update_row_check.contains(par1, par2)) {
                    start_update_check();
                } else if (g_update_available && r_update_row_install.contains(par1, par2)) {
                    g_update_state = 4; // Show changelog before download
                    draw_ui();
                } else if (r_update_btn_right.contains(par1, par2) || !r_update_box.contains(par1, par2)) {
                    g_update_state = 0;
                    draw_ui();
                }
            } else if (g_update_state == 4) {
                if (r_update_btn_left.contains(par1, par2) || !r_update_box.contains(par1, par2)) {
                    g_update_state = 1;
                    draw_ui();
                } else if (r_update_btn_right.contains(par1, par2)) {
                    start_update_install();
                }
            }
            ptr_down_ms = 0;
            break;
        }
        // Sync & Maintenance options popup taps
        if (g_sync_state == 1) {
            if (r_sync_opts[0].contains(par1, par2)) {
                g_sync_opt_state = !g_sync_opt_state;
                redraw_sync_modal_partial();
            } else if (r_sync_opts[1].contains(par1, par2)) {
                g_sync_opt_books = !g_sync_opt_books;
                redraw_sync_modal_partial();
            } else if (r_sync_opts[2].contains(par1, par2)) {
                g_sync_opt_cleanup = !g_sync_opt_cleanup;
                redraw_sync_modal_partial();
            } else if (r_sync_opts[3].contains(par1, par2)) {
                g_sync_opt_covers = !g_sync_opt_covers;
                redraw_sync_modal_partial();
            } else if (r_sync_cancel.contains(par1, par2)) {
                g_sync_state = 0;
                draw_ui();
            } else if (r_sync_primary.contains(par1, par2)) {
                if (g_update_in_progress) {
                    ptr_down_ms = 0;
                    return 0;
                }
                int flags = 0;
                if (g_sync_opt_state) flags |= BS_SYNC_FLAG_STATE;
                if (g_sync_opt_books) flags |= BS_SYNC_FLAG_BOOKS;
                if (g_sync_opt_cleanup) flags |= BS_SYNC_FLAG_CLEANUP;
                if (g_sync_opt_covers) flags |= BS_SYNC_FLAG_COVERS;
                if (flags != 0) {
                    bool needs_net = (flags & (BS_SYNC_FLAG_STATE | BS_SYNC_FLAG_BOOKS | BS_SYNC_FLAG_COVERS)) != 0;
                    if (needs_net && !require_network()) {
                        ptr_down_ms = 0;
                        return 0;
                    }
                    g_sync_state = 0;
                    set_sync_cancelled(0);
                    g_sync_in_progress = true;
                    draw_ui();
                    bs_db_fix_set_cancel_flag(&g_sync_cancelled);
                    {
                        std::lock_guard<std::mutex> lk(g_sync_worker.mu);
                        g_sync_worker.flags = flags;
                        g_sync_worker.pct = 5;
                        g_sync_worker.step = needs_net ? "Starting online sync..." : "Starting local maintenance...";
                        g_sync_worker.last_drawn_step.clear();
                        g_sync_worker.last_drawn_pct = -1;
                        g_sync_worker.last_drawn_ms = 0;
                        g_sync_worker.done = false;
                        g_sync_worker.rc = -1;
                        g_sync_worker.res = bs_db_fix_result{};
                    }
                    OpenProgressbar(
                        ICON_INFORMATION,
                        "SYNC & MAINTENANCE",
                        needs_net ? "Starting online sync..." : "Starting local maintenance...",
                        5, on_sync_cancel_btn);

                    if (pthread_create(&g_sync_worker.thread, nullptr, sync_worker_thread_fn, nullptr) == 0) {
                        g_sync_worker.thread_started = true;
                        SetHardTimer("sync_poll", poll_sync_worker, 400);
                    } else {
                        bs_db_fix_result res{};
                        int rc = bs_db_fix_run_with_flags(
                            "/mnt/ext1/system/explorer-3/explorer-3.db",
                            "/mnt/ext1/applications/config/pbdbfixer.json",
                            "/mnt/ext1",
                            flags,
                            nullptr,
                            &res);
                        CloseProgressbar();
                        bs_db_fix_set_cancel_flag(nullptr);
                        g_sync_in_progress = false;
                        bool sync_ok = (rc == 0 && res.ok);
                        if (sync_ok) {
                            g_detail_synopsis_id = -1;
                            reload_db_views();
                            if (res.covers_downloaded > 0) {
                                reset_missing_cover_caches();
                            }
                            check_db_changed();
                        }
                        draw_ui();
                        Message(sync_ok ? ICON_INFORMATION : ICON_ERROR,
                                sync_ok ? "Sync Complete" : "Sync Failed",
                                res.message[0] ? res.message : (sync_ok ? "Sync finished." : "Sync failed."),
                                5000);
                    }
                }
            }
            ptr_down_ms = 0;
            break;
        }
        // Full-screen Category List view (Genres / Series / Authors / Collections)
        if (g_list_kind != 0) {
            const auto &list = get_cat_list_by_kind(g_list_kind);
            int total_items = static_cast<int>(list.size());
            int total_pages = std::max(1, (total_items + 11) / 12);
            int end_x = (par1 == ptr_down_x && ptr_last_x != ptr_down_x) ? ptr_last_x : par1;
            int end_y = (par2 == ptr_down_y && ptr_last_y != ptr_down_y) ? ptr_last_y : par2;
            int sdx = end_x - ptr_down_x;
            int sdy = end_y - ptr_down_y;
            if (std::abs(sdx) >= 80 && std::abs(sdx) * 10 > std::abs(sdy) * 12) {
                if (sdx < 0 && g_catlist_page + 1 < total_pages) { ++g_catlist_page; draw_ui(); }
                else if (sdx > 0 && g_catlist_page > 0) { --g_catlist_page; draw_ui(); }
                ptr_down_ms = 0;
                break;
            }
            if (r_view_close.contains(par1, par2)) {
                g_list_kind = 0;
                draw_ui();
            } else if (r_gal_prev.contains(par1, par2) && g_catlist_page > 0) {
                --g_catlist_page;
                draw_ui();
            } else if (r_gal_next.contains(par1, par2) && g_catlist_page + 1 < total_pages) {
                ++g_catlist_page;
                draw_ui();
            } else {
                bool is_long = (ptr_down_ms > 0 && (now_ms() - ptr_down_ms) >= 600);
                int start = g_catlist_page * 12;
                for (int i = 0; i < 12; ++i) {
                    if (r_catlist_rows[i].contains(par1, par2) && start + i < total_items) {
                        const CatEntry ce = list[start + i];
                        if (is_long && g_list_kind == 5) {
                            std::string msg = "Delete collection \"" + ce.label + "\"?";
                            int ans = DialogSynchro(ICON_QUESTION, "DELETE COLLECTION", msg.c_str(),
                                                    "Delete", "Cancel", nullptr);
                            if (ans == 1) {
                                delete_collection(ce.label);
                                if (g_collections.empty()) g_list_kind = 0;
                            }
                            draw_ui();
                        } else {
                            g_list_kind = 0;
                            show_filter_menu = false;
                            apply_quick_category(ce.key, ce.label);
                        }
                        break;
                    }
                }
            }
            ptr_down_ms = 0;
            break;
        }
        // Full-Screen Filter Hub taps (Option 3)
        if (show_filter_menu) {
            if (r_fhub_close.contains(par1, par2)) {
                show_filter_menu = false;
                draw_ui();
            } else if (g_search_query[0] != '\0' && r_fhub_search_clear.contains(par1, par2)) {
                g_search_query[0] = '\0';
                gallery_page = 0;
                update_category_books();
                draw_ui();
            } else if (r_fhub_search.contains(par1, par2)) {
                OpenKeyboard("Search title or author", g_search_query, sizeof(g_search_query) - 1, KBD_NORMAL,
                             [](char *text) {
                                 if (text && text != g_search_query) {
                                     std::strncpy(g_search_query, text, sizeof(g_search_query) - 1);
                                     g_search_query[sizeof(g_search_query) - 1] = '\0';
                                 }
                                 show_filter_menu = false;
                                 gallery_page = 0;
                                 update_category_books();
                                 draw_ui();
                             });
            } else {
                static const char *kKeys[6] = {
                    "ALL BOOKS", "READING", "COMPLETED",
                    "FINISHED", "UNREAD", "FAVORITE"
                };
                static const char *kLabels[6] = {
                    "ALL BOOKS", "READING", "COMPLETED",
                    "FINISHED", "UNREAD", "FAVORITES"
                };
                const int lib_kinds[4] = {5, 1, 2, 3};
                bool hit = false;
                for (int i = 0; i < 6; ++i) {
                    if (r_fhub_status[i].contains(par1, par2)) {
                        show_filter_menu = false;
                        apply_quick_category(kKeys[i], kLabels[i]);
                        hit = true;
                        break;
                    }
                }
                if (!hit) {
                    for (int i = 0; i < 4; ++i) {
                        if (r_fhub_lib[i].contains(par1, par2)) {
                            open_category_list_view(lib_kinds[i]);
                            hit = true;
                            break;
                        }
                    }
                }
                if (!hit) {
                    for (int i = 0; i < 4; ++i) {
                        if (r_fhub_sort[i].contains(par1, par2)) {
                            if (g_sort_mode != i) {
                                g_sort_mode = i;
                                gallery_page = 0;
                                update_category_books();
                                redraw_fhub_sort_partial();
                            }
                            break;
                        }
                    }
                }
            }
            ptr_down_ms = 0;
            break;
        }
        // Collection popup on Home
        if (show_coll_popup) {
            if (r_coll_close.contains(par1, par2) || !r_coll_box.contains(par1, par2)) {
                show_coll_popup = false;
                draw_ui();
            } else if (r_coll_input_box.contains(par1, par2)) {
                OpenKeyboard("Collection name", g_coll_input, sizeof(g_coll_input) - 1, KBD_NORMAL,
                             [](char *text) {
                                 if (text && text != g_coll_input) {
                                     std::strncpy(g_coll_input, text, sizeof(g_coll_input) - 1);
                                     g_coll_input[sizeof(g_coll_input) - 1] = '\0';
                                 }
                                 show_coll_popup = true;
                                 draw_ui();
                             });
            } else if (r_coll_add_btn.contains(par1, par2)) {
                if (g_coll_input[0]) {
                    add_book_to_collection(selected_book_idx, g_coll_input);
                    g_coll_input[0] = '\0';
                    show_coll_popup = false;
                    draw_ui();
                }
            } else {
                for (int i = 0; i < 8 && i < static_cast<int>(g_collections.size()); ++i) {
                    if (r_coll_rows[i].contains(par1, par2)) {
                        toggle_book_collection(selected_book_idx, g_collections[i].label);
                        redraw_coll_popup_partial();
                        break;
                    }
                }
            }
            ptr_down_ms = 0;
            break;
        }
        // NEW HOME (Book Grid) tap handlers
        if (r_search_btn.contains(par1, par2)) {
            if (g_search_query[0] != '\0') {
                g_search_query[0] = '\0';
                gallery_page = 0;
                update_category_books();
                draw_ui();
            } else {
                OpenKeyboard("Search title or author", g_search_query, sizeof(g_search_query) - 1, KBD_NORMAL,
                             [](char *text) {
                                 if (text && text != g_search_query) {
                                     std::strncpy(g_search_query, text, sizeof(g_search_query) - 1);
                                     g_search_query[sizeof(g_search_query) - 1] = '\0';
                                 }
                                 gallery_page = 0;
                                 update_category_books();
                                 draw_ui();
                             });
            }
        } else if (r_stats_btn.contains(par1, par2)) {
            g_page = 1;
            refresh_if_db_changed();
            draw_ui();
        } else if (r_books_badge.contains(par1, par2)) {
            if (!g_update_in_progress) {
                g_sync_state = 1;
                draw_ui();
            }
        } else if (r_update_btn.contains(par1, par2)) {
            if (!g_sync_in_progress) {
                g_update_state = 1;
                draw_ui();
            }
        } else if (r_cat_label_btn.contains(par1, par2)) {
            show_filter_menu = true;
            draw_ui();
        } else if (r_quote_box.contains(par1, par2)) {
            g_quote_idx = (g_quote_idx + 1) % kNumQuotes;
            redraw_home_quote_partial();
        } else if (r_gal_prev.contains(par1, par2) && gallery_page > 0) {
            bool is_long = (ptr_down_ms > 0 && (now_ms() - ptr_down_ms) >= 600);
            ptr_down_ms = 0;
            gallery_page = is_long ? 0 : (gallery_page - 1);
            draw_ui();
        } else if (r_gal_next.contains(par1, par2)) {
            bool is_long = (ptr_down_ms > 0 && (now_ms() - ptr_down_ms) >= 600);
            ptr_down_ms = 0;
            int total_pages = std::max(1, (static_cast<int>(cat_book_indices.size()) + 11) / 12);
            if (gallery_page + 1 < total_pages) {
                gallery_page = is_long ? (total_pages - 1) : (gallery_page + 1);
                draw_ui();
            }
        } else {
            bool is_long = (ptr_down_ms > 0 && (now_ms() - ptr_down_ms) >= 600);
            ptr_down_ms = 0;
            int start = gallery_page * 12;
            for (int i = 0; i < 12; ++i) {
                if (r_gal_slots[i].contains(par1, par2) && start + i < static_cast<int>(cat_book_indices.size())) {
                    selected_book_idx = cat_book_indices[start + i];
                    if (is_long) {
                        open_native_cover_menu(par1, par2);
                    } else {
                        g_desc_scroll_line = 0;
                        show_detail_view = true;
                        refresh_if_db_changed();
                        draw_ui();
                    }
                    break;
                }
            }
        }
        break;
    case EVT_HIDE:
        g_app_visible = false;
        g_last_resume_draw_ms = 0;
        ClearTimer(resume_refresh_once);
        free_all_covers();
        clear_cover_dir_cache();
        clear_mini_covers();
        break;
    case EVT_EXIT: {
        g_app_visible = false;
        ClearTimer(resume_refresh_once);
        ClearTimer(poll_sync_worker);
        ClearTimer(poll_update_worker);
        ClearTimer(poll_dl_worker);
        bool hang = false;
        if (g_dl_worker.thread_started) {
            __atomic_store_n(&g_dl_cancel_flag, 1, __ATOMIC_RELEASE);
            if (timed_join_worker(g_dl_worker.thread, 2000)) {
                g_dl_worker.thread_started = false;
                bs_db_fix_set_cancel_flag(nullptr);
                g_dl_in_progress = false;
            } else {
                hang = true;
            }
        }
        if (g_sync_worker.thread_started) {
            set_sync_cancelled(1);
            if (timed_join_worker(g_sync_worker.thread, 2000)) {
                g_sync_worker.thread_started = false;
                bs_db_fix_set_cancel_flag(nullptr);
                g_sync_in_progress = false;
            } else {
                hang = true;
            }
        }
        if (g_update_worker.thread_started) {
            set_update_cancelled(1);
            if (timed_join_worker(g_update_worker.thread, 2000)) {
                g_update_worker.thread_started = false;
                g_update_in_progress = false;
            } else {
                hang = true;
            }
        }
        free_all_covers();
        clear_cover_dir_cache();
        clear_mini_covers();
        clear_icon_btn_cache();
        clear_donut_ring_cache();
        close_app_fonts();
        if (hang) {
            _exit(0);
        }
        break;
    }
    }
    return 0;
}

int main(int argc, char **argv) {
    if (argc > 1 && std::strcmp(argv[1], "--daemon") == 0) {
        return mylib_tracker_run();
    }
    ensure_mylib_registered();
    ensure_tracker_autostart();
    bs_ensure_first_finished(MYLIB_EXPLORER_DB);
    load_cached_update_on_startup();
    InkViewMain(main_handler);
    return 0;
}
