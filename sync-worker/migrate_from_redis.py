#!/usr/bin/env python3
"""
One-shot migration: Upstash Redis -> Cloudflare D1 Sync Worker.
Reads credentials from environment variables (never hardcoded):
  UPSTASH_REDIS_URL, UPSTASH_REDIS_TOKEN, MYLIB_SYNC_URL, MYLIB_SYNC_TOKEN
"""
import json
import os
import sys
import urllib.request

REDIS_URL = os.environ.get("UPSTASH_REDIS_URL", "").rstrip("/")
REDIS_TOKEN = os.environ.get("UPSTASH_REDIS_TOKEN", "")
SYNC_URL = os.environ.get("MYLIB_SYNC_URL", "").rstrip("/")
SYNC_TOKEN = os.environ.get("MYLIB_SYNC_TOKEN", "")


def require_env():
    missing = [
        k for k, v in [
            ("UPSTASH_REDIS_URL", REDIS_URL),
            ("UPSTASH_REDIS_TOKEN", REDIS_TOKEN),
            ("MYLIB_SYNC_URL", SYNC_URL),
            ("MYLIB_SYNC_TOKEN", SYNC_TOKEN),
        ] if not v
    ]
    if missing:
        print("Missing environment variables:", ", ".join(missing))
        sys.exit(1)


def redis_cmd(cmd):
    req = urllib.request.Request(
        REDIS_URL,
        data=json.dumps(cmd).encode("utf-8"),
        headers={"Authorization": f"Bearer {REDIS_TOKEN}", "Content-Type": "application/json"},
        method="POST",
    )
    with urllib.request.urlopen(req, timeout=180) as r:
        return json.loads(r.read().decode("utf-8")).get("result")


def worker_post(path, payload):
    req = urllib.request.Request(
        f"{SYNC_URL}{path}",
        data=json.dumps(payload).encode("utf-8"),
        headers={
            "Authorization": f"Bearer {SYNC_TOKEN}",
            "Content-Type": "application/json",
            "User-Agent": "MyLibSync/1.0",
        },
        method="POST",
    )
    with urllib.request.urlopen(req, timeout=60) as r:
        return json.loads(r.read().decode("utf-8"))


def chunked(seq, size=100):
    for i in range(0, len(seq), size):
        yield seq[i:i + size]


