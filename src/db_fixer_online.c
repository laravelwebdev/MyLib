#define _POSIX_C_SOURCE 200809L

#include "db_fixer_online.h"
#include "config.h"

#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#include "stb_image.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

#include "sqlite3.h"

#include <ctype.h>
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <time.h>
#include <unistd.h>

#define MAX_JSON_SIZE (16U * 1024U * 1024U)
#define MAX_HTTP_RESP (16U * 1024U * 1024U)

static const char *const JUNK_FOLDERS[] = {
    ".Spotlight-V100",
    ".fseventsd",
    "System Volume Information"
};

typedef struct {
    char *key;
    char *title;
    char *authors;
    char *series;
    int has_num;
    double numinseries;
    char *filename;
    char *pb_cloud_filename;
    char *pb_fast_hash;
    char *drive_file_id;
    char *category;
    char *description;
    char *cover_image;
    int is_deleted;
} fixer_book;

typedef struct {
    fixer_book *items;
    size_t count;
    size_t cap;
} fixer_book_list;

typedef struct {
    int64_t id;
    char *title;
    char *author;
    char *series;
    int has_num;
    double numinseries;
    char *category;
    char *description;
    int has_local;
    int touched_genre;
    int deleted;
} db_book_row;

typedef struct {
    char *filename_lower;
    size_t row_idx;
} db_filename_map;

typedef struct {
    char *hash;
    size_t row_idx;
} db_hash_map;

typedef struct {
    char *key;
    int64_t id;
} genre_map_entry;

static void set_msg(bs_db_fix_result *out, const char *msg)
{
    snprintf(out->message, sizeof(out->message), "%s", msg ? msg : "");
}

static char *dup_str(const char *s)
{
    if (!s)
        s = "";
    size_t n = strlen(s);
    char *copy = malloc(n + 1);
    if (copy)
        memcpy(copy, s, n + 1);
    return copy;
}

static char *dup_trimmed(const char *s)
{
    if (!s)
        return dup_str("");
    while (*s && isspace((unsigned char)*s))
        ++s;
    size_t n = strlen(s);
    while (n > 0 && isspace((unsigned char)s[n - 1]))
        --n;
    char *copy = malloc(n + 1);
    if (copy) {
        memcpy(copy, s, n);
        copy[n] = '\0';
    }
    return copy;
}

static char *dup_lower_ascii(const char *s)
{
    char *copy = dup_str(s);
    if (!copy)
        return NULL;
    for (unsigned char *p = (unsigned char *)copy; *p; ++p)
        if (*p < 0x80)
            *p = (unsigned char)tolower(*p);
    return copy;
}

static char *dup_basename_trimmed(const char *path)
{
    if (!path)
        return dup_str("");
    char *trimmed = dup_trimmed(path);
    if (!trimmed)
        return NULL;
    const char *slash = strrchr(trimmed, '/');
    if (!slash)
        return trimmed;
    char *base = dup_trimmed(slash + 1);
    free(trimmed);
    return base;
}

static void first_char_upper(const char *s, char out[8])
{
    out[0] = '\0';
    if (!s || !*s)
        return;
    unsigned char c = (unsigned char)s[0];
    if (c < 0x80) {
        out[0] = (char)toupper(c);
        out[1] = '\0';
        return;
    }
    size_t len = 1;
    if ((c & 0xE0) == 0xC0) len = 2;
    else if ((c & 0xF0) == 0xE0) len = 3;
    else if ((c & 0xF8) == 0xF0) len = 4;
    size_t avail = strlen(s);
    if (len > avail) len = avail;
    if (len > 7) len = 7;
    memcpy(out, s, len);
    out[len] = '\0';
}

static void free_book(fixer_book *b)
{
    free(b->key);
    free(b->title);
    free(b->authors);
    free(b->series);
    free(b->filename);
    free(b->pb_cloud_filename);
    free(b->pb_fast_hash);
    free(b->drive_file_id);
    free(b->category);
    free(b->description);
    free(b->cover_image);
    memset(b, 0, sizeof(*b));
}

static void free_book_list(fixer_book_list *list)
{
    for (size_t i = 0; i < list->count; ++i)
        free_book(&list->items[i]);
    free(list->items);
    memset(list, 0, sizeof(*list));
}

static int push_book(fixer_book_list *list, fixer_book *book)
{
    if (list->count == list->cap) {
        size_t new_cap = list->cap ? list->cap * 2 : 32;
        fixer_book *grown = realloc(list->items, new_cap * sizeof(*grown));
        if (!grown) {
            free_book(book);
            return -1;
        }
        list->items = grown;
        list->cap = new_cap;
    }
    list->items[list->count++] = *book;
    memset(book, 0, sizeof(*book));
    return 0;
}

static int read_text_file(const char *path, char **out_data, size_t *out_size)
{
    *out_data = NULL;
    *out_size = 0;
    FILE *f = fopen(path, "rb");
    if (!f)
        return 0;
    struct stat st;
    if (fstat(fileno(f), &st) != 0 || st.st_size < 0
        || (size_t)st.st_size > MAX_JSON_SIZE) {
        fclose(f);
        return 0;
    }
    size_t sz = (size_t)st.st_size;
    char *buf = malloc(sz + 1);
    if (!buf) {
        fclose(f);
        return 0;
    }
    size_t got = sz > 0 ? fread(buf, 1, sz, f) : 0;
    int ok = !ferror(f) && got == sz;
    fclose(f);
    if (!ok) {
        free(buf);
        return 0;
    }
    buf[sz] = '\0';
    *out_data = buf;
    *out_size = sz;
    return 1;
}

/* ─── Config & JSON parsing via SQLite JSON1 ─────────────────────────────── */

/* ─── HTTP / Cloudflare D1 Sync helpers via libcurl (dlopen) ─────────────── */

typedef struct {
    char *data;
    size_t size;
    size_t cap;
    int overflow;
} curl_buf;

static size_t curl_write_cb(char *ptr, size_t size, size_t nmemb, void *userdata)
{
    curl_buf *buf = (curl_buf *)userdata;
    if (size && nmemb > ((size_t)-1) / size)
        return 0;
    size_t total = size * nmemb;
    if (buf->size + total > MAX_HTTP_RESP) {
        buf->overflow = 1;
        return 0;
    }
    if (buf->size + total + 1 > buf->cap) {
        size_t new_cap = buf->cap ? buf->cap * 2 : 4096;
        while (new_cap < buf->size + total + 1)
            new_cap *= 2;
        char *grown = realloc(buf->data, new_cap);
        if (!grown)
            return 0;
        buf->data = grown;
        buf->cap = new_cap;
    }
    memcpy(buf->data + buf->size, ptr, total);
    buf->size += total;
    buf->data[buf->size] = '\0';
    return total;
}

static int is_sync_cancelled(void);

static pthread_mutex_t g_libcurl_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_once_t g_libcurl_once = PTHREAD_ONCE_INIT;
static void *g_libcurl_handle = NULL;

static void init_libcurl_global(void)
{
    if (!g_libcurl_handle) return;
    typedef int (*global_init_fn)(long);
    global_init_fn ginit = (global_init_fn)dlsym(g_libcurl_handle, "curl_global_init");
    if (ginit) ginit(3L /* CURL_GLOBAL_DEFAULT */);
}

static void *get_libcurl_cached(void)
{
    pthread_mutex_lock(&g_libcurl_mu);
    if (!g_libcurl_handle) {
        g_libcurl_handle = dlopen("libcurl.so.4", RTLD_LAZY);
        if (!g_libcurl_handle) g_libcurl_handle = dlopen("libcurl.so", RTLD_LAZY);
    }
    void *lib = g_libcurl_handle;
    pthread_mutex_unlock(&g_libcurl_mu);
    if (lib) pthread_once(&g_libcurl_once, init_libcurl_global);
    return lib;
}

typedef struct {
    void *lib;
    void *curl;
    void *(*easy_init)(void);
    int (*easy_setopt)(void *, int, ...);
    int (*easy_perform)(void *);
    int (*easy_getinfo)(void *, int, ...);
    void (*easy_reset)(void *);
    void (*easy_cleanup)(void *);
    void *(*slist_append)(void *, const char *);
    void (*slist_free)(void *);
    long last_http_code;
    int last_curl_res;
} cf_http_session;

static void cf_http_session_close(cf_http_session *s)
{
    if (!s) return;
    if (s->curl && s->easy_cleanup) {
        s->easy_cleanup(s->curl);
    }
    memset(s, 0, sizeof(*s));
}

static int cf_http_session_init(cf_http_session *s)
{
    memset(s, 0, sizeof(*s));
    void *lib = get_libcurl_cached();
    if (!lib) return 0;

    s->lib = lib;
    s->easy_init = (void *(*)(void))dlsym(lib, "curl_easy_init");
    s->easy_setopt = (int (*)(void *, int, ...))dlsym(lib, "curl_easy_setopt");
    s->easy_perform = (int (*)(void *))dlsym(lib, "curl_easy_perform");
    s->easy_getinfo = (int (*)(void *, int, ...))dlsym(lib, "curl_easy_getinfo");
    s->easy_reset = (void (*)(void *))dlsym(lib, "curl_easy_reset");
    s->easy_cleanup = (void (*)(void *))dlsym(lib, "curl_easy_cleanup");
    s->slist_append = (void *(*)(void *, const char *))dlsym(lib, "curl_slist_append");
    s->slist_free = (void (*)(void *))dlsym(lib, "curl_slist_free_all");

    if (!s->easy_init || !s->easy_setopt || !s->easy_perform ||
        !s->easy_cleanup || !s->slist_append || !s->slist_free) {
        memset(s, 0, sizeof(*s));
        return 0;
    }
    s->curl = s->easy_init();
    if (!s->curl) {
        memset(s, 0, sizeof(*s));
        return 0;
    }
    return 1;
}

static int sync_xferinfo_cb(void *p, long long dltotal, long long dlnow,
                            long long ultotal, long long ulnow)
{
    (void)p; (void)dltotal; (void)dlnow; (void)ultotal; (void)ulnow;
    return is_sync_cancelled() ? 1 : 0;
}

/* ─── SQLite DB operations (mirrors PBDBFixer database.rs) ───────────────── */

static int opt_f64_eq(int ha, double a, int hb, double b)
{
    if (ha && hb)
        return fabs(a - b) < 1e-9;
    return !ha && !hb;
}

static int cmp_hash_map(const void *a, const void *b)
{
    const db_hash_map *ha = (const db_hash_map *)a;
    const db_hash_map *hb = (const db_hash_map *)b;
    return strcmp(ha->hash ? ha->hash : "", hb->hash ? hb->hash : "");
}

static int cmp_filename_map(const void *a, const void *b)
{
    const db_filename_map *fa = (const db_filename_map *)a;
    const db_filename_map *fb = (const db_filename_map *)b;
    return strcmp(fa->filename_lower ? fa->filename_lower : "",
                  fb->filename_lower ? fb->filename_lower : "");
}

static int find_row_by_id(const db_book_row *rows, size_t count, int64_t id)
{
    size_t lo = 0, hi = count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (rows[mid].id == id) return (int)mid;
        if (rows[mid].id < id) lo = mid + 1;
        else hi = mid;
    }
    return -1;
}

static int find_by_hash(const db_hash_map *maps, size_t sorted_count,
                        size_t total_count, const char *hash)
{
    if (!hash || !*hash) return -1;
    char low[64];
    size_t n = strlen(hash);
    if (n < sizeof(low)) {
        for (size_t i = 0; i < n; ++i)
            low[i] = (char)((unsigned char)hash[i] < 0x80 ? tolower((unsigned char)hash[i]) : hash[i]);
        low[n] = '\0';
        size_t lo = 0, hi = sorted_count;
        while (lo < hi) {
            size_t mid = lo + (hi - lo) / 2;
            int cmp = strcmp(maps[mid].hash ? maps[mid].hash : "", low);
            if (cmp == 0) return (int)maps[mid].row_idx;
            if (cmp < 0) lo = mid + 1;
            else hi = mid;
        }
        for (size_t i = sorted_count; i < total_count; ++i) {
            if (maps[i].hash && strcmp(maps[i].hash, low) == 0)
                return (int)maps[i].row_idx;
        }
        return -1;
    }
    for (size_t i = 0; i < total_count; ++i)
        if (maps[i].hash && strcasecmp(maps[i].hash, hash) == 0)
            return (int)maps[i].row_idx;
    return -1;
}

static int find_by_filename(const db_filename_map *maps, size_t sorted_count,
                            size_t total_count, const char *lower_name)
{
    if (!lower_name || !*lower_name) return -1;
    size_t lo = 0, hi = sorted_count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        int cmp = strcmp(maps[mid].filename_lower ? maps[mid].filename_lower : "", lower_name);
        if (cmp == 0) return (int)maps[mid].row_idx;
        if (cmp < 0) lo = mid + 1;
        else hi = mid;
    }
    for (size_t i = sorted_count; i < total_count; ++i)
        if (maps[i].filename_lower && strcmp(maps[i].filename_lower, lower_name) == 0)
            return (int)maps[i].row_idx;
    return -1;
}

static int table_has_column(sqlite3 *db, const char *table, const char *col)
{
    char sql[128];
    snprintf(sql, sizeof(sql), "PRAGMA table_info(%s)", table);
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) != SQLITE_OK)
        return 0;
    int found = 0;
    while (sqlite3_step(st) == SQLITE_ROW) {
        const char *name = (const char *)sqlite3_column_text(st, 1);
        if (name && strcasecmp(name, col) == 0) {
            found = 1;
            break;
        }
    }
    sqlite3_finalize(st);
    return found;
}

static int parse_hex_blob16(const char *hex, unsigned char out[16])
{
    if (!hex || strlen(hex) != 32) return 0;
    for (int i = 0; i < 16; ++i) {
        char a = hex[i * 2], b = hex[i * 2 + 1];
        int hi = (a >= '0' && a <= '9') ? (a - '0')
               : (a >= 'a' && a <= 'f') ? (a - 'a' + 10)
               : (a >= 'A' && a <= 'F') ? (a - 'A' + 10) : -1;
        int lo = (b >= '0' && b <= '9') ? (b - '0')
               : (b >= 'a' && b <= 'f') ? (b - 'a' + 10)
               : (b >= 'A' && b <= 'F') ? (b - 'A' + 10) : -1;
        if (hi < 0 || lo < 0) return 0;
        out[i] = (unsigned char)((hi << 4) | lo);
    }
    return 1;
}

typedef struct {
    char old_h[33];
    char new_h[33];
} cover_rename_pair;

typedef struct {
    cover_rename_pair *items;
    size_t count;
    size_t cap;
} cover_rename_list;

static void free_cover_renames(cover_rename_list *list)
{
    if (!list) return;
    free(list->items);
    memset(list, 0, sizeof(*list));
}

static void push_cover_rename(cover_rename_list *list, const char *old_hash, const char *new_hash)
{
    if (!list || !old_hash || !new_hash || strlen(old_hash) != 32 || strlen(new_hash) != 32)
        return;
    char ol[33], nl[33];
    for (int i = 0; i < 32; ++i) {
        ol[i] = (char)tolower((unsigned char)old_hash[i]);
        nl[i] = (char)tolower((unsigned char)new_hash[i]);
    }
    ol[32] = '\0';
    nl[32] = '\0';
    if (strcmp(ol, nl) == 0) return;
    if (list->count == list->cap) {
        size_t nc = list->cap ? list->cap * 2 : 8;
        cover_rename_pair *np = (cover_rename_pair *)realloc(list->items, nc * sizeof(*np));
        if (!np) return;
        list->items = np;
        list->cap = nc;
    }
    memcpy(list->items[list->count].old_h, ol, 33);
    memcpy(list->items[list->count].new_h, nl, 33);
    list->count++;
}

/* Conservative check: returns 1 if hash_low is still referenced by any row in
 * files or books_fast_hashes, or if the reference check cannot be completed. */
static int is_hash_referenced_in_db(sqlite3 *db, const char *hash_low)
{
    if (!db || !hash_low || strlen(hash_low) != 32) return 1;
    unsigned char blob[16];
    int has_blob = parse_hex_blob16(hash_low, blob);

    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db,
            "SELECT 1 FROM files WHERE (typeof(fast_hash)='blob' AND fast_hash=?1)"
            " OR (typeof(fast_hash)='text' AND lower(fast_hash)=?2) LIMIT 1",
            -1, &st, NULL) != SQLITE_OK || !st) {
        if (st) sqlite3_finalize(st);
        return 1;
    }
    if (has_blob) sqlite3_bind_blob(st, 1, blob, 16, SQLITE_TRANSIENT);
    else sqlite3_bind_null(st, 1);
    sqlite3_bind_text(st, 2, hash_low, 32, SQLITE_TRANSIENT);
    int hit = (sqlite3_step(st) == SQLITE_ROW);
    sqlite3_finalize(st);
    if (hit) return 1;

    st = NULL;
    if (sqlite3_prepare_v2(db,
            "SELECT 1 FROM books_fast_hashes WHERE (typeof(fast_hash)='blob' AND fast_hash=?1)"
            " OR (typeof(fast_hash)='text' AND lower(fast_hash)=?2) LIMIT 1",
            -1, &st, NULL) == SQLITE_OK && st) {
        if (has_blob) sqlite3_bind_blob(st, 1, blob, 16, SQLITE_TRANSIENT);
        else sqlite3_bind_null(st, 1);
        sqlite3_bind_text(st, 2, hash_low, 32, SQLITE_TRANSIENT);
        hit = (sqlite3_step(st) == SQLITE_ROW);
        sqlite3_finalize(st);
        if (hit) return 1;
    }
    return 0;
}

static int rename_cached_cover_hash(const char *old_hash, const char *new_hash)
{
    if (!old_hash || !new_hash || strlen(old_hash) != 32 || strlen(new_hash) != 32)
        return 0;
    char old_low[33], new_low[33];
    for (int i = 0; i < 32; ++i) {
        old_low[i] = (char)tolower((unsigned char)old_hash[i]);
        new_low[i] = (char)tolower((unsigned char)new_hash[i]);
    }
    old_low[32] = '\0';
    new_low[32] = '\0';
    if (strcmp(old_low, new_low) == 0)
        return 0;

    static const int sids[3] = {1, 2, 0};
    static const char *exts[3] = {".png", ".jpg", ".jpeg"};
    struct stat cst;
    char probe[384];
    for (int si = 0; si < 3; ++si) {
        for (int ei = 0; ei < 3; ++ei) {
            snprintf(probe, sizeof(probe), MYLIB_COVER_HASH_DIR "/%d%s%s",
                     sids[si], new_low, exts[ei]);
            if (stat(probe, &cst) == 0)
                return 0;
        }
    }

    char old_cov[384], new_cov[384];
    for (int si = 0; si < 3; ++si) {
        for (int ei = 0; ei < 3; ++ei) {
            snprintf(old_cov, sizeof(old_cov), MYLIB_COVER_HASH_DIR "/%d%s%s",
                     sids[si], old_low, exts[ei]);
            if (stat(old_cov, &cst) == 0) {
                snprintf(new_cov, sizeof(new_cov), MYLIB_COVER_HASH_DIR "/1%s%s",
                         new_low, exts[ei]);
                if (rename(old_cov, new_cov) == 0)
                    return 1;
            }
        }
    }
    return 0;
}

static void apply_cover_renames_safe(const char *explorer_path, const cover_rename_list *list)
{
    if (!explorer_path || !*explorer_path || !list || list->count == 0)
        return;
    sqlite3 *edb = NULL;
    if (sqlite3_open_v2(explorer_path, &edb, SQLITE_OPEN_READONLY, NULL) != SQLITE_OK || !edb) {
        if (edb) sqlite3_close(edb);
        return;
    }
    sqlite3_busy_timeout(edb, 1500);
    for (size_t i = 0; i < list->count; ++i) {
        if (!is_hash_referenced_in_db(edb, list->items[i].old_h)) {
            rename_cached_cover_hash(list->items[i].old_h, list->items[i].new_h);
        }
    }
    sqlite3_close(edb);
}

