#define _POSIX_C_SOURCE 200809L

#include "db_fixer_online.h"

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
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define DEFAULT_CONFIG_PATH "/mnt/ext1/applications/config/pbdbfixer.json"
#define DEFAULT_CACHE_PATH "/mnt/ext1/applications/config/pbdbfixer_books.json"
#define DEFAULT_STORAGE_ROOT "/mnt/ext1"
#define MAX_JSON_SIZE (16U * 1024U * 1024U)
#define MAX_REDIS_RESP (16U * 1024U * 1024U)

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

static int copy_file_atomic(const char *src, const char *dst)
{
    char tmp[1024];
    int n = snprintf(tmp, sizeof(tmp), "%s.tmp.%ld", dst, (long)getpid());
    if (n < 0 || (size_t)n >= sizeof(tmp))
        return 0;
    FILE *in = fopen(src, "rb");
    if (!in)
        return 0;
    int out_fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (out_fd < 0) {
        fclose(in);
        return 0;
    }
    char buf[8192];
    int ok = 1;
    size_t r;
    while ((r = fread(buf, 1, sizeof(buf), in)) > 0) {
        size_t off = 0;
        while (off < r) {
            ssize_t w = write(out_fd, buf + off, r - off);
            if (w <= 0) {
                ok = 0;
                break;
            }
            off += (size_t)w;
        }
        if (!ok)
            break;
    }
    if (ferror(in))
        ok = 0;
    fclose(in);
    if (ok && fsync(out_fd) != 0)
        ok = 0;
    if (close(out_fd) != 0)
        ok = 0;
    if (ok && rename(tmp, dst) != 0)
        ok = 0;
    if (!ok)
        unlink(tmp);
    return ok;
}

/* ─── Config & JSON parsing via SQLite JSON1 ─────────────────────────────── */

