#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <sqlite3.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/inotify.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "config.h"

#define EXPLORER_DB MYLIB_EXPLORER_DB
#define STATS_DIR   MYLIB_STATS_DIR
#define STATS_DB    MYLIB_STATS_DB
#define PIDFILE     MYLIB_TRACKER_PIDFILE
#define LOCKFILE    "/tmp/mylib-tracker.lock"
#define PROC_ROOT   "/proc"

#define POLL_SECONDS              15
#define IDLE_POLL_SECONDS         1800
#define IDLE_AFTER_SECONDS        1800
#define SLEEP_POLL_WINDOW_SECONDS 5400
#define FALLBACK_POLL_SECONDS     300
#define NO_INOTIFY_READ_POLL_SEC  15
#define NO_INOTIFY_IDLE_POLL_SEC  300
#define INOTIFY_RETRY_SECONDS     300
#define DEBOUNCE_SECONDS      4
#define IDLE_CAP_SECONDS      600
#define SECONDS_PER_PAGE_CAP  300
#define SECONDS_PER_PAGE_MIN  15
#define JUMP_MIN_PAGES        10
#define RECOVERED_CAP_SECONDS (90 * 60)
#define DEEP_SLEEP_SECONDS    900
#define MAX_PLAUSIBLE_SLEEP   (7 * 86400)

typedef struct {
    int64_t bookid;
    int64_t opentime;
    int64_t position_ts;
    int cpage, npage, completed;
    int64_t completed_ts;
    char title[256];
    char author[256];
    char cover[128];
    char fast_hash[64];
} pb_state;

typedef struct {
    sqlite3 *stats;
    sqlite3 *explorer_ro;
    sqlite3_stmt *st_explorer_state;
    ino_t explorer_ino;
    dev_t explorer_dev;
    int64_t explorer_data_version;
    int explorer_dv_valid;
    const char *explorer_path;
    int64_t cur_book, cur_open, cur_pos_ts;
    char cur_fast_hash[64];
    int64_t cur_row_start;
    int cur_pages;
    int64_t cur_sleep;
    int64_t mark_wall, mark_mono;
    int64_t bt_gap_prev;
    int bt_gap_valid;
    int64_t sleep_unsaved;
    int64_t sleep_total;
    int sleep_loaded;
    int64_t last_activity_ts;
    /* Last upserted book metadata to avoid unnecessary flash writes every poll */
    char last_book_hash[64];
    int last_cpage, last_npage, last_completed;
    int64_t last_completed_ts, last_seen;
    /* Cached prepared statements */
    sqlite3_stmt *st_upsert_book;
    sqlite3_stmt *st_resume;
    sqlite3_stmt *st_update_session;
} tracker;

static volatile sig_atomic_t running = 1;

static void on_term(int sig)
{
    (void)sig;
    running = 0;
}

static const char *SCHEMA =
    "CREATE TABLE IF NOT EXISTS sessions ("
    "  fast_hash TEXT NOT NULL,"
    "  start_time INTEGER NOT NULL,"
    "  end_time INTEGER NOT NULL,"
    "  active_seconds INTEGER NOT NULL DEFAULT 0,"
    "  pages_start INTEGER,"
    "  pages_end INTEGER,"
    "  recovered INTEGER NOT NULL DEFAULT 0,"
    "  sleep_end INTEGER NOT NULL DEFAULT 0,"
    "  pages_read INTEGER NOT NULL DEFAULT 0,"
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
    "  sleep_end INTEGER NOT NULL DEFAULT 0,"
    "  pages_read INTEGER NOT NULL DEFAULT 0,"
    "  PRIMARY KEY (fast_hash, start_time));"
    "CREATE TABLE IF NOT EXISTS meta ("
    "  key TEXT PRIMARY KEY,"
    "  value INTEGER);"
    "CREATE INDEX IF NOT EXISTS idx_sessions_end_time ON sessions(end_time);";

static void utf8_safe_copy(char *dst, size_t cap, const char *src)
{
    if (!dst || cap == 0) return;
    if (!src) { dst[0] = '\0'; return; }
    size_t n = strlen(src);
    if (n < cap) {
        memcpy(dst, src, n + 1);
        return;
    }
    size_t cut = cap - 1;
    while (cut > 0 && (((unsigned char)src[cut] & 0xC0) == 0x80))
        --cut;
    memcpy(dst, src, cut);
    dst[cut] = '\0';
}

static int step_retry(sqlite3_stmt *st)
{
    int rc = SQLITE_ERROR;
    for (int attempt = 0; attempt < 4; ++attempt) {
        rc = sqlite3_step(st);
        if (rc != SQLITE_BUSY && rc != SQLITE_LOCKED)
            break;
        struct timespec ts = {0, (attempt + 1) * 25000000L};
        nanosleep(&ts, NULL);
    }
    return rc;
}

static int exec1(sqlite3 *db, const char *sql)
{
    char *err = NULL;
    if (sqlite3_exec(db, sql, NULL, NULL, &err) != SQLITE_OK) {
        fprintf(stderr, "sql error: %s\n", err ? err : "?");
        sqlite3_free(err);
        return -1;
    }
    return 0;
}

static void close_explorer_ro(tracker *t)
{
    if (t->st_explorer_state) {
        sqlite3_finalize(t->st_explorer_state);
        t->st_explorer_state = NULL;
    }
    if (t->explorer_ro) {
        sqlite3_close(t->explorer_ro);
        t->explorer_ro = NULL;
    }
    t->explorer_ino = 0;
    t->explorer_dev = 0;
    t->explorer_data_version = 0;
    t->explorer_dv_valid = 0;
}

static void tracker_close(tracker *t)
{
    close_explorer_ro(t);
    if (t->st_upsert_book) {
        sqlite3_finalize(t->st_upsert_book);
        t->st_upsert_book = NULL;
    }
    if (t->st_resume) {
        sqlite3_finalize(t->st_resume);
        t->st_resume = NULL;
    }
    if (t->st_update_session) {
        sqlite3_finalize(t->st_update_session);
        t->st_update_session = NULL;
    }
    if (t->stats)
        sqlite3_close(t->stats);
    t->stats = NULL;
}

static int table_has_col(sqlite3 *db, const char *tbl, const char *col)
{
    char sql[128];
    snprintf(sql, sizeof(sql), "PRAGMA table_info(%s)", tbl);
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) != SQLITE_OK || !st)
        return 0;
    int found = 0;
    while (sqlite3_step(st) == SQLITE_ROW) {
        const char *name = (const char *)sqlite3_column_text(st, 1);
        if (name && strcmp(name, col) == 0) {
            found = 1;
            break;
        }
    }
    sqlite3_finalize(st);
    return found;
}