static int sync_json_to_db(sqlite3 *db, const fixer_book_list *books,
                           bs_db_fix_result *stat,
                           cover_rename_list *out_renames)
{
    if (books->count == 0)
        return 1;

    if (!table_has_column(db, "books_impl", "description")) {
        if (sqlite3_exec(db, "ALTER TABLE books_impl ADD COLUMN description TEXT",
                         NULL, NULL, NULL) != SQLITE_OK)
            return 0;
    }
    if (!table_has_column(db, "books_impl", "drive_file_id")) {
        sqlite3_exec(db, "ALTER TABLE books_impl ADD COLUMN drive_file_id TEXT", NULL, NULL, NULL);
    }
    if (!table_has_column(db, "books_impl", "pending_fast_hash")) {
        sqlite3_exec(db, "ALTER TABLE books_impl ADD COLUMN pending_fast_hash TEXT", NULL, NULL, NULL);
    }

    db_book_row *rows = NULL;
    size_t row_count = 0, row_cap = 0;
    db_filename_map *fmap = NULL;
    size_t fmap_count = 0, fmap_cap = 0;
    db_hash_map *hmap = NULL;
    size_t hmap_count = 0, hmap_cap = 0;

    sqlite3_stmt *sel = NULL;
    const char *sel_sql =
        "SELECT f.filename, b.id, b.title, b.author, b.series, b.numinseries,"
        " IFNULL(b.description,''), IFNULL(f.storageid, 1)"
        " FROM files f JOIN books_impl b ON b.id = f.book_id"
        " ORDER BY b.id";
    if (sqlite3_prepare_v2(db, sel_sql, -1, &sel, NULL) != SQLITE_OK)
        return 0;
    while (sqlite3_step(sel) == SQLITE_ROW) {
        const char *fn = (const char *)sqlite3_column_text(sel, 0);
        int64_t id = sqlite3_column_int64(sel, 1);
        int st_id = sqlite3_column_int(sel, 7);
        size_t idx;
        if (row_count > 0 && rows[row_count - 1].id == id) {
            idx = row_count - 1;
            if (st_id != 2) rows[idx].has_local = 1;
        } else {
            if (row_count == row_cap) {
                size_t nc = row_cap ? row_cap * 2 : 64;
                db_book_row *gr = realloc(rows, nc * sizeof(*gr));
                if (!gr) { sqlite3_finalize(sel); goto fail; }
                rows = gr;
                row_cap = nc;
            }
            idx = row_count;
            db_book_row *r = &rows[row_count];
            memset(r, 0, sizeof(*r));
            r->id = id;
            r->has_local = (st_id != 2) ? 1 : 0;
            r->title = dup_str((const char *)sqlite3_column_text(sel, 2));
            r->author = dup_str((const char *)sqlite3_column_text(sel, 3));
            r->series = dup_str((const char *)sqlite3_column_text(sel, 4));
            if (sqlite3_column_type(sel, 5) != SQLITE_NULL) {
                r->has_num = 1;
                r->numinseries = sqlite3_column_double(sel, 5);
            }
            r->description = dup_str((const char *)sqlite3_column_text(sel, 6));
            ++row_count;
        }
        if (fn && *fn) {
            char *fl = dup_lower_ascii(fn);
            if (fl) {
                if (fmap_count == fmap_cap) {
                    size_t nc = fmap_cap ? fmap_cap * 2 : 64;
                    db_filename_map *gf = realloc(fmap, nc * sizeof(*gf));
                    if (!gf) { free(fl); sqlite3_finalize(sel); goto fail; }
                    fmap = gf;
                    fmap_cap = nc;
                }
                fmap[fmap_count].filename_lower = fl;
                fmap[fmap_count].row_idx = idx;
                ++fmap_count;
            }
        }
    }
    sqlite3_finalize(sel);
    if (fmap_count > 1)
        qsort(fmap, fmap_count, sizeof(*fmap), cmp_filename_map);
    size_t fmap_sorted = fmap_count;

    /* Optional fast-hash map (books_fast_hashes + files.fast_hash). */
    const char *hash_queries[2] = {
        "SELECT CASE WHEN typeof(fast_hash)='text' AND length(fast_hash)=32 THEN lower(fast_hash) ELSE lower(hex(fast_hash)) END, book_id FROM books_fast_hashes WHERE fast_hash IS NOT NULL",
        "SELECT CASE WHEN typeof(fast_hash)='text' AND length(fast_hash)=32 THEN lower(fast_hash) ELSE lower(hex(fast_hash)) END, book_id FROM files WHERE fast_hash IS NOT NULL"
    };
    for (int q = 0; q < 2; ++q) {
        sqlite3_stmt *hsel = NULL;
        if (sqlite3_prepare_v2(db, hash_queries[q], -1, &hsel, NULL) != SQLITE_OK)
            continue;
        while (sqlite3_step(hsel) == SQLITE_ROW) {
            const char *h = (const char *)sqlite3_column_text(hsel, 0);
            int64_t bid = sqlite3_column_int64(hsel, 1);
            if (!h || !*h)
                continue;
            int idx = find_row_by_id(rows, row_count, bid);
            if (idx >= 0) {
                if (hmap_count == hmap_cap) {
                    size_t nc = hmap_cap ? hmap_cap * 2 : 64;
                    db_hash_map *gh = realloc(hmap, nc * sizeof(*gh));
                    if (!gh) { sqlite3_finalize(hsel); goto fail; }
                    hmap = gh;
                    hmap_cap = nc;
                }
                hmap[hmap_count].hash = dup_lower_ascii(h);
                hmap[hmap_count].row_idx = (size_t)idx;
                ++hmap_count;
            }
        }
        sqlite3_finalize(hsel);
    }
    if (hmap_count > 1)
        qsort(hmap, hmap_count, sizeof(*hmap), cmp_hash_map);
    size_t hmap_sorted = hmap_count;

    sqlite3_stmt *upd = NULL;
    if (sqlite3_prepare_v2(db,
            "UPDATE books_impl SET title=?1, author=?2, series=?3,"
            " numinseries=?4, description=?5,"
            " drive_file_id=CASE WHEN length(IFNULL(drive_file_id,''))=0 THEN ?7 ELSE drive_file_id END,"
            " pending_fast_hash=CASE WHEN ?8 = 1 THEN lower(?9) ELSE NULL END WHERE id=?6",
            -1, &upd, NULL) != SQLITE_OK)
        goto fail;

    sqlite3_stmt *fd = NULL;
    sqlite3_prepare_v2(db, "SELECT id FROM books_impl WHERE drive_file_id = ?1 LIMIT 1", -1, &fd, NULL);
    sqlite3_stmt *up_pend = NULL;
    sqlite3_prepare_v2(db,
        "UPDATE books_impl SET pending_fast_hash = lower(?1),"
        " drive_file_id = CASE WHEN length(IFNULL(drive_file_id,''))=0 THEN ?3 ELSE drive_file_id END"
        " WHERE id = ?2 AND (IFNULL(pending_fast_hash,'') != lower(?1)"
        " OR (length(?3) > 0 AND length(IFNULL(drive_file_id,'')) = 0))",
        -1, &up_pend, NULL);
    sqlite3_stmt *up_dfid = NULL;
    sqlite3_prepare_v2(db,
        "UPDATE books_impl SET drive_file_id = ?1, pending_fast_hash = NULL"
        " WHERE id = ?2 AND (IFNULL(drive_file_id,'') != ?1 OR pending_fast_hash IS NOT NULL)",
        -1, &up_dfid, NULL);
    sqlite3_stmt *up_clr_pend = NULL;
    sqlite3_prepare_v2(db,
        "UPDATE books_impl SET pending_fast_hash = NULL"
        " WHERE id = ?1 AND pending_fast_hash IS NOT NULL",
        -1, &up_clr_pend, NULL);
    sqlite3_stmt *sel_cloud_h = NULL;
    sqlite3_prepare_v2(db,
        "SELECT CASE WHEN typeof(fast_hash)='text' AND length(fast_hash)=32"
        " THEN lower(fast_hash) ELSE lower(hex(fast_hash)) END"
        " FROM files WHERE book_id = ?1 AND storageid = 2 AND fast_hash IS NOT NULL LIMIT 1",
        -1, &sel_cloud_h, NULL);
    sqlite3_stmt *up_cloud_f = NULL;
    sqlite3_prepare_v2(db,
        "UPDATE files SET fast_hash = ?1,"
        " filename = CASE WHEN length(?2) > 0 THEN ?2 ELSE filename END,"
        " ext = CASE WHEN length(?3) > 0 THEN ?3 ELSE ext END"
        " WHERE book_id = ?4 AND storageid = 2",
        -1, &up_cloud_f, NULL);
    sqlite3_stmt *del_b_hashes = NULL;
    sqlite3_prepare_v2(db,
        "DELETE FROM books_fast_hashes WHERE book_id = ?1",
        -1, &del_b_hashes, NULL);
    sqlite3_stmt *ins_b = NULL;
    sqlite3_prepare_v2(db,
        "INSERT INTO books_impl(title, author, firstauthor, series, numinseries,"
        " size, creationtime, updated, ts_added, hidden, description, drive_file_id)"
        " VALUES(?1, ?2, ?2, ?3, ?4, 0, ?5, ?5, ?5, 0, ?6, ?7)", -1, &ins_b, NULL);
    sqlite3_stmt *ins_f = NULL;
    sqlite3_prepare_v2(db,
        "INSERT INTO files(storageid, folder_id, book_id, filename, size, modification_time, fast_hash, ext)"
        " VALUES(2, 1, ?1, ?2, 0, ?3, ?4, ?5)", -1, &ins_f, NULL);
    sqlite3_stmt *ins_h = NULL;
    sqlite3_prepare_v2(db,
        "INSERT OR IGNORE INTO books_fast_hashes(fast_hash, book_id) VALUES(?1, ?2)", -1, &ins_h, NULL);
    sqlite3_stmt *sel_local_f = NULL, *del_all_f = NULL, *cnt_files = NULL, *del_bi = NULL;
    sqlite3_stmt *del_orphan[5] = {NULL, NULL, NULL, NULL, NULL};
    sqlite3_prepare_v2(db,
        "SELECT IFNULL(fo.name,''), IFNULL(f.filename,'')"
        " FROM files f LEFT JOIN folders fo ON fo.id = f.folder_id"
        " WHERE f.book_id = ?1 AND IFNULL(f.storageid, 1) != 2",
        -1, &sel_local_f, NULL);
    sqlite3_prepare_v2(db, "DELETE FROM files WHERE book_id = ?1", -1, &del_all_f, NULL);
    sqlite3_prepare_v2(db, "SELECT COUNT(*) FROM files WHERE book_id = ?1", -1, &cnt_files, NULL);
    sqlite3_prepare_v2(db, "DELETE FROM books_impl WHERE id = ?1", -1, &del_bi, NULL);
    const char *del_orphan_sql[5] = {
        "DELETE FROM books_settings WHERE bookid = ?1",
        "DELETE FROM books_fast_hashes WHERE book_id = ?1",
        "DELETE FROM bookshelfs_books WHERE bookid = ?1",
        "DELETE FROM booktogenre WHERE bookid = ?1",
        "DELETE FROM social WHERE bookid = ?1"
    };
    for (int di = 0; di < 5; ++di)
        sqlite3_prepare_v2(db, del_orphan_sql[di], -1, &del_orphan[di], NULL);

    for (size_t i = 0; i < books->count; ++i) {
        const fixer_book *b = &books->items[i];
        int match = -1;
        int hash_matched = 0;
        if (b->pb_fast_hash && *b->pb_fast_hash) {
            match = find_by_hash(hmap, hmap_sorted, hmap_count, b->pb_fast_hash);
            if (match >= 0) hash_matched = 1;
        }
        if (match < 0 && b->drive_file_id && *b->drive_file_id && fd) {
            sqlite3_reset(fd);
            sqlite3_bind_text(fd, 1, b->drive_file_id, -1, SQLITE_STATIC);
            if (sqlite3_step(fd) == SQLITE_ROW) {
                int64_t existing_id = sqlite3_column_int64(fd, 0);
                match = find_row_by_id(rows, row_count, existing_id);
            }
        }
        if (match < 0 && b->filename && *b->filename) {
            char *fl = dup_lower_ascii(b->filename);
            if (fl) {
                match = find_by_filename(fmap, fmap_sorted, fmap_count, fl);
                free(fl);
            }
        }
        if (match < 0 && b->pb_cloud_filename && *b->pb_cloud_filename) {
            char *cl = dup_lower_ascii(b->pb_cloud_filename);
            if (cl) {
                match = find_by_filename(fmap, fmap_sorted, fmap_count, cl);
                free(cl);
            }
        }
        if (b->is_deleted) {
            if (match >= 0 && !rows[match].deleted) {
                int64_t del_id = rows[match].id;
                if (sel_local_f) {
                    sqlite3_reset(sel_local_f);
                    sqlite3_bind_int64(sel_local_f, 1, del_id);
                    while (sqlite3_step(sel_local_f) == SQLITE_ROW) {
                        const char *dir = (const char *)sqlite3_column_text(sel_local_f, 0);
                        const char *fname = (const char *)sqlite3_column_text(sel_local_f, 1);
                        if (dir && strncmp(dir, "/mnt/", 5) == 0 && fname && *fname && !strstr(fname, "..")) {
                            size_t dlen = strlen(dir);
                            while (dlen > 1 && dir[dlen - 1] == '/') --dlen;
                            char fpath[1024];
                            int n = snprintf(fpath, sizeof(fpath), "%.*s/%s", (int)dlen, dir, fname);
                            if (n > 0 && (size_t)n < sizeof(fpath)) {
                                unlink(fpath);
                            }
                        }
                    }
                }
                int removed_files = 0;
                if (del_all_f) {
                    sqlite3_reset(del_all_f);
                    sqlite3_bind_int64(del_all_f, 1, del_id);
                    if (sqlite3_step(del_all_f) == SQLITE_DONE && sqlite3_changes(db) > 0)
                        removed_files = 1;
                }
                int rem_files = 1;
                if (cnt_files) {
                    sqlite3_reset(cnt_files);
                    sqlite3_bind_int64(cnt_files, 1, del_id);
                    if (sqlite3_step(cnt_files) == SQLITE_ROW)
                        rem_files = sqlite3_column_int(cnt_files, 0);
                }
                if (rem_files == 0 && del_bi) {
                    sqlite3_reset(del_bi);
                    sqlite3_bind_int64(del_bi, 1, del_id);
                    if (sqlite3_step(del_bi) == SQLITE_DONE) {
                        for (int di = 0; di < 5; ++di) {
                            if (del_orphan[di]) {
                                sqlite3_reset(del_orphan[di]);
                                sqlite3_bind_int64(del_orphan[di], 1, del_id);
                                sqlite3_step(del_orphan[di]);
                            }
                        }
                        rows[match].deleted = 1;
                        rows[match].touched_genre = 0;
                        ++stat->books_updated;
                        continue;
                    }
                }
                if (removed_files)
                    ++stat->books_updated;
            }
            continue;
        }
        if (match < 0) {
            if (b->pb_fast_hash && *b->pb_fast_hash && ins_b) {
                long long now_ts = (long long)time(NULL);
                sqlite3_reset(ins_b);
                sqlite3_clear_bindings(ins_b);
                sqlite3_bind_text(ins_b, 1, b->title ? b->title : "", -1, SQLITE_STATIC);
                sqlite3_bind_text(ins_b, 2, b->authors ? b->authors : "", -1, SQLITE_STATIC);
                sqlite3_bind_text(ins_b, 3, b->series ? b->series : "", -1, SQLITE_STATIC);
                if (b->has_num) sqlite3_bind_double(ins_b, 4, b->numinseries);
                else sqlite3_bind_null(ins_b, 4);
                sqlite3_bind_int64(ins_b, 5, now_ts);
                sqlite3_bind_text(ins_b, 6, b->description ? b->description : "", -1, SQLITE_STATIC);
                sqlite3_bind_text(ins_b, 7, b->drive_file_id ? b->drive_file_id : "", -1, SQLITE_STATIC);
                if (sqlite3_step(ins_b) == SQLITE_DONE) {
                    long long new_id = sqlite3_last_insert_rowid(db);
                    const char *fname = (b->pb_cloud_filename && *b->pb_cloud_filename)
                        ? b->pb_cloud_filename : (b->filename ? b->filename : "");
                    const char *dot = fname ? strrchr(fname, '.') : NULL;
                    const char *ext = (dot && dot[1]) ? (dot + 1) : "epub";

                    if (ins_f) {
                        sqlite3_reset(ins_f);
                        sqlite3_clear_bindings(ins_f);
                        sqlite3_bind_int64(ins_f, 1, new_id);
                        sqlite3_bind_text(ins_f, 2, fname, -1, SQLITE_STATIC);
                        sqlite3_bind_int64(ins_f, 3, now_ts);
                        unsigned char hash_blob[16];
                        int blob_ok = parse_hex_blob16(b->pb_fast_hash, hash_blob);
                        if (blob_ok)
                            sqlite3_bind_blob(ins_f, 4, hash_blob, 16, SQLITE_TRANSIENT);
                        else
                            sqlite3_bind_text(ins_f, 4, b->pb_fast_hash, -1, SQLITE_STATIC);
                        sqlite3_bind_text(ins_f, 5, ext, -1, SQLITE_STATIC);
                        sqlite3_step(ins_f);
                    }
                    if (ins_h) {
                        unsigned char hblob[16];
                        sqlite3_reset(ins_h);
                        if (parse_hex_blob16(b->pb_fast_hash, hblob))
                            sqlite3_bind_blob(ins_h, 1, hblob, 16, SQLITE_TRANSIENT);
                        else
                            sqlite3_bind_text(ins_h, 1, b->pb_fast_hash, -1, SQLITE_STATIC);
                        sqlite3_bind_int64(ins_h, 2, new_id);
                        sqlite3_step(ins_h);
                    }
                    /* Register newly inserted book into rows/hmap/fmap so it gets genres & prevents intra-batch dupes */
                    if (row_count == row_cap) {
                        size_t nc = row_cap ? row_cap * 2 : 64;
                        db_book_row *gr = realloc(rows, nc * sizeof(*gr));
                        if (gr) { rows = gr; row_cap = nc; }
                    }
                    if (row_count < row_cap) {
                        size_t new_idx = row_count;
                        db_book_row *nr = &rows[row_count++];
                        memset(nr, 0, sizeof(*nr));
                        nr->id = new_id;
                        nr->title = dup_str(b->title ? b->title : "");
                        nr->author = dup_str(b->authors ? b->authors : "");
                        nr->series = dup_str(b->series ? b->series : "");
                        nr->has_num = b->has_num;
                        nr->numinseries = b->numinseries;
                        nr->category = dup_str(b->category ? b->category : "");
                        nr->description = dup_str(b->description ? b->description : "");
                        nr->touched_genre = 1;

                        if (hmap_count == hmap_cap) {
                            size_t nc = hmap_cap ? hmap_cap * 2 : 64;
                            db_hash_map *gh = realloc(hmap, nc * sizeof(*gh));
                            if (gh) { hmap = gh; hmap_cap = nc; }
                        }
                        if (hmap_count < hmap_cap) {
                            char *lh = dup_lower_ascii(b->pb_fast_hash);
                            if (lh) {
                                hmap[hmap_count].hash = lh;
                                hmap[hmap_count].row_idx = new_idx;
                                ++hmap_count;
                            }
                        }
                        if (fname && *fname) {
                            char *fl = dup_lower_ascii(fname);
                            if (fl) {
                                if (fmap_count == fmap_cap) {
                                    size_t nc = fmap_cap ? fmap_cap * 2 : 64;
                                    db_filename_map *gf = realloc(fmap, nc * sizeof(*gf));
                                    if (gf) { fmap = gf; fmap_cap = nc; }
                                }
                                if (fmap_count < fmap_cap) {
                                    fmap[fmap_count].filename_lower = fl;
                                    fmap[fmap_count].row_idx = new_idx;
                                    ++fmap_count;
                                } else {
                                    free(fl);
                                }
                            }
                        }
                    }
                    ++stat->books_updated;
                    continue;
                }
            }
            ++stat->books_skipped;
            continue;
        }
        db_book_row *r = &rows[match];
        if (r->deleted) continue;
        free(r->category);
        r->category = dup_str(b->category ? b->category : "");
        r->touched_genre = 1;

        int has_valid_hash = (b->pb_fast_hash && strlen(b->pb_fast_hash) == 32) ? 1 : 0;
        int need_local_update = (!hash_matched && has_valid_hash && r->has_local) ? 1 : 0;
        int cloud_hash_updated = 0;
        if (!hash_matched && has_valid_hash && !r->has_local && up_cloud_f) {
            unsigned char hash_blob[16];
            int blob_ok = parse_hex_blob16(b->pb_fast_hash, hash_blob);
            const char *fname = (b->pb_cloud_filename && *b->pb_cloud_filename)
                ? b->pb_cloud_filename : (b->filename ? b->filename : "");
            const char *dot = (fname && *fname) ? strrchr(fname, '.') : NULL;
            const char *ext = (dot && dot[1]) ? (dot + 1) : "";

            char old_cloud_h[33] = "";
            if (sel_cloud_h) {
                sqlite3_reset(sel_cloud_h);
                sqlite3_bind_int64(sel_cloud_h, 1, r->id);
                if (sqlite3_step(sel_cloud_h) == SQLITE_ROW) {
                    const char *oh = (const char *)sqlite3_column_text(sel_cloud_h, 0);
                    if (oh && strlen(oh) == 32) {
                        for (int oi = 0; oi < 32; ++oi)
                            old_cloud_h[oi] = (char)tolower((unsigned char)oh[oi]);
                        old_cloud_h[32] = '\0';
                    }
                }
            }

            sqlite3_reset(up_cloud_f);
            sqlite3_clear_bindings(up_cloud_f);
            if (blob_ok)
                sqlite3_bind_blob(up_cloud_f, 1, hash_blob, 16, SQLITE_TRANSIENT);
            else
                sqlite3_bind_text(up_cloud_f, 1, b->pb_fast_hash, -1, SQLITE_STATIC);
            sqlite3_bind_text(up_cloud_f, 2, fname ? fname : "", -1, SQLITE_STATIC);
            sqlite3_bind_text(up_cloud_f, 3, ext, -1, SQLITE_STATIC);
            sqlite3_bind_int64(up_cloud_f, 4, r->id);
            if (sqlite3_step(up_cloud_f) == SQLITE_DONE && sqlite3_changes(db) > 0) {
                cloud_hash_updated = 1;
                if (old_cloud_h[0] && out_renames)
                    push_cover_rename(out_renames, old_cloud_h, b->pb_fast_hash);
            }

            if (del_b_hashes) {
                sqlite3_reset(del_b_hashes);
                sqlite3_bind_int64(del_b_hashes, 1, r->id);
                sqlite3_step(del_b_hashes);
            }
            if (ins_h) {
                sqlite3_reset(ins_h);
                if (blob_ok)
                    sqlite3_bind_blob(ins_h, 1, hash_blob, 16, SQLITE_TRANSIENT);
                else
                    sqlite3_bind_text(ins_h, 1, b->pb_fast_hash, -1, SQLITE_STATIC);
                sqlite3_bind_int64(ins_h, 2, r->id);
                sqlite3_step(ins_h);
            }
            if (hmap_count == hmap_cap) {
                size_t nc = hmap_cap ? hmap_cap * 2 : 64;
                db_hash_map *gh = realloc(hmap, nc * sizeof(*gh));
                if (gh) { hmap = gh; hmap_cap = nc; }
            }
            if (hmap_count < hmap_cap) {
                char *lh = dup_lower_ascii(b->pb_fast_hash);
                if (lh) {
                    hmap[hmap_count].hash = lh;
                    hmap[hmap_count].row_idx = (size_t)match;
                    ++hmap_count;
                }
            }
        }

        int changed = strcmp(r->title ? r->title : "", b->title ? b->title : "") != 0
            || strcmp(r->author ? r->author : "", b->authors ? b->authors : "") != 0
            || strcmp(r->series ? r->series : "", b->series ? b->series : "") != 0
            || !opt_f64_eq(r->has_num, r->numinseries, b->has_num, b->numinseries)
            || strcmp(r->description ? r->description : "", b->description ? b->description : "") != 0;
        if (!changed) {
            int row_updated = cloud_hash_updated;
            if (need_local_update && up_pend) {
                sqlite3_reset(up_pend);
                sqlite3_bind_text(up_pend, 1, b->pb_fast_hash, -1, SQLITE_STATIC);
                sqlite3_bind_int64(up_pend, 2, r->id);
                sqlite3_bind_text(up_pend, 3, b->drive_file_id ? b->drive_file_id : "", -1, SQLITE_STATIC);
                if (sqlite3_step(up_pend) == SQLITE_DONE && sqlite3_changes(db) > 0)
                    row_updated = 1;
            } else if (b->drive_file_id && *b->drive_file_id && up_dfid) {
                sqlite3_reset(up_dfid);
                sqlite3_bind_text(up_dfid, 1, b->drive_file_id, -1, SQLITE_STATIC);
                sqlite3_bind_int64(up_dfid, 2, r->id);
                sqlite3_step(up_dfid);
            } else if (up_clr_pend) {
                sqlite3_reset(up_clr_pend);
                sqlite3_bind_int64(up_clr_pend, 1, r->id);
                sqlite3_step(up_clr_pend);
            }
            if (row_updated) ++stat->books_updated;
            else ++stat->books_skipped;
            continue;
        }
        sqlite3_reset(upd);
        sqlite3_clear_bindings(upd);
        sqlite3_bind_text(upd, 1, b->title, -1, SQLITE_STATIC);
        sqlite3_bind_text(upd, 2, b->authors, -1, SQLITE_STATIC);
        sqlite3_bind_text(upd, 3, b->series, -1, SQLITE_STATIC);
        if (b->has_num)
            sqlite3_bind_double(upd, 4, b->numinseries);
        else
            sqlite3_bind_null(upd, 4);
        sqlite3_bind_text(upd, 5, b->description, -1, SQLITE_STATIC);
        sqlite3_bind_int64(upd, 6, r->id);
        sqlite3_bind_text(upd, 7, b->drive_file_id ? b->drive_file_id : "", -1, SQLITE_STATIC);
        sqlite3_bind_int(upd, 8, need_local_update ? 1 : 0);
        sqlite3_bind_text(upd, 9, (need_local_update && b->pb_fast_hash) ? b->pb_fast_hash : "", -1, SQLITE_STATIC);
        if (sqlite3_step(upd) == SQLITE_DONE && sqlite3_changes(db) > 0) {
            ++stat->books_updated;
            free(r->title); r->title = dup_str(b->title);
            free(r->author); r->author = dup_str(b->authors);
            free(r->series); r->series = dup_str(b->series);
            r->has_num = b->has_num;
            r->numinseries = b->numinseries;
            free(r->description); r->description = dup_str(b->description);
        } else {
            ++stat->books_skipped;
        }
    }
    sqlite3_finalize(upd);
    if (sel_local_f) sqlite3_finalize(sel_local_f);
    if (del_all_f) sqlite3_finalize(del_all_f);
    if (cnt_files) sqlite3_finalize(cnt_files);
    if (del_bi) sqlite3_finalize(del_bi);
    for (int di = 0; di < 5; ++di)
        if (del_orphan[di]) sqlite3_finalize(del_orphan[di]);
    if (fd) sqlite3_finalize(fd);
    if (up_pend) sqlite3_finalize(up_pend);
    if (up_dfid) sqlite3_finalize(up_dfid);
    if (up_clr_pend) sqlite3_finalize(up_clr_pend);
    if (sel_cloud_h) sqlite3_finalize(sel_cloud_h);
    if (up_cloud_f) sqlite3_finalize(up_cloud_f);
    if (del_b_hashes) sqlite3_finalize(del_b_hashes);
    if (ins_b) sqlite3_finalize(ins_b);
    if (ins_f) sqlite3_finalize(ins_f);
    if (ins_h) sqlite3_finalize(ins_h);

    /* Incrementally update genres & booktogenre ONLY for books touched in this delta batch. */
    genre_map_entry *genres = NULL;
    size_t gcount = 0, gcap = 0;
    int64_t next_gid = 1;
    int64_t ebooks_gid = -1;
    {
        sqlite3_stmt *gsel = NULL;
        if (sqlite3_prepare_v2(db, "SELECT id, name FROM genres", -1, &gsel, NULL) == SQLITE_OK && gsel) {
            while (sqlite3_step(gsel) == SQLITE_ROW) {
                int64_t gid = sqlite3_column_int64(gsel, 0);
                const char *gname = (const char *)sqlite3_column_text(gsel, 1);
                if (gid >= next_gid) next_gid = gid + 1;
                char *key = dup_lower_ascii(gname ? gname : "");
                if (!key) continue;
                if (ebooks_gid < 0 && strcmp(key, "ebooks") == 0)
                    ebooks_gid = gid;
                if (gcount == gcap) {
                    size_t nc = gcap ? gcap * 2 : 32;
                    genre_map_entry *gg = realloc(genres, nc * sizeof(*gg));
                    if (!gg) { free(key); break; }
                    genres = gg;
                    gcap = nc;
                }
                genres[gcount].key = key;
                genres[gcount].id = gid;
                ++gcount;
            }
            sqlite3_finalize(gsel);
        }
    }

    sqlite3_stmt *gins = NULL, *gsel_cur = NULL, *gdel_b = NULL, *glink = NULL;
    sqlite3_prepare_v2(db, "INSERT INTO genres(id, name) VALUES(?1, ?2)", -1, &gins, NULL);
    sqlite3_prepare_v2(db, "SELECT genreid FROM booktogenre WHERE bookid = ?1", -1, &gsel_cur, NULL);
    sqlite3_prepare_v2(db, "DELETE FROM booktogenre WHERE bookid = ?1", -1, &gdel_b, NULL);
    sqlite3_prepare_v2(db, "INSERT INTO booktogenre(bookid, genreid) VALUES(?1, ?2)", -1, &glink, NULL);

    if (ebooks_gid < 0 && gins) {
        sqlite3_reset(gins);
        sqlite3_clear_bindings(gins);
        sqlite3_bind_int64(gins, 1, next_gid);
        sqlite3_bind_text(gins, 2, "ebooks", -1, SQLITE_STATIC);
        if (sqlite3_step(gins) == SQLITE_DONE) {
            ebooks_gid = next_gid++;
            char *ekey = dup_lower_ascii("ebooks");
            if (ekey) {
                if (gcount == gcap) {
                    size_t nc = gcap ? gcap * 2 : 32;
                    genre_map_entry *gg = realloc(genres, nc * sizeof(*gg));
                    if (gg) { genres = gg; gcap = nc; }
                }
                if (gcount < gcap) {
                    genres[gcount].key = ekey;
                    genres[gcount].id = ebooks_gid;
                    ++gcount;
                } else {
                    free(ekey);
                }
            }
        }
    }
    if (ebooks_gid < 0) ebooks_gid = 1;

    int any_genre_changed = 0;
    for (size_t i = 0; i < row_count; ++i) {
        if (!rows[i].touched_genre || rows[i].deleted) continue;
        int64_t gid = ebooks_gid;
        if (rows[i].category && *rows[i].category) {
            char *key = dup_lower_ascii(rows[i].category);
            if (key) {
                int64_t found_gid = -1;
                for (size_t g = 0; g < gcount; ++g) {
                    if (strcmp(genres[g].key, key) == 0) {
                        found_gid = genres[g].id;
                        break;
                    }
                }
                if (found_gid > 0) {
                    gid = found_gid;
                    free(key);
                } else if (gins) {
                    sqlite3_reset(gins);
                    sqlite3_clear_bindings(gins);
                    sqlite3_bind_int64(gins, 1, next_gid);
                    sqlite3_bind_text(gins, 2, rows[i].category, -1, SQLITE_STATIC);
                    if (sqlite3_step(gins) == SQLITE_DONE) {
                        gid = next_gid++;
                        if (gcount == gcap) {
                            size_t nc = gcap ? gcap * 2 : 32;
                            genre_map_entry *gg = realloc(genres, nc * sizeof(*gg));
                            if (gg) { genres = gg; gcap = nc; }
                        }
                        if (gcount < gcap) {
                            genres[gcount].key = key;
                            genres[gcount].id = gid;
                            ++gcount;
                        } else {
                            free(key);
                        }
                        ++stat->genres_synced;
                    } else {
                        free(key);
                    }
                } else {
                    free(key);
                }
            }
        }
        int already_match = 0;
        if (gsel_cur) {
            int cur_cnt = 0;
            int64_t cur_gid = -1;
            sqlite3_reset(gsel_cur);
            sqlite3_bind_int64(gsel_cur, 1, rows[i].id);
            while (sqlite3_step(gsel_cur) == SQLITE_ROW) {
                cur_gid = sqlite3_column_int64(gsel_cur, 0);
                cur_cnt++;
            }
            if (cur_cnt == 1 && cur_gid == gid) already_match = 1;
        }
        if (!already_match && gdel_b && glink) {
            sqlite3_reset(gdel_b);
            sqlite3_bind_int64(gdel_b, 1, rows[i].id);
            sqlite3_step(gdel_b);
            sqlite3_reset(glink);
            sqlite3_bind_int64(glink, 1, rows[i].id);
            sqlite3_bind_int64(glink, 2, gid);
            if (sqlite3_step(glink) == SQLITE_DONE) any_genre_changed = 1;
        }
    }
    if (gins) sqlite3_finalize(gins);
    if (gsel_cur) sqlite3_finalize(gsel_cur);
    if (gdel_b) sqlite3_finalize(gdel_b);
    if (glink) sqlite3_finalize(glink);
    if (any_genre_changed) {
        sqlite3_exec(db,
            "DELETE FROM genres WHERE lower(IFNULL(name,'')) != 'ebooks' AND NOT EXISTS"
            " (SELECT 1 FROM booktogenre WHERE genreid = genres.id)",
            NULL, NULL, NULL);
    }
    for (size_t g = 0; g < gcount; ++g)
        free(genres[g].key);
    free(genres);

    for (size_t i = 0; i < row_count; ++i) {
        free(rows[i].title);
        free(rows[i].author);
        free(rows[i].series);
        free(rows[i].category);
        free(rows[i].description);
    }
    free(rows);
    for (size_t i = 0; i < fmap_count; ++i)
        free(fmap[i].filename_lower);
    free(fmap);
    for (size_t i = 0; i < hmap_count; ++i)
        free(hmap[i].hash);
    free(hmap);
    return 1;

fail:
    for (size_t i = 0; i < row_count; ++i) {
        free(rows[i].title);
        free(rows[i].author);
        free(rows[i].series);
        free(rows[i].category);
        free(rows[i].description);
    }
    free(rows);
    for (size_t i = 0; i < fmap_count; ++i)
        free(fmap[i].filename_lower);
    free(fmap);
    for (size_t i = 0; i < hmap_count; ++i)
        free(hmap[i].hash);
    free(hmap);
    return 0;
}

static int remove_ghost_books(sqlite3 *db)
{
    int removed = 0;
    if (sqlite3_exec(db,
            "DELETE FROM books_impl WHERE NOT EXISTS"
            " (SELECT 1 FROM files WHERE files.book_id = books_impl.id)",
            NULL, NULL, NULL) == SQLITE_OK) {
        removed = sqlite3_changes(db);
    }
    static const char *const cleanup_sql[] = {
        "DELETE FROM books_settings WHERE bookid NOT IN (SELECT id FROM books_impl)",
        "DELETE FROM books_fast_hashes WHERE book_id NOT IN (SELECT id FROM books_impl)",
        "DELETE FROM bookshelfs_books WHERE bookid NOT IN (SELECT id FROM books_impl)",
        "DELETE FROM booktogenre WHERE bookid NOT IN (SELECT id FROM books_impl)",
        "DELETE FROM social WHERE bookid NOT IN (SELECT id FROM books_impl)",
        "DELETE FROM genres WHERE lower(IFNULL(name,'')) != 'ebooks' AND NOT EXISTS (SELECT 1 FROM booktogenre WHERE genreid = genres.id)"
    };
    for (size_t i = 0; i < sizeof(cleanup_sql) / sizeof(cleanup_sql[0]); ++i)
        sqlite3_exec(db, cleanup_sql[i], NULL, NULL, NULL);
    return removed;
}

static int sync_sort_fields(sqlite3 *db)
{
    typedef struct {
        int64_t id;
        char *title;
        char *author;
        char *ftl;
        char *fa;
        char *fal;
        char *st;
    } sort_row;

    sort_row *rows = NULL;
    size_t count = 0, cap = 0;
    sqlite3_stmt *sel = NULL;
    if (sqlite3_prepare_v2(db,
            "SELECT id, title, author, first_title_letter, firstauthor,"
            " first_author_letter, sort_title FROM books_impl",
            -1, &sel, NULL) != SQLITE_OK)
        return 0;
    while (sqlite3_step(sel) == SQLITE_ROW) {
        if (count == cap) {
            size_t nc = cap ? cap * 2 : 64;
            sort_row *gr = realloc(rows, nc * sizeof(*gr));
            if (!gr) {
                sqlite3_finalize(sel);
                for (size_t i = 0; i < count; ++i) {
                    free(rows[i].title); free(rows[i].author);
                    free(rows[i].ftl); free(rows[i].fa);
                    free(rows[i].fal); free(rows[i].st);
                }
                free(rows);
                return 0;
            }
            rows = gr;
            cap = nc;
        }
        sort_row *r = &rows[count++];
        r->id = sqlite3_column_int64(sel, 0);
        r->title = dup_str((const char *)sqlite3_column_text(sel, 1));
        r->author = dup_str((const char *)sqlite3_column_text(sel, 2));
        r->ftl = dup_str((const char *)sqlite3_column_text(sel, 3));
        r->fa = dup_str((const char *)sqlite3_column_text(sel, 4));
        r->fal = dup_str((const char *)sqlite3_column_text(sel, 5));
        r->st = dup_str((const char *)sqlite3_column_text(sel, 6));
    }
    sqlite3_finalize(sel);

    sqlite3_stmt *upd = NULL;
    int synced = 0;
    if (sqlite3_prepare_v2(db,
            "UPDATE books_impl SET first_title_letter=?1, firstauthor=?2,"
            " first_author_letter=?3, sort_title=?4 WHERE id=?5",
            -1, &upd, NULL) == SQLITE_OK) {
        for (size_t i = 0; i < count; ++i) {
            sort_row *r = &rows[i];
            char *t = dup_trimmed(r->title);
            char *a = dup_trimmed(r->author);
            char ftl[8], fal[8];
            first_char_upper(t, ftl);

            char *comma = a ? strchr(a, ',') : NULL;
            char *fa = NULL;
            if (comma) {
                size_t len = (size_t)(comma - a);
                char *tmp = malloc(len + 1);
                if (tmp) {
                    memcpy(tmp, a, len);
                    tmp[len] = '\0';
                    fa = dup_trimmed(tmp);
                    free(tmp);
                }
            } else {
                fa = dup_trimmed(a);
            }
            first_char_upper(fa, fal);

            if (strcmp(r->ftl, ftl) != 0
                || strcmp(r->fa, fa ? fa : "") != 0
                || strcmp(r->fal, fal) != 0
                || strcmp(r->st, t ? t : "") != 0) {
                sqlite3_reset(upd);
                sqlite3_clear_bindings(upd);
                sqlite3_bind_text(upd, 1, ftl, -1, SQLITE_STATIC);
                sqlite3_bind_text(upd, 2, fa ? fa : "", -1, SQLITE_STATIC);
                sqlite3_bind_text(upd, 3, fal, -1, SQLITE_STATIC);
                sqlite3_bind_text(upd, 4, t ? t : "", -1, SQLITE_STATIC);
                sqlite3_bind_int64(upd, 5, r->id);
                if (sqlite3_step(upd) == SQLITE_DONE && sqlite3_changes(db) > 0)
                    ++synced;
            }
            free(fa);
            free(t);
            free(a);
        }
        sqlite3_finalize(upd);
    }

    for (size_t i = 0; i < count; ++i) {
        free(rows[i].title); free(rows[i].author);
        free(rows[i].ftl); free(rows[i].fa);
        free(rows[i].fal); free(rows[i].st);
    }
    free(rows);
    return synced;
}

static int remove_tree(const char *path)
{
    struct stat st;
    if (lstat(path, &st) != 0)
        return 0;
    if (!S_ISDIR(st.st_mode))
        return unlink(path) == 0;
    DIR *dir = opendir(path);
    if (!dir)
        return 0;
    struct dirent *entry;
    char child[1024];
    while ((entry = readdir(dir)) != NULL) {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
            continue;
        int n = snprintf(child, sizeof(child), "%s/%s", path, entry->d_name);
        if (n > 0 && (size_t)n < sizeof(child))
            remove_tree(child);
    }
    closedir(dir);
    return rmdir(path) == 0;
}

