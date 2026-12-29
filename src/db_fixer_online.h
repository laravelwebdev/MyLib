#ifndef DB_FIXER_ONLINE_H
#define DB_FIXER_ONLINE_H

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*bs_db_fix_progress_cb)(int pct, const char *step);

#define BS_SYNC_FLAG_BOOKS    (1 << 0)
#define BS_SYNC_FLAG_CLEANUP  (1 << 1)
#define BS_SYNC_FLAG_STATE    (1 << 2)
#define BS_SYNC_FLAG_COVERS   (1 << 3)

typedef struct {
    int ok;
    int used_cloud;
    int books_updated;
    int books_skipped;
    int ghost_books_cleaned;
    int genres_synced;
    int books_synced;
    int system_folders_cleaned;
    int progress_fixed;
    int covers_downloaded;
    char message[256];
} bs_db_fix_result;

int bs_ensure_first_finished(const char *explorer_path);

void bs_db_fix_set_cancel_flag(volatile int *flag);

int bs_db_fix_run_with_flags(const char *explorer_path, const char *config_path,
                             const char *storage_root, int flags,
                             bs_db_fix_progress_cb cb, bs_db_fix_result *out);

int bs_download_cover_from_cloud(const char *config_path,
                                 const char *fast_hash,
                                 const char *title,
                                 const char *out_path,
                                 char *msg_out, int msg_sz);

int bs_download_book_from_gdrive(const char *config_path,
                                 const char *fast_hash,
                                 const char *title,
                                 const char *out_path,
                                 bs_db_fix_progress_cb cb,
                                 char *msg_out, int msg_sz);

int bs_apply_book_file_update(const char *explorer_path,
                              long long book_id,
                              const char *old_hash,
                              const char *new_hash);

int bs_register_local_book_file(const char *explorer_path,
                                long long book_id,
                                const char *fast_hash,
                                const char *full_path);

#ifdef __cplusplus
}
#endif

#endif
