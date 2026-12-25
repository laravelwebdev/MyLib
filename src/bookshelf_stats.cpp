#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <dlfcn.h>
#include <map>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>
#include "db_fixer_online.h"

extern "C" {
typedef struct ifont_s ifont;
typedef struct ibitmap_s {
    unsigned short width;
    unsigned short height;
    unsigned short depth;
    unsigned short scanline;
    unsigned char data[1];
} ibitmap;

typedef int (*iv_handler)(int type, int par1, int par2);

void InkViewMain(iv_handler h);
void CloseApp(void);
int ScreenWidth(void);
int ScreenHeight(void);
int PanelHeight(void);
void SetPanelType(int type);
void SetPanelSeparatorEnabled(int enabled);
int DrawPanel(const ibitmap *icon, const char *text, const char *title, int percent);
int GetBatteryPower(void);
void ClearScreen(void);
void FillArea(int x, int y, int w, int h, int color);
void DrawRect(int x, int y, int w, int h, int color);
void DrawLine(int x1, int y1, int x2, int y2, int color);
void DrawCircle(int x, int y, int r, int color);
ifont *OpenFont(const char *name, int size, int aa);
void CloseFont(ifont *font);
void SetFont(const ifont *font, int color);
int GetThemeInt(const char *name, int def);
void DrawString(int x, int y, const char *s);
void DrawTextRect(int x, int y, int w, int h, const char *s, int flags);
int StringWidth(const char *s);
void DrawBitmap(int x, int y, const ibitmap *b);
void DrawBitmapRect(int x, int y, int w, int h, const ibitmap *b, int flags);
ibitmap *BitmapStretchFill(const ibitmap *src, int w, int h);
ibitmap *LoadPNGStretch(const char *path, int w, int h, int flag);
ibitmap *LoadPNGToFormat(const char *path, int format);
ibitmap *LoadJPEG(const char *path, int flag);
ibitmap *GetResource(const char *name, const ibitmap *def);
ibitmap *LoadBitmap(const char *filename);
ibitmap *GetBookCover(const char *path, int width, int height);
void FullUpdate(void);
void SoftUpdate(void);
void SetHardTimer(const char *name, void (*proc)(void), int ms);
void ClearTimer(void (*proc)(void));
void OpenBook(const char *path, const char *parameters, int flags);
typedef void (*iv_keyboardhandler)(char *text);
void OpenKeyboard(const char *title, char *buffer, int maxlen, int flags, iv_keyboardhandler hproc);

typedef struct sqlite3 sqlite3;
typedef struct sqlite3_stmt sqlite3_stmt;
int sqlite3_open_v2(const char *filename, sqlite3 **ppDb, int flags, const char *zVfs);
int sqlite3_close(sqlite3 *db);
int sqlite3_busy_timeout(sqlite3 *db, int ms);
int sqlite3_prepare_v2(sqlite3 *db, const char *zSql, int nByte, sqlite3_stmt **ppStmt, const char **pzTail);
int sqlite3_step(sqlite3_stmt *pStmt);
int sqlite3_finalize(sqlite3_stmt *pStmt);
long long sqlite3_last_insert_rowid(sqlite3 *db);
int sqlite3_bind_int(sqlite3_stmt *pStmt, int idx, int val);
int sqlite3_bind_int64(sqlite3_stmt *pStmt, int idx, long long val);
int sqlite3_bind_text(sqlite3_stmt *pStmt, int idx, const char *val, int n, void (*destructor)(void *));
int sqlite3_column_type(sqlite3_stmt *pStmt, int iCol);
const unsigned char *sqlite3_column_text(sqlite3_stmt *pStmt, int iCol);
double sqlite3_column_double(sqlite3_stmt *pStmt, int iCol);
int sqlite3_column_int(sqlite3_stmt *pStmt, int iCol);
long long sqlite3_column_int64(sqlite3_stmt *pStmt, int iCol);
}

static constexpr int SQLITE_OPEN_READWRITE = 0x00000002;
static constexpr int SQLITE_DONE = 101;
static constexpr int SQLITE_NULL = 5;
#define SQLITE_TRANSIENT ((void (*)(void *))-1)
static constexpr int KBD_NORMAL = 0;

static constexpr int EVT_INIT = 21;
static constexpr int EVT_EXIT = 22;
static constexpr int EVT_SHOW = 23;
static constexpr int EVT_HIDE = 24;
static constexpr int EVT_REPAINT = 43;
static constexpr int EVT_KEYPRESS = 26;
static constexpr int EVT_POINTERUP = 29;
static constexpr int EVT_POINTERDOWN = 30;
static constexpr int EVT_POINTERMOVE = 31;
static constexpr int EVT_POINTERLONG = 32;

static constexpr int KEY_BACK = 0x1b;
static constexpr int KEY_LEFT = 0x1c;
static constexpr int KEY_RIGHT = 0x1d;
static constexpr int KEY_PREV = 0x18;
static constexpr int KEY_NEXT = 0x19;
static constexpr int KEY_HOME = 0x1e;

static constexpr int ALIGN_LEFT = 1;
static constexpr int ALIGN_CENTER = 2;
static constexpr int ALIGN_RIGHT = 4;
static constexpr int VALIGN_MIDDLE = 0x20;
static constexpr int DOTS = 0x100;
static constexpr int IMAGE_BW = 0;

static constexpr int BLACK = 0x000000;
static constexpr int DGRAY = 0x555555;
static constexpr int MGRAY = 0x888888;
static constexpr int LGRAY = 0xDCDCDC;
static constexpr int BG_CARD = 0xF8F8F8;
static constexpr int BG_COVER = 0xF2F2F2;
static constexpr int WHITE = 0xFFFFFF;

static constexpr int SQLITE_OPEN_READONLY = 0x00000001;
static constexpr int SQLITE_ROW = 100;

struct BookItem {
    long long id = 0;
    std::string title;
    std::string author;
    std::string genre;
    std::string series;
    int num_in_series = 0;
    std::string ext;
    std::string full_path;
    std::string cloud_path;
    std::string fast_hash;
    std::string raw_hash_hex;
    std::string resource_id;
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
static int shelf_offset = 0;
static bool show_gallery_view = false;
static int gallery_page = 0;
static bool show_apps_view = false;
static bool show_detail_view = false;
static int selected_book_idx = 0;
static std::string g_detail_synopsis;
static long long g_detail_synopsis_id = -1;
static int g_desc_scroll_line = 0;
static int g_desc_max_scroll = 0;
static Rect r_desc_box;
static bool g_data_loaded = false;
static int g_dbg_loads = 0;

struct BookQuote {
    const char *text;
    const char *author;
};

static const BookQuote kBookQuotes[] = {
    {"A room without books is like a body without a soul.", "Marcus Tullius Cicero"},
    {"So many books, so little time.", "Frank Zappa"},
    {"There is no friend as loyal as a book.", "Ernest Hemingway"},
    {"A book is a dream that you hold in your hand.", "Neil Gaiman"},
    {"Reading is dreaming with open eyes.", "Anissa Trisdianty"},
    {"Books are a uniquely portable magic.", "Stephen King"},
    {"A reader lives a thousand lives before he dies.", "George R.R. Martin"},
    {"Until I feared I would lose it, I never loved to read.", "Harper Lee"},
    {"That is part of the beauty of all literature.", "F. Scott Fitzgerald"},
    {"I have always imagined that Paradise will be a kind of library.", "Jorge Luis Borges"},
    {"Reading gives us someplace to go when we have to stay where we are.", "Mason Cooley"},
    {"A book is a garden, an orchard, a storehouse, a party.", "Charles Baudelaire"},
    {"Words can be like X-rays if you use them properly.", "Aldous Huxley"},
    {"Never trust anyone who has not brought a book with them.", "Lemony Snicket"},
    {"Books are mirrors: you only see in them what you already have inside you.", "Carlos Ruiz Zafon"},
    {"To read is to voyage through time.", "Carl Sagan"},
    {"Sleep is good, he said, and books are better.", "George R.R. Martin"},
    {"Once you learn to read, you will be forever free.", "Frederick Douglass"},
    {"One must always be careful of books, and what is inside them.", "Cassandra Clare"},
    {"Today a reader, tomorrow a leader.", "Margaret Fuller"},
};
static constexpr int kNumQuotes = static_cast<int>(sizeof(kBookQuotes) / sizeof(kBookQuotes[0]));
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
static Rect r_detail_back, r_detail_stats_btn;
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

static bool bs_is_leap(int y) {
    return (y % 4 == 0 && (y % 100 != 0 || y % 400 == 0));
}

static int bs_days_in_month(int y, int m) {
    static const int dm[12] = {31,28,31,30,31,30,31,31,30,31,30,31};
    if (m < 1 || m > 12) return 30;
    return dm[m - 1] + (m == 2 && bs_is_leap(y) ? 1 : 0);
}

static int bs_day_of_year(int y, int m, int d) {
    int doy = d;
    for (int i = 1; i < m; ++i) doy += bs_days_in_month(y, i);
    return doy;
}

static void bs_date_from_day(int y, int doy, int &out_m, int &out_d) {
    int m = 1;
    int rem = doy;
    while (m < 12 && rem > bs_days_in_month(y, m)) {
        rem -= bs_days_in_month(y, m);
        ++m;
    }
    out_m = m;
    out_d = rem;
}

static int bs_weekday_mon0(int y, int m, int d) {
    // Sakamoto's algorithm -> 0=Sun..6=Sat -> convert to 0=Mon..6=Sun
    static const int t[12] = {0,3,2,5,0,3,5,1,4,6,2,4};
    int yy = y - (m < 3 ? 1 : 0);
    int sun0 = (yy + yy/4 - yy/100 + yy/400 + t[m - 1] + d) % 7;
    return (sun0 + 6) % 7;
}

static bool bs_parse_date(const char *txt, int &y, int &m, int &d) {
    if (!txt || std::strlen(txt) != 10 || txt[4] != '-' || txt[7] != '-') return false;
    y = std::atoi(txt);
    m = std::atoi(txt + 5);
    d = std::atoi(txt + 8);
    return y >= 1970 && y <= 9999 && m >= 1 && m <= 12 && d >= 1 && d <= 31;
}

static std::string trim_lower(const std::string &s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    std::string out;
    out.reserve(b - a);
    for (size_t i = a; i < b; ++i) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(s[i]))));
    }
    return out;
}