static int clean_system_folders(const char *storage_root)
{
    if (!storage_root || !*storage_root)
        return 0;
    int cleaned = 0;
    char path[1024];
    for (size_t i = 0; i < sizeof(JUNK_FOLDERS) / sizeof(JUNK_FOLDERS[0]); ++i) {
        int n = snprintf(path, sizeof(path), "%s/%s", storage_root,
                         JUNK_FOLDERS[i]);
        if (n < 0 || (size_t)n >= sizeof(path))
            continue;
        struct stat st;
        if (stat(path, &st) == 0 && S_ISDIR(st.st_mode) && remove_tree(path))
            ++cleaned;
    }
    return cleaned;
}

/* ─── Public API ─────────────────────────────────────────────────────────── */

static void report_prog(bs_db_fix_progress_cb cb, int pct, const char *step)
{
    if (cb)
        cb(pct, step);
}

static void report_stage(bs_db_fix_progress_cb cb, int stage_idx, int stage_total,
                         const char *stage_title, int pct, const char *detail)
{
    if (!cb) return;
    if (pct < 1) pct = 1;
    if (pct > 100) pct = 100;
    char buf[192];
    if (stage_total > 1) {
        snprintf(buf, sizeof(buf), "(%d/%d) %s\n%s",
                 stage_idx, stage_total, stage_title, detail ? detail : "");
    } else {
        snprintf(buf, sizeof(buf), "%s\n%s",
                 stage_title, detail ? detail : "");
    }
    cb(pct, buf);
}

static volatile int *g_db_fix_cancel_flag = NULL;

void bs_db_fix_set_cancel_flag(volatile int *flag)
{
    __atomic_store_n(&g_db_fix_cancel_flag, flag, __ATOMIC_RELEASE);
}

static int is_sync_cancelled(void)
{
    volatile int *flag = __atomic_load_n(&g_db_fix_cancel_flag, __ATOMIC_ACQUIRE);
    return (flag && __atomic_load_n(flag, __ATOMIC_ACQUIRE) != 0) ? 1 : 0;
}

static int download_url_to_file_ex(void *curl,
                                   int (*easy_setopt)(void *, int, ...),
                                   int (*easy_perform)(void *),
                                   int (*easy_getinfo)(void *, int, ...),
                                   void (*easy_reset)(void *),
                                   const char *url, const char *out_path);

static int download_url_to_file(const char *url, const char *out_path);

static int cover_urls_has_rows(void)
{
    int has = 0;
    sqlite3 *sdb = NULL;
    if (sqlite3_open_v2("/mnt/ext1/system/pbreadstats/readstat.db", &sdb,
                        SQLITE_OPEN_READONLY, NULL) == SQLITE_OK && sdb) {
        sqlite3_busy_timeout(sdb, 2000);
        sqlite3_stmt *st = NULL;
        if (sqlite3_prepare_v2(sdb, "SELECT 1 FROM cover_urls LIMIT 1", -1, &st, NULL) == SQLITE_OK && st) {
            if (sqlite3_step(st) == SQLITE_ROW) has = 1;
            sqlite3_finalize(st);
        }
    }
    if (sdb) sqlite3_close(sdb);
    return has;
}

static void sync_cover_urls_to_readstat(const fixer_book_list *books)
{
    if (!books || books->count == 0) return;
    int any_entry = 0;
    for (size_t i = 0; i < books->count; ++i) {
        const fixer_book *b = &books->items[i];
        if (!b->pb_fast_hash || strlen(b->pb_fast_hash) != 32) continue;
        if (b->is_deleted || (b->cover_image && strncmp(b->cover_image, "http", 4) == 0)) {
            any_entry = 1;
            break;
        }
    }
    if (!any_entry) return;

    sqlite3 *sdb = NULL;
    if (sqlite3_open_v2("/mnt/ext1/system/pbreadstats/readstat.db", &sdb,
                        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, NULL) != SQLITE_OK || !sdb) {
        if (sdb) sqlite3_close(sdb);
        return;
    }
    sqlite3_busy_timeout(sdb, 3000);
    sqlite3_exec(sdb,
        "CREATE TABLE IF NOT EXISTS cover_urls ("
        "  fast_hash TEXT PRIMARY KEY, cover_image TEXT NOT NULL);",
        NULL, NULL, NULL);
    if (sqlite3_exec(sdb, "BEGIN IMMEDIATE", NULL, NULL, NULL) == SQLITE_OK) {
        sqlite3_stmt *up = NULL, *del = NULL;
        sqlite3_prepare_v2(sdb,
            "INSERT INTO cover_urls(fast_hash, cover_image) VALUES(lower(?1), ?2)"
            " ON CONFLICT(fast_hash) DO UPDATE SET cover_image = excluded.cover_image"
            " WHERE cover_urls.cover_image IS NOT excluded.cover_image",
            -1, &up, NULL);
        sqlite3_prepare_v2(sdb,
            "DELETE FROM cover_urls WHERE fast_hash = lower(?1)",
            -1, &del, NULL);
        for (size_t i = 0; i < books->count; ++i) {
            const fixer_book *b = &books->items[i];
            if (!b->pb_fast_hash || strlen(b->pb_fast_hash) != 32) continue;
            if (!b->is_deleted && b->cover_image && strncmp(b->cover_image, "http", 4) == 0 && up) {
                sqlite3_reset(up);
                sqlite3_bind_text(up, 1, b->pb_fast_hash, -1, SQLITE_STATIC);
                sqlite3_bind_text(up, 2, b->cover_image, -1, SQLITE_STATIC);
                sqlite3_step(up);
            } else if (b->is_deleted && del) {
                sqlite3_reset(del);
                sqlite3_bind_text(del, 1, b->pb_fast_hash, -1, SQLITE_STATIC);
                sqlite3_step(del);
            }
        }
        if (up) sqlite3_finalize(up);
        if (del) sqlite3_finalize(del);
        sqlite3_exec(sdb, "COMMIT", NULL, NULL, NULL);
    }
    sqlite3_close(sdb);
}

static int load_cover_urls_into_list(fixer_book_list *books)
{
    sqlite3 *sdb = NULL;
    if (sqlite3_open_v2("/mnt/ext1/system/pbreadstats/readstat.db", &sdb,
                        SQLITE_OPEN_READONLY, NULL) != SQLITE_OK || !sdb) {
        if (sdb) sqlite3_close(sdb);
        return 0;
    }
    sqlite3_busy_timeout(sdb, 2000);
    size_t initial_cnt = books->count;
    int added = 0;
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(sdb, "SELECT fast_hash, cover_image FROM cover_urls",
                           -1, &st, NULL) == SQLITE_OK && st) {
        while (sqlite3_step(st) == SQLITE_ROW) {
            const char *fh = (const char *)sqlite3_column_text(st, 0);
            const char *cu = (const char *)sqlite3_column_text(st, 1);
            if (!fh || strlen(fh) != 32 || !cu || strncmp(cu, "http", 4) != 0)
                continue;
            int exists = 0;
            for (size_t i = 0; i < initial_cnt; ++i) {
                if (books->items[i].pb_fast_hash &&
                    strcasecmp(books->items[i].pb_fast_hash, fh) == 0) {
                    exists = 1;
                    break;
                }
            }
            if (exists) continue;
            fixer_book b;
            memset(&b, 0, sizeof(b));
            b.pb_fast_hash = dup_lower_ascii(fh);
            b.key = dup_str(b.pb_fast_hash ? b.pb_fast_hash : "");
            b.cover_image = dup_trimmed(cu);
            if (b.pb_fast_hash && b.key && b.cover_image && push_book(books, &b) == 0) {
                added++;
            } else {
                free_book(&b);
            }
        }
        sqlite3_finalize(st);
    }
    sqlite3_close(sdb);
    return added;
}

static int load_retry_covers_into_list(fixer_book_list *books, int *out_retry_count)
{
    if (out_retry_count) *out_retry_count = 0;
    sqlite3 *sdb = NULL;
    if (sqlite3_open_v2("/mnt/ext1/system/pbreadstats/readstat.db", &sdb,
                        SQLITE_OPEN_READONLY, NULL) != SQLITE_OK || !sdb) {
        if (sdb) sqlite3_close(sdb);
        return 0;
    }
    sqlite3_busy_timeout(sdb, 2000);
    int added = 0;
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(sdb, "SELECT fast_hash, cover_image FROM retry_covers",
                           -1, &st, NULL) == SQLITE_OK && st) {
        while (sqlite3_step(st) == SQLITE_ROW) {
            const char *fh = (const char *)sqlite3_column_text(st, 0);
            const char *cu = (const char *)sqlite3_column_text(st, 1);
            if (!fh || strlen(fh) != 32 || !cu || strncmp(cu, "http", 4) != 0)
                continue;
            int exists = 0;
            for (size_t i = 0; i < books->count; ++i) {
                if (books->items[i].pb_fast_hash &&
                    strcasecmp(books->items[i].pb_fast_hash, fh) == 0) {
                    exists = 1;
                    break;
                }
            }
            if (exists) continue;
            fixer_book b;
            memset(&b, 0, sizeof(b));
            b.pb_fast_hash = dup_lower_ascii(fh);
            b.key = dup_str(b.pb_fast_hash ? b.pb_fast_hash : "");
            b.cover_image = dup_trimmed(cu);
            if (b.pb_fast_hash && b.key && b.cover_image && push_book(books, &b) == 0) {
                added++;
            } else {
                free_book(&b);
            }
        }
        sqlite3_finalize(st);
    }
    sqlite3_close(sdb);
    if (out_retry_count) *out_retry_count = added;
    return added;
}

static void save_retry_covers_updates(const fixer_book_list *books,
                                      const unsigned char *states,
                                      int had_retries)
{
    int any_write = 0;
    for (size_t i = 0; i < books->count; ++i) {
        if (states[i] == 2) { any_write = 1; break; }
        if (had_retries && (states[i] == 1 || states[i] == 3)) { any_write = 1; break; }
    }
    if (!any_write) return;

    sqlite3 *sdb = NULL;
    if (sqlite3_open_v2("/mnt/ext1/system/pbreadstats/readstat.db", &sdb,
                        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, NULL) != SQLITE_OK || !sdb) {
        if (sdb) sqlite3_close(sdb);
        return;
    }
    sqlite3_busy_timeout(sdb, 3000);
    sqlite3_exec(sdb,
        "CREATE TABLE IF NOT EXISTS retry_covers ("
        "  fast_hash TEXT PRIMARY KEY, cover_image TEXT NOT NULL);",
        NULL, NULL, NULL);
    if (sqlite3_exec(sdb, "BEGIN IMMEDIATE", NULL, NULL, NULL) == SQLITE_OK) {
        sqlite3_stmt *up = NULL, *del = NULL;
        sqlite3_prepare_v2(sdb,
            "INSERT OR REPLACE INTO retry_covers(fast_hash, cover_image) VALUES(lower(?1), ?2)",
            -1, &up, NULL);
        sqlite3_prepare_v2(sdb,
            "DELETE FROM retry_covers WHERE fast_hash = lower(?1)",
            -1, &del, NULL);
        for (size_t i = 0; i < books->count; ++i) {
            const fixer_book *b = &books->items[i];
            if (!b->pb_fast_hash || strlen(b->pb_fast_hash) != 32) continue;
            if (states[i] == 2 && up && b->cover_image) {
                sqlite3_reset(up);
                sqlite3_bind_text(up, 1, b->pb_fast_hash, -1, SQLITE_STATIC);
                sqlite3_bind_text(up, 2, b->cover_image, -1, SQLITE_STATIC);
                sqlite3_step(up);
            } else if ((states[i] == 1 || states[i] == 3) && del) {
                sqlite3_reset(del);
                sqlite3_bind_text(del, 1, b->pb_fast_hash, -1, SQLITE_STATIC);
                sqlite3_step(del);
            }
        }
        if (up) sqlite3_finalize(up);
        if (del) sqlite3_finalize(del);
        sqlite3_exec(sdb, "COMMIT", NULL, NULL, NULL);
    }
    sqlite3_close(sdb);
}

static int download_missing_covers_batch(const fixer_book_list *books,
                                         bs_db_fix_progress_cb cb,
                                         int stage_idx, int stage_total,
                                         int start_pct)
{
    mkdir("/mnt/ext1/system/cover_chache", 0755);
    mkdir("/mnt/ext1/system/cover_chache/hashed", 0755);

    fixer_book_list combined;
    memset(&combined, 0, sizeof(combined));
    for (size_t i = 0; i < books->count; ++i) {
        const fixer_book *src = &books->items[i];
        if (src->is_deleted) continue;
        if (!src->pb_fast_hash || strlen(src->pb_fast_hash) != 32) continue;
        if (!src->cover_image || strncmp(src->cover_image, "http", 4) != 0) continue;
        fixer_book cp;
        memset(&cp, 0, sizeof(cp));
        cp.pb_fast_hash = dup_lower_ascii(src->pb_fast_hash);
        cp.key = dup_str(cp.pb_fast_hash ? cp.pb_fast_hash : "");
        cp.cover_image = dup_trimmed(src->cover_image);
        if (!cp.pb_fast_hash || !cp.key || !cp.cover_image || push_book(&combined, &cp) != 0) {
            free_book(&cp);
        }
    }
    int retry_added = 0;
    load_retry_covers_into_list(&combined, &retry_added);
    load_cover_urls_into_list(&combined);

    unsigned char *states = (combined.count > 0)
        ? (unsigned char *)calloc(combined.count, 1) : NULL;

    int total_missing = 0;
    for (size_t i = 0; i < combined.count; ++i) {
        const fixer_book *b = &combined.items[i];
        char out_path[512];
        snprintf(out_path, sizeof(out_path),
                 "/mnt/ext1/system/cover_chache/hashed/1%s.png",
                 b->pb_fast_hash);
        struct stat st;
        if (stat(out_path, &st) == 0 && st.st_size > 1024) {
            if (states) states[i] = 3; /* already present */
            continue;
        }
        total_missing++;
    }
    if (total_missing == 0) {
        if (states && retry_added > 0) {
            save_retry_covers_updates(&combined, states, retry_added > 0);
        }
        free(states);
        free_book_list(&combined);
        report_stage(cb, stage_idx, stage_total, "Download Missing Covers", 100, "All covers are up to date");
        return 0;
    }

    /* Reuse one cached libcurl handle + CURL easy handle across the entire batch for HTTP/TLS keep-alive. */
    void *lib = get_libcurl_cached();
    if (!lib) {
        free(states);
        free_book_list(&combined);
        return 0;
    }

    typedef void *(*init_fn)(void);
    typedef int (*setopt_fn)(void *, int, ...);
    typedef int (*perform_fn)(void *);
    typedef int (*getinfo_fn)(void *, int, ...);
    typedef void (*reset_fn)(void *);
    typedef void (*cleanup_fn)(void *);

    init_fn easy_init = (init_fn)dlsym(lib, "curl_easy_init");
    setopt_fn easy_setopt = (setopt_fn)dlsym(lib, "curl_easy_setopt");
    perform_fn easy_perform = (perform_fn)dlsym(lib, "curl_easy_perform");
    getinfo_fn easy_getinfo = (getinfo_fn)dlsym(lib, "curl_easy_getinfo");
    reset_fn easy_reset = (reset_fn)dlsym(lib, "curl_easy_reset");
    cleanup_fn easy_cleanup = (cleanup_fn)dlsym(lib, "curl_easy_cleanup");
    if (!easy_init || !easy_setopt || !easy_perform || !easy_cleanup) {
        free(states);
        free_book_list(&combined);
        return 0;
    }

    void *curl = easy_init();
    if (!curl) {
        free(states);
        free_book_list(&combined);
        return 0;
    }

    int downloaded = 0;
    int done_count = 0;
    int span = 100 - start_pct;
    if (span < 1) span = 1;
    for (size_t i = 0; i < combined.count; ++i) {
        if (is_sync_cancelled()) break;
        if (states && states[i] == 3) continue;

        const fixer_book *b = &combined.items[i];
        char out_path[512];
        snprintf(out_path, sizeof(out_path),
                 "/mnt/ext1/system/cover_chache/hashed/1%s.png",
                 b->pb_fast_hash);

        done_count++;
        char detail[96];
        snprintf(detail, sizeof(detail), "%d / %d books", done_count, total_missing);
        int pct = start_pct + (done_count * span) / total_missing;
        report_stage(cb, stage_idx, stage_total, "Download Missing Covers", pct, detail);
        if (is_sync_cancelled()) break;

        if (download_url_to_file_ex(curl, easy_setopt, easy_perform, easy_getinfo, easy_reset,
                                    b->cover_image, out_path)) {
            downloaded++;
            if (states) states[i] = 1;
        } else {
            if (states) states[i] = 2;
        }
    }

    easy_cleanup(curl);
    if (states) {
        save_retry_covers_updates(&combined, states, 1);
        free(states);
    }
    free_book_list(&combined);
    report_stage(cb, stage_idx, stage_total, "Download Missing Covers", 100,
                 is_sync_cancelled() ? "Cancelled" : "Completed");
    return downloaded;
}

static int restore_progress_from_readstat(sqlite3 *db)
{
    sqlite3 *rs = NULL;
    if (sqlite3_open_v2("/mnt/ext1/system/pbreadstats/readstat.db", &rs,
                        SQLITE_OPEN_READONLY, NULL) != SQLITE_OK || !rs) {
        if (rs) sqlite3_close(rs);
        return 0;
    }
    sqlite3_busy_timeout(rs, 2000);
    int has_first_fin = table_has_column(db, "books_impl", "first_finished_ts");
    sqlite3_stmt *sel = NULL;
    const char *sel_sql =
        "SELECT 0, IFNULL(cpage,0), IFNULL(npage,0),"
        " IFNULL(completed,0), IFNULL(completed_ts,0), IFNULL(last_seen,0),"
        " IFNULL(fast_hash,''), IFNULL(cover,'')"
        " FROM books WHERE IFNULL(cpage,0) > 0 OR IFNULL(completed,0) = 1";
    int restored = 0;
    if (sqlite3_prepare_v2(rs, sel_sql, -1, &sel, NULL) == SQLITE_OK && sel) {
        sqlite3_stmt *find_fh = NULL;
        sqlite3_prepare_v2(db,
            "SELECT book_id FROM files WHERE "
            " (CASE WHEN typeof(fast_hash)='text' AND length(fast_hash)=32 THEN lower(fast_hash) ELSE lower(hex(fast_hash)) END) = ?1"
            " LIMIT 1", -1, &find_fh, NULL);
        sqlite3_stmt *up = NULL;
        /* Restore cpage/npage/completed from readstat.db without overwriting books_settings.position_ts
           (which tracks the opaque anchor position string in explorer_state). */
        const char *up_sql =
            "INSERT INTO books_settings(bookid, profileid, cpage, npage, completed, completed_ts, position_ts)"
            " SELECT ?1, 1, ?2, ?3, ?4, ?5, 0"
            " WHERE EXISTS (SELECT 1 FROM books_impl WHERE id = ?1)"
            " ON CONFLICT(bookid, profileid) DO UPDATE SET"
            "  cpage = CASE WHEN IFNULL(books_settings.position_ts,0) = 0 OR ?6 > IFNULL(books_settings.position_ts,0)"
            "               THEN excluded.cpage ELSE books_settings.cpage END,"
            "  npage = CASE WHEN (IFNULL(books_settings.position_ts,0) = 0 OR ?6 > IFNULL(books_settings.position_ts,0)) AND excluded.npage > 0"
            "               THEN excluded.npage ELSE books_settings.npage END,"
            "  completed = CASE WHEN IFNULL(books_settings.position_ts,0) = 0 OR ?6 > IFNULL(books_settings.position_ts,0)"
            "                   THEN excluded.completed ELSE books_settings.completed END,"
            "  completed_ts = CASE WHEN IFNULL(books_settings.position_ts,0) = 0 OR ?6 > IFNULL(books_settings.position_ts,0)"
            "                      THEN excluded.completed_ts ELSE books_settings.completed_ts END"
            " WHERE (IFNULL(books_settings.opentime,0) = 0 AND IFNULL(books_settings.position_ts,0) = 0 AND IFNULL(books_settings.cpage,0) = 0 AND IFNULL(books_settings.completed,0) = 0)"
            "    OR (?6 > IFNULL(books_settings.position_ts,0)"
            "        AND (IFNULL(books_settings.cpage,0) != excluded.cpage"
            "             OR IFNULL(books_settings.completed,0) != excluded.completed"
            "             OR (excluded.npage > 0 AND IFNULL(books_settings.npage,0) != excluded.npage)))";
        sqlite3_stmt *get_old = NULL;
        sqlite3_prepare_v2(db,
            "SELECT IFNULL(completed,0), IFNULL(completed_ts,0) FROM books_settings"
            " WHERE bookid = ?1 AND profileid = 1 LIMIT 1", -1, &get_old, NULL);
        sqlite3_stmt *fix_cts = NULL;
        sqlite3_prepare_v2(db,
            "UPDATE books_settings SET completed_ts = ?2"
            " WHERE bookid = ?1 AND profileid = 1 AND completed = 1", -1, &fix_cts, NULL);
        sqlite3_stmt *clr_cts = NULL;
        sqlite3_prepare_v2(db,
            "UPDATE books_settings SET completed_ts = NULL"
            " WHERE bookid = ?1 AND profileid = 1 AND IFNULL(completed, 0) = 0 AND completed_ts IS NOT NULL", -1, &clr_cts, NULL);
        sqlite3_stmt *fix_ff = NULL;
        if (has_first_fin) {
            sqlite3_prepare_v2(db,
                "UPDATE books_impl SET first_finished_ts = ?2"
                " WHERE id = ?1 AND (IFNULL(first_finished_ts, 0) = 0 OR first_finished_ts > ?2)",
                -1, &fix_ff, NULL);
        }
        if (sqlite3_prepare_v2(db, up_sql, -1, &up, NULL) == SQLITE_OK && up) {
            while (sqlite3_step(sel) == SQLITE_ROW) {
                const char *fh = (const char *)sqlite3_column_text(sel, 6);
                const char *cov = (const char *)sqlite3_column_text(sel, 7);
                const char *raw_key = (fh && strlen(fh) == 32) ? fh : (cov && strlen(cov) == 33 ? cov + 1 : NULL);
                if (!raw_key || !find_fh) continue;
                char key[33];
                for (int i = 0; i < 32; ++i) {
                    key[i] = (char)tolower((unsigned char)raw_key[i]);
                }
                key[32] = '\0';
                long long target_id = 0;
                sqlite3_reset(find_fh);
                sqlite3_bind_text(find_fh, 1, key, 32, SQLITE_TRANSIENT);
                if (sqlite3_step(find_fh) == SQLITE_ROW) {
                    target_id = sqlite3_column_int64(find_fh, 0);
                }
                if (target_id <= 0) continue;

                int old_completed = 0;
                long long old_cts = 0;
                if (get_old) {
                    sqlite3_reset(get_old);
                    sqlite3_bind_int64(get_old, 1, target_id);
                    if (sqlite3_step(get_old) == SQLITE_ROW) {
                        old_completed = sqlite3_column_int(get_old, 0);
                        old_cts = sqlite3_column_int64(get_old, 1);
                    }
                }

                int orig_completed = sqlite3_column_int(sel, 3);
                long long orig_cts = sqlite3_column_int64(sel, 4);

                sqlite3_reset(up);
                sqlite3_bind_int64(up, 1, target_id);
                sqlite3_bind_int(up, 2, sqlite3_column_int(sel, 1));
                sqlite3_bind_int(up, 3, sqlite3_column_int(sel, 2));
                sqlite3_bind_int(up, 4, orig_completed);
                sqlite3_bind_int64(up, 5, orig_cts);
                sqlite3_bind_int64(up, 6, sqlite3_column_int64(sel, 5));
                if (sqlite3_step(up) == SQLITE_DONE && sqlite3_changes(db) > 0) {
                    if (orig_completed == 1) {
                        long long want_cts = (old_completed == 1 && old_cts > 0 && (orig_cts <= 0 || old_cts < orig_cts))
                            ? old_cts : orig_cts;
                        if (want_cts > 0) {
                            if (fix_cts) {
                                sqlite3_reset(fix_cts);
                                sqlite3_bind_int64(fix_cts, 1, target_id);
                                sqlite3_bind_int64(fix_cts, 2, want_cts);
                                sqlite3_step(fix_cts);
                            }
                            if (fix_ff) {
                                sqlite3_reset(fix_ff);
                                sqlite3_bind_int64(fix_ff, 1, target_id);
                                sqlite3_bind_int64(fix_ff, 2, want_cts);
                                sqlite3_step(fix_ff);
                            }
                        }
                    } else if (clr_cts) {
                        sqlite3_reset(clr_cts);
                        sqlite3_bind_int64(clr_cts, 1, target_id);
                        sqlite3_step(clr_cts);
                    }
                    restored++;
                } else if (orig_completed == 1 && orig_cts > 0) {
                    if (old_completed == 1 && (old_cts <= 0 || old_cts > orig_cts) && fix_cts) {
                        sqlite3_reset(fix_cts);
                        sqlite3_bind_int64(fix_cts, 1, target_id);
                        sqlite3_bind_int64(fix_cts, 2, orig_cts);
                        sqlite3_step(fix_cts);
                    }
                    if (fix_ff) {
                        sqlite3_reset(fix_ff);
                        sqlite3_bind_int64(fix_ff, 1, target_id);
                        sqlite3_bind_int64(fix_ff, 2, orig_cts);
                        sqlite3_step(fix_ff);
                    }
                }
            }
            sqlite3_finalize(up);
        }
        if (fix_ff) sqlite3_finalize(fix_ff);
        if (clr_cts) sqlite3_finalize(clr_cts);
        if (fix_cts) sqlite3_finalize(fix_cts);
        if (get_old) sqlite3_finalize(get_old);
        if (find_fh) sqlite3_finalize(find_fh);
        sqlite3_finalize(sel);
    }
    sqlite3_close(rs);
    return restored;
}

static int needs_progress_restore(const char *explorer_path)
{
    sqlite3 *rs = NULL;
    if (sqlite3_open_v2("/mnt/ext1/system/pbreadstats/readstat.db", &rs,
                        SQLITE_OPEN_READONLY, NULL) != SQLITE_OK || !rs) {
        if (rs) sqlite3_close(rs);
        return 0;
    }
    sqlite3 *db = NULL;
    if (sqlite3_open_v2(explorer_path, &db, SQLITE_OPEN_READONLY, NULL) != SQLITE_OK || !db) {
        if (db) sqlite3_close(db);
        sqlite3_close(rs);
        return 0;
    }
    sqlite3_busy_timeout(rs, 2000);
    sqlite3_busy_timeout(db, 1000);
    int has_first_fin = table_has_column(db, "books_impl", "first_finished_ts");
    int needed = 0;
    sqlite3_stmt *sel = NULL, *find_fh = NULL, *chk = NULL;
    if (sqlite3_prepare_v2(rs,
            "SELECT IFNULL(cpage,0), IFNULL(npage,0), IFNULL(completed,0),"
            " IFNULL(completed_ts,0), IFNULL(last_seen,0), IFNULL(fast_hash,''), IFNULL(cover,'')"
            " FROM books WHERE IFNULL(cpage,0) > 0 OR IFNULL(completed,0) = 1",
            -1, &sel, NULL) == SQLITE_OK && sel &&
        sqlite3_prepare_v2(db,
            "SELECT f.book_id FROM files f JOIN books_impl b ON b.id = f.book_id WHERE "
            " (CASE WHEN typeof(f.fast_hash)='text' AND length(f.fast_hash)=32 THEN lower(f.fast_hash) ELSE lower(hex(f.fast_hash)) END) = ?1"
            " LIMIT 1", -1, &find_fh, NULL) == SQLITE_OK && find_fh &&
        sqlite3_prepare_v2(db,
            has_first_fin
            ? "SELECT IFNULL(s.opentime,0), IFNULL(s.position_ts,0), IFNULL(s.cpage,0), IFNULL(s.npage,0),"
              " IFNULL(s.completed,0), IFNULL(s.completed_ts,0), IFNULL(b.first_finished_ts,0)"
              " FROM books_impl b LEFT JOIN books_settings s ON s.bookid = b.id AND s.profileid = 1 WHERE b.id = ?1 LIMIT 1"
            : "SELECT IFNULL(s.opentime,0), IFNULL(s.position_ts,0), IFNULL(s.cpage,0), IFNULL(s.npage,0),"
              " IFNULL(s.completed,0), IFNULL(s.completed_ts,0), 0"
              " FROM books_impl b LEFT JOIN books_settings s ON s.bookid = b.id AND s.profileid = 1 WHERE b.id = ?1 LIMIT 1",
            -1, &chk, NULL) == SQLITE_OK && chk) {
        sqlite3_stmt *has_bs = NULL;
        sqlite3_prepare_v2(db, "SELECT 1 FROM books_settings WHERE bookid = ?1 AND profileid = 1 LIMIT 1", -1, &has_bs, NULL);
        while (sqlite3_step(sel) == SQLITE_ROW) {
            int cp = sqlite3_column_int(sel, 0);
            int np = sqlite3_column_int(sel, 1);
            int comp = sqlite3_column_int(sel, 2);
            long long cts = sqlite3_column_int64(sel, 3);
            long long ls = sqlite3_column_int64(sel, 4);
            const char *fh = (const char *)sqlite3_column_text(sel, 5);
            const char *cov = (const char *)sqlite3_column_text(sel, 6);
            const char *raw_key = (fh && strlen(fh) == 32) ? fh : (cov && strlen(cov) == 33 ? cov + 1 : NULL);
            if (!raw_key) continue;
            char key[33];
            for (int i = 0; i < 32; ++i) key[i] = (char)tolower((unsigned char)raw_key[i]);
            key[32] = '\0';
            sqlite3_reset(find_fh);
            sqlite3_bind_text(find_fh, 1, key, 32, SQLITE_TRANSIENT);
            if (sqlite3_step(find_fh) != SQLITE_ROW) continue;
            long long bid = sqlite3_column_int64(find_fh, 0);
            int bs_exists = 0;
            if (has_bs) {
                sqlite3_reset(has_bs);
                sqlite3_bind_int64(has_bs, 1, bid);
                if (sqlite3_step(has_bs) == SQLITE_ROW) bs_exists = 1;
            }
            if (!bs_exists) { needed = 1; break; }
            sqlite3_reset(chk);
            sqlite3_bind_int64(chk, 1, bid);
            if (sqlite3_step(chk) == SQLITE_ROW) {
                long long ot = sqlite3_column_int64(chk, 0);
                long long pt = sqlite3_column_int64(chk, 1);
                int ecp = sqlite3_column_int(chk, 2);
                int enp = sqlite3_column_int(chk, 3);
                int ecomp = sqlite3_column_int(chk, 4);
                long long ects = sqlite3_column_int64(chk, 5);
                long long eff = sqlite3_column_int64(chk, 6);
                if ((ot == 0 && pt == 0 && ecp == 0 && ecomp == 0)
                    || (comp > ecomp)
                    || (ls > pt && ((pt == 0 ? (ecp != cp) : (cp > ecp)) || (np > 0 && enp != np)))
                    || (comp == 1 && cts > 0 && ecomp == 1 && (ects <= 0 || ects > cts))
                    || (comp == 1 && cts > 0 && has_first_fin && (eff == 0 || eff > cts))) {
                    needed = 1;
                    break;
                }
            }
        }
        if (has_bs) sqlite3_finalize(has_bs);
    }
    if (chk) sqlite3_finalize(chk);
    if (find_fh) sqlite3_finalize(find_fh);
    if (sel) sqlite3_finalize(sel);
    sqlite3_close(db);
    sqlite3_close(rs);
    return needed;
}

