# MyLib Sync Worker (Cloudflare Workers + D1)

Incremental (delta) sync backend for MyLib (PocketBook + Android).

## Deploy Steps

```powershell
cd sync-worker
npm install -g wrangler
wrangler login

# 1. Apply schema to D1
wrangler d1 execute mylib-db --remote --file=schema.sql

# 2. Set secret bearer token (use the same token in PocketBook & Android)
wrangler secret put SYNC_TOKEN

# 3. Deploy worker
wrangler deploy
```

## One-Shot Migration from Upstash Redis

```powershell
$env:UPSTASH_REDIS_URL   = "https://..."
$env:UPSTASH_REDIS_TOKEN = "..."
$env:MYLIB_SYNC_URL      = "https://mylib-sync.<subdomain>.workers.dev"
$env:MYLIB_SYNC_TOKEN    = "<your-sync-token>"
python migrate_from_redis.py
```

## Endpoints (all except `/health` require `Authorization: Bearer <SYNC_TOKEN>`)

- `GET  /health`
- `GET  /sync/books?since=0&limit=200`
- `GET  /sync/covers?since=0&limit=500`
- `POST /admin/books` (upsert single or `{ "items": [...] }`)
- `PATCH /admin/books/:fast_hash`
- `DELETE /admin/books/:fast_hash` (soft-delete)
- `GET  /sync/state?since_state=0&since_col=0&limit=200`
- `POST /sync/state` (`{ "state": [...], "collections": [...] }`)
- `GET  /sync/readstat?since_sessions=0&since_books=0&since_retired=0&limit=200`
- `POST /sync/readstat` (`{ "sessions": [...], "books": [...], "retired": [...] }`)