static int find_book_idx_by_id_or_title(long long bid, const std::string &title) {
    if (bid > 0) {
        for (int i = 0; i < static_cast<int>(all_books.size()); ++i) {
            if (all_books[i].id == bid) return i;
        }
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
    clear_mini_covers();
}

struct DockItem {
    std::string id;
    std::string label;
    std::string path;
    ibitmap *icon = nullptr;
    bool is_apps = false;
};

static std::vector<DockItem> dock_items;

// Dock editing state (long-press on dock item)
static int edit_dock_slot = -1;
static bool show_replace_list = false;
static long long ptr_down_ms = 0;
static bool ptr_long_handled = false;

static Rect r_hero_cover;
static Rect r_quote_box;
static Rect r_cat_prev, r_cat_next, r_more_btn;
static Rect r_cat_label_btn;
static Rect r_search_btn, r_search_clear;
static char g_search_query[128] = "";
static Rect r_dock[5];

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
static bool show_cat_picker = false;
static int g_picker_tab = 0;   // 0=Status, 1=Genre, 2=Series, 3=Author, 4=Fav, 5=Coll
static int g_picker_page = 0;
static Rect r_picker_tabs[6];
static Rect r_picker_rows[10];
static Rect r_picker_del[10];
static Rect r_picker_prev, r_picker_next, r_picker_close;

// Book detail cover hold menu & Add to Collection popup
static bool show_cover_menu = false;
static bool show_coll_popup = false;
static int g_cover_dl_state = 0; // 0=closed, 1=downloading, 2=done
static bool g_cover_dl_ok = false;
static std::string g_cover_dl_msg;
static Rect r_cover_dl_ok;
static char g_coll_input[128] = "";
static Rect r_menu_box, r_menu_fav, r_menu_coll, r_menu_dl_cover;
static Rect r_coll_box, r_coll_close, r_coll_input_box, r_coll_add_btn;
static Rect r_coll_rows[8];
static Rect r_coll_del[8];

// Online-only Redis Sync popup state (tap "557 books" badge on Home)
static Rect r_books_badge;
static int g_sync_state = 0; // 0=closed, 1=confirm, 2=running, 3=done
static int g_sync_pct = 0;
static std::string g_sync_step;
static std::string g_sync_msg;
static bool g_sync_ok = false;
static bool g_sync_opt_redis = true;
static bool g_sync_opt_cleanup = true;
static bool g_sync_opt_progress = true;
static Rect r_sync_opts[3];
static Rect r_sync_primary, r_sync_cancel;
static Rect r_view_close, r_gal_prev, r_gal_next;
static Rect r_gal_slots[12];
static Rect r_app_slots[16];
static Rect r_dock_menu[4];
static Rect r_replace_rows[16];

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
    if (force_full || g_soft_refresh_count >= 10) {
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

static bool check_db_changed() {
    static const char *paths[4] = {
        "/mnt/ext1/system/explorer-3/explorer-3.db",
        "/mnt/ext1/system/explorer-3/explorer-3.db-wal",
        "/mnt/ext1/system/pbreadstats/readstat.db",
        "/mnt/ext1/system/pbreadstats/readstat.db-wal",
    };
    bool changed = false;
    for (int i = 0; i < 4; ++i) {
        DbSig s = get_file_sig(paths[i]);
        if (s != last_sigs[i]) {
            last_sigs[i] = s;
            changed = true;
        }
    }
    return changed;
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

static void launch_external(const char *path) {
    OpenBook(path, nullptr, 1);
}

static void draw_donut_ring(int cx, int cy, int r_outer, int r_inner, int pct, int bg_color) {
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
                // Angle clockwise from 12 o'clock (0 .. 2*PI)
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

static void fill_round_rect(int x, int y, int w, int h, int r, int color) {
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

static void draw_progress_bar(int x, int y, int w, int h, int pct) {
    FillArea(x, y, w, h, LGRAY);
    if (pct > 0) {
        int fw = (w * std::min(100, pct)) / 100;
        if (fw < 2) fw = 2;
        FillArea(x, y, fw, h, BLACK);
    }
}

static void load_data() {
    long long prev_selected_id = -1;
    if (selected_book_idx >= 0 && selected_book_idx < static_cast<int>(all_books.size())) {
        prev_selected_id = all_books[selected_book_idx].id;
    }
    g_detail_synopsis_id = -1;
    free_all_covers();
    all_books.clear();
    categories.clear();
    g_stats = GlobalStats{};

    // Prepare last-7-day labels
    std::time_t now_t = std::time(nullptr);
    const char *wdays[7] = {"S", "M", "T", "W", "T", "F", "S"};
    for (int i = 0; i < 7; ++i) {
        std::time_t dt = now_t - (6 - i) * 86400;
        std::tm *tmv = std::localtime(&dt);
        if (tmv) {
            std::snprintf(g_stats.daily_labels[i], 4, "%s", wdays[tmv->tm_wday]);
        }
    }

    sqlite3 *db = nullptr;
    if (sqlite3_open_v2("/mnt/ext1/system/explorer-3/explorer-3.db", &db, SQLITE_OPEN_READONLY, nullptr) == 0 && db) {
        const char *sql =
            "SELECT b.id, IFNULL(b.title,''), IFNULL(b.author,''), "
            "IFNULL((SELECT g.name FROM booktogenre bg JOIN genres g ON g.id=bg.genreid WHERE bg.bookid=b.id LIMIT 1),''), "
            "IFNULL(b.series,''), IFNULL(b.numinseries,0), "
            "MAX(IFNULL(f.ext,'')), "
            "IFNULL(MIN(CASE WHEN st.type = 1 AND f.storageid IS NOT NULL THEN IFNULL(fo.name,'') || '/' || IFNULL(f.filename,'') ELSE NULL END),''), "
            "IFNULL(MIN(CASE WHEN st.type = 2 THEN IFNULL(fo.name,'') || '/' || IFNULL(f.filename,'') ELSE NULL END),''), "
            "MAX(IFNULL(lower(hex(f.fast_hash)),'')), "
            "IFNULL(b.resource_id,''), "
            "MAX(IFNULL(s.cpage,0)), MAX(IFNULL(s.npage,0)), MAX(IFNULL(s.completed,0)), MAX(IFNULL(s.opentime,0)), "
            "SUM(CASE WHEN st.type = 2 THEN 1 ELSE 0 END), "
            "SUM(CASE WHEN st.type = 1 AND f.storageid IS NOT NULL THEN 1 ELSE 0 END), "
            "MAX(IFNULL(f.storageid, 1)), "
            "IFNULL(b.ts_added, 0), "
            "MAX(IFNULL(s.favorite, 0)) "
            "FROM books_impl b "
            "INNER JOIN files f ON f.book_id = b.id "
            "INNER JOIN storages st ON st.id = f.storageid "
            "LEFT JOIN folders fo ON fo.id = f.folder_id "
            "LEFT JOIN books_settings s ON s.bookid = b.id AND s.profileid = 1 "
            "WHERE IFNULL(b.hidden, 0) = 0 "
            "GROUP BY b.id "
            "ORDER BY MAX(IFNULL(s.opentime,0)) DESC, b.id DESC";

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
                item.num_in_series = sqlite3_column_int(stmt, 5);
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
                // If files.fast_hash is stored as ASCII hex bytes, SerializationUtils::ToHex(raw) doubles it
                if (!item.fast_hash.empty()) {
                    std::string raw_bytes;
                    raw_bytes.reserve(item.fast_hash.size() / 2);
                    for (size_t hi = 0; hi + 1 < item.fast_hash.size(); hi += 2) {
                        unsigned int bv = 0;
                        if (std::sscanf(item.fast_hash.c_str() + hi, "%2x", &bv) == 1) {
                            raw_bytes.push_back(static_cast<char>(bv));
                        }
                    }
                    static const char *hex_chars = "0123456789abcdef";
                    item.raw_hash_hex.reserve(raw_bytes.size() * 2);
                    for (unsigned char c : raw_bytes) {
                        item.raw_hash_hex.push_back(hex_chars[(c >> 4) & 0xF]);
                        item.raw_hash_hex.push_back(hex_chars[c & 0xF]);
                    }
                }

                g_stats.total_books++;
                if (item.completed) g_stats.finished_books++;
                else if (item.opentime > 0 || item.cpage > 0) g_stats.reading_books++;
                if (item.cpage > 0) g_stats.total_pages += item.cpage;
                if (!item.genre.empty()) genre_counts[item.genre]++;
                if (!item.series.empty()) series_counts[item.series]++;
                if (!item.author.empty()) author_counts[item.author]++;

                all_books.push_back(std::move(item));
            }
            sqlite3_finalize(stmt);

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
                        for (auto &bk : all_books) {
                            if (bk.id == bid) {
                                bk.collections.push_back(cname);
                                coll_counts[cname]++;
                                break;
                            }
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

            int cnt_recent_read = 0, cnt_reading = 0, cnt_unread = 0, cnt_finished = 0, cnt_fav = 0;
            for (const auto &b : all_books) {
                if (b.opentime > 0) cnt_recent_read++;
                if (b.completed) cnt_finished++;
                else if (b.cpage > 0) cnt_reading++;
                else if (b.opentime == 0) cnt_unread++;
                if (b.favorite) cnt_fav++;
            }

            g_cat_status.push_back({"ALL BOOKS", "All Books", static_cast<int>(all_books.size())});
            g_cat_status.push_back({"RECENTLY READ", "Recently Read", cnt_recent_read});
            g_cat_status.push_back({"RECENTLY ADDED", "Recently Added", static_cast<int>(all_books.size())});
            g_cat_status.push_back({"READING", "Reading", cnt_reading});
            g_cat_status.push_back({"UNREAD", "Unread", cnt_unread});
            g_cat_status.push_back({"FINISHED", "Finished", cnt_finished});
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
        sqlite3_close(db);
    }

    sqlite3 *bsdb = nullptr;
    if (sqlite3_open_v2("/mnt/ext1/system/pbreadstats/readstat.db", &bsdb, SQLITE_OPEN_READONLY, nullptr) == 0 && bsdb) {
        // Exact better-stats pace & session totals (exclude recovered=1 estimates if column exists)
        const char *sql_sess =
            "SELECT book_id, IFNULL(SUM(active_seconds),0), "
            "IFNULL(SUM(CASE WHEN pages_end > pages_start THEN pages_end - pages_start ELSE 0 END),0) "
            "FROM sessions GROUP BY book_id";
        sqlite3_stmt *stmt = nullptr;
        if (sqlite3_prepare_v2(bsdb, sql_sess, -1, &stmt, nullptr) == 0 && stmt) {
            long long sess_pages = 0;
            while (sqlite3_step(stmt) == SQLITE_ROW) {
                long long bid = sqlite3_column_int64(stmt, 0);
                long long secs = sqlite3_column_int64(stmt, 1);
                int pg = sqlite3_column_int(stmt, 2);
                g_stats.total_seconds += secs;
                sess_pages += pg;
                for (auto &b : all_books) {
                    if (b.id == bid) {
                        b.read_seconds = secs;
                        b.pages_read_stat = pg;
                        break;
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
            "SELECT IFNULL(SUM(CASE WHEN s.pages_end > s.pages_start THEN s.pages_end - s.pages_start ELSE 0 END),0), "
            "IFNULL(SUM(s.active_seconds)/60.0,0) "
            "FROM sessions s JOIN books b ON b.book_id=s.book_id "
            "WHERE s.pages_start IS NOT NULL AND s.pages_end IS NOT NULL "
            "AND b.npage > 0 AND s.active_seconds > 0 AND s.recovered = 0";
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
            "GROUP BY d HAVING SUM(active_seconds) >= 60 ORDER BY d DESC LIMIT 366";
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

        // Last 7 days breakdown
        std::tm *today_tm = std::localtime(&now_t);
        std::tm midnight_tm = *today_tm;
        midnight_tm.tm_hour = 0;
        midnight_tm.tm_min = 0;
        midnight_tm.tm_sec = 0;
        long long today_start = static_cast<long long>(std::mktime(&midnight_tm));
        const char *sql_daily =
            "SELECT end_time, active_seconds, "
            "CASE WHEN pages_end > pages_start THEN pages_end - pages_start ELSE 0 END "
            "FROM sessions WHERE end_time >= ?";
        if (sqlite3_prepare_v2(bsdb, sql_daily, -1, &stmt, nullptr) == 0 && stmt) {
            // Bind via direct formatted query fallback or step all recent
            sqlite3_finalize(stmt);
        }
        char q7[256];
        std::snprintf(
            q7, sizeof(q7),
            "SELECT end_time, active_seconds, "
            "CASE WHEN pages_end > pages_start THEN pages_end - pages_start ELSE 0 END "
            "FROM sessions WHERE end_time >= %lld",
            today_start - 6 * 86400);
        if (sqlite3_prepare_v2(bsdb, q7, -1, &stmt, nullptr) == 0 && stmt) {
            while (sqlite3_step(stmt) == SQLITE_ROW) {
                long long et = sqlite3_column_int64(stmt, 0);
                long long sec = sqlite3_column_int64(stmt, 1);
                long long pg = sqlite3_column_int64(stmt, 2);
                int day_diff = static_cast<int>((et - (today_start - 6 * 86400)) / 86400);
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
        sqlite3_close(bsdb);
    }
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
        char sql[256];
        std::snprintf(sql, sizeof(sql),
                      "SELECT date(end_time,'unixepoch','localtime') FROM sessions "
                      "WHERE strftime('%%Y',end_time,'unixepoch','localtime')='%04d' "
                      "GROUP BY 1 HAVING SUM(active_seconds)>=60", year);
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
        // Finished books saved in readstat.db
        const char *fsql =
            "SELECT date(completed_ts,'unixepoch','localtime'), IFNULL(title,'?'), IFNULL(book_id,0), IFNULL(cover,'') "
            "FROM books WHERE completed=1 AND completed_ts>0 ORDER BY completed_ts";
        if (sqlite3_prepare_v2(bsdb, fsql, -1, &stmt, nullptr) == 0 && stmt) {
            while (sqlite3_step(stmt) == SQLITE_ROW) {
                const char *ds = reinterpret_cast<const char *>(sqlite3_column_text(stmt, 0));
                const char *ts = reinterpret_cast<const char *>(sqlite3_column_text(stmt, 1));
                long long bid = sqlite3_column_int64(stmt, 2);
                const char *ck = reinterpret_cast<const char *>(sqlite3_column_text(stmt, 3));
                int yy = 0, mm = 0, dd = 0;
                if (bs_parse_date(ds, yy, mm, dd) && yy == year) {
                    int doy = bs_day_of_year(yy, mm, dd);
                    if (doy >= 1 && doy <= g_year_stats.days) g_year_stats.heat[doy - 1] = 2;
                    std::string title = ts ? ts : "?";
                    std::string ckey = ck ? ck : "";
                    std::string key = trim_lower(title);
                    bool dup = false;
                    for (const auto &ex : g_year_books.month_books[mm - 1]) {
                        if (trim_lower(ex.title) == key) { dup = true; break; }
                    }
                    if (!dup) {
                        char dbuf[24];
                        std::snprintf(dbuf, sizeof(dbuf), "%s %d", kMonthShort[mm - 1], dd);
                        g_year_books.month_books[mm - 1].push_back({bid, title, ckey, dbuf, 0, find_book_idx_by_id_or_title(bid, title)});
                        g_year_books.total++;
                    }
                }
            }
            sqlite3_finalize(stmt);
        }
        sqlite3_close(bsdb);
    }

    // Finished books in explorer-3.db (matches better-stats finished_books())
    sqlite3 *edb = nullptr;
    if (sqlite3_open_v2("/mnt/ext1/system/explorer-3/explorer-3.db", &edb, SQLITE_OPEN_READONLY, nullptr) == 0 && edb) {
        const char *esql =
            "SELECT date(s.completed_ts,'unixepoch','localtime'), IFNULL(b.title,'?'), b.id "
            "FROM books_settings s JOIN books_impl b ON b.id=s.bookid "
            "WHERE s.completed=1 AND s.completed_ts>0 ORDER BY s.completed_ts";
        sqlite3_stmt *stmt = nullptr;
        if (sqlite3_prepare_v2(edb, esql, -1, &stmt, nullptr) == 0 && stmt) {
            while (sqlite3_step(stmt) == SQLITE_ROW) {
                const char *ds = reinterpret_cast<const char *>(sqlite3_column_text(stmt, 0));
                const char *ts = reinterpret_cast<const char *>(sqlite3_column_text(stmt, 1));
                long long bid = sqlite3_column_int64(stmt, 2);
                int yy = 0, mm = 0, dd = 0;
                if (bs_parse_date(ds, yy, mm, dd) && yy == year) {
                    int doy = bs_day_of_year(yy, mm, dd);
                    if (doy >= 1 && doy <= g_year_stats.days) g_year_stats.heat[doy - 1] = 2;
                    std::string title = ts ? ts : "?";
                    std::string key = trim_lower(title);
                    bool dup = false;
                    for (const auto &ex : g_year_books.month_books[mm - 1]) {
                        if (trim_lower(ex.title) == key) { dup = true; break; }
                    }
                    if (!dup) {
                        char dbuf[24];
                        std::snprintf(dbuf, sizeof(dbuf), "%s %d", kMonthShort[mm - 1], dd);
                        g_year_books.month_books[mm - 1].push_back({bid, title, "", dbuf, 0, find_book_idx_by_id_or_title(bid, title)});
                        g_year_books.total++;
                    }
                }
            }
            sqlite3_finalize(stmt);
        }
        sqlite3_close(edb);
    }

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
        char sql[512];
        std::snprintf(sql, sizeof(sql),
                      "SELECT CAST(strftime('%%d',s.end_time,'unixepoch','localtime') AS INTEGER), "
                      "MIN(IFNULL(b.title,'?')), SUM(s.active_seconds), MAX(IFNULL(s.book_id,0)), MAX(IFNULL(b.cover,'')) "
                      "FROM sessions s LEFT JOIN books b ON b.book_id=s.book_id "
                      "WHERE strftime('%%Y-%%m',s.end_time,'unixepoch','localtime')='%04d-%02d' "
                      "GROUP BY 1, lower(trim(IFNULL(b.title,'?'))) "
                      "HAVING SUM(s.active_seconds)>=60 ORDER BY 1, 3 DESC",
                      year, month);
        sqlite3_stmt *stmt = nullptr;
        if (sqlite3_prepare_v2(bsdb, sql, -1, &stmt, nullptr) == 0 && stmt) {
            while (sqlite3_step(stmt) == SQLITE_ROW) {
                int day = sqlite3_column_int(stmt, 0);
                if (day < 1 || day > g_cal_stats.days) continue;
                const char *ts = reinterpret_cast<const char *>(sqlite3_column_text(stmt, 1));
                long long secs = sqlite3_column_int64(stmt, 2);
                long long bid = sqlite3_column_int64(stmt, 3);
                const char *ck = reinterpret_cast<const char *>(sqlite3_column_text(stmt, 4));
                std::string title = ts ? ts : "?";
                std::string ckey = ck ? ck : "";
                g_cal_stats.day_books[day - 1].push_back({bid, title, ckey, "", secs, find_book_idx_by_id_or_title(bid, title)});
            }
            sqlite3_finalize(stmt);
        }
        sqlite3_close(bsdb);
    }
}

static bool try_dir_prefix(const char *dir, const std::string &key, char *out, size_t out_sz) {
    if (key.empty()) return false;
    struct stat st{};
    static const char *exts[3] = {".png", ".jpg", ".jpeg"};
    for (const char *ext : exts) {
        std::snprintf(out, out_sz, "%s/%s%s", dir, key.c_str(), ext);
        if (stat(out, &st) == 0) return true;
    }
    DIR *dp = opendir(dir);
    if (!dp) return false;
    struct dirent *ent = nullptr;
    std::string pref = key + "_";
    while ((ent = readdir(dp)) != nullptr) {
        std::string name(ent->d_name);
        if (name == key || name.rfind(pref, 0) == 0 || name.rfind(key + ".", 0) == 0) {
            std::snprintf(out, out_sz, "%s/%s", dir, name.c_str());
            closedir(dp);
            return true;
        }
    }
    closedir(dp);
    return false;
}

static ibitmap *scale_cover_fill_8bit(ibitmap *src, int dst_w, int dst_h) {
    if (!src || src->width == 0 || src->height == 0 || dst_w <= 0 || dst_h <= 0) return src;
    if (src->depth != 8) return src;
    int sw = src->width;
    int sh = src->height;
    int sstride = src->scanline > 0 ? src->scanline : sw;
    if (sw == dst_w && sh == dst_h) return src;

    // Center-crop rectangle matching target aspect ratio (fills canvas 100%, zero distortion)
    int crop_x = 0, crop_y = 0, crop_w = sw, crop_h = sh;
    long long lhs = static_cast<long long>(sw) * dst_h;
    long long rhs = static_cast<long long>(sh) * dst_w;
    if (lhs > rhs) {
        crop_w = static_cast<int>(rhs / dst_h);
        if (crop_w < 1) crop_w = 1;
        crop_x = (sw - crop_w) / 2;
    } else if (lhs < rhs) {
        crop_h = static_cast<int>(lhs / dst_w);
        if (crop_h < 1) crop_h = 1;
        crop_y = (sh - crop_h) / 2;
    }

    size_t out_bytes = 8 + static_cast<size_t>(dst_w) * static_cast<size_t>(dst_h) + 16;
    ibitmap *dst = static_cast<ibitmap *>(std::calloc(1, out_bytes));
    if (!dst) return src;
    dst->width = static_cast<unsigned short>(dst_w);
    dst->height = static_cast<unsigned short>(dst_h);
    dst->depth = 8;
    dst->scanline = static_cast<unsigned short>(dst_w);

    const unsigned char *sdata = src->data;
    unsigned char *ddata = dst->data;
    for (int dy = 0; dy < dst_h; ++dy) {
        int sy_fp = crop_y * 256 + (dy * crop_h * 256) / dst_h;
        int sy0 = sy_fp >> 8;
        int fy = sy_fp & 255;
        if (sy0 >= sh) sy0 = sh - 1;
        int sy1 = (sy0 + 1 < sh) ? sy0 + 1 : sy0;
        const unsigned char *row0 = sdata + sy0 * sstride;
        const unsigned char *row1 = sdata + sy1 * sstride;
        unsigned char *drow = ddata + dy * dst_w;
        for (int dx = 0; dx < dst_w; ++dx) {
            int sx_fp = crop_x * 256 + (dx * crop_w * 256) / dst_w;
            int sx0 = sx_fp >> 8;
            int fx = sx_fp & 255;
            if (sx0 >= sw) sx0 = sw - 1;
            int sx1 = (sx0 + 1 < sw) ? sx0 + 1 : sx0;
            int top = row0[sx0] * (256 - fx) + row0[sx1] * fx;
            int bot = row1[sx0] * (256 - fx) + row1[sx1] * fx;
            drow[dx] = static_cast<unsigned char>((top * (256 - fy) + bot * fy) >> 16);
        }
    }
    std::free(src);
    return dst;
}

static ibitmap *load_image_file(const char *path, int tw, int th) {
    if (g_dbg_loads < 12) {
        char buf[512];
        std::snprintf(buf, sizeof(buf), "load_image_file: %s (%dx%d)", path, tw, th);
        dbg_log(buf);
    }
    std::string p(path);
    std::string lp = upper_str(p);
    ibitmap *res = nullptr;
    if (lp.size() >= 4 && lp.substr(lp.size() - 4) == ".PNG") {
        // Load 8-bit grayscale directly to avoid libinkview CopyBitmapDepth8To4 heap overflow on odd widths
        ibitmap *raw = LoadPNGToFormat(path, 0);
        res = scale_cover_fill_8bit(raw, tw, th);
    } else if ((lp.size() >= 4 && lp.substr(lp.size() - 4) == ".JPG") ||
               (lp.size() >= 5 && lp.substr(lp.size() - 5) == ".JPEG")) {
        res = LoadJPEG(path, 1);
    } else {
        res = LoadBitmap(path);
    }
    if (g_dbg_loads < 12) {
        char buf[256];
        std::snprintf(buf, sizeof(buf), "  -> bmp=%p w=%u h=%u d=%u",
                      static_cast<void *>(res),
                      res ? res->width : 0,
                      res ? res->height : 0,
                      res ? res->depth : 0);
        dbg_log(buf);
        g_dbg_loads++;
    }
    return res;
}

static ibitmap *find_cached_cover(const std::string &hash, const std::string &rid, int storage_id, int tw, int th) {
    struct stat st{};
    char path[384];
    if (!hash.empty()) {
        // 1. Exact stock CoverLoader::GetImagePathByHash format:
        //    /mnt/ext1/system/cover_chache/hashed/<storage_id><hex(fast_hash)>.png
        //    On PocketBook Era, storage_id=1 is used even for cloud-synced books!
        int sids[4] = {1, storage_id, 2, 0};
        for (int sid : sids) {
            std::snprintf(path, sizeof(path), "/mnt/ext1/system/cover_chache/hashed/%d%s.png", sid, hash.c_str());
            if (stat(path, &st) == 0) return load_image_file(path, tw, th);
        }
        // 2. Controlled desktop cache
        static const char *ctrl_dirs[2] = {
            "/mnt/ext1/system/cache/controlled/desktop/1",
            "/mnt/ext1/system/cache/controlled/desktop/2",
        };
        const char *pref1 = (tw > 300) ? "_674x1016.png" : "_436x656.png";
        const char *pref2 = (tw > 300) ? "_436x656.png" : "_674x1016.png";
        for (const char *d : ctrl_dirs) {
            std::snprintf(path, sizeof(path), "%s/%s%s", d, hash.c_str(), pref1);
            if (stat(path, &st) == 0) return load_image_file(path, tw, th);
            std::snprintf(path, sizeof(path), "%s/%s%s", d, hash.c_str(), pref2);
            if (stat(path, &st) == 0) return load_image_file(path, tw, th);
        }
        // 3. Direct / prefix fallback
        static const char *cc_hash_dirs[3] = {
            "/mnt/ext1/system/cover_chache/hashed",
            "/mnt/ext1/system/cover_chache",
            "/mnt/ext1/system/cache/controlled/desktop/1",
        };
        for (const char *d : cc_hash_dirs) {
            if (try_dir_prefix(d, hash, path, sizeof(path))) return load_image_file(path, tw, th);
        }
    }
    if (!rid.empty()) {
        static const char *cc_rid_dirs[2] = {
            "/mnt/ext1/system/cover_chache/by_resource_id",
            "/mnt/ext1/system/cover_chache",
        };
        for (const char *d : cc_rid_dirs) {
            if (try_dir_prefix(d, rid, path, sizeof(path))) return load_image_file(path, tw, th);
        }
    }
    return nullptr;
}

static ibitmap *ensure_book_cover(BookItem &b, int mode, int tw, int th) {
    // mode: 0 = shelf thumb, 1 = hero, 2 = gallery
    ibitmap *&slot = (mode == 1) ? b.cover_hero : ((mode == 2) ? b.cover_gal : b.cover_thumb);
    bool &tried = (mode == 1) ? b.cover_hero_tried : ((mode == 2) ? b.cover_gal_tried : b.cover_thumb_tried);
    if (tried) return slot;
    tried = true;
    if (!b.fast_hash.empty() || !b.resource_id.empty()) {
        slot = find_cached_cover(b.fast_hash, b.resource_id, b.storage_id, tw, th);
    }
    if (!slot && b.is_local && !b.full_path.empty() && b.full_path[0] == '/') {
        struct stat st{};
        if (stat(b.full_path.c_str(), &st) == 0) {
            slot = GetBookCover(b.full_path.c_str(), tw, th);
        }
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
        } else if (cat == "FINISHED") {
            if (b.completed) cat_book_indices.push_back(i);
        } else if (is_series) {
            if (upper_str(b.series) == target) cat_book_indices.push_back(i);
        } else if (is_author) {
            if (upper_str(b.author) == target) cat_book_indices.push_back(i);
        } else if (upper_str(b.genre) == target) {
            cat_book_indices.push_back(i);
        }
    }
    if (g_search_query[0]) {
        std::string needle = upper_str(g_search_query);
        cat_book_indices.erase(
            std::remove_if(cat_book_indices.begin(), cat_book_indices.end(), [&needle](int i) {
                const BookItem &b = all_books[i];
                if (upper_str(b.title).find(needle) != std::string::npos) return false;
                if (upper_str(b.author).find(needle) != std::string::npos) return false;
                if (upper_str(b.series).find(needle) != std::string::npos) return false;
                if (upper_str(b.genre).find(needle) != std::string::npos) return false;
                for (const auto &collection : b.collections) {
                    if (upper_str(collection).find(needle) != std::string::npos) return false;
                }
                return true;
            }),
            cat_book_indices.end());
    }
    if (cat == "RECENTLY ADDED") {
        std::sort(cat_book_indices.begin(), cat_book_indices.end(), [](int a, int b) {
            if (all_books[a].ts_added != all_books[b].ts_added) {
                return all_books[a].ts_added > all_books[b].ts_added;
            }
            return all_books[a].id > all_books[b].id;
        });
    } else if (cat == "RECENTLY READ" || cat == "READING" || cat == "FINISHED") {
        std::sort(cat_book_indices.begin(), cat_book_indices.end(), [](int a, int b) {
            return all_books[a].opentime > all_books[b].opentime;
        });
    } else if (is_series) {
        std::sort(cat_book_indices.begin(), cat_book_indices.end(), [](int a, int b) {
            return all_books[a].num_in_series < all_books[b].num_in_series;
        });
    }
    if (shelf_offset >= static_cast<int>(cat_book_indices.size())) shelf_offset = 0;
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

static void draw_cover(int x, int y, int w, int h, BookItem &b, int mode) {
    bool hero = (mode == 1);
    int pct = (b.npage > 0) ? (b.cpage * 100 / b.npage) : (b.completed ? 100 : 0);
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
        DrawRect(x + 20, y + h - 52, 74, 28, DGRAY);
        SetFont(f_tiny, BLACK);
        DrawString(x + 30, y + h - 49, b.ext.c_str());
    }

    // Progress bar always anchored to the uniform bottom edge of the card
    if (bar_h > 0) {
        int by = y + h - bar_h - 1;
        FillArea(x + 1, by - 1, w - 2, bar_h + 1, WHITE);
        draw_progress_bar(x + 1, by, w - 2, bar_h, pct);
    }
    if (b.favorite && (mode == 1 || mode == 2)) {
        int badge = (mode == 1) ? 48 : 36;
        int bx = x + w - badge - 10;
        int by = y + 10;
        FillArea(bx, by, badge, badge, BLACK);
        DrawRect(bx, by, badge, badge, WHITE);
        SetFont(f_tiny, WHITE);
        DrawTextRect(bx, by, badge, badge, "F", ALIGN_CENTER | VALIGN_MIDDLE);
    }
}

struct KnownApp {
    const char *id;
    const char *label;
    const char *path;
    const char *icon;
    bool is_apps;
};

static const KnownApp kKnownApps[] = {
    {"PB_Library", "Library", "/ebrmain/bin/explorer.app", "desktop_app_library", false},
    {"PB_AudioBooks", "Audiobooks", "/ebrmain/bin/audio_books.app", "desktop_app_audio_books", false},
    {"PB_Bookstore", "Store", "/ebrmain/bin/bookstore-2.app", "bookstore", false},
    {"PB_Notes", "Notes", "/ebrmain/bin/notes.app", "note", false},
    {"PB_Browser", "Browser", "/ebrmain/bin/webbrowser.sh", "desktop_app_webbrowser", false},
    {"PB_Settings", "Settings", "/ebrmain/bin/settings.app", "desktop_app_settings", false},
    {"PB_Dictionary", "Dictionary", "/ebrmain/bin/Dictionary.app", "desktop_app_dictionary", false},
    {"PB_Gallery", "Gallery", "/ebrmain/bin/mediaexplorer.app", "desktop_app_gallery", false},
    {"PB_Player", "Music", "/ebrmain/bin/music_player.app", "desktop_app_music_player", false},
    {"PB_Calendar", "Calendar", "/ebrmain/bin/calendar.app", "desktop_app_calendar", false},
    {"PB_Calc", "Calculator", "/ebrmain/bin/calc.app", "desktop_app_calc", false},
    {"PB_Chess", "Chess", "/ebrmain/bin/chess.app", "desktop_app_chess", false},
    {"PB_Sudoku", "Sudoku", "/ebrmain/bin/sudoku.app", "desktop_app_sudoku", false},
    {"PB_Klondike", "Klondike", "/ebrmain/bin/kosynka.app", "desktop_app_klondike", false},
    {"PB_Scribble", "Scribble", "/ebrmain/bin/scribble.app", "desktop_app_scribble", false},
    {"SYS_Apps", "Apps", "", "desktop_app_apps", true},
};

static long long now_ms() {
    struct timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<long long>(ts.tv_sec) * 1000LL + ts.tv_nsec / 1000000LL;
}

static void save_dock_to_apps_json() {
    // Save only to BookshelfStats' own config so stock desktop/apps.json is never modified
    std::FILE *fp = std::fopen("/mnt/ext1/system/config/bookshelfstats_dock.json", "w");
    if (!fp) return;
    std::fprintf(fp, "{\n    \"applications\": [\n");
    for (size_t i = 0; i < dock_items.size(); ++i) {
        std::fprintf(fp, "        {\"id\":\"%s\"}%s\n",
                     dock_items[i].id.c_str(),
                     (i + 1 < dock_items.size()) ? "," : "");
    }
    std::fprintf(fp, "    ]\n}\n");
    std::fclose(fp);
}

static void load_dock_from_apps_json() {
    dock_items.clear();
    auto add_id = [&](const std::string &id) {
        if (dock_items.size() >= 5) return;
        for (const auto &k : kKnownApps) {
            if (id == k.id) {
                DockItem d;
                d.id = k.id;
                d.label = k.label;
                d.path = k.path;
                d.icon = GetResource(k.icon, nullptr);
                d.is_apps = k.is_apps;
                dock_items.push_back(std::move(d));
                return;
            }
        }
    };

    std::FILE *fp = std::fopen("/mnt/ext1/system/config/bookshelfstats_dock.json", "r");
    if (!fp) {
        fp = std::fopen("/mnt/ext1/system/config/desktop/apps.json", "r");
    }
    if (fp) {
        char buf[4096];
        size_t n = std::fread(buf, 1, sizeof(buf) - 1, fp);
        std::fclose(fp);
        buf[n] = '\0';
        std::string txt(buf);
        size_t pos = 0;
        while ((pos = txt.find("\"id\"", pos)) != std::string::npos) {
            size_t colon = txt.find(':', pos + 4);
            size_t q1 = (colon != std::string::npos) ? txt.find('"', colon + 1) : std::string::npos;
            size_t q2 = (q1 != std::string::npos) ? txt.find('"', q1 + 1) : std::string::npos;
            if (q1 != std::string::npos && q2 != std::string::npos) {
                add_id(txt.substr(q1 + 1, q2 - q1 - 1));
                pos = q2 + 1;
            } else {
                break;
            }
        }
    }

    if (dock_items.empty()) {
        add_id("PB_Library");
        add_id("PB_AudioBooks");
        add_id("PB_Bookstore");
        add_id("PB_Notes");
        add_id("SYS_Apps");
    }
}

static void draw_chevron_left(int cx, int cy, int s, int color) {
    DrawLine(cx + s / 2, cy - s, cx - s / 2, cy, color);
    DrawLine(cx - s / 2, cy, cx + s / 2, cy + s, color);
    DrawLine(cx + s / 2 + 1, cy - s, cx - s / 2 + 1, cy, color);
    DrawLine(cx - s / 2 + 1, cy, cx + s / 2 + 1, cy + s, color);
}

static void draw_chevron_right(int cx, int cy, int s, int color) {
    DrawLine(cx - s / 2, cy - s, cx + s / 2, cy, color);
    DrawLine(cx + s / 2, cy, cx - s / 2, cy + s, color);
    DrawLine(cx - s / 2 - 1, cy - s, cx + s / 2 - 1, cy, color);
    DrawLine(cx + s / 2 - 1, cy, cx - s / 2 - 1, cy + s, color);
}

static void draw_dotted_rect(int x, int y, int w, int h, int color) {
    for (int px = x; px < x + w; px += 8) {
        DrawLine(px, y, std::min(px + 3, x + w), y, color);
    }
    for (int py = y; py < y + h; py += 8) {
        DrawLine(x, py, x, std::min(py + 3, y + h), color);
        DrawLine(x + w - 1, py, x + w - 1, std::min(py + 3, y + h), color);
    }
}

static void draw_circle_x(int cx, int cy, int r, int color) {
    DrawCircle(cx, cy, r, color);
    DrawCircle(cx, cy, r - 3, WHITE);
    int d = r / 2 - 1;
    DrawLine(cx - d, cy - d, cx + d, cy + d, color);
    DrawLine(cx - d, cy + d, cx + d, cy - d, color);
    DrawLine(cx - d + 1, cy - d, cx + d + 1, cy + d, color);
    DrawLine(cx - d + 1, cy + d, cx + d + 1, cy - d, color);
}

static void draw_triangle_right(int cx, int cy, int s, int color) {
    for (int i = 0; i <= s; ++i) {
        DrawLine(cx - s / 2 + i, cy - (s - i), cx - s / 2 + i, cy + (s - i), color);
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
        if (!b.fast_hash.empty() || !b.resource_id.empty()) {
            bmp = find_cached_cover(b.fast_hash, b.resource_id, b.storage_id, tw, th);
        }
        if (!bmp && b.is_local && !b.full_path.empty() && b.full_path[0] == '/') {
            struct stat st{};
            if (stat(b.full_path.c_str(), &st) == 0) {
                bmp = GetBookCover(b.full_path.c_str(), tw, th);
            }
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
    g_mini_covers[key] = bmp;
    return bmp;
}

static void draw_dock(int, int, int) {
    // Bottom dock removed per user request for a cleaner full-screen layout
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

    FillArea(px, py, pw, ph, WHITE);
    DrawRect(px, py, pw, ph, BLACK);
    DrawRect(px + 1, py + 1, pw - 2, ph - 2, BLACK);
    DrawRect(px + 2, py + 2, pw - 4, ph - 4, BLACK);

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
            DrawRect(bx, by, cw, ch, LGRAY);
        } else {
            FillArea(bx, by, cw, ch, BG_COVER);
            DrawRect(bx, by, cw, ch, MGRAY);
            SetFont(f_hdr, DGRAY);
            std::string init = ref.title.empty() ? "?" : ref.title.substr(0, 1);
            DrawTextRect(bx, by, cw, ch, init.c_str(), ALIGN_CENTER | VALIGN_MIDDLE);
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
    int start_x = W / 2 - 48;
    for (int i = 0; i < 5; ++i) {
        int dx = start_x + i * 24;
        DrawCircle(dx, dy, (i == active) ? 6 : 4, (i == active) ? BLACK : 0xCCCCCC);
    }
}

static void draw_streak_page(int W, int dock_y) {
    int mx = 56;
    int cw = W - mx * 2;
    int y = 40;

    // Editorial header: STREAK   2026
    char ybuf[16];
    std::snprintf(ybuf, sizeof(ybuf), "%d", g_year_stats.year);
    SetFont(f_hdr, BLACK);
    DrawString(mx, y, "STREAK");
    SetFont(f_med, MGRAY);
    DrawTextRect(W - mx - 140, y + 6, 140, 44, ybuf, ALIGN_RIGHT | VALIGN_MIDDLE);
    DrawLine(mx, y + 66, W - mx, y + 66, BLACK);

    // Elevated rounded 2-column KPI header card
    int cy = y + 92;
    int card_h = 164;
    fill_round_rect(mx, cy, cw, card_h, 12, BG_CARD);
    DrawRect(mx, cy, cw, card_h, 0xE2E2E2);
    DrawLine(W / 2, cy + 28, W / 2, cy + card_h - 28, 0xDCDCDC);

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
            fill_round_rect(cx, cy, cell, cell, rad, 0xE2E2E2);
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

    fill_round_rect(lx, leg_y + 4, 28, 28, 5, 0xE2E2E2);
    SetFont(f_small, MGRAY);
    DrawString(lx + 40, leg_y + 2, "not read");

    lx += 208;
    fill_round_rect(lx, leg_y + 4, 28, 28, 5, BLACK);
    DrawString(lx + 40, leg_y + 2, "read");

    lx += 160;
    fill_round_rect(lx, leg_y + 4, 28, 28, 5, BLACK);
    DrawCircle(lx + 14, leg_y + 18, 6, WHITE);
    DrawString(lx + 40, leg_y + 2, "book finished");

    draw_page_dots(W, dock_y, 2);
}

static void draw_calendar_page(int W, int dock_y) {
    int mx = 40;
    int hy = 28;
    r_cal_prev = {mx, hy, 100, 72};
    r_cal_next = {W - mx - 100, hy, 100, 72};
    draw_chevron_left(mx + 42, hy + 36, 12, BLACK);
    draw_chevron_right(W - mx - 42, hy + 36, 12, BLACK);

    char mhdr[64];
    std::snprintf(mhdr, sizeof(mhdr), "%s %d", kMonthUpper[g_cal_stats.month - 1], g_cal_stats.year);
    SetFont(f_title, BLACK);
    DrawTextRect(mx + 100, hy, W - (mx + 100) * 2, 72, mhdr, ALIGN_CENTER | VALIGN_MIDDLE);

    // Weekday strip
    int wy = hy + 84;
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
        DrawRect(cx, cy, cw, ch, 0xDCDCDC);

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
            } else {
                DrawRect(cov_x, cov_y, cov_w, cov_h, LGRAY);
                SetFont(f_tiny, MGRAY);
                std::string init = books[0].title.empty() ? "?" : books[0].title.substr(0, 1);
                DrawTextRect(cov_x, cov_y, cov_w, cov_h, init.c_str(), ALIGN_CENTER | VALIGN_MIDDLE);
            }
            if (books.size() > 1) {
                int bx = cx + cw - 28;
                int by = cy + ch - 28;
                DrawCircle(bx, by, 22, BLACK);
                char pbuf[12];
                std::snprintf(pbuf, sizeof(pbuf), "+%zu", books.size() - 1);
                SetFont(f_label, WHITE);
                DrawTextRect(bx - 22, by - 22, 44, 44, pbuf, ALIGN_CENTER | VALIGN_MIDDLE);
            }
        }
    }

    // Subtle summary footer below calendar grid
    int sum_y = gy + rows * ch + 18;
    DrawLine(mx, sum_y, W - mx, sum_y, 0xEAEAEA);
    char sbuf[96];
    std::snprintf(sbuf, sizeof(sbuf), "%d reading day%s  •  %s total",
                  cal_days_read, cal_days_read == 1 ? "" : "s", format_duration(cal_total_secs).c_str());
    SetFont(f_tiny, DGRAY);
    DrawString(mx, sum_y + 14, sbuf);
    SetFont(f_tiny, MGRAY);
    DrawTextRect(W - mx - 300, sum_y + 14, 300, 32, "Tap a day for details", ALIGN_RIGHT | VALIGN_MIDDLE);

    draw_page_dots(W, dock_y, 3);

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
    int hy = 34;
    char ybuf[16], badge[48];
    std::snprintf(ybuf, sizeof(ybuf), "%d", g_year_books.year);
    std::snprintf(badge, sizeof(badge), "%d book%s finished",
                  g_year_books.total, g_year_books.total == 1 ? "" : "s");
    SetFont(f_title, BLACK);
    DrawString(mx, hy, ybuf);

    // Subtle right-aligned count pill
    SetFont(f_tiny, DGRAY);
    int bw = StringWidth(badge) + 32;
    int bh = 40;
    int bx = W - mx - bw;
    int by = hy + 14;
    FillArea(bx, by, bw, bh, 0xF5F5F5);
    DrawRect(bx, by, bw, bh, LGRAY);
    DrawTextRect(bx, by, bw, bh, badge, ALIGN_CENTER | VALIGN_MIDDLE);

    DrawLine(mx, hy + 72, W - mx, hy + 72, BLACK);

    // 12 horizontal month rows matching editorial mockup
    int ry0 = hy + 96;
    int avail_h = dock_y - ry0 - 62;
    int row_step = avail_h / 12;
    int bar_h = std::max(60, row_step - 18);
    int bar_x = mx + 104;
    int bar_w = W - mx - bar_x;

    for (int m = 0; m < 12; ++m) {
        int ry = ry0 + m * row_step;
        r_year_rows[m] = {mx, ry, W - mx * 2, bar_h};
        SetFont(f_small, DGRAY);
        DrawString(mx, ry + (bar_h - 30) / 2, kMonthShort[m]);

        const auto &books = g_year_books.month_books[m];
        int bar_col = books.empty() ? 0xECECEC : 0xCCCCCC;
        FillArea(bar_x, ry, bar_w, bar_h, bar_col);
        DrawRect(bar_x, ry, bar_w, bar_h, books.empty() ? 0xE2E2E2 : 0xB8B8B8);

        int cov_h = bar_h - 10;
        int cov_w = (cov_h * 2) / 3;
        int cx = bar_x + 12;
        for (size_t i = 0; i < books.size(); ++i) {
            if (cx + cov_w > bar_x + bar_w - 64) break;
            ibitmap *bmp = get_mini_cover_ref(books[i], cov_w, cov_h);
            if (bmp) {
                DrawBitmap(cx, ry + 5, bmp);
            } else {
                FillArea(cx, ry + 5, cov_w, cov_h, WHITE);
                DrawRect(cx, ry + 5, cov_w, cov_h, MGRAY);
            }
            cx += cov_w + 8;
        }
        if (!books.empty()) {
            char cntb[16];
            std::snprintf(cntb, sizeof(cntb), "%zu", books.size());
            SetFont(f_small, BLACK);
            int tw = StringWidth(cntb);
            DrawString(bar_x + bar_w - 22 - tw, ry + (bar_h - 30) / 2, cntb);
        }
    }

    draw_page_dots(W, dock_y, 4);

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

static std::string strip_html_entities(const std::string &in) {
    std::string out;
    out.reserve(in.size());
    bool in_tag = false;
    for (size_t i = 0; i < in.size(); ++i) {
        char c = in[i];
        if (c == '<') {
            in_tag = true;
            if (!out.empty() && out.back() != ' ' && out.back() != '\n') out.push_back(' ');
            continue;
        }
        if (c == '>') {
            in_tag = false;
            continue;
        }
        if (in_tag) continue;
        if (c == '&') {
            size_t semi = in.find(';', i);
            if (semi != std::string::npos && semi - i <= 8) {
                std::string ent = in.substr(i + 1, semi - i - 1);
                if (ent == "amp") out.push_back('&');
                else if (ent == "lt") out.push_back('<');
                else if (ent == "gt") out.push_back('>');
                else if (ent == "quot") out.push_back('"');
                else if (ent == "apos" || ent == "#39" || ent == "#x27") out.push_back('\'');
                else if (ent == "nbsp") out.push_back(' ');
                else if (ent == "#8217" || ent == "#8216") out.push_back('\'');
                else if (ent == "#8220" || ent == "#8221") out.push_back('"');
                else if (ent == "#8211" || ent == "#8212") out.push_back('-');
                i = semi;
                continue;
            }
        }
        if (c == '\r' || c == '\n' || c == '\t') c = ' ';
        if (c == ' ' && (!out.empty() && out.back() == ' ')) continue;
        out.push_back(c);
    }
    while (!out.empty() && out.front() == ' ') out.erase(out.begin());
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

static std::string extract_epub_synopsis(const std::string &path) {
    if (path.empty() || path.size() < 5) return "";
    std::string up = upper_str(path);
    if (up.substr(up.size() - 5) != ".EPUB") return "";
    struct stat st{};
    if (stat(path.c_str(), &st) != 0) return "";

    // Escape single quotes safely for shell
    std::string escaped;
    escaped.reserve(path.size() + 8);
    for (char c : path) {
        if (c == '\'') escaped += "'\\''";
        else escaped.push_back(c);
    }
    std::string cmd = "unzip -p '" + escaped + "' '*.opf' 2>/dev/null";
    FILE *fp = popen(cmd.c_str(), "r");
    if (!fp) return "";
    std::string xml;
    char buf[4096];
    size_t n = 0;
    while ((n = std::fread(buf, 1, sizeof(buf), fp)) > 0 && xml.size() < 262144) {
        xml.append(buf, n);
    }
    pclose(fp);
    if (xml.empty()) return "";

    // Find <dc:description...>...</dc:description> or <description>...</description>
    size_t p1 = xml.find("<dc:description");
    if (p1 == std::string::npos) p1 = xml.find("<description");
    if (p1 == std::string::npos) return "";
    size_t gt = xml.find('>', p1);
    if (gt == std::string::npos) return "";
    size_t p2 = xml.find("</dc:description", gt);
    if (p2 == std::string::npos) p2 = xml.find("</description", gt);
    if (p2 == std::string::npos || p2 <= gt + 1) return "";

    std::string raw = xml.substr(gt + 1, p2 - gt - 1);
    return strip_html_entities(raw);
}

static std::string query_db_description(long long book_id) {
    sqlite3 *db = nullptr;
    if (sqlite3_open_v2("/mnt/ext1/system/explorer-3/explorer-3.db", &db, SQLITE_OPEN_READONLY, nullptr) != 0 || !db) {
        return "";
    }
    std::string result;
    char sql[160];
    std::snprintf(sql, sizeof(sql), "SELECT IFNULL(description,'') FROM books_impl WHERE id = %lld LIMIT 1", book_id);
    sqlite3_stmt *stmt = nullptr;
    if (sqlite3_prepare_v2(db, sql, -1, &stmt, nullptr) == 0 && stmt) {
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            const unsigned char *txt = sqlite3_column_text(stmt, 0);
            if (txt && txt[0]) {
                result = strip_html_entities(reinterpret_cast<const char *>(txt));
            }
        }
        sqlite3_finalize(stmt);
    }
    sqlite3_close(db);
    return result;
}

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

static void draw_overview_page(int W, int dock_y) {
    int mx = 56;
    int cw = W - mx * 2;
    int y = 40;

    // Editorial Header: OVERVIEW   2026
    char ybuf[16];
    std::snprintf(ybuf, sizeof(ybuf), "%d", g_stats_year);
    SetFont(f_hdr, BLACK);
    DrawString(mx, y, "OVERVIEW");
    SetFont(f_med, MGRAY);
    DrawTextRect(W - mx - 140, y + 6, 140, 44, ybuf, ALIGN_RIGHT | VALIGN_MIDDLE);
    SetFont(f_small, MGRAY);
    DrawString(mx, y + 58, "Your reading summary at a glance");
    DrawLine(mx, y + 104, W - mx, y + 104, BLACK);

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
        if (i > 0) DrawLine(kx - 16, ky + 10, kx - 16, ky + 114, 0xE2E2E2);
        SetFont(f_hdr, BLACK);
        DrawString(kx + (i > 0 ? 18 : 0), ky + 12, kpi_vals[i].c_str());
        SetFont(f_small, MGRAY);
        DrawString(kx + (i > 0 ? 18 : 0), ky + 76, kpi_lbls[i]);
    }

    // Card: LIBRARY PROGRESS with donut ring
    int c2_y = ky + 156;
    int c2_h = 330;
    fill_round_rect(mx, c2_y, cw, c2_h, 14, BG_CARD);
    DrawRect(mx, c2_y, cw, c2_h, 0xE2E2E2);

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
    DrawLine(mx, c3_y + 36, W - mx, c3_y + 36, 0xEAEAEA);

    int bar_w = 104;
    int bar_gap = (cw - bar_w * 7) / 6;
    int bar_base = dock_y - 210;
    int max_bh = std::max(140, bar_base - (c3_y + 92));
    for (int i = 0; i < 7; ++i) {
        int bx = mx + i * (bar_w + bar_gap);
        int bh = static_cast<int>((g_stats.daily_secs[i] * max_bh) / max_sec);
        if (bh < 12) bh = 12;
        fill_round_rect(bx, bar_base - bh, bar_w, bh, 8, (i == 6) ? BLACK : 0xC8C8C8);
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
    DrawRect(mx, sp_y, cw, 76, 0xE2E2E2);
    char sl[64], sr[64];
    std::snprintf(sl, sizeof(sl), "Current streak: %d day%s", g_year_stats.current_streak, g_year_stats.current_streak == 1 ? "" : "s");
    std::snprintf(sr, sizeof(sr), "Best: %d day%s", g_year_stats.best_streak, g_year_stats.best_streak == 1 ? "" : "s");
    SetFont(f_small, BLACK);
    DrawTextRect(mx + 32, sp_y, cw / 2, 76, sl, ALIGN_LEFT | VALIGN_MIDDLE);
    SetFont(f_small, DGRAY);
    DrawTextRect(W - mx - 300, sp_y, 268, 76, sr, ALIGN_RIGHT | VALIGN_MIDDLE);

    draw_page_dots(W, dock_y, 1);
}

static std::vector<std::vector<std::string>> wrap_words_into_lines(const std::string &text, int max_w) {
    std::vector<std::vector<std::string>> lines;
    std::vector<std::string> cur;
    int cur_w = 0;
    int sp_w = StringWidth(" ");
    if (sp_w < 4) sp_w = 8;

    size_t i = 0, n = text.size();
    while (i < n) {
        while (i < n && std::isspace(static_cast<unsigned char>(text[i]))) ++i;
        if (i >= n) break;
        size_t j = i;
        while (j < n && !std::isspace(static_cast<unsigned char>(text[j]))) ++j;
        std::string word = text.substr(i, j - i);
        i = j;

        int ww = StringWidth(word.c_str());
        int need = cur.empty() ? ww : (cur_w + sp_w + ww);
        if (!cur.empty() && need > max_w) {
            lines.push_back(std::move(cur));
            cur.clear();
            cur.push_back(std::move(word));
            cur_w = ww;
        } else {
            if (!cur.empty()) cur_w += sp_w;
            cur_w += ww;
            cur.push_back(std::move(word));
        }
    }
    if (!cur.empty()) lines.push_back(std::move(cur));
    return lines;
}

static void draw_justified_lines(int x, int y, int w, int line_h,
                                 const std::vector<std::vector<std::string>> &lines,
                                 int start_line, int visible_lines) {
    int sp_w = StringWidth(" ");
    if (sp_w < 4) sp_w = 8;
    int total = static_cast<int>(lines.size());
    int end_line = std::min(total, start_line + visible_lines);
    for (int li = start_line; li < end_line; ++li) {
        const auto &words = lines[li];
        int ly = y + (li - start_line) * line_h;
        if (words.empty()) continue;
        bool is_last = (li + 1 == total);
        if (is_last || words.size() == 1) {
            std::string joined;
            for (size_t k = 0; k < words.size(); ++k) {
                if (k > 0) joined.push_back(' ');
                joined += words[k];
            }
            DrawString(x, ly, joined.c_str());
        } else {
            int words_w = 0;
            for (const auto &wd : words) words_w += StringWidth(wd.c_str());
            int gaps = static_cast<int>(words.size()) - 1;
            int extra = w - words_w;
            // Avoid giant rivers on sparse lines
            if (extra < gaps * sp_w || extra > w / 2) {
                std::string joined;
                for (size_t k = 0; k < words.size(); ++k) {
                    if (k > 0) joined.push_back(' ');
                    joined += words[k];
                }
                DrawString(x, ly, joined.c_str());
            } else {
                int cx = x;
                int base_gap = extra / gaps;
                int rem = extra % gaps;
                for (size_t k = 0; k < words.size(); ++k) {
                    DrawString(cx, ly, words[k].c_str());
                    cx += StringWidth(words[k].c_str()) + base_gap + (static_cast<int>(k) < rem ? 1 : 0);
                }
            }
        }
    }
}

static void toggle_book_favorite(int idx) {
    if (idx < 0 || idx >= static_cast<int>(all_books.size())) return;
    BookItem &bk = all_books[idx];
    int new_fav = bk.favorite ? 0 : 1;
    long long now_ts = static_cast<long long>(std::time(nullptr));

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
            sqlite3_step(st);
            sqlite3_finalize(st);
        }
        sqlite3_close(db);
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

    sqlite3 *db = nullptr;
    if (sqlite3_open_v2("/mnt/ext1/system/explorer-3/explorer-3.db", &db, SQLITE_OPEN_READWRITE, nullptr) == 0 && db) {
        sqlite3_busy_timeout(db, 3000);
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
                sqlite3_step(st);
                sqlite3_finalize(st);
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
                sqlite3_step(st);
                sqlite3_finalize(st);
            }
        }
        sqlite3_close(db);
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
                sqlite3_step(st);
                sqlite3_finalize(st);
            }
        }
        sqlite3_close(db);
    }

    bk.collections.erase(bk.collections.begin() + found_pos);
    std::string key = "COLLECTION: " + target_up;
    for (auto &ce : g_collections) {
        if (ce.key == key && ce.count > 0) { ce.count--; break; }
    }
}

static void delete_collection(const std::string &cname) {
    if (cname.empty()) return;
    long long now_ts = static_cast<long long>(std::time(nullptr));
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
            if (sqlite3_prepare_v2(db, "UPDATE bookshelfs_books SET is_deleted = 1, ts = ?1 WHERE bookshelfid = ?2", -1, &st, nullptr) == 0 && st) {
                sqlite3_bind_int64(st, 1, now_ts);
                sqlite3_bind_int64(st, 2, shelf_id);
                sqlite3_step(st);
                sqlite3_finalize(st);
            }
            if (sqlite3_prepare_v2(db, "UPDATE bookshelfs SET is_deleted = 1, ts = ?1 WHERE id = ?2", -1, &st, nullptr) == 0 && st) {
                sqlite3_bind_int64(st, 1, now_ts);
                sqlite3_bind_int64(st, 2, shelf_id);
                sqlite3_step(st);
                sqlite3_finalize(st);
            }
        }
        sqlite3_close(db);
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
            std::string row_txt = (in_coll ? "[v]  " : "[ ]  ") + g_collections[i].label;
            SetFont(f_small, BLACK);
            DrawTextRect(r_coll_rows[i].x + 16, r_coll_rows[i].y, r_coll_rows[i].w - 100, row_h,
                         row_txt.c_str(), ALIGN_LEFT | VALIGN_MIDDLE | DOTS);
            char cb[24];
            std::snprintf(cb, sizeof(cb), "%d", g_collections[i].count);
            SetFont(f_tiny, MGRAY);
            DrawTextRect(r_coll_rows[i].x + r_coll_rows[i].w - 80, r_coll_rows[i].y, 64, row_h,
                         cb, ALIGN_RIGHT | VALIGN_MIDDLE);
        }
    }
}