static int has_ghost_or_orphan_books(const char *explorer_path)
{
    sqlite3 *db = NULL;
    if (sqlite3_open_v2(explorer_path, &db, SQLITE_OPEN_READONLY, NULL) != SQLITE_OK || !db) {
        if (db) sqlite3_close(db);
        return 0;
    }
    sqlite3_busy_timeout(db, 1000);
    static const char *const chk_sql[] = {
        "SELECT EXISTS(SELECT 1 FROM books_impl WHERE NOT EXISTS (SELECT 1 FROM files WHERE files.book_id = books_impl.id))",
        "SELECT EXISTS(SELECT 1 FROM books_settings WHERE bookid NOT IN (SELECT id FROM books_impl))",
        "SELECT EXISTS(SELECT 1 FROM books_fast_hashes WHERE book_id NOT IN (SELECT id FROM books_impl))",
        "SELECT EXISTS(SELECT 1 FROM bookshelfs_books WHERE bookid NOT IN (SELECT id FROM books_impl))",
        "SELECT EXISTS(SELECT 1 FROM booktogenre WHERE bookid NOT IN (SELECT id FROM books_impl))",
        "SELECT EXISTS(SELECT 1 FROM social WHERE bookid NOT IN (SELECT id FROM books_impl))",
        "SELECT EXISTS(SELECT 1 FROM genres WHERE lower(IFNULL(name,'')) != 'ebooks' AND NOT EXISTS (SELECT 1 FROM booktogenre WHERE genreid = genres.id))"
    };
    int found = 0;
    for (size_t i = 0; i < sizeof(chk_sql) / sizeof(chk_sql[0]) && !found; ++i) {
        sqlite3_stmt *st = NULL;
        if (sqlite3_prepare_v2(db, chk_sql[i], -1, &st, NULL) == SQLITE_OK && st) {
            if (sqlite3_step(st) == SQLITE_ROW && sqlite3_column_int(st, 0) != 0)
                found = 1;
            sqlite3_finalize(st);
        }
    }
    sqlite3_close(db);
    return found;
}

int bs_ensure_first_finished(const char *explorer_path)
{
    if (!explorer_path || !*explorer_path) return -1;

    /* Fast READONLY check: 0 flash writes once column + 2 triggers are installed. */
    sqlite3 *rdb = NULL;
    int has_col = 0;
    int trig_count = 0;
    if (sqlite3_open_v2(explorer_path, &rdb, SQLITE_OPEN_READONLY, NULL) != SQLITE_OK || !rdb) {
        if (rdb) sqlite3_close(rdb);
        return -1;
    }
    sqlite3_busy_timeout(rdb, 1000);
    has_col = table_has_column(rdb, "books_impl", "first_finished_ts");
    {
        sqlite3_stmt *st = NULL;
        const char *csql =
            "SELECT COUNT(*) FROM sqlite_master "
            "WHERE type = 'trigger' AND name IN ("
            "  'tr_mylib_first_finished_ins',"
            "  'tr_mylib_first_finished_upd');";
        if (sqlite3_prepare_v2(rdb, csql, -1, &st, NULL) == SQLITE_OK && st) {
            if (sqlite3_step(st) == SQLITE_ROW) {
                trig_count = sqlite3_column_int(st, 0);
            }
            sqlite3_finalize(st);
        }
    }
    sqlite3_close(rdb);
    if (has_col && trig_count >= 2) return 0;

    sqlite3 *db = NULL;
    if (sqlite3_open_v2(explorer_path, &db, SQLITE_OPEN_READWRITE, NULL) != SQLITE_OK || !db) {
        if (db) sqlite3_close(db);
        return -1;
    }
    sqlite3_busy_timeout(db, 3000);

    int ok = 0;
    if (sqlite3_exec(db, "BEGIN IMMEDIATE", NULL, NULL, NULL) == SQLITE_OK) {
        int col_ok = has_col || (sqlite3_exec(db,
            "ALTER TABLE books_impl ADD COLUMN first_finished_ts INTEGER NOT NULL DEFAULT 0;",
            NULL, NULL, NULL) == SQLITE_OK);
        const char *tr_sql =
            "CREATE TRIGGER IF NOT EXISTS tr_mylib_first_finished_ins "
            "AFTER INSERT ON books_settings "
            "WHEN IFNULL(NEW.completed, 0) = 1 "
            "BEGIN "
            "  UPDATE books_impl "
            "  SET first_finished_ts = CASE "
            "    WHEN IFNULL(NEW.completed_ts, 0) > 0 THEN NEW.completed_ts "
            "    ELSE strftime('%s', 'now') END "
            "  WHERE id = NEW.bookid AND IFNULL(first_finished_ts, 0) = 0; "
            "END; "
            "CREATE TRIGGER IF NOT EXISTS tr_mylib_first_finished_upd "
            "AFTER UPDATE OF completed ON books_settings "
            "WHEN IFNULL(NEW.completed, 0) = 1 "
            "BEGIN "
            "  UPDATE books_impl "
            "  SET first_finished_ts = CASE "
            "    WHEN IFNULL(NEW.completed_ts, 0) > 0 THEN NEW.completed_ts "
            "    ELSE strftime('%s', 'now') END "
            "  WHERE id = NEW.bookid AND IFNULL(first_finished_ts, 0) = 0; "
            "END; "
            "UPDATE books_impl "
            "SET first_finished_ts = COALESCE(("
            "  SELECT CASE WHEN IFNULL(s.completed_ts, 0) > 0 THEN s.completed_ts ELSE strftime('%s', 'now') END "
            "  FROM books_settings s "
            "  WHERE s.bookid = books_impl.id AND IFNULL(s.completed, 0) = 1 "
            "  ORDER BY s.profileid LIMIT 1"
            "), 0) "
            "WHERE IFNULL(first_finished_ts, 0) = 0 "
            "  AND EXISTS (SELECT 1 FROM books_settings s WHERE s.bookid = books_impl.id AND IFNULL(s.completed, 0) = 1);";
        if (col_ok &&
            sqlite3_exec(db, tr_sql, NULL, NULL, NULL) == SQLITE_OK &&
            sqlite3_exec(db, "COMMIT", NULL, NULL, NULL) == SQLITE_OK) {
            ok = 1;
        } else {
            sqlite3_exec(db, "ROLLBACK", NULL, NULL, NULL);
        }
    }
    sqlite3_close(db);
    return ok ? 0 : -1;
}

static int parse_d1_config_json(sqlite3 *mem, const char *json,
                                char url[512], char token[512])
{
    url[0] = '\0';
    token[0] = '\0';
    sqlite3_stmt *st = NULL;
    const char *sql =
        "SELECT json_extract(?1,'$.MYLIB_SYNC_URL'),"
        "       json_extract(?1,'$.MYLIB_SYNC_TOKEN')";
    int ok = 0;
    if (sqlite3_prepare_v2(mem, sql, -1, &st, NULL) == SQLITE_OK) {
        sqlite3_bind_text(st, 1, json, -1, SQLITE_STATIC);
        if (sqlite3_step(st) == SQLITE_ROW) {
            const char *u = (const char *)sqlite3_column_text(st, 0);
            const char *t = (const char *)sqlite3_column_text(st, 1);
            if (u && t && *u && *t) {
                char *tu = dup_trimmed(u);
                char *tt = dup_trimmed(t);
                if (tu && tt && *tu && *tt
                    && strlen(tu) < 512 && strlen(tt) < 512) {
                    size_t ul = strlen(tu);
                    while (ul > 0 && tu[ul - 1] == '/') tu[--ul] = '\0';
                    strcpy(url, tu);
                    strcpy(token, tt);
                    ok = 1;
                }
                free(tu);
                free(tt);
            }
        }
    }
    sqlite3_finalize(st);
    return ok;
}

static char *cf_http_request_sess(cf_http_session *s, const char *full_url,
                                     const char *token, const char *post_body,
                                     long *out_http_code)
{
    enum {
        OPT_WRITEDATA = 10001,
        OPT_URL = 10002,
        OPT_POSTFIELDS = 10015,
        OPT_USERAGENT = 10018,
        OPT_HTTPHEADER = 10023,
        OPT_XFERINFODATA = 10057,
        OPT_WRITEFUNCTION = 20011,
        OPT_XFERINFOFUNCTION = 20219,
        OPT_NOPROGRESS = 43,
        OPT_POST = 47,
        OPT_TIMEOUT = 13,
        OPT_CONNECTTIMEOUT = 78,
        OPT_SSL_VERIFYPEER = 64,
        OPT_SSL_VERIFYHOST = 81,
        OPT_NOSIGNAL = 99
    };

    if (out_http_code) *out_http_code = -1;
    if (!s || !s->curl) return NULL;
    if (s->easy_reset) {
        s->easy_reset(s->curl);
    } else {
        s->easy_cleanup(s->curl);
        s->curl = s->easy_init();
        if (!s->curl) return NULL;
    }

    char auth[600];
    snprintf(auth, sizeof(auth), "Authorization: Bearer %s", token);
    void *headers = NULL;
    headers = s->slist_append(headers, auth);
    if (post_body) {
        headers = s->slist_append(headers, "Content-Type: application/json");
    }

    curl_buf buf;
    memset(&buf, 0, sizeof(buf));

    s->easy_setopt(s->curl, OPT_URL, full_url);
    s->easy_setopt(s->curl, OPT_HTTPHEADER, headers);
    s->easy_setopt(s->curl, OPT_USERAGENT, "MyLibSync/1.0");
    if (post_body) {
        s->easy_setopt(s->curl, OPT_POST, 1L);
        s->easy_setopt(s->curl, OPT_POSTFIELDS, post_body);
    }
    s->easy_setopt(s->curl, OPT_WRITEFUNCTION, curl_write_cb);
    s->easy_setopt(s->curl, OPT_WRITEDATA, &buf);
    s->easy_setopt(s->curl, OPT_CONNECTTIMEOUT, 10L);
    s->easy_setopt(s->curl, OPT_TIMEOUT, 45L);
    s->easy_setopt(s->curl, OPT_SSL_VERIFYPEER, 1L);
    s->easy_setopt(s->curl, OPT_SSL_VERIFYHOST, 2L);
    s->easy_setopt(s->curl, OPT_NOSIGNAL, 1L);
    s->easy_setopt(s->curl, OPT_NOPROGRESS, 0L);
    s->easy_setopt(s->curl, OPT_XFERINFOFUNCTION, sync_xferinfo_cb);
    s->easy_setopt(s->curl, OPT_XFERINFODATA, NULL);

    int res = s->easy_perform(s->curl);
    long http_code = 200;
    if (res == 0 && s->easy_getinfo) {
        enum { INFO_RESPONSE_CODE = 0x200002 };
        s->easy_getinfo(s->curl, INFO_RESPONSE_CODE, &http_code);
    }
    s->slist_free(headers);
    s->last_curl_res = res;
    s->last_http_code = (res == 0) ? http_code : -1;
    if (out_http_code) *out_http_code = s->last_http_code;

    if (res != 0 || http_code < 200 || http_code >= 300 || buf.overflow || !buf.data || buf.size == 0) {
        free(buf.data);
        return NULL;
    }
    return buf.data;
}

static char *cf_http_request(const char *full_url, const char *token,
                             const char *post_body, long *out_http_code)
{
    cf_http_session sess;
    if (!cf_http_session_init(&sess)) {
        if (out_http_code) *out_http_code = -1;
        return NULL;
    }
    char *resp = cf_http_request_sess(&sess, full_url, token, post_body, out_http_code);
    cf_http_session_close(&sess);
    return resp;
}

static long long rs_meta_get_i64(sqlite3 *sdb, const char *key)
{
    long long v = 0;
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(sdb, "SELECT value FROM meta WHERE key = ?1", -1, &st, NULL) == SQLITE_OK && st) {
        sqlite3_bind_text(st, 1, key, -1, SQLITE_STATIC);
        if (sqlite3_step(st) == SQLITE_ROW) v = sqlite3_column_int64(st, 0);
        sqlite3_finalize(st);
    }
    return v;
}

static void rs_meta_set_i64(sqlite3 *sdb, const char *key, long long val)
{
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(sdb, "INSERT OR REPLACE INTO meta(key, value) VALUES(?1, ?2)", -1, &st, NULL) == SQLITE_OK && st) {
        sqlite3_bind_text(st, 1, key, -1, SQLITE_STATIC);
        sqlite3_bind_int64(st, 2, val);
        sqlite3_step(st);
        sqlite3_finalize(st);
    }
}

static void ensure_dirty_column(sqlite3 *sdb, const char *tbl)
{
    if (!table_has_column(sdb, tbl, "dirty")) {
        char sql[160];
        snprintf(sql, sizeof(sql),
                 "ALTER TABLE %s ADD COLUMN dirty INTEGER NOT NULL DEFAULT 1;", tbl);
        sqlite3_exec(sdb, sql, NULL, NULL, NULL);
    }
}

static void ensure_readstat_ddl(sqlite3 *sdb)
{
    const char *ddl =
        "CREATE TABLE IF NOT EXISTS sessions ("
        "  fast_hash TEXT NOT NULL, start_time INTEGER NOT NULL, end_time INTEGER NOT NULL,"
        "  active_seconds INTEGER NOT NULL DEFAULT 0, pages_start INTEGER, pages_end INTEGER,"
        "  recovered INTEGER NOT NULL DEFAULT 0, sleep_end INTEGER NOT NULL DEFAULT 0,"
        "  pages_read INTEGER NOT NULL DEFAULT 0, dirty INTEGER NOT NULL DEFAULT 1,"
        "  PRIMARY KEY (fast_hash, start_time));"
        "CREATE TABLE IF NOT EXISTS books ("
        "  fast_hash TEXT PRIMARY KEY, title TEXT, author TEXT, cover TEXT,"
        "  cpage INTEGER, npage INTEGER, completed INTEGER,"
        "  completed_ts INTEGER NOT NULL DEFAULT 0, last_seen INTEGER,"
        "  dirty INTEGER NOT NULL DEFAULT 1);"
        "CREATE TABLE IF NOT EXISTS sessions_archived ("
        "  fast_hash TEXT NOT NULL, start_time INTEGER NOT NULL, end_time INTEGER NOT NULL,"
        "  active_seconds INTEGER NOT NULL DEFAULT 0, pages_start INTEGER, pages_end INTEGER,"
        "  recovered INTEGER NOT NULL DEFAULT 0, sleep_end INTEGER NOT NULL DEFAULT 0,"
        "  pages_read INTEGER NOT NULL DEFAULT 0, PRIMARY KEY (fast_hash, start_time));"
        "CREATE TABLE IF NOT EXISTS meta (key TEXT PRIMARY KEY, value INTEGER);"
        "CREATE TABLE IF NOT EXISTS retired_hashes ("
        "  old_hash TEXT PRIMARY KEY, new_hash TEXT NOT NULL, ts INTEGER NOT NULL DEFAULT 0,"
        "  dirty INTEGER NOT NULL DEFAULT 1);"
        "CREATE TABLE IF NOT EXISTS retry_covers ("
        "  fast_hash TEXT PRIMARY KEY, cover_image TEXT NOT NULL);"
        "CREATE TABLE IF NOT EXISTS cover_urls ("
        "  fast_hash TEXT PRIMARY KEY, cover_image TEXT NOT NULL);"
        "CREATE INDEX IF NOT EXISTS idx_sessions_end_time ON sessions(end_time);";
    sqlite3_exec(sdb, ddl, NULL, NULL, NULL);
    ensure_dirty_column(sdb, "sessions");
    sqlite3_exec(sdb,
                 "CREATE INDEX IF NOT EXISTS idx_sessions_dirty"
                 " ON sessions(dirty) WHERE dirty = 1;",
                 NULL, NULL, NULL);
    ensure_dirty_column(sdb, "books");
    ensure_dirty_column(sdb, "retired_hashes");
}

static long long load_cursor_from_readstat(const char *key)
{
    long long c = 0;
    sqlite3 *sdb = NULL;
    if (sqlite3_open_v2("/mnt/ext1/system/pbreadstats/readstat.db", &sdb,
                        SQLITE_OPEN_READONLY, NULL) == SQLITE_OK && sdb) {
        sqlite3_busy_timeout(sdb, 2000);
        c = rs_meta_get_i64(sdb, key);
    }
    if (sdb) sqlite3_close(sdb);
    return c;
}

static void save_cursor_to_readstat(const char *key, long long val)
{
    sqlite3 *sdb = NULL;
    if (sqlite3_open_v2("/mnt/ext1/system/pbreadstats/readstat.db", &sdb,
                        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, NULL) == SQLITE_OK && sdb) {
        sqlite3_busy_timeout(sdb, 3000);
        ensure_readstat_ddl(sdb);
        rs_meta_set_i64(sdb, key, val);
    }
    if (sdb) sqlite3_close(sdb);
}

static long long explorer_book_count(const char *explorer_path)
{
    long long cnt = 0;
    sqlite3 *db = NULL;
    if (sqlite3_open_v2(explorer_path, &db, SQLITE_OPEN_READONLY, NULL) == SQLITE_OK && db) {
        sqlite3_busy_timeout(db, 1000);
        sqlite3_stmt *st = NULL;
        if (sqlite3_prepare_v2(db, "SELECT COUNT(*) FROM books_impl", -1, &st, NULL) == SQLITE_OK && st) {
            if (sqlite3_step(st) == SQLITE_ROW) cnt = sqlite3_column_int64(st, 0);
            sqlite3_finalize(st);
        }
    }
    if (db) sqlite3_close(db);
    return cnt;
}

static void inspect_explorer_uid(const char *explorer_path,
                                 long long *out_book_count,
                                 long long *out_explorer_uid,
                                 long long *out_recorded_uid,
                                 int *out_was_reset,
                                 long long *out_target_uid)
{
    long long book_cnt = 0;
    long long exp_uid = 0;
    sqlite3 *db = NULL;
    if (sqlite3_open_v2(explorer_path, &db, SQLITE_OPEN_READONLY, NULL) == SQLITE_OK && db) {
        sqlite3_busy_timeout(db, 1000);
        sqlite3_stmt *st = NULL;
        if (sqlite3_prepare_v2(db, "SELECT COUNT(*) FROM books_impl", -1, &st, NULL) == SQLITE_OK && st) {
            if (sqlite3_step(st) == SQLITE_ROW) book_cnt = sqlite3_column_int64(st, 0);
            sqlite3_finalize(st);
        }
        int has_meta = 0;
        if (sqlite3_prepare_v2(db,
                "SELECT 1 FROM sqlite_master WHERE type='table' AND name='mylib_sync_meta' LIMIT 1",
                -1, &st, NULL) == SQLITE_OK && st) {
            if (sqlite3_step(st) == SQLITE_ROW) has_meta = 1;
            sqlite3_finalize(st);
        }
        if (has_meta && sqlite3_prepare_v2(db,
                "SELECT value FROM mylib_sync_meta WHERE key = 'sync_uid' LIMIT 1",
                -1, &st, NULL) == SQLITE_OK && st) {
            if (sqlite3_step(st) == SQLITE_ROW) exp_uid = sqlite3_column_int64(st, 0);
            sqlite3_finalize(st);
        }
    }
    if (db) sqlite3_close(db);

    long long rec_uid = load_cursor_from_readstat("explorer_sync_uid");
    int was_reset = (book_cnt == 0 || (rec_uid > 0 && exp_uid != rec_uid)) ? 1 : 0;
    long long target_uid = (was_reset || rec_uid <= 0)
        ? (exp_uid > 0 && !was_reset ? exp_uid
            : ((((long long)time(NULL)) << 16) ^ ((long long)getpid() & 0xFFFFLL) ^ 0x4D594C49LL))
        : rec_uid;
    if (target_uid <= 0) target_uid = 1;

    if (out_book_count) *out_book_count = book_cnt;
    if (out_explorer_uid) *out_explorer_uid = exp_uid;
    if (out_recorded_uid) *out_recorded_uid = rec_uid;
    if (out_was_reset) *out_was_reset = was_reset;
    if (out_target_uid) *out_target_uid = target_uid;
}

static void save_explorer_uid_to_db(sqlite3 *db, long long uid)
{
    if (!db || uid <= 0) return;
    sqlite3_exec(db, "CREATE TABLE IF NOT EXISTS mylib_sync_meta (key TEXT PRIMARY KEY, value INTEGER);",
                 NULL, NULL, NULL);
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db, "INSERT OR REPLACE INTO mylib_sync_meta(key, value) VALUES('sync_uid', ?1)",
                           -1, &st, NULL) == SQLITE_OK && st) {
        sqlite3_bind_int64(st, 1, uid);
        sqlite3_step(st);
        sqlite3_finalize(st);
    }
}

static int cf_pull_all_books(cf_http_session *sess, const char *explorer_path,
                             const char *base_url, const char *token,
                             int force_full, int covers_only, int explorer_reset,
                             bs_db_fix_progress_cb cb, int stage, int stage_total,
                             fixer_book_list *out_books, long long *out_cursor,
                             long long *out_start_since,
                             bs_db_fix_result *out_res)
{
    const char *cursor_key = covers_only ? "sync_cursor_covers" : "sync_cursor_books";
    long long since = (force_full || explorer_reset ||
                       (!covers_only && explorer_book_count(explorer_path) == 0) ||
                       (covers_only && !cover_urls_has_rows()))
        ? 0 : load_cursor_from_readstat(cursor_key);
    if (out_cursor) *out_cursor = since;
    if (out_start_since) *out_start_since = since;

    sqlite3 *mem = NULL;
    if (sqlite3_open(":memory:", &mem) != SQLITE_OK || !mem) {
        if (mem) sqlite3_close(mem);
        return 0;
    }

    int ok = 1;
    int page = 0;
    while (!is_sync_cancelled()) {
        char req_url[768];
        if (covers_only) {
            snprintf(req_url, sizeof(req_url), "%s/sync/covers?since=%lld&limit=500", base_url, since);
        } else {
            snprintf(req_url, sizeof(req_url), "%s/sync/books?since=%lld&limit=200", base_url, since);
        }
        int pct = 15 + (page * 10);
        if (pct > 48) pct = 48;
        report_stage(cb, stage, stage_total, covers_only ? "Download Missing Covers" : "Sync Book Metadata",
                     pct, covers_only ? "Fetching cover URLs..." : "Pulling book deltas...");

        char *resp = cf_http_request_sess(sess, req_url, token, NULL, NULL);
        if (!resp) {
            ok = 0;
            break;
        }

        int has_more = 0;
        long long next_cursor = since;
        sqlite3_stmt *meta_st = NULL;
        if (sqlite3_prepare_v2(mem,
                "SELECT json_valid(?1), json_type(?1,'$.error'), json_type(?1,'$.cursor'),"
                " IFNULL(json_extract(?1,'$.cursor'),0), IFNULL(json_extract(?1,'$.has_more'),0)",
                -1, &meta_st, NULL) == SQLITE_OK && meta_st) {
            sqlite3_bind_text(meta_st, 1, resp, -1, SQLITE_STATIC);
            if (sqlite3_step(meta_st) == SQLITE_ROW &&
                sqlite3_column_int(meta_st, 0) &&
                sqlite3_column_type(meta_st, 1) == SQLITE_NULL &&
                sqlite3_column_type(meta_st, 2) != SQLITE_NULL) {
                next_cursor = sqlite3_column_int64(meta_st, 3);
                has_more = sqlite3_column_int(meta_st, 4) ? 1 : 0;
            } else {
                ok = 0;
            }
            sqlite3_finalize(meta_st);
        } else {
            ok = 0;
        }

        if (!ok) {
            free(resp);
            break;
        }

        fixer_book_list page_books;
        memset(&page_books, 0, sizeof(page_books));
        fixer_book_list *dst_list = (out_res && !covers_only) ? &page_books : out_books;

        sqlite3_stmt *st = NULL;
        const char *sql = covers_only
            ? "SELECT IFNULL(json_extract(value,'$.fast_hash'),''), '', '', '', NULL, '', '',"
              " IFNULL(json_extract(value,'$.cover_image'),''), '', '', 0"
              " FROM json_each(?1,'$.items')"
            : "SELECT"
              "  IFNULL(json_extract(value,'$.fast_hash'),''),"
              "  IFNULL(json_extract(value,'$.title'),''),"
              "  IFNULL(json_extract(value,'$.author'),''),"
              "  IFNULL(json_extract(value,'$.series'),''),"
              "  json_extract(value,'$.numinseries'),"
              "  IFNULL(json_extract(value,'$.genre'),''),"
              "  IFNULL(json_extract(value,'$.description'),''),"
              "  IFNULL(json_extract(value,'$.cover_image'),''),"
              "  IFNULL(json_extract(value,'$.drive_file_id'),''),"
              "  IFNULL(json_extract(value,'$.filename'),''),"
              "  IFNULL(json_extract(value,'$.is_deleted'),0)"
              " FROM json_each(?1,'$.items')";
        if (sqlite3_prepare_v2(mem, sql, -1, &st, NULL) == SQLITE_OK && st) {
            sqlite3_bind_text(st, 1, resp, -1, SQLITE_STATIC);
            while (sqlite3_step(st) == SQLITE_ROW) {
                fixer_book b;
                memset(&b, 0, sizeof(b));
                b.pb_fast_hash = dup_trimmed((const char *)sqlite3_column_text(st, 0));
                b.key = dup_str(b.pb_fast_hash ? b.pb_fast_hash : "");
                b.title = dup_trimmed((const char *)sqlite3_column_text(st, 1));
                b.authors = dup_trimmed((const char *)sqlite3_column_text(st, 2));
                b.series = dup_trimmed((const char *)sqlite3_column_text(st, 3));
                int nt = sqlite3_column_type(st, 4);
                if (nt == SQLITE_INTEGER || nt == SQLITE_FLOAT) {
                    double v = sqlite3_column_double(st, 4);
                    if (isfinite(v)) { b.has_num = 1; b.numinseries = v; }
                }
                b.category = dup_trimmed((const char *)sqlite3_column_text(st, 5));
                b.description = dup_trimmed((const char *)sqlite3_column_text(st, 6));
                b.cover_image = dup_trimmed((const char *)sqlite3_column_text(st, 7));
                b.drive_file_id = dup_trimmed((const char *)sqlite3_column_text(st, 8));
                b.filename = dup_trimmed((const char *)sqlite3_column_text(st, 9));
                b.pb_cloud_filename = dup_basename_trimmed(b.filename ? b.filename : "");
                b.is_deleted = sqlite3_column_int(st, 10) ? 1 : 0;
                if (dst_list && push_book(dst_list, &b) != 0) {
                    free_book(&b);
                    ok = 0;
                    break;
                } else if (!dst_list) {
                    free_book(&b);
                }
            }
            sqlite3_finalize(st);
        } else {
            ok = 0;
        }
        free(resp);

        if (ok && out_res && !covers_only) {
            cover_rename_list renames = {NULL, 0, 0};
            int committed = 0;
            if (page_books.count > 0) {
                sqlite3 *db = NULL;
                if (sqlite3_open_v2(explorer_path, &db, SQLITE_OPEN_READWRITE, NULL) == SQLITE_OK && db) {
                    sqlite3_busy_timeout(db, 5000);
                    sqlite3_exec(db, "PRAGMA foreign_keys = OFF", NULL, NULL, NULL);
                    if (sqlite3_exec(db, "BEGIN IMMEDIATE", NULL, NULL, NULL) == SQLITE_OK) {
                        if (sync_json_to_db(db, &page_books, out_res, &renames)) {
                            out_res->books_synced += sync_sort_fields(db);
                            if (sqlite3_exec(db, "COMMIT", NULL, NULL, NULL) == SQLITE_OK) {
                                committed = 1;
                            } else {
                                sqlite3_exec(db, "ROLLBACK", NULL, NULL, NULL);
                                ok = 0;
                            }
                        } else {
                            sqlite3_exec(db, "ROLLBACK", NULL, NULL, NULL);
                            ok = 0;
                        }
                    } else {
                        ok = 0;
                    }
                    sqlite3_close(db);
                } else {
                    if (db) sqlite3_close(db);
                    ok = 0;
                }
            }
            if (committed && renames.count > 0) {
                apply_cover_renames_safe(explorer_path, &renames);
            }
            free_cover_renames(&renames);
            if (ok && out_books) {
                for (size_t i = 0; i < page_books.count; ++i) {
                    const fixer_book *src = &page_books.items[i];
                    if (src->is_deleted || !src->pb_fast_hash || strlen(src->pb_fast_hash) != 32 ||
                        !src->cover_image || strncmp(src->cover_image, "http", 4) != 0)
                        continue;
                    fixer_book cov;
                    memset(&cov, 0, sizeof(cov));
                    cov.pb_fast_hash = dup_lower_ascii(src->pb_fast_hash);
                    cov.key = dup_str(cov.pb_fast_hash ? cov.pb_fast_hash : "");
                    cov.cover_image = dup_trimmed(src->cover_image);
                    if (!cov.pb_fast_hash || !cov.key || !cov.cover_image || push_book(out_books, &cov) != 0) {
                        free_book(&cov);
                    }
                }
            }
            if (ok) {
                sync_cover_urls_to_readstat(&page_books);
            }
            free_book_list(&page_books);
        }

        if (!ok) break;
        since = next_cursor;
        if (out_cursor) *out_cursor = since;
        if (!has_more) break;
        page++;
    }

    if (is_sync_cancelled()) ok = 0;
    if (ok && covers_only && out_books && out_books->count > 0) {
        sync_cover_urls_to_readstat(out_books);
    }
    sqlite3_close(mem);
    return ok;
}

typedef struct {
    char *data;
    size_t size;
    size_t cap;
} json_str;

