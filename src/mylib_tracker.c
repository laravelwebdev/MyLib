#define _GNU_SOURCE
#include <errno.h>
#include <signal.h>
#include <sqlite3.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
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
#define PROC_ROOT   "/proc"

#define POLL_SECONDS         60
#define PRESENCE_GAP_SECONDS 120
#define SECONDS_PER_PAGE_CAP 300
#define DEBOUNCE_SECONDS     2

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
    const char *explorer_path;
    int64_t cur_book, cur_open, cur_pos_ts;
    char cur_fast_hash[64];
    int64_t cur_row_base;
    int64_t cur_row_present;
    int64_t cur_last_present;
    int64_t cur_budget_used;
    int cur_row_moved;
    int cur_pages_last;
    int64_t cur_row_start;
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
    "  PRIMARY KEY (fast_hash, start_time));";

static const char *MIGRATE =
    "INSERT OR IGNORE INTO sessions_archived"
    " SELECT * FROM sessions WHERE recovered = 1;"
    "DELETE FROM sessions WHERE recovered = 1;";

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

static int migrate_completed_ts(sqlite3 *db)
{
    sqlite3_stmt *st = NULL;
    int found = 0;
    if (sqlite3_prepare_v2(db, "PRAGMA table_info(books)", -1, &st, NULL) != SQLITE_OK)
        return -1;
    while (sqlite3_step(st) == SQLITE_ROW) {
        const char *col = (const char *)sqlite3_column_text(st, 1);
        if (col && !strcmp(col, "completed_ts"))
            found = 1;
    }
    sqlite3_finalize(st);
    return found ? 0 : exec1(db, "ALTER TABLE books ADD COLUMN completed_ts INTEGER NOT NULL DEFAULT 0");
}

static void tracker_close(tracker *t)
{
    if (t->stats)
        sqlite3_close(t->stats);
    t->stats = NULL;
}

