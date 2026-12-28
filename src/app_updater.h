#ifndef MYLIB_APP_UPDATER_H
#define MYLIB_APP_UPDATER_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MYLIB_UPDATE_MAX_CHANGELOG 5

typedef struct {
    int valid;
    char version[32];
    int build;
    char sha[32];
    char date[32];
    long long size;
    char sha256[65];
    char download_url[512];
    int changelog_count;
    char changelog[MYLIB_UPDATE_MAX_CHANGELOG][160];
    char checked_at[64];
} mylib_update_info;

/* phase: 0=downloading, 1=verifying sha256, 2=backing up & installing */
typedef void (*mylib_update_progress_cb)(int phase, int pct, long long dlnow, long long dltotal, void *userdata);

int mylib_compare_semver(const char *a, const char *b);
int mylib_update_is_newer(const mylib_update_info *remote);

int mylib_update_load_cache(mylib_update_info *out);
int mylib_update_save_cache(const mylib_update_info *info);
void mylib_update_clear_cache(void);

int mylib_update_check(const char *manifest_url,
                       mylib_update_info *out,
                       volatile int *cancel_flag,
                       char *err,
                       size_t err_sz);

int mylib_update_download_and_install(const mylib_update_info *info,
                                      mylib_update_progress_cb progress_cb,
                                      void *userdata,
                                      volatile int *cancel_flag,
                                      char *err,
                                      size_t err_sz);

int mylib_update_file_sha256(const char *path, char out_hex[65], long long *out_size);
int mylib_update_restart_app(void);

#ifdef __cplusplus
}
#endif

#endif /* MYLIB_APP_UPDATER_H */