static int jstr_append(json_str *b, const char *s, size_t len)
{
    if (!s || len == 0) return 1;
    if (b->size + len + 1 > b->cap) {
        size_t nc = b->cap ? b->cap * 2 : 1024;
        while (nc < b->size + len + 1) {
            if (nc > MAX_HTTP_RESP) return 0;
            nc *= 2;
        }
        char *p = realloc(b->data, nc);
        if (!p) return 0;
        b->data = p;
        b->cap = nc;
    }
    memcpy(b->data + b->size, s, len);
    b->size += len;
    b->data[b->size] = '\0';
    return 1;
}

static int jstr_append_item(json_str *arr, const char *item_json)
{
    if (!item_json || !*item_json) return 1;
    if (arr->size > 0 && !jstr_append(arr, ",", 1)) return 0;
    return jstr_append(arr, item_json, strlen(item_json));
}

typedef struct {
    char **items;
    int count;
    int cap;
} json_chunk_list;

static void free_chunk_list(json_chunk_list *cl)
{
    for (int i = 0; i < cl->count; ++i)
        free(cl->items[i]);
    free(cl->items);
    memset(cl, 0, sizeof(*cl));
}

static int push_chunk(json_chunk_list *cl, char *s)
{
    if (!s) return 0;
    if (cl->count == cl->cap) {
        int nc = cl->cap ? cl->cap * 2 : 8;
        char **p = realloc(cl->items, (size_t)nc * sizeof(*p));
        if (!p) { free(s); return 0; }
        cl->items = p;
        cl->cap = nc;
    }
    cl->items[cl->count++] = s;
    return 1;
}

static int emit_readstat_chunk(json_str *sb, json_str *bb, json_str *rb,
                               int *cur_cnt, json_chunk_list *chunks)
{
    if (*cur_cnt <= 0) return 1;
    const char *ss = (sb->data && sb->size > 0) ? sb->data : "";
    const char *bs = (bb->data && bb->size > 0) ? bb->data : "";
    const char *rs = (rb->data && rb->size > 0) ? rb->data : "";
    size_t need = 48 + strlen(ss) + strlen(bs) + strlen(rs);
    char *body = malloc(need);
    if (!body) return 0;
    snprintf(body, need, "{\"sessions\":[%s],\"books\":[%s],\"retired\":[%s]}", ss, bs, rs);
    sb->size = bb->size = rb->size = 0;
    if (sb->data) sb->data[0] = '\0';
    if (bb->data) bb->data[0] = '\0';
    if (rb->data) rb->data[0] = '\0';
    *cur_cnt = 0;
    return push_chunk(chunks, body);
}

static int emit_state_chunk(json_str *sb, json_str *cb_arr,
                            int *cur_cnt, json_chunk_list *chunks)
{
    if (*cur_cnt <= 0) return 1;
    const char *ss = (sb->data && sb->size > 0) ? sb->data : "";
    const char *cs = (cb_arr->data && cb_arr->size > 0) ? cb_arr->data : "";
    size_t need = 40 + strlen(ss) + strlen(cs);
    char *body = malloc(need);
    if (!body) return 0;
    snprintf(body, need, "{\"state\":[%s],\"collections\":[%s]}", ss, cs);
    sb->size = cb_arr->size = 0;
    if (sb->data) sb->data[0] = '\0';
    if (cb_arr->data) cb_arr->data[0] = '\0';
    *cur_cnt = 0;
    return push_chunk(chunks, body);
}

static int cf_sync_readstat(cf_http_session *sess, const char *explorer_path,
                            const char *base_url, const char *token,
                            bs_db_fix_progress_cb cb, int stage, int stage_total)
{
    report_stage(cb, stage, stage_total, "Sync Positions & Stats", 18, "Syncing reading stats...");
    sqlite3 *sdb = NULL;
    if (sqlite3_open_v2("/mnt/ext1/system/pbreadstats/readstat.db", &sdb,
                        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, NULL) != SQLITE_OK || !sdb) {
        if (sdb) sqlite3_close(sdb);
        return 0;
    }
    sqlite3_busy_timeout(sdb, 5000);
    ensure_readstat_ddl(sdb);

    long long c_sess = rs_meta_get_i64(sdb, "sync_cursor_sessions");
    long long c_book = rs_meta_get_i64(sdb, "sync_cursor_rs_books");
    long long c_ret  = rs_meta_get_i64(sdb, "sync_cursor_retired");
    int ok = 1;

    while (!is_sync_cancelled()) {
        char req_url[768];
        snprintf(req_url, sizeof(req_url),
                 "%s/sync/readstat?since_sessions=%lld&since_books=%lld&since_retired=%lld&limit=200",
                 base_url, c_sess, c_book, c_ret);
        char *resp = cf_http_request_sess(sess, req_url, token, NULL, NULL);
        if (!resp) { ok = 0; break; }

        int has_more = 0;
        long long n_sess = c_sess, n_book = c_book, n_ret = c_ret;
        if (sqlite3_exec(sdb, "BEGIN IMMEDIATE", NULL, NULL, NULL) == SQLITE_OK) {
            sqlite3_stmt *mst = NULL;
            if (sqlite3_prepare_v2(sdb,
                    "SELECT json_valid(?1), json_type(?1,'$.error'),"
                    " json_type(?1,'$.sessions.cursor'), json_type(?1,'$.books.cursor'), json_type(?1,'$.retired.cursor'),"
                    " IFNULL(json_extract(?1,'$.sessions.cursor'),0),"
                    " IFNULL(json_extract(?1,'$.sessions.has_more'),0),"
                    " IFNULL(json_extract(?1,'$.books.cursor'),0),"
                    " IFNULL(json_extract(?1,'$.books.has_more'),0),"
                    " IFNULL(json_extract(?1,'$.retired.cursor'),0),"
                    " IFNULL(json_extract(?1,'$.retired.has_more'),0)",
                    -1, &mst, NULL) == SQLITE_OK && mst) {
                sqlite3_bind_text(mst, 1, resp, -1, SQLITE_STATIC);
                if (sqlite3_step(mst) == SQLITE_ROW &&
                    sqlite3_column_int(mst, 0) &&
                    sqlite3_column_type(mst, 1) == SQLITE_NULL &&
                    sqlite3_column_type(mst, 2) != SQLITE_NULL &&
                    sqlite3_column_type(mst, 3) != SQLITE_NULL &&
                    sqlite3_column_type(mst, 4) != SQLITE_NULL) {
                    n_sess = sqlite3_column_int64(mst, 5);
                    n_book = sqlite3_column_int64(mst, 7);
                    n_ret  = sqlite3_column_int64(mst, 9);
                    has_more = (sqlite3_column_int(mst, 6) || sqlite3_column_int(mst, 8) || sqlite3_column_int(mst, 10)) ? 1 : 0;
                } else {
                    ok = 0;
                }
                sqlite3_finalize(mst);
            } else {
                ok = 0;
            }

            if (ok) {
                const char *ms_sql =
                    "INSERT INTO sessions(fast_hash, start_time, end_time, active_seconds, pages_start, pages_end, recovered, sleep_end, pages_read, dirty)"
                    " SELECT lower(TRIM(json_extract(value,'$.fast_hash'))), json_extract(value,'$.start_time'),"
                    "  IFNULL(json_extract(value,'$.end_time'),0), IFNULL(json_extract(value,'$.active_seconds'),0),"
                    "  json_extract(value,'$.pages_start'), json_extract(value,'$.pages_end'),"
                    "  IFNULL(json_extract(value,'$.recovered'),0), -1,"
                    "  IFNULL(json_extract(value,'$.pages_read'),0), 0"
                    " FROM json_each(?1,'$.sessions.items')"
                    " WHERE length(TRIM(IFNULL(json_extract(value,'$.fast_hash'),''))) = 32"
                    "   AND json_extract(value,'$.start_time') IS NOT NULL"
                    " ON CONFLICT(fast_hash, start_time) DO UPDATE SET"
                    "  end_time = MAX(sessions.end_time, excluded.end_time),"
                    "  active_seconds = MAX(sessions.active_seconds, excluded.active_seconds),"
                    "  pages_start = COALESCE(sessions.pages_start, excluded.pages_start),"
                    "  pages_end = CASE WHEN excluded.end_time >= sessions.end_time THEN excluded.pages_end ELSE sessions.pages_end END,"
                    "  recovered = MIN(sessions.recovered, excluded.recovered),"
                    "  pages_read = MAX(sessions.pages_read, excluded.pages_read),"
                    "  dirty = CASE WHEN excluded.end_time >= sessions.end_time AND excluded.active_seconds >= sessions.active_seconds AND excluded.pages_read >= sessions.pages_read THEN 0 ELSE sessions.dirty END;";
                const char *mb_sql =
                    "INSERT INTO books(fast_hash, title, author, cover, cpage, npage, completed, completed_ts, last_seen, dirty)"
                    " SELECT lower(TRIM(json_extract(value,'$.fast_hash'))), json_extract(value,'$.title'),"
                    "  json_extract(value,'$.author'), json_extract(value,'$.cover'),"
                    "  json_extract(value,'$.cpage'), json_extract(value,'$.npage'),"
                    "  IFNULL(json_extract(value,'$.completed'),0), IFNULL(json_extract(value,'$.completed_ts'),0),"
                    "  IFNULL(json_extract(value,'$.last_seen'),0), 0"
                    " FROM json_each(?1,'$.books.items')"
                    " WHERE length(TRIM(IFNULL(json_extract(value,'$.fast_hash'),''))) = 32"
                    " ON CONFLICT(fast_hash) DO UPDATE SET"
                    "  title = CASE WHEN length(IFNULL(excluded.title,'')) > 0 THEN excluded.title ELSE books.title END,"
                    "  author = CASE WHEN length(IFNULL(excluded.author,'')) > 0 THEN excluded.author ELSE books.author END,"
                    "  cover = CASE WHEN length(IFNULL(excluded.cover,'')) > 0 THEN excluded.cover ELSE books.cover END,"
                    "  cpage = CASE"
                    "    WHEN IFNULL(excluded.last_seen,0) > IFNULL(books.last_seen,0)"
                    "      THEN COALESCE(excluded.cpage, books.cpage)"
                    "    WHEN IFNULL(excluded.last_seen,0) = IFNULL(books.last_seen,0) AND excluded.cpage IS NOT NULL AND IFNULL(excluded.cpage,0) > IFNULL(books.cpage,0)"
                    "      THEN excluded.cpage ELSE books.cpage END,"
                    "  npage = CASE"
                    "    WHEN IFNULL(excluded.last_seen,0) > IFNULL(books.last_seen,0) AND IFNULL(excluded.npage,0) > 0"
                    "      THEN excluded.npage ELSE COALESCE(books.npage, excluded.npage) END,"
                    "  completed = CASE WHEN IFNULL(excluded.last_seen,0) > IFNULL(books.last_seen,0) THEN excluded.completed ELSE books.completed END,"
                    "  completed_ts = CASE WHEN IFNULL(excluded.last_seen,0) > IFNULL(books.last_seen,0) THEN excluded.completed_ts ELSE books.completed_ts END,"
                    "  last_seen = MAX(IFNULL(books.last_seen,0), IFNULL(excluded.last_seen,0)),"
                    "  dirty = CASE WHEN IFNULL(excluded.last_seen,0) >= IFNULL(books.last_seen,0) AND IFNULL(excluded.completed_ts,0) >= IFNULL(books.completed_ts,0) THEN 0 ELSE books.dirty END;";
                const char *mr_sql =
                    "INSERT INTO retired_hashes(old_hash, new_hash, ts, dirty)"
                    " SELECT lower(TRIM(json_extract(value,'$.old_hash'))), lower(TRIM(json_extract(value,'$.new_hash'))),"
                    "  IFNULL(json_extract(value,'$.ts'),0), 0"
                    " FROM json_each(?1,'$.retired.items')"
                    " WHERE length(TRIM(IFNULL(json_extract(value,'$.old_hash'),''))) = 32"
                    "   AND length(TRIM(IFNULL(json_extract(value,'$.new_hash'),''))) = 32"
                    " ON CONFLICT(old_hash) DO UPDATE SET new_hash = excluded.new_hash, ts = excluded.ts, dirty = 0"
                    " WHERE excluded.ts >= retired_hashes.ts;";
                const char *sqls[3] = {ms_sql, mb_sql, mr_sql};
                for (int si = 0; si < 3 && ok; ++si) {
                    sqlite3_stmt *st = NULL;
                    if (sqlite3_prepare_v2(sdb, sqls[si], -1, &st, NULL) == SQLITE_OK && st) {
                        sqlite3_bind_text(st, 1, resp, -1, SQLITE_STATIC);
                        if (sqlite3_step(st) != SQLITE_DONE) ok = 0;
                        sqlite3_finalize(st);
                    } else {
                        ok = 0;
                    }
                }
            }

            if (ok) {
                int cursors_changed = (n_sess != c_sess || n_book != c_book || n_ret != c_ret);
                if (cursors_changed) {
                    rs_meta_set_i64(sdb, "sync_cursor_sessions", n_sess);
                    rs_meta_set_i64(sdb, "sync_cursor_rs_books", n_book);
                    rs_meta_set_i64(sdb, "sync_cursor_retired", n_ret);
                }
                if (sqlite3_exec(sdb, "COMMIT", NULL, NULL, NULL) == SQLITE_OK) {
                    c_sess = n_sess; c_book = n_book; c_ret = n_ret;
                } else {
                    sqlite3_exec(sdb, "ROLLBACK", NULL, NULL, NULL);
                    ok = 0;
                }
            } else {
                sqlite3_exec(sdb, "ROLLBACK", NULL, NULL, NULL);
            }
        } else {
            ok = 0;
        }
        free(resp);
        if (!ok || !has_more) break;
    }

    /* Apply ALL pending retired_hashes remaps transitively with cycle detection */
    if (ok && !is_sync_cancelled()) {
        typedef struct { char old_h[33]; char new_h[33]; } ret_pair;
        ret_pair *rp = NULL;
        size_t rp_cnt = 0, rp_cap = 0;
        sqlite3_stmt *rst = NULL;
        if (sqlite3_prepare_v2(sdb,
                "SELECT lower(TRIM(old_hash)), lower(TRIM(new_hash)) FROM retired_hashes"
                " WHERE length(TRIM(IFNULL(old_hash,''))) = 32 AND length(TRIM(IFNULL(new_hash,''))) = 32",
                -1, &rst, NULL) == SQLITE_OK && rst) {
            while (sqlite3_step(rst) == SQLITE_ROW) {
                const char *oh = (const char *)sqlite3_column_text(rst, 0);
                const char *nh = (const char *)sqlite3_column_text(rst, 1);
                if (!oh || !nh || strcmp(oh, nh) == 0) continue;
                if (rp_cnt == rp_cap) {
                    size_t nc = rp_cap ? rp_cap * 2 : 16;
                    ret_pair *nr = (ret_pair *)realloc(rp, nc * sizeof(*nr));
                    if (!nr) { ok = 0; break; }
                    rp = nr;
                    rp_cap = nc;
                }
                snprintf(rp[rp_cnt].old_h, 33, "%s", oh);
                snprintf(rp[rp_cnt].new_h, 33, "%s", nh);
                rp_cnt++;
            }
            sqlite3_finalize(rst);
        }
        if (ok && rp_cnt > 0 && sqlite3_exec(sdb, "BEGIN IMMEDIATE", NULL, NULL, NULL) == SQLITE_OK) {
            cover_rename_list renames = {NULL, 0, 0};
            int rs_committed = 0;
            sqlite3 *edb = NULL;
            sqlite3_stmt *chk_old = NULL;
            if (explorer_path && sqlite3_open_v2(explorer_path, &edb, SQLITE_OPEN_READONLY, NULL) == SQLITE_OK && edb) {
                sqlite3_busy_timeout(edb, 1000);
                sqlite3_prepare_v2(edb,
                    "SELECT 1 FROM files WHERE "
                    " (CASE WHEN typeof(fast_hash)='text' AND length(fast_hash)=32 THEN lower(fast_hash) ELSE lower(hex(fast_hash)) END) = ?1"
                    " LIMIT 1",
                    -1, &chk_old, NULL);
            }
            sqlite3_stmt *m_sess = NULL, *d_sess = NULL, *m_book = NULL, *d_book = NULL;
            sqlite3_prepare_v2(sdb,
                "INSERT INTO sessions(fast_hash, start_time, end_time, active_seconds, pages_start, pages_end, recovered, sleep_end, pages_read, dirty)"
                " SELECT ?1, start_time, end_time, active_seconds, pages_start, pages_end, recovered, sleep_end, pages_read, dirty"
                " FROM sessions WHERE fast_hash = ?2"
                " ON CONFLICT(fast_hash, start_time) DO UPDATE SET"
                "  end_time = MAX(sessions.end_time, excluded.end_time),"
                "  active_seconds = MAX(sessions.active_seconds, excluded.active_seconds),"
                "  pages_start = COALESCE(sessions.pages_start, excluded.pages_start),"
                "  pages_end = CASE WHEN excluded.end_time >= sessions.end_time THEN excluded.pages_end ELSE sessions.pages_end END,"
                "  recovered = MIN(sessions.recovered, excluded.recovered),"
                "  pages_read = MAX(sessions.pages_read, excluded.pages_read),"
                "  dirty = MAX(sessions.dirty, excluded.dirty)",
                -1, &m_sess, NULL);
            sqlite3_prepare_v2(sdb, "DELETE FROM sessions WHERE fast_hash = ?1", -1, &d_sess, NULL);
            sqlite3_prepare_v2(sdb,
                "INSERT INTO books(fast_hash, title, author, cover, cpage, npage, completed, completed_ts, last_seen, dirty)"
                " SELECT ?1, title, author, CASE WHEN length(IFNULL(cover,'')) > 0 THEN '1' || ?1 ELSE '' END, cpage, npage, completed, completed_ts, last_seen, dirty"
                " FROM books WHERE fast_hash = ?2"
                " ON CONFLICT(fast_hash) DO UPDATE SET"
                "  title = CASE WHEN length(IFNULL(books.title,'')) > 0 THEN books.title ELSE excluded.title END,"
                "  author = CASE WHEN length(IFNULL(books.author,'')) > 0 THEN books.author ELSE excluded.author END,"
                "  cover = CASE WHEN length(IFNULL(books.cover,'')) > 0 THEN books.cover ELSE excluded.cover END,"
                "  cpage = CASE"
                "    WHEN IFNULL(excluded.last_seen,0) > IFNULL(books.last_seen,0)"
                "      THEN COALESCE(excluded.cpage, books.cpage)"
                "    WHEN IFNULL(excluded.last_seen,0) = IFNULL(books.last_seen,0) AND excluded.cpage IS NOT NULL AND IFNULL(excluded.cpage,0) > IFNULL(books.cpage,0)"
                "      THEN excluded.cpage ELSE books.cpage END,"
                "  npage = CASE"
                "    WHEN IFNULL(excluded.last_seen,0) > IFNULL(books.last_seen,0) AND IFNULL(excluded.npage,0) > 0"
                "      THEN excluded.npage ELSE COALESCE(books.npage, excluded.npage) END,"
                "  completed = CASE WHEN IFNULL(excluded.last_seen,0) > IFNULL(books.last_seen,0) THEN excluded.completed ELSE books.completed END,"
                "  completed_ts = CASE WHEN IFNULL(excluded.last_seen,0) > IFNULL(books.last_seen,0) THEN excluded.completed_ts ELSE books.completed_ts END,"
                "  last_seen = MAX(IFNULL(books.last_seen,0), IFNULL(excluded.last_seen,0)),"
                "  dirty = MAX(books.dirty, excluded.dirty)",
                -1, &m_book, NULL);
            sqlite3_prepare_v2(sdb, "DELETE FROM books WHERE fast_hash = ?1", -1, &d_book, NULL);

            for (size_t ri = 0; ri < rp_cnt && ok; ++ri) {
                const char *old_h = rp[ri].old_h;
                char cur[33];
                snprintf(cur, sizeof(cur), "%s", rp[ri].new_h);
                for (size_t hop = 0; hop < rp_cnt; ++hop) {
                    int found = 0;
                    for (size_t k = 0; k < rp_cnt; ++k) {
                        if (strcmp(rp[k].old_h, cur) == 0) {
                            if (strcmp(rp[k].new_h, old_h) == 0 || strcmp(rp[k].new_h, cur) == 0) {
                                found = 0;
                            } else {
                                snprintf(cur, sizeof(cur), "%s", rp[k].new_h);
                                found = 1;
                            }
                            break;
                        }
                    }
                    if (!found) break;
                }
                if (strcmp(old_h, cur) == 0) continue;
                if (chk_old) {
                    sqlite3_reset(chk_old);
                    sqlite3_bind_text(chk_old, 1, old_h, -1, SQLITE_TRANSIENT);
                    if (sqlite3_step(chk_old) == SQLITE_ROW) continue;
                }
                if (m_sess && d_sess) {
                    sqlite3_reset(m_sess);
                    sqlite3_bind_text(m_sess, 1, cur, -1, SQLITE_TRANSIENT);
                    sqlite3_bind_text(m_sess, 2, old_h, -1, SQLITE_TRANSIENT);
                    if (sqlite3_step(m_sess) != SQLITE_DONE) { ok = 0; break; }
                    sqlite3_reset(d_sess);
                    sqlite3_bind_text(d_sess, 1, old_h, -1, SQLITE_TRANSIENT);
                    if (sqlite3_step(d_sess) != SQLITE_DONE) { ok = 0; break; }
                }
                if (m_book && d_book) {
                    sqlite3_reset(m_book);
                    sqlite3_bind_text(m_book, 1, cur, -1, SQLITE_TRANSIENT);
                    sqlite3_bind_text(m_book, 2, old_h, -1, SQLITE_TRANSIENT);
                    if (sqlite3_step(m_book) != SQLITE_DONE) { ok = 0; break; }
                    sqlite3_reset(d_book);
                    sqlite3_bind_text(d_book, 1, old_h, -1, SQLITE_TRANSIENT);
                    if (sqlite3_step(d_book) != SQLITE_DONE) { ok = 0; break; }
                }
                if (edb) push_cover_rename(&renames, old_h, cur);
            }
            if (m_sess) sqlite3_finalize(m_sess);
            if (d_sess) sqlite3_finalize(d_sess);
            if (m_book) sqlite3_finalize(m_book);
            if (d_book) sqlite3_finalize(d_book);
            if (chk_old) sqlite3_finalize(chk_old);
            if (edb) sqlite3_close(edb);
            if (ok) {
                if (sqlite3_exec(sdb, "COMMIT", NULL, NULL, NULL) == SQLITE_OK) {
                    rs_committed = 1;
                } else {
                    sqlite3_exec(sdb, "ROLLBACK", NULL, NULL, NULL);
                    ok = 0;
                }
            } else {
                sqlite3_exec(sdb, "ROLLBACK", NULL, NULL, NULL);
            }
            if (rs_committed && renames.count > 0) {
                apply_cover_renames_safe(explorer_path, &renames);
            }
            free_cover_renames(&renames);
        }
        free(rp);
    }

    if (is_sync_cancelled()) ok = 0;

    /* Chunked delta push: build <=100-item JSON chunks while DB is closed during network calls. */
    json_chunk_list chunks = {NULL, 0, 0};
    long long push_now = (long long)time(NULL);
    if (ok && !is_sync_cancelled()) {
        json_str sb = {NULL, 0, 0}, bb = {NULL, 0, 0}, rb = {NULL, 0, 0};
        int cur_cnt = 0;

        const char *q_sess =
            "SELECT json_object("
            " 'fast_hash',fast_hash,'start_time',start_time,'end_time',end_time,"
            " 'active_seconds',active_seconds,'pages_start',pages_start,"
            " 'pages_end',pages_end,'recovered',recovered,'sleep_end',sleep_end,'pages_read',pages_read)"
            " FROM sessions WHERE dirty = 1";
        const char *q_book =
            "SELECT json_object("
            " 'fast_hash',fast_hash,'title',title,'author',author,'cover',cover,"
            " 'cpage',cpage,'npage',npage,'completed',completed,'completed_ts',completed_ts,'last_seen',last_seen)"
            " FROM books WHERE IFNULL(dirty, 1) = 1";
        const char *q_ret =
            "SELECT json_object('old_hash',old_hash,'new_hash',new_hash,'ts',ts)"
            " FROM retired_hashes WHERE IFNULL(dirty, 1) = 1";

        const char *qs[3] = {q_sess, q_book, q_ret};
        json_str *arrs[3] = {&sb, &bb, &rb};
        for (int qi = 0; qi < 3 && ok; ++qi) {
            sqlite3_stmt *est = NULL;
            if (sqlite3_prepare_v2(sdb, qs[qi], -1, &est, NULL) == SQLITE_OK && est) {
                while (sqlite3_step(est) == SQLITE_ROW) {
                    const char *row_json = (const char *)sqlite3_column_text(est, 0);
                    if (!jstr_append_item(arrs[qi], row_json)) { ok = 0; break; }
                    cur_cnt++;
                    if (cur_cnt >= 100 || (sb.size + bb.size + rb.size) >= 65536) {
                        if (!emit_readstat_chunk(&sb, &bb, &rb, &cur_cnt, &chunks)) { ok = 0; break; }
                    }
                }
                sqlite3_finalize(est);
            } else {
                ok = 0;
            }
        }
        if (ok && cur_cnt > 0) {
            if (!emit_readstat_chunk(&sb, &bb, &rb, &cur_cnt, &chunks)) ok = 0;
        }
        free(sb.data);
        free(bb.data);
        free(rb.data);
    }
    sqlite3_close(sdb);

    if (ok && chunks.count > 0) {
        char post_url[768];
        snprintf(post_url, sizeof(post_url), "%s/sync/readstat", base_url);
        for (int ci = 0; ci < chunks.count && ok && !is_sync_cancelled(); ++ci) {
            char *pr = cf_http_request_sess(sess, post_url, token, chunks.items[ci], NULL);
            if (!pr) ok = 0;
            free(pr);
        }
        if (is_sync_cancelled()) ok = 0;
        if (ok) {
            sqlite3 *csdb = NULL;
            if (sqlite3_open_v2("/mnt/ext1/system/pbreadstats/readstat.db", &csdb,
                                SQLITE_OPEN_READWRITE, NULL) == SQLITE_OK && csdb) {
                sqlite3_busy_timeout(csdb, 3000);
                if (sqlite3_exec(csdb, "BEGIN IMMEDIATE", NULL, NULL, NULL) == SQLITE_OK) {
                    const char *clrs[3] = {
                        "UPDATE sessions SET dirty = 0 WHERE dirty = 1 AND IFNULL(end_time,0) <= ?1",
                        "UPDATE books SET dirty = 0 WHERE dirty = 1 AND IFNULL(last_seen,0) <= ?1 AND IFNULL(completed_ts,0) <= ?1",
                        "UPDATE retired_hashes SET dirty = 0 WHERE dirty = 1 AND IFNULL(ts,0) <= ?1"
                    };
                    for (int ci = 0; ci < 3; ++ci) {
                        sqlite3_stmt *ust = NULL;
                        if (sqlite3_prepare_v2(csdb, clrs[ci], -1, &ust, NULL) == SQLITE_OK && ust) {
                            sqlite3_bind_int64(ust, 1, push_now);
                            sqlite3_step(ust);
                            sqlite3_finalize(ust);
                        }
                    }
                    rs_meta_set_i64(csdb, "sync_push_ts_readstat", push_now);
                    sqlite3_exec(csdb, "COMMIT", NULL, NULL, NULL);
                }
                sqlite3_close(csdb);
            }
        }
    }
    free_chunk_list(&chunks);
    return ok;
}

static long long resolve_book_id_by_hash(sqlite3_stmt *find_b_blob,
                                         sqlite3_stmt *find_b_text,
                                         sqlite3_stmt *find_b_files,
                                         const char *fh,
                                         const unsigned char *hblob)
{
    if (find_b_blob) {
        sqlite3_reset(find_b_blob);
        sqlite3_bind_blob(find_b_blob, 1, hblob, 16, SQLITE_TRANSIENT);
        if (sqlite3_step(find_b_blob) == SQLITE_ROW) {
            return sqlite3_column_int64(find_b_blob, 0);
        }
    }
    if (find_b_text) {
        sqlite3_reset(find_b_text);
        sqlite3_bind_text(find_b_text, 1, fh, -1, SQLITE_TRANSIENT);
        if (sqlite3_step(find_b_text) == SQLITE_ROW) {
            return sqlite3_column_int64(find_b_text, 0);
        }
    }
    if (find_b_files) {
        sqlite3_reset(find_b_files);
        sqlite3_bind_blob(find_b_files, 1, hblob, 16, SQLITE_TRANSIENT);
        sqlite3_bind_text(find_b_files, 2, fh, -1, SQLITE_TRANSIENT);
        if (sqlite3_step(find_b_files) == SQLITE_ROW) {
            return sqlite3_column_int64(find_b_files, 0);
        }
    }
    return 0;
}