static int tracker_init(tracker *t, const char *stats_path, const char *explorer_path)
{
    memset(t, 0, sizeof(*t));
    t->explorer_path = explorer_path;
    if (sqlite3_open(stats_path, &t->stats) != SQLITE_OK) {
        tracker_close(t);
        return -1;
    }
    sqlite3_busy_timeout(t->stats, 2000);
    if (exec1(t->stats, "BEGIN IMMEDIATE") != 0
        || exec1(t->stats, SCHEMA) != 0
        || migrate_completed_ts(t->stats) != 0
        || exec1(t->stats, MIGRATE) != 0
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
    sqlite3_busy_timeout(db, 1000);
    return db;
}

static const char *STATE_SQL =
    "SELECT s.bookid, s.opentime, s.position_ts,"
    "  IFNULL(s.cpage,0), IFNULL(s.npage,0), IFNULL(s.completed,0),"
    "  IFNULL(s.completed_ts,0),"
    "  IFNULL(b.title,''), IFNULL(b.author,''),"
    "  IFNULL((SELECT CASE WHEN typeof(f.fast_hash)='text' AND length(f.fast_hash)=32"
    "          THEN f.storageid || lower(f.fast_hash) ELSE f.storageid || lower(hex(f.fast_hash)) END"
    "          FROM files f WHERE f.book_id = s.bookid ORDER BY f.storageid LIMIT 1), ''),"
    "  IFNULL((SELECT CASE WHEN typeof(f.fast_hash)='text' AND length(f.fast_hash)=32"
    "          THEN lower(f.fast_hash) ELSE lower(hex(f.fast_hash)) END"
    "          FROM files f WHERE f.book_id = s.bookid ORDER BY f.storageid LIMIT 1), '')"
    " FROM books_settings s JOIN books_impl b ON b.id = s.bookid"
    " WHERE s.opentime > 0 AND s.position_ts > 0"
    " ORDER BY MAX(IFNULL(s.position_ts, 0), IFNULL(s.opentime, 0)) DESC LIMIT 1";

static void fill_state(sqlite3_stmt *st, pb_state *out)
{
    memset(out, 0, sizeof(*out));
    out->bookid = sqlite3_column_int64(st, 0);
    out->opentime = sqlite3_column_int64(st, 1);
    out->position_ts = sqlite3_column_int64(st, 2);
    if (out->position_ts < out->opentime)
        out->position_ts = out->opentime;
    out->cpage = sqlite3_column_int(st, 3);
    out->npage = sqlite3_column_int(st, 4);
    out->completed = sqlite3_column_int(st, 5);
    out->completed_ts = sqlite3_column_int64(st, 6);
    const char *title = (const char *)sqlite3_column_text(st, 7);
    const char *author = (const char *)sqlite3_column_text(st, 8);
    const char *cover = (const char *)sqlite3_column_text(st, 9);
    const char *fhash = (const char *)sqlite3_column_text(st, 10);
    if (title) snprintf(out->title, sizeof(out->title), "%s", title);
    if (author) snprintf(out->author, sizeof(out->author), "%s", author);
    if (cover) snprintf(out->cover, sizeof(out->cover), "%s", cover);
    if (fhash) snprintf(out->fast_hash, sizeof(out->fast_hash), "%s", fhash);
}

static int tracker_read_state(const char *explorer_path, pb_state *out)
{
    sqlite3 *db = open_explorer(explorer_path);
    if (!db)
        return -1;
    sqlite3_stmt *st = NULL;
    int rc = -1;
    if (sqlite3_prepare_v2(db, STATE_SQL, -1, &st, NULL) == SQLITE_OK) {
        int step = sqlite3_step(st);
        if (step == SQLITE_ROW) {
            fill_state(st, out);
            rc = 0;
        } else if (step == SQLITE_DONE) {
            rc = 1;
        }
        sqlite3_finalize(st);
    }
    sqlite3_close(db);
    return rc;
}

static void upsert_book(tracker *t, const pb_state *s)
{
    if (!s->fast_hash[0])
        return;
    const char *sql =
        "INSERT INTO books(title, author, cover, cpage, npage,"
        "                  completed, completed_ts, last_seen, fast_hash)"
        " VALUES(?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, lower(?9))"
        " ON CONFLICT(fast_hash) DO UPDATE SET"
        "  title = CASE WHEN length(excluded.title) > 0 THEN excluded.title ELSE books.title END,"
        "  author = CASE WHEN length(excluded.author) > 0 THEN excluded.author ELSE books.author END,"
        "  cover = CASE WHEN length(excluded.cover) > 0 THEN excluded.cover ELSE books.cover END,"
        "  cpage = excluded.cpage,"
        "  npage = CASE WHEN excluded.npage > 0 THEN excluded.npage ELSE books.npage END,"
        "  completed = excluded.completed,"
        "  completed_ts = CASE WHEN excluded.completed = 0 THEN 0 WHEN excluded.completed_ts > 0 THEN excluded.completed_ts ELSE books.completed_ts END,"
        "  last_seen = MAX(IFNULL(books.last_seen, 0), excluded.last_seen)";
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(t->stats, sql, -1, &st, NULL) != SQLITE_OK)
        return;
    sqlite3_bind_text(st, 1, s->title, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 2, s->author, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 3, s->cover, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(st, 4, s->cpage);
    sqlite3_bind_int(st, 5, s->npage);
    sqlite3_bind_int(st, 6, s->completed);
    sqlite3_bind_int64(st, 7, s->completed_ts);
    sqlite3_bind_int64(st, 8, s->position_ts > 0 ? s->position_ts : s->completed_ts);
    sqlite3_bind_text(st, 9, s->fast_hash, -1, SQLITE_TRANSIENT);
    sqlite3_step(st);
    sqlite3_finalize(st);
}

static int prev_pages_end(tracker *t, const char *fast_hash, int64_t before)
{
    sqlite3_stmt *st = NULL;
    int val = -1;
    const char *sql =
        "SELECT pages_end FROM sessions WHERE fast_hash=?1 AND start_time<?2"
        " AND pages_end IS NOT NULL ORDER BY start_time DESC LIMIT 1";
    if (sqlite3_prepare_v2(t->stats, sql, -1, &st, NULL) != SQLITE_OK)
        return -1;
    sqlite3_bind_text(st, 1, fast_hash, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(st, 2, before);
    if (sqlite3_step(st) == SQLITE_ROW)
        val = sqlite3_column_int(st, 0);
    sqlite3_finalize(st);
    return val;
}

static void insert_session(tracker *t, const char *fast_hash, int64_t start_time,
                           int64_t end_time, int cpage, int set_pages_start)
{
    if (!fast_hash || !fast_hash[0])
        return;
    const char *sql =
        "INSERT OR IGNORE INTO sessions(fast_hash, start_time, end_time,"
        " active_seconds, pages_start, pages_end, recovered)"
        " VALUES(lower(?1), ?2, ?3, 0, ?4, ?5, 0)";
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(t->stats, sql, -1, &st, NULL) != SQLITE_OK)
        return;
    sqlite3_bind_text(st, 1, fast_hash, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(st, 2, start_time);
    sqlite3_bind_int64(st, 3, end_time);
    int ps = prev_pages_end(t, fast_hash, start_time);
    if (ps < 0 && set_pages_start)
        ps = cpage;
    if (ps >= 0)
        sqlite3_bind_int(st, 4, ps);
    else
        sqlite3_bind_null(st, 4);
    sqlite3_bind_int(st, 5, cpage);
    sqlite3_step(st);
    sqlite3_finalize(st);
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

static void write_row(tracker *t, int64_t start_time, int64_t end_time, int64_t active)
{
    if (!t->cur_fast_hash[0])
        return;
    const char *sql =
        "UPDATE sessions SET end_time = ?3,"
        " active_seconds = ?4,"
        " pages_end = ?5"
        " WHERE fast_hash = lower(?1) AND start_time = ?2";
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(t->stats, sql, -1, &st, NULL) != SQLITE_OK)
        return;
    sqlite3_bind_text(st, 1, t->cur_fast_hash, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(st, 2, start_time);
    sqlite3_bind_int64(st, 3, end_time);
    sqlite3_bind_int64(st, 4, active);
    sqlite3_bind_int(st, 5, t->cur_pages_last);
    sqlite3_step(st);
    sqlite3_finalize(st);
}

static void write_current(tracker *t, int64_t present, int64_t end_time)
{
    if (end_time < t->cur_pos_ts)
        end_time = t->cur_pos_ts;
    if (end_time < t->cur_row_start)
        end_time = t->cur_row_start;

    int64_t elapsed = present - t->cur_row_present;
    if (elapsed < 0) elapsed = 0;
    const int64_t budget = (int64_t)t->cur_row_moved * SECONDS_PER_PAGE_CAP;
    const int64_t avail = budget > t->cur_budget_used ? budget - t->cur_budget_used : 0;
    if (elapsed > avail) elapsed = avail;

    if (day_floor(t->cur_row_start) == day_floor(end_time)) {
        int64_t active = t->cur_row_base + elapsed;
        const int64_t span = end_time >= t->cur_row_start
            ? end_time - t->cur_row_start + 1 : 0;
        if (active > span && span >= t->cur_row_base)
            active = span;
        write_row(t, t->cur_row_start, end_time, active);
        t->cur_last_present = present;
        return;
    }

    int64_t split = next_day_floor(t->cur_row_start);
    const int64_t total_span = end_time - t->cur_row_start;
    int64_t head = total_span > 0
        ? (elapsed * (split - t->cur_row_start)) / total_span
        : 0;
    if (head < 0) head = 0;
    if (head > elapsed) head = elapsed;
    write_row(t, t->cur_row_start, split - 1, t->cur_row_base + head);
    t->cur_budget_used += head;

    int64_t rem = elapsed - head;
    while (day_floor(split) < day_floor(end_time)) {
        int64_t nxt = next_day_floor(split);
        int64_t chunk = total_span > 0 ? (elapsed * (nxt - split)) / total_span : 0;
        if (chunk > rem) chunk = rem;
        insert_session(t, t->cur_fast_hash, split, nxt - 1, t->cur_pages_last, 0);
        write_row(t, split, nxt - 1, chunk);
        t->cur_budget_used += chunk;
        rem -= chunk;
        split = nxt;
    }

    insert_session(t, t->cur_fast_hash, split, end_time, t->cur_pages_last, 0);
    write_row(t, split, end_time, rem);
    t->cur_row_start = split;
    t->cur_row_base = 0;
    t->cur_row_present = present - rem;
    t->cur_last_present = present;
}

static void refresh_current(tracker *t)
{
    sqlite3 *db = open_explorer(t->explorer_path);
    if (!db)
        return;
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db,
                           "SELECT position_ts,IFNULL(cpage,0)"
                           " FROM books_settings WHERE bookid=?1 AND opentime=?2"
                           " ORDER BY profileid LIMIT 1",
                           -1, &st, NULL) == SQLITE_OK) {
        sqlite3_bind_int64(st, 1, t->cur_book);
        sqlite3_bind_int64(st, 2, t->cur_open);
        if (sqlite3_step(st) == SQLITE_ROW) {
            const int64_t position_ts = sqlite3_column_int64(st, 0);
            const int cpage = sqlite3_column_int(st, 1);
            int delta = cpage > t->cur_pages_last
                ? cpage - t->cur_pages_last
                : t->cur_pages_last - cpage;
            if (delta >= 5) {
                sqlite3_stmt *jst = NULL;
                if (t->cur_fast_hash[0] &&
                    sqlite3_prepare_v2(t->stats,
                        "UPDATE sessions SET pages_start = ?3, pages_end = ?3"
                        " WHERE fast_hash = lower(?1) AND start_time = ?2",
                        -1, &jst, NULL) == SQLITE_OK) {
                    sqlite3_bind_text(jst, 1, t->cur_fast_hash, -1, SQLITE_TRANSIENT);
                    sqlite3_bind_int64(jst, 2, t->cur_row_start);
                    sqlite3_bind_int(jst, 3, cpage);
                    sqlite3_step(jst);
                    sqlite3_finalize(jst);
                }
            } else {
                t->cur_row_moved += delta;
            }
            t->cur_pages_last = cpage;
            sqlite3_stmt *update = NULL;
            if (sqlite3_prepare_v2(t->stats,
                                   "UPDATE books SET cpage=?1,last_seen=?2"
                                   " WHERE fast_hash=lower(?3)",
                                   -1, &update, NULL) == SQLITE_OK) {
                sqlite3_bind_int(update, 1, cpage);
                sqlite3_bind_int64(update, 2, position_ts);
                sqlite3_bind_text(update, 3, t->cur_fast_hash, -1, SQLITE_TRANSIENT);
                sqlite3_step(update);
            }
            sqlite3_finalize(update);
        }
    }
    sqlite3_finalize(st);
    sqlite3_close(db);
}

static void tracker_flush(tracker *t, int64_t present, int64_t end_time)
{
    if (t->cur_book <= 0)
        return;
    const int64_t pending = present - t->cur_last_present;
    int64_t logical_end = t->cur_pos_ts;
    if (pending > 0 && end_time > logical_end) {
        logical_end += pending;
        if (logical_end > end_time)
            logical_end = end_time;
    }
    refresh_current(t);
    write_current(t, present, logical_end);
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
        "          FROM files f WHERE f.book_id = s.bookid ORDER BY f.storageid LIMIT 1), ''),"
        "  IFNULL((SELECT CASE WHEN typeof(f.fast_hash)='text' AND length(f.fast_hash)=32"
        "          THEN lower(f.fast_hash) ELSE lower(hex(f.fast_hash)) END"
        "          FROM files f WHERE f.book_id = s.bookid ORDER BY f.storageid LIMIT 1), '')"
        " FROM books_settings s JOIN books_impl b ON b.id = s.bookid"
        " WHERE (s.opentime > 0 AND s.position_ts > 0)"
        "    OR (s.completed = 1 AND s.completed_ts > 0)";
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db, sql, -1, &st, NULL) != SQLITE_OK) {
        sqlite3_close(db);
        return -1;
    }
    int n = 0;
    while (sqlite3_step(st) == SQLITE_ROW) {
        pb_state s;
        fill_state(st, &s);
        upsert_book(t, &s);
        n++;
    }
    sqlite3_finalize(st);
    sqlite3_close(db);
    return n;
}