static void draw_book_detail_view(int W, int dock_y, int dock_h, int idx) {
    int mx = 56;
    // Header: < Back    Tap cover to read
    r_detail_back = {24, 8, 220, 76};
    draw_chevron_left(64, 46, 12, BLACK);
    SetFont(f_med, BLACK);
    DrawTextRect(88, 16, 160, 60, "Back", ALIGN_LEFT | VALIGN_MIDDLE);
    SetFont(f_tiny, MGRAY);
    DrawTextRect(W - 340, 22, 284, 48, "Tap cover to read", ALIGN_RIGHT | VALIGN_MIDDLE);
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
    DrawTextRect(sx + 32, sy + 14, sw - 200, 48, "BOOK STATS", ALIGN_LEFT | VALIGN_MIDDLE);

    // Standard outlined rectangular button matching the app style: STATS >
    int sb_w = 124, sb_h = 42;
    int sb_x = sx + sw - 32 - sb_w;
    int sb_y = sy + 16;
    r_detail_stats_btn = {sb_x - 8, sb_y - 8, sb_w + 16, sb_h + 16};
    FillArea(sb_x, sb_y, sb_w, sb_h, WHITE);
    DrawRect(sb_x, sb_y, sb_w, sb_h, BLACK);
    SetFont(f_tiny, BLACK);
    DrawTextRect(sb_x, sb_y, sb_w, sb_h, "STATS >", ALIGN_CENTER | VALIGN_MIDDLE);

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
            b_ppm = static_cast<double>(hb.pages_read_stat) / (static_cast<double>(hb.read_seconds) / 60.0);
        } else if (g_stats.pages_per_min > 0.0) {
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

    draw_dock(W, dock_y, dock_h);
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

    if (!show_apps_view && !show_gallery_view && edit_dock_slot < 0) {
        if (show_detail_view) {
            draw_book_detail_view(W, dock_y, dock_h, selected_book_idx);
            if (g_cover_dl_state > 0) draw_cover_dl_popup(W, dock_y);
            else if (show_coll_popup) draw_collection_popup(W, dock_y);
            else if (show_cover_menu) draw_cover_action_menu(W, dock_y, selected_book_idx);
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
            draw_dock(W, dock_y, dock_h);
            eink_flush(false);
            return;
        }
        if (g_page == 3) {
            draw_calendar_page(W, dock_y);
            draw_dock(W, dock_y, dock_h);
            eink_flush(false);
            return;
        }
        if (g_page == 4) {
            draw_year_page(W, dock_y);
            draw_dock(W, dock_y, dock_h);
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
            ibitmap *ic = GetResource(kKnownApps[i].icon, nullptr);
            if (ic) {
                DrawBitmap(ax + (cell_w - ic->width) / 2, ay + 24, ic);
            }
            SetFont(f_small, BLACK);
            DrawTextRect(ax + 8, ay + 146, cell_w - 16, 44, kKnownApps[i].label, ALIGN_CENTER | VALIGN_MIDDLE | DOTS);
        }
        FullUpdate();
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
        FullUpdate();
        return;
    }

    // NEW HOME (g_page == 0): 4x3 Book Grid with category switcher, pagination & persistent dock
    int mx = 56;
    int hdr_y = 22;
    int count_w = 180;
    int count_x = W - mx - count_w;
    r_search_btn = {count_x - 124, hdr_y, 56, 56};
    r_search_clear = {0, 0, 0, 0};
    if (g_search_query[0]) r_search_clear = {count_x - 68, hdr_y, 56, 56};
    r_cat_prev = {mx - 12, hdr_y, 56, 56};
    r_cat_next = {r_search_btn.x - 68, hdr_y, 56, 56};
    r_more_btn = {0, 0, 0, 0};

    draw_chevron_left(r_cat_prev.x + r_cat_prev.w / 2, hdr_y + 28, 10, BLACK);
    std::string cat_label = upper_str(g_active_cat_label.empty() ? "ALL BOOKS" : g_active_cat_label);
    int cat_w = r_cat_next.x - (mx + 84);
    r_cat_label_btn = {mx + 44, hdr_y, cat_w + 40, 56};
    SetFont(f_hdr, BLACK);
    if (StringWidth(cat_label.c_str()) > cat_w) SetFont(f_med, BLACK);
    DrawTextRect(mx + 48, hdr_y, cat_w, 56, cat_label.c_str(), ALIGN_LEFT | VALIGN_MIDDLE | DOTS);
    int lw = std::min(cat_w, StringWidth(cat_label.c_str()));
    int caret_x = mx + 48 + lw + 22;
    int caret_y = hdr_y + 28;
    for (int r = 0; r < 9; ++r) {
        DrawLine(caret_x - (9 - r), caret_y - 4 + r, caret_x + (9 - r), caret_y - 4 + r, BLACK);
    }
    draw_chevron_right(r_cat_next.x + r_cat_next.w / 2, hdr_y + 28, 10, BLACK);

    if (g_search_query[0]) {
        FillArea(r_search_btn.x, r_search_btn.y, r_search_btn.w, r_search_btn.h, BLACK);
        DrawRect(r_search_btn.x, r_search_btn.y, r_search_btn.w, r_search_btn.h, BLACK);
    } else {
        FillArea(r_search_btn.x, r_search_btn.y, r_search_btn.w, r_search_btn.h, WHITE);
        DrawRect(r_search_btn.x, r_search_btn.y, r_search_btn.w, r_search_btn.h, MGRAY);
    }
    int sx = r_search_btn.x + 16;
    int sy = r_search_btn.y + 18;
    DrawCircle(sx, sy, 9, g_search_query[0] ? WHITE : BLACK);
    DrawCircle(sx, sy, 6, g_search_query[0] ? BLACK : WHITE);
    DrawLine(sx + 7, sy + 7, sx + 15, sy + 15, g_search_query[0] ? WHITE : BLACK);
    DrawLine(sx + 8, sy + 7, sx + 16, sy + 15, g_search_query[0] ? WHITE : BLACK);
    if (g_search_query[0]) {
        FillArea(r_search_clear.x, r_search_clear.y, r_search_clear.w, r_search_clear.h, WHITE);
        DrawRect(r_search_clear.x, r_search_clear.y, r_search_clear.w, r_search_clear.h, MGRAY);
        int cx = r_search_clear.x + r_search_clear.w / 2;
        int cy = r_search_clear.y + r_search_clear.h / 2;
        DrawLine(cx - 10, cy - 10, cx + 10, cy + 10, BLACK);
        DrawLine(cx - 10, cy + 10, cx + 10, cy - 10, BLACK);
    }

    int total_items = static_cast<int>(cat_book_indices.size());
    char cbuf[32];
    std::snprintf(cbuf, sizeof(cbuf), "%d book%s", total_items, total_items == 1 ? "" : "s");
    r_books_badge = {count_x, hdr_y, count_w, 56};
    fill_round_rect(count_x, hdr_y + 4, count_w, 48, 8, BG_CARD);
    DrawRect(count_x, hdr_y + 4, count_w, 48, MGRAY);
    SetFont(f_tiny, DGRAY);
    DrawTextRect(count_x, hdr_y + 4, count_w, 48, cbuf, ALIGN_CENTER | VALIGN_MIDDLE);

    DrawLine(mx, 90, W - mx, 90, LGRAY);

    // 4x3 Book Cover Grid — pure covers without titles underneath (Opsi 1, exact 2:3 ratio)
    int cols = 4;
    int gw = 248, gh = 372, row_gap = 38;
    int gx_gap = (W - mx * 2 - cols * gw) / (cols - 1);
    int gx0 = mx, gy0 = 122;
    int total_pages = std::max(1, (total_items + 11) / 12);
    if (gallery_page >= total_pages) gallery_page = total_pages - 1;
    int start = gallery_page * 12;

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
    if (total_items == 0) {
        int box_y = gy0 + 220;
        SetFont(g_search_query[0] ? f_med : f_small, MGRAY);
        DrawTextRect(mx, box_y, W - mx * 2, 68,
                     g_search_query[0] ? "No books match your search" : "No books in this category",
                     ALIGN_CENTER | VALIGN_MIDDLE);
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

    if (g_cover_dl_state > 0) draw_cover_dl_popup(W, dock_y);
    else if (show_coll_popup) draw_collection_popup(W, dock_y);
    else if (show_cover_menu) draw_cover_action_menu(W, dock_y, selected_book_idx);

    if (g_sync_state > 0) {
        int pw = std::min(W - 96, 860);
        int ph = (g_sync_state == 1) ? 430 : ((g_sync_state == 2) ? 268 : 304);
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
            const char *opt_labels[3] = {
                "Sync Metadata (Redis)",
                "Cleanup",
                "Fix Progress Read"
            };
            const char *opt_tags[3] = {"Online", "Local", "Local"};
            bool opt_vals[3] = {g_sync_opt_redis, g_sync_opt_cleanup, g_sync_opt_progress};
            int row_h = 72;
            int ry0 = py + 96;
            for (int i = 0; i < 3; ++i) {
                r_sync_opts[i] = {px + 38, ry0 + i * row_h, pw - 76, row_h};
                if (opt_vals[i]) FillArea(r_sync_opts[i].x, r_sync_opts[i].y + 1, r_sync_opts[i].w, row_h - 2, 0xF5F5F5);
                DrawLine(r_sync_opts[i].x, r_sync_opts[i].y + row_h, r_sync_opts[i].x + r_sync_opts[i].w, r_sync_opts[i].y + row_h, 0xEAEAEA);
                std::string row_txt = std::string(opt_vals[i] ? "[v]  " : "[ ]  ") + opt_labels[i];
                SetFont(f_small, BLACK);
                DrawTextRect(r_sync_opts[i].x + 16, r_sync_opts[i].y, r_sync_opts[i].w - 130, row_h,
                             row_txt.c_str(), ALIGN_LEFT | VALIGN_MIDDLE | DOTS);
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

            bool any_sel = g_sync_opt_redis || g_sync_opt_cleanup || g_sync_opt_progress;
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

    // Bottom Dock (removed)
    draw_dock(W, dock_y, dock_h);

    if (show_cat_picker) {
        int pw = W - 112;
        int ph = std::min(dock_y - 160, 1180);
        int px = (W - pw) / 2;
        int py = (dock_y - ph) / 2;
        r_picker_close = {px + pw - 96, py + 12, 84, 72};

        FillArea(px, py, pw, ph, WHITE);
        for (int b = 0; b < 4; ++b) DrawRect(px + b, py + b, pw - b * 2, ph - b * 2, BLACK);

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

    if (edit_dock_slot >= 0) {
        // Highlight selected dock item with dotted outline (matching stock PocketBook)
        const Rect &sel = r_dock[edit_dock_slot];
        draw_dotted_rect(sel.x, sel.y, sel.w, sel.h, DGRAY);

        int pw = 700, rh = 112, ph = rh * 4;
        int arrow_cx = sel.x + sel.w / 2;
        int px = std::max(28, std::min(W - pw - 28, arrow_cx - pw / 2));
        int py = dock_y - ph - 20;

        FillArea(px, py, pw, ph, WHITE);
        static ibitmap *ic_rep = GetResource("desktop_menu_replace_app", nullptr);
        static ibitmap *ic_left = GetResource("desktop_menu_move_left", nullptr);
        static ibitmap *ic_right = GetResource("desktop_menu_move_right", nullptr);
        const char *opts[4] = {
            "Replace application",
            "Move Left",
            "Move Right",
            "Remove from Home Screen",
        };
        ibitmap *icons[4] = {ic_rep, ic_left, ic_right, nullptr};
        for (int i = 0; i < 4; ++i) {
            int oy = py + i * rh;
            r_dock_menu[i] = {px, oy, pw, rh};
            if (i > 0) DrawLine(px + 28, oy, px + pw - 28, oy, LGRAY);
            if (icons[i]) {
                DrawBitmap(px + 20, oy + (rh - icons[i]->height) / 2, icons[i]);
            } else {
                draw_circle_x(px + 66, oy + rh / 2, 24, show_replace_list ? MGRAY : BLACK);
            }
            SetFont(f_med, (show_replace_list && i > 0) ? MGRAY : BLACK);
            DrawString(px + 132, oy + (rh - 34) / 2, opts[i]);
            if (i == 0) {
                draw_triangle_right(px + pw - 42, oy + rh / 2, 9, BLACK);
            }
        }
        // Draw thick 4px black border AFTER icons so nothing overwrites the border
        for (int b = 0; b < 4; ++b) {
            DrawRect(px + b, py + b, pw - b * 2, ph - b * 2, BLACK);
        }
        // Downward pointer triangle anchored to selected dock slot
        int ty = py + ph;
        for (int row = 0; row < 18; ++row) {
            int half = 18 - row;
            DrawLine(arrow_cx - half, ty + row - 4, arrow_cx + half, ty + row - 4, BLACK);
        }
        for (int row = 0; row < 13; ++row) {
            int half = 13 - row;
            DrawLine(arrow_cx - half, ty + row - 4, arrow_cx + half, ty + row - 4, WHITE);
        }

        if (show_replace_list) {
            // Side-by-side Replace application popup, always clamped inside [24, W-24]
            int rpw = 540, rrh = 98;
            int vis = 12;
            int rph = rrh * vis;
            bool place_left = (edit_dock_slot >= 2);
            int rpx = place_left ? 24 : (W - rpw - 24);
            int rpy = std::max(24, UH - rph - 36);
            int ptr_y = py + rh / 2;

            FillArea(rpx, rpy, rpw, rph, WHITE);
            for (int i = 0; i < 16; ++i) {
                if (i >= vis) {
                    r_replace_rows[i] = {0, 0, 0, 0};
                    continue;
                }
                int ry = rpy + i * rrh;
                r_replace_rows[i] = {rpx, ry, rpw, rrh};
                if (i > 0) DrawLine(rpx + 24, ry, rpx + rpw - 24, ry, LGRAY);
                ibitmap *aic = GetResource(kKnownApps[i].icon, nullptr);
                if (aic) {
                    DrawBitmap(rpx + 20, ry + (rrh - aic->height) / 2, aic);
                }
                SetFont(f_med, BLACK);
                DrawString(rpx + 132, ry + (rrh - 34) / 2, kKnownApps[i].label);
            }
            // Right-edge scrollbar indicator
            FillArea(rpx + rpw - 16, rpy + 14, 6, rph * vis / 16, BLACK);
            // Thick 4px black border
            for (int b = 0; b < 4; ++b) {
                DrawRect(rpx + b, rpy + b, rpw - b * 2, rph - b * 2, BLACK);
            }
            // Horizontal pointer triangle toward "Replace application" row
            int ax = place_left ? (rpx + rpw - 4) : rpx;
            int dir = place_left ? 1 : -1;
            for (int col = 0; col < 16; ++col) {
                int half = 16 - col;
                DrawLine(ax + dir * col, ptr_y - half, ax + dir * col, ptr_y + half, BLACK);
            }
            for (int col = 0; col < 11; ++col) {
                int half = 11 - col;
                DrawLine(ax + dir * col, ptr_y - half, ax + dir * col, ptr_y + half, WHITE);
            }
        }
    }

    eink_flush(false);
}

static bool g_app_visible = true;

static void db_watch_timer() {
    if (!g_app_visible) return;
    if (edit_dock_slot < 0 && g_sync_state == 0 && !show_cat_picker && check_db_changed()) {
        load_data();
        load_betterstats_year(g_stats_year);
        load_betterstats_month(g_cal_year, g_cal_month);
        update_category_books();
        use_soft_update = true;
        draw_ui();
    }
    if (g_app_visible) {
        SetHardTimer("db_watch", db_watch_timer, 5000);
    }
}

static void open_book_idx(int idx) {
    if (idx < 0 || idx >= static_cast<int>(all_books.size())) return;
    const BookItem &b = all_books[idx];

    std::string clean_path = b.full_path;
    // Collapse accidental double slashes
    size_t pos = 0;
    while ((pos = clean_path.find("//", pos)) != std::string::npos) {
        clean_path.erase(pos, 1);
    }

    struct stat st{};
    int local_ok = (!clean_path.empty() && stat(clean_path.c_str(), &st) == 0) ? 1 : 0;
    char lbuf[512];
    std::snprintf(lbuf, sizeof(lbuf), "open_book_idx idx=%d id=%lld local=%d cloud=%d ok=%d path=%s",
                  idx, b.id, b.is_local, b.is_cloud, local_ok, clean_path.c_str());
    dbg_log(lbuf);

    if (local_ok) {
        // Normal app in /mnt/ext1/applications/ -> standard OpenBook opens configured reader cleanly
        OpenBook(clean_path.c_str(), "", 0);
        dbg_log("  OpenBook(path, \"\", 0) returned");
        return;
    }
    if (b.is_cloud) {
        // Call stock PocketBook Cloud downloader (exact API used by stock bookshelf.app)
        void *lib = dlopen("/ebrmain/lib/libcommon_utilities.so", RTLD_LAZY);
        if (lib) {
            using InstanceFn = void *(*)();
            using DownloadFn = int (*)(void *, long long);
            auto inst_fn = reinterpret_cast<InstanceFn>(
                dlsym(lib, "_ZN10pocketbook9utilities25DynamicLoadServiceWrapper8InstanceEv"));
            auto dl_fn = reinterpret_cast<DownloadFn>(
                dlsym(lib, "_ZN10pocketbook9utilities25DynamicLoadServiceWrapper26PBCloudDownloadAndOpenBookEx"));
            if (inst_fn && dl_fn) {
                void *inst = inst_fn();
                if (inst) {
                    int rc = dl_fn(inst, b.id);
                    char rbuf[128];
                    std::snprintf(rbuf, sizeof(rbuf), "  PBCloudDownloadAndOpenBook(%lld) rc=%d", b.id, rc);
                    dbg_log(rbuf);
                    return;
                }
            }
        }
        dbg_log("  PBCloudDownloadAndOpenBook unavailable");
    }
}

static void on_sync_progress(int pct, const char *step) {
    g_sync_pct = pct;
    g_sync_step = step ? step : "";
    g_soft_refresh_count = 0; // force smooth live progress bar update
    draw_ui();
}

static int main_handler(int type, int par1, int par2) {
    switch (type) {
    case EVT_INIT: {
        std::remove("/mnt/ext1/applications/bookshelf_cover_debug.log");
        dbg_log("EVT_INIT start");
        SetPanelType(1);
        SetPanelSeparatorEnabled(0);
        f_hdr = OpenFont("LiberationSans", 46, 1);
        f_title = OpenFont("LiberationSans-Bold", 48, 1);
        f_med = OpenFont("LiberationSans", 38, 1);
        f_small = OpenFont("LiberationSans", 34, 1);
        f_tiny = OpenFont("LiberationSans", 29, 1);
        f_label = OpenFont("LiberationSans-Bold", 27, 1);

        load_dock_from_apps_json();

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
        load_betterstats_year(g_stats_year);
        load_betterstats_month(g_cal_year, g_cal_month);
        update_category_books();
        check_db_changed();
        char buf[128];
        std::snprintf(buf, sizeof(buf), "EVT_INIT done, books=%zu", all_books.size());
        dbg_log(buf);
        SetHardTimer("db_watch", db_watch_timer, 3000);
        break;
    }
    case EVT_SHOW:
        dbg_log("EVT_SHOW");
        if (!g_data_loaded || check_db_changed()) {
            load_data();
            load_betterstats_year(g_stats_year);
            load_betterstats_month(g_cal_year, g_cal_month);
            update_category_books();
        }
        draw_ui();
        dbg_log("EVT_SHOW draw_ui done");
        break;
    case EVT_REPAINT:
        draw_ui();
        break;
    case EVT_KEYPRESS:
        if (par1 == KEY_BACK || par1 == KEY_HOME) {
            if (show_cover_menu || show_coll_popup || g_cover_dl_state > 0) {
                show_cover_menu = false;
                show_coll_popup = false;
                g_cover_dl_state = 0;
                draw_ui();
            } else if (g_sync_state == 1 || g_sync_state == 3) {
                g_sync_state = 0;
                draw_ui();
            } else if (show_cat_picker) {
                show_cat_picker = false;
                draw_ui();
            } else if (g_cal_popup_day > 0 || g_year_popup_month > 0) {
                g_cal_popup_day = 0;
                g_year_popup_month = 0;
                draw_ui();
            } else if (show_detail_view) {
                show_detail_view = false;
                draw_ui();
            } else if (show_apps_view) {
                show_apps_view = false;
                draw_ui();
            } else if (show_gallery_view) {
                show_gallery_view = false;
                draw_ui();
            } else if (g_page != 0) {
                g_page = 0;
                draw_ui();
            } else if (g_search_query[0]) {
                g_search_query[0] = '\0';
                gallery_page = 0;
                update_category_books();
                draw_ui();
            } else {
                OpenBook("/ebrmain/bin/bookshelf.app", "", 0);
            }
        } else if (par1 == KEY_PREV || par1 == KEY_LEFT) {
            if (show_gallery_view) {
                if (gallery_page > 0) {
                    --gallery_page;
                    draw_ui();
                }
            } else if (shelf_offset >= 5) {
                shelf_offset -= 5;
                draw_ui();
            }
        } else if (par1 == KEY_NEXT || par1 == KEY_RIGHT) {
            if (show_gallery_view) {
                int total_pages = std::max(1, (static_cast<int>(cat_book_indices.size()) + 11) / 12);
                if (gallery_page + 1 < total_pages) {
                    ++gallery_page;
                    draw_ui();
                }
            } else if (shelf_offset + 5 < static_cast<int>(cat_book_indices.size())) {
                shelf_offset += 5;
                draw_ui();
            }
        }
        break;
    case EVT_POINTERDOWN:
        ptr_down_x = par1;
        ptr_down_y = par2;
        ptr_last_x = par1;
        ptr_last_y = par2;
        ptr_down_ms = now_ms();
        ptr_long_handled = false;
        break;
    case EVT_POINTERMOVE:
        ptr_last_x = par1;
        ptr_last_y = par2;
        break;
    case EVT_POINTERLONG:
        if (!show_apps_view && !show_gallery_view && edit_dock_slot < 0) {
            if (g_page == 0 && show_detail_view == false && show_cat_picker == false &&
                g_sync_state == 0) {
                int start = gallery_page * 12;
                for (int i = 0; i < 12; ++i) {
                    if (r_gal_slots[i].contains(par1, par2) &&
                        start + i < static_cast<int>(cat_book_indices.size())) {
                        selected_book_idx = cat_book_indices[start + i];
                        show_cover_menu = true;
                        ptr_long_handled = true;
                        draw_ui();
                        break;
                    }
                }
                if (ptr_long_handled) break;
            }
            for (int i = 0; i < static_cast<int>(dock_items.size()) && i < 5; ++i) {
                if (r_dock[i].contains(par1, par2)) {
                    edit_dock_slot = i;
                    show_replace_list = false;
                    ptr_long_handled = true;
                    draw_ui();
                    break;
                }
            }
        }
        break;
    case EVT_POINTERUP:
        if (ptr_long_handled) {
            ptr_long_handled = false;
            ptr_down_ms = 0;
            break;
        }
        if (!show_detail_view && g_page == 0 && show_apps_view == false &&
            show_gallery_view == false && show_cat_picker == false &&
            (show_cover_menu || show_coll_popup || g_cover_dl_state > 0)) {
            if (g_cover_dl_state == 2 && r_cover_dl_ok.contains(par1, par2)) {
                g_cover_dl_state = 0;
                draw_ui();
            } else if (show_coll_popup) {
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
                            draw_ui();
                            break;
                        }
                    }
                }
            } else if (show_cover_menu) {
                if (r_menu_fav.contains(par1, par2)) {
                    toggle_book_favorite(selected_book_idx);
                    show_cover_menu = false;
                    update_category_books();
                    draw_ui();
                } else if (r_menu_coll.contains(par1, par2)) {
                    show_cover_menu = false;
                    show_coll_popup = true;
                    g_coll_input[0] = '\0';
                    draw_ui();
                } else if (r_menu_dl_cover.contains(par1, par2)) {
                    show_cover_menu = false;
                    g_cover_dl_state = 1;
                    g_cover_dl_ok = false;
                    g_cover_dl_msg = "";
                    draw_ui();
                    if (selected_book_idx >= 0 && selected_book_idx < static_cast<int>(all_books.size())) {
                        BookItem &bk = all_books[selected_book_idx];
                        if (!bk.fast_hash.empty()) {
                            char out_p[384];
                            std::snprintf(out_p, sizeof(out_p),
                                          "/mnt/ext1/system/cover_chache/hashed/1%s.png",
                                          bk.fast_hash.c_str());
                            char msg[128] = "";
                            int rc = bs_download_cover_from_redis(
                                "/mnt/ext1/applications/config/pbdbfixer.json",
                                bk.fast_hash.c_str(),
                                bk.title.c_str(),
                                out_p, msg, sizeof(msg));
                            g_cover_dl_ok = (rc == 0);
                            g_cover_dl_msg = msg[0] ? msg : (rc == 0 ? "Cover updated" : "Download failed");
                            if (rc == 0) {
                                bk.cover_hero = nullptr;
                                bk.cover_thumb = nullptr;
                                bk.cover_gal = nullptr;
                                bk.cover_hero_tried = false;
                                bk.cover_thumb_tried = false;
                                bk.cover_gal_tried = false;
                            }
                        } else {
                            g_cover_dl_ok = false;
                            g_cover_dl_msg = "Missing book fast_hash";
                        }
                    } else {
                        g_cover_dl_ok = false;
                        g_cover_dl_msg = "No book selected";
                    }
                    g_cover_dl_state = 2;
                    draw_ui();
                } else {
                    show_cover_menu = false;
                    draw_ui();
                }
            }
            ptr_down_ms = 0;
            break;
        }
        // Horizontal swipe navigation between Home (0), Overview (1), Streak (2), Calendar (3), Year (4)
        if (!show_apps_view && !show_gallery_view && !show_detail_view && !show_cat_picker && g_sync_state == 0 && edit_dock_slot < 0 &&
            g_cal_popup_day == 0 && g_year_popup_month == 0) {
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
                        if (g_page == 1 && selected_book_idx >= 0) {
                            g_page = 0;
                            show_detail_view = true;
                        } else {
                            g_page = (g_page > 1) ? g_page - 1 : 0;
                        }
                    }
                    draw_ui();
                }
                break;
            }
        }
        if (!show_apps_view && !show_gallery_view && edit_dock_slot < 0 && show_detail_view) {
            // Vertical swipe or tap inside DESCRIPTION to scroll long synopses
            if (g_desc_max_scroll > 0) {
                int end_y = (par2 == ptr_down_y && ptr_last_y != ptr_down_y) ? ptr_last_y : par2;
                int sdy = end_y - ptr_down_y;
                if (std::abs(sdy) >= 60) {
                    int step = (sdy < 0) ? 3 : -3;
                    int next = std::max(0, std::min(g_desc_max_scroll, g_desc_scroll_line + step));
                    if (next != g_desc_scroll_line) {
                        g_desc_scroll_line = next;
                        use_soft_update = true;
                        draw_ui();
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
                        use_soft_update = true;
                        draw_ui();
                    }
                    ptr_down_ms = 0;
                    break;
                }
            }
            if (g_cover_dl_state > 0) {
                if (g_cover_dl_state == 2 && r_cover_dl_ok.contains(par1, par2)) {
                    g_cover_dl_state = 0;
                    draw_ui();
                }
                ptr_down_ms = 0;
                break;
            }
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
                            draw_ui();
                            break;
                        }
                    }
                }
                ptr_down_ms = 0;
                break;
            }
            if (show_cover_menu) {
                if (r_menu_fav.contains(par1, par2)) {
                    toggle_book_favorite(selected_book_idx);
                    show_cover_menu = false;
                    draw_ui();
                } else if (r_menu_coll.contains(par1, par2)) {
                    show_cover_menu = false;
                    show_coll_popup = true;
                    g_coll_input[0] = '\0';
                    draw_ui();
                } else if (r_menu_dl_cover.contains(par1, par2)) {
                    show_cover_menu = false;
                    g_cover_dl_state = 1;
                    g_cover_dl_ok = false;
                    g_cover_dl_msg = "";
                    draw_ui();
                    if (selected_book_idx >= 0 && selected_book_idx < static_cast<int>(all_books.size())) {
                        BookItem &bk = all_books[selected_book_idx];
                        if (!bk.fast_hash.empty()) {
                            char out_p[384];
                            // On PocketBook Era, cover_chache/hashed always uses prefix 1 even for cloud-synced books
                            std::snprintf(out_p, sizeof(out_p),
                                          "/mnt/ext1/system/cover_chache/hashed/1%s.png",
                                          bk.fast_hash.c_str());
                            char msg[128] = "";
                            int rc = bs_download_cover_from_redis(
                                "/mnt/ext1/applications/config/pbdbfixer.json",
                                bk.fast_hash.c_str(),
                                bk.title.c_str(),
                                out_p, msg, sizeof(msg));
                            g_cover_dl_ok = (rc == 0);
                            g_cover_dl_msg = msg[0] ? msg : (rc == 0 ? "Cover updated" : "Download failed");
                            if (rc == 0) {
                                bk.cover_hero = nullptr;
                                bk.cover_thumb = nullptr;
                                bk.cover_gal = nullptr;
                                bk.cover_hero_tried = false;
                                bk.cover_thumb_tried = false;
                                bk.cover_gal_tried = false;
                            }
                        } else {
                            g_cover_dl_ok = false;
                            g_cover_dl_msg = "Missing book fast_hash";
                        }
                    } else {
                        g_cover_dl_ok = false;
                        g_cover_dl_msg = "No book selected";
                    }
                    g_cover_dl_state = 2;
                    draw_ui();
                } else {
                    show_cover_menu = false;
                    draw_ui();
                }
                ptr_down_ms = 0;
                break;
            }
            if (r_detail_back.contains(par1, par2)) {
                show_detail_view = false;
                draw_ui();
                ptr_down_ms = 0;
                break;
            }
            if (r_detail_stats_btn.contains(par1, par2)) {
                show_detail_view = false;
                g_page = 1;
                draw_ui();
                ptr_down_ms = 0;
                break;
            }
            if (r_hero_cover.contains(par1, par2)) {
                bool is_long = (ptr_down_ms > 0 && (now_ms() - ptr_down_ms) >= 600);
                if (is_long) {
                    show_cover_menu = true;
                    draw_ui();
                } else {
                    open_book_idx(selected_book_idx);
                }
                ptr_down_ms = 0;
                break;
            }
            if (r_quote_box.contains(par1, par2)) {
                g_quote_idx = (g_quote_idx + 1) % kNumQuotes;
                use_soft_update = true;
                draw_ui();
                ptr_down_ms = 0;
                break;
            }
            for (int i = 0; i < static_cast<int>(dock_items.size()) && i < 5; ++i) {
                if (r_dock[i].contains(par1, par2)) {
                    bool is_long = (ptr_down_ms > 0 && (now_ms() - ptr_down_ms) >= 600);
                    ptr_down_ms = 0;
                    if (is_long) {
                        show_detail_view = false;
                        edit_dock_slot = i;
                        show_replace_list = false;
                        draw_ui();
                    } else if (dock_items[i].is_apps || dock_items[i].path.empty()) {
                        show_detail_view = false;
                        show_apps_view = true;
                        draw_ui();
                    } else {
                        launch_external(dock_items[i].path.c_str());
                    }
                    return 0;
                }
            }
            ptr_down_ms = 0;
            break;
        }
        if (!show_apps_view && !show_gallery_view && edit_dock_slot < 0 && g_page != 0) {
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
            // Persistent bottom dock works on all pages
            for (int i = 0; i < static_cast<int>(dock_items.size()) && i < 5; ++i) {
                if (r_dock[i].contains(par1, par2)) {
                    bool is_long = (ptr_down_ms > 0 && (now_ms() - ptr_down_ms) >= 600);
                    ptr_down_ms = 0;
                    if (is_long) {
                        g_page = 0;
                        edit_dock_slot = i;
                        show_replace_list = false;
                        draw_ui();
                    } else if (dock_items[i].is_apps || dock_items[i].path.empty()) {
                        g_page = 0;
                        show_apps_view = true;
                        draw_ui();
                    } else {
                        launch_external(dock_items[i].path.c_str());
                    }
                    return 0;
                }
            }
            if (g_page == 3) {
                if (r_cal_prev.contains(par1, par2)) {
                    if (--g_cal_month < 1) { g_cal_month = 12; --g_cal_year; }
                    load_betterstats_month(g_cal_year, g_cal_month);
                    draw_ui();
                    ptr_down_ms = 0;
                    break;
                } else if (r_cal_next.contains(par1, par2)) {
                    if (++g_cal_month > 12) { g_cal_month = 1; ++g_cal_year; }
                    load_betterstats_month(g_cal_year, g_cal_month);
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
        if (edit_dock_slot >= 0) {
            if (show_replace_list) {
                for (int i = 0; i < 16; ++i) {
                    if (r_replace_rows[i].contains(par1, par2)) {
                        DockItem &d = dock_items[edit_dock_slot];
                        d.id = kKnownApps[i].id;
                        d.label = kKnownApps[i].label;
                        d.path = kKnownApps[i].path;
                        d.icon = GetResource(kKnownApps[i].icon, nullptr);
                        d.is_apps = kKnownApps[i].is_apps;
                        save_dock_to_apps_json();
                        break;
                    }
                }
                show_replace_list = false;
                edit_dock_slot = -1;
                draw_ui();
                break;
            }
            if (r_dock_menu[0].contains(par1, par2)) {
                show_replace_list = true;
                draw_ui();
            } else if (r_dock_menu[1].contains(par1, par2) && edit_dock_slot > 0) {
                std::swap(dock_items[edit_dock_slot], dock_items[edit_dock_slot - 1]);
                save_dock_to_apps_json();
                edit_dock_slot = -1;
                draw_ui();
            } else if (r_dock_menu[2].contains(par1, par2) && edit_dock_slot + 1 < static_cast<int>(dock_items.size())) {
                std::swap(dock_items[edit_dock_slot], dock_items[edit_dock_slot + 1]);
                save_dock_to_apps_json();
                edit_dock_slot = -1;
                draw_ui();
            } else if (r_dock_menu[3].contains(par1, par2) && dock_items.size() > 1) {
                dock_items.erase(dock_items.begin() + edit_dock_slot);
                save_dock_to_apps_json();
                edit_dock_slot = -1;
                draw_ui();
            } else {
                edit_dock_slot = -1;
                draw_ui();
            }
            break;
        }
        if (show_apps_view) {
            if (r_view_close.contains(par1, par2)) {
                show_apps_view = false;
                draw_ui();
            } else {
                for (int i = 0; i < 15; ++i) {
                    if (r_app_slots[i].contains(par1, par2)) {
                        show_apps_view = false;
                        launch_external(kKnownApps[i].path);
                        break;
                    }
                }
            }
            break;
        }
        if (show_gallery_view) {
            if (r_view_close.contains(par1, par2)) {
                show_gallery_view = false;
                draw_ui();
            } else if (r_gal_prev.contains(par1, par2) && gallery_page > 0) {
                --gallery_page;
                draw_ui();
            } else if (r_gal_next.contains(par1, par2)) {
                int total_pages = std::max(1, (static_cast<int>(cat_book_indices.size()) + 11) / 12);
                if (gallery_page + 1 < total_pages) {
                    ++gallery_page;
                    draw_ui();
                }
            } else {
                int start = gallery_page * 12;
                for (int i = 0; i < 12; ++i) {
                    if (r_gal_slots[i].contains(par1, par2) && start + i < static_cast<int>(cat_book_indices.size())) {
                        open_book_idx(cat_book_indices[start + i]);
                        break;
                    }
                }
            }
            break;
        }
        // Online-only Redis Sync popup taps
        if (g_sync_state > 0) {
            if (g_sync_state == 1) {
                if (r_sync_opts[0].contains(par1, par2)) {
                    g_sync_opt_redis = !g_sync_opt_redis;
                    draw_ui();
                } else if (r_sync_opts[1].contains(par1, par2)) {
                    g_sync_opt_cleanup = !g_sync_opt_cleanup;
                    draw_ui();
                } else if (r_sync_opts[2].contains(par1, par2)) {
                    g_sync_opt_progress = !g_sync_opt_progress;
                    draw_ui();
                } else if (r_sync_cancel.contains(par1, par2)) {
                    g_sync_state = 0;
                    draw_ui();
                } else if (r_sync_primary.contains(par1, par2)) {
                    int flags = 0;
                    if (g_sync_opt_redis) flags |= BS_SYNC_FLAG_REDIS;
                    if (g_sync_opt_cleanup) flags |= BS_SYNC_FLAG_CLEANUP;
                    if (g_sync_opt_progress) flags |= BS_SYNC_FLAG_PROGRESS;
                    if (flags != 0) {
                        g_sync_state = 2;
                        g_sync_pct = 5;
                        g_sync_step = g_sync_opt_redis ? "Starting online sync..." : "Starting local maintenance...";
                        draw_ui();

                        bs_db_fix_result res{};
                        int rc = bs_db_fix_run_with_flags(
                            "/mnt/ext1/system/explorer-3/explorer-3.db",
                            "/mnt/ext1/applications/config/pbdbfixer.json",
                            "/mnt/ext1",
                            flags,
                            on_sync_progress,
                            &res);
                        g_sync_ok = (rc == 0 && res.ok);
                        g_sync_msg = res.message;
                        g_sync_state = 3;
                        if (g_sync_ok) {
                            g_detail_synopsis_id = -1;
                            load_data();
                            load_betterstats_year(g_stats_year);
                            load_betterstats_month(g_cal_year, g_cal_month);
                            update_category_books();
                        }
                        draw_ui();
                    }
                }
            } else if (g_sync_state == 3 && r_sync_primary.contains(par1, par2)) {
                g_sync_state = 0;
                draw_ui();
            }
            ptr_down_ms = 0;
            break;
        }
        // Category Picker Popup taps
        if (show_cat_picker) {
            if (r_picker_close.contains(par1, par2)) {
                show_cat_picker = false;
                draw_ui();
            } else if (r_picker_prev.contains(par1, par2) && g_picker_page > 0) {
                --g_picker_page;
                draw_ui();
            } else if (r_picker_next.contains(par1, par2)) {
                const auto &list = (g_picker_tab == 1) ? g_cat_genre
                                 : ((g_picker_tab == 2) ? g_cat_series
                                 : ((g_picker_tab == 3) ? g_cat_authors
                                 : ((g_picker_tab == 4) ? g_cat_favs
                                 : ((g_picker_tab == 5) ? g_collections : g_cat_status))));
                int tp = std::max(1, static_cast<int>((list.size() + 9) / 10));
                if (g_picker_page + 1 < tp) {
                    ++g_picker_page;
                    draw_ui();
                }
            } else {
                bool tab_hit = false;
                for (int i = 0; i < 6; ++i) {
                    if (r_picker_tabs[i].contains(par1, par2)) {
                        g_picker_tab = i;
                        g_picker_page = 0;
                        draw_ui();
                        tab_hit = true;
                        break;
                    }
                }
                if (!tab_hit) {
                    const auto &list = (g_picker_tab == 1) ? g_cat_genre
                                     : ((g_picker_tab == 2) ? g_cat_series
                                     : ((g_picker_tab == 3) ? g_cat_authors
                                     : ((g_picker_tab == 4) ? g_cat_favs
                                     : ((g_picker_tab == 5) ? g_collections : g_cat_status))));
                    int st_idx = g_picker_page * 10;
                    for (int i = 0; i < 10; ++i) {
                        if (g_picker_tab == 5 && r_picker_del[i].contains(par1, par2) && st_idx + i < static_cast<int>(list.size())) {
                            delete_collection(list[st_idx + i].label);
                            draw_ui();
                            break;
                        }
                        if (r_picker_rows[i].contains(par1, par2) && st_idx + i < static_cast<int>(list.size())) {
                            g_active_cat_key = list[st_idx + i].key;
                            g_active_cat_label = list[st_idx + i].label;
                            for (size_t ci = 0; ci < categories.size(); ++ci) {
                                if (categories[ci] == g_active_cat_key) { cat_index = static_cast<int>(ci); break; }
                            }
                            gallery_page = 0;
                            shelf_offset = 0;
                            show_cat_picker = false;
                            update_category_books();
                            draw_ui();
                            break;
                        }
                    }
                }
            }
            ptr_down_ms = 0;
            break;
        }
        // NEW HOME (Book Grid) tap handlers
        if (r_search_clear.contains(par1, par2)) {
            g_search_query[0] = '\0';
            gallery_page = 0;
            update_category_books();
            draw_ui();
        } else if (r_search_btn.contains(par1, par2)) {
            OpenKeyboard("Search books", g_search_query, sizeof(g_search_query) - 1, KBD_NORMAL,
                         [](char *text) {
                             if (text) {
                                 std::strncpy(g_search_query, text, sizeof(g_search_query) - 1);
                                 g_search_query[sizeof(g_search_query) - 1] = '\0';
                             }
                             gallery_page = 0;
                             shelf_offset = 0;
                             update_category_books();
                             draw_ui();
                         });
        } else if (r_books_badge.contains(par1, par2)) {
            g_sync_state = 1;
            draw_ui();
        } else if (r_cat_label_btn.contains(par1, par2)) {
            show_cat_picker = true;
            g_picker_page = 0;
            draw_ui();
        } else if (r_cat_prev.contains(par1, par2)) {
            if (!categories.empty()) {
                cat_index = (cat_index - 1 + static_cast<int>(categories.size())) % static_cast<int>(categories.size());
                g_active_cat_key = categories[cat_index];
                g_active_cat_label = (cat_index < static_cast<int>(g_cat_main.size())) ? g_cat_main[cat_index].label : categories[cat_index];
                gallery_page = 0;
                shelf_offset = 0;
                update_category_books();
                draw_ui();
            }
        } else if (r_cat_next.contains(par1, par2)) {
            if (!categories.empty()) {
                cat_index = (cat_index + 1) % static_cast<int>(categories.size());
                g_active_cat_key = categories[cat_index];
                g_active_cat_label = (cat_index < static_cast<int>(g_cat_main.size())) ? g_cat_main[cat_index].label : categories[cat_index];
                gallery_page = 0;
                shelf_offset = 0;
                update_category_books();
                draw_ui();
            }
        } else if (r_gal_prev.contains(par1, par2) && gallery_page > 0) {
            --gallery_page;
            draw_ui();
        } else if (r_gal_next.contains(par1, par2)) {
            int total_pages = std::max(1, (static_cast<int>(cat_book_indices.size()) + 11) / 12);
            if (gallery_page + 1 < total_pages) {
                ++gallery_page;
                draw_ui();
            }
        } else {
            bool handled = false;
            for (int i = 0; i < static_cast<int>(dock_items.size()) && i < 5; ++i) {
                if (r_dock[i].contains(par1, par2)) {
                    bool is_long = (ptr_down_ms > 0 && (now_ms() - ptr_down_ms) >= 600);
                    ptr_down_ms = 0;
                    if (is_long) {
                        edit_dock_slot = i;
                        show_replace_list = false;
                        draw_ui();
                    } else if (dock_items[i].is_apps || dock_items[i].path.empty()) {
                        show_apps_view = true;
                        draw_ui();
                    } else {
                        launch_external(dock_items[i].path.c_str());
                    }
                    handled = true;
                    break;
                }
            }
            ptr_down_ms = 0;
            if (!handled) {
                int start = gallery_page * 12;
                for (int i = 0; i < 12; ++i) {
                    if (r_gal_slots[i].contains(par1, par2) && start + i < static_cast<int>(cat_book_indices.size())) {
                        selected_book_idx = cat_book_indices[start + i];
                        g_desc_scroll_line = 0;
                        show_detail_view = true;
                        draw_ui();
                        break;
                    }
                }
            }
        }
        break;
    case EVT_HIDE:
        g_app_visible = false;
        ClearTimer(db_watch_timer);
        CloseApp();
        break;
    case EVT_EXIT:
        g_app_visible = false;
        ClearTimer(db_watch_timer);
        free_all_covers();
        if (f_hdr) CloseFont(f_hdr);
        if (f_title) CloseFont(f_title);
        if (f_med) CloseFont(f_med);
        if (f_small) CloseFont(f_small);
        if (f_tiny) CloseFont(f_tiny);
        if (f_label) CloseFont(f_label);
        break;
    }
    return 0;
}

static void ensure_mylib_registered() {
    const char *view_path = "/mnt/ext1/system/config/desktop/view.json";
    const char *bak_path  = "/mnt/ext1/system/config/desktop/view.json.mylib-backup";
    const char *tmp_path  = "/mnt/ext1/system/config/desktop/view.json.mylib-tmp";

    FILE *f = std::fopen(view_path, "rb");
    if (!f) return;
    std::fseek(f, 0, SEEK_END);
    long sz = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (sz <= 0 || sz > 2 * 1024 * 1024) {
        std::fclose(f);
        return;
    }
    std::string raw(static_cast<size_t>(sz), '\0');
    if (std::fread(&raw[0], 1, static_cast<size_t>(sz), f) != static_cast<size_t>(sz)) {
        std::fclose(f);
        return;
    }
    std::fclose(f);

    if (raw.find("\"U_mylib\"") != std::string::npos) return;

    // Backup once if not already backed up
    FILE *bf = std::fopen(bak_path, "rb");
    if (bf) {
        std::fclose(bf);
    } else {
        bf = std::fopen(bak_path, "wb");
        if (bf) {
            std::fwrite(raw.data(), 1, raw.size(), bf);
            std::fclose(bf);
        }
    }

    // 1. Insert entry into "applications": { ... }
    size_t apps_key = raw.find("\"applications\"");
    if (apps_key == std::string::npos) return;
    size_t apps_brace = raw.find('{', apps_key);
    if (apps_brace == std::string::npos) return;
    const std::string entry =
        "\n    \"U_mylib\": {\n"
        "      \"path\": \"/mnt/ext1/applications/MyLib.app\",\n"
        "      \"title\": \"MyLib\",\n"
        "      \"icon\": { \"path\": \"applications/icons/mylib.bmp\" },\n"
        "      \"focused_icon\": { \"path\": \"applications/icons/mylib_f.bmp\" }\n"
        "    },";
    raw.insert(apps_brace + 1, entry);

    // 2. Append "U_mylib" into view.groups[0].apps array
    size_t view_key = raw.find("\"view\"");
    if (view_key != std::string::npos) {
        size_t groups_key = raw.find("\"groups\"", view_key);
        if (groups_key != std::string::npos) {
            size_t g_apps = raw.find("\"apps\"", groups_key);
            if (g_apps != std::string::npos) {
                size_t arr_open = raw.find('[', g_apps);
                if (arr_open != std::string::npos) {
                    size_t arr_close = raw.find(']', arr_open);
                    if (arr_close != std::string::npos) {
                        std::string between = raw.substr(arr_open + 1, arr_close - arr_open - 1);
                        bool empty = (between.find('"') == std::string::npos);
                        raw.insert(arr_close, empty ? "\"U_mylib\"" : ", \"U_mylib\"");
                    }
                }
            }
        }
    }

    FILE *tf = std::fopen(tmp_path, "wb");
    if (!tf) return;
    bool ok = (std::fwrite(raw.data(), 1, raw.size(), tf) == raw.size());
    std::fclose(tf);
    if (ok) {
        std::rename(tmp_path, view_path);
    } else {
        std::remove(tmp_path);
    }
}

extern "C" int mylib_tracker_run(void);

static void ensure_tracker_autostart() {
    const char *handler_dir  = "/mnt/ext1/system/bin";
    const char *handler_path = "/mnt/ext1/system/bin/mylib-handler.app";
    const char *sys_ext      = "/ebrmain/config/extensions.cfg";
    const char *usr_ext      = "/mnt/ext1/system/config/extensions.cfg";
    const char *bak_ext      = "/mnt/ext1/system/config/extensions.cfg.mylib-backup";

    // 1. Write handler wrapper script if missing
    mkdir(handler_dir, 0755);
    FILE *hf = std::fopen(handler_path, "rb");
    if (hf) {
        std::fclose(hf);
    } else {
        hf = std::fopen(handler_path, "wb");
        if (hf) {
            const char *script =
                "#!/bin/sh\n"
                "# MyLib autostart v1\n"
                "self=\"mylib-handler.app\"\n"
                "app=\"/mnt/ext1/applications/MyLib.app\"\n"
                "cfg=\"/mnt/ext1/system/config/extensions.cfg\"\n"
                "[ -f \"$cfg\" ] || cfg=\"/ebrmain/config/extensions.cfg\"\n"
                "[ -x \"$app\" ] && \"$app\" --daemon </dev/null >/dev/null 2>&1 &\n"
                "find_app() {\n"
                "    for dir in /ebrmain/bin /mnt/ext1/system/bin /mnt/ext1/applications; do\n"
                "        [ -x \"$dir/$1\" ] && { echo \"$dir/$1\"; return 0; }\n"
                "    done\n"
                "    return 1\n"
                "}\n"
                "fmt=epub\n"
                "case \"$1\" in\n"
                "    *.fb2|*.fb2.zip|*.fb2.gz) fmt=fb2 ;;\n"
                "    *.[cC][bB][zZ]) fmt=cbz ;;\n"
                "    *.pdf) fmt=pdf ;;\n"
                "esac\n"
                "reader=\"\"\n"
                "apps=$(grep -i \"^$fmt:\" \"$cfg\" 2>/dev/null | head -n 1 | cut -d: -f4)\n"
                "after_self=0\n"
                "IFS=,\n"
                "for name in $apps; do\n"
                "    if [ \"$after_self\" = 0 ]; then\n"
                "        [ \"$name\" = \"$self\" ] && after_self=1\n"
                "        continue\n"
                "    fi\n"
                "    reader=$(find_app \"$name\") && break\n"
                "    case \"$name\" in\n"
                "        *_with_*) reader=$(find_app \"${name%%_with_*}.app\") && break ;;\n"
                "    esac\n"
                "done\n"
                "unset IFS\n"
                "[ -n \"$reader\" ] || reader=\"/ebrmain/bin/eink-reader.app\"\n"
                "exec \"$reader\" \"$@\"\n";
            std::fputs(script, hf);
            std::fclose(hf);
            chmod(handler_path, 0755);
        }
    }

    // 2. Patch user extensions.cfg once (backing up first)
    std::string raw;
    FILE *ef = std::fopen(usr_ext, "rb");
    if (!ef) ef = std::fopen(sys_ext, "rb");
    if (ef) {
        std::fseek(ef, 0, SEEK_END);
        long sz = std::ftell(ef);
        std::fseek(ef, 0, SEEK_SET);
        if (sz > 0 && sz < 512 * 1024) {
            raw.resize(static_cast<size_t>(sz));
            if (std::fread(&raw[0], 1, static_cast<size_t>(sz), ef) != static_cast<size_t>(sz)) {
                raw.clear();
            }
        }
        std::fclose(ef);
    }

    if (!raw.empty() && raw.find("mylib-handler.app") == std::string::npos) {
        FILE *bf = std::fopen(bak_ext, "rb");
        if (bf) {
            std::fclose(bf);
        } else {
            bf = std::fopen(bak_ext, "wb");
            if (bf) {
                std::fwrite(raw.data(), 1, raw.size(), bf);
                std::fclose(bf);
            }
        }

        const char *exts[] = {"epub:", "pdf:", "fb2:", "cbz:"};
        std::string out;
        out.reserve(raw.size() + 256);
        size_t pos = 0;
        while (pos < raw.size()) {
            size_t nl = raw.find('\n', pos);
            if (nl == std::string::npos) nl = raw.size();
            std::string line = raw.substr(pos, nl - pos);
            for (const char *ex : exts) {
                if (line.compare(0, std::strlen(ex), ex) == 0) {
                    // Find 3rd colon (field 4 is handler list)
                    int colons = 0;
                    for (size_t c = 0; c < line.size(); ++c) {
                        if (line[c] == ':') {
                            ++colons;
                            if (colons == 3) {
                                line.insert(c + 1, "mylib-handler.app,");
                                break;
                            }
                        }
                    }
                    break;
                }
            }
            out += line;
            if (nl < raw.size()) out += '\n';
            pos = nl + 1;
        }
        FILE *wf = std::fopen(usr_ext, "wb");
        if (wf) {
            std::fwrite(out.data(), 1, out.size(), wf);
            std::fclose(wf);
        }
    }

    // 3. Start daemon right away in background (PID lock prevents duplicates)
    if (std::system("/mnt/ext1/applications/MyLib.app --daemon </dev/null >/dev/null 2>&1 &") != 0) {
        // Ignore launch failure
    }
}

int main(int argc, char **argv) {
    if (argc > 1 && std::strcmp(argv[1], "--daemon") == 0) {
        return mylib_tracker_run();
    }
    ensure_mylib_registered();
    ensure_tracker_autostart();
    InkViewMain(main_handler);
    return 0;
}