static int cf_sync_state(cf_http_session *sess, const char *explorer_path, const char *base_url,
                         const char *token, int explorer_reset, int force_full_push,
                         int *out_pull_ok,
                         bs_db_fix_progress_cb cb, int stage, int stage_total)
{
    report_stage(cb, stage, stage_total, "Sync Positions & Stats", 84, "Syncing positions & favorites...");
    if (out_pull_ok) *out_pull_ok = 0;
    long long c_state = explorer_reset ? 0 : load_cursor_from_readstat("sync_cursor_state");
    long long c_col   = explorer_reset ? 0 : load_cursor_from_readstat("sync_cursor_col");

    sqlite3 *mem = NULL;
    if (sqlite3_open(":memory:", &mem) != SQLITE_OK || !mem) {
        if (mem) sqlite3_close(mem);
        return 0;
    }

    int ok = 1;
    int ensured_ff = 0;
    while (!is_sync_cancelled()) {
        char req_url[768];
        snprintf(req_url, sizeof(req_url),
                 "%s/sync/state?since_state=%lld&since_col=%lld&limit=200",
                 base_url, c_state, c_col);
        char *resp = cf_http_request_sess(sess, req_url, token, NULL, NULL);
        if (!resp) { ok = 0; break; }

        int has_more = 0;
        int n_items = 0;
        long long n_state = c_state, n_col = c_col;
        {
            sqlite3_stmt *mst = NULL;
            if (sqlite3_prepare_v2(mem,
                    "SELECT json_valid(?1), json_type(?1,'$.error'),"
                    " json_type(?1,'$.state.cursor'), json_type(?1,'$.collections.cursor'),"
                    " IFNULL(json_extract(?1,'$.state.cursor'),0),"
                    " IFNULL(json_extract(?1,'$.state.has_more'),0),"
                    " IFNULL(json_extract(?1,'$.collections.cursor'),0),"
                    " IFNULL(json_extract(?1,'$.collections.has_more'),0),"
                    " IFNULL(json_array_length(?1,'$.state.items'),0) + IFNULL(json_array_length(?1,'$.collections.items'),0)",
                    -1, &mst, NULL) == SQLITE_OK && mst) {
                sqlite3_bind_text(mst, 1, resp, -1, SQLITE_STATIC);
                if (sqlite3_step(mst) == SQLITE_ROW &&
                    sqlite3_column_int(mst, 0) &&
                    sqlite3_column_type(mst, 1) == SQLITE_NULL &&
                    sqlite3_column_type(mst, 2) != SQLITE_NULL &&
                    sqlite3_column_type(mst, 3) != SQLITE_NULL) {
                    n_state  = sqlite3_column_int64(mst, 4);
                    n_col    = sqlite3_column_int64(mst, 6);
                    has_more = (sqlite3_column_int(mst, 5) || sqlite3_column_int(mst, 7)) ? 1 : 0;
                    n_items  = sqlite3_column_int(mst, 8);
                } else {
                    ok = 0;
                }
                sqlite3_finalize(mst);
            } else {
                ok = 0;
            }
        }

        if (!ok) {
            free(resp);
            break;
        }

        if (n_items > 0) {
            if (!ensured_ff) {
                bs_ensure_first_finished(explorer_path);
                ensured_ff = 1;
            }
            sqlite3 *db = NULL;
            if (sqlite3_open_v2(explorer_path, &db, SQLITE_OPEN_READWRITE, NULL) != SQLITE_OK || !db) {
                if (db) sqlite3_close(db);
                free(resp);
                ok = 0;
                break;
            }
            sqlite3_busy_timeout(db, 5000);

            if (sqlite3_exec(db, "BEGIN IMMEDIATE", NULL, NULL, NULL) == SQLITE_OK) {
                sqlite3_stmt *find_b_blob = NULL, *find_b_text = NULL, *find_b_files = NULL, *clr_cts = NULL;
                sqlite3_prepare_v2(db, "SELECT book_id FROM books_fast_hashes WHERE fast_hash = ?1 LIMIT 1", -1, &find_b_blob, NULL);
                sqlite3_prepare_v2(db, "SELECT book_id FROM books_fast_hashes WHERE lower(fast_hash) = ?1 LIMIT 1", -1, &find_b_text, NULL);
                sqlite3_prepare_v2(db,
                    "SELECT book_id FROM files WHERE (typeof(fast_hash)='blob' AND fast_hash = ?1) OR (typeof(fast_hash)='text' AND lower(fast_hash) = ?2) LIMIT 1",
                    -1, &find_b_files, NULL);
                sqlite3_prepare_v2(db, "UPDATE books_settings SET completed_ts = NULL WHERE bookid = ?1 AND profileid = 1 AND IFNULL(completed,0) = 0 AND completed_ts IS NOT NULL", -1, &clr_cts, NULL);

                sqlite3_stmt *js = NULL, *up_pos = NULL, *up_fav = NULL, *up_fin = NULL;
                if ((!find_b_blob && !find_b_text && !find_b_files) || !clr_cts ||
                    sqlite3_prepare_v2(db,
                        "INSERT INTO books_settings(bookid, profileid, position, position_ts) VALUES(?1, 1, ?2, ?3)"
                        " ON CONFLICT(bookid, profileid) DO UPDATE SET position = excluded.position, position_ts = excluded.position_ts"
                        " WHERE length(IFNULL(excluded.position,'')) > 0"
                        "  AND (excluded.position_ts > IFNULL(books_settings.position_ts,0)"
                        "       OR (excluded.position_ts >= IFNULL(books_settings.position_ts,0) AND length(IFNULL(books_settings.position,'')) = 0))",
                        -1, &up_pos, NULL) != SQLITE_OK ||
                    sqlite3_prepare_v2(db,
                        "INSERT INTO books_settings(bookid, profileid, favorite, favorite_ts) VALUES(?1, 1, ?2, ?3)"
                        " ON CONFLICT(bookid, profileid) DO UPDATE SET favorite = excluded.favorite, favorite_ts = excluded.favorite_ts"
                        " WHERE excluded.favorite_ts > IFNULL(books_settings.favorite_ts,0)",
                        -1, &up_fav, NULL) != SQLITE_OK ||
                    sqlite3_prepare_v2(db,
                        "UPDATE books_impl SET first_finished_ts = ?2"
                        " WHERE id = ?1 AND (IFNULL(first_finished_ts,0) = 0 OR ?2 < first_finished_ts)",
                        -1, &up_fin, NULL) != SQLITE_OK ||
                    sqlite3_prepare_v2(db,
                        "SELECT lower(IFNULL(json_extract(value,'$.fast_hash'),'')),"
                        " IFNULL(json_extract(value,'$.position'),''), IFNULL(json_extract(value,'$.position_ts'),0),"
                        " IFNULL(json_extract(value,'$.favorite'),0), IFNULL(json_extract(value,'$.favorite_ts'),0),"
                        " IFNULL(json_extract(value,'$.first_finished_ts'),0)"
                        " FROM json_each(?1,'$.state.items')", -1, &js, NULL) != SQLITE_OK) {
                    ok = 0;
                } else {
                    sqlite3_bind_text(js, 1, resp, -1, SQLITE_STATIC);
                    while (ok && sqlite3_step(js) == SQLITE_ROW) {
                        const char *fh = (const char *)sqlite3_column_text(js, 0);
                        unsigned char hblob[16];
                        if (!fh || !parse_hex_blob16(fh, hblob)) continue;
                        long long bid = resolve_book_id_by_hash(find_b_blob, find_b_text, find_b_files, fh, hblob);
                        if (bid <= 0) continue;

                        const char *pos = (const char *)sqlite3_column_text(js, 1);
                        long long pos_ts = sqlite3_column_int64(js, 2);
                        int touched_bs = 0;
                        if (pos && *pos && pos_ts > 0) {
                            sqlite3_reset(up_pos);
                            sqlite3_bind_int64(up_pos, 1, bid);
                            sqlite3_bind_text(up_pos, 2, pos, -1, SQLITE_TRANSIENT);
                            sqlite3_bind_int64(up_pos, 3, pos_ts);
                            if (sqlite3_step(up_pos) != SQLITE_DONE) { ok = 0; break; }
                            if (sqlite3_changes(db) > 0) touched_bs = 1;
                        }
                        int fav = sqlite3_column_int(js, 3) ? 1 : 0;
                        long long fav_ts = sqlite3_column_int64(js, 4);
                        if (fav_ts > 0) {
                            sqlite3_reset(up_fav);
                            sqlite3_bind_int64(up_fav, 1, bid);
                            sqlite3_bind_int(up_fav, 2, fav);
                            sqlite3_bind_int64(up_fav, 3, fav_ts);
                            if (sqlite3_step(up_fav) != SQLITE_DONE) { ok = 0; break; }
                            if (sqlite3_changes(db) > 0) touched_bs = 1;
                        }
                        if (touched_bs) {
                            sqlite3_reset(clr_cts);
                            sqlite3_bind_int64(clr_cts, 1, bid);
                            if (sqlite3_step(clr_cts) != SQLITE_DONE) { ok = 0; break; }
                        }
                        long long fin_ts = sqlite3_column_int64(js, 5);
                        if (fin_ts > 0) {
                            sqlite3_reset(up_fin);
                            sqlite3_bind_int64(up_fin, 1, bid);
                            sqlite3_bind_int64(up_fin, 2, fin_ts);
                            if (sqlite3_step(up_fin) != SQLITE_DONE) { ok = 0; break; }
                        }
                    }
                }
                if (js) sqlite3_finalize(js);
                if (up_pos) sqlite3_finalize(up_pos);
                if (up_fav) sqlite3_finalize(up_fav);
                if (up_fin) sqlite3_finalize(up_fin);

                sqlite3_stmt *fs = NULL, *is = NULL, *us = NULL, *ub = NULL;
                js = NULL;
                if (ok) {
                    if (sqlite3_prepare_v2(db,
                            "SELECT lower(IFNULL(json_extract(value,'$.fast_hash'),'')),"
                            " IFNULL(json_extract(value,'$.name'),''),"
                            " IFNULL(json_extract(value,'$.is_deleted'),0),"
                            " IFNULL(json_extract(value,'$.ts'),0)"
                            " FROM json_each(?1,'$.collections.items')", -1, &js, NULL) == SQLITE_OK &&
                        sqlite3_prepare_v2(db, "SELECT id FROM bookshelfs WHERE name = ?1 COLLATE NOCASE LIMIT 1", -1, &fs, NULL) == SQLITE_OK &&
                        sqlite3_prepare_v2(db, "INSERT INTO bookshelfs(name, is_deleted, ts, uuid) VALUES(?1, ?2, ?3, ?4)", -1, &is, NULL) == SQLITE_OK &&
                        sqlite3_prepare_v2(db, "UPDATE bookshelfs SET is_deleted = 0, ts = MAX(IFNULL(ts,0), ?2) WHERE id = ?1", -1, &us, NULL) == SQLITE_OK &&
                        sqlite3_prepare_v2(db,
                            "INSERT INTO bookshelfs_books(bookshelfid, bookid, ts, is_deleted) VALUES(?1, ?2, ?3, ?4)"
                            " ON CONFLICT(bookshelfid, bookid) DO UPDATE SET ts = excluded.ts, is_deleted = excluded.is_deleted"
                            " WHERE excluded.ts > IFNULL(bookshelfs_books.ts,0)", -1, &ub, NULL) == SQLITE_OK) {
                        sqlite3_bind_text(js, 1, resp, -1, SQLITE_STATIC);
                        while (ok && sqlite3_step(js) == SQLITE_ROW) {
                            const char *fh = (const char *)sqlite3_column_text(js, 0);
                            const char *cname = (const char *)sqlite3_column_text(js, 1);
                            int del = sqlite3_column_int(js, 2) ? 1 : 0;
                            long long ts = sqlite3_column_int64(js, 3);
                            unsigned char hblob[16];
                            if (!fh || !cname || !*cname || ts <= 0 || !parse_hex_blob16(fh, hblob)) continue;
                            long long bid = resolve_book_id_by_hash(find_b_blob, find_b_text, find_b_files, fh, hblob);
                            if (bid <= 0) continue;
                            long long sid = 0;
                            sqlite3_reset(fs);
                            sqlite3_bind_text(fs, 1, cname, -1, SQLITE_TRANSIENT);
                            if (sqlite3_step(fs) == SQLITE_ROW) sid = sqlite3_column_int64(fs, 0);
                            if (sid <= 0) {
                                if (del) continue;
                                char ubuf[64];
                                snprintf(ubuf, sizeof(ubuf), "%08lX-%04X-7%03X-A%03X-%012llX",
                                         (unsigned long)ts, (unsigned int)(bid & 0xFFFF),
                                         (unsigned int)((ts >> 4) & 0x0FFF),
                                         (unsigned int)((bid * 31) & 0x0FFF),
                                         (unsigned long long)(ts * 1000003ULL + bid));
                                sqlite3_reset(is);
                                sqlite3_bind_text(is, 1, cname, -1, SQLITE_TRANSIENT);
                                sqlite3_bind_int(is, 2, 0);
                                sqlite3_bind_int64(is, 3, ts);
                                sqlite3_bind_text(is, 4, ubuf, -1, SQLITE_TRANSIENT);
                                if (sqlite3_step(is) != SQLITE_DONE) { ok = 0; break; }
                                sid = sqlite3_last_insert_rowid(db);
                            } else if (!del) {
                                sqlite3_reset(us);
                                sqlite3_bind_int64(us, 1, sid);
                                sqlite3_bind_int64(us, 2, ts);
                                if (sqlite3_step(us) != SQLITE_DONE) { ok = 0; break; }
                            }
                            if (sid <= 0) continue;
                            sqlite3_reset(ub);
                            sqlite3_bind_int64(ub, 1, sid);
                            sqlite3_bind_int64(ub, 2, bid);
                            sqlite3_bind_int64(ub, 3, ts);
                            sqlite3_bind_int(ub, 4, del);
                            if (sqlite3_step(ub) != SQLITE_DONE) { ok = 0; break; }
                        }
                    } else {
                        ok = 0;
                    }
                }
                if (js) sqlite3_finalize(js);
                if (fs) sqlite3_finalize(fs);
                if (is) sqlite3_finalize(is);
                if (us) sqlite3_finalize(us);
                if (ub) sqlite3_finalize(ub);
                if (clr_cts) sqlite3_finalize(clr_cts);
                if (find_b_blob) sqlite3_finalize(find_b_blob);
                if (find_b_text) sqlite3_finalize(find_b_text);
                if (find_b_files) sqlite3_finalize(find_b_files);

                int cursors_changed = (n_state != c_state || n_col != c_col);
                if (ok && sqlite3_exec(db, "COMMIT", NULL, NULL, NULL) == SQLITE_OK) {
                    c_state = n_state;
                    c_col = n_col;
                } else {
                    sqlite3_exec(db, "ROLLBACK", NULL, NULL, NULL);
                    ok = 0;
                }
                sqlite3_close(db);
                db = NULL;

                if (ok && cursors_changed) {
                    sqlite3 *csdb = NULL;
                    if (sqlite3_open_v2("/mnt/ext1/system/pbreadstats/readstat.db", &csdb,
                                        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, NULL) == SQLITE_OK && csdb) {
                        sqlite3_busy_timeout(csdb, 3000);
                        ensure_readstat_ddl(csdb);
                        if (sqlite3_exec(csdb, "BEGIN IMMEDIATE", NULL, NULL, NULL) == SQLITE_OK) {
                            rs_meta_set_i64(csdb, "sync_cursor_state", c_state);
                            rs_meta_set_i64(csdb, "sync_cursor_col", c_col);
                            sqlite3_exec(csdb, "COMMIT", NULL, NULL, NULL);
                        }
                    }
                    if (csdb) sqlite3_close(csdb);
                }
            } else {
                ok = 0;
                sqlite3_close(db);
                db = NULL;
            }
            if (db) sqlite3_close(db);
        } else {
            int cursors_changed = (n_state != c_state || n_col != c_col);
            if (cursors_changed) {
                c_state = n_state;
                c_col = n_col;
                sqlite3 *csdb = NULL;
                if (sqlite3_open_v2("/mnt/ext1/system/pbreadstats/readstat.db", &csdb,
                                    SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, NULL) == SQLITE_OK && csdb) {
                    sqlite3_busy_timeout(csdb, 3000);
                    ensure_readstat_ddl(csdb);
                    if (sqlite3_exec(csdb, "BEGIN IMMEDIATE", NULL, NULL, NULL) == SQLITE_OK) {
                        rs_meta_set_i64(csdb, "sync_cursor_state", c_state);
                        rs_meta_set_i64(csdb, "sync_cursor_col", c_col);
                        sqlite3_exec(csdb, "COMMIT", NULL, NULL, NULL);
                    }
                }
                if (csdb) sqlite3_close(csdb);
            }
        }
        free(resp);
        if (!ok || !has_more) break;
    }
    sqlite3_close(mem);

    if (is_sync_cancelled()) ok = 0;
    if (out_pull_ok) *out_pull_ok = ok ? 1 : 0;

    /* Chunked delta push from READONLY explorer-3.db */
    json_chunk_list chunks = {NULL, 0, 0};
    long long push_now = (long long)time(NULL);
    if (ok && !is_sync_cancelled()) {
        long long last_push = (explorer_reset || force_full_push) ? 0 : load_cursor_from_readstat("sync_push_ts_state");
        long long cutoff = (last_push > 86400) ? (last_push - 86400) : 0;

        sqlite3 *rdb = NULL;
        if (sqlite3_open_v2(explorer_path, &rdb, SQLITE_OPEN_READONLY, NULL) == SQLITE_OK && rdb) {
            sqlite3_busy_timeout(rdb, 3000);
            int has_ff = table_has_column(rdb, "books_impl", "first_finished_ts");
            json_str sb = {NULL, 0, 0}, cb_arr = {NULL, 0, 0};
            int cur_cnt = 0;

            const char *q_state = has_ff
                ? "SELECT json_object("
                  " 'fast_hash', fh,"
                  " 'position', pos, 'position_ts', pos_ts,"
                  " 'favorite', fav, 'favorite_ts', fav_ts,"
                  " 'first_finished_ts', ff_ts)"
                  " FROM ("
                  "  SELECT COALESCE("
                  "   (SELECT CASE WHEN typeof(bh.fast_hash)='blob' AND length(bh.fast_hash)=16 THEN lower(hex(bh.fast_hash))"
                  "                WHEN typeof(bh.fast_hash)='text' AND length(bh.fast_hash)=32 THEN lower(bh.fast_hash) END"
                  "    FROM books_fast_hashes bh WHERE bh.book_id = b.id"
                  "      AND ((typeof(bh.fast_hash)='blob' AND length(bh.fast_hash)=16) OR (typeof(bh.fast_hash)='text' AND length(bh.fast_hash)=32)) LIMIT 1),"
                  "   (SELECT CASE WHEN typeof(f.fast_hash)='blob' AND length(f.fast_hash)=16 THEN lower(hex(f.fast_hash))"
                  "                WHEN typeof(f.fast_hash)='text' AND length(f.fast_hash)=32 THEN lower(f.fast_hash) END"
                  "    FROM files f WHERE f.book_id = b.id"
                  "      AND ((typeof(f.fast_hash)='blob' AND length(f.fast_hash)=16) OR (typeof(f.fast_hash)='text' AND length(f.fast_hash)=32)) LIMIT 1)"
                  "  ) AS fh,"
                  "  IFNULL(s.position,'') AS pos, IFNULL(s.position_ts,0) AS pos_ts,"
                  "  IFNULL(s.favorite,0) AS fav, IFNULL(s.favorite_ts,0) AS fav_ts,"
                  "  IFNULL(b.first_finished_ts,0) AS ff_ts"
                  "  FROM books_impl b"
                  "  LEFT JOIN books_settings s ON s.bookid = b.id AND s.profileid = 1"
                  "  WHERE (IFNULL(s.position_ts,0) > 0 OR IFNULL(s.favorite_ts,0) > 0 OR IFNULL(b.first_finished_ts,0) > 0)"
                  "    AND (IFNULL(s.position_ts,0) >= ?1 OR IFNULL(s.favorite_ts,0) >= ?1 OR IFNULL(b.first_finished_ts,0) >= ?1)"
                  " ) WHERE length(IFNULL(fh,'')) = 32"
                : "SELECT json_object("
                  " 'fast_hash', fh,"
                  " 'position', pos, 'position_ts', pos_ts,"
                  " 'favorite', fav, 'favorite_ts', fav_ts,"
                  " 'first_finished_ts', 0)"
                  " FROM ("
                  "  SELECT COALESCE("
                  "   (SELECT CASE WHEN typeof(bh.fast_hash)='blob' AND length(bh.fast_hash)=16 THEN lower(hex(bh.fast_hash))"
                  "                WHEN typeof(bh.fast_hash)='text' AND length(bh.fast_hash)=32 THEN lower(bh.fast_hash) END"
                  "    FROM books_fast_hashes bh WHERE bh.book_id = b.id"
                  "      AND ((typeof(bh.fast_hash)='blob' AND length(bh.fast_hash)=16) OR (typeof(bh.fast_hash)='text' AND length(bh.fast_hash)=32)) LIMIT 1),"
                  "   (SELECT CASE WHEN typeof(f.fast_hash)='blob' AND length(f.fast_hash)=16 THEN lower(hex(f.fast_hash))"
                  "                WHEN typeof(f.fast_hash)='text' AND length(f.fast_hash)=32 THEN lower(f.fast_hash) END"
                  "    FROM files f WHERE f.book_id = b.id"
                  "      AND ((typeof(f.fast_hash)='blob' AND length(f.fast_hash)=16) OR (typeof(f.fast_hash)='text' AND length(f.fast_hash)=32)) LIMIT 1)"
                  "  ) AS fh,"
                  "  IFNULL(s.position,'') AS pos, IFNULL(s.position_ts,0) AS pos_ts,"
                  "  IFNULL(s.favorite,0) AS fav, IFNULL(s.favorite_ts,0) AS fav_ts"
                  "  FROM books_impl b"
                  "  LEFT JOIN books_settings s ON s.bookid = b.id AND s.profileid = 1"
                  "  WHERE (IFNULL(s.position_ts,0) > 0 OR IFNULL(s.favorite_ts,0) > 0)"
                  "    AND (IFNULL(s.position_ts,0) >= ?1 OR IFNULL(s.favorite_ts,0) >= ?1)"
                  " ) WHERE length(IFNULL(fh,'')) = 32";
            const char *q_col =
                "SELECT json_object('fast_hash', fh, 'name', name, 'is_deleted', is_deleted, 'ts', ts)"
                " FROM ("
                "  SELECT COALESCE("
                "   (SELECT CASE WHEN typeof(bh.fast_hash)='blob' AND length(bh.fast_hash)=16 THEN lower(hex(bh.fast_hash))"
                "                WHEN typeof(bh.fast_hash)='text' AND length(bh.fast_hash)=32 THEN lower(bh.fast_hash) END"
                "    FROM books_fast_hashes bh WHERE bh.book_id = sb.bookid"
                "      AND ((typeof(bh.fast_hash)='blob' AND length(bh.fast_hash)=16) OR (typeof(bh.fast_hash)='text' AND length(bh.fast_hash)=32)) LIMIT 1),"
                "   (SELECT CASE WHEN typeof(f.fast_hash)='blob' AND length(f.fast_hash)=16 THEN lower(hex(f.fast_hash))"
                "                WHEN typeof(f.fast_hash)='text' AND length(f.fast_hash)=32 THEN lower(f.fast_hash) END"
                "    FROM files f WHERE f.book_id = sb.bookid"
                "      AND ((typeof(f.fast_hash)='blob' AND length(f.fast_hash)=16) OR (typeof(f.fast_hash)='text' AND length(f.fast_hash)=32)) LIMIT 1)"
                "  ) AS fh,"
                "  sh.name AS name,"
                "  CASE WHEN IFNULL(sh.is_deleted,0) != 0 OR IFNULL(sb.is_deleted,0) != 0 THEN 1 ELSE 0 END AS is_deleted,"
                "  MAX(IFNULL(sb.ts,0), IFNULL(sh.ts,0)) AS ts"
                "  FROM bookshelfs_books sb"
                "  JOIN bookshelfs sh ON sh.id = sb.bookshelfid"
                "  WHERE length(IFNULL(sh.name,'')) > 0 AND MAX(IFNULL(sb.ts,0), IFNULL(sh.ts,0)) > 0"
                "    AND MAX(IFNULL(sb.ts,0), IFNULL(sh.ts,0)) >= ?1"
                " ) WHERE length(IFNULL(fh,'')) = 32";

            sqlite3_stmt *est = NULL;
            if (sqlite3_prepare_v2(rdb, q_state, -1, &est, NULL) == SQLITE_OK && est) {
                sqlite3_bind_int64(est, 1, cutoff);
                while (sqlite3_step(est) == SQLITE_ROW) {
                    const char *row_json = (const char *)sqlite3_column_text(est, 0);
                    if (!jstr_append_item(&sb, row_json)) { ok = 0; break; }
                    cur_cnt++;
                    if (cur_cnt >= 100 || (sb.size + cb_arr.size) >= 65536) {
                        if (!emit_state_chunk(&sb, &cb_arr, &cur_cnt, &chunks)) { ok = 0; break; }
                    }
                }
                sqlite3_finalize(est);
            } else {
                ok = 0;
            }
            est = NULL;
            if (ok) {
                if (sqlite3_prepare_v2(rdb, q_col, -1, &est, NULL) == SQLITE_OK && est) {
                    sqlite3_bind_int64(est, 1, cutoff);
                    while (sqlite3_step(est) == SQLITE_ROW) {
                        const char *row_json = (const char *)sqlite3_column_text(est, 0);
                        if (!jstr_append_item(&cb_arr, row_json)) { ok = 0; break; }
                        cur_cnt++;
                        if (cur_cnt >= 100 || (sb.size + cb_arr.size) >= 65536) {
                            if (!emit_state_chunk(&sb, &cb_arr, &cur_cnt, &chunks)) { ok = 0; break; }
                        }
                    }
                    sqlite3_finalize(est);
                } else {
                    ok = 0;
                }
            }
            if (ok && cur_cnt > 0) {
                if (!emit_state_chunk(&sb, &cb_arr, &cur_cnt, &chunks)) ok = 0;
            }
            free(sb.data);
            free(cb_arr.data);
            sqlite3_close(rdb);
        } else {
            if (rdb) sqlite3_close(rdb);
            ok = 0;
        }
    }

    if (ok && chunks.count > 0) {
        char post_url[768];
        snprintf(post_url, sizeof(post_url), "%s/sync/state", base_url);
        for (int ci = 0; ci < chunks.count && ok && !is_sync_cancelled(); ++ci) {
            char *pr = cf_http_request_sess(sess, post_url, token, chunks.items[ci], NULL);
            if (!pr) ok = 0;
            free(pr);
        }
        if (is_sync_cancelled()) ok = 0;
        if (ok) save_cursor_to_readstat("sync_push_ts_state", push_now);
    }
    free_chunk_list(&chunks);
    return ok;
}

