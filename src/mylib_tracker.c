#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define EXPLORER_DB "/mnt/ext1/system/explorer-3/explorer-3.db"
#define STATS_DIR   "/mnt/ext1/system/pbreadstats"
#define STATS_DB    "/mnt/ext1/system/pbreadstats/readstat.db"
#define PID_FILE    "/tmp/mylib-tracker.pid"

#define POLL_SEC    10
#define IDLE_LIMIT  180

static volatile sig_atomic_t g_running = 1;

static void on_sig(int sig) {
    (void)sig;
    g_running = 0;
}

static int ensure_single_instance(void) {
    FILE *f = fopen(PID_FILE, "r");
    if (f) {
        int pid = 0;
        if (fscanf(f, "%d", &pid) == 1 && pid > 1 && kill(pid, 0) == 0) {
            fclose(f);
            return 0; /* Already running */
        }
        fclose(f);
    }
    f = fopen(PID_FILE, "w");
    if (!f) return 1;
    fprintf(f, "%d\n", (int)getpid());
    fclose(f);
    return 1;
}

static void today_str(char out[16]) {
    time_t now = time(NULL);
    struct tm *t = localtime(&now);
    if (t) {
        strftime(out, 16, "%Y-%m-%d", t);
    } else {
        strcpy(out, "1970-01-01");
    }
}

static int init_stats_db(sqlite3 **out_db) {
    mkdir(STATS_DIR, 0755);
    sqlite3 *db = NULL;
    if (sqlite3_open(STATS_DB, &db) != SQLITE_OK) {
        if (db) sqlite3_close(db);
        return -1;
    }
    const char *ddl =
        "CREATE TABLE IF NOT EXISTS sessions ("
        "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  book_id INTEGER NOT NULL,"
        "  date TEXT NOT NULL,"
        "  start_time INTEGER NOT NULL,"
        "  end_time INTEGER NOT NULL,"
        "  active_seconds INTEGER NOT NULL DEFAULT 0,"
        "  pages_start INTEGER NOT NULL DEFAULT 0,"
        "  pages_end INTEGER NOT NULL DEFAULT 0,"
        "  recovered INTEGER NOT NULL DEFAULT 0"
        ");"
        "CREATE INDEX IF NOT EXISTS idx_sessions_book ON sessions(book_id);"
        "CREATE INDEX IF NOT EXISTS idx_sessions_date ON sessions(date);"
        "CREATE TABLE IF NOT EXISTS page_reads ("
        "  book_id INTEGER NOT NULL,"
        "  page INTEGER NOT NULL,"
        "  seconds INTEGER NOT NULL DEFAULT 0,"
        "  PRIMARY KEY (book_id, page)"
        ");";
    char *err = NULL;
    if (sqlite3_exec(db, ddl, NULL, NULL, &err) != SQLITE_OK) {
        if (err) sqlite3_free(err);
        sqlite3_close(db);
        return -1;
    }
    *out_db = db;
    return 0;
}

static int get_latest_book_state(long long *out_id, int *out_cpage, long long *out_time) {
    sqlite3 *db = NULL;
    if (sqlite3_open_v2(EXPLORER_DB, &db, SQLITE_OPEN_READONLY, NULL) != SQLITE_OK) {
        if (db) sqlite3_close(db);
        return 0;
    }
    const char *sql =
        "SELECT bookid, IFNULL(cpage,0), IFNULL(opentime,0) "
        "FROM books_settings WHERE opentime > 0 "
        "ORDER BY opentime DESC LIMIT 1;";
    sqlite3_stmt *stmt = NULL;
    int found = 0;
    if (sqlite3_prepare_v2(db, sql, -1, &stmt, NULL) == SQLITE_OK) {
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            *out_id    = sqlite3_column_int64(stmt, 0);
            *out_cpage = sqlite3_column_int(stmt, 1);
            *out_time  = sqlite3_column_int64(stmt, 2);
            found = 1;
        }
        sqlite3_finalize(stmt);
    }
    sqlite3_close(db);
    return found;
}

static void record_page_read(sqlite3 *sdb, long long book_id, int page, long long delta_sec) {
    if (book_id <= 0 || page < 0 || delta_sec <= 0) return;
    const char *sql =
        "INSERT INTO page_reads(book_id, page, seconds) VALUES(?, ?, ?) "
        "ON CONFLICT(book_id, page) DO UPDATE SET seconds = seconds + excluded.seconds;";
    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(sdb, sql, -1, &stmt, NULL) == SQLITE_OK) {
        sqlite3_bind_int64(stmt, 1, book_id);
        sqlite3_bind_int(stmt, 2, page);
        sqlite3_bind_int64(stmt, 3, delta_sec);
        sqlite3_step(stmt);
        sqlite3_finalize(stmt);
    }
}