static int64_t adopt_row(tracker *t, const char *fast_hash, int64_t start_time)
{
    if (!fast_hash || !fast_hash[0])
        return 0;
    sqlite3_stmt *st = NULL;
    int64_t active = 0;
    if (sqlite3_prepare_v2(t->stats,
                           "SELECT active_seconds FROM sessions"
                           " WHERE fast_hash=lower(?1) AND start_time=?2",
                           -1, &st, NULL) == SQLITE_OK) {
        sqlite3_bind_text(st, 1, fast_hash, -1, SQLITE_TRANSIENT);
        sqlite3_bind_int64(st, 2, start_time);
        if (sqlite3_step(st) == SQLITE_ROW)
            active = sqlite3_column_int64(st, 0);
        sqlite3_finalize(st);
    }
    return active;
}

static int tracker_observe(tracker *t, const pb_state *s, int64_t present)
{
    if (!s || s->bookid <= 0)
        return 0;

    upsert_book(t, s);

    const int fresh = (s->bookid != t->cur_book || s->opentime != t->cur_open);
    if (!fresh && s->position_ts <= t->cur_pos_ts)
        return 0;

    if (fresh) {
        tracker_flush(t, present, s->opentime - 1);
        insert_session(t, s->fast_hash, s->opentime, s->position_ts, s->cpage, 1);
        t->cur_book = s->bookid;
        strncpy(t->cur_fast_hash, s->fast_hash, sizeof(t->cur_fast_hash) - 1);
        t->cur_fast_hash[sizeof(t->cur_fast_hash) - 1] = '\0';
        t->cur_open = s->opentime;
        t->cur_row_start = s->opentime;
        t->cur_row_base = adopt_row(t, s->fast_hash, s->opentime);
        t->cur_row_present = present;
        t->cur_last_present = present;
        t->cur_budget_used = 0;
        t->cur_row_moved = 1;
        t->cur_pages_last = s->cpage;
        t->cur_pos_ts = s->position_ts;
    }

    int delta = s->cpage > t->cur_pages_last
        ? s->cpage - t->cur_pages_last
        : t->cur_pages_last - s->cpage;
    if (!fresh && delta >= 5) {
        /* Large page jump (TOC/slider/restore): reset session pages_start instead of inflating pace/budget */
        sqlite3_stmt *jst = NULL;
        if (t->cur_fast_hash[0] &&
            sqlite3_prepare_v2(t->stats,
                "UPDATE sessions SET pages_start = ?3, pages_end = ?3"
                " WHERE fast_hash = lower(?1) AND start_time = ?2",
                -1, &jst, NULL) == SQLITE_OK) {
            sqlite3_bind_text(jst, 1, t->cur_fast_hash, -1, SQLITE_TRANSIENT);
            sqlite3_bind_int64(jst, 2, t->cur_row_start);
            sqlite3_bind_int(jst, 3, s->cpage);
            sqlite3_step(jst);
            sqlite3_finalize(jst);
        }
    } else {
        t->cur_row_moved += delta;
    }
    t->cur_pages_last = s->cpage;

    write_current(t, present, s->position_ts);
    t->cur_pos_ts = s->position_ts;
    return fresh ? 1 : 2;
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
    FILE *f = fopen(PIDFILE, "w");
    if (f) {
        fprintf(f, "%d\n", (int)getpid());
        fclose(f);
    }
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
        if (ev->len > 0 && strncmp(ev->name, "explorer-3.db", 13) == 0)
            return 1;
        off += (ssize_t)sizeof(struct inotify_event) + (ssize_t)ev->len;
    }
    return 0;
}