int bs_db_fix_run_with_flags(const char *explorer_path, const char *config_path,
                             const char *storage_root, int flags,
                             bs_db_fix_progress_cb cb, bs_db_fix_result *out)
{
    memset(out, 0, sizeof(*out));
    if (!explorer_path || !*explorer_path) {
        set_msg(out, "Library database path is unavailable");
        return -1;
    }
    if (flags == 0) {
        set_msg(out, "No sync options selected");
        return -1;
    }

    int do_books = (flags & BS_SYNC_FLAG_BOOKS) != 0;
    int do_state = (flags & BS_SYNC_FLAG_STATE) != 0;
    int do_cleanup = (flags & BS_SYNC_FLAG_CLEANUP) != 0;
    int do_covers = (flags & BS_SYNC_FLAG_COVERS) != 0;

    int stage_total = (do_state ? 1 : 0) + (do_books ? 1 : 0) + (do_cleanup ? 1 : 0) + (do_covers ? 1 : 0);
    int cur_stage = 0;
    int stage_state = do_state ? ++cur_stage : 0;
    int stage_books = do_books ? ++cur_stage : 0;
    int stage_cleanup = do_cleanup ? ++cur_stage : 0;
    int stage_covers = do_covers ? ++cur_stage : 0;

    char url[512] = "";
    char token[512] = "";
    long long d1_books_cursor = 0;
    fixer_book_list books;
    memset(&books, 0, sizeof(books));

    /* Load Cloudflare D1 sync config & initialize reusable HTTP session. */
    cf_http_session http_sess;
    int have_http_sess = 0;
    if (do_state || do_books || do_covers) {
        int cfg_stage = do_state ? stage_state : (do_books ? stage_books : stage_covers);
        const char *cfg_title = do_state ? "Sync Positions & Stats"
                                         : (do_books ? "Sync Book Metadata" : "Download Missing Covers");

        if (!config_path || !*config_path) {
            set_msg(out, "Config pbdbfixer.json path is missing");
            return -1;
        }

        report_stage(cb, cfg_stage, stage_total, cfg_title, 5, "Reading configuration...");
        char *cfg_json = NULL;
        size_t cfg_sz = 0;
        if (!read_text_file(config_path, &cfg_json, &cfg_sz)) {
            set_msg(out, "Config not found: pbdbfixer.json");
            return -1;
        }

        sqlite3 *mem = NULL;
        if (sqlite3_open(":memory:", &mem) != SQLITE_OK) {
            sqlite3_close(mem);
            free(cfg_json);
            set_msg(out, "Could not initialize JSON parser");
            return -1;
        }

        if (!parse_d1_config_json(mem, cfg_json, url, token)) {
            free(cfg_json);
            sqlite3_close(mem);
            set_msg(out, "Invalid MYLIB_SYNC_URL/TOKEN in config");
            return -1;
        }
        free(cfg_json);
        sqlite3_close(mem);

        if (!cf_http_session_init(&http_sess)) {
            set_msg(out, "Could not initialize HTTP client");
            return -1;
        }
        have_http_sess = 1;
    }

    long long exp_uid = 0, rec_uid = 0, target_uid = 0;
    int explorer_reset = 0;
    inspect_explorer_uid(explorer_path, NULL, &exp_uid, &rec_uid, &explorer_reset, &target_uid);
    int uid_synced = (exp_uid == target_uid && rec_uid == target_uid && target_uid > 0) ? 1 : 0;
    int books_need_full_pull = (explorer_reset || load_cursor_from_readstat("books_need_full_pull") != 0) ? 1 : 0;

    /* ── Stage: Sync Positions & Stats (fast delta, never blocked by book catalog) ── */
    int push_ok = 1;
    int state_pull_ok = 1;
    int state_done = 0;
    int worker_unreachable = 0;
    if (do_state && !is_sync_cancelled()) {
        if (!cf_sync_readstat(&http_sess, explorer_path, url, token, cb, stage_state, stage_total)) {
            push_ok = 0;
            if (!is_sync_cancelled() && http_sess.last_http_code == -1) {
                worker_unreachable = 1;
            }
        }
        out->used_cloud = 1;
    }

    /* ── Stage: Sync Book Metadata / Covers ── */
    int metadata_ok = 1;
    long long books_start_since = -1;
    char metadata_err[128] = "";
    if ((do_books || do_covers) && !is_sync_cancelled()) {
        if (worker_unreachable) {
            metadata_ok = 0;
            snprintf(metadata_err, sizeof(metadata_err), "cannot reach sync worker");
        } else {
            int fetch_stage = do_books ? stage_books : stage_covers;
            int covers_only = (!do_books && do_covers);

            if (!cf_pull_all_books(&http_sess, explorer_path, url, token,
                                   0, covers_only, covers_only ? explorer_reset : books_need_full_pull,
                                   cb, fetch_stage, stage_total, &books, &d1_books_cursor,
                                   &books_start_since, covers_only ? NULL : out)) {
                free_book_list(&books);
                memset(&books, 0, sizeof(books));
                metadata_ok = 0;
                if (!is_sync_cancelled() && http_sess.last_http_code == -1) {
                    worker_unreachable = 1;
                }
                snprintf(metadata_err, sizeof(metadata_err), "cannot reach sync worker");
            } else {
                out->used_cloud = 1;
            }
        }
        /* Fail fast only when no lightweight state/cleanup stage was requested. */
        if (!metadata_ok && !do_state && !do_cleanup) {
            if (have_http_sess) cf_http_session_close(&http_sess);
            char msg[256];
            snprintf(msg, sizeof(msg), "Online sync failed: %s", metadata_err);
            set_msg(out, msg);
            return -1;
        }
    }

    /* Pre-check READONLY so we only open explorer-3.db READWRITE when writes are needed. */
    int need_books_tx = 0;
    int need_prog_tx = (do_state && !is_sync_cancelled() && (out->books_updated > 0 || needs_progress_restore(explorer_path)));
    int need_clean_tx = (!is_sync_cancelled() &&
        (do_cleanup || (do_books && out->books_updated > 0)) &&
        has_ghost_or_orphan_books(explorer_path));
    int need_db_tx = !is_sync_cancelled() && (need_books_tx || need_prog_tx || need_clean_tx);
    if (need_db_tx) {
        sqlite3 *db = NULL;
        if (sqlite3_open_v2(explorer_path, &db, SQLITE_OPEN_READWRITE, NULL)
            != SQLITE_OK) {
            if (db)
                sqlite3_close(db);
            if (have_http_sess) cf_http_session_close(&http_sess);
            free_book_list(&books);
            set_msg(out, "Could not open library database");
            return -1;
        }
        sqlite3_busy_timeout(db, 5000);
        sqlite3_exec(db, "PRAGMA foreign_keys = OFF", NULL, NULL, NULL);

        if (sqlite3_exec(db, "BEGIN IMMEDIATE", NULL, NULL, NULL) != SQLITE_OK) {
            sqlite3_close(db);
            if (have_http_sess) cf_http_session_close(&http_sess);
            free_book_list(&books);
            set_msg(out, "Library database is busy");
            return -1;
        }

        int tx_ok = 1;
        if (need_books_tx) {
            report_stage(cb, stage_books, stage_total, "Sync Book Metadata", 70, "Updating books & genres...");
            tx_ok = sync_json_to_db(db, &books, out, NULL);
            if (tx_ok) {
                out->books_synced = sync_sort_fields(db);
            }
        }
        if (tx_ok && need_prog_tx) {
            report_stage(cb, stage_state, stage_total, "Sync Positions & Stats", 72, "Restoring reading progress...");
            out->progress_fixed = restore_progress_from_readstat(db);
        }
        if (tx_ok && need_clean_tx) {
            int clean_stage = do_cleanup ? stage_cleanup : stage_books;
            report_stage(cb, clean_stage, stage_total,
                         do_cleanup ? "Cleanup" : "Sync Book Metadata",
                         do_cleanup ? 45 : 90,
                         "Removing ghost books...");
            out->ghost_books_cleaned = remove_ghost_books(db);
        }
        if (tx_ok && sqlite3_exec(db, "COMMIT", NULL, NULL, NULL) == SQLITE_OK) {
            out->ok = 1;
            if (do_books && metadata_ok) {
                save_cursor_to_readstat("sync_cursor_books", d1_books_cursor);
                if (books_need_full_pull) {
                    save_cursor_to_readstat("books_need_full_pull", 0);
                    books_need_full_pull = 0;
                }
            }
        } else {
            const char *err = sqlite3_errmsg(db);
            snprintf(out->message, sizeof(out->message),
                     "Failed updating DB: %s",
                     (err && *err) ? err : "unknown error");
            sqlite3_exec(db, "ROLLBACK", NULL, NULL, NULL);
            sqlite3_close(db);
            if (have_http_sess) cf_http_session_close(&http_sess);
            free_book_list(&books);
            return -1;
        }
        sqlite3_close(db);
    } else {
        out->ok = !is_sync_cancelled() ? 1 : 0;
        if (do_books && metadata_ok && !is_sync_cancelled()) {
            if (d1_books_cursor > 0) {
                long long prev_b = explorer_reset ? 0 : load_cursor_from_readstat("sync_cursor_books");
                if (prev_b != d1_books_cursor)
                    save_cursor_to_readstat("sync_cursor_books", d1_books_cursor);
            }
            if (books_need_full_pull) {
                save_cursor_to_readstat("books_need_full_pull", 0);
                books_need_full_pull = 0;
            }
        }
    }

    if (do_state && !is_sync_cancelled()) {
        if (worker_unreachable) {
            push_ok = 0;
            state_pull_ok = 0;
            report_stage(cb, stage_state, stage_total, "Sync Positions & Stats", 100, "Unreachable");
        } else {
            int force_full_push = 0;
            if (!cf_sync_state(&http_sess, explorer_path, url, token, explorer_reset,
                               force_full_push, &state_pull_ok,
                               cb, stage_state, stage_total))
                push_ok = 0;
            report_stage(cb, stage_state, stage_total, "Sync Positions & Stats", 100, "Completed");
        }
        state_done = 1;
    }

    /* Record UID ONLY after requested cloud pulls succeed so post-reset recovery is never skipped after offline failures. */
    if (!uid_synced && target_uid > 0 && !is_sync_cancelled() &&
        (do_books || do_state) && (!do_books || metadata_ok) && (!do_state || state_pull_ok)) {
        sqlite3 *udb = NULL;
        if (sqlite3_open_v2(explorer_path, &udb, SQLITE_OPEN_READWRITE, NULL) == SQLITE_OK && udb) {
            sqlite3_busy_timeout(udb, 3000);
            if (sqlite3_exec(udb, "BEGIN IMMEDIATE", NULL, NULL, NULL) == SQLITE_OK) {
                save_explorer_uid_to_db(udb, target_uid);
                sqlite3_exec(udb, "COMMIT", NULL, NULL, NULL);
            }
            sqlite3_close(udb);
        }
        save_cursor_to_readstat("explorer_sync_uid", target_uid);
        if (books_need_full_pull && (!do_books || !metadata_ok)) {
            save_cursor_to_readstat("books_need_full_pull", 1);
        }
        uid_synced = 1;
    }

    if (do_books && metadata_ok && !is_sync_cancelled()) {
        report_stage(cb, stage_books, stage_total, "Sync Book Metadata", 100, "Completed");
    }

    if (do_cleanup && !is_sync_cancelled()) {
        report_stage(cb, stage_cleanup, stage_total, "Cleanup", 80, "Cleaning system folders...");
        out->system_folders_cleaned = clean_system_folders(storage_root);
        report_stage(cb, stage_cleanup, stage_total, "Cleanup", 100, "Completed");
    }

    if (do_covers && metadata_ok && !is_sync_cancelled()) {
        int start_pct = do_books ? 1 : 25;
        if (do_books && books_start_since != 0) {
            fixer_book_list cover_books;
            memset(&cover_books, 0, sizeof(cover_books));
            long long covers_cursor = 0;
            if (cf_pull_all_books(&http_sess, explorer_path, url, token,
                                  0, 1, explorer_reset, cb, stage_covers, stage_total,
                                  &cover_books, &covers_cursor, NULL, NULL)) {
                out->covers_downloaded = download_missing_covers_batch(&cover_books, cb, stage_covers, stage_total, start_pct);
                if (!is_sync_cancelled() && covers_cursor > 0) {
                    long long prev_cov = explorer_reset ? 0 : load_cursor_from_readstat("sync_cursor_covers");
                    if (covers_cursor > prev_cov)
                        save_cursor_to_readstat("sync_cursor_covers", covers_cursor);
                }
            } else {
                out->covers_downloaded = download_missing_covers_batch(&books, cb, stage_covers, stage_total, start_pct);
            }
            free_book_list(&cover_books);
        } else {
            out->covers_downloaded = download_missing_covers_batch(&books, cb, stage_covers, stage_total, start_pct);
            if (!is_sync_cancelled() && d1_books_cursor > 0) {
                long long prev_cov = explorer_reset ? 0 : load_cursor_from_readstat("sync_cursor_covers");
                if (d1_books_cursor > prev_cov)
                    save_cursor_to_readstat("sync_cursor_covers", d1_books_cursor);
            }
        }
    }
    if (have_http_sess) cf_http_session_close(&http_sess);
    free_book_list(&books);

    int was_cancelled = is_sync_cancelled();
    report_prog(cb, 100, was_cancelled ? "Sync & Maintenance\nCancelled" : "Sync & Maintenance\nCompleted");

    {
        char *p = out->message;
        size_t rem = sizeof(out->message);
        int wrote = 0;
        if (state_done) {
            int n = snprintf(p, rem, "Positions & stats synced\n");
            if (n > 0 && (size_t)n < rem) { p += n; rem -= (size_t)n; wrote++; }
            if (out->progress_fixed > 0) {
                n = snprintf(p, rem, "Reading progress restored: %d\n", out->progress_fixed);
                if (n > 0 && (size_t)n < rem) { p += n; rem -= (size_t)n; wrote++; }
            }
            if (!push_ok) {
                n = snprintf(p, rem, "Warning: remote sync push incomplete\n");
                if (n > 0 && (size_t)n < rem) { p += n; rem -= (size_t)n; wrote++; }
            }
        }
        if (do_books) {
            int n = metadata_ok
                ? snprintf(p, rem, "Books updated: %d\n", out->books_updated)
                : snprintf(p, rem, "Metadata failed: %s\n", metadata_err);
            if (n > 0 && (size_t)n < rem) { p += n; rem -= (size_t)n; wrote++; }
        }
        if (do_cleanup) {
            int n = snprintf(p, rem, "Ghost books removed: %d\n", out->ghost_books_cleaned);
            if (n > 0 && (size_t)n < rem) { p += n; rem -= (size_t)n; wrote++; }
            if (out->system_folders_cleaned > 0) {
                n = snprintf(p, rem, "Temp folders cleaned: %d\n", out->system_folders_cleaned);
                if (n > 0 && (size_t)n < rem) { p += n; rem -= (size_t)n; wrote++; }
            }
        }
        if (do_covers) {
            int n = metadata_ok
                ? snprintf(p, rem,
                           was_cancelled ? "Covers downloaded: %d (cancelled)\n"
                                         : "Covers downloaded: %d\n",
                           out->covers_downloaded)
                : snprintf(p, rem, "Covers failed: %s\n", metadata_err);
            if (n > 0 && (size_t)n < rem) { p += n; rem -= (size_t)n; wrote++; }
        }
        if (wrote > 0 && p > out->message && p[-1] == '\n') {
            p[-1] = '\0';
        } else if (wrote == 0) {
            set_msg(out, "Sync finished with no changes.");
        }
    }
    return 0;
}

static int download_url_to_file_ex(void *curl,
                                   int (*easy_setopt)(void *, int, ...),
                                   int (*easy_perform)(void *),
                                   int (*easy_getinfo)(void *, int, ...),
                                   void (*easy_reset)(void *),
                                   const char *url, const char *out_path)
{
    enum {
        OPT_WRITEDATA = 10001,
        OPT_URL = 10002,
        OPT_USERAGENT = 10018,
        OPT_XFERINFODATA = 10057,
        OPT_WRITEFUNCTION = 20011,
        OPT_XFERINFOFUNCTION = 20219,
        OPT_NOPROGRESS = 43,
        OPT_FOLLOWLOCATION = 52,
        OPT_TIMEOUT = 13,
        OPT_CONNECTTIMEOUT = 78,
        OPT_SSL_VERIFYPEER = 64,
        OPT_SSL_VERIFYHOST = 81,
        OPT_NOSIGNAL = 99,
        INFO_RESPONSE_CODE = 0x200002
    };

    if (!curl || !easy_setopt || !easy_perform || !url || !out_path) return 0;
    if (easy_reset) easy_reset(curl);

    curl_buf buf;
    memset(&buf, 0, sizeof(buf));
    easy_setopt(curl, OPT_URL, url);
    easy_setopt(curl, OPT_USERAGENT, "MyLibSync/1.0");
    easy_setopt(curl, OPT_FOLLOWLOCATION, 1L);
    easy_setopt(curl, OPT_WRITEFUNCTION, curl_write_cb);
    easy_setopt(curl, OPT_WRITEDATA, &buf);
    easy_setopt(curl, OPT_CONNECTTIMEOUT, 6L);
    easy_setopt(curl, OPT_TIMEOUT, 12L);
    easy_setopt(curl, OPT_SSL_VERIFYPEER, 1L);
    easy_setopt(curl, OPT_SSL_VERIFYHOST, 2L);
    easy_setopt(curl, OPT_NOSIGNAL, 1L);
    easy_setopt(curl, OPT_NOPROGRESS, 0L);
    easy_setopt(curl, OPT_XFERINFOFUNCTION, sync_xferinfo_cb);
    easy_setopt(curl, OPT_XFERINFODATA, NULL);

    int res = easy_perform(curl);
    long http_code = 200;
    if (res == 0 && easy_getinfo) {
        easy_getinfo(curl, INFO_RESPONSE_CODE, &http_code);
    }

    if (res != 0 || http_code < 200 || http_code >= 300 || buf.overflow || !buf.data || buf.size < 64) {
        free(buf.data);
        return 0;
    }

    char tmp[1024];
    snprintf(tmp, sizeof(tmp), "%s.tmp", out_path);

    /* Always decode JPEG & PNG to 8-bit grayscale (compositing alpha on white).
       Preserve original aspect ratio without cropping; only downscale if taller than 656px. */
    int ok = 0;
    int iw = 0, ih = 0, ic = 0;
    unsigned char *ga = stbi_load_from_memory(
        (const unsigned char *)buf.data, (int)buf.size, &iw, &ih, &ic, 2);
    if (ga && iw > 0 && ih > 0) {
        size_t npix = (size_t)iw * (size_t)ih;
        unsigned char *gray = (unsigned char *)malloc(npix);
        if (gray) {
            size_t pi;
            for (pi = 0; pi < npix; ++pi) {
                unsigned int g = ga[pi * 2];
                unsigned int a = ga[pi * 2 + 1];
                gray[pi] = (unsigned char)((g * a + 255U * (255U - a) + 127U) / 255U);
            }
            const int max_h = 656;
            if (ih <= max_h) {
                ok = stbi_write_png(tmp, iw, ih, 1, gray, iw);
            } else {
                int dst_h = max_h;
                int dst_w = (int)(((long long)iw * dst_h + ih / 2) / ih);
                if (dst_w < 1) dst_w = 1;
                unsigned char *dst = (unsigned char *)malloc((size_t)dst_w * (size_t)dst_h);
                if (dst) {
                    int dy, dx;
                    for (dy = 0; dy < dst_h; ++dy) {
                        int sy_fp = (int)(((long long)dy * ih * 256) / dst_h);
                        int sy0 = sy_fp >> 8;
                        int fy = sy_fp & 255;
                        int sy1;
                        const unsigned char *row0;
                        const unsigned char *row1;
                        unsigned char *drow;
                        if (sy0 >= ih) sy0 = ih - 1;
                        sy1 = (sy0 + 1 < ih) ? sy0 + 1 : sy0;
                        row0 = gray + (size_t)sy0 * (size_t)iw;
                        row1 = gray + (size_t)sy1 * (size_t)iw;
                        drow = dst + (size_t)dy * (size_t)dst_w;
                        for (dx = 0; dx < dst_w; ++dx) {
                            int sx_fp = (int)(((long long)dx * iw * 256) / dst_w);
                            int sx0 = sx_fp >> 8;
                            int fx = sx_fp & 255;
                            int sx1, top, bot;
                            if (sx0 >= iw) sx0 = iw - 1;
                            sx1 = (sx0 + 1 < iw) ? sx0 + 1 : sx0;
                            top = row0[sx0] * (256 - fx) + row0[sx1] * fx;
                            bot = row1[sx0] * (256 - fx) + row1[sx1] * fx;
                            drow[dx] = (unsigned char)((top * (256 - fy) + bot * fy) >> 16);
                        }
                    }
                    ok = stbi_write_png(tmp, dst_w, dst_h, 1, dst, dst_w);
                    free(dst);
                }
            }
            free(gray);
        }
        stbi_image_free(ga);
    } else {
        /* Rare fallback: keep valid PNG bytes if stb could not decode it. */
        int is_png = (buf.size >= 8 &&
                      (unsigned char)buf.data[0] == 0x89 &&
                      buf.data[1] == 'P' && buf.data[2] == 'N' && buf.data[3] == 'G');
        if (is_png) {
            FILE *fp = fopen(tmp, "wb");
            if (fp) {
                size_t wr = fwrite(buf.data, 1, buf.size, fp);
                int disk_ok = (wr == buf.size && fflush(fp) == 0 && fsync(fileno(fp)) == 0);
                if (fclose(fp) != 0) disk_ok = 0;
                ok = disk_ok;
            }
        }
    }
    free(buf.data);
    if (!ok) {
        unlink(tmp);
        return 0;
    }
    if (rename(tmp, out_path) != 0) {
        unlink(tmp);
        return 0;
    }
    return 1;
}

typedef struct {
    bs_db_fix_progress_cb cb;
    int last_pct;
} gdrive_prog_ctx;

static int gdrive_xferinfo_cb(void *clientp, long long dltotal, long long dlnow,
                              long long ultotal, long long ulnow)
{
    (void)ultotal;
    (void)ulnow;
    if (is_sync_cancelled()) return 1;
    gdrive_prog_ctx *ctx = (gdrive_prog_ctx *)clientp;
    if (ctx && ctx->cb && dltotal > 0) {
        int pct = (int)((dlnow * 100LL) / dltotal);
        if (pct < 0) pct = 0;
        if (pct > 100) pct = 100;
        if (pct - ctx->last_pct >= 5 || pct == 100) {
            ctx->last_pct = pct;
            ctx->cb(pct, "Downloading from Google Drive...");
        }
    }
    return 0;
}

static size_t gdrive_file_write_cb(void *ptr, size_t size, size_t nmemb, void *userdata)
{
    FILE *fp = (FILE *)userdata;
    return fwrite(ptr, size, nmemb, fp);
}

static int parse_json_str_field(sqlite3 *mem, const char *json, const char *expr,
                                char *out, size_t out_sz)
{
    if (!json || !expr || !out || out_sz == 0) return 0;
    out[0] = '\0';
    sqlite3_stmt *st = NULL;
    char sql[160];
    snprintf(sql, sizeof(sql), "SELECT IFNULL(json_extract(?1, '%s'), '')", expr);
    if (sqlite3_prepare_v2(mem, sql, -1, &st, NULL) == SQLITE_OK) {
        sqlite3_bind_text(st, 1, json, -1, SQLITE_STATIC);
        if (sqlite3_step(st) == SQLITE_ROW) {
            const char *v = (const char *)sqlite3_column_text(st, 0);
            if (v && *v) {
                snprintf(out, out_sz, "%s", v);
            }
        }
        sqlite3_finalize(st);
    }
    return out[0] != '\0';
}

static pthread_mutex_t g_gd_tok_mu = PTHREAD_MUTEX_INITIALIZER;
static char g_gd_access_token[2048] = "";
static char g_gd_refresh_key[512] = "";
static long long g_gd_token_exp_mono = 0;

static long long mono_now_sec(void)
{
#ifdef CLOCK_MONOTONIC
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) == 0)
        return (long long)ts.tv_sec;
#endif
    return (long long)time(NULL);
}

static void gdrive_clear_cached_token(void)
{
    pthread_mutex_lock(&g_gd_tok_mu);
    g_gd_access_token[0] = '\0';
    g_gd_refresh_key[0] = '\0';
    g_gd_token_exp_mono = 0;
    pthread_mutex_unlock(&g_gd_tok_mu);
}

static int gdrive_get_cached_token(const char *refresh_key, char *out, size_t out_sz)
{
    int hit = 0;
    long long now = mono_now_sec();
    pthread_mutex_lock(&g_gd_tok_mu);
    if (g_gd_access_token[0] && refresh_key &&
        strcmp(g_gd_refresh_key, refresh_key) == 0 &&
        now < g_gd_token_exp_mono) {
        snprintf(out, out_sz, "%s", g_gd_access_token);
        hit = 1;
    }
    pthread_mutex_unlock(&g_gd_tok_mu);
    return hit;
}

static int gdrive_refresh_access_token(cf_http_session *sess, sqlite3 *mem,
                                       const char *gd_id, const char *gd_secret,
                                       const char *gd_refresh,
                                       char *access_token, size_t tok_sz)
{
    enum {
        OPT_WRITEDATA = 10001,
        OPT_URL = 10002,
        OPT_POSTFIELDS = 10015,
        OPT_WRITEFUNCTION = 20011,
        OPT_POST = 47,
        OPT_TIMEOUT = 13,
        OPT_CONNECTTIMEOUT = 78,
        OPT_SSL_VERIFYPEER = 64,
        OPT_SSL_VERIFYHOST = 81,
        OPT_NOSIGNAL = 99
    };

    access_token[0] = '\0';
    char enc_id[512], enc_sec[512], enc_ref[1024];
    {
        const char *srcs[3] = {gd_id, gd_secret, gd_refresh};
        char *dsts[3] = {enc_id, enc_sec, enc_ref};
        size_t caps[3] = {sizeof(enc_id), sizeof(enc_sec), sizeof(enc_ref)};
        static const char *hx = "0123456789ABCDEF";
        for (int k = 0; k < 3; ++k) {
            const char *s = srcs[k];
            char *d = dsts[k];
            size_t cap = caps[k], j = 0;
            for (; *s && j + 4 < cap; ++s) {
                unsigned char c = (unsigned char)*s;
                if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
                    d[j++] = (char)c;
                } else {
                    d[j++] = '%';
                    d[j++] = hx[(c >> 4) & 0xF];
                    d[j++] = hx[c & 0xF];
                }
            }
            d[j] = '\0';
        }
    }
    char post_body[2200];
    int pb_n = snprintf(post_body, sizeof(post_body),
                        "grant_type=refresh_token&client_id=%s&client_secret=%s&refresh_token=%s",
                        enc_id, enc_sec, enc_ref);
    if (pb_n < 0 || (size_t)pb_n >= sizeof(post_body)) return 0;

    if (sess->easy_reset) {
        sess->easy_reset(sess->curl);
    } else {
        sess->easy_cleanup(sess->curl);
        sess->curl = sess->easy_init();
        if (!sess->curl) return 0;
    }

    curl_buf tok_buf;
    memset(&tok_buf, 0, sizeof(tok_buf));
    sess->easy_setopt(sess->curl, OPT_URL, "https://oauth2.googleapis.com/token");
    sess->easy_setopt(sess->curl, OPT_POST, 1L);
    sess->easy_setopt(sess->curl, OPT_POSTFIELDS, post_body);
    sess->easy_setopt(sess->curl, OPT_WRITEFUNCTION, curl_write_cb);
    sess->easy_setopt(sess->curl, OPT_WRITEDATA, &tok_buf);
    sess->easy_setopt(sess->curl, OPT_CONNECTTIMEOUT, 10L);
    sess->easy_setopt(sess->curl, OPT_TIMEOUT, 20L);
    sess->easy_setopt(sess->curl, OPT_SSL_VERIFYPEER, 1L);
    sess->easy_setopt(sess->curl, OPT_SSL_VERIFYHOST, 2L);
    sess->easy_setopt(sess->curl, OPT_NOSIGNAL, 1L);
    int trc = sess->easy_perform(sess->curl);

    long ttl = 3000;
    if (trc == 0 && tok_buf.data && tok_buf.size > 0) {
        parse_json_str_field(mem, tok_buf.data, "$.access_token", access_token, tok_sz);
        sqlite3_stmt *est = NULL;
        if (sqlite3_prepare_v2(mem, "SELECT IFNULL(json_extract(?1, '$.expires_in'), 0)",
                               -1, &est, NULL) == SQLITE_OK && est) {
            sqlite3_bind_text(est, 1, tok_buf.data, -1, SQLITE_STATIC);
            if (sqlite3_step(est) == SQLITE_ROW) {
                long ex = (long)sqlite3_column_int64(est, 0);
                if (ex > 180) {
                    ttl = ex - 120;
                    if (ttl > 3000) ttl = 3000;
                }
            }
            sqlite3_finalize(est);
        }
    }
    free(tok_buf.data);

    if (!access_token[0]) return 0;

    pthread_mutex_lock(&g_gd_tok_mu);
    snprintf(g_gd_access_token, sizeof(g_gd_access_token), "%s", access_token);
    snprintf(g_gd_refresh_key, sizeof(g_gd_refresh_key), "%s", gd_refresh);
    g_gd_token_exp_mono = mono_now_sec() + ttl;
    pthread_mutex_unlock(&g_gd_tok_mu);
    return 1;
}

int bs_download_book_from_gdrive(const char *config_path,
                                 const char *fast_hash,
                                 const char *title,
                                 const char *out_path,
                                 bs_db_fix_progress_cb cb,
                                 char *msg_out, int msg_sz)
{
    if (!config_path || !out_path || !*out_path) {
        if (msg_out && msg_sz > 0) snprintf(msg_out, msg_sz, "Invalid path");
        return -1;
    }

    char *cfg_json = NULL;
    size_t cfg_sz = 0;
    if (!read_text_file(config_path, &cfg_json, &cfg_sz)) {
        if (msg_out && msg_sz > 0) snprintf(msg_out, msg_sz, "Config not found");
        return -1;
    }

    sqlite3 *mem = NULL;
    if (sqlite3_open(":memory:", &mem) != SQLITE_OK) {
        if (mem) sqlite3_close(mem);
        free(cfg_json);
        return -1;
    }

    char url[512] = "", token[512] = "";
    char gd_id[256] = "", gd_secret[256] = "", gd_refresh[512] = "";
    int cfg_ok = parse_d1_config_json(mem, cfg_json, url, token);
    parse_json_str_field(mem, cfg_json, "$.GOOGLE_DRIVE_CLIENT_ID", gd_id, sizeof(gd_id));
    parse_json_str_field(mem, cfg_json, "$.GOOGLE_DRIVE_CLIENT_SECRET", gd_secret, sizeof(gd_secret));
    parse_json_str_field(mem, cfg_json, "$.GOOGLE_DRIVE_REFRESH_TOKEN", gd_refresh, sizeof(gd_refresh));
    free(cfg_json);

    if (!cfg_ok || !gd_id[0] || !gd_secret[0] || !gd_refresh[0]) {
        sqlite3_close(mem);
        if (msg_out && msg_sz > 0) snprintf(msg_out, msg_sz, "Missing GDrive/Sync config");
        return -1;
    }

    /* Reuse one CURL easy handle across Worker lookup, OAuth refresh, and Drive download. */
    cf_http_session sess;
    if (!cf_http_session_init(&sess)) {
        sqlite3_close(mem);
        if (msg_out && msg_sz > 0) snprintf(msg_out, msg_sz, "curl init failed");
        return -1;
    }

    report_prog(cb, 2, "Looking up GDrive file ID...");
    char drive_id[256] = "";
    long http_code = -1;
    int got_resp = 0;
    if (fast_hash && strlen(fast_hash) == 32) {
        char book_url[768];
        snprintf(book_url, sizeof(book_url), "%s/books/%s", url, fast_hash);
        char *resp = cf_http_request_sess(&sess, book_url, token, NULL, &http_code);
        if (resp) {
            got_resp = 1;
            parse_json_str_field(mem, resp, "$.item.drive_file_id", drive_id, sizeof(drive_id));
            free(resp);
        }
    }
    (void)title;

    if (!drive_id[0]) {
        cf_http_session_close(&sess);
        sqlite3_close(mem);
        if (msg_out && msg_sz > 0) {
            if (!got_resp && http_code == 404)
                snprintf(msg_out, msg_sz, "Book not found on sync server");
            else if (!got_resp && http_code == 401)
                snprintf(msg_out, msg_sz, "Sync auth failed (check token)");
            else if (!got_resp)
                snprintf(msg_out, msg_sz, "Cannot reach sync server");
            else
                snprintf(msg_out, msg_sz, "No drive_file_id on sync server");
        }
        return -1;
    }

    /* Step 1: Reuse cached access_token or exchange refresh_token */
    char access_token[2048] = "";
    int used_cached_token = gdrive_get_cached_token(gd_refresh, access_token, sizeof(access_token));
    if (!used_cached_token) {
        report_prog(cb, 5, "Authenticating with Google Drive...");
        if (!gdrive_refresh_access_token(&sess, mem, gd_id, gd_secret, gd_refresh,
                                         access_token, sizeof(access_token))) {
            cf_http_session_close(&sess);
            sqlite3_close(mem);
            if (msg_out && msg_sz > 0) snprintf(msg_out, msg_sz, "GDrive auth failed");
            return -1;
        }
    }

    /* Step 2: Stream file from Google Drive API v3 to disk (retry once on 401 if cached token expired) */
    {
        char dir_buf[1024];
        snprintf(dir_buf, sizeof(dir_buf), "%s", out_path);
        char *sl = strrchr(dir_buf, '/');
        if (sl) {
            if (sl == dir_buf) dir_buf[1] = '\0';
            else *sl = '\0';
        } else {
            snprintf(dir_buf, sizeof(dir_buf), ".");
        }
        struct statvfs sv;
        if (statvfs(dir_buf, &sv) == 0) {
            unsigned long long avail = (unsigned long long)sv.f_bavail * (unsigned long long)sv.f_frsize;
            if (avail < 20ULL * 1024ULL * 1024ULL) {
                cf_http_session_close(&sess);
                sqlite3_close(mem);
                if (msg_out && msg_sz > 0) snprintf(msg_out, msg_sz, "Not enough storage space");
                return -1;
            }
        }
    }

    enum {
        OPT_WRITEDATA = 10001,
        OPT_URL = 10002,
        OPT_USERAGENT = 10018,
        OPT_HTTPHEADER = 10023,
        OPT_WRITEFUNCTION = 20011,
        OPT_XFERINFOFUNCTION = 20219,
        OPT_XFERINFODATA = 10057,
        OPT_NOPROGRESS = 43,
        OPT_FOLLOWLOCATION = 52,
        OPT_TIMEOUT = 13,
        OPT_CONNECTTIMEOUT = 78,
        OPT_SSL_VERIFYPEER = 64,
        OPT_SSL_VERIFYHOST = 81,
        OPT_NOSIGNAL = 99,
        INFO_RESPONSE_CODE = 0x200002
    };

    char enc_drive_id[512];
    {
        static const char *hx = "0123456789ABCDEF";
        size_t j = 0;
        for (const char *s = drive_id; *s && j + 4 < sizeof(enc_drive_id); ++s) {
            unsigned char c = (unsigned char)*s;
            if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
                enc_drive_id[j++] = (char)c;
            } else {
                enc_drive_id[j++] = '%';
                enc_drive_id[j++] = hx[(c >> 4) & 0xF];
                enc_drive_id[j++] = hx[c & 0xF];
            }
        }
        enc_drive_id[j] = '\0';
    }

    char tmp[1024];
    snprintf(tmp, sizeof(tmp), "%s.tmp", out_path);
    char dl_url[768];
    snprintf(dl_url, sizeof(dl_url),
             "https://www.googleapis.com/drive/v3/files/%s?alt=media", enc_drive_id);

    int drc = -1;
    long dl_http_code = 0;
    int disk_write_ok = 1;
    for (int attempt = 0; attempt < 2; ++attempt) {
        FILE *fp = fopen(tmp, "wb");
        if (!fp) {
            cf_http_session_close(&sess);
            sqlite3_close(mem);
            if (msg_out && msg_sz > 0) snprintf(msg_out, msg_sz, "Cannot write file");
            return -1;
        }
        setvbuf(fp, NULL, _IOFBF, 32768);

        if (sess.easy_reset) {
            sess.easy_reset(sess.curl);
        } else {
            sess.easy_cleanup(sess.curl);
            sess.curl = sess.easy_init();
            if (!sess.curl) {
                fclose(fp);
                unlink(tmp);
                cf_http_session_close(&sess);
                sqlite3_close(mem);
                if (msg_out && msg_sz > 0) snprintf(msg_out, msg_sz, "curl init failed");
                return -1;
            }
        }

        char auth_hdr[2200];
        snprintf(auth_hdr, sizeof(auth_hdr), "Authorization: Bearer %s", access_token);
        void *headers = sess.slist_append(NULL, auth_hdr);
        gdrive_prog_ctx pctx;
        pctx.cb = cb;
        pctx.last_pct = 0;

        sess.easy_setopt(sess.curl, OPT_URL, dl_url);
        sess.easy_setopt(sess.curl, OPT_USERAGENT, "MyLibSync/1.0");
        sess.easy_setopt(sess.curl, OPT_HTTPHEADER, headers);
        sess.easy_setopt(sess.curl, OPT_FOLLOWLOCATION, 1L);
        sess.easy_setopt(sess.curl, OPT_WRITEFUNCTION, gdrive_file_write_cb);
        sess.easy_setopt(sess.curl, OPT_WRITEDATA, fp);
        sess.easy_setopt(sess.curl, OPT_NOPROGRESS, 0L);
        sess.easy_setopt(sess.curl, OPT_XFERINFOFUNCTION, gdrive_xferinfo_cb);
        sess.easy_setopt(sess.curl, OPT_XFERINFODATA, &pctx);
        sess.easy_setopt(sess.curl, OPT_CONNECTTIMEOUT, 15L);
        sess.easy_setopt(sess.curl, OPT_TIMEOUT, 120L);
        sess.easy_setopt(sess.curl, OPT_SSL_VERIFYPEER, 1L);
        sess.easy_setopt(sess.curl, OPT_SSL_VERIFYHOST, 2L);
        sess.easy_setopt(sess.curl, OPT_NOSIGNAL, 1L);

        drc = sess.easy_perform(sess.curl);
        dl_http_code = 0;
        if (drc == 0 && sess.easy_getinfo) {
            sess.easy_getinfo(sess.curl, INFO_RESPONSE_CODE, &dl_http_code);
        }
        disk_write_ok = (fflush(fp) == 0 && fsync(fileno(fp)) == 0);
        if (fclose(fp) != 0) disk_write_ok = 0;
        sess.slist_free(headers);

        if (attempt == 0 && used_cached_token && dl_http_code == 401) {
            unlink(tmp);
            gdrive_clear_cached_token();
            used_cached_token = 0;
            report_prog(cb, 5, "Refreshing Google Drive token...");
            if (!gdrive_refresh_access_token(&sess, mem, gd_id, gd_secret, gd_refresh,
                                             access_token, sizeof(access_token))) {
                cf_http_session_close(&sess);
                sqlite3_close(mem);
                if (msg_out && msg_sz > 0) snprintf(msg_out, msg_sz, "GDrive auth failed");
                return -1;
            }
            continue;
        }
        break;
    }

    cf_http_session_close(&sess);
    sqlite3_close(mem);

    struct stat st_out;
    if (!disk_write_ok) {
        unlink(tmp);
        if (msg_out && msg_sz > 0) snprintf(msg_out, msg_sz, "Disk write failed");
        return -1;
    }
    if (drc != 0 || dl_http_code < 200 || dl_http_code >= 300 || stat(tmp, &st_out) != 0 || st_out.st_size < 128) {
        unlink(tmp);
        if (msg_out && msg_sz > 0) {
            if (drc == 0 && (dl_http_code < 200 || dl_http_code >= 300))
                snprintf(msg_out, msg_sz, "GDrive returned HTTP %ld", dl_http_code);
            else
                snprintf(msg_out, msg_sz, "GDrive download failed");
        }
        return -1;
    }
    if (rename(tmp, out_path) != 0) {
        unlink(tmp);
        if (msg_out && msg_sz > 0) snprintf(msg_out, msg_sz, "Save failed");
        return -1;
    }
    if (msg_out && msg_sz > 0) snprintf(msg_out, msg_sz, "Downloaded");
    return 0;
}

