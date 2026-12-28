#ifndef MYLIB_CONFIG_H
#define MYLIB_CONFIG_H

/* Centralized filesystem paths for PocketBook Era */
#define MYLIB_APP_PATH          "/mnt/ext1/applications/MyLib.app"
#define MYLIB_APP_NEW_PATH      "/mnt/ext1/applications/MyLib.app.new"
#define MYLIB_APP_BAK_PATH      "/mnt/ext1/applications/MyLib.app.bak"
#define MYLIB_CONFIG_PATH       "/mnt/ext1/applications/config/pbdbfixer.json"
#define MYLIB_UPDATE_CACHE_PATH "/mnt/ext1/applications/config/mylib_update_cache.json"
#define MYLIB_STORAGE_ROOT      "/mnt/ext1"

#define MYLIB_UPDATE_MANIFEST_URL "https://github.com/laravelwebdev/MyLib/releases/latest/download/version.json"

#ifndef MYLIB_VERSION
#define MYLIB_VERSION   "v0.0.0-dev"
#endif

#ifndef MYLIB_BUILD_NUM
#define MYLIB_BUILD_NUM 0
#endif

#ifndef MYLIB_GIT_SHA
#define MYLIB_GIT_SHA   "local"
#endif

#define MYLIB_EXPLORER_DB     "/mnt/ext1/system/explorer-3/explorer-3.db"
#define MYLIB_STATS_DIR       "/mnt/ext1/system/pbreadstats"
#define MYLIB_STATS_DB        MYLIB_STATS_DIR "/readstat.db"
#define MYLIB_COVER_HASH_DIR  "/mnt/ext1/system/cover_chache/hashed"
#define MYLIB_TRACKER_PIDFILE "/tmp/mylib-tracker.pid"

#endif /* MYLIB_CONFIG_H */