def main():
    require_env()

    # 1. Migrate books catalog
    print("Fetching Redis HGETALL books (may take ~1-2 min)...")
    raw_books = redis_cmd(["HGETALL", "books"]) or []
    books = []
    skipped_no_hash = 0
    for i in range(0, len(raw_books), 2):
        raw_key = str(raw_books[i] or "").strip()
        try:
            obj = json.loads(raw_books[i + 1])
        except Exception:
            continue
        fh = (
            obj.get("pocketbookFastHash")
            or obj.get("pb_fast_hash")
            or obj.get("fast_hash")
            or ""
        ).strip().lower()
        if len(fh) != 32:
            skipped_no_hash += 1
            continue
        meta = obj.get("metadata") if isinstance(obj.get("metadata"), dict) else obj
        fname = obj.get("filename") or raw_key
        ext = (meta.get("format") or meta.get("ext") or "").strip().lower()
        if not ext and "." in fname:
            ext = fname.rsplit(".", 1)[-1].strip().lower()
        raw_brand = meta.get("brandId") if meta.get("brandId") is not None else obj.get("brand_id")
        try:
            brand_id = int(raw_brand) if raw_brand not in (None, "") else None
        except Exception:
            brand_id = None
        books.append({
            "fast_hash": fh,
            "title": meta.get("title") or obj.get("title") or "",
            "author": meta.get("authors") or meta.get("author") or obj.get("author") or "",
            "series": meta.get("series") or meta.get("seriesName") or obj.get("series") or "",
            "numinseries": (
                meta.get("seriesNumber")
                if meta.get("seriesNumber") is not None
                else meta.get("seriesnumber")
                if meta.get("seriesnumber") is not None
                else meta.get("numinseries")
                if meta.get("numinseries") is not None
                else meta.get("volumeNumber")
            ),
            "genre": meta.get("category") or meta.get("genre") or obj.get("genre") or "",
            "description": meta.get("description") or obj.get("description") or "",
            "cover_image": meta.get("cover_image") or obj.get("cover_image") or "",
            "drive_file_id": obj.get("driveFileId") or obj.get("drive_file_id") or "",
            "ext": ext,
            "filename": fname,
            "glib_book_id": str(obj.get("bookId") or meta.get("id") or raw_key or "").strip(),
            "language": str(meta.get("language") or obj.get("language") or "").strip(),
            "publish_date": str(meta.get("publishDate") or obj.get("publish_date") or "").strip(),
            "publisher": str(meta.get("publisher") or obj.get("publisher") or "").strip(),
            "brand_id": brand_id,
            "edition_code": str(meta.get("editionCode") or obj.get("edition_code") or "").strip(),
            "category_slug": str(meta.get("categorySlug") or obj.get("category_slug") or "").strip(),
            "added_at": str(obj.get("addedAt") or obj.get("added_at") or "").strip(),
            "is_deleted": 0,
        })
    print(f"Uploading {len(books)} books (skipped without fast_hash: {skipped_no_hash})...")
    for batch in chunked(books, 100):
        res = worker_post("/admin/books", {"items": batch})
        print("  /admin/books ->", res)

    # 1b. Migrate glib accounts
    print("Fetching Redis HGETALL accounts...")
    raw_accounts = redis_cmd(["HGETALL", "accounts"]) or []
    acc_ok = 0
    acc_skip = 0
    for i in range(0, len(raw_accounts), 2):
        raw_email = str(raw_accounts[i] or "").strip()
        try:
            acc = json.loads(raw_accounts[i + 1]) if isinstance(raw_accounts[i + 1], str) else raw_accounts[i + 1]
        except Exception:
            acc_skip += 1
            continue
        if not isinstance(acc, dict):
            acc_skip += 1
            continue
        email = str(acc.get("email") or raw_email).strip()
        password = str(acc.get("password") or "")
        device_id = str(acc.get("device_id") or "").strip()
        kindle_email = str(acc.get("kindle_email") or "").strip()
        if not email or not password or not device_id:
            acc_skip += 1
            continue
        res = worker_post("/accounts", {
            "email": email,
            "password": password,
            "device_id": device_id,
            "kindle_email": kindle_email,
        })
        print(f"  /accounts ({email}) ->", res)
        acc_ok += 1
    print(f"Uploaded {acc_ok} accounts (skipped: {acc_skip}).")

    if "--glib-only" in sys.argv[1:]:
        print("GLIB-ONLY MIGRATION COMPLETE (skipped explorer_state & readstat).")
        return

    # 2. Migrate explorer state (pos, fav, col, fin)
    raw_state = redis_cmd(["GET", "mylib:explorer:state"])
    st = json.loads(raw_state) if raw_state else {}
    by_fh = {}
    for p in st.get("pos", []):
        fh = (p.get("fh") or "").strip().lower()
        if len(fh) == 32:
            row = by_fh.setdefault(fh, {"fast_hash": fh})
            row["position"] = p.get("position") or ""
            row["position_ts"] = int(p.get("ts") or 0)
    for f in st.get("fav", []):
        fh = (f.get("fh") or "").strip().lower()
        if len(fh) == 32:
            row = by_fh.setdefault(fh, {"fast_hash": fh})
            row["favorite"] = 1 if f.get("v") else 0
            row["favorite_ts"] = int(f.get("ts") or 0)
    for fn in st.get("fin", []):
        fh = (fn.get("fh") or "").strip().lower()
        if len(fh) == 32:
            row = by_fh.setdefault(fh, {"fast_hash": fh})
            row["first_finished_ts"] = int(fn.get("ts") or 0)
    cols = []
    for c in st.get("col", []):
        fh = (c.get("fh") or "").strip().lower()
        if len(fh) == 32 and c.get("name"):
            cols.append({
                "fast_hash": fh,
                "name": c["name"],
                "is_deleted": 1 if c.get("del") else 0,
                "ts": int(c.get("ts") or 0),
            })
    state_list = list(by_fh.values())
    print(f"Uploading {len(state_list)} explorer_state rows & {len(cols)} collections...")
    for batch in chunked(state_list, 100):
        print("  /sync/state ->", worker_post("/sync/state", {"state": batch}))
    for batch in chunked(cols, 100):
        print("  /sync/state (col) ->", worker_post("/sync/state", {"collections": batch}))

    # 3. Migrate readstat
    raw_sess = redis_cmd(["GET", "mylib:readstat:sessions"])
    raw_rbooks = redis_cmd(["GET", "mylib:readstat:books"])
    raw_ret = redis_cmd(["GET", "mylib:readstat:retired"])
    sessions = json.loads(raw_sess) if raw_sess else []
    rbooks = json.loads(raw_rbooks) if raw_rbooks else []
    retired = json.loads(raw_ret) if raw_ret else []
    print(f"Uploading {len(sessions)} sessions, {len(rbooks)} readstat_books, {len(retired)} retired...")
    for batch in chunked(sessions, 100):
        print("  /sync/readstat (sessions) ->", worker_post("/sync/readstat", {"sessions": batch}))
    for batch in chunked(rbooks, 100):
        print("  /sync/readstat (books) ->", worker_post("/sync/readstat", {"books": batch}))
    for batch in chunked(retired, 100):
        print("  /sync/readstat (retired) ->", worker_post("/sync/readstat", {"retired": batch}))

    print("MIGRATION COMPLETE.")


if __name__ == "__main__":
    main()