static int download_url_to_file(const char *url, const char *out_path)
{
    void *lib = get_libcurl_cached();
    if (!lib) return 0;

    typedef void *(*init_fn)(void);
    typedef int (*setopt_fn)(void *, int, ...);
    typedef int (*perform_fn)(void *);
    typedef int (*getinfo_fn)(void *, int, ...);
    typedef void (*reset_fn)(void *);
    typedef void (*cleanup_fn)(void *);

    init_fn easy_init = (init_fn)dlsym(lib, "curl_easy_init");
    setopt_fn easy_setopt = (setopt_fn)dlsym(lib, "curl_easy_setopt");
    perform_fn easy_perform = (perform_fn)dlsym(lib, "curl_easy_perform");
    getinfo_fn easy_getinfo = (getinfo_fn)dlsym(lib, "curl_easy_getinfo");
    reset_fn easy_reset = (reset_fn)dlsym(lib, "curl_easy_reset");
    cleanup_fn easy_cleanup = (cleanup_fn)dlsym(lib, "curl_easy_cleanup");
    if (!easy_init || !easy_setopt || !easy_perform || !easy_cleanup) {
        return 0;
    }
    void *curl = easy_init();
    if (!curl) {
        return 0;
    }
    int ok = download_url_to_file_ex(curl, easy_setopt, easy_perform, easy_getinfo, easy_reset, url, out_path);
    easy_cleanup(curl);
    return ok;
}

int bs_download_cover_from_cloud(const char *config_path,
                                 const char *fast_hash,
                                 const char *title,
                                 const char *out_path,
                                 char *msg_out, int msg_sz)
{
    if (!config_path || !out_path || !*out_path) {
        if (msg_out && msg_sz > 0) snprintf(msg_out, msg_sz, "Invalid path");
        return -1;
    }

    char *cfg_json = NULL;
    size_t cfg_sz = 0;
    if (!read_text_file(config_path, &cfg_json, &cfg_sz)) {
        if (msg_out && msg_sz > 0) snprintf(msg_out, msg_sz, "Config not found");
        return -1;
    }

    sqlite3 *mem = NULL;
    if (sqlite3_open(":memory:", &mem) != SQLITE_OK) {
        if (mem) sqlite3_close(mem);
        free(cfg_json);
        return -1;
    }

    char url[512] = "", token[512] = "";
    if (!parse_d1_config_json(mem, cfg_json, url, token)) {
        free(cfg_json);
        sqlite3_close(mem);
        if (msg_out && msg_sz > 0) snprintf(msg_out, msg_sz, "Invalid sync config");
        return -1;
    }
    free(cfg_json);

    char cover_url[1024] = "";
    long http_code = -1;
    int got_resp = 0;
    if (fast_hash && strlen(fast_hash) == 32) {
        char book_url[768];
        snprintf(book_url, sizeof(book_url), "%s/books/%s", url, fast_hash);
        char *resp = cf_http_request(book_url, token, NULL, &http_code);
        if (resp) {
            got_resp = 1;
            parse_json_str_field(mem, resp, "$.item.cover_image", cover_url, sizeof(cover_url));
            free(resp);
        }
    }
    (void)title;
    sqlite3_close(mem);

    if (strncmp(cover_url, "http", 4) != 0) {
        if (msg_out && msg_sz > 0) {
            if (!got_resp && http_code == 404)
                snprintf(msg_out, msg_sz, "Book not found on sync server");
            else if (!got_resp)
                snprintf(msg_out, msg_sz, "Cannot reach sync server");
            else
                snprintf(msg_out, msg_sz, "No cover_image on sync server");
        }
        return -1;
    }

    if (!download_url_to_file(cover_url, out_path)) {
        if (msg_out && msg_sz > 0) snprintf(msg_out, msg_sz, "Download failed");
        return -1;
    }
    if (msg_out && msg_sz > 0) snprintf(msg_out, msg_sz, "Cover updated");
    return 0;
}

int bs_apply_book_file_update(const char *explorer_path,
                              long long book_id,
                              const char *old_hash,
                              const char *new_hash)
{
    if (!explorer_path || !*explorer_path || book_id <= 0 || !new_hash || strlen(new_hash) != 32)
        return -1;

    char new_low[33];
    for (int i = 0; i < 32; ++i)
        new_low[i] = (char)tolower((unsigned char)new_hash[i]);
    new_low[32] = '\0';

    unsigned char hash_blob[16];
    for (int hi = 0; hi < 16; ++hi) {
        unsigned int bv = 0;
        if (sscanf(new_low + hi * 2, "%2x", &bv) != 1)
            return -1;
        hash_blob[hi] = (unsigned char)bv;
    }

    int old_in_use = 1;
    char old_low[33] = "";
    int have_old_diff = (old_hash && strlen(old_hash) == 32 && strcasecmp(old_hash, new_low) != 0);
    if (have_old_diff) {
        for (int i = 0; i < 32; ++i)
            old_low[i] = (char)tolower((unsigned char)old_hash[i]);
        old_low[32] = '\0';
    }

    sqlite3 *db = NULL;
    if (sqlite3_open_v2(explorer_path, &db, SQLITE_OPEN_READWRITE, NULL) != SQLITE_OK || !db) {
        if (db) sqlite3_close(db);
        return -1;
    }
    sqlite3_busy_timeout(db, 3000);
    int db_ok = 0;
    if (sqlite3_exec(db, "BEGIN IMMEDIATE", NULL, NULL, NULL) == SQLITE_OK) {
        db_ok = 1;
        sqlite3_stmt *st = NULL;
        if (sqlite3_prepare_v2(db, "SELECT pending_fast_hash FROM books_impl WHERE id = ?1 LIMIT 1", -1, &st, NULL) == SQLITE_OK) {
            sqlite3_bind_int64(st, 1, book_id);
            if (sqlite3_step(st) == SQLITE_ROW) {
                const char *pend = (const char *)sqlite3_column_text(st, 0);
                if (pend && strlen(pend) == 32 && strcasecmp(pend, new_low) != 0) {
                    db_ok = 0;
                }
            }
            sqlite3_finalize(st);
        }
        if (db_ok && sqlite3_prepare_v2(db, "UPDATE files SET fast_hash = ?1 WHERE book_id = ?2", -1, &st, NULL) == SQLITE_OK) {
            sqlite3_bind_blob(st, 1, hash_blob, 16, SQLITE_TRANSIENT);
            sqlite3_bind_int64(st, 2, book_id);
            if (sqlite3_step(st) != SQLITE_DONE) db_ok = 0;
            sqlite3_finalize(st);
        } else { db_ok = 0; }

        unsigned char old_blob[16];
        int has_old_blob = (old_hash && strlen(old_hash) == 32 && parse_hex_blob16(old_hash, old_blob));
        if (db_ok) {
            if (has_old_blob && sqlite3_prepare_v2(db,
                    "DELETE FROM books_fast_hashes WHERE book_id = ?1 AND ((typeof(fast_hash)='blob' AND fast_hash = ?2) OR (typeof(fast_hash)='text' AND lower(fast_hash) = ?3))",
                    -1, &st, NULL) == SQLITE_OK) {
                char old_l[33];
                for (int i = 0; i < 32; ++i) old_l[i] = (char)tolower((unsigned char)old_hash[i]);
                old_l[32] = '\0';
                sqlite3_bind_int64(st, 1, book_id);
                sqlite3_bind_blob(st, 2, old_blob, 16, SQLITE_TRANSIENT);
                sqlite3_bind_text(st, 3, old_l, 32, SQLITE_TRANSIENT);
                if (sqlite3_step(st) != SQLITE_DONE) db_ok = 0;
                sqlite3_finalize(st);
            } else if (!has_old_blob && sqlite3_prepare_v2(db, "DELETE FROM books_fast_hashes WHERE book_id = ?1", -1, &st, NULL) == SQLITE_OK) {
                sqlite3_bind_int64(st, 1, book_id);
                if (sqlite3_step(st) != SQLITE_DONE) db_ok = 0;
                sqlite3_finalize(st);
            } else { db_ok = 0; }
        }
        if (db_ok && sqlite3_prepare_v2(db, "INSERT OR IGNORE INTO books_fast_hashes(fast_hash, book_id) VALUES(?1, ?2)", -1, &st, NULL) == SQLITE_OK) {
            sqlite3_bind_blob(st, 1, hash_blob, 16, SQLITE_TRANSIENT);
            sqlite3_bind_int64(st, 2, book_id);
            if (sqlite3_step(st) != SQLITE_DONE) db_ok = 0;
            sqlite3_finalize(st);
        } else { db_ok = 0; }
        if (db_ok && sqlite3_prepare_v2(db, "UPDATE books_impl SET pending_fast_hash = NULL WHERE id = ?1", -1, &st, NULL) == SQLITE_OK) {
            sqlite3_bind_int64(st, 1, book_id);
            if (sqlite3_step(st) != SQLITE_DONE) db_ok = 0;
            sqlite3_finalize(st);
        } else { db_ok = 0; }

        if (db_ok) {
            if (sqlite3_exec(db, "COMMIT", NULL, NULL, NULL) == SQLITE_OK) {
                if (have_old_diff) {
                    old_in_use = is_hash_referenced_in_db(db, old_low);
                }
            } else {
                sqlite3_exec(db, "ROLLBACK", NULL, NULL, NULL);
                db_ok = 0;
            }
        } else {
            sqlite3_exec(db, "ROLLBACK", NULL, NULL, NULL);
        }
    }
    sqlite3_close(db);
    if (!db_ok) return -1;

    if (have_old_diff) {
        sqlite3 *rs = NULL;
        if (sqlite3_open_v2("/mnt/ext1/system/pbreadstats/readstat.db", &rs, SQLITE_OPEN_READWRITE, NULL) == SQLITE_OK && rs) {
            sqlite3_busy_timeout(rs, 3000);
            ensure_readstat_ddl(rs);
            if (sqlite3_exec(rs, "BEGIN IMMEDIATE", NULL, NULL, NULL) == SQLITE_OK) {
                int rs_ok = 1;
                sqlite3_stmt *rst = NULL;
                if (sqlite3_prepare_v2(rs,
                        "INSERT INTO books(fast_hash, title, author, cover, cpage, npage, completed, completed_ts, last_seen, dirty)"
                        " SELECT ?1, title, author, '1' || ?1, cpage, npage, completed, completed_ts, last_seen, 1"
                        " FROM books WHERE fast_hash = ?2"
                        " ON CONFLICT(fast_hash) DO UPDATE SET"
                        "  cpage = CASE WHEN IFNULL(excluded.last_seen,0) > IFNULL(books.last_seen,0) THEN COALESCE(excluded.cpage, books.cpage)"
                        "               WHEN IFNULL(excluded.last_seen,0) = IFNULL(books.last_seen,0) AND excluded.cpage IS NOT NULL AND IFNULL(excluded.cpage,0) > IFNULL(books.cpage,0) THEN excluded.cpage"
                        "               ELSE books.cpage END,"
                        "  npage = CASE WHEN IFNULL(excluded.last_seen,0) > IFNULL(books.last_seen,0) AND IFNULL(excluded.npage,0) > 0 THEN excluded.npage ELSE COALESCE(books.npage, excluded.npage) END,"
                        "  completed = CASE WHEN IFNULL(excluded.last_seen,0) > IFNULL(books.last_seen,0) THEN excluded.completed ELSE books.completed END,"
                        "  completed_ts = CASE WHEN IFNULL(excluded.last_seen,0) > IFNULL(books.last_seen,0) THEN excluded.completed_ts ELSE books.completed_ts END,"
                        "  last_seen = MAX(IFNULL(books.last_seen,0), IFNULL(excluded.last_seen,0)),"
                        "  dirty = 1",
                        -1, &rst, NULL) == SQLITE_OK) {
                    sqlite3_bind_text(rst, 1, new_low, 32, SQLITE_TRANSIENT);
                    sqlite3_bind_text(rst, 2, old_low, 32, SQLITE_TRANSIENT);
                    if (sqlite3_step(rst) != SQLITE_DONE) rs_ok = 0;
                    sqlite3_finalize(rst);
                } else { rs_ok = 0; }
                if (rs_ok && strcmp(old_low, new_low) != 0) {
                    if (sqlite3_prepare_v2(rs, "DELETE FROM books WHERE fast_hash = ?1", -1, &rst, NULL) == SQLITE_OK) {
                        sqlite3_bind_text(rst, 1, old_low, 32, SQLITE_TRANSIENT);
                        if (sqlite3_step(rst) != SQLITE_DONE) rs_ok = 0;
                        sqlite3_finalize(rst);
                    } else { rs_ok = 0; }
                }
                if (rs_ok && sqlite3_prepare_v2(rs,
                        "INSERT INTO sessions(fast_hash, start_time, end_time, active_seconds, pages_start, pages_end, recovered, sleep_end, pages_read, dirty)"
                        " SELECT ?1, start_time, end_time, active_seconds, pages_start, pages_end, recovered, sleep_end, pages_read, 1"
                        " FROM sessions WHERE fast_hash = ?2"
                        " ON CONFLICT(fast_hash, start_time) DO UPDATE SET"
                        "  end_time = MAX(sessions.end_time, excluded.end_time),"
                        "  active_seconds = MAX(sessions.active_seconds, excluded.active_seconds),"
                        "  pages_start = COALESCE(sessions.pages_start, excluded.pages_start),"
                        "  pages_end = CASE WHEN excluded.end_time >= sessions.end_time THEN excluded.pages_end ELSE sessions.pages_end END,"
                        "  recovered = MIN(sessions.recovered, excluded.recovered),"
                        "  pages_read = MAX(sessions.pages_read, excluded.pages_read),"
                        "  dirty = 1",
                        -1, &rst, NULL) == SQLITE_OK) {
                    sqlite3_bind_text(rst, 1, new_low, 32, SQLITE_TRANSIENT);
                    sqlite3_bind_text(rst, 2, old_low, 32, SQLITE_TRANSIENT);
                    if (sqlite3_step(rst) != SQLITE_DONE) rs_ok = 0;
                    sqlite3_finalize(rst);
                } else { rs_ok = 0; }
                if (rs_ok && strcmp(old_low, new_low) != 0) {
                    if (sqlite3_prepare_v2(rs, "DELETE FROM sessions WHERE fast_hash = ?1", -1, &rst, NULL) == SQLITE_OK) {
                        sqlite3_bind_text(rst, 1, old_low, 32, SQLITE_TRANSIENT);
                        if (sqlite3_step(rst) != SQLITE_DONE) rs_ok = 0;
                        sqlite3_finalize(rst);
                    } else { rs_ok = 0; }
                }
                if (rs_ok && strcmp(old_low, new_low) != 0) {
                    long long now_ts = (long long)time(NULL);
                    if (sqlite3_prepare_v2(rs,
                            "UPDATE retired_hashes SET new_hash = ?1, ts = ?3, dirty = 1 WHERE lower(new_hash) = ?2",
                            -1, &rst, NULL) == SQLITE_OK) {
                        sqlite3_bind_text(rst, 1, new_low, 32, SQLITE_TRANSIENT);
                        sqlite3_bind_text(rst, 2, old_low, 32, SQLITE_TRANSIENT);
                        sqlite3_bind_int64(rst, 3, now_ts);
                        if (sqlite3_step(rst) != SQLITE_DONE) rs_ok = 0;
                        sqlite3_finalize(rst);
                    } else { rs_ok = 0; }
                    if (rs_ok && sqlite3_prepare_v2(rs,
                            "INSERT INTO retired_hashes(old_hash, new_hash, ts, dirty) VALUES(?1, ?2, ?3, 1)"
                            " ON CONFLICT(old_hash) DO UPDATE SET new_hash = excluded.new_hash, ts = excluded.ts, dirty = 1",
                            -1, &rst, NULL) == SQLITE_OK) {
                        sqlite3_bind_text(rst, 1, old_low, 32, SQLITE_TRANSIENT);
                        sqlite3_bind_text(rst, 2, new_low, 32, SQLITE_TRANSIENT);
                        sqlite3_bind_int64(rst, 3, now_ts);
                        if (sqlite3_step(rst) != SQLITE_DONE) rs_ok = 0;
                        sqlite3_finalize(rst);
                    } else { rs_ok = 0; }
                }
                if (rs_ok) {
                    if (sqlite3_exec(rs, "COMMIT", NULL, NULL, NULL) != SQLITE_OK) {
                        sqlite3_exec(rs, "ROLLBACK", NULL, NULL, NULL);
                    }
                } else {
                    sqlite3_exec(rs, "ROLLBACK", NULL, NULL, NULL);
                }
            }
            sqlite3_close(rs);
        }
        /* Keep cached cover visible after fast_hash update when old_hash is no longer referenced */
        if (!old_in_use && strcmp(old_low, new_low) != 0) {
            rename_cached_cover_hash(old_low, new_low);
        }
    }
    return 0;
}

int bs_register_local_book_file(const char *explorer_path,
                                long long book_id,
                                const char *fast_hash,
                                const char *full_path)
{
    if (!explorer_path || !*explorer_path || book_id <= 0 || !full_path || !*full_path)
        return -1;
    const char *slash = strrchr(full_path, '/');
    if (!slash || !slash[1])
        return -1;
    size_t dlen = (size_t)(slash - full_path);
    char dir[512];
    if (dlen >= sizeof(dir)) dlen = sizeof(dir) - 1;
    memcpy(dir, full_path, dlen);
    dir[dlen] = '\0';
    const char *fname = slash + 1;
    const char *dot = strrchr(fname, '.');
    const char *raw_ext = (dot && dot[1]) ? (dot + 1) : "epub";
    char ext[16];
    size_t ei = 0;
    while (raw_ext[ei] && ei + 1 < sizeof(ext)) {
        ext[ei] = (char)tolower((unsigned char)raw_ext[ei]);
        ei++;
    }
    ext[ei] = '\0';

    struct stat st = {0};
    int have_stat = (stat(full_path, &st) == 0);
    long long fsize = have_stat ? (long long)st.st_size : 0;
    long long mtime = (have_stat && st.st_mtime > 0) ? (long long)st.st_mtime : (long long)time(NULL);

    sqlite3 *db = NULL;
    if (sqlite3_open_v2(explorer_path, &db, SQLITE_OPEN_READWRITE, NULL) != SQLITE_OK || !db) {
        if (db) sqlite3_close(db);
        return -1;
    }
    sqlite3_busy_timeout(db, 3000);
    int reg_ok = 0;
    if (sqlite3_exec(db, "BEGIN IMMEDIATE", NULL, NULL, NULL) == SQLITE_OK) {
        reg_ok = 1;
        long long storage_id = 1;
        {
            sqlite3_stmt *sst = NULL;
            if (sqlite3_prepare_v2(db, "SELECT id FROM storages WHERE type = 1 OR name LIKE '%ext1%' LIMIT 1", -1, &sst, NULL) == SQLITE_OK && sst) {
                if (sqlite3_step(sst) == SQLITE_ROW) {
                    long long sid = sqlite3_column_int64(sst, 0);
                    if (sid > 0) storage_id = sid;
                }
                sqlite3_finalize(sst);
            }
        }
        long long folder_id = 0;
        sqlite3_stmt *fst = NULL;
        if (sqlite3_prepare_v2(db, "SELECT id FROM folders WHERE name = ?1 COLLATE NOCASE AND storageid = ?2 LIMIT 1", -1, &fst, NULL) == SQLITE_OK) {
            sqlite3_bind_text(fst, 1, dir, -1, SQLITE_TRANSIENT);
            sqlite3_bind_int64(fst, 2, storage_id);
            if (sqlite3_step(fst) == SQLITE_ROW) folder_id = sqlite3_column_int64(fst, 0);
            sqlite3_finalize(fst);
        } else { reg_ok = 0; }
        if (reg_ok && folder_id <= 0) {
            if (sqlite3_prepare_v2(db, "INSERT INTO folders(storageid, name) VALUES(?1, ?2)", -1, &fst, NULL) == SQLITE_OK) {
                sqlite3_bind_int64(fst, 1, storage_id);
                sqlite3_bind_text(fst, 2, dir, -1, SQLITE_TRANSIENT);
                if (sqlite3_step(fst) == SQLITE_DONE) folder_id = sqlite3_last_insert_rowid(db);
                else reg_ok = 0;
                sqlite3_finalize(fst);
            } else { reg_ok = 0; }
        }
        if (reg_ok && folder_id > 0) {
            unsigned char hash_blob[16];
            int blob_ok = parse_hex_blob16(fast_hash, hash_blob);
            sqlite3_stmt *ist = NULL;
            int updated_local = 0;
            if (sqlite3_prepare_v2(db,
                    "UPDATE files SET folder_id = ?1, filename = ?3, size = ?4, modification_time = ?5, fast_hash = ?6, ext = ?7"
                    " WHERE book_id = ?2 AND storageid = ?8",
                    -1, &ist, NULL) == SQLITE_OK) {
                sqlite3_bind_int64(ist, 1, folder_id);
                sqlite3_bind_int64(ist, 2, book_id);
                sqlite3_bind_text(ist, 3, fname, -1, SQLITE_TRANSIENT);
                sqlite3_bind_int64(ist, 4, fsize);
                sqlite3_bind_int64(ist, 5, mtime);
                if (blob_ok) sqlite3_bind_blob(ist, 6, hash_blob, 16, SQLITE_TRANSIENT);
                else sqlite3_bind_text(ist, 6, fast_hash ? fast_hash : "", -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(ist, 7, ext, -1, SQLITE_TRANSIENT);
                sqlite3_bind_int64(ist, 8, storage_id);
                if (sqlite3_step(ist) == SQLITE_DONE) {
                    if (sqlite3_changes(db) > 0) updated_local = 1;
                } else { reg_ok = 0; }
                sqlite3_finalize(ist);
            } else { reg_ok = 0; }
            if (reg_ok && !updated_local) {
                if (sqlite3_prepare_v2(db,
                        "INSERT INTO files(storageid, folder_id, book_id, filename, size, modification_time, fast_hash, ext)"
                        " VALUES(?8, ?1, ?2, ?3, ?4, ?5, ?6, ?7)",
                        -1, &ist, NULL) == SQLITE_OK) {
                    sqlite3_bind_int64(ist, 1, folder_id);
                    sqlite3_bind_int64(ist, 2, book_id);
                    sqlite3_bind_text(ist, 3, fname, -1, SQLITE_TRANSIENT);
                    sqlite3_bind_int64(ist, 4, fsize);
                    sqlite3_bind_int64(ist, 5, mtime);
                    if (blob_ok) sqlite3_bind_blob(ist, 6, hash_blob, 16, SQLITE_TRANSIENT);
                    else sqlite3_bind_text(ist, 6, fast_hash ? fast_hash : "", -1, SQLITE_TRANSIENT);
                    sqlite3_bind_text(ist, 7, ext, -1, SQLITE_TRANSIENT);
                    sqlite3_bind_int64(ist, 8, storage_id);
                    if (sqlite3_step(ist) == SQLITE_DONE) updated_local = 1;
                    else reg_ok = 0;
                    sqlite3_finalize(ist);
                } else { reg_ok = 0; }
            }
            if (reg_ok && updated_local) {
                if (sqlite3_prepare_v2(db,
                        "DELETE FROM files WHERE book_id = ?1 AND storageid = 2",
                        -1, &ist, NULL) == SQLITE_OK) {
                    sqlite3_bind_int64(ist, 1, book_id);
                    if (sqlite3_step(ist) != SQLITE_DONE) reg_ok = 0;
                    sqlite3_finalize(ist);
                } else { reg_ok = 0; }
                if (reg_ok && fsize > 0) {
                    if (sqlite3_prepare_v2(db,
                            "UPDATE books_impl SET size = ?1 WHERE id = ?2",
                            -1, &ist, NULL) == SQLITE_OK) {
                        sqlite3_bind_int64(ist, 1, fsize);
                        sqlite3_bind_int64(ist, 2, book_id);
                        if (sqlite3_step(ist) != SQLITE_DONE) reg_ok = 0;
                        sqlite3_finalize(ist);
                    } else { reg_ok = 0; }
                }
            }
            if (reg_ok && blob_ok) {
                if (sqlite3_prepare_v2(db,
                        "DELETE FROM books_fast_hashes WHERE book_id = ?1 AND typeof(fast_hash) = 'text'",
                        -1, &ist, NULL) == SQLITE_OK) {
                    sqlite3_bind_int64(ist, 1, book_id);
                    if (sqlite3_step(ist) != SQLITE_DONE) reg_ok = 0;
                    sqlite3_finalize(ist);
                } else { reg_ok = 0; }
                if (reg_ok && sqlite3_prepare_v2(db,
                        "INSERT OR IGNORE INTO books_fast_hashes(fast_hash, book_id) VALUES(?1, ?2)",
                        -1, &ist, NULL) == SQLITE_OK) {
                    sqlite3_bind_blob(ist, 1, hash_blob, 16, SQLITE_TRANSIENT);
                    sqlite3_bind_int64(ist, 2, book_id);
                    if (sqlite3_step(ist) != SQLITE_DONE) reg_ok = 0;
                    sqlite3_finalize(ist);
                } else if (reg_ok) { reg_ok = 0; }
            }
        } else { reg_ok = 0; }

        if (reg_ok) {
            if (sqlite3_exec(db, "COMMIT", NULL, NULL, NULL) != SQLITE_OK) {
                sqlite3_exec(db, "ROLLBACK", NULL, NULL, NULL);
                reg_ok = 0;
            }
        } else {
            sqlite3_exec(db, "ROLLBACK", NULL, NULL, NULL);
        }
    }
    sqlite3_close(db);
    return reg_ok ? 0 : -1;
}