static int ensure_dirty_col(sqlite3 *db, const char *tbl)
{
    if (table_has_col(db, tbl, "dirty"))
        return 0;
    char sql[160];
    snprintf(sql, sizeof(sql),
             "ALTER TABLE %s ADD COLUMN dirty INTEGER NOT NULL DEFAULT 1", tbl);
    return exec1(db, sql);
}

static int tracker_init(tracker *t, const char *stats_path, const char *explorer_path)
{
    memset(t, 0, sizeof(*t));
    t->explorer_path = explorer_path;
    if (sqlite3_open(stats_path, &t->stats) != SQLITE_OK) {
        tracker_close(t);
        return -1;
    }
    sqlite3_busy_timeout(t->stats, 5000);
    if (exec1(t->stats, "BEGIN IMMEDIATE") != 0
        || exec1(t->stats, SCHEMA) != 0
        || ensure_dirty_col(t->stats, "sessions") != 0
        || ensure_dirty_col(t->stats, "books") != 0
        || exec1(t->stats, "COMMIT") != 0) {
        sqlite3_exec(t->stats, "ROLLBACK", NULL, NULL, NULL);
        tracker_close(t);
        return -1;
    }
    return 0;
}

static sqlite3 *open_explorer(const char *path)
{
    sqlite3 *db = NULL;
    if (sqlite3_open_v2(path, &db, SQLITE_OPEN_READONLY, NULL) != SQLITE_OK) {
        if (db)
            sqlite3_close(db);
        return NULL;
    }
    sqlite3_busy_timeout(db, 3000);
    return db;
}

static const char *STATE_SQL =
    "SELECT s.bookid, s.opentime, s.position_ts,"
    "  IFNULL(s.cpage,0), IFNULL(s.npage,0), IFNULL(s.completed,0),"
    "  IFNULL(s.completed_ts,0),"
    "  IFNULL(b.title,''), IFNULL(b.author,''),"
    "  IFNULL((SELECT CASE WHEN typeof(f.fast_hash)='text' AND length(f.fast_hash)=32"
    "          THEN f.storageid || lower(f.fast_hash) ELSE f.storageid || lower(hex(f.fast_hash)) END"
    "          FROM files f WHERE f.book_id = s.bookid"
    "          AND ((typeof(f.fast_hash)='text' AND length(f.fast_hash)=32) OR (typeof(f.fast_hash)='blob' AND length(f.fast_hash)=16))"
    "          ORDER BY f.storageid LIMIT 1), ''),"
    "  IFNULL((SELECT CASE WHEN typeof(f.fast_hash)='text' AND length(f.fast_hash)=32"
    "          THEN lower(f.fast_hash) ELSE lower(hex(f.fast_hash)) END"
    "          FROM files f WHERE f.book_id = s.bookid"
    "          AND ((typeof(f.fast_hash)='text' AND length(f.fast_hash)=32) OR (typeof(f.fast_hash)='blob' AND length(f.fast_hash)=16))"
    "          ORDER BY f.storageid LIMIT 1), '')"
    " FROM books_settings s JOIN books_impl b ON b.id = s.bookid"
    " WHERE s.opentime > 0 AND s.position_ts > 0"
    " ORDER BY MAX(IFNULL(s.position_ts, 0), IFNULL(s.opentime, 0)) DESC LIMIT 3";

static void fill_state(sqlite3_stmt *st, pb_state *out)
{
    memset(out, 0, sizeof(*out));
    out->bookid = sqlite3_column_int64(st, 0);
    out->opentime = sqlite3_column_int64(st, 1);
    out->position_ts = sqlite3_column_int64(st, 2);
    out->cpage = sqlite3_column_int(st, 3);
    out->npage = sqlite3_column_int(st, 4);
    out->completed = sqlite3_column_int(st, 5);
    out->completed_ts = sqlite3_column_int64(st, 6);
    const char *title = (const char *)sqlite3_column_text(st, 7);
    const char *author = (const char *)sqlite3_column_text(st, 8);
    const char *cover = (const char *)sqlite3_column_text(st, 9);
    const char *fhash = (const char *)sqlite3_column_text(st, 10);
    utf8_safe_copy(out->title, sizeof(out->title), title);
    utf8_safe_copy(out->author, sizeof(out->author), author);
    if (cover) snprintf(out->cover, sizeof(out->cover), "%s", cover);
    if (fhash) snprintf(out->fast_hash, sizeof(out->fast_hash), "%s", fhash);
}

/* Reads explorer-3.db state via a reusable READONLY connection gated by
 * PRAGMA data_version so unchanged fallback/inotify wakes skip STATE_SQL.
 * Never opens a transaction so WAL checkpointing is not blocked.
 * Returns: 0 = row read, 1 = no matching row, 2 = unchanged (skipped), -1 = error. */
static int tracker_read_state_cached(tracker *t, pb_state *out)
{
    struct stat est;
    if (stat(t->explorer_path, &est) != 0) {
        close_explorer_ro(t);
        return -1;
    }
    if (t->explorer_ro && (est.st_ino != t->explorer_ino || est.st_dev != t->explorer_dev)) {
        close_explorer_ro(t);
    }
    if (!t->explorer_ro) {
        t->explorer_ro = open_explorer(t->explorer_path);
        if (!t->explorer_ro)
            return -1;
        t->explorer_ino = est.st_ino;
        t->explorer_dev = est.st_dev;
        t->explorer_dv_valid = 0;
    }

    int64_t dv = 0;
    int dv_ok = 0;
    sqlite3_stmt *dv_st = NULL;
    if (sqlite3_prepare_v2(t->explorer_ro, "PRAGMA data_version", -1, &dv_st, NULL) == SQLITE_OK && dv_st) {
        if (sqlite3_step(dv_st) == SQLITE_ROW) {
            dv = sqlite3_column_int64(dv_st, 0);
            dv_ok = 1;
        }
        sqlite3_finalize(dv_st);
    }
    if (!dv_ok) {
        close_explorer_ro(t);
        return -1;
    }
    if (t->explorer_dv_valid && dv == t->explorer_data_version) {
        return 2;
    }

    if (!t->st_explorer_state) {
        if (sqlite3_prepare_v2(t->explorer_ro, STATE_SQL, -1, &t->st_explorer_state, NULL) != SQLITE_OK) {
            t->st_explorer_state = NULL;
            close_explorer_ro(t);
            return -1;
        }
    }
    sqlite3_stmt *st = t->st_explorer_state;
    sqlite3_reset(st);
    int step = sqlite3_step(st);
    int rc = -1;
    while (step == SQLITE_ROW) {
        fill_state(st, out);
        if (out->fast_hash[0]) {
            rc = 0;
            t->explorer_data_version = dv;
            t->explorer_dv_valid = 1;
            break;
        }
        step = sqlite3_step(st);
    }
    if (rc != 0) {
        if (step == SQLITE_DONE) {
            rc = 1;
            t->explorer_data_version = dv;
            t->explorer_dv_valid = 1;
        } else if (step != SQLITE_ROW) {
            sqlite3_reset(st);
            close_explorer_ro(t);
            return -1;
        } else {
            rc = 1;
        }
    }
    sqlite3_reset(st);
    return rc;
}

