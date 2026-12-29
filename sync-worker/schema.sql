CREATE TABLE IF NOT EXISTS books (
  fast_hash     TEXT PRIMARY KEY,
  title         TEXT NOT NULL DEFAULT '',
  author        TEXT NOT NULL DEFAULT '',
  series        TEXT NOT NULL DEFAULT '',
  numinseries   REAL,
  genre         TEXT NOT NULL DEFAULT '',
  description   TEXT NOT NULL DEFAULT '',
  cover_image   TEXT NOT NULL DEFAULT '',
  drive_file_id TEXT NOT NULL DEFAULT '',
  ext           TEXT NOT NULL DEFAULT '',
  filename      TEXT NOT NULL DEFAULT '',
  glib_book_id  TEXT NOT NULL DEFAULT '',
  language      TEXT NOT NULL DEFAULT '',
  publish_date  TEXT NOT NULL DEFAULT '',
  publisher     TEXT NOT NULL DEFAULT '',
  brand_id      INTEGER,
  edition_code  TEXT NOT NULL DEFAULT '',
  category_slug TEXT NOT NULL DEFAULT '',
  added_at      TEXT NOT NULL DEFAULT '',
  is_deleted    INTEGER NOT NULL DEFAULT 0,
  updated_at    INTEGER NOT NULL
);
CREATE INDEX IF NOT EXISTS idx_books_updated ON books(updated_at);
CREATE INDEX IF NOT EXISTS idx_books_glib_id ON books(glib_book_id);

CREATE TABLE IF NOT EXISTS accounts (
  email        TEXT PRIMARY KEY,
  password     TEXT NOT NULL,
  device_id    TEXT NOT NULL,
  kindle_email TEXT NOT NULL DEFAULT '',
  updated_at   INTEGER NOT NULL
);

CREATE TABLE IF NOT EXISTS explorer_state (
  fast_hash         TEXT PRIMARY KEY,
  position          TEXT NOT NULL DEFAULT '',
  position_ts       INTEGER NOT NULL DEFAULT 0,
  favorite          INTEGER NOT NULL DEFAULT 0,
  favorite_ts       INTEGER NOT NULL DEFAULT 0,
  first_finished_ts INTEGER NOT NULL DEFAULT 0,
  updated_at        INTEGER NOT NULL
);
CREATE INDEX IF NOT EXISTS idx_state_updated ON explorer_state(updated_at);

CREATE TABLE IF NOT EXISTS collections (
  fast_hash  TEXT NOT NULL,
  name       TEXT NOT NULL,
  is_deleted INTEGER NOT NULL DEFAULT 0,
  ts         INTEGER NOT NULL DEFAULT 0,
  updated_at INTEGER NOT NULL,
  PRIMARY KEY (fast_hash, name)
);
CREATE INDEX IF NOT EXISTS idx_col_updated ON collections(updated_at);

CREATE TABLE IF NOT EXISTS readstat_sessions (
  fast_hash      TEXT NOT NULL,
  start_time     INTEGER NOT NULL,
  end_time       INTEGER NOT NULL DEFAULT 0,
  active_seconds INTEGER NOT NULL DEFAULT 0,
  pages_start    INTEGER,
  pages_end      INTEGER,
  recovered      INTEGER NOT NULL DEFAULT 0,
  sleep_end      INTEGER NOT NULL DEFAULT 0,
  pages_read     INTEGER NOT NULL DEFAULT 0,
  updated_at     INTEGER NOT NULL,
  PRIMARY KEY (fast_hash, start_time)
);
CREATE INDEX IF NOT EXISTS idx_rs_sess_updated ON readstat_sessions(updated_at);

CREATE TABLE IF NOT EXISTS readstat_books (
  fast_hash    TEXT PRIMARY KEY,
  title        TEXT NOT NULL DEFAULT '',
  author       TEXT NOT NULL DEFAULT '',
  cover        TEXT NOT NULL DEFAULT '',
  cpage        INTEGER,
  npage        INTEGER,
  completed    INTEGER NOT NULL DEFAULT 0,
  completed_ts INTEGER NOT NULL DEFAULT 0,
  last_seen    INTEGER NOT NULL DEFAULT 0,
  updated_at   INTEGER NOT NULL
);
CREATE INDEX IF NOT EXISTS idx_rs_books_updated ON readstat_books(updated_at);

CREATE TABLE IF NOT EXISTS retired_hashes (
  old_hash   TEXT PRIMARY KEY,
  new_hash   TEXT NOT NULL,
  ts         INTEGER NOT NULL DEFAULT 0,
  updated_at INTEGER NOT NULL
);
CREATE INDEX IF NOT EXISTS idx_retired_updated ON retired_hashes(updated_at);