static void wait_for_library_change(int wfd)
{
    if (wfd < 0) {
        const time_t due = time(NULL) + POLL_SECONDS;
        while (running && time(NULL) < due) {
            const struct timespec slice = {0, 200 * 1000 * 1000};
            nanosleep(&slice, NULL);
        }
        return;
    }
    const time_t deadline = time(NULL) + POLL_SECONDS;
    while (running) {
        time_t now = time(NULL);
        if (now >= deadline)
            return;
        fd_set r;
        FD_ZERO(&r);
        FD_SET(wfd, &r);
        struct timeval tv = {deadline - now, 0};
        if (select(wfd + 1, &r, NULL, NULL, &tv) <= 0)
            return;
        char buf[4096];
        int relevant = 0;
        ssize_t n;
        while ((n = read(wfd, buf, sizeof(buf))) > 0) {
            if (inotify_has_explorer_db(buf, n))
                relevant = 1;
        }
        if (relevant) {
            const struct timespec settle = {DEBOUNCE_SECONDS, 0};
            nanosleep(&settle, NULL);
            while (read(wfd, buf, sizeof(buf)) > 0)
                ;
            return;
        }
    }
}

int mylib_tracker_run(void)
{
    setsid();
    if (active_daemon_pid())
        return 0;

    struct sigaction action;
    memset(&action, 0, sizeof(action));
    action.sa_handler = on_term;
    sigemptyset(&action.sa_mask);
    if (sigaction(SIGTERM, &action, NULL) != 0
        || sigaction(SIGINT, &action, NULL) != 0)
        return 1;

    mkdir(STATS_DIR, 0755);
    write_pidfile();

    tracker t;
    if (tracker_init(&t, STATS_DB, EXPLORER_DB) != 0) {
        unlink(PIDFILE);
        return 1;
    }
    struct stat db_st;
    ino_t stats_ino = (stat(STATS_DB, &db_st) == 0) ? db_st.st_ino : 0;
    dev_t stats_dev = (stats_ino != 0) ? db_st.st_dev : 0;
    tracker_recover(&t);
    const int wfd = watch_library(t.explorer_path);
    time_t last_loop = 0;
    int64_t present = 0;
    while (running) {
        struct stat cur_st;
        if (stat(STATS_DB, &cur_st) != 0 || cur_st.st_ino != stats_ino || cur_st.st_dev != stats_dev) {
            tracker_close(&t);
            t.cur_book = 0;
            t.cur_open = 0;
            t.cur_pos_ts = 0;
            t.cur_fast_hash[0] = '\0';
            t.cur_row_base = 0;
            t.cur_row_present = 0;
            t.cur_last_present = 0;
            t.cur_budget_used = 0;
            t.cur_row_moved = 0;
            t.cur_pages_last = 0;
            t.cur_row_start = 0;
            if (tracker_init(&t, STATS_DB, EXPLORER_DB) == 0) {
                stats_ino = (stat(STATS_DB, &db_st) == 0) ? db_st.st_ino : 0;
                stats_dev = (stats_ino != 0) ? db_st.st_dev : 0;
                tracker_recover(&t);
            }
        }
        pb_state s;
        const time_t loop_now = time(NULL);
        const time_t gap = last_loop ? loop_now - last_loop : 0;
        if (gap > 0 && gap <= PRESENCE_GAP_SECONDS)
            present += gap;
        last_loop = loop_now;

        if (t.stats && tracker_read_state(t.explorer_path, &s) == 0)
            tracker_observe(&t, &s, present);
        wait_for_library_change(wfd);
    }
    {
        const time_t now = time(NULL);
        const time_t gap = last_loop ? now - last_loop : 0;
        if (gap > 0 && gap <= PRESENCE_GAP_SECONDS)
            present += gap;
        tracker_flush(&t, present, now);
    }
    if (wfd >= 0)
        close(wfd);
    tracker_close(&t);
    unlink(PIDFILE);
    return 0;
}