static int64_t pb_monotonic_seconds(void)
{
#ifdef CLOCK_MONOTONIC
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) == 0)
        return (int64_t)ts.tv_sec;
#endif
    return 0;
}

/* Includes deep suspend time (when CLOCK_BOOTTIME is available) so waking
 * from a long sleep immediately transitions idle tracking out of active polling. */
static int64_t pb_activity_seconds(void)
{
#ifdef CLOCK_BOOTTIME
    struct timespec ts;
    if (clock_gettime(CLOCK_BOOTTIME, &ts) == 0)
        return (int64_t)ts.tv_sec;
#endif
    return pb_monotonic_seconds();
}

static int pb_boottime_gap_seconds(int64_t *out_gap)
{
#if defined(CLOCK_BOOTTIME) && defined(CLOCK_MONOTONIC)
    struct timespec bt, mt;
    if (clock_gettime(CLOCK_BOOTTIME, &bt) == 0 && clock_gettime(CLOCK_MONOTONIC, &mt) == 0) {
        int64_t gap = (int64_t)bt.tv_sec - (int64_t)mt.tv_sec;
        if (gap >= 0) {
            if (out_gap) *out_gap = gap;
            return 1;
        }
    }
#else
    (void)out_gap;
#endif
    return 0;
}

static int64_t meta_get(tracker *t, const char *key, int64_t missing)
{
    sqlite3_stmt *st = NULL;
    int64_t v = missing;
    if (sqlite3_prepare_v2(t->stats, "SELECT value FROM meta WHERE key=?1", -1,
                           &st, NULL) != SQLITE_OK)
        return v;
    sqlite3_bind_text(st, 1, key, -1, SQLITE_STATIC);
    if (sqlite3_step(st) == SQLITE_ROW)
        v = sqlite3_column_int64(st, 0);
    sqlite3_finalize(st);
    return v;
}

static int meta_set(tracker *t, const char *key, int64_t value)
{
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(
            t->stats, "INSERT OR REPLACE INTO meta (key,value) VALUES (?1,?2)",
            -1, &st, NULL) != SQLITE_OK)
        return -1;
    sqlite3_bind_text(st, 1, key, -1, SQLITE_STATIC);
    sqlite3_bind_int64(st, 2, value);
    int rc = sqlite3_step(st);
    sqlite3_finalize(st);
    return (rc == SQLITE_DONE) ? 0 : -1;
}

static int flush_sleep_if_dirty(tracker *t, int force)
{
    if (!t->stats || !t->sleep_loaded || t->sleep_unsaved <= 0)
        return 0;
    if (!force && t->sleep_unsaved < DEEP_SLEEP_SECONDS)
        return 0;
    if (meta_set(t, "sleep_total", t->sleep_total) == 0)
        return 1;
    return -1;
}

/* Tracks deep CPU suspend periods (>= DEEP_SLEEP_SECONDS) in RAM and ignores
 * brief E-Ink page-turn autosuspends so active reading is not deducted.
 * Persists to flash on deep sleeps, inside session write commits, or on
 * clean shutdown. Prefers CLOCK_BOOTTIME - CLOCK_MONOTONIC (immune to NTP
 * jumps) and falls back to wall-vs-monotonic with jump rejection. */
static int64_t note_sleep(tracker *t, int poll_seconds)
{
    if (!t->sleep_loaded) {
        t->sleep_total = meta_get(t, "sleep_total", 0);
        t->sleep_loaded = 1;
        t->sleep_unsaved = 0;
    }

    int64_t bt_gap = 0;
    if (pb_boottime_gap_seconds(&bt_gap)) {
        if (t->bt_gap_valid && bt_gap > t->bt_gap_prev) {
            int64_t slept = bt_gap - t->bt_gap_prev;
            if (slept >= DEEP_SLEEP_SECONDS && slept <= MAX_PLAUSIBLE_SLEEP) {
                t->sleep_total += slept;
                t->sleep_unsaved += slept;
            }
        }
        t->bt_gap_prev = bt_gap;
        t->bt_gap_valid = 1;
        t->mark_wall = (int64_t)time(NULL);
        t->mark_mono = pb_monotonic_seconds();
        return t->sleep_total;
    }

    const int64_t wall = (int64_t)time(NULL);
    const int64_t mono = pb_monotonic_seconds();
    if (poll_seconds < POLL_SECONDS)
        poll_seconds = POLL_SECONDS;
    const int64_t dw = wall - t->mark_wall;
    const int64_t dm = mono - t->mark_mono;

    if (t->mark_wall > 0 && dm >= 0) {
        const int64_t diff = dw - dm;
        if (diff < -60 || diff > MAX_PLAUSIBLE_SLEEP) {
            /* Reject implausible backward/forward NTP clock jumps */
            t->mark_wall = wall;
            t->mark_mono = mono;
            return t->sleep_total;
        }
        if (dm <= 2 * (int64_t)poll_seconds && diff >= DEEP_SLEEP_SECONDS) {
            t->sleep_total += diff;
            t->sleep_unsaved += diff;
        }
    }
    t->mark_wall = wall;
    t->mark_mono = mono;
    return t->sleep_total;
}

static int book_needs_upsert(const tracker *t, const pb_state *s)
{
    if (!s || !s->fast_hash[0])
        return 0;
    const int64_t seen = s->position_ts > 0 ? s->position_ts : s->completed_ts;
    if (strcmp(t->last_book_hash, s->fast_hash) == 0 &&
        t->last_cpage == s->cpage &&
        t->last_npage == s->npage &&
        t->last_completed == s->completed &&
        t->last_completed_ts == s->completed_ts &&
        t->last_seen == seen) {
        return 0;
    }
    return 1;
}

static void record_last_book(tracker *t, const pb_state *s)
{
    if (!s || !s->fast_hash[0])
        return;
    const int64_t seen = s->position_ts > 0 ? s->position_ts : s->completed_ts;
    strncpy(t->last_book_hash, s->fast_hash, sizeof(t->last_book_hash) - 1);
    t->last_book_hash[sizeof(t->last_book_hash) - 1] = '\0';
    t->last_cpage = s->cpage;
    t->last_npage = s->npage;
    t->last_completed = s->completed;
    t->last_completed_ts = s->completed_ts;
    t->last_seen = seen;
}

