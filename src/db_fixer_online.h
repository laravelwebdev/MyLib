#ifndef DB_FIXER_ONLINE_H
#define DB_FIXER_ONLINE_H

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*bs_db_fix_progress_cb)(int pct, const char *step);

typedef struct {
    int ok;
    int used_redis;
    int books_updated;
    int books_skipped;
    int ghost_books_cleaned;
    int genres_synced;
    int books_synced;
    int system_folders_cleaned;
    char message[192];
} bs_db_fix_result;

int bs_db_fix_run_online(const char *explorer_path, const char *config_path,
                         const char *storage_root, bs_db_fix_progress_cb cb,
                         bs_db_fix_result *out);

#ifdef __cplusplus
}
#endif

#endif