static long long upsert_session(sqlite3 *sdb, long long sess_id,
                                long long book_id, int p_start, int p_end,
                                long long started_at, long long now_t,
                                long long active_sec) {
    char dstr[16];
    today_str(dstr);
    sqlite3_stmt *stmt = NULL;

    if (sess_id <= 0) {
        const char *ins =
            "INSERT INTO sessions(book_id,date,start_time,end_time,active_seconds,pages_start,pages_end,recovered) "
            "VALUES(?,?,?,?,?,?,?,0);";
        if (sqlite3_prepare_v2(sdb, ins, -1, &stmt, NULL) == SQLITE_OK) {
            sqlite3_bind_int64(stmt, 1, book_id);
            sqlite3_bind_text(stmt, 2, dstr, -1, SQLITE_TRANSIENT);
            sqlite3_bind_int64(stmt, 3, started_at);
            sqlite3_bind_int64(stmt, 4, now_t);
            sqlite3_bind_int64(stmt, 5, active_sec);
            sqlite3_bind_int(stmt, 6, p_start);
            sqlite3_bind_int(stmt, 7, p_end);
            if (sqlite3_step(stmt) == SQLITE_DONE) {
                sess_id = sqlite3_last_insert_rowid(sdb);
            }
            sqlite3_finalize(stmt);
        }
    } else {
        const char *upd =
            "UPDATE sessions SET end_time=?, active_seconds=?, pages_end=? WHERE id=?;";
        if (sqlite3_prepare_v2(sdb, upd, -1, &stmt, NULL) == SQLITE_OK) {
            sqlite3_bind_int64(stmt, 1, now_t);
            sqlite3_bind_int64(stmt, 2, active_sec);
            sqlite3_bind_int(stmt, 3, p_end);
            sqlite3_bind_int64(stmt, 4, sess_id);
            sqlite3_step(stmt);
            sqlite3_finalize(stmt);
        }
    }
    return sess_id;
}

int mylib_tracker_run(void) {
    signal(SIGTERM, on_sig);
    signal(SIGINT, on_sig);

    if (!ensure_single_instance()) return 0;

    sqlite3 *sdb = NULL;
    if (init_stats_db(&sdb) != 0) {
        unlink(PID_FILE);
        return 1;
    }

    long long last_book_id = -1;
    int last_cpage = 0;
    long long last_db_time = 0;

    long long cur_sess_id = -1;
    long long cur_sess_start = 0;
    long long cur_active_sec = 0;
    int cur_p_start = 0;
    long long last_activity = 0;

    /* Seed initial state without logging a fake session */
    get_latest_book_state(&last_book_id, &last_cpage, &last_db_time);

    while (g_running) {
        sleep(POLL_SEC);
        if (!g_running) break;

        long long bid = -1, btime = 0;
        int cpage = 0;
        if (!get_latest_book_state(&bid, &cpage, &btime)) continue;

        time_t now_t = time(NULL);
        int changed = (bid != last_book_id || cpage != last_cpage || btime != last_db_time);

        if (changed) {
            if (cur_sess_id > 0 && bid == last_book_id && (now_t - last_activity) <= IDLE_LIMIT) {
                long long delta = (long long)(now_t - last_activity);
                if (delta < POLL_SEC) delta = POLL_SEC;
                if (delta > IDLE_LIMIT) delta = POLL_SEC;
                cur_active_sec += delta;
                record_page_read(sdb, bid, last_cpage, delta);
                cur_sess_id = upsert_session(sdb, cur_sess_id, bid, cur_p_start, cpage,
                                             cur_sess_start, now_t, cur_active_sec);
            } else {
                cur_sess_start = now_t;
                cur_active_sec = POLL_SEC;
                cur_p_start = (bid == last_book_id) ? last_cpage : cpage;
                cur_sess_id = upsert_session(sdb, -1, bid, cur_p_start, cpage,
                                             cur_sess_start, now_t, cur_active_sec);
            }
            last_book_id = bid;
            last_cpage   = cpage;
            last_db_time = btime;
            last_activity = now_t;
        } else if (cur_sess_id > 0 && (now_t - last_activity) > IDLE_LIMIT) {
            /* Session timed out cleanly */
            cur_sess_id = -1;
            cur_active_sec = 0;
        }
    }

    sqlite3_close(sdb);
    unlink(PID_FILE);
    return 0;
}