static int upsert_book_stmt(tracker *t, const pb_state *s)
{
    if (!s->fast_hash[0])
        return 0;
    const int64_t seen = s->position_ts > 0 ? s->position_ts : s->completed_ts;
    if (!t->st_upsert_book) {
        const char *sql =
            "INSERT INTO books(title, author, cover, cpage, npage,"
            "                  completed, completed_ts, last_seen, fast_hash, dirty)"
            " VALUES(?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, lower(?9), 1)"
            " ON CONFLICT(fast_hash) DO UPDATE SET"
            "  title = CASE WHEN length(excluded.title) > 0 THEN excluded.title ELSE books.title END,"
            "  author = CASE WHEN length(excluded.author) > 0 THEN excluded.author ELSE books.author END,"
            "  cover = CASE WHEN length(excluded.cover) > 0 THEN excluded.cover ELSE books.cover END,"
            "  cpage = CASE WHEN excluded.last_seen >= IFNULL(books.last_seen, 0) THEN excluded.cpage ELSE books.cpage END,"
            "  npage = CASE WHEN excluded.last_seen >= IFNULL(books.last_seen, 0) AND excluded.npage > 0 THEN excluded.npage ELSE books.npage END,"
            "  completed = CASE WHEN excluded.last_seen >= IFNULL(books.last_seen, 0) THEN excluded.completed ELSE books.completed END,"
            "  completed_ts = CASE"
            "    WHEN excluded.last_seen < IFNULL(books.last_seen, 0) THEN books.completed_ts"
            "    WHEN excluded.completed = 0 THEN 0"
            "    ELSE excluded.completed_ts END,"
            "  last_seen = MAX(IFNULL(books.last_seen, 0), excluded.last_seen),"
            "  dirty = 1"
            " WHERE (length(excluded.title) > 0 AND books.title IS NOT excluded.title)"
            "    OR (length(excluded.author) > 0 AND books.author IS NOT excluded.author)"
            "    OR (length(excluded.cover) > 0 AND books.cover IS NOT excluded.cover)"
            "    OR (excluded.last_seen >= IFNULL(books.last_seen, 0) AND ("
            "         books.cpage IS NOT excluded.cpage"
            "         OR (excluded.npage > 0 AND books.npage IS NOT excluded.npage)"
            "         OR books.completed IS NOT excluded.completed"
            "         OR books.completed_ts IS NOT (CASE WHEN excluded.completed = 0 THEN 0 ELSE excluded.completed_ts END)))"
            "    OR IFNULL(books.last_seen, 0) < excluded.last_seen";
        if (sqlite3_prepare_v2(t->stats, sql, -1, &t->st_upsert_book, NULL) != SQLITE_OK) {
            t->st_upsert_book = NULL;
            return -1;
        }
    }
    sqlite3_stmt *st = t->st_upsert_book;
    sqlite3_reset(st);
    sqlite3_clear_bindings(st);
    sqlite3_bind_text(st, 1, s->title, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 2, s->author, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 3, s->cover, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(st, 4, s->cpage);
    sqlite3_bind_int(st, 5, s->npage);
    sqlite3_bind_int(st, 6, s->completed);
    sqlite3_bind_int64(st, 7, s->completed_ts);
    sqlite3_bind_int64(st, 8, seen);
    sqlite3_bind_text(st, 9, s->fast_hash, -1, SQLITE_TRANSIENT);
    int rc = step_retry(st);
    sqlite3_reset(st);
    return (rc == SQLITE_DONE) ? 0 : -1;
}

static int upsert_book(tracker *t, const pb_state *s)
{
    if (upsert_book_stmt(t, s) == 0) {
        record_last_book(t, s);
        return 0;
    }
    return -1;
}

static void upsert_book_if_changed(tracker *t, const pb_state *s)
{
    if (!book_needs_upsert(t, s))
        return;
    upsert_book(t, s);
}

static int prev_pages_end_at(tracker *t, const char *fast_hash, int64_t before,
                             int64_t *end_time)
{
    if (end_time)
        *end_time = 0;
    if (!fast_hash || !fast_hash[0])
        return -1;
    sqlite3_stmt *st = NULL;
    int val = -1;
    const char *sql =
        "SELECT pages_end, end_time FROM sessions"
        " WHERE fast_hash=lower(?1) AND start_time<?2 AND pages_end IS NOT NULL"
        " ORDER BY start_time DESC LIMIT 1";
    if (sqlite3_prepare_v2(t->stats, sql, -1, &st, NULL) != SQLITE_OK)
        return -1;
    sqlite3_bind_text(st, 1, fast_hash, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(st, 2, before);
    if (sqlite3_step(st) == SQLITE_ROW) {
        val = sqlite3_column_int(st, 0);
        if (end_time)
            *end_time = sqlite3_column_int64(st, 1);
    }
    sqlite3_finalize(st);
    return val;
}

static int64_t day_floor(int64_t ts)
{
    time_t tt = (time_t)ts;
    struct tm tm;
    localtime_r(&tt, &tm);
    tm.tm_hour = 0;
    tm.tm_min = 0;
    tm.tm_sec = 0;
    tm.tm_isdst = -1;
    return (int64_t)mktime(&tm);
}

static int64_t next_day_floor(int64_t ts)
{
    time_t tt = (time_t)ts;
    struct tm tm;
    localtime_r(&tt, &tm);
    tm.tm_hour = 0;
    tm.tm_min = 0;
    tm.tm_sec = 0;
    tm.tm_mday += 1;
    tm.tm_isdst = -1;
    return (int64_t)mktime(&tm);
}

static int64_t credited(int64_t span, int pages)
{
    if (span <= 0)
        return 0;
    int64_t bound = pages < 0
                        ? IDLE_CAP_SECONDS
                        : (int64_t)(pages > 0 ? pages : 1) * SECONDS_PER_PAGE_CAP;
    if (bound > RECOVERED_CAP_SECONDS)
        bound = RECOVERED_CAP_SECONDS;
    return span < bound ? span : bound;
}

static int page_jump(int64_t span, int pages)
{
    return pages >= JUMP_MIN_PAGES &&
           (int64_t)pages * SECONDS_PER_PAGE_MIN > span;
}

/* Deducts deep sleep since prev_sleep, ignoring sleep occurring after
 * position_ts was saved so a long cover-shut never cancels prior reading. */
static int64_t awake_span(int64_t raw_span, int64_t position_ts,
                          int64_t sleep_total, int64_t prev_sleep)
{
    int64_t span = raw_span;
    int64_t asleep = (prev_sleep >= 0 && sleep_total > prev_sleep)
                         ? (sleep_total - prev_sleep)
                         : 0;
    const int64_t after = (int64_t)time(NULL) - position_ts;
    if (asleep > 0 && after > 0)
        asleep -= after < asleep ? after : asleep;
    if (asleep > 0) {
        span -= asleep;
        if (span < 0)
            span = 0;
    }
    return span;
}

static int insert_session(tracker *t, const pb_state *s, int64_t start_time,
                          int64_t active, int pages, int set_pages_start,
                          int64_t sleep_total)
{
    if (!s->fast_hash[0])
        return -1;
    const char *sql =
        "INSERT OR IGNORE INTO sessions(fast_hash, start_time, end_time,"
        " active_seconds, pages_start, pages_end, recovered, sleep_end, pages_read)"
        " VALUES(lower(?1), ?2, ?3, ?4, ?5, ?6, 0, ?7, ?8)";
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(t->stats, sql, -1, &st, NULL) != SQLITE_OK)
        return -1;
    sqlite3_bind_text(st, 1, s->fast_hash, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(st, 2, start_time);
    sqlite3_bind_int64(st, 3, s->position_ts);
    sqlite3_bind_int64(st, 4, active > 0 ? active : 0);
    int ps = prev_pages_end_at(t, s->fast_hash, start_time, NULL);
    if (ps < 0 && set_pages_start)
        ps = s->cpage;
    if (ps >= 0)
        sqlite3_bind_int(st, 5, ps);
    else
        sqlite3_bind_null(st, 5);
    sqlite3_bind_int(st, 6, s->cpage);
    sqlite3_bind_int64(st, 7, sleep_total);
    sqlite3_bind_int(st, 8, pages > 0 ? pages : 0);
    int rc = step_retry(st);
    sqlite3_finalize(st);
    return (rc == SQLITE_DONE) ? 0 : -1;
}

static int update_session(tracker *t, const char *fast_hash, int64_t start_time,
                          int64_t end_time, int64_t add_active, int add_pages,
                          int pages_end, int64_t sleep_total)
{
    if (!fast_hash || !fast_hash[0])
        return -1;
    if (!t->st_update_session) {
        const char *sql =
            "UPDATE sessions SET end_time = ?3,"
            " active_seconds = active_seconds + ?4,"
            " pages_end = ?5,"
            " sleep_end = ?6,"
            " pages_read = pages_read + ?7,"
            " dirty = 1"
            " WHERE fast_hash = lower(?1) AND start_time = ?2 AND end_time < ?3";
        if (sqlite3_prepare_v2(t->stats, sql, -1, &t->st_update_session, NULL) != SQLITE_OK) {
            t->st_update_session = NULL;
            return -1;
        }
    }
    sqlite3_stmt *st = t->st_update_session;
    sqlite3_reset(st);
    sqlite3_clear_bindings(st);
    sqlite3_bind_text(st, 1, fast_hash, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(st, 2, start_time);
    sqlite3_bind_int64(st, 3, end_time);
    sqlite3_bind_int64(st, 4, add_active > 0 ? add_active : 0);
    sqlite3_bind_int(st, 5, pages_end);
    sqlite3_bind_int64(st, 6, sleep_total);
    sqlite3_bind_int(st, 7, add_pages > 0 ? add_pages : 0);
    int rc = step_retry(st);
    sqlite3_reset(st);
    return (rc == SQLITE_DONE) ? 0 : -1;
}

static int64_t insert_session_split(tracker *t, const pb_state *s,
                                    int64_t start_time, int64_t active,
                                    int pages, int set_pages_start,
                                    int64_t sleep_total,
                                    const pb_state *book_state, int *out_ok)
{
    if (out_ok) *out_ok = 0;
    const int64_t midnight = day_floor(s->position_ts);
    int64_t before = midnight - (s->position_ts - active);
    const int do_split = !(midnight <= start_time || before <= 0);
    int64_t ret_start = start_time;

    if (sqlite3_exec(t->stats, "BEGIN IMMEDIATE", NULL, NULL, NULL) != SQLITE_OK)
        return start_time;

    int ok = 0;
    if (!do_split) {
        ok = (insert_session(t, s, start_time, active, pages, set_pages_start, sleep_total) == 0);
    } else {
        if (before > active)
            before = active;
        const int pages_before =
            active > 0 ? (int)((int64_t)pages * before / active) : 0;
        const int pages_after = pages - pages_before;

        pb_state head = *s;
        head.position_ts = midnight - 1;
        if (pages > 0 && head.cpage >= pages_after)
            head.cpage -= pages_after;

        ok = (insert_session(t, &head, start_time, before, pages_before,
                             set_pages_start, sleep_total) == 0)
             && (insert_session(t, s, midnight, active - before, pages_after,
                                0, sleep_total) == 0);
        ret_start = midnight;
    }

    int book_upserted = 0;
    if (ok && book_state && book_needs_upsert(t, book_state)) {
        if (upsert_book_stmt(t, book_state) == 0)
            book_upserted = 1;
    }
    int sleep_flushed = 0;
    if (ok)
        sleep_flushed = (flush_sleep_if_dirty(t, 1) > 0);
    if (ok && sqlite3_exec(t->stats, "COMMIT", NULL, NULL, NULL) == SQLITE_OK) {
        if (book_upserted)
            record_last_book(t, book_state);
        if (sleep_flushed)
            t->sleep_unsaved = 0;
        if (out_ok) *out_ok = 1;
        return ret_start;
    }
    sqlite3_exec(t->stats, "ROLLBACK", NULL, NULL, NULL);
    return start_time;
}

static int64_t credit_window(tracker *t, const pb_state *s, int64_t row_start,
                             int64_t row_end, int64_t end_ts, int64_t active,
                             int pages, int start_pages, int64_t sleep_total,
                             const pb_state *book_state, int *out_ok)
{
    if (out_ok) *out_ok = 0;
    if (sqlite3_exec(t->stats, "BEGIN IMMEDIATE", NULL, NULL, NULL) != SQLITE_OK)
        return row_start;

    int ok = 1;
    const int64_t orig_row_start = row_start;
    const int64_t end_day = day_floor(end_ts);
    int cur_page_est = start_pages;
    if (day_floor(row_end) < end_day) {
        int64_t win_start = end_ts - active;
        if (win_start >= end_day) {
            pb_state split = *s;
            split.position_ts = end_day;
            split.cpage = cur_page_est;
            if (insert_session(t, &split, end_day, 0, 0, 0, sleep_total) != 0)
                ok = 0;
            row_start = end_day;
        } else {
            while (ok && day_floor(row_end) < end_day) {
                int64_t split_at = next_day_floor(row_end);
                if (split_at > end_day)
                    split_at = end_day;
                int64_t before = split_at - (end_ts - active);
                if (before < 0)
                    before = 0;
                if (before > active)
                    before = active;
                int pages_before =
                    active > 0 ? (int)((int64_t)pages * before / active) : 0;
                int split_page = (pages > 0) ? (cur_page_est + pages_before) : cur_page_est;
                if (s->cpage >= cur_page_est && split_page > s->cpage)
                    split_page = s->cpage;
                if (before > 0) {
                    if (update_session(t, s->fast_hash, row_start, split_at - 1,
                                       before, pages_before, split_page, sleep_total) != 0)
                        ok = 0;
                }
                pb_state split = *s;
                split.position_ts = split_at;
                split.cpage = split_page;
                if (ok && insert_session(t, &split, split_at, 0, 0, 0, sleep_total) != 0)
                    ok = 0;
                cur_page_est = split_page;
                row_start = split_at;
                row_end = split_at;
                active -= before;
                pages -= pages_before;
            }
        }
    }
    if (ok && update_session(t, s->fast_hash, row_start, end_ts, active, pages,
                             s->cpage, sleep_total) != 0)
        ok = 0;

    int book_upserted = 0;
    if (ok && book_state && book_needs_upsert(t, book_state)) {
        if (upsert_book_stmt(t, book_state) == 0)
            book_upserted = 1;
    }

    int sleep_flushed = 0;
    if (ok)
        sleep_flushed = (flush_sleep_if_dirty(t, 1) > 0);
    if (ok && sqlite3_exec(t->stats, "COMMIT", NULL, NULL, NULL) == SQLITE_OK) {
        if (book_upserted)
            record_last_book(t, book_state);
        if (sleep_flushed)
            t->sleep_unsaved = 0;
        if (out_ok) *out_ok = 1;
        return row_start;
    }
    sqlite3_exec(t->stats, "ROLLBACK", NULL, NULL, NULL);
    return orig_row_start;
}

static int resume_session(tracker *t, const pb_state *s)
{
    if (!s->fast_hash[0])
        return -1;
    if (!t->st_resume) {
        const char *sql =
            "SELECT start_time, end_time, pages_end, sleep_end FROM sessions"
            " WHERE fast_hash=lower(?1) AND recovered=0 AND start_time>=?2"
            " ORDER BY start_time DESC LIMIT 1";
        if (sqlite3_prepare_v2(t->stats, sql, -1, &t->st_resume, NULL) != SQLITE_OK) {
            t->st_resume = NULL;
            return -1;
        }
    }
    sqlite3_stmt *st = t->st_resume;
    sqlite3_reset(st);
    sqlite3_clear_bindings(st);
    sqlite3_bind_text(st, 1, s->fast_hash, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(st, 2, s->opentime);

    int found = -1;
    if (sqlite3_step(st) == SQLITE_ROW) {
        t->cur_book = s->bookid;
        strncpy(t->cur_fast_hash, s->fast_hash, sizeof(t->cur_fast_hash) - 1);
        t->cur_fast_hash[sizeof(t->cur_fast_hash) - 1] = '\0';
        t->cur_open = s->opentime;
        t->cur_row_start = sqlite3_column_int64(st, 0);
        t->cur_pos_ts = sqlite3_column_int64(st, 1);
        t->cur_pages = sqlite3_column_type(st, 2) == SQLITE_NULL
                           ? s->cpage
                           : sqlite3_column_int(st, 2);
        int64_t se = sqlite3_column_int64(st, 3);
        if (se < 0 || (t->sleep_loaded && se > t->sleep_total)) {
            t->cur_sleep = t->sleep_total;
        } else {
            t->cur_sleep = se;
        }
        if (t->last_activity_ts == 0) {
            int64_t recent_ts = (s->position_ts > s->opentime) ? s->position_ts : s->opentime;
            if ((int64_t)time(NULL) - recent_ts < IDLE_AFTER_SECONDS) {
                t->last_activity_ts = pb_activity_seconds();
            }
        }
        found = 0;
    }
    sqlite3_reset(st);
    return found;
}

static void close_previous_session(tracker *t, const pb_state *s, int64_t sleep_total)
{
    if (!s->fast_hash[0])
        return;
    sqlite3_stmt *st = NULL;
    const char *sql =
        "SELECT start_time, end_time, pages_end, sleep_end FROM sessions"
        " WHERE fast_hash=lower(?1) AND recovered=0 AND start_time<?2"
        " ORDER BY start_time DESC LIMIT 1";
    if (sqlite3_prepare_v2(t->stats, sql, -1, &st, NULL) != SQLITE_OK)
        return;
    sqlite3_bind_text(st, 1, s->fast_hash, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(st, 2, s->opentime);

    int64_t row_start = 0, row_end = 0, prev_sleep = -1;
    int pages_end = -1;
    int found = 0;
    if (sqlite3_step(st) == SQLITE_ROW) {
        row_start = sqlite3_column_int64(st, 0);
        row_end = sqlite3_column_int64(st, 1);
        if (sqlite3_column_type(st, 2) != SQLITE_NULL)
            pages_end = sqlite3_column_int(st, 2);
        if (sqlite3_column_type(st, 3) != SQLITE_NULL)
            prev_sleep = sqlite3_column_int64(st, 3);
        found = 1;
    }
    sqlite3_finalize(st);
    if (!found || row_end >= s->position_ts)
        return;

    const int64_t raw_span = s->position_ts - row_end;
    const int64_t span = awake_span(raw_span, s->position_ts, sleep_total, prev_sleep);
    const int has_pages = pages_end >= 0;
    const int delta = has_pages ? s->cpage - pages_end : -1;
    int64_t active = has_pages && delta < 0 ? 0 : credited(span, delta);
    if (page_jump(raw_span, delta))
        active = 0;
    if (active <= 0)
        return;
    const int pages = delta > 0 ? delta : 0;
    credit_window(t, s, row_start, row_end, s->position_ts, active, pages,
                  has_pages ? pages_end : s->cpage, sleep_total, NULL, NULL);
}

static int tracker_recover(tracker *t)
{
    sqlite3 *db = open_explorer(t->explorer_path);
    if (!db)
        return -1;
    const char *sql =
        "SELECT s.bookid, s.opentime, s.position_ts,"
        "  IFNULL(s.cpage,0), IFNULL(s.npage,0), IFNULL(s.completed,0),"
        "  IFNULL(s.completed_ts,0),"
        "  IFNULL(b.title,''), IFNULL(b.author,''),"
        "  IFNULL((SELECT CASE WHEN typeof(f.fast_hash)='text' AND length(f.fast_hash)=32"
        "          THEN f.storageid || lower(f.fast_hash) ELSE f.storageid || lower(hex(f.fast_hash)) END"
        "          FROM files f WHERE f.book_id = s.bookid"
        "          AND ((typeof(f.fast_hash)='text' AND length(f.fast_hash)=32) OR (typeof(f.fast_hash)='blob' AND length(f.fast_hash)=16))"
        "          ORDER BY f.storageid LIMIT 1), ''),"
        "  IFNULL((SELECT CASE WHEN typeof(f.fast_hash)='text' AND length(f.fast_hash)=32"
        "          THEN lower(f.fast_hash) ELSE lower(hex(f.fast_hash)) END"
        "          FROM files f WHERE f.book_id = s.bookid"
        "          AND ((typeof(f.fast_hash)='text' AND length(f.fast_hash)=32) OR (typeof(f.fast_hash)='blob' AND length(f.fast_hash)=16))"
        "          ORDER BY f.storageid LIMIT 1), '')"
        " FROM books_settings s JOIN books_impl b ON b.id = s.bookid"
        " WHERE (s.opentime > 0 AND s.position_ts > 0)"
        "    OR (s.completed = 1 AND s.completed_ts > 0)";
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) != SQLITE_OK) {
        sqlite3_close(db);
        return -1;
    }
    int n = 0;
    int in_tx = (sqlite3_exec(t->stats, "BEGIN IMMEDIATE", NULL, NULL, NULL) == SQLITE_OK);
    while (sqlite3_step(st) == SQLITE_ROW) {
        pb_state s;
        fill_state(st, &s);
        upsert_book(t, &s);
        n++;
    }
    if (in_tx) {
        if (sqlite3_exec(t->stats, "COMMIT", NULL, NULL, NULL) != SQLITE_OK)
            sqlite3_exec(t->stats, "ROLLBACK", NULL, NULL, NULL);
    }
    sqlite3_finalize(st);
    sqlite3_close(db);
    return n;
}

static int tracker_observe(tracker *t, const pb_state *s, int64_t sleep_total)
{
    if (!s || s->bookid <= 0 || !s->fast_hash[0])
        return 0;

    pb_state open = *s;
    if (open.position_ts < open.opentime) {
        if (t->cur_open != s->opentime || strcmp(t->cur_fast_hash, s->fast_hash) != 0)
            close_previous_session(t, s, sleep_total);
        open.position_ts = open.opentime;
    }

    if (resume_session(t, &open) != 0) {
        int64_t prev_end = 0;
        const int prev = prev_pages_end_at(t, open.fast_hash, open.opentime, &prev_end);
        /* Ignore repaginated cpage when no new position_ts save backs it up. */
        if (prev >= 0 && s->position_ts <= prev_end && s->position_ts <= s->opentime) {
            open.cpage = prev;
        }
        const int delta = prev < 0 ? -1 : open.cpage - prev;
        const int64_t span = open.position_ts - open.opentime;
        int64_t active = credited(span, delta);
        if (page_jump(span, delta))
            active = 0;
        const int pages = active > 0 && delta > 0 ? delta : 0;
        int ins_ok = 0;
        int64_t new_row_start =
            insert_session_split(t, &open, open.opentime, active, pages, 1, sleep_total, s, &ins_ok);
        if (!ins_ok)
            return 0;
        t->cur_row_start = new_row_start;
        t->cur_book = open.bookid;
        strncpy(t->cur_fast_hash, open.fast_hash, sizeof(t->cur_fast_hash) - 1);
        t->cur_fast_hash[sizeof(t->cur_fast_hash) - 1] = '\0';
        t->cur_open = open.opentime;
        t->cur_pos_ts = open.position_ts;
        t->cur_pages = open.cpage;
        t->cur_sleep = sleep_total;
        return 1;
    }

    if (s->position_ts > t->cur_pos_ts) {
        const int64_t raw_span = s->position_ts - t->cur_pos_ts;
        const int64_t span = awake_span(raw_span, s->position_ts, sleep_total, t->cur_sleep);

        const int delta = s->cpage - t->cur_pages;
        const int delta_fwd = delta > 0 ? delta : 0;
        int64_t gap = delta < 0 ? 0 : credited(span, delta);
        if (page_jump(raw_span, delta))
            gap = 0;
        const int pages = gap > 0 ? delta_fwd : 0;

        int win_ok = 0;
        int64_t next_row_start = credit_window(t, s, t->cur_row_start, t->cur_pos_ts,
                                               s->position_ts, gap, pages, t->cur_pages,
                                               sleep_total, s, &win_ok);
        if (win_ok) {
            t->cur_row_start = next_row_start;
            t->cur_pos_ts = s->position_ts;
            t->cur_pages = s->cpage;
            t->cur_sleep = sleep_total;
            return 2;
        }
    } else {
        /* Update book metadata only when fields actually changed (e.g. completed toggle without position_ts advance). */
        upsert_book_if_changed(t, s);
    }
    return 0;
}

static int daemon_pid_matches(int pid)
{
    char path[64];
    snprintf(path, sizeof(path), PROC_ROOT "/%d/cmdline", pid);
    FILE *f = fopen(path, "rb");
    if (!f)
        return 0;
    char cmdline[512];
    size_t n = fread(cmdline, 1, sizeof(cmdline), f);
    fclose(f);

    char *arg1 = memchr(cmdline, '\0', n);
    static const char expected[] = "--daemon";
    size_t remaining = arg1 ? n - (size_t)(arg1 + 1 - cmdline) : 0;
    return remaining >= sizeof(expected)
        && memcmp(arg1 + 1, expected, sizeof(expected)) == 0;
}

static int active_daemon_pid(void)
{
    FILE *f = fopen(PIDFILE, "r");
    if (!f)
        return 0;
    char line[32];
    int pid = 0;
    if (fgets(line, sizeof(line), f)) {
        unsigned int parsed = 0;
        const char *p = line;
        while (*p >= '0' && *p <= '9'
               && parsed <= (2147483647u - (unsigned int)(*p - '0')) / 10u)
            parsed = parsed * 10u + (unsigned int)(*p++ - '0');
        if (p != line && (*p == '\n' || *p == '\0') && parsed > 0)
            pid = (int)parsed;
    }
    fclose(f);
    if (pid == (int)getpid()) {
        unlink(PIDFILE);
        return 0;
    }
    if (pid > 0 && kill(pid, 0) == 0 && daemon_pid_matches(pid))
        return pid;
    unlink(PIDFILE);
    return 0;
}

static void write_pidfile(void)
{
    char tmp[128];
    snprintf(tmp, sizeof(tmp), "%s.tmp.%d", PIDFILE, (int)getpid());
    FILE *f = fopen(tmp, "w");
    if (f) {
        fprintf(f, "%d\n", (int)getpid());
        fflush(f);
        if (fclose(f) == 0 && rename(tmp, PIDFILE) == 0)
            return;
        unlink(tmp);
    }
}

static int acquire_daemon_lock(void)
{
    int fd = open(LOCKFILE, O_CREAT | O_RDWR | O_CLOEXEC, 0644);
    if (fd < 0)
        return -1;
    if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static int watch_library(const char *db_path)
{
    int fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (fd < 0)
        return -1;
    char dir[512];
    snprintf(dir, sizeof(dir), "%s", db_path);
    char *slash = strrchr(dir, '/');
    if (!slash) {
        close(fd);
        return -1;
    }
    *slash = '\0';
    if (inotify_add_watch(fd, dir,
                          IN_MODIFY | IN_CLOSE_WRITE | IN_CREATE | IN_MOVED_TO) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static int inotify_has_explorer_db(const char *buf, ssize_t len)
{
    ssize_t off = 0;
    while (off + (ssize_t)sizeof(struct inotify_event) <= len) {
        const struct inotify_event *ev = (const struct inotify_event *)(buf + off);
        if (ev->len > 0) {
            size_t maxlen = (size_t)ev->len;
            size_t nlen = strnlen(ev->name, maxlen);
            if ((nlen == 13 && memcmp(ev->name, "explorer-3.db", 13) == 0) ||
                (nlen == 17 && memcmp(ev->name, "explorer-3.db-wal", 17) == 0)) {
                return 1;
            }
        }
        off += (ssize_t)sizeof(struct inotify_event) + (ssize_t)ev->len;
    }
    return 0;
}

static int wait_for_library_change(int wfd, int poll_seconds)
{
    if (poll_seconds < 1)
        poll_seconds = POLL_SECONDS;
    if (wfd < 0) {
        /* Sleep for the full poll interval; SIGTERM/SIGINT interrupts nanosleep via EINTR. */
        struct timespec rem = {poll_seconds, 0};
        while (running && nanosleep(&rem, &rem) == -1 && errno == EINTR)
            ;
        return -1;
    }
    const int64_t deadline = pb_monotonic_seconds() + (int64_t)poll_seconds;
    while (running) {
        int64_t now = pb_monotonic_seconds();
        if (now >= deadline)
            return 0;
        fd_set r;
        FD_ZERO(&r);
        FD_SET(wfd, &r);
        struct timeval tv = {(long)(deadline - now), 0};
        if (select(wfd + 1, &r, NULL, NULL, &tv) <= 0)
            return 0;
        char buf[4096];
        int relevant = 0;
        ssize_t n;
        while ((n = read(wfd, buf, sizeof(buf))) > 0) {
            if (inotify_has_explorer_db(buf, n))
                relevant = 1;
        }
        if (n == 0 || (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
            return -1;
        }
        if (relevant) {
            const struct timespec settle = {DEBOUNCE_SECONDS, 0};
            nanosleep(&settle, NULL);
            while ((n = read(wfd, buf, sizeof(buf))) > 0)
                ;
            if (n == 0 || (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
                return -1;
            }
            return 1;
        }
    }
    return 0;
}

int mylib_tracker_run(void)
{
    setsid();
    int lock_fd = acquire_daemon_lock();
    if (lock_fd < 0)
        return 0;
    if (active_daemon_pid()) {
        close(lock_fd);
        return 0;
    }

    struct sigaction action;
    memset(&action, 0, sizeof(action));
    action.sa_handler = on_term;
    sigemptyset(&action.sa_mask);
    if (sigaction(SIGTERM, &action, NULL) != 0
        || sigaction(SIGINT, &action, NULL) != 0) {
        close(lock_fd);
        return 1;
    }

    mkdir(STATS_DIR, 0755);
    write_pidfile();

    tracker t;
    if (tracker_init(&t, STATS_DB, EXPLORER_DB) != 0) {
        unlink(PIDFILE);
        close(lock_fd);
        return 1;
    }
    struct stat db_st;
    ino_t stats_ino = (stat(STATS_DB, &db_st) == 0) ? db_st.st_ino : 0;
    dev_t stats_dev = (stats_ino != 0) ? db_st.st_dev : 0;
    tracker_recover(&t);
    int wfd = watch_library(t.explorer_path);
    int64_t last_inotify_try = pb_monotonic_seconds();
    int db_changed = 1;
    int64_t last_read = 0;
    int last_poll_sec = POLL_SECONDS;

    while (running) {
        struct stat cur_st;
        if (stat(STATS_DB, &cur_st) != 0) {
            if (t.stats) {
                tracker_close(&t);
                stats_ino = 0;
                stats_dev = 0;
            }
            db_changed = 1;
        } else if (!t.stats || cur_st.st_ino != stats_ino || cur_st.st_dev != stats_dev) {
            const int64_t prev_wall = t.mark_wall;
            const int64_t prev_mono = t.mark_mono;
            const int64_t prev_bt = t.bt_gap_prev;
            const int prev_bt_valid = t.bt_gap_valid;
            tracker_close(&t);
            if (tracker_init(&t, STATS_DB, EXPLORER_DB) == 0) {
                t.mark_wall = prev_wall;
                t.mark_mono = prev_mono;
                t.bt_gap_prev = prev_bt;
                t.bt_gap_valid = prev_bt_valid;
                if (stat(STATS_DB, &db_st) == 0) {
                    stats_ino = db_st.st_ino;
                    stats_dev = db_st.st_dev;
                } else {
                    stats_ino = 0;
                    stats_dev = 0;
                }
                tracker_recover(&t);
            }
            db_changed = 1;
        }

        const int64_t loop_mono = pb_monotonic_seconds();
        if (wfd >= 0 && t.explorer_ro == NULL) {
            struct stat est;
            if (stat(t.explorer_path, &est) != 0) {
                close(wfd);
                wfd = -1;
            }
        }
        if (wfd < 0 && loop_mono - last_inotify_try >= INOTIFY_RETRY_SECONDS) {
            wfd = watch_library(t.explorer_path);
            last_inotify_try = loop_mono;
        }

        const int64_t sleep_total = t.stats ? note_sleep(&t, last_poll_sec) : 0;
        const int64_t loop_act = pb_activity_seconds();
        const int is_active_pre = (t.cur_book > 0 && t.last_activity_ts > 0 &&
                                   loop_act - t.last_activity_ts < IDLE_AFTER_SECONDS);
        if (t.stats && (db_changed != 0 || (is_active_pre && loop_mono - last_read >= FALLBACK_POLL_SECONDS))) {
            pb_state s;
            int rrc = tracker_read_state_cached(&t, &s);
            if (rrc == 0) {
                if (tracker_observe(&t, &s, sleep_total) > 0) {
                    t.last_activity_ts = loop_act;
                }
            }
            last_read = loop_mono;
        }
        if (flush_sleep_if_dirty(&t, 0) > 0)
            t.sleep_unsaved = 0;
        const int is_active = (t.cur_book > 0 && t.last_activity_ts > 0 &&
                               loop_act - t.last_activity_ts < IDLE_AFTER_SECONDS);
        const int sleep_poll_active = (t.cur_book > 0 && t.last_activity_ts > 0 &&
                                       loop_act - t.last_activity_ts < SLEEP_POLL_WINDOW_SECONDS);
        last_poll_sec = (wfd < 0)
            ? (is_active ? NO_INOTIFY_READ_POLL_SEC : NO_INOTIFY_IDLE_POLL_SEC)
            : (sleep_poll_active ? POLL_SECONDS : IDLE_POLL_SECONDS);
        db_changed = wait_for_library_change(wfd, last_poll_sec);
        if (db_changed < 0 && wfd >= 0) {
            close(wfd);
            wfd = -1;
        }
    }

    if (flush_sleep_if_dirty(&t, 1) > 0)
        t.sleep_unsaved = 0;
    if (wfd >= 0)
        close(wfd);
    tracker_close(&t);
    unlink(PIDFILE);
    close(lock_fd);
    return 0;
}
