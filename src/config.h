#ifndef MYLIB_CONFIG_H
#define MYLIB_CONFIG_H

/* Centralized filesystem paths for PocketBook Era */
#define MYLIB_APP_PATH        "/mnt/ext1/applications/MyLib.app"
#define MYLIB_CONFIG_PATH     "/mnt/ext1/applications/config/pbdbfixer.json"
#define MYLIB_STORAGE_ROOT    "/mnt/ext1"

#define MYLIB_EXPLORER_DB     "/mnt/ext1/system/explorer-3/explorer-3.db"
#define MYLIB_STATS_DIR       "/mnt/ext1/system/pbreadstats"
#define MYLIB_STATS_DB        MYLIB_STATS_DIR "/readstat.db"
#define MYLIB_COVER_HASH_DIR  "/mnt/ext1/system/cover_chache/hashed"
#define MYLIB_TRACKER_PIDFILE "/tmp/mylib-tracker.pid"

#endif /* MYLIB_CONFIG_H */