static int parse_config_json(sqlite3 *mem, const char *json,
                             char url[512], char token[512])
{
    url[0] = '\0';
    token[0] = '\0';
    sqlite3_stmt *st = NULL;
    const char *sql =
        "SELECT json_extract(?1,'$.UPSTASH_REDIS_URL'),"
        "       json_extract(?1,'$.UPSTASH_REDIS_TOKEN')";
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

static int parse_redis_hgetall_json(sqlite3 *mem, const char *json,
                                    fixer_book_list *out)
{
    /* Verify there is no Redis error field. */
    sqlite3_stmt *err_st = NULL;
    if (sqlite3_prepare_v2(mem, "SELECT json_extract(?1,'$.error')", -1,
                           &err_st, NULL) == SQLITE_OK) {
        sqlite3_bind_text(err_st, 1, json, -1, SQLITE_STATIC);
        if (sqlite3_step(err_st) == SQLITE_ROW
            && sqlite3_column_type(err_st, 0) != SQLITE_NULL) {
            sqlite3_finalize(err_st);
            return 0;
        }
    }
    sqlite3_finalize(err_st);

    sqlite3_stmt *st = NULL;
    const char *sql = "SELECT value FROM json_each(?1,'$.result')";
    if (sqlite3_prepare_v2(mem, sql, -1, &st, NULL) != SQLITE_OK)
        return 0;
    sqlite3_bind_text(st, 1, json, -1, SQLITE_STATIC);

    sqlite3_stmt *item_st = NULL;
    const char *item_sql =
        "SELECT"
        "  IFNULL(json_extract(?1,'$.metadata.title'),''),"
        "  IFNULL(json_extract(?1,'$.metadata.authors'),''),"
        "  IFNULL(json_extract(?1,'$.metadata.series'),''),"
        "  COALESCE(json_extract(?1,'$.metadata.seriesNumber'),"
        "           json_extract(?1,'$.metadata.seriesnumber')),"
        "  COALESCE(json_extract(?1,'$.filename'),"
        "           json_extract(?1,'$.metadata.filename'),''),"
        "  COALESCE(json_extract(?1,'$.pocketbookCloudPath'),"
        "           json_extract(?1,'$.metadata.pocketbookCloudPath'),''),"
        "  COALESCE(json_extract(?1,'$.pocketbookFastHash'),"
        "           json_extract(?1,'$.metadata.pocketbookFastHash'),''),"
        "  COALESCE(json_extract(?1,'$.metadata.category'),"
        "           json_extract(?1,'$.metadata.genres'),"
        "           json_extract(?1,'$.metadata.genre'),''),"
        "  COALESCE(json_extract(?1,'$.metadata.description'),"
        "           json_extract(?1,'$.description'),"
        "           json_extract(?1,'$.metadata.annotation'),"
        "           json_extract(?1,'$.annotation'),''),"
        "  IFNULL(json_extract(?1,'$.metadata.cover_image'),''),"
        "  IFNULL(json_extract(?1,'$.driveFileId'),'')"
        " WHERE json_valid(?1) AND json_type(?1) = 'object'";
    if (sqlite3_prepare_v2(mem, item_sql, -1, &item_st, NULL) != SQLITE_OK) {
        sqlite3_finalize(st);
        return 0;
    }

    int idx = 0;
    char *pending_key = NULL;
    while (sqlite3_step(st) == SQLITE_ROW) {
        const char *val = (const char *)sqlite3_column_text(st, 0);
        if ((idx & 1) == 0) {
            free(pending_key);
            pending_key = dup_str(val ? val : "");
        } else if (pending_key && val) {
            sqlite3_reset(item_st);
            sqlite3_clear_bindings(item_st);
            sqlite3_bind_text(item_st, 1, val, -1, SQLITE_STATIC);
            if (sqlite3_step(item_st) == SQLITE_ROW) {
                fixer_book b;
                memset(&b, 0, sizeof(b));
                b.key = pending_key;
                pending_key = NULL;
                b.title = dup_trimmed((const char *)sqlite3_column_text(item_st, 0));
                b.authors = dup_trimmed((const char *)sqlite3_column_text(item_st, 1));
                b.series = dup_trimmed((const char *)sqlite3_column_text(item_st, 2));
                int t = sqlite3_column_type(item_st, 3);
                if (t == SQLITE_INTEGER || t == SQLITE_FLOAT) {
                    double v = sqlite3_column_double(item_st, 3);
                    if (isfinite(v)) {
                        b.has_num = 1;
                        b.numinseries = v;
                    }
                } else if (t == SQLITE_TEXT) {
                    const char *ns = (const char *)sqlite3_column_text(item_st, 3);
                    if (ns && *ns) {
                        char *end = NULL;
                        double v = strtod(ns, &end);
                        if (end != ns && isfinite(v)) {
                            b.has_num = 1;
                            b.numinseries = v;
                        }
                    }
                }
                b.filename = dup_trimmed((const char *)sqlite3_column_text(item_st, 4));
                b.pb_cloud_filename = dup_basename_trimmed(
                    (const char *)sqlite3_column_text(item_st, 5));
                b.pb_fast_hash = dup_trimmed((const char *)sqlite3_column_text(item_st, 6));
                b.category = dup_trimmed((const char *)sqlite3_column_text(item_st, 7));
                b.description = dup_trimmed((const char *)sqlite3_column_text(item_st, 8));
                b.cover_image = dup_trimmed((const char *)sqlite3_column_text(item_st, 9));
                b.drive_file_id = dup_trimmed((const char *)sqlite3_column_text(item_st, 10));
                if (push_book(out, &b) != 0) {
                    free(pending_key);
                    sqlite3_finalize(item_st);
                    sqlite3_finalize(st);
                    return 0;
                }
            }
        }
        ++idx;
    }
    free(pending_key);
    sqlite3_finalize(item_st);
    sqlite3_finalize(st);
    return 1;
}

/* ─── Optional online Upstash Redis fetch via libcurl (dlopen) ───────────── */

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
    if (buf->size + total > MAX_REDIS_RESP) {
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

static char *upstash_post_cmd(const char *url, const char *token, const char *post_body)
{
    /* Minimal libcurl ABI constants (stable across curl 7.x / 8.x). */
    enum {
        OPT_WRITEDATA = 10001,
        OPT_URL = 10002,
        OPT_POSTFIELDS = 10015,
        OPT_HTTPHEADER = 10023,
        OPT_WRITEFUNCTION = 20011,
        OPT_POST = 47,
        OPT_TIMEOUT = 13,
        OPT_CONNECTTIMEOUT = 78,
        OPT_SSL_VERIFYPEER = 64,
        OPT_SSL_VERIFYHOST = 81
    };

    void *lib = dlopen("libcurl.so.4", RTLD_LAZY);
    if (!lib)
        lib = dlopen("libcurl.so", RTLD_LAZY);
    if (!lib)
        return NULL;

    typedef void *(*init_fn)(void);
    typedef int (*setopt_fn)(void *, int, ...);
    typedef int (*perform_fn)(void *);
    typedef void (*cleanup_fn)(void *);
    typedef void *(*slist_append_fn)(void *, const char *);
    typedef void (*slist_free_fn)(void *);

    init_fn easy_init = (init_fn)dlsym(lib, "curl_easy_init");
    setopt_fn easy_setopt = (setopt_fn)dlsym(lib, "curl_easy_setopt");
    perform_fn easy_perform = (perform_fn)dlsym(lib, "curl_easy_perform");
    cleanup_fn easy_cleanup = (cleanup_fn)dlsym(lib, "curl_easy_cleanup");
    slist_append_fn slist_append = (slist_append_fn)dlsym(lib, "curl_slist_append");
    slist_free_fn slist_free = (slist_free_fn)dlsym(lib, "curl_slist_free_all");

    if (!easy_init || !easy_setopt || !easy_perform || !easy_cleanup
        || !slist_append || !slist_free) {
        dlclose(lib);
        return NULL;
    }

    void *curl = easy_init();
    if (!curl) {
        dlclose(lib);
        return NULL;
    }

    char auth[600];
    snprintf(auth, sizeof(auth), "Authorization: Bearer %s", token);
    void *headers = NULL;
    headers = slist_append(headers, auth);
    headers = slist_append(headers, "Content-Type: application/json");

    curl_buf buf;
    memset(&buf, 0, sizeof(buf));

    easy_setopt(curl, OPT_URL, url);
    easy_setopt(curl, OPT_HTTPHEADER, headers);
    easy_setopt(curl, OPT_POST, 1L);
    easy_setopt(curl, OPT_POSTFIELDS, post_body);
    easy_setopt(curl, OPT_WRITEFUNCTION, curl_write_cb);
    easy_setopt(curl, OPT_WRITEDATA, &buf);
    easy_setopt(curl, OPT_CONNECTTIMEOUT, 15L);
    easy_setopt(curl, OPT_TIMEOUT, 60L);
    easy_setopt(curl, OPT_SSL_VERIFYPEER, 1L);
    easy_setopt(curl, OPT_SSL_VERIFYHOST, 2L);

    int res = easy_perform(curl);
    slist_free(headers);
    easy_cleanup(curl);
    dlclose(lib);

    if (res != 0 || buf.overflow || !buf.data || buf.size == 0) {
        free(buf.data);
        return NULL;
    }
    return buf.data;
}

static char *fetch_upstash_hgetall(const char *url, const char *token)
{
    char *resp = upstash_post_cmd(url, token, "[\"HGETALL\",\"books\"]");
    if (!resp) {
        resp = upstash_post_cmd(url, token, "[\"HGETALL\",\"books\"]");
    }
    return resp;
}

/* ─── SQLite DB operations (mirrors PBDBFixer database.rs) ───────────────── */

static int opt_f64_eq(int ha, double a, int hb, double b)
{
    if (ha && hb)
        return fabs(a - b) < 1e-9;
    return !ha && !hb;
}

static int find_by_hash(const db_hash_map *maps, size_t count, const char *hash)
{
    if (!hash) return -1;
    for (size_t i = 0; i < count; ++i)
        if (maps[i].hash && strcasecmp(maps[i].hash, hash) == 0)
            return (int)maps[i].row_idx;
    return -1;
}

static int find_by_filename(const db_filename_map *maps, size_t count,
                            const char *lower_name)
{
    for (size_t i = 0; i < count; ++i)
        if (strcmp(maps[i].filename_lower, lower_name) == 0)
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

static int sync_json_to_db(sqlite3 *db, const fixer_book_list *books,
                           bs_db_fix_result *stat)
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
        " IFNULL(b.description,'')"
        " FROM files f JOIN books_impl b ON b.id = f.book_id";
    if (sqlite3_prepare_v2(db, sel_sql, -1, &sel, NULL) != SQLITE_OK)
        return 0;
    while (sqlite3_step(sel) == SQLITE_ROW) {
        const char *fn = (const char *)sqlite3_column_text(sel, 0);
        int64_t id = sqlite3_column_int64(sel, 1);
        size_t idx = row_count;
        int found = 0;
        for (size_t i = 0; i < row_count; ++i) {
            if (rows[i].id == id) {
                idx = i;
                found = 1;
                break;
            }
        }
        if (!found) {
            if (row_count == row_cap) {
                size_t nc = row_cap ? row_cap * 2 : 64;
                db_book_row *gr = realloc(rows, nc * sizeof(*gr));
                if (!gr) { sqlite3_finalize(sel); goto fail; }
                rows = gr;
                row_cap = nc;
            }
            db_book_row *r = &rows[row_count];
            memset(r, 0, sizeof(*r));
            r->id = id;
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
            if (fl && find_by_filename(fmap, fmap_count, fl) < 0) {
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
            } else {
                free(fl);
            }
        }
    }
    sqlite3_finalize(sel);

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
            int idx = -1;
            for (size_t i = 0; i < row_count; ++i) {
                if (rows[i].id == bid) {
                    idx = (int)i;
                    break;
                }
            }
            if (idx >= 0 && find_by_hash(hmap, hmap_count, h) < 0) {
                if (hmap_count == hmap_cap) {
                    size_t nc = hmap_cap ? hmap_cap * 2 : 64;
                    db_hash_map *gh = realloc(hmap, nc * sizeof(*gh));
                    if (!gh) { sqlite3_finalize(hsel); goto fail; }
                    hmap = gh;
                    hmap_cap = nc;
                }
                hmap[hmap_count].hash = dup_str(h);
                hmap[hmap_count].row_idx = (size_t)idx;
                ++hmap_count;
            }
        }
        sqlite3_finalize(hsel);
    }

    sqlite3_stmt *upd = NULL;
    if (sqlite3_prepare_v2(db,
            "UPDATE books_impl SET title=?1, author=?2, series=?3,"
            " numinseries=?4, description=?5,"
            " drive_file_id=CASE WHEN length(IFNULL(drive_file_id,''))=0 THEN ?7 ELSE drive_file_id END,"
            " pending_fast_hash=NULL WHERE id=?6",
            -1, &upd, NULL) != SQLITE_OK)
        goto fail;

    sqlite3_stmt *fd = NULL;
    sqlite3_prepare_v2(db, "SELECT id FROM books_impl WHERE drive_file_id = ?1 LIMIT 1", -1, &fd, NULL);
    sqlite3_stmt *up_pend = NULL;
    sqlite3_prepare_v2(db, "UPDATE books_impl SET pending_fast_hash = lower(?1) WHERE id = ?2", -1, &up_pend, NULL);
    sqlite3_stmt *up_dfid = NULL;
    sqlite3_prepare_v2(db,
        "UPDATE books_impl SET drive_file_id = ?1, pending_fast_hash = NULL"
        " WHERE id = ?2 AND (IFNULL(drive_file_id,'') != ?1 OR pending_fast_hash IS NOT NULL)",
        -1, &up_dfid, NULL);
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

    for (size_t i = 0; i < books->count; ++i) {
        const fixer_book *b = &books->items[i];
        int match = -1;
        if (b->pb_fast_hash && *b->pb_fast_hash)
            match = find_by_hash(hmap, hmap_count, b->pb_fast_hash);
        if (match < 0 && b->filename && *b->filename) {
            char *fl = dup_lower_ascii(b->filename);
            if (fl) {
                match = find_by_filename(fmap, fmap_count, fl);
                free(fl);
            }
        }
        if (match < 0 && b->pb_cloud_filename && *b->pb_cloud_filename) {
            char *cl = dup_lower_ascii(b->pb_cloud_filename);
            if (cl) {
                match = find_by_filename(fmap, fmap_count, cl);
                free(cl);
            }
        }
        if (match < 0) {
            if (b->drive_file_id && *b->drive_file_id && b->pb_fast_hash && *b->pb_fast_hash && fd && up_pend) {
                sqlite3_reset(fd);
                sqlite3_bind_text(fd, 1, b->drive_file_id, -1, SQLITE_STATIC);
                if (sqlite3_step(fd) == SQLITE_ROW) {
                    long long existing_id = sqlite3_column_int64(fd, 0);
                    sqlite3_reset(up_pend);
                    sqlite3_bind_text(up_pend, 1, b->pb_fast_hash, -1, SQLITE_STATIC);
                    sqlite3_bind_int64(up_pend, 2, existing_id);
                    sqlite3_step(up_pend);
                    continue;
                }
            }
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

                        if (hmap_count == hmap_cap) {
                            size_t nc = hmap_cap ? hmap_cap * 2 : 64;
                            db_hash_map *gh = realloc(hmap, nc * sizeof(*gh));
                            if (gh) { hmap = gh; hmap_cap = nc; }
                        }
                        if (hmap_count < hmap_cap) {
                            hmap[hmap_count].hash = dup_lower_ascii(b->pb_fast_hash);
                            hmap[hmap_count].row_idx = new_idx;
                            ++hmap_count;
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
        if (b->category && *b->category) {
            free(r->category);
            r->category = dup_str(b->category);
        }
        int changed = strcmp(r->title, b->title) != 0
            || strcmp(r->author, b->authors) != 0
            || strcmp(r->series, b->series) != 0
            || !opt_f64_eq(r->has_num, r->numinseries, b->has_num, b->numinseries)
            || strcmp(r->description, b->description) != 0;
        if (!changed) {
            if (b->drive_file_id && *b->drive_file_id && up_dfid) {
                sqlite3_reset(up_dfid);
                sqlite3_bind_text(up_dfid, 1, b->drive_file_id, -1, SQLITE_STATIC);
                sqlite3_bind_int64(up_dfid, 2, r->id);
                sqlite3_step(up_dfid);
            }
            ++stat->books_skipped;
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
    if (fd) sqlite3_finalize(fd);
    if (up_pend) sqlite3_finalize(up_pend);
    if (up_dfid) sqlite3_finalize(up_dfid);
    if (ins_b) sqlite3_finalize(ins_b);
    if (ins_f) sqlite3_finalize(ins_f);
    if (ins_h) sqlite3_finalize(ins_h);

    /* Rebuild genres & booktogenre from matched book categories. */
    sqlite3_exec(db, "DELETE FROM booktogenre", NULL, NULL, NULL);
    sqlite3_exec(db, "DELETE FROM genres", NULL, NULL, NULL);
    sqlite3_exec(db, "DELETE FROM sqlite_sequence WHERE name = 'genres'",
                 NULL, NULL, NULL);
    sqlite3_exec(db, "INSERT INTO genres(id, name) VALUES(1, 'ebooks')",
                 NULL, NULL, NULL);

    genre_map_entry *genres = NULL;
    size_t gcount = 0, gcap = 0;
    {
        genre_map_entry def = { dup_str("ebooks"), 1 };
        genres = malloc(sizeof(*genres) * 16);
        if (genres) {
            gcap = 16;
            genres[gcount++] = def;
        } else {
            free(def.key);
        }
    }
    int64_t next_gid = 2;
    sqlite3_stmt *gins = NULL;
    if (sqlite3_prepare_v2(db, "INSERT INTO genres(id, name) VALUES(?1, ?2)",
                           -1, &gins, NULL) == SQLITE_OK) {
        for (size_t i = 0; i < row_count; ++i) {
            if (!rows[i].category || !*rows[i].category)
                continue;
            char *key = dup_lower_ascii(rows[i].category);
            if (!key)
                continue;
            int exists = 0;
            for (size_t g = 0; g < gcount; ++g) {
                if (strcmp(genres[g].key, key) == 0) {
                    exists = 1;
                    break;
                }
            }
            if (exists) {
                free(key);
                continue;
            }
            sqlite3_reset(gins);
            sqlite3_clear_bindings(gins);
            sqlite3_bind_int64(gins, 1, next_gid);
            sqlite3_bind_text(gins, 2, rows[i].category, -1, SQLITE_STATIC);
            if (sqlite3_step(gins) == SQLITE_DONE) {
                if (gcount == gcap) {
                    size_t nc = gcap ? gcap * 2 : 16;
                    genre_map_entry *gg = realloc(genres, nc * sizeof(*gg));
                    if (!gg) {
                        free(key);
                        break;
                    }
                    genres = gg;
                    gcap = nc;
                }
                genres[gcount].key = key;
                genres[gcount].id = next_gid;
                ++gcount;
                ++next_gid;
                ++stat->genres_synced;
            } else {
                free(key);
            }
        }
        sqlite3_finalize(gins);
    }

    sqlite3_stmt *glink = NULL;
    if (sqlite3_prepare_v2(db,
            "INSERT INTO booktogenre(bookid, genreid) VALUES(?1, ?2)",
            -1, &glink, NULL) == SQLITE_OK) {
        for (size_t i = 0; i < row_count; ++i) {
            int64_t gid = 1;
            if (rows[i].category && *rows[i].category) {
                char *key = dup_lower_ascii(rows[i].category);
                if (key) {
                    for (size_t g = 0; g < gcount; ++g) {
                        if (strcmp(genres[g].key, key) == 0) {
                            gid = genres[g].id;
                            break;
                        }
                    }
                    free(key);
                }
            }
            sqlite3_reset(glink);
            sqlite3_clear_bindings(glink);
            sqlite3_bind_int64(glink, 1, rows[i].id);
            sqlite3_bind_int64(glink, 2, gid);
            sqlite3_step(glink);
        }
        sqlite3_finalize(glink);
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
        "DELETE FROM social WHERE bookid NOT IN (SELECT id FROM books_impl)"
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

/* ─── Two-way merge sync for readstat.db (sessions & books) ──────────────── */

static int merge_redis_json_into_readstat(sqlite3 *sdb, const char *resp,
                                          const char *merge_sql)
{
    if (!resp || !*resp)
        return 0;
    /* Verify valid JSON response without a Redis $.error field */
    sqlite3_stmt *est = NULL;
    if (sqlite3_prepare_v2(sdb, "SELECT json_valid(?1), json_type(?1, '$.error')", -1, &est, NULL) != SQLITE_OK)
        return 0;
    sqlite3_bind_text(est, 1, resp, -1, SQLITE_TRANSIENT);
    int valid = 0, has_err = 1;
    if (sqlite3_step(est) == SQLITE_ROW) {
        valid = sqlite3_column_int(est, 0);
        has_err = (sqlite3_column_type(est, 1) != SQLITE_NULL);
    }
    sqlite3_finalize(est);
    if (!valid || has_err)
        return 0;

    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(sdb,
            "SELECT json_extract(?1, '$.result')", -1, &st, NULL) != SQLITE_OK)
        return 0;
    sqlite3_bind_text(st, 1, resp, -1, SQLITE_TRANSIENT);
    char *arr_json = NULL;
    int is_null_key = 0;
    if (sqlite3_step(st) == SQLITE_ROW) {
        int col_t = sqlite3_column_type(st, 0);
        if (col_t == SQLITE_NULL) {
            is_null_key = 1; /* Key not yet created in Redis: safe to seed */
        } else if (col_t == SQLITE_TEXT) {
            const char *txt = (const char *)sqlite3_column_text(st, 0);
            if (txt && txt[0] == '[')
                arr_json = strdup(txt);
        }
    }
    sqlite3_finalize(st);
    if (is_null_key)
        return 1;
    if (!arr_json)
        return 0;

    int ok = 0;
    if (sqlite3_prepare_v2(sdb, merge_sql, -1, &st, NULL) == SQLITE_OK) {
        sqlite3_bind_text(st, 1, arr_json, -1, SQLITE_TRANSIENT);
        ok = (sqlite3_step(st) == SQLITE_DONE);
        sqlite3_finalize(st);
    }
    free(arr_json);
    return ok;
}

static void push_readstat_table_to_redis_cmd(sqlite3 *sdb, const char *url,
                                             const char *token, const char *redis_key,
                                             const char *export_sql, char **out_cmd)
{
    *out_cmd = NULL;
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(sdb, export_sql, -1, &st, NULL) != SQLITE_OK)
        return;
    if (sqlite3_step(st) == SQLITE_ROW && sqlite3_column_type(st, 0) == SQLITE_TEXT) {
        const char *arr = (const char *)sqlite3_column_text(st, 0);
        if (arr) {
            sqlite3_stmt *cst = NULL;
            if (sqlite3_prepare_v2(sdb, "SELECT json_array('SET', ?1, ?2)",
                                   -1, &cst, NULL) == SQLITE_OK) {
                sqlite3_bind_text(cst, 1, redis_key, -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(cst, 2, arr, -1, SQLITE_TRANSIENT);
                if (sqlite3_step(cst) == SQLITE_ROW) {
                    const char *c = (const char *)sqlite3_column_text(cst, 0);
                    if (c) *out_cmd = strdup(c);
                }
                sqlite3_finalize(cst);
            }
        }
    }
    sqlite3_finalize(st);
    (void)url;
    (void)token;
}

static void sync_readstat_with_redis(const char *url, const char *token,
                                     bs_db_fix_progress_cb cb)
{
    report_prog(cb, 50, "Syncing reading stats with Redis...");
    char *s_resp = upstash_post_cmd(url, token, "[\"GET\",\"mylib:readstat:sessions\"]");
    char *b_resp = upstash_post_cmd(url, token, "[\"GET\",\"mylib:readstat:books\"]");
    char *r_resp = upstash_post_cmd(url, token, "[\"GET\",\"mylib:readstat:retired\"]");

    sqlite3 *sdb = NULL;
    if (sqlite3_open_v2("/mnt/ext1/system/pbreadstats/readstat.db", &sdb,
                        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, NULL) != SQLITE_OK) {
        if (sdb) sqlite3_close(sdb);
        free(s_resp);
        free(b_resp);
        free(r_resp);
        return;
    }
    sqlite3_busy_timeout(sdb, 5000);

    const char *ddl =
        "CREATE TABLE IF NOT EXISTS sessions ("
        "  fast_hash TEXT NOT NULL,"
        "  start_time INTEGER NOT NULL,"
        "  end_time INTEGER NOT NULL,"
        "  active_seconds INTEGER NOT NULL DEFAULT 0,"
        "  pages_start INTEGER,"
        "  pages_end INTEGER,"
        "  recovered INTEGER NOT NULL DEFAULT 0,"
        "  PRIMARY KEY (fast_hash, start_time));"
        "CREATE TABLE IF NOT EXISTS books ("
        "  fast_hash TEXT PRIMARY KEY,"
        "  title TEXT, author TEXT, cover TEXT,"
        "  cpage INTEGER, npage INTEGER, completed INTEGER,"
        "  completed_ts INTEGER NOT NULL DEFAULT 0,"
        "  last_seen INTEGER);"
        "CREATE TABLE IF NOT EXISTS sessions_archived ("
        "  fast_hash TEXT NOT NULL,"
        "  start_time INTEGER NOT NULL,"
        "  end_time INTEGER NOT NULL,"
        "  active_seconds INTEGER NOT NULL DEFAULT 0,"
        "  pages_start INTEGER,"
        "  pages_end INTEGER,"
        "  recovered INTEGER NOT NULL DEFAULT 0,"
        "  PRIMARY KEY (fast_hash, start_time));"
        "CREATE TABLE IF NOT EXISTS retired_hashes ("
        "  old_hash TEXT PRIMARY KEY,"
        "  new_hash TEXT NOT NULL,"
        "  ts INTEGER NOT NULL DEFAULT 0);";
    sqlite3_exec(sdb, ddl, NULL, NULL, NULL);

    int s_ok = 0, b_ok = 0, r_ok = 0;
    char *s_cmd = NULL, *b_cmd = NULL, *r_cmd = NULL;
    if (sqlite3_exec(sdb, "BEGIN IMMEDIATE", NULL, NULL, NULL) == SQLITE_OK) {
        const char *merge_retired_sql =
            "INSERT INTO retired_hashes(old_hash, new_hash, ts) "
            "SELECT lower(TRIM(json_extract(value,'$.old'))), "
            "  lower(TRIM(json_extract(value,'$.new'))), "
            "  IFNULL(json_extract(value,'$.ts'),0) "
            "FROM json_each(?1) "
            "WHERE length(TRIM(IFNULL(json_extract(value,'$.old'),''))) = 32 "
            "  AND length(TRIM(IFNULL(json_extract(value,'$.new'),''))) = 32 "
            "  AND lower(TRIM(json_extract(value,'$.old'))) != lower(TRIM(json_extract(value,'$.new'))) "
            "ON CONFLICT(old_hash) DO UPDATE SET "
            "  new_hash = excluded.new_hash, ts = excluded.ts "
            "WHERE excluded.ts >= retired_hashes.ts;";

        const char *merge_sessions_sql =
            "INSERT INTO sessions(fast_hash, start_time, end_time, active_seconds, pages_start, pages_end, recovered) "
            "SELECT lower(TRIM(json_extract(value,'$.fast_hash'))), json_extract(value,'$.start_time'), "
            "  json_extract(value,'$.end_time'), "
            "  IFNULL(json_extract(value,'$.active_seconds'),0), "
            "  json_extract(value,'$.pages_start'), json_extract(value,'$.pages_end'), "
            "  IFNULL(json_extract(value,'$.recovered'),0) "
            "FROM json_each(?1) "
            "WHERE length(TRIM(IFNULL(json_extract(value,'$.fast_hash'),''))) = 32 "
            "  AND json_extract(value,'$.start_time') IS NOT NULL "
            "ON CONFLICT(fast_hash, start_time) DO UPDATE SET "
            "  end_time = MAX(sessions.end_time, excluded.end_time), "
            "  active_seconds = MAX(sessions.active_seconds, excluded.active_seconds), "
            "  pages_start = COALESCE(sessions.pages_start, excluded.pages_start), "
            "  pages_end = CASE WHEN excluded.end_time >= sessions.end_time THEN excluded.pages_end ELSE sessions.pages_end END, "
            "  recovered = MIN(sessions.recovered, excluded.recovered);";

        const char *merge_books_sql =
            "INSERT INTO books(fast_hash, title, author, cover, cpage, npage, completed, completed_ts, last_seen) "
            "SELECT lower(TRIM(json_extract(value,'$.fast_hash'))), "
            "  json_extract(value,'$.title'), json_extract(value,'$.author'), "
            "  json_extract(value,'$.cover'), json_extract(value,'$.cpage'), json_extract(value,'$.npage'), "
            "  IFNULL(json_extract(value,'$.completed'),0), "
            "  IFNULL(json_extract(value,'$.completed_ts'),0), "
            "  IFNULL(json_extract(value,'$.last_seen'),0) "
            "FROM json_each(?1) "
            "WHERE length(TRIM(IFNULL(json_extract(value,'$.fast_hash'),''))) = 32 "
            "ON CONFLICT(fast_hash) DO UPDATE SET "
            "  title = CASE WHEN length(IFNULL(excluded.title,'')) > 0 THEN excluded.title ELSE books.title END, "
            "  author = CASE WHEN length(IFNULL(excluded.author,'')) > 0 THEN excluded.author ELSE books.author END, "
            "  cover = CASE WHEN length(IFNULL(excluded.cover,'')) > 0 THEN excluded.cover ELSE books.cover END, "
            "  cpage = CASE WHEN IFNULL(excluded.last_seen,0) >= IFNULL(books.last_seen,0) THEN excluded.cpage ELSE books.cpage END, "
            "  npage = MAX(IFNULL(books.npage,0), IFNULL(excluded.npage,0)), "
            "  completed = MAX(IFNULL(books.completed,0), IFNULL(excluded.completed,0)), "
            "  completed_ts = CASE"
            "    WHEN IFNULL(books.completed_ts,0) > 0 AND IFNULL(excluded.completed_ts,0) > 0"
            "      THEN MIN(books.completed_ts, excluded.completed_ts)"
            "    ELSE MAX(IFNULL(books.completed_ts,0), IFNULL(excluded.completed_ts,0)) END, "
            "  last_seen = MAX(IFNULL(books.last_seen,0), IFNULL(excluded.last_seen,0));";

        r_ok = merge_redis_json_into_readstat(sdb, r_resp, merge_retired_sql);
        /* Flatten cross-device retired chains (e.g. A->B + B->C => A->C, B->C); bounded & cycle-safe */
        for (int pass = 0; pass < 16; ++pass) {
            if (sqlite3_exec(sdb,
                    "UPDATE retired_hashes SET new_hash = ("
                    "  SELECT r2.new_hash FROM retired_hashes r2"
                    "  WHERE lower(r2.old_hash) = lower(retired_hashes.new_hash) LIMIT 1"
                    ") WHERE lower(new_hash) IN (SELECT lower(old_hash) FROM retired_hashes)"
                    "    AND lower(old_hash) != lower(("
                    "  SELECT r2.new_hash FROM retired_hashes r2"
                    "  WHERE lower(r2.old_hash) = lower(retired_hashes.new_hash) LIMIT 1));",
                    NULL, NULL, NULL) != SQLITE_OK || sqlite3_changes(sdb) == 0) {
                break;
            }
        }
        s_ok = merge_redis_json_into_readstat(sdb, s_resp, merge_sessions_sql);
        b_ok = merge_redis_json_into_readstat(sdb, b_resp, merge_books_sql);

        /* Fold any retired old_hash rows from remote into their replacement new_hash and prune old_hash */
        sqlite3_exec(sdb,
            "INSERT INTO books(fast_hash, title, author, cover, cpage, npage, completed, completed_ts, last_seen)"
            " SELECT r.new_hash, b.title, b.author, '1' || r.new_hash, b.cpage, b.npage, b.completed, b.completed_ts, b.last_seen"
            " FROM books b JOIN retired_hashes r ON lower(b.fast_hash) = lower(r.old_hash)"
            " WHERE 1=1"
            " ON CONFLICT(fast_hash) DO UPDATE SET"
            "  cpage = CASE WHEN IFNULL(excluded.last_seen,0) >= IFNULL(books.last_seen,0) THEN excluded.cpage ELSE books.cpage END,"
            "  npage = MAX(IFNULL(books.npage,0), IFNULL(excluded.npage,0)),"
            "  completed = MAX(IFNULL(books.completed,0), IFNULL(excluded.completed,0)),"
            "  completed_ts = CASE"
            "    WHEN IFNULL(books.completed_ts,0) > 0 AND IFNULL(excluded.completed_ts,0) > 0"
            "      THEN MIN(books.completed_ts, excluded.completed_ts)"
            "    ELSE MAX(IFNULL(books.completed_ts,0), IFNULL(excluded.completed_ts,0)) END,"
            "  last_seen = MAX(IFNULL(books.last_seen,0), IFNULL(excluded.last_seen,0));"
            "DELETE FROM books WHERE lower(fast_hash) IN (SELECT lower(old_hash) FROM retired_hashes);"
            "INSERT INTO sessions(fast_hash, start_time, end_time, active_seconds, pages_start, pages_end, recovered)"
            " SELECT r.new_hash, s.start_time, s.end_time, s.active_seconds, s.pages_start, s.pages_end, s.recovered"
            " FROM sessions s JOIN retired_hashes r ON lower(s.fast_hash) = lower(r.old_hash)"
            " WHERE 1=1"
            " ON CONFLICT(fast_hash, start_time) DO UPDATE SET"
            "  end_time = MAX(sessions.end_time, excluded.end_time),"
            "  active_seconds = MAX(sessions.active_seconds, excluded.active_seconds),"
            "  pages_start = COALESCE(sessions.pages_start, excluded.pages_start),"
            "  pages_end = CASE WHEN excluded.end_time >= sessions.end_time THEN excluded.pages_end ELSE sessions.pages_end END,"
            "  recovered = MIN(sessions.recovered, excluded.recovered);"
            "DELETE FROM sessions WHERE lower(fast_hash) IN (SELECT lower(old_hash) FROM retired_hashes);",
            NULL, NULL, NULL);

        /* Build push snapshots inside the same write transaction to prevent daemon interleaving. */
        if (s_ok) {
            push_readstat_table_to_redis_cmd(sdb, url, token, "mylib:readstat:sessions",
                "SELECT IFNULL(json_group_array(json_object("
                "  'start_time',start_time,'end_time',end_time,"
                "  'active_seconds',active_seconds,'pages_start',pages_start,"
                "  'pages_end',pages_end,'recovered',recovered,'fast_hash',fast_hash)), '[]') FROM sessions;", &s_cmd);
        }
        if (b_ok) {
            push_readstat_table_to_redis_cmd(sdb, url, token, "mylib:readstat:books",
                "SELECT IFNULL(json_group_array(json_object("
                "  'title',title,'author',author,'cover',cover,"
                "  'cpage',cpage,'npage',npage,'completed',completed,"
                "  'completed_ts',completed_ts,'last_seen',last_seen,'fast_hash',fast_hash)), '[]') FROM books;", &b_cmd);
        }
        if (r_ok) {
            push_readstat_table_to_redis_cmd(sdb, url, token, "mylib:readstat:retired",
                "SELECT IFNULL(json_group_array(json_object("
                "  'old',old_hash,'new',new_hash,'ts',ts)), '[]') FROM retired_hashes;", &r_cmd);
        }
        if (sqlite3_exec(sdb, "COMMIT", NULL, NULL, NULL) != SQLITE_OK) {
            sqlite3_exec(sdb, "ROLLBACK", NULL, NULL, NULL);
            free(s_cmd); s_cmd = NULL;
            free(b_cmd); b_cmd = NULL;
            free(r_cmd); r_cmd = NULL;
        }
    }
    free(s_resp);
    free(b_resp);
    free(r_resp);

    sqlite3_close(sdb);

    if (s_cmd) {
        char *r1 = upstash_post_cmd(url, token, s_cmd);
        free(r1);
        free(s_cmd);
    }
    if (b_cmd) {
        char *r2 = upstash_post_cmd(url, token, b_cmd);
        free(r2);
        free(b_cmd);
    }
    if (r_cmd) {
        char *r3 = upstash_post_cmd(url, token, r_cmd);
        free(r3);
        free(r_cmd);
    }
}

/* ─── Two-way merge sync for explorer-3.db state (position, favorite, collections) ─── */

static void sync_explorer_state_with_redis(const char *explorer_path,
                                           const char *url, const char *token,
                                           bs_db_fix_progress_cb cb)
{
    if (!explorer_path || !*explorer_path || !url || !*url || !token || !*token)
        return;

    report_prog(cb, 98, "Syncing positions, favorites & collections...");
    char *resp = upstash_post_cmd(url, token, "[\"GET\",\"mylib:explorer:state\"]");
    if (!resp || !*resp) {
        free(resp);
        return;
    }

    sqlite3 *db = NULL;
    if (sqlite3_open_v2(explorer_path, &db, SQLITE_OPEN_READWRITE, NULL) != SQLITE_OK || !db) {
        if (db) sqlite3_close(db);
        free(resp);
        return;
    }
    sqlite3_busy_timeout(db, 5000);

    int valid = 0, has_err = 1, is_null_key = 0;
    char *state_json = NULL;
    {
        sqlite3_stmt *est = NULL;
        if (sqlite3_prepare_v2(db, "SELECT json_valid(?1), json_type(?1, '$.error')", -1, &est, NULL) == SQLITE_OK && est) {
            sqlite3_bind_text(est, 1, resp, -1, SQLITE_TRANSIENT);
            if (sqlite3_step(est) == SQLITE_ROW) {
                valid = sqlite3_column_int(est, 0);
                has_err = (sqlite3_column_type(est, 1) != SQLITE_NULL);
            }
            sqlite3_finalize(est);
        }
        if (valid && !has_err && sqlite3_prepare_v2(db, "SELECT json_extract(?1, '$.result')", -1, &est, NULL) == SQLITE_OK && est) {
            sqlite3_bind_text(est, 1, resp, -1, SQLITE_TRANSIENT);
            if (sqlite3_step(est) == SQLITE_ROW) {
                int ct = sqlite3_column_type(est, 0);
                if (ct == SQLITE_NULL) {
                    is_null_key = 1;
                } else if (ct == SQLITE_TEXT) {
                    const char *txt = (const char *)sqlite3_column_text(est, 0);
                    if (txt && txt[0] == '{') state_json = strdup(txt);
                }
            }
            sqlite3_finalize(est);
        }
    }
    free(resp);

    if (!valid || has_err || (!is_null_key && !state_json)) {
        free(state_json);
        sqlite3_close(db);
        return;
    }

    char *push_cmd = NULL;
    if (sqlite3_exec(db, "BEGIN IMMEDIATE", NULL, NULL, NULL) == SQLITE_OK) {
        sqlite3_stmt *find_b = NULL;
        sqlite3_stmt *has_bs = NULL;
        sqlite3_stmt *clr_cts = NULL;
        sqlite3_prepare_v2(db, "SELECT book_id FROM books_fast_hashes WHERE fast_hash = ?1 LIMIT 1", -1, &find_b, NULL);
        sqlite3_prepare_v2(db, "SELECT 1 FROM books_settings WHERE bookid = ?1 AND profileid = 1 LIMIT 1", -1, &has_bs, NULL);
        sqlite3_prepare_v2(db, "UPDATE books_settings SET completed_ts = NULL WHERE bookid = ?1 AND profileid = 1 AND IFNULL(completed,0) = 0", -1, &clr_cts, NULL);

        if (state_json && find_b) {
            /* 1. Merge reading positions (last-write-wins by position_ts; never touches completed/cpage/npage) */
            sqlite3_stmt *js = NULL, *up = NULL;
            if (sqlite3_prepare_v2(db,
                    "SELECT lower(IFNULL(json_extract(value,'$.fh'),'')),"
                    " IFNULL(json_extract(value,'$.position'),''),"
                    " IFNULL(json_extract(value,'$.ts'),0)"
                    " FROM json_each(?1, '$.pos')", -1, &js, NULL) == SQLITE_OK &&
                sqlite3_prepare_v2(db,
                    "INSERT INTO books_settings(bookid, profileid, position, position_ts)"
                    " VALUES(?1, 1, ?2, ?3)"
                    " ON CONFLICT(bookid, profileid) DO UPDATE SET"
                    "  position = excluded.position,"
                    "  position_ts = excluded.position_ts"
                    " WHERE length(IFNULL(excluded.position,'')) > 0"
                    "  AND (excluded.position_ts > IFNULL(books_settings.position_ts,0)"
                    "       OR (excluded.position_ts >= IFNULL(books_settings.position_ts,0)"
                    "           AND length(IFNULL(books_settings.position,'')) = 0))",
                    -1, &up, NULL) == SQLITE_OK) {
                sqlite3_bind_text(js, 1, state_json, -1, SQLITE_TRANSIENT);
                while (sqlite3_step(js) == SQLITE_ROW) {
                    const char *fh = (const char *)sqlite3_column_text(js, 0);
                    const char *pos = (const char *)sqlite3_column_text(js, 1);
                    long long ts = sqlite3_column_int64(js, 2);
                    unsigned char hblob[16];
                    if (!fh || !pos || !*pos || ts <= 0 || !parse_hex_blob16(fh, hblob)) continue;
                    sqlite3_reset(find_b);
                    sqlite3_bind_blob(find_b, 1, hblob, 16, SQLITE_TRANSIENT);
                    if (sqlite3_step(find_b) != SQLITE_ROW) continue;
                    long long bid = sqlite3_column_int64(find_b, 0);
                    int had_row = 0;
                    if (has_bs) {
                        sqlite3_reset(has_bs);
                        sqlite3_bind_int64(has_bs, 1, bid);
                        if (sqlite3_step(has_bs) == SQLITE_ROW) had_row = 1;
                    }
                    sqlite3_reset(up);
                    sqlite3_bind_int64(up, 1, bid);
                    sqlite3_bind_text(up, 2, pos, -1, SQLITE_TRANSIENT);
                    sqlite3_bind_int64(up, 3, ts);
                    if (sqlite3_step(up) == SQLITE_DONE && !had_row && clr_cts) {
                        sqlite3_reset(clr_cts);
                        sqlite3_bind_int64(clr_cts, 1, bid);
                        sqlite3_step(clr_cts);
                    }
                }
            }
            if (js) sqlite3_finalize(js);
            if (up) sqlite3_finalize(up);

            /* 2. Merge favorites (last-write-wins by favorite_ts) */
            js = NULL; up = NULL;
            if (sqlite3_prepare_v2(db,
                    "SELECT lower(IFNULL(json_extract(value,'$.fh'),'')),"
                    " IFNULL(json_extract(value,'$.v'),0),"
                    " IFNULL(json_extract(value,'$.ts'),0)"
                    " FROM json_each(?1, '$.fav')", -1, &js, NULL) == SQLITE_OK &&
                sqlite3_prepare_v2(db,
                    "INSERT INTO books_settings(bookid, profileid, favorite, favorite_ts)"
                    " VALUES(?1, 1, ?2, ?3)"
                    " ON CONFLICT(bookid, profileid) DO UPDATE SET"
                    "  favorite = excluded.favorite,"
                    "  favorite_ts = excluded.favorite_ts"
                    " WHERE excluded.favorite_ts > IFNULL(books_settings.favorite_ts,0)",
                    -1, &up, NULL) == SQLITE_OK) {
                sqlite3_bind_text(js, 1, state_json, -1, SQLITE_TRANSIENT);
                while (sqlite3_step(js) == SQLITE_ROW) {
                    const char *fh = (const char *)sqlite3_column_text(js, 0);
                    int fav = sqlite3_column_int(js, 1) ? 1 : 0;
                    long long ts = sqlite3_column_int64(js, 2);
                    unsigned char hblob[16];
                    if (!fh || ts <= 0 || !parse_hex_blob16(fh, hblob)) continue;
                    sqlite3_reset(find_b);
                    sqlite3_bind_blob(find_b, 1, hblob, 16, SQLITE_TRANSIENT);
                    if (sqlite3_step(find_b) != SQLITE_ROW) continue;
                    long long bid = sqlite3_column_int64(find_b, 0);
                    int had_row = 0;
                    if (has_bs) {
                        sqlite3_reset(has_bs);
                        sqlite3_bind_int64(has_bs, 1, bid);
                        if (sqlite3_step(has_bs) == SQLITE_ROW) had_row = 1;
                    }
                    sqlite3_reset(up);
                    sqlite3_bind_int64(up, 1, bid);
                    sqlite3_bind_int(up, 2, fav);
                    sqlite3_bind_int64(up, 3, ts);
                    if (sqlite3_step(up) == SQLITE_DONE && !had_row && clr_cts) {
                        sqlite3_reset(clr_cts);
                        sqlite3_bind_int64(clr_cts, 1, bid);
                        sqlite3_step(clr_cts);
                    }
                }
            }
            if (js) sqlite3_finalize(js);
            if (up) sqlite3_finalize(up);

            /* 3. Merge collections (last-write-wins by bookshelfs_books.ts; supports add/remove/delete) */
            sqlite3_stmt *fs = NULL, *is = NULL, *us = NULL, *ub = NULL;
            js = NULL;
            if (sqlite3_prepare_v2(db,
                    "SELECT lower(IFNULL(json_extract(value,'$.fh'),'')),"
                    " IFNULL(json_extract(value,'$.name'),''),"
                    " IFNULL(json_extract(value,'$.del'),0),"
                    " IFNULL(json_extract(value,'$.ts'),0)"
                    " FROM json_each(?1, '$.col')", -1, &js, NULL) == SQLITE_OK &&
                sqlite3_prepare_v2(db, "SELECT id FROM bookshelfs WHERE name = ?1 COLLATE NOCASE LIMIT 1", -1, &fs, NULL) == SQLITE_OK &&
                sqlite3_prepare_v2(db, "INSERT INTO bookshelfs(name, is_deleted, ts, uuid) VALUES(?1, ?2, ?3, ?4)", -1, &is, NULL) == SQLITE_OK &&
                sqlite3_prepare_v2(db, "UPDATE bookshelfs SET is_deleted = 0, ts = MAX(IFNULL(ts,0), ?2) WHERE id = ?1", -1, &us, NULL) == SQLITE_OK &&
                sqlite3_prepare_v2(db,
                    "INSERT INTO bookshelfs_books(bookshelfid, bookid, ts, is_deleted)"
                    " VALUES(?1, ?2, ?3, ?4)"
                    " ON CONFLICT(bookshelfid, bookid) DO UPDATE SET"
                    "  ts = excluded.ts,"
                    "  is_deleted = excluded.is_deleted"
                    " WHERE excluded.ts > IFNULL(bookshelfs_books.ts,0)",
                    -1, &ub, NULL) == SQLITE_OK) {
                sqlite3_bind_text(js, 1, state_json, -1, SQLITE_TRANSIENT);
                while (sqlite3_step(js) == SQLITE_ROW) {
                    const char *fh = (const char *)sqlite3_column_text(js, 0);
                    const char *cname = (const char *)sqlite3_column_text(js, 1);
                    int del = sqlite3_column_int(js, 2) ? 1 : 0;
                    long long ts = sqlite3_column_int64(js, 3);
                    unsigned char hblob[16];
                    if (!fh || !cname || !*cname || ts <= 0 || !parse_hex_blob16(fh, hblob)) continue;
                    sqlite3_reset(find_b);
                    sqlite3_bind_blob(find_b, 1, hblob, 16, SQLITE_TRANSIENT);
                    if (sqlite3_step(find_b) != SQLITE_ROW) continue;
                    long long bid = sqlite3_column_int64(find_b, 0);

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
                        if (sqlite3_step(is) == SQLITE_DONE) sid = sqlite3_last_insert_rowid(db);
                    } else if (!del) {
                        sqlite3_reset(us);
                        sqlite3_bind_int64(us, 1, sid);
                        sqlite3_bind_int64(us, 2, ts);
                        sqlite3_step(us);
                    }
                    if (sid <= 0) continue;
                    sqlite3_reset(ub);
                    sqlite3_bind_int64(ub, 1, sid);
                    sqlite3_bind_int64(ub, 2, bid);
                    sqlite3_bind_int64(ub, 3, ts);
                    sqlite3_bind_int(ub, 4, del);
                    sqlite3_step(ub);
                }
            }
            if (js) sqlite3_finalize(js);
            if (fs) sqlite3_finalize(fs);
            if (is) sqlite3_finalize(is);
            if (us) sqlite3_finalize(us);
            if (ub) sqlite3_finalize(ub);
        }

        if (clr_cts) sqlite3_finalize(clr_cts);
        if (has_bs) sqlite3_finalize(has_bs);
        if (find_b) sqlite3_finalize(find_b);

        /* Build snapshot JSON inside the same transaction so push matches committed DB state */
        const char *export_sql =
            "SELECT json_object("
            " 'pos', IFNULL((SELECT json_group_array(json_object('fh', fh, 'position', position, 'ts', ts)) FROM ("
            "   SELECT lower(hex(bh.fast_hash)) AS fh, s.position AS position, IFNULL(s.position_ts,0) AS ts"
            "   FROM books_settings s"
            "   JOIN books_fast_hashes bh ON bh.book_id = s.bookid AND typeof(bh.fast_hash) = 'blob' AND length(bh.fast_hash) = 16"
            "   WHERE s.profileid = 1 AND length(IFNULL(s.position,'')) > 0 AND IFNULL(s.position_ts,0) > 0"
            " )), json('[]')),"
            " 'fav', IFNULL((SELECT json_group_array(json_object('fh', fh, 'v', v, 'ts', ts)) FROM ("
            "   SELECT lower(hex(bh.fast_hash)) AS fh, IFNULL(s.favorite,0) AS v, IFNULL(s.favorite_ts,0) AS ts"
            "   FROM books_settings s"
            "   JOIN books_fast_hashes bh ON bh.book_id = s.bookid AND typeof(bh.fast_hash) = 'blob' AND length(bh.fast_hash) = 16"
            "   WHERE s.profileid = 1 AND IFNULL(s.favorite_ts,0) > 0"
            " )), json('[]')),"
            " 'col', IFNULL((SELECT json_group_array(json_object('fh', fh, 'name', name, 'del', del, 'ts', ts)) FROM ("
            "   SELECT lower(hex(bh.fast_hash)) AS fh, sh.name AS name,"
            "          CASE WHEN IFNULL(sh.is_deleted,0) != 0 OR IFNULL(sb.is_deleted,0) != 0 THEN 1 ELSE 0 END AS del,"
            "          MAX(IFNULL(sb.ts,0), IFNULL(sh.ts,0)) AS ts"
            "   FROM bookshelfs_books sb"
            "   JOIN bookshelfs sh ON sh.id = sb.bookshelfid"
            "   JOIN books_fast_hashes bh ON bh.book_id = sb.bookid AND typeof(bh.fast_hash) = 'blob' AND length(bh.fast_hash) = 16"
            "   WHERE length(IFNULL(sh.name,'')) > 0 AND MAX(IFNULL(sb.ts,0), IFNULL(sh.ts,0)) > 0"
            " )), json('[]'))"
            ");";
        push_readstat_table_to_redis_cmd(db, url, token, "mylib:explorer:state", export_sql, &push_cmd);

        if (sqlite3_exec(db, "COMMIT", NULL, NULL, NULL) != SQLITE_OK) {
            sqlite3_exec(db, "ROLLBACK", NULL, NULL, NULL);
            free(push_cmd);
            push_cmd = NULL;
        }
    }

    free(state_json);
    sqlite3_close(db);

    if (push_cmd) {
        char *pr = upstash_post_cmd(url, token, push_cmd);
        free(pr);
        free(push_cmd);
    }
}

static volatile int *g_db_fix_cancel_flag = NULL;

void bs_db_fix_set_cancel_flag(volatile int *flag)
{
    g_db_fix_cancel_flag = flag;
}

static int is_sync_cancelled(void)
{
    return (g_db_fix_cancel_flag && *g_db_fix_cancel_flag) ? 1 : 0;
}

static int download_url_to_file_ex(void *curl,
                                   int (*easy_setopt)(void *, int, ...),
                                   int (*easy_perform)(void *),
                                   void (*easy_reset)(void *),
                                   const char *url, const char *out_path);

static int download_url_to_file(const char *url, const char *out_path);

static int download_missing_covers_batch(const fixer_book_list *books,
                                         bs_db_fix_progress_cb cb)
{
    mkdir("/mnt/ext1/system/cover_chache", 0755);
    mkdir("/mnt/ext1/system/cover_chache/hashed", 0755);

    int total_missing = 0;
    for (size_t i = 0; i < books->count; ++i) {
        const fixer_book *b = &books->items[i];
        if (!b->pb_fast_hash || !*b->pb_fast_hash) continue;
        if (!b->cover_image || strncmp(b->cover_image, "http", 4) != 0) continue;
        char out_path[512];
        snprintf(out_path, sizeof(out_path),
                 "/mnt/ext1/system/cover_chache/hashed/1%s.png",
                 b->pb_fast_hash);
        struct stat st;
        if (stat(out_path, &st) == 0 && st.st_size > 1024) continue;
        total_missing++;
    }
    if (total_missing == 0) return 0;

    /* Reuse one libcurl dlopen + CURL handle across the entire batch for HTTP/TLS keep-alive. */
    void *lib = dlopen("libcurl.so.4", RTLD_LAZY);
    if (!lib) lib = dlopen("libcurl.so", RTLD_LAZY);
    if (!lib) return 0;

    typedef void *(*init_fn)(void);
    typedef int (*setopt_fn)(void *, int, ...);
    typedef int (*perform_fn)(void *);
    typedef void (*reset_fn)(void *);
    typedef void (*cleanup_fn)(void *);

    init_fn easy_init = (init_fn)dlsym(lib, "curl_easy_init");
    setopt_fn easy_setopt = (setopt_fn)dlsym(lib, "curl_easy_setopt");
    perform_fn easy_perform = (perform_fn)dlsym(lib, "curl_easy_perform");
    reset_fn easy_reset = (reset_fn)dlsym(lib, "curl_easy_reset");
    cleanup_fn easy_cleanup = (cleanup_fn)dlsym(lib, "curl_easy_cleanup");
    if (!easy_init || !easy_setopt || !easy_perform || !easy_cleanup) {
        dlclose(lib);
        return 0;
    }

    void *curl = easy_init();
    if (!curl) {
        dlclose(lib);
        return 0;
    }

    int downloaded = 0;
    int done_count = 0;
    for (size_t i = 0; i < books->count; ++i) {
        if (is_sync_cancelled()) break;

        const fixer_book *b = &books->items[i];
        if (!b->pb_fast_hash || !*b->pb_fast_hash) continue;
        if (!b->cover_image || strncmp(b->cover_image, "http", 4) != 0) continue;

        char out_path[512];
        snprintf(out_path, sizeof(out_path),
                 "/mnt/ext1/system/cover_chache/hashed/1%s.png",
                 b->pb_fast_hash);
        struct stat st;
        if (stat(out_path, &st) == 0 && st.st_size > 1024) continue;

        done_count++;
        char step[96];
        snprintf(step, sizeof(step), "Downloading cover %d/%d...",
                 done_count, total_missing);
        report_prog(cb, 90 + (done_count * 6) / total_missing, step);
        if (is_sync_cancelled()) break;

        if (download_url_to_file_ex(curl, easy_setopt, easy_perform, easy_reset,
                                    b->cover_image, out_path)) {
            downloaded++;
        }
    }

    easy_cleanup(curl);
    dlclose(lib);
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
        const char *up_sql =
            "INSERT INTO books_settings(bookid, profileid, cpage, npage, completed, completed_ts, position_ts)"
            " SELECT ?1, 1, ?2, ?3, ?4, ?5, ?6"
            " WHERE EXISTS (SELECT 1 FROM books_impl WHERE id = ?1)"
            " ON CONFLICT(bookid, profileid) DO UPDATE SET"
            "  cpage = excluded.cpage,"
            "  npage = CASE WHEN excluded.npage > 0 THEN excluded.npage ELSE books_settings.npage END,"
            "  completed = MAX(IFNULL(books_settings.completed,0), excluded.completed),"
            "  completed_ts = CASE"
            "    WHEN IFNULL(books_settings.completed_ts,0) > 0 AND IFNULL(excluded.completed_ts,0) > 0"
            "      THEN MIN(books_settings.completed_ts, excluded.completed_ts)"
            "    ELSE MAX(IFNULL(books_settings.completed_ts,0), IFNULL(excluded.completed_ts,0)) END,"
            "  position_ts = excluded.position_ts"
            " WHERE (IFNULL(books_settings.opentime,0) = 0 AND IFNULL(books_settings.position_ts,0) = 0 AND IFNULL(books_settings.cpage,0) = 0 AND IFNULL(books_settings.completed,0) = 0)"
            "    OR excluded.position_ts > IFNULL(books_settings.position_ts,0)";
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
            " WHERE bookid = ?1 AND profileid = 1 AND IFNULL(completed, 0) = 0", -1, &clr_cts, NULL);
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

                int had_row = 0;
                int old_completed = 0;
                long long old_cts = 0;
                if (get_old) {
                    sqlite3_reset(get_old);
                    sqlite3_bind_int64(get_old, 1, target_id);
                    if (sqlite3_step(get_old) == SQLITE_ROW) {
                        had_row = 1;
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
                    /* Restore real historical completed_ts (PocketBook's completed_ts_insert/update
                       triggers overwrite it with strftime('%s','now') on INSERT or completed change). */
                    if (orig_completed == 1) {
                        long long want_cts = (old_completed == 1 && old_cts > 0 && (orig_cts <= 0 || old_cts < orig_cts))
                            ? old_cts : orig_cts;
                        if (want_cts > 0 && fix_cts) {
                            sqlite3_reset(fix_cts);
                            sqlite3_bind_int64(fix_cts, 1, target_id);
                            sqlite3_bind_int64(fix_cts, 2, want_cts);
                            sqlite3_step(fix_cts);
                        }
                    } else if (!had_row && clr_cts) {
                        sqlite3_reset(clr_cts);
                        sqlite3_bind_int64(clr_cts, 1, target_id);
                        sqlite3_step(clr_cts);
                    }
                    restored++;
                } else if (orig_completed == 1 && orig_cts > 0 && old_completed == 1 && old_cts > orig_cts && fix_cts) {
                    /* Pull explorer-3.db back to the earlier historical completed_ts from readstat.db
                       if PocketBook's reader bumped completed_ts when re-opening a finished book. */
                    sqlite3_reset(fix_cts);
                    sqlite3_bind_int64(fix_cts, 1, target_id);
                    sqlite3_bind_int64(fix_cts, 2, orig_cts);
                    sqlite3_step(fix_cts);
                }
            }
            sqlite3_finalize(up);
        }
        if (clr_cts) sqlite3_finalize(clr_cts);
        if (fix_cts) sqlite3_finalize(fix_cts);
        if (get_old) sqlite3_finalize(get_old);
        if (find_fh) sqlite3_finalize(find_fh);
        sqlite3_finalize(sel);
    }
    sqlite3_close(rs);
    return restored;
}

int bs_ensure_explorer_triggers(const char *explorer_path)
{
    if (!explorer_path || !*explorer_path) return -1;

    /* Fast READONLY check: 0 flash writes & minimal lock if already installed. */
    sqlite3 *rdb = NULL;
    int trig_count = 0;
    if (sqlite3_open_v2(explorer_path, &rdb, SQLITE_OPEN_READONLY, NULL) != SQLITE_OK || !rdb) {
        if (rdb) sqlite3_close(rdb);
        return -1;
    }
    sqlite3_busy_timeout(rdb, 1000);
    {
        sqlite3_stmt *st = NULL;
        const char *csql =
            "SELECT COUNT(*) FROM sqlite_master "
            "WHERE type = 'trigger' AND name IN ("
            "  'tr_mylib_mark_read_upd',"
            "  'tr_mylib_mark_read_ins',"
            "  'tr_mylib_mark_unread');";
        if (sqlite3_prepare_v2(rdb, csql, -1, &st, NULL) == SQLITE_OK && st) {
            if (sqlite3_step(st) == SQLITE_ROW) {
                trig_count = sqlite3_column_int(st, 0);
            }
            sqlite3_finalize(st);
        }
    }
    sqlite3_close(rdb);
    if (trig_count >= 3) return 0;

    /* Install triggers once (self-heals after DB reset or firmware table rebuild). */
    char bak[1024];
    int bn = snprintf(bak, sizeof(bak), "%s.mylib-tr-bak", explorer_path);
    if (bn < 0 || (size_t)bn >= sizeof(bak) || !copy_file_atomic(explorer_path, bak)) {
        return -1;
    }

    sqlite3 *db = NULL;
    if (sqlite3_open_v2(explorer_path, &db, SQLITE_OPEN_READWRITE, NULL) != SQLITE_OK || !db) {
        if (db) sqlite3_close(db);
        return -1;
    }
    sqlite3_busy_timeout(db, 3000);

    const char *tr_sql =
        "CREATE TRIGGER IF NOT EXISTS tr_mylib_mark_read_upd "
        "AFTER UPDATE OF completed ON books_settings "
        "WHEN IFNULL(NEW.completed, 0) = 1 "
        " AND (IFNULL(NEW.npage, 0) <= 0 OR IFNULL(NEW.cpage, 0) < NEW.npage) "
        "BEGIN "
        "  UPDATE books_settings "
        "  SET npage = CASE WHEN IFNULL(NEW.npage, 0) > 0 THEN NEW.npage ELSE 100 END, "
        "      cpage = CASE WHEN IFNULL(NEW.npage, 0) > 0 THEN NEW.npage ELSE 100 END "
        "  WHERE bookid = NEW.bookid AND profileid = NEW.profileid; "
        "END; "
        "CREATE TRIGGER IF NOT EXISTS tr_mylib_mark_read_ins "
        "AFTER INSERT ON books_settings "
        "WHEN IFNULL(NEW.completed, 0) = 1 "
        " AND (IFNULL(NEW.npage, 0) <= 0 OR IFNULL(NEW.cpage, 0) < NEW.npage) "
        "BEGIN "
        "  UPDATE books_settings "
        "  SET npage = CASE WHEN IFNULL(NEW.npage, 0) > 0 THEN NEW.npage ELSE 100 END, "
        "      cpage = CASE WHEN IFNULL(NEW.npage, 0) > 0 THEN NEW.npage ELSE 100 END "
        "  WHERE bookid = NEW.bookid AND profileid = NEW.profileid; "
        "END; "
        "CREATE TRIGGER IF NOT EXISTS tr_mylib_mark_unread "
        "AFTER UPDATE OF completed ON books_settings "
        "WHEN IFNULL(OLD.completed, 0) = 1 AND IFNULL(NEW.completed, 0) = 0 "
        " AND IFNULL(NEW.position, '') = IFNULL(OLD.position, '') "
        " AND IFNULL(NEW.opentime, 0) = IFNULL(OLD.opentime, 0) "
        " AND IFNULL(NEW.cpage, 0) = IFNULL(OLD.cpage, 0) "
        "BEGIN "
        "  UPDATE books_settings "
        "  SET cpage = 0 "
        "  WHERE bookid = NEW.bookid AND profileid = NEW.profileid; "
        "END; "
        "UPDATE books_settings SET cpage = npage "
        "WHERE completed = 1 AND npage > 0 AND IFNULL(cpage, 0) < npage; "
        "UPDATE books_settings SET npage = 100, cpage = 100 "
        "WHERE completed = 1 AND IFNULL(npage, 0) <= 0;";

    int ok = 0;
    if (sqlite3_exec(db, "BEGIN IMMEDIATE", NULL, NULL, NULL) == SQLITE_OK) {
        if (sqlite3_exec(db, tr_sql, NULL, NULL, NULL) == SQLITE_OK &&
            sqlite3_exec(db, "COMMIT", NULL, NULL, NULL) == SQLITE_OK) {
            ok = 1;
        } else {
            sqlite3_exec(db, "ROLLBACK", NULL, NULL, NULL);
        }
    }
    sqlite3_close(db);
    return ok ? 0 : -1;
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

    int do_redis = (flags & BS_SYNC_FLAG_REDIS) != 0;
    int do_cleanup = (flags & BS_SYNC_FLAG_CLEANUP) != 0;
    int do_covers = (flags & BS_SYNC_FLAG_COVERS) != 0;

    char url[512] = "";
    char token[512] = "";
    fixer_book_list books;
    memset(&books, 0, sizeof(books));

    if (do_redis || do_covers) {
        if (!config_path || !*config_path) {
            set_msg(out, "Config pbdbfixer.json path is missing");
            return -1;
        }

        report_prog(cb, 10, "Reading configuration...");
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

        if (!parse_config_json(mem, cfg_json, url, token)) {
            free(cfg_json);
            sqlite3_close(mem);
            set_msg(out, "Invalid UPSTASH_REDIS_URL/TOKEN in config");
            return -1;
        }
        free(cfg_json);

        /* Online-only: fetch directly from Upstash Redis (no offline cache fallback). */
        report_prog(cb, 22, "Connecting to Redis...");
        char *resp = fetch_upstash_hgetall(url, token);
        if (!resp) {
            sqlite3_close(mem);
            set_msg(out, "Online sync failed: cannot reach Redis");
            return -1;
        }

        report_prog(cb, 40, "Downloading metadata from Redis...");
        if (!parse_redis_hgetall_json(mem, resp, &books) || books.count == 0) {
            free_book_list(&books);
            free(resp);
            sqlite3_close(mem);
            set_msg(out, "Online sync failed: empty/invalid Redis data");
            return -1;
        }
        free(resp);
        sqlite3_close(mem);
        out->used_redis = 1;
    }

    /* Pull & merge remote readstat before explorer-3.db restore so fresh progress applies on Sync #1. */
    if (do_redis) {
        sync_readstat_with_redis(url, token, cb);
    }

    /* Back up and modify explorer-3.db only when DB operations are requested. */
    if (do_redis || do_cleanup) {
        report_prog(cb, 55, "Backing up library database...");
        char backup_path[1024];
        int bn = snprintf(backup_path, sizeof(backup_path), "%s.pbdbfixer-bak",
                          explorer_path);
        if (bn < 0 || (size_t)bn >= sizeof(backup_path)
            || !copy_file_atomic(explorer_path, backup_path)) {
            free_book_list(&books);
            set_msg(out, "Could not create library database backup");
            return -1;
        }

        sqlite3 *db = NULL;
        if (sqlite3_open_v2(explorer_path, &db, SQLITE_OPEN_READWRITE, NULL)
            != SQLITE_OK) {
            if (db)
                sqlite3_close(db);
            free_book_list(&books);
            set_msg(out, "Could not open library database");
            return -1;
        }
        sqlite3_busy_timeout(db, 5000);
        sqlite3_exec(db, "PRAGMA foreign_keys = OFF", NULL, NULL, NULL);

        if (sqlite3_exec(db, "BEGIN IMMEDIATE", NULL, NULL, NULL) != SQLITE_OK) {
            sqlite3_close(db);
            free_book_list(&books);
            set_msg(out, "Library database is busy");
            return -1;
        }

        int tx_ok = 1;
        if (do_redis) {
            report_prog(cb, 68, "Syncing book metadata & genres...");
            tx_ok = sync_json_to_db(db, &books, out);
            if (tx_ok) {
                out->books_synced = sync_sort_fields(db);
                report_prog(cb, 86, "Restoring reading progress...");
                out->progress_fixed = restore_progress_from_readstat(db);
            }
        }
        if (tx_ok && do_cleanup) {
            report_prog(cb, 78, "Cleaning ghost books...");
            out->ghost_books_cleaned = remove_ghost_books(db);
        }
        if (tx_ok && sqlite3_exec(db, "COMMIT", NULL, NULL, NULL) == SQLITE_OK) {
            out->ok = 1;
        } else {
            const char *err = sqlite3_errmsg(db);
            snprintf(out->message, sizeof(out->message),
                     "Failed updating DB: %s",
                     (err && *err) ? err : "unknown error");
            sqlite3_exec(db, "ROLLBACK", NULL, NULL, NULL);
            sqlite3_close(db);
            free_book_list(&books);
            return -1;
        }
        sqlite3_close(db);
    } else {
        out->ok = 1;
    }

    if (do_covers) {
        out->covers_downloaded = download_missing_covers_batch(&books, cb);
    }
    free_book_list(&books);

    if (do_cleanup) {
        out->system_folders_cleaned = clean_system_folders(storage_root);
    }
    if (do_redis && !is_sync_cancelled()) {
        sync_explorer_state_with_redis(explorer_path, url, token, cb);
    }
    int was_cancelled = is_sync_cancelled();
    report_prog(cb, 100, was_cancelled ? "Sync cancelled." : "Sync complete.");

    {
        char *p = out->message;
        size_t rem = sizeof(out->message);
        int wrote = 0;
        if (do_redis) {
            int n = snprintf(p, rem, "Books updated: %d\n", out->books_updated);
            if (n > 0 && (size_t)n < rem) { p += n; rem -= (size_t)n; wrote++; }
            if (out->progress_fixed > 0) {
                n = snprintf(p, rem, "Reading progress restored: %d\n", out->progress_fixed);
                if (n > 0 && (size_t)n < rem) { p += n; rem -= (size_t)n; wrote++; }
            }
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
            int n = snprintf(p, rem,
                             was_cancelled ? "Covers downloaded: %d (cancelled)\n"
                                           : "Covers downloaded: %d\n",
                             out->covers_downloaded);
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

int bs_db_fix_run_online(const char *explorer_path, const char *config_path,
                         const char *storage_root, bs_db_fix_progress_cb cb,
                         bs_db_fix_result *out)
{
    return bs_db_fix_run_with_flags(explorer_path, config_path, storage_root,
                                    BS_SYNC_FLAG_ALL, cb, out);
}

static int download_url_to_file_ex(void *curl,
                                   int (*easy_setopt)(void *, int, ...),
                                   int (*easy_perform)(void *),
                                   void (*easy_reset)(void *),
                                   const char *url, const char *out_path)
{
    enum {
        OPT_WRITEDATA = 10001,
        OPT_URL = 10002,
        OPT_WRITEFUNCTION = 20011,
        OPT_FOLLOWLOCATION = 52,
        OPT_TIMEOUT = 13,
        OPT_CONNECTTIMEOUT = 78,
        OPT_SSL_VERIFYPEER = 64,
        OPT_SSL_VERIFYHOST = 81
    };

    if (!curl || !easy_setopt || !easy_perform || !url || !out_path) return 0;
    if (easy_reset) easy_reset(curl);

    curl_buf buf;
    memset(&buf, 0, sizeof(buf));
    easy_setopt(curl, OPT_URL, url);
    easy_setopt(curl, OPT_FOLLOWLOCATION, 1L);
    easy_setopt(curl, OPT_WRITEFUNCTION, curl_write_cb);
    easy_setopt(curl, OPT_WRITEDATA, &buf);
    easy_setopt(curl, OPT_CONNECTTIMEOUT, 6L);
    easy_setopt(curl, OPT_TIMEOUT, 12L);
    easy_setopt(curl, OPT_SSL_VERIFYPEER, 1L);
    easy_setopt(curl, OPT_SSL_VERIFYHOST, 2L);

    int res = easy_perform(curl);

    if (res != 0 || buf.overflow || !buf.data || buf.size < 64) {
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
                fclose(fp);
                ok = (wr == buf.size);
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
    int cfg_ok = parse_config_json(mem, cfg_json, url, token);
    parse_json_str_field(mem, cfg_json, "$.GOOGLE_DRIVE_CLIENT_ID", gd_id, sizeof(gd_id));
    parse_json_str_field(mem, cfg_json, "$.GOOGLE_DRIVE_CLIENT_SECRET", gd_secret, sizeof(gd_secret));
    parse_json_str_field(mem, cfg_json, "$.GOOGLE_DRIVE_REFRESH_TOKEN", gd_refresh, sizeof(gd_refresh));
    free(cfg_json);

    if (!cfg_ok || !gd_id[0] || !gd_secret[0] || !gd_refresh[0]) {
        sqlite3_close(mem);
        if (msg_out && msg_sz > 0) snprintf(msg_out, msg_sz, "Missing GDrive/Redis config");
        return -1;
    }

    report_prog(cb, 2, "Looking up GDrive file ID...");
    char *resp = fetch_upstash_hgetall(url, token);
    if (!resp) {
        sqlite3_close(mem);
        if (msg_out && msg_sz > 0) snprintf(msg_out, msg_sz, "Cannot reach Redis");
        return -1;
    }

    char drive_id[256] = "";
    const char *sql =
        "SELECT IFNULL(json_extract(value,'$.driveFileId'),'') "
        "FROM json_each(json_extract(?1,'$.result')) "
        "WHERE (key + 0) % 2 = 1 "
        "AND length(IFNULL(json_extract(value,'$.driveFileId'),'')) > 4 "
        "AND ( "
        "  (length(?2) > 0 AND lower(IFNULL(COALESCE(json_extract(value,'$.pocketbookFastHash'),json_extract(value,'$.metadata.pocketbookFastHash')),'')) = lower(?2)) "
        "  OR (length(?2) = 0 AND length(?3) > 0 AND lower(IFNULL(json_extract(value,'$.metadata.title'),'')) = lower(?3)) "
        ") "
        "LIMIT 1;";
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(mem, sql, -1, &st, NULL) == SQLITE_OK) {
        sqlite3_bind_text(st, 1, resp, -1, SQLITE_STATIC);
        sqlite3_bind_text(st, 2, fast_hash ? fast_hash : "", -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(st, 3, title ? title : "", -1, SQLITE_TRANSIENT);
        if (sqlite3_step(st) == SQLITE_ROW) {
            const char *did = (const char *)sqlite3_column_text(st, 0);
            if (did) snprintf(drive_id, sizeof(drive_id), "%s", did);
        }
        sqlite3_finalize(st);
    }
    free(resp);

    if (!drive_id[0]) {
        sqlite3_close(mem);
        if (msg_out && msg_sz > 0) snprintf(msg_out, msg_sz, "No driveFileId in Redis");
        return -1;
    }

    enum {
        OPT_WRITEDATA = 10001,
        OPT_URL = 10002,
        OPT_POSTFIELDS = 10015,
        OPT_HTTPHEADER = 10023,
        OPT_WRITEFUNCTION = 20011,
        OPT_XFERINFOFUNCTION = 20219,
        OPT_XFERINFODATA = 10057,
        OPT_NOPROGRESS = 43,
        OPT_POST = 47,
        OPT_FOLLOWLOCATION = 52,
        OPT_TIMEOUT = 13,
        OPT_CONNECTTIMEOUT = 78,
        OPT_SSL_VERIFYPEER = 64,
        OPT_SSL_VERIFYHOST = 81
    };

    void *lib = dlopen("libcurl.so.4", RTLD_LAZY);
    if (!lib) lib = dlopen("libcurl.so", RTLD_LAZY);
    if (!lib) {
        sqlite3_close(mem);
        if (msg_out && msg_sz > 0) snprintf(msg_out, msg_sz, "libcurl unavailable");
        return -1;
    }

    typedef void *(*init_fn)(void);
    typedef int (*setopt_fn)(void *, int, ...);
    typedef int (*perform_fn)(void *);
    typedef void (*cleanup_fn)(void *);
    typedef void *(*slist_append_fn)(void *, const char *);
    typedef void (*slist_free_fn)(void *);

    init_fn easy_init = (init_fn)dlsym(lib, "curl_easy_init");
    setopt_fn easy_setopt = (setopt_fn)dlsym(lib, "curl_easy_setopt");
    perform_fn easy_perform = (perform_fn)dlsym(lib, "curl_easy_perform");
    cleanup_fn easy_cleanup = (cleanup_fn)dlsym(lib, "curl_easy_cleanup");
    slist_append_fn slist_append = (slist_append_fn)dlsym(lib, "curl_slist_append");
    slist_free_fn slist_free = (slist_free_fn)dlsym(lib, "curl_slist_free_all");
    if (!easy_init || !easy_setopt || !easy_perform || !easy_cleanup || !slist_append || !slist_free) {
        dlclose(lib);
        sqlite3_close(mem);
        if (msg_out && msg_sz > 0) snprintf(msg_out, msg_sz, "libcurl symbol missing");
        return -1;
    }

    /* Step 1: Exchange refresh_token for access_token */
    report_prog(cb, 5, "Authenticating with Google Drive...");
    char post_body[1200];
    snprintf(post_body, sizeof(post_body),
             "grant_type=refresh_token&client_id=%s&client_secret=%s&refresh_token=%s",
             gd_id, gd_secret, gd_refresh);
    void *curl = easy_init();
    if (!curl) {
        dlclose(lib);
        sqlite3_close(mem);
        return -1;
    }
    curl_buf tok_buf;
    memset(&tok_buf, 0, sizeof(tok_buf));
    easy_setopt(curl, OPT_URL, "https://oauth2.googleapis.com/token");
    easy_setopt(curl, OPT_POST, 1L);
    easy_setopt(curl, OPT_POSTFIELDS, post_body);
    easy_setopt(curl, OPT_WRITEFUNCTION, curl_write_cb);
    easy_setopt(curl, OPT_WRITEDATA, &tok_buf);
    easy_setopt(curl, OPT_CONNECTTIMEOUT, 10L);
    easy_setopt(curl, OPT_TIMEOUT, 20L);
    easy_setopt(curl, OPT_SSL_VERIFYPEER, 1L);
    easy_setopt(curl, OPT_SSL_VERIFYHOST, 2L);
    int trc = easy_perform(curl);
    easy_cleanup(curl);

    char access_token[2048] = "";
    if (trc == 0 && tok_buf.data && tok_buf.size > 0) {
        parse_json_str_field(mem, tok_buf.data, "$.access_token", access_token, sizeof(access_token));
    }
    free(tok_buf.data);
    sqlite3_close(mem);

    if (!access_token[0]) {
        dlclose(lib);
        if (msg_out && msg_sz > 0) snprintf(msg_out, msg_sz, "GDrive auth failed");
        return -1;
    }

    /* Step 2: Stream file from Google Drive API v3 to disk with live progress */
    char tmp[1024];
    snprintf(tmp, sizeof(tmp), "%s.tmp", out_path);
    FILE *fp = fopen(tmp, "wb");
    if (!fp) {
        dlclose(lib);
        if (msg_out && msg_sz > 0) snprintf(msg_out, msg_sz, "Cannot write file");
        return -1;
    }

    char dl_url[512];
    snprintf(dl_url, sizeof(dl_url),
             "https://www.googleapis.com/drive/v3/files/%s?alt=media", drive_id);
    char auth_hdr[2200];
    snprintf(auth_hdr, sizeof(auth_hdr), "Authorization: Bearer %s", access_token);
    void *headers = slist_append(NULL, auth_hdr);

    curl = easy_init();
    if (!curl) {
        fclose(fp);
        unlink(tmp);
        slist_free(headers);
        dlclose(lib);
        if (msg_out && msg_sz > 0) snprintf(msg_out, msg_sz, "curl init failed");
        return -1;
    }
    gdrive_prog_ctx pctx;
    pctx.cb = cb;
    pctx.last_pct = 0;

    easy_setopt(curl, OPT_URL, dl_url);
    easy_setopt(curl, OPT_HTTPHEADER, headers);
    easy_setopt(curl, OPT_FOLLOWLOCATION, 1L);
    easy_setopt(curl, OPT_WRITEFUNCTION, gdrive_file_write_cb);
    easy_setopt(curl, OPT_WRITEDATA, fp);
    easy_setopt(curl, OPT_NOPROGRESS, 0L);
    easy_setopt(curl, OPT_XFERINFOFUNCTION, gdrive_xferinfo_cb);
    easy_setopt(curl, OPT_XFERINFODATA, &pctx);
    easy_setopt(curl, OPT_CONNECTTIMEOUT, 15L);
    easy_setopt(curl, OPT_TIMEOUT, 120L);
    easy_setopt(curl, OPT_SSL_VERIFYPEER, 1L);
    easy_setopt(curl, OPT_SSL_VERIFYHOST, 2L);

    int drc = easy_perform(curl);
    fclose(fp);
    slist_free(headers);
    easy_cleanup(curl);
    dlclose(lib);

    struct stat st_out;
    if (drc != 0 || stat(tmp, &st_out) != 0 || st_out.st_size < 128) {
        unlink(tmp);
        if (msg_out && msg_sz > 0) snprintf(msg_out, msg_sz, "GDrive download failed");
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
    void *lib = dlopen("libcurl.so.4", RTLD_LAZY);
    if (!lib) lib = dlopen("libcurl.so", RTLD_LAZY);
    if (!lib) return 0;

    typedef void *(*init_fn)(void);
    typedef int (*setopt_fn)(void *, int, ...);
    typedef int (*perform_fn)(void *);
    typedef void (*reset_fn)(void *);
    typedef void (*cleanup_fn)(void *);

    init_fn easy_init = (init_fn)dlsym(lib, "curl_easy_init");
    setopt_fn easy_setopt = (setopt_fn)dlsym(lib, "curl_easy_setopt");
    perform_fn easy_perform = (perform_fn)dlsym(lib, "curl_easy_perform");
    reset_fn easy_reset = (reset_fn)dlsym(lib, "curl_easy_reset");
    cleanup_fn easy_cleanup = (cleanup_fn)dlsym(lib, "curl_easy_cleanup");
    if (!easy_init || !easy_setopt || !easy_perform || !easy_cleanup) {
        dlclose(lib);
        return 0;
    }
    void *curl = easy_init();
    if (!curl) {
        dlclose(lib);
        return 0;
    }
    int ok = download_url_to_file_ex(curl, easy_setopt, easy_perform, easy_reset, url, out_path);
    easy_cleanup(curl);
    dlclose(lib);
    return ok;
}

int bs_download_cover_from_redis(const char *config_path,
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
    if (!parse_config_json(mem, cfg_json, url, token)) {
        free(cfg_json);
        sqlite3_close(mem);
        if (msg_out && msg_sz > 0) snprintf(msg_out, msg_sz, "Invalid Redis config");
        return -1;
    }
    free(cfg_json);

    char *resp = fetch_upstash_hgetall(url, token);
    if (!resp) {
        sqlite3_close(mem);
        if (msg_out && msg_sz > 0) snprintf(msg_out, msg_sz, "Cannot reach Redis");
        return -1;
    }

    char cover_url[1024] = "";
    const char *sql =
        "SELECT COALESCE(json_extract(value,'$.metadata.cover_image'),'') "
        "FROM json_each(json_extract(?1,'$.result')) "
        "WHERE (key + 0) % 2 = 1 "
        "AND length(IFNULL(json_extract(value,'$.metadata.cover_image'),'')) > 8 "
        "AND ( "
        "  (length(?2) > 0 AND lower(IFNULL(COALESCE(json_extract(value,'$.pocketbookFastHash'),json_extract(value,'$.metadata.pocketbookFastHash')),'')) = lower(?2)) "
        "  OR (length(?2) = 0 AND length(?3) > 0 AND lower(IFNULL(json_extract(value,'$.metadata.title'),'')) = lower(?3)) "
        ") "
        "LIMIT 1;";
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(mem, sql, -1, &st, NULL) == SQLITE_OK) {
        sqlite3_bind_text(st, 1, resp, -1, SQLITE_STATIC);
        sqlite3_bind_text(st, 2, fast_hash ? fast_hash : "", -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(st, 3, title ? title : "", -1, SQLITE_TRANSIENT);
        if (sqlite3_step(st) == SQLITE_ROW) {
            const char *cu = (const char *)sqlite3_column_text(st, 0);
            if (cu) snprintf(cover_url, sizeof(cover_url), "%s", cu);
        }
        sqlite3_finalize(st);
    }
    free(resp);
    sqlite3_close(mem);

    if (strncmp(cover_url, "http", 4) != 0) {
        if (msg_out && msg_sz > 0) snprintf(msg_out, msg_sz, "No cover_image in Redis");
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

    sqlite3 *db = NULL;
    if (sqlite3_open_v2(explorer_path, &db, SQLITE_OPEN_READWRITE, NULL) != SQLITE_OK || !db) {
        if (db) sqlite3_close(db);
        return -1;
    }
    sqlite3_busy_timeout(db, 3000);
    if (sqlite3_exec(db, "BEGIN IMMEDIATE", NULL, NULL, NULL) == SQLITE_OK) {
        sqlite3_stmt *st = NULL;
        if (sqlite3_prepare_v2(db, "UPDATE files SET fast_hash = ?1 WHERE book_id = ?2", -1, &st, NULL) == SQLITE_OK) {
            sqlite3_bind_blob(st, 1, hash_blob, 16, SQLITE_TRANSIENT);
            sqlite3_bind_int64(st, 2, book_id);
            sqlite3_step(st);
            sqlite3_finalize(st);
        }
        if (sqlite3_prepare_v2(db, "DELETE FROM books_fast_hashes WHERE book_id = ?1", -1, &st, NULL) == SQLITE_OK) {
            sqlite3_bind_int64(st, 1, book_id);
            sqlite3_step(st);
            sqlite3_finalize(st);
        }
        if (sqlite3_prepare_v2(db, "INSERT OR IGNORE INTO books_fast_hashes(fast_hash, book_id) VALUES(?1, ?2)", -1, &st, NULL) == SQLITE_OK) {
            sqlite3_bind_blob(st, 1, hash_blob, 16, SQLITE_TRANSIENT);
            sqlite3_bind_int64(st, 2, book_id);
            sqlite3_step(st);
            sqlite3_finalize(st);
        }
        if (sqlite3_prepare_v2(db, "UPDATE books_impl SET pending_fast_hash = NULL WHERE id = ?1", -1, &st, NULL) == SQLITE_OK) {
            sqlite3_bind_int64(st, 1, book_id);
            sqlite3_step(st);
            sqlite3_finalize(st);
        }
        /* Reset reading position when fast_hash changed (e.g. PDF replaced with EPUB) to prevent reader crash */
        if (old_hash && strlen(old_hash) == 32) {
            int hash_changed = 0;
            for (int hi = 0; hi < 32; ++hi) {
                if (tolower((unsigned char)old_hash[hi]) != new_low[hi]) {
                    hash_changed = 1;
                    break;
                }
            }
            if (hash_changed &&
                sqlite3_prepare_v2(db, "UPDATE books_settings SET position = NULL WHERE bookid = ?1", -1, &st, NULL) == SQLITE_OK) {
                sqlite3_bind_int64(st, 1, book_id);
                sqlite3_step(st);
                sqlite3_finalize(st);
            }
        }
        sqlite3_exec(db, "COMMIT", NULL, NULL, NULL);
    }
    sqlite3_close(db);

    if (old_hash && strlen(old_hash) == 32) {
        char old_low[33];
        for (int i = 0; i < 32; ++i)
            old_low[i] = (char)tolower((unsigned char)old_hash[i]);
        old_low[32] = '\0';
        sqlite3 *rs = NULL;
        if (sqlite3_open_v2("/mnt/ext1/system/pbreadstats/readstat.db", &rs, SQLITE_OPEN_READWRITE, NULL) == SQLITE_OK && rs) {
            sqlite3_busy_timeout(rs, 3000);
            if (sqlite3_exec(rs, "BEGIN IMMEDIATE", NULL, NULL, NULL) == SQLITE_OK) {
                sqlite3_stmt *rst = NULL;
                if (sqlite3_prepare_v2(rs,
                        "INSERT INTO books(fast_hash, title, author, cover, cpage, npage, completed, completed_ts, last_seen)"
                        " SELECT ?1, title, author, '1' || ?1, cpage, npage, completed, completed_ts, last_seen"
                        " FROM books WHERE lower(fast_hash) = ?2"
                        " ON CONFLICT(fast_hash) DO UPDATE SET"
                        "  cpage = CASE WHEN IFNULL(excluded.last_seen,0) >= IFNULL(books.last_seen,0) THEN excluded.cpage ELSE books.cpage END,"
                        "  npage = MAX(IFNULL(books.npage,0), IFNULL(excluded.npage,0)),"
                        "  completed = MAX(IFNULL(books.completed,0), IFNULL(excluded.completed,0)),"
                        "  completed_ts = CASE"
            "    WHEN IFNULL(books.completed_ts,0) > 0 AND IFNULL(excluded.completed_ts,0) > 0"
            "      THEN MIN(books.completed_ts, excluded.completed_ts)"
            "    ELSE MAX(IFNULL(books.completed_ts,0), IFNULL(excluded.completed_ts,0)) END,"
                        "  last_seen = MAX(IFNULL(books.last_seen,0), IFNULL(excluded.last_seen,0))",
                        -1, &rst, NULL) == SQLITE_OK) {
                    sqlite3_bind_text(rst, 1, new_low, 32, SQLITE_TRANSIENT);
                    sqlite3_bind_text(rst, 2, old_low, 32, SQLITE_TRANSIENT);
                    sqlite3_step(rst);
                    sqlite3_finalize(rst);
                }
                if (strcmp(old_low, new_low) != 0 && sqlite3_prepare_v2(rs, "DELETE FROM books WHERE lower(fast_hash) = ?1", -1, &rst, NULL) == SQLITE_OK) {
                    sqlite3_bind_text(rst, 1, old_low, 32, SQLITE_TRANSIENT);
                    sqlite3_step(rst);
                    sqlite3_finalize(rst);
                }
                if (sqlite3_prepare_v2(rs,
                        "INSERT INTO sessions(fast_hash, start_time, end_time, active_seconds, pages_start, pages_end, recovered)"
                        " SELECT ?1, start_time, end_time, active_seconds, pages_start, pages_end, recovered"
                        " FROM sessions WHERE lower(fast_hash) = ?2"
                        " ON CONFLICT(fast_hash, start_time) DO UPDATE SET"
                        "  end_time = MAX(sessions.end_time, excluded.end_time),"
                        "  active_seconds = MAX(sessions.active_seconds, excluded.active_seconds),"
                        "  pages_start = COALESCE(sessions.pages_start, excluded.pages_start),"
                        "  pages_end = CASE WHEN excluded.end_time >= sessions.end_time THEN excluded.pages_end ELSE sessions.pages_end END,"
                        "  recovered = MIN(sessions.recovered, excluded.recovered)",
                        -1, &rst, NULL) == SQLITE_OK) {
                    sqlite3_bind_text(rst, 1, new_low, 32, SQLITE_TRANSIENT);
                    sqlite3_bind_text(rst, 2, old_low, 32, SQLITE_TRANSIENT);
                    sqlite3_step(rst);
                    sqlite3_finalize(rst);
                }
                if (strcmp(old_low, new_low) != 0 && sqlite3_prepare_v2(rs, "DELETE FROM sessions WHERE lower(fast_hash) = ?1", -1, &rst, NULL) == SQLITE_OK) {
                    sqlite3_bind_text(rst, 1, old_low, 32, SQLITE_TRANSIENT);
                    sqlite3_step(rst);
                    sqlite3_finalize(rst);
                }
                if (strcmp(old_low, new_low) != 0) {
                    long long now_ts = (long long)time(NULL);
                    sqlite3_exec(rs,
                        "CREATE TABLE IF NOT EXISTS retired_hashes ("
                        "  old_hash TEXT PRIMARY KEY,"
                        "  new_hash TEXT NOT NULL,"
                        "  ts INTEGER NOT NULL DEFAULT 0);",
                        NULL, NULL, NULL);
                    if (sqlite3_prepare_v2(rs,
                            "UPDATE retired_hashes SET new_hash = ?1, ts = ?3 WHERE lower(new_hash) = ?2",
                            -1, &rst, NULL) == SQLITE_OK) {
                        sqlite3_bind_text(rst, 1, new_low, 32, SQLITE_TRANSIENT);
                        sqlite3_bind_text(rst, 2, old_low, 32, SQLITE_TRANSIENT);
                        sqlite3_bind_int64(rst, 3, now_ts);
                        sqlite3_step(rst);
                        sqlite3_finalize(rst);
                    }
                    if (sqlite3_prepare_v2(rs,
                            "INSERT INTO retired_hashes(old_hash, new_hash, ts) VALUES(?1, ?2, ?3)"
                            " ON CONFLICT(old_hash) DO UPDATE SET new_hash = excluded.new_hash, ts = excluded.ts",
                            -1, &rst, NULL) == SQLITE_OK) {
                        sqlite3_bind_text(rst, 1, old_low, 32, SQLITE_TRANSIENT);
                        sqlite3_bind_text(rst, 2, new_low, 32, SQLITE_TRANSIENT);
                        sqlite3_bind_int64(rst, 3, now_ts);
                        sqlite3_step(rst);
                        sqlite3_finalize(rst);
                    }
                }
                sqlite3_exec(rs, "COMMIT", NULL, NULL, NULL);
            }
            sqlite3_close(rs);
        }
        /* Keep cached cover visible after fast_hash update */
        if (strcmp(old_low, new_low) != 0) {
            char old_cov[384], new_cov[384];
            struct stat cst;
            snprintf(old_cov, sizeof(old_cov), "/mnt/ext1/system/cover_chache/hashed/1%s.png", old_low);
            snprintf(new_cov, sizeof(new_cov), "/mnt/ext1/system/cover_chache/hashed/1%s.png", new_low);
            if (stat(old_cov, &cst) == 0 && stat(new_cov, &cst) != 0) {
                rename(old_cov, new_cov);
            }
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
    if (sqlite3_exec(db, "BEGIN IMMEDIATE", NULL, NULL, NULL) == SQLITE_OK) {
        long long folder_id = 0;
        sqlite3_stmt *fst = NULL;
        if (sqlite3_prepare_v2(db, "SELECT id FROM folders WHERE name = ?1 COLLATE NOCASE AND storageid = 1 LIMIT 1", -1, &fst, NULL) == SQLITE_OK) {
            sqlite3_bind_text(fst, 1, dir, -1, SQLITE_TRANSIENT);
            if (sqlite3_step(fst) == SQLITE_ROW) folder_id = sqlite3_column_int64(fst, 0);
            sqlite3_finalize(fst);
        }
        if (folder_id <= 0 && sqlite3_prepare_v2(db, "INSERT INTO folders(storageid, name) VALUES(1, ?1)", -1, &fst, NULL) == SQLITE_OK) {
            sqlite3_bind_text(fst, 1, dir, -1, SQLITE_TRANSIENT);
            if (sqlite3_step(fst) == SQLITE_DONE) folder_id = sqlite3_last_insert_rowid(db);
            sqlite3_finalize(fst);
        }
        if (folder_id > 0) {
            unsigned char hash_blob[16];
            int blob_ok = parse_hex_blob16(fast_hash, hash_blob);
            sqlite3_stmt *ist = NULL;
            int updated_local = 0;
            if (sqlite3_prepare_v2(db,
                    "UPDATE files SET folder_id = ?1, filename = ?3, size = ?4, modification_time = ?5, fast_hash = ?6, ext = ?7"
                    " WHERE book_id = ?2 AND storageid = 1",
                    -1, &ist, NULL) == SQLITE_OK) {
                sqlite3_bind_int64(ist, 1, folder_id);
                sqlite3_bind_int64(ist, 2, book_id);
                sqlite3_bind_text(ist, 3, fname, -1, SQLITE_TRANSIENT);
                sqlite3_bind_int64(ist, 4, fsize);
                sqlite3_bind_int64(ist, 5, mtime);
                if (blob_ok) sqlite3_bind_blob(ist, 6, hash_blob, 16, SQLITE_TRANSIENT);
                else sqlite3_bind_text(ist, 6, fast_hash ? fast_hash : "", -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(ist, 7, ext, -1, SQLITE_TRANSIENT);
                if (sqlite3_step(ist) == SQLITE_DONE && sqlite3_changes(db) > 0) {
                    updated_local = 1;
                }
                sqlite3_finalize(ist);
            }
            if (!updated_local && sqlite3_prepare_v2(db,
                    "INSERT INTO files(storageid, folder_id, book_id, filename, size, modification_time, fast_hash, ext)"
                    " VALUES(1, ?1, ?2, ?3, ?4, ?5, ?6, ?7)",
                    -1, &ist, NULL) == SQLITE_OK) {
                sqlite3_bind_int64(ist, 1, folder_id);
                sqlite3_bind_int64(ist, 2, book_id);
                sqlite3_bind_text(ist, 3, fname, -1, SQLITE_TRANSIENT);
                sqlite3_bind_int64(ist, 4, fsize);
                sqlite3_bind_int64(ist, 5, mtime);
                if (blob_ok) sqlite3_bind_blob(ist, 6, hash_blob, 16, SQLITE_TRANSIENT);
                else sqlite3_bind_text(ist, 6, fast_hash ? fast_hash : "", -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(ist, 7, ext, -1, SQLITE_TRANSIENT);
                if (sqlite3_step(ist) == SQLITE_DONE) {
                    updated_local = 1;
                }
                sqlite3_finalize(ist);
            }
            if (updated_local) {
                /* Match native PocketBook local book layout: single storageid=1 row + real books_impl.size */
                if (sqlite3_prepare_v2(db,
                        "DELETE FROM files WHERE book_id = ?1 AND storageid = 2",
                        -1, &ist, NULL) == SQLITE_OK) {
                    sqlite3_bind_int64(ist, 1, book_id);
                    sqlite3_step(ist);
                    sqlite3_finalize(ist);
                }
                if (fsize > 0 && sqlite3_prepare_v2(db,
                        "UPDATE books_impl SET size = ?1 WHERE id = ?2",
                        -1, &ist, NULL) == SQLITE_OK) {
                    sqlite3_bind_int64(ist, 1, fsize);
                    sqlite3_bind_int64(ist, 2, book_id);
                    sqlite3_step(ist);
                    sqlite3_finalize(ist);
                }
            }
            if (blob_ok) {
                if (sqlite3_prepare_v2(db,
                        "DELETE FROM books_fast_hashes WHERE book_id = ?1 AND typeof(fast_hash) = 'text'",
                        -1, &ist, NULL) == SQLITE_OK) {
                    sqlite3_bind_int64(ist, 1, book_id);
                    sqlite3_step(ist);
                    sqlite3_finalize(ist);
                }
                if (sqlite3_prepare_v2(db,
                        "INSERT OR IGNORE INTO books_fast_hashes(fast_hash, book_id) VALUES(?1, ?2)",
                        -1, &ist, NULL) == SQLITE_OK) {
                    sqlite3_bind_blob(ist, 1, hash_blob, 16, SQLITE_TRANSIENT);
                    sqlite3_bind_int64(ist, 2, book_id);
                    sqlite3_step(ist);
                    sqlite3_finalize(ist);
                }
            }
        }
        sqlite3_exec(db, "COMMIT", NULL, NULL, NULL);
    }
    sqlite3_close(db);
    return 0;
}

/* ─── End-of-book position calculator (PDF #pdfloc / EPUB #epubcfi) ─────── */

static int xml_is_tag_match(const char *p, const char *end, const char *local_name, int is_close)
{
    if (p >= end || *p != '<') return 0;
    p++;
    if (is_close) {
        if (p >= end || *p != '/') return 0;
        p++;
    }
    const char *start = p;
    while (p < end && (isalnum((unsigned char)*p) || *p == '_' || *p == '-' || *p == '.' || *p == ':'))
        p++;
    if (p == start) return 0;
    /* Strip optional XML namespace prefix (e.g. opf:spine -> spine) */
    const char *name = start;
    for (const char *q = start; q < p; ++q) {
        if (*q == ':') name = q + 1;
    }
    size_t nlen = strlen(local_name);
    if ((size_t)(p - name) != nlen || strncasecmp(name, local_name, nlen) != 0)
        return 0;
    if (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == '>' || *p == '/'))
        return 1;
    return 0;
}

static int epub_count_spine_items(const char *epub_path)
{
    if (!epub_path || !*epub_path) return 0;

    void *lib = dlopen("libinkview.so", RTLD_LAZY);
    if (!lib) return 0;

    typedef void *(*unzOpen_fn)(const char *);
    typedef int (*unzClose_fn)(void *);
    typedef int (*unzLocateFile_fn)(void *, const char *, int);
    typedef int (*unzOpenCurrentFile_fn)(void *);
    typedef int (*unzCloseCurrentFile_fn)(void *);
    typedef int (*unzReadCurrentFile_fn)(void *, void *, unsigned);

    unzOpen_fn fn_open = (unzOpen_fn)dlsym(lib, "unzOpen");
    unzClose_fn fn_close = (unzClose_fn)dlsym(lib, "unzClose");
    unzLocateFile_fn fn_locate = (unzLocateFile_fn)dlsym(lib, "unzLocateFile");
    unzOpenCurrentFile_fn fn_open_cur = (unzOpenCurrentFile_fn)dlsym(lib, "unzOpenCurrentFile");
    unzCloseCurrentFile_fn fn_close_cur = (unzCloseCurrentFile_fn)dlsym(lib, "unzCloseCurrentFile");
    unzReadCurrentFile_fn fn_read_cur = (unzReadCurrentFile_fn)dlsym(lib, "unzReadCurrentFile");
    if (!fn_open || !fn_close || !fn_locate || !fn_open_cur || !fn_close_cur || !fn_read_cur) {
        dlclose(lib);
        return 0;
    }

    void *uf = fn_open(epub_path);
    if (!uf) {
        dlclose(lib);
        return 0;
    }

    int spine_count = 0;
    char *cxml = NULL;
    char *opf = NULL;

    /* 1. Read META-INF/container.xml to locate the OPF package document */
    if (fn_locate(uf, "META-INF/container.xml", 2) == 0 && fn_open_cur(uf) == 0) {
        const size_t max_c = 65536;
        cxml = (char *)malloc(max_c + 1);
        if (cxml) {
            size_t total = 0;
            int n;
            while (total < max_c && (n = fn_read_cur(uf, cxml + total, (unsigned)(max_c - total))) > 0) {
                total += (size_t)n;
            }
            cxml[total] = '\0';
        }
        fn_close_cur(uf);
    }

    char opf_path[512] = "";
    if (cxml) {
        const char *fp = strstr(cxml, "full-path=");
        if (fp) {
            fp += 10;
            char q = (*fp == '"' || *fp == '\'') ? *fp++ : 0;
            if (q) {
                size_t oi = 0;
                while (*fp && *fp != q && oi + 1 < sizeof(opf_path)) {
                    opf_path[oi++] = *fp++;
                }
                opf_path[oi] = '\0';
            }
        }
        free(cxml);
        cxml = NULL;
    }

    /* 2. Read OPF and count <itemref> elements inside <spine>...</spine> */
    if (opf_path[0] && fn_locate(uf, opf_path, 2) == 0 && fn_open_cur(uf) == 0) {
        size_t cap = 65536;
        const size_t max_opf = 2U * 1024U * 1024U;
        opf = (char *)malloc(cap + 1);
        size_t total = 0;
        if (opf) {
            int n;
            while (total < max_opf) {
                if (total + 16384 > cap) {
                    size_t ncap = cap * 2;
                    if (ncap > max_opf) ncap = max_opf;
                    char *np = (char *)realloc(opf, ncap + 1);
                    if (!np) break;
                    opf = np;
                    cap = ncap;
                }
                n = fn_read_cur(uf, opf + total, (unsigned)(cap - total));
                if (n <= 0) break;
                total += (size_t)n;
            }
            opf[total] = '\0';

            const char *end = opf + total;
            const char *spine_start = NULL;
            const char *spine_end = end;
            for (const char *p = opf; p < end; ++p) {
                if (*p == '<' && xml_is_tag_match(p, end, "spine", 0)) {
                    spine_start = strchr(p, '>');
                    if (spine_start) spine_start++;
                    break;
                }
            }
            if (spine_start) {
                for (const char *p = spine_start; p < end; ++p) {
                    if (*p == '<' && xml_is_tag_match(p, end, "spine", 1)) {
                        spine_end = p;
                        break;
                    }
                }
                for (const char *p = spine_start; p < spine_end; ++p) {
                    if (*p == '<' && xml_is_tag_match(p, spine_end, "itemref", 0)) {
                        spine_count++;
                    }
                }
            }
            free(opf);
        }
        fn_close_cur(uf);
    }

    fn_close(uf);
    dlclose(lib);
    return spine_count;
}

static int pdf_parse_count_near(const char *buf, size_t len, size_t pos)
{
    /* Search within the enclosing << ... >> (respecting nesting, up to +/- 32 KB) for /Count <N> */
    size_t min_start = (pos > 32768) ? (pos - 32768) : 0;
    size_t max_end = (pos + 32768 < len) ? (pos + 32768) : len;
    size_t start = min_start;
    int depth = 0;
    for (size_t i = pos; i > min_start + 1; --i) {
        if (buf[i - 2] == '>' && buf[i - 1] == '>') {
            depth++;
            --i;
        } else if (buf[i - 2] == '<' && buf[i - 1] == '<') {
            if (depth == 0) {
                start = i;
                break;
            }
            depth--;
            --i;
        }
    }
    size_t end = max_end;
    depth = 0;
    for (size_t i = pos; i + 1 < max_end; ++i) {
        if (buf[i] == '<' && buf[i + 1] == '<') {
            depth++;
            ++i;
        } else if (buf[i] == '>' && buf[i + 1] == '>') {
            if (depth == 0) {
                end = i;
                break;
            }
            depth--;
            ++i;
        }
    }
    int best = 0;
    for (size_t i = start; i + 7 < end; ++i) {
        if (memcmp(buf + i, "/Count", 6) == 0 &&
            (buf[i + 6] == ' ' || buf[i + 6] == '\t' || buf[i + 6] == '\r' || buf[i + 6] == '\n')) {
            size_t j = i + 6;
            while (j < end && (buf[j] == ' ' || buf[j] == '\t' || buf[j] == '\r' || buf[j] == '\n'))
                j++;
            int val = 0;
            size_t dstart = j;
            while (j < end && isdigit((unsigned char)buf[j]) && val < 100000) {
                val = val * 10 + (buf[j] - '0');
                j++;
            }
            if (j > dstart && val > best) best = val;
        }
    }
    return best;
}

static int pdf_count_pages(const char *pdf_path)
{
    if (!pdf_path || !*pdf_path) return 0;
    FILE *fp = fopen(pdf_path, "rb");
    if (!fp) return 0;

    const size_t chunk = 65536;
    const size_t overlap = 32768;
    char *buf = (char *)malloc(chunk + overlap);
    if (!buf) {
        fclose(fp);
        return 0;
    }

    int max_pages = 0;
    size_t carry = 0;
    for (;;) {
        size_t n = fread(buf + carry, 1, chunk, fp);
        size_t total = carry + n;
        if (total < 12) break;

        for (size_t i = 0; i + 11 < total; ++i) {
            if (buf[i] == '/' && memcmp(buf + i, "/Type", 5) == 0) {
                size_t j = i + 5;
                while (j < total && (buf[j] == ' ' || buf[j] == '\t' || buf[j] == '\r' || buf[j] == '\n'))
                    j++;
                if (j + 6 <= total && memcmp(buf + j, "/Pages", 6) == 0) {
                    char next = (j + 6 < total) ? buf[j + 6] : ' ';
                    if (!isalnum((unsigned char)next) && next != '_') {
                        int c = pdf_parse_count_near(buf, total, j);
                        if (c > max_pages) max_pages = c;
                    }
                }
            }
        }

        if (n < chunk) break;
        carry = (total > overlap) ? overlap : total;
        memmove(buf, buf + total - carry, carry);
    }

    free(buf);
    fclose(fp);
    return max_pages;
}

int bs_compute_end_position(const char *path,
                            const char *ext,
                            int npage,
                            char *out,
                            int out_sz)
{
    if (!out || out_sz < 32) return -1;
    out[0] = '\0';

    char low_ext[16] = "";
    if (ext && *ext) {
        size_t i = 0;
        while (ext[i] && i + 1 < sizeof(low_ext)) {
            low_ext[i] = (char)tolower((unsigned char)ext[i]);
            i++;
        }
        low_ext[i] = '\0';
    } else if (path && *path) {
        const char *dot = strrchr(path, '.');
        if (dot && dot[1]) {
            size_t i = 0;
            while (dot[1 + i] && i + 1 < sizeof(low_ext)) {
                low_ext[i] = (char)tolower((unsigned char)dot[1 + i]);
                i++;
            }
            low_ext[i] = '\0';
        }
    }

    if (strcmp(low_ext, "pdf") == 0) {
        int real_pages = (path && *path) ? pdf_count_pages(path) : 0;
        int total_pages = (real_pages > 0) ? real_pages : npage;
        if (total_pages <= 0) return -1;
        /* PocketBook #pdfloc(0, idx) is 0-indexed, so last page is (total_pages - 1). */
        snprintf(out, (size_t)out_sz, "#pdfloc(0,%d)", total_pages - 1);
        return 0;
    }
    if (strcmp(low_ext, "epub") == 0 && path && *path) {
        int n = epub_count_spine_items(path);
        if (n > 0) {
            snprintf(out, (size_t)out_sz, "pbr:/webkit?##epubcfi(/6/%d!/4/2/1)", 2 * n);
            return 0;
        }
    }
    return -1;
}

int bs_ensure_book_end_position(const char *explorer_path,
                                long long book_id,
                                const char *full_path,
                                const char *ext,
                                int npage)
{
    if (!explorer_path || !*explorer_path || book_id <= 0 || !full_path || !*full_path)
        return -1;

    char pos_buf[128];
    if (bs_compute_end_position(full_path, ext, npage, pos_buf, (int)sizeof(pos_buf)) != 0)
        return -1;

    sqlite3 *db = NULL;
    if (sqlite3_open_v2(explorer_path, &db, SQLITE_OPEN_READWRITE, NULL) != SQLITE_OK || !db) {
        if (db) sqlite3_close(db);
        return -1;
    }
    sqlite3_busy_timeout(db, 2000);
    int ok = 0;
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db,
            "UPDATE books_settings SET position = ?1,"
            " position_ts = CASE"
            "   WHEN IFNULL(position_ts,0) > 0 THEN position_ts"
            "   WHEN IFNULL(opentime,0) > 0 THEN opentime"
            "   WHEN IFNULL(completed_ts,0) > 0 THEN completed_ts"
            "   ELSE strftime('%s','now') END"
            " WHERE bookid = ?2 AND profileid = 1 AND IFNULL(completed,0) = 1"
            "   AND (length(IFNULL(position,'')) = 0"
            "        OR (position IN ('#pdfloc(0,100)', '#pdfloc(0,99)') AND IFNULL(npage,0) = 100))"
            "   AND IFNULL(position,'') != ?1",
            -1, &st, NULL) == SQLITE_OK && st) {
        sqlite3_bind_text(st, 1, pos_buf, -1, SQLITE_TRANSIENT);
        sqlite3_bind_int64(st, 2, book_id);
        if (sqlite3_step(st) == SQLITE_DONE) ok = 1;
        sqlite3_finalize(st);
    }
    sqlite3_close(db);
    return ok ? 0 : -1;
}

int bs_fill_completed_end_positions(const char *explorer_path)
{
    if (!explorer_path || !*explorer_path) return 0;

    typedef struct {
        long long book_id;
        long long mtime;
        char path[1024];
        char ext[16];
        int npage;
    } end_pos_cand;

    /* Small in-memory skip cache so corrupt/unsupported EPUBs are not re-parsed every 60s. */
    typedef struct {
        long long book_id;
        long long mtime;
    } end_pos_fail_entry;
    static end_pos_fail_entry fail_cache[64];
    static size_t fail_count = 0;

    sqlite3 *rdb = NULL;
    if (sqlite3_open_v2(explorer_path, &rdb, SQLITE_OPEN_READONLY, NULL) != SQLITE_OK || !rdb) {
        if (rdb) sqlite3_close(rdb);
        return 0;
    }
    sqlite3_busy_timeout(rdb, 1000);

    end_pos_cand *cands = NULL;
    size_t count = 0, cap = 0;
    sqlite3_stmt *sel = NULL;
    const char *sql =
        "SELECT s.bookid, IFNULL(fo.name,'') || '/' || IFNULL(f.filename,''),"
        "       lower(IFNULL(f.ext,'')), IFNULL(s.npage,0)"
        " FROM books_settings s"
        " JOIN files f ON f.book_id = s.bookid AND f.storageid = 1"
        " JOIN storages st ON st.id = f.storageid AND st.type = 1"
        " LEFT JOIN folders fo ON fo.id = f.folder_id"
        " WHERE s.profileid = 1 AND IFNULL(s.completed,0) = 1"
        "   AND (length(IFNULL(s.position,'')) = 0"
        "        OR (lower(IFNULL(f.ext,'')) = 'pdf'"
        "            AND s.position IN ('#pdfloc(0,100)', '#pdfloc(0,99)')"
        "            AND IFNULL(s.npage,0) = 100))";
    if (sqlite3_prepare_v2(rdb, sql, -1, &sel, NULL) == SQLITE_OK && sel) {
        while (sqlite3_step(sel) == SQLITE_ROW) {
            const char *p = (const char *)sqlite3_column_text(sel, 1);
            const char *e = (const char *)sqlite3_column_text(sel, 2);
            if (!p || !*p) continue;
            long long bid = sqlite3_column_int64(sel, 0);
            struct stat st;
            if (stat(p, &st) != 0) continue;
            long long mtime = (long long)st.st_mtime;
            int skip = 0;
            for (size_t fi = 0; fi < fail_count; ++fi) {
                if (fail_cache[fi].book_id == bid && fail_cache[fi].mtime == mtime) {
                    skip = 1;
                    break;
                }
            }
            if (skip) continue;
            if (count == cap) {
                size_t nc = cap ? cap * 2 : 16;
                end_pos_cand *nr = (end_pos_cand *)realloc(cands, nc * sizeof(*nr));
                if (!nr) break;
                cands = nr;
                cap = nc;
            }
            cands[count].book_id = bid;
            cands[count].mtime = mtime;
            snprintf(cands[count].path, sizeof(cands[count].path), "%s", p);
            snprintf(cands[count].ext, sizeof(cands[count].ext), "%s", e ? e : "");
            cands[count].npage = sqlite3_column_int(sel, 3);
            count++;
        }
        sqlite3_finalize(sel);
    }
    sqlite3_close(rdb);

    if (count == 0) {
        free(cands);
        return 0;
    }

    sqlite3 *db = NULL;
    if (sqlite3_open_v2(explorer_path, &db, SQLITE_OPEN_READWRITE, NULL) != SQLITE_OK || !db) {
        if (db) sqlite3_close(db);
        free(cands);
        return 0;
    }
    sqlite3_busy_timeout(db, 2000);
    int updated = 0;
    if (sqlite3_exec(db, "BEGIN IMMEDIATE", NULL, NULL, NULL) == SQLITE_OK) {
        sqlite3_stmt *up = NULL;
        if (sqlite3_prepare_v2(db,
                "UPDATE books_settings SET position = ?1,"
                " position_ts = CASE"
                "   WHEN IFNULL(position_ts,0) > 0 THEN position_ts"
                "   WHEN IFNULL(opentime,0) > 0 THEN opentime"
                "   WHEN IFNULL(completed_ts,0) > 0 THEN completed_ts"
                "   ELSE strftime('%s','now') END"
                " WHERE bookid = ?2 AND profileid = 1 AND IFNULL(completed,0) = 1"
                "   AND (length(IFNULL(position,'')) = 0"
                "        OR (position IN ('#pdfloc(0,100)', '#pdfloc(0,99)') AND IFNULL(npage,0) = 100))"
                "   AND IFNULL(position,'') != ?1",
                -1, &up, NULL) == SQLITE_OK && up) {
            for (size_t i = 0; i < count; ++i) {
                char pos_buf[128];
                int changed = 0;
                if (bs_compute_end_position(cands[i].path, cands[i].ext, cands[i].npage,
                                            pos_buf, (int)sizeof(pos_buf)) == 0) {
                    sqlite3_reset(up);
                    sqlite3_bind_text(up, 1, pos_buf, -1, SQLITE_TRANSIENT);
                    sqlite3_bind_int64(up, 2, cands[i].book_id);
                    if (sqlite3_step(up) == SQLITE_DONE && sqlite3_changes(db) > 0) {
                        updated++;
                        changed = 1;
                    }
                }
                if (!changed) {
                    size_t fi;
                    int found = 0;
                    for (fi = 0; fi < fail_count; ++fi) {
                        if (fail_cache[fi].book_id == cands[i].book_id) {
                            fail_cache[fi].mtime = cands[i].mtime;
                            found = 1;
                            break;
                        }
                    }
                    if (!found && fail_count < 64) {
                        fail_cache[fail_count].book_id = cands[i].book_id;
                        fail_cache[fail_count].mtime = cands[i].mtime;
                        fail_count++;
                    }
                }
            }
            sqlite3_finalize(up);
        }
        sqlite3_exec(db, "COMMIT", NULL, NULL, NULL);
    }
    sqlite3_close(db);
    free(cands);
    return updated;
}
