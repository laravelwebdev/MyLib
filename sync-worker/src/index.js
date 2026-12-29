/**
 * MyLib Incremental Sync Worker (Cloudflare Workers + D1 SQLite)
 *
 * Auth: Authorization: Bearer <env.SYNC_TOKEN>
 * Cursor: strictly monotonic server timestamp (ms) per table so `updated_at > since`
 *         never skips rows even when multiple rows are written in the same millisecond.
 */

const CORS_HEADERS = {
  "Access-Control-Allow-Origin": "*",
  "Access-Control-Allow-Methods": "GET, POST, PATCH, DELETE, OPTIONS",
  "Access-Control-Allow-Headers": "Authorization, Content-Type",
};

const MAX_BODY_BYTES = 4 * 1024 * 1024;
const BATCH_CHUNK = 50;

class HttpError extends Error {
  constructor(status, message) {
    super(message);
    this.status = status;
  }
}

function json(data, status = 200) {
  return new Response(JSON.stringify(data), {
    status,
    headers: {
      "Content-Type": "application/json; charset=utf-8",
      ...CORS_HEADERS,
    },
  });
}

async function readJsonBody(request) {
  const cl = Number(request.headers.get("Content-Length") || 0);
  if (Number.isFinite(cl) && cl > MAX_BODY_BYTES) {
    throw new HttpError(413, "payload too large");
  }
  const text = await request.text();
  if (text.length > MAX_BODY_BYTES) {
    throw new HttpError(413, "payload too large");
  }
  try {
    return JSON.parse(text);
  } catch {
    throw new HttpError(400, "invalid json");
  }
}

function normHash(v) {
  return typeof v === "string" ? v.trim().toLowerCase() : "";
}

function isValidHash(h) {
  return /^[0-9a-f]{32}$/.test(h);
}

async function loadRetiredMap(db) {
  const { results } = await db
    .prepare("SELECT old_hash, new_hash FROM retired_hashes")
    .all();
  const map = new Map();
  for (const r of results || []) {
    const o = normHash(r.old_hash);
    const n = normHash(r.new_hash);
    if (isValidHash(o) && isValidHash(n) && o !== n) {
      map.set(o, n);
    }
  }
  return map;
}

function resolveHash(map, fh) {
  let cur = fh;
  const seen = new Set([cur]);
  while (map.has(cur)) {
    const next = map.get(cur);
    if (!next || seen.has(next)) break;
    seen.add(next);
    cur = next;
  }
  return cur;
}

function asStr(v, fallback = "") {
  return typeof v === "string" ? v : (typeof v === "number" || typeof v === "boolean") ? String(v) : fallback;
}

function asNonNegInt(v, fallback = 0) {
  if (v === null || v === undefined || v === "") return fallback;
  const n = Number(v);
  return Number.isFinite(n) && n >= 0 ? Math.trunc(n) : fallback;
}

function asOptInt(v) {
  if (v === null || v === undefined || v === "") return null;
  const n = Number(v);
  return Number.isFinite(n) ? Math.trunc(n) : null;
}

function clampLimit(val, def = 200, max = 500) {
  const n = Number.parseInt(val, 10);
  if (!Number.isFinite(n) || n <= 0) return def;
  return Math.min(n, max);
}

function parseSince(val) {
  const n = Number.parseInt(val, 10);
  return Number.isFinite(n) && n >= 0 ? n : 0;
}

function authorized(request, env) {
  const expected = env.SYNC_TOKEN || "";
  if (!expected) return false;
  const auth = request.headers.get("Authorization") || "";
  const prefix = "Bearer ";
  if (!auth.startsWith(prefix)) return false;
  const provided = auth.slice(prefix.length);
  if (provided.length !== expected.length) return false;
  let diff = 0;
  for (let i = 0; i < expected.length; i++) {
    diff |= provided.charCodeAt(i) ^ expected.charCodeAt(i);
  }
  return diff === 0;
}

async function pullDelta(db, table, since, limit, whereExtra = "", cols = "*") {
  const extra = whereExtra ? ` AND (${whereExtra})` : "";
  const { results } = await db
    .prepare(
      `SELECT ${cols} FROM ${table} WHERE updated_at > ?1${extra} ORDER BY updated_at ASC LIMIT ?2`
    )
    .bind(since, limit + 1)
    .all();
  const rows = results || [];
  const hasMore = rows.length > limit;
  const items = hasMore ? rows.slice(0, limit) : rows;
  const cursor = items.length > 0 ? Number(items[items.length - 1].updated_at) : since;
  return { items, cursor, has_more: hasMore };
}

async function pushBatchStmt(db, stmts, stmt) {
  stmts.push(stmt);
  if (stmts.length >= BATCH_CHUNK) {
    await db.batch(stmts.splice(0, stmts.length));
  }
}

async function flushBatch(db, stmts) {
  if (stmts.length > 0) {
    await db.batch(stmts.splice(0, stmts.length));
  }
}

async function getMaxUpdated(db, table) {
  const row = await db
    .prepare(`SELECT IFNULL(MAX(updated_at), 0) AS mx FROM ${table}`)
    .first();
  return Number(row?.mx || 0);
}

/* ── /sync/books & /admin/books ──────────────────────────────────────────── */

function hasOwn(obj, key) {
  return Boolean(obj) && Object.prototype.hasOwnProperty.call(obj, key);
}

async function resolveAdminBookRow(db, rawKey) {
  const key = String(rawKey || "").trim();
  if (!key) return null;
  if (isValidHash(normHash(key))) {
    const byHash = await db
      .prepare("SELECT * FROM books WHERE fast_hash = ?1 LIMIT 1")
      .bind(normHash(key))
      .first();
    if (byHash) return byHash;
  }
  return await db
    .prepare("SELECT * FROM books WHERE glib_book_id = ?1 LIMIT 1")
    .bind(key)
    .first();
}

async function handleUpsertBooks(request, db) {
  const body = await readJsonBody(request);
  const list = Array.isArray(body) ? body : Array.isArray(body?.items) ? body.items : [body];
  const now = Date.now();
  const stmts = [];
  let accepted = 0;

  for (const b of list) {
    const fh = normHash(b?.fast_hash || b?.pb_fast_hash);
    if (!isValidHash(fh)) continue;
    const prevFh = normHash(b?.prev_fast_hash);
    const gid = hasOwn(b, "glib_book_id") ? asStr(b.glib_book_id).trim() : null;

    if (prevFh && prevFh !== fh && isValidHash(prevFh)) {
      await flushBatch(db, stmts);
      const existingNew = await db
        .prepare("SELECT fast_hash FROM books WHERE fast_hash = ?1 LIMIT 1")
        .bind(fh)
        .first();
      if (!existingNew) {
        await db
          .prepare(
            "UPDATE books SET fast_hash = ?2, updated_at = MAX(?3, (SELECT IFNULL(MAX(updated_at), 0) + 1 FROM books)) WHERE fast_hash = ?1"
          )
          .bind(prevFh, fh, now)
          .run();
      }
    } else if (gid) {
      const existingByGid = await db
        .prepare("SELECT fast_hash FROM books WHERE glib_book_id = ?1 AND fast_hash != ?2 LIMIT 1")
        .bind(gid, fh)
        .first();
      if (existingByGid) {
        await flushBatch(db, stmts);
        const existingNew = await db
          .prepare("SELECT fast_hash FROM books WHERE fast_hash = ?1 LIMIT 1")
          .bind(fh)
          .first();
        if (!existingNew) {
          await db
            .prepare(
              "UPDATE books SET fast_hash = ?2, updated_at = MAX(?3, (SELECT IFNULL(MAX(updated_at), 0) + 1 FROM books)) WHERE fast_hash = ?1"
            )
            .bind(existingByGid.fast_hash, fh, now)
            .run();
        }
      }
    }

    const numVal =
      b.numinseries === null || b.numinseries === undefined || b.numinseries === ""
        ? null
        : Number(b.numinseries);
    const hasDel = hasOwn(b, "is_deleted");
    const delVal = hasDel ? (b.is_deleted ? 1 : 0) : null;
    const langVal = hasOwn(b, "language") ? asStr(b.language) : null;
    const pubDateVal = hasOwn(b, "publish_date") ? asStr(b.publish_date) : null;
    const publisherVal = hasOwn(b, "publisher") ? asStr(b.publisher) : null;
    const brandIdVal = hasOwn(b, "brand_id") ? asOptInt(b.brand_id) : undefined;
    const hasBrandId = brandIdVal !== undefined ? 1 : 0;
    const editionVal = hasOwn(b, "edition_code") ? asStr(b.edition_code) : null;
    const catSlugVal = hasOwn(b, "category_slug") ? asStr(b.category_slug) : null;
    const addedAtVal = hasOwn(b, "added_at") ? asStr(b.added_at) : null;

    await pushBatchStmt(
      db,
      stmts,
      db
        .prepare(
          `INSERT INTO books(
             fast_hash, title, author, series, numinseries, genre,
             description, cover_image, drive_file_id, ext, filename,
             glib_book_id, language, publish_date, publisher, brand_id,
             edition_code, category_slug, added_at, is_deleted, updated_at
           ) VALUES(
             ?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11,
             IFNULL(?12,''), IFNULL(?13,''), IFNULL(?14,''), IFNULL(?15,''), ?16,
             IFNULL(?18,''), IFNULL(?19,''), IFNULL(?20,''), IFNULL(?21, 0),
             MAX(?22, (SELECT IFNULL(MAX(updated_at), 0) + 1 FROM books))
           )
           ON CONFLICT(fast_hash) DO UPDATE SET
             title         = excluded.title,
             author        = excluded.author,
             series        = excluded.series,
             numinseries   = excluded.numinseries,
             genre         = excluded.genre,
             description   = excluded.description,
             cover_image   = excluded.cover_image,
             drive_file_id = excluded.drive_file_id,
             ext           = excluded.ext,
             filename      = excluded.filename,
             glib_book_id  = COALESCE(?12, books.glib_book_id),
             language      = COALESCE(?13, books.language),
             publish_date  = COALESCE(?14, books.publish_date),
             publisher     = COALESCE(?15, books.publisher),
             brand_id      = CASE WHEN ?17 = 1 THEN ?16 ELSE books.brand_id END,
             edition_code  = COALESCE(?18, books.edition_code),
             category_slug = COALESCE(?19, books.category_slug),
             added_at      = COALESCE(NULLIF(?20,''), NULLIF(books.added_at,''), ''),
             is_deleted    = COALESCE(?21, books.is_deleted),
             updated_at    = excluded.updated_at
           WHERE books.title         IS NOT excluded.title
              OR books.author        IS NOT excluded.author
              OR books.series        IS NOT excluded.series
              OR books.numinseries   IS NOT excluded.numinseries
              OR books.genre         IS NOT excluded.genre
              OR books.description   IS NOT excluded.description
              OR books.cover_image   IS NOT excluded.cover_image
              OR books.drive_file_id IS NOT excluded.drive_file_id
              OR books.ext           IS NOT excluded.ext
              OR books.filename      IS NOT excluded.filename
              OR (?12 IS NOT NULL AND books.glib_book_id  IS NOT ?12)
              OR (?13 IS NOT NULL AND books.language      IS NOT ?13)
              OR (?14 IS NOT NULL AND books.publish_date  IS NOT ?14)
              OR (?15 IS NOT NULL AND books.publisher     IS NOT ?15)
              OR (?17 = 1         AND books.brand_id      IS NOT ?16)
              OR (?18 IS NOT NULL AND books.edition_code  IS NOT ?18)
              OR (?19 IS NOT NULL AND books.category_slug IS NOT ?19)
              OR (?21 IS NOT NULL AND books.is_deleted    IS NOT ?21)`
        )
        .bind(
          fh,
          asStr(b.title),
          asStr(b.author),
          asStr(b.series),
          Number.isFinite(numVal) ? numVal : null,
          asStr(b.genre),
          asStr(b.description),
          asStr(b.cover_image),
          asStr(b.drive_file_id),
          asStr(b.ext),
          asStr(b.filename),
          gid,
          langVal,
          pubDateVal,
          publisherVal,
          hasBrandId ? brandIdVal : null,
          hasBrandId,
          editionVal,
          catSlugVal,
          addedAtVal,
          delVal,
          now
        )
    );
    accepted++;
  }

  await flushBatch(db, stmts);
  const cursor = await getMaxUpdated(db, "books");
  return json({ ok: true, accepted, cursor });
}

async function handleGetAdminBook(db, rawKey) {
  const existing = await resolveAdminBookRow(db, rawKey);
  if (!existing || Number(existing.is_deleted) === 1) {
    return json({ error: "not found" }, 404);
  }
  return json({ ok: true, item: existing });
}

async function handlePatchBook(request, db, rawHash) {
  const existing = await resolveAdminBookRow(db, rawHash);
  if (!existing) return json({ error: "not found" }, 404);
  const fh = existing.fast_hash;

  const patch = await readJsonBody(request);
  const now = Date.now();
  const numVal =
    "numinseries" in patch
      ? patch.numinseries === null || patch.numinseries === ""
        ? null
        : Number(patch.numinseries)
      : existing.numinseries;
  const brandVal = "brand_id" in patch ? asOptInt(patch.brand_id) : existing.brand_id;

  const res = await db.batch([
    db
      .prepare(
        `UPDATE books SET
           title = ?2, author = ?3, series = ?4, numinseries = ?5, genre = ?6,
           description = ?7, cover_image = ?8, drive_file_id = ?9,
           ext = ?10, filename = ?11, is_deleted = ?12,
           glib_book_id = ?13, language = ?14, publish_date = ?15, publisher = ?16,
           brand_id = ?17, edition_code = ?18, category_slug = ?19, added_at = ?20,
           updated_at = MAX(?21, (SELECT IFNULL(MAX(updated_at), 0) + 1 FROM books))
         WHERE fast_hash = ?1
           AND (title         IS NOT ?2
             OR author        IS NOT ?3
             OR series        IS NOT ?4
             OR numinseries   IS NOT ?5
             OR genre         IS NOT ?6
             OR description   IS NOT ?7
             OR cover_image   IS NOT ?8
             OR drive_file_id IS NOT ?9
             OR ext           IS NOT ?10
             OR filename      IS NOT ?11
             OR is_deleted    IS NOT ?12
             OR glib_book_id  IS NOT ?13
             OR language      IS NOT ?14
             OR publish_date  IS NOT ?15
             OR publisher     IS NOT ?16
             OR brand_id      IS NOT ?17
             OR edition_code  IS NOT ?18
             OR category_slug IS NOT ?19
             OR added_at      IS NOT ?20)`
      )
      .bind(
        fh,
        asStr(patch.title ?? existing.title),
        asStr(patch.author ?? existing.author),
        asStr(patch.series ?? existing.series),
        Number.isFinite(numVal) ? numVal : null,
        asStr(patch.genre ?? existing.genre),
        asStr(patch.description ?? existing.description),
        asStr(patch.cover_image ?? existing.cover_image),
        asStr(patch.drive_file_id ?? existing.drive_file_id),
        asStr(patch.ext ?? existing.ext),
        asStr(patch.filename ?? existing.filename),
        "is_deleted" in patch ? (patch.is_deleted ? 1 : 0) : existing.is_deleted,
        asStr(patch.glib_book_id ?? existing.glib_book_id),
        asStr(patch.language ?? existing.language),
        asStr(patch.publish_date ?? existing.publish_date),
        asStr(patch.publisher ?? existing.publisher),
        brandVal,
        asStr(patch.edition_code ?? existing.edition_code),
        asStr(patch.category_slug ?? existing.category_slug),
        asStr(patch.added_at ?? existing.added_at),
        now
      ),
    db.prepare("SELECT updated_at FROM books WHERE fast_hash = ?1").bind(fh),
  ]);

  const updatedAt = Number(res[1]?.results?.[0]?.updated_at || existing.updated_at);
  return json({ ok: true, fast_hash: fh, updated_at: updatedAt });
}

async function handleDeleteBook(db, rawHash) {
  const existing = await resolveAdminBookRow(db, rawHash);
  if (!existing) return json({ error: "not found" }, 404);
  const fh = existing.fast_hash;
  if (Number(existing.is_deleted) === 1) {
    return json({ ok: true, fast_hash: fh, updated_at: Number(existing.updated_at) });
  }
  const res = await db.batch([
    db
      .prepare(
        `UPDATE books SET
           is_deleted = 1,
           updated_at = MAX(?2, (SELECT IFNULL(MAX(updated_at), 0) + 1 FROM books))
         WHERE fast_hash = ?1 AND is_deleted != 1`
      )
      .bind(fh, Date.now()),
    db.prepare("SELECT updated_at FROM books WHERE fast_hash = ?1").bind(fh),
  ]);
  const updatedAt = Number(res[1]?.results?.[0]?.updated_at || existing.updated_at);
  return json({ ok: true, fast_hash: fh, updated_at: updatedAt });
}

/* ── /accounts (glib multi-account store) ────────────────────────────────── */

async function handleListAccounts(db) {
  const { results } = await db
    .prepare("SELECT email, password, device_id, kindle_email, updated_at FROM accounts ORDER BY email ASC")
    .all();
  return json({ ok: true, items: results || [] });
}

async function handleUpsertAccount(request, db) {
  const body = await readJsonBody(request);
  const email = asStr(body?.email).trim();
  const password = asStr(body?.password);
  const deviceId = asStr(body?.device_id).trim();
  if (!email || !password || !deviceId) {
    return json({ error: "email, password, and device_id are required" }, 400);
  }
  const hasKindle = hasOwn(body, "kindle_email");
  const kindleEmail = hasKindle ? asStr(body.kindle_email).trim() : null;
  const now = Date.now();

  await db
    .prepare(
      `INSERT INTO accounts(email, password, device_id, kindle_email, updated_at)
       VALUES(?1, ?2, ?3, IFNULL(?4, ''), ?5)
       ON CONFLICT(email) DO UPDATE SET
         password     = excluded.password,
         device_id    = excluded.device_id,
         kindle_email = COALESCE(?4, accounts.kindle_email),
         updated_at   = excluded.updated_at`
    )
    .bind(email, password, deviceId, kindleEmail, now)
    .run();

  return json({ ok: true, email, updated_at: now });
}

async function handleDeleteAccount(db, rawEmail) {
  const email = decodeURIComponent(String(rawEmail || "")).trim();
  if (!email) return json({ error: "invalid email" }, 400);
  await db.prepare("DELETE FROM accounts WHERE email = ?1").bind(email).run();
  return json({ ok: true, email });
}

/* ── /sync/state (pos, fav, fin, collections) ────────────────────────────── */

async function handlePostState(request, db) {
  const body = await readJsonBody(request);
  const stateItems = Array.isArray(body?.state) ? body.state : [];
  const colItems = Array.isArray(body?.collections) ? body.collections : [];
  const retMap = (stateItems.length > 0 || colItems.length > 0) ? await loadRetiredMap(db) : new Map();

  const now = Date.now();
  const stmts = [];
  let stateCount = 0;
  let colCount = 0;

  for (const r of stateItems) {
    const rawFh = normHash(r?.fast_hash || r?.fh);
    if (!isValidHash(rawFh)) continue;
    const fh = resolveHash(retMap, rawFh);
    const pos = typeof r.position === "string" && r.position.trim().length > 0 ? r.position : "";
    const posTs = pos ? asNonNegInt(r.position_ts, 0) : 0;
    const fav = r.favorite ? 1 : 0;
    const favTs = asNonNegInt(r.favorite_ts, 0);
    const finTs = asNonNegInt(r.first_finished_ts, 0);

    await pushBatchStmt(
      db,
      stmts,
      db
        .prepare(
          `INSERT INTO explorer_state(
             fast_hash, position, position_ts, favorite, favorite_ts, first_finished_ts, updated_at
           ) VALUES(
             ?1,?2,?3,?4,?5,?6,
             MAX(?7, (SELECT IFNULL(MAX(updated_at), 0) + 1 FROM explorer_state))
           )
           ON CONFLICT(fast_hash) DO UPDATE SET
             position = CASE
               WHEN length(excluded.position) > 0 AND excluded.position_ts > explorer_state.position_ts
                 THEN excluded.position ELSE explorer_state.position END,
             position_ts = CASE
               WHEN length(excluded.position) > 0 AND excluded.position_ts > explorer_state.position_ts
                 THEN excluded.position_ts ELSE explorer_state.position_ts END,
             favorite = CASE
               WHEN excluded.favorite_ts > explorer_state.favorite_ts
                 THEN excluded.favorite ELSE explorer_state.favorite END,
             favorite_ts = CASE
               WHEN excluded.favorite_ts > explorer_state.favorite_ts
                 THEN excluded.favorite_ts ELSE explorer_state.favorite_ts END,
             first_finished_ts = CASE
               WHEN excluded.first_finished_ts > 0 AND (explorer_state.first_finished_ts = 0 OR excluded.first_finished_ts < explorer_state.first_finished_ts)
                 THEN excluded.first_finished_ts ELSE explorer_state.first_finished_ts END,
             updated_at = excluded.updated_at
           WHERE (length(excluded.position) > 0 AND excluded.position_ts > explorer_state.position_ts)
              OR (excluded.favorite_ts > explorer_state.favorite_ts)
              OR (excluded.first_finished_ts > 0 AND (explorer_state.first_finished_ts = 0 OR excluded.first_finished_ts < explorer_state.first_finished_ts))`
        )
        .bind(fh, pos, posTs, fav, favTs, finTs, now)
    );
    stateCount++;
  }

  for (const c of colItems) {
    const rawFh = normHash(c?.fast_hash || c?.fh);
    const name = typeof c?.name === "string" ? c.name.trim() : "";
    const ts = Number(c?.ts || 0);
    if (!isValidHash(rawFh) || !name || ts <= 0) continue;
    const fh = resolveHash(retMap, rawFh);
    await pushBatchStmt(
      db,
      stmts,
      db
        .prepare(
          `INSERT INTO collections(fast_hash, name, is_deleted, ts, updated_at)
           VALUES(?1,?2,?3,?4, MAX(?5, (SELECT IFNULL(MAX(updated_at), 0) + 1 FROM collections)))
           ON CONFLICT(fast_hash, name) DO UPDATE SET
             is_deleted = excluded.is_deleted,
             ts         = excluded.ts,
             updated_at = excluded.updated_at
           WHERE excluded.ts > collections.ts`
        )
        .bind(fh, name, c.is_deleted || c.del ? 1 : 0, ts, now)
    );
    colCount++;
  }

  await flushBatch(db, stmts);
  const [stateCursor, colCursor] = await Promise.all([
    getMaxUpdated(db, "explorer_state"),
    getMaxUpdated(db, "collections"),
  ]);
  return json({
    ok: true,
    state_received: stateCount,
    collections_received: colCount,
    state_cursor: stateCursor,
    collections_cursor: colCursor,
  });
}

/* ── /sync/readstat (sessions, books, retired_hashes) ────────────────────── */

async function handlePostReadstat(request, db) {
  const body = await readJsonBody(request);
  const sessItems = Array.isArray(body?.sessions) ? body.sessions : [];
  const bookItems = Array.isArray(body?.books) ? body.books : [];
  const retItems = Array.isArray(body?.retired) ? body.retired : [];

  const retMap = (sessItems.length > 0 || bookItems.length > 0 || retItems.length > 0)
    ? await loadRetiredMap(db)
    : new Map();
  for (const r of retItems) {
    const o = normHash(r?.old_hash || r?.old);
    const n = normHash(r?.new_hash || r?.new);
    if (isValidHash(o) && isValidHash(n) && o !== n) {
      const resolvedTarget = resolveHash(retMap, n);
      if (resolvedTarget !== o) {
        retMap.set(o, n);
      }
    }
  }

  const now = Date.now();
  const stmts = [];

  for (const s of sessItems) {
    const rawFh = normHash(s?.fast_hash);
    const startTime = asNonNegInt(s?.start_time, 0);
    if (!isValidHash(rawFh) || startTime <= 0) continue;
    const fh = resolveHash(retMap, rawFh);
    await pushBatchStmt(
      db,
      stmts,
      db
        .prepare(
          `INSERT INTO readstat_sessions(
             fast_hash, start_time, end_time, active_seconds,
             pages_start, pages_end, recovered, sleep_end, pages_read, updated_at
           ) VALUES(
             ?1,?2,?3,?4,?5,?6,?7,?8,?9,
             MAX(?10, (SELECT IFNULL(MAX(updated_at), 0) + 1 FROM readstat_sessions))
           )
           ON CONFLICT(fast_hash, start_time) DO UPDATE SET
             end_time       = MAX(readstat_sessions.end_time, excluded.end_time),
             active_seconds = MAX(readstat_sessions.active_seconds, excluded.active_seconds),
             pages_start    = COALESCE(readstat_sessions.pages_start, excluded.pages_start),
             pages_end      = CASE WHEN excluded.end_time >= readstat_sessions.end_time THEN excluded.pages_end ELSE readstat_sessions.pages_end END,
             recovered      = MIN(readstat_sessions.recovered, excluded.recovered),
             sleep_end      = CASE WHEN excluded.end_time >= readstat_sessions.end_time THEN excluded.sleep_end ELSE readstat_sessions.sleep_end END,
             pages_read     = MAX(readstat_sessions.pages_read, excluded.pages_read),
             updated_at     = excluded.updated_at
           WHERE excluded.end_time > readstat_sessions.end_time
              OR excluded.active_seconds > readstat_sessions.active_seconds
              OR excluded.pages_read > readstat_sessions.pages_read
              OR excluded.recovered < readstat_sessions.recovered
              OR (readstat_sessions.pages_start IS NULL AND excluded.pages_start IS NOT NULL)`
        )
        .bind(
          fh,
          startTime,
          asNonNegInt(s.end_time, 0),
          asNonNegInt(s.active_seconds, 0),
          asOptInt(s.pages_start),
          asOptInt(s.pages_end),
          s.recovered ? 1 : 0,
          asOptInt(s.sleep_end) ?? 0,
          asNonNegInt(s.pages_read, 0),
          now
        )
    );
  }

  for (const b of bookItems) {
    const rawFh = normHash(b?.fast_hash);
    if (!isValidHash(rawFh)) continue;
    const fh = resolveHash(retMap, rawFh);
    await pushBatchStmt(
      db,
      stmts,
      db
        .prepare(
          `INSERT INTO readstat_books(
             fast_hash, title, author, cover, cpage, npage,
             completed, completed_ts, last_seen, updated_at
           ) VALUES(
             ?1,?2,?3,?4,?5,?6,?7,?8,?9,
             MAX(?10, (SELECT IFNULL(MAX(updated_at), 0) + 1 FROM readstat_books))
           )
           ON CONFLICT(fast_hash) DO UPDATE SET
             title        = CASE WHEN length(excluded.title) > 0 THEN excluded.title ELSE readstat_books.title END,
             author       = CASE WHEN length(excluded.author) > 0 THEN excluded.author ELSE readstat_books.author END,
             cover        = CASE WHEN length(excluded.cover) > 0 THEN excluded.cover ELSE readstat_books.cover END,
             cpage        = CASE
               WHEN excluded.last_seen > readstat_books.last_seen
                 THEN COALESCE(excluded.cpage, readstat_books.cpage)
               WHEN excluded.last_seen = readstat_books.last_seen AND excluded.cpage IS NOT NULL AND IFNULL(excluded.cpage, 0) > IFNULL(readstat_books.cpage, 0)
                 THEN excluded.cpage ELSE readstat_books.cpage END,
             npage        = CASE
               WHEN excluded.last_seen > readstat_books.last_seen AND IFNULL(excluded.npage,0) > 0
                 THEN excluded.npage ELSE COALESCE(readstat_books.npage, excluded.npage) END,
             completed    = CASE WHEN excluded.last_seen > readstat_books.last_seen THEN excluded.completed ELSE readstat_books.completed END,
             completed_ts = CASE WHEN excluded.last_seen > readstat_books.last_seen THEN excluded.completed_ts ELSE readstat_books.completed_ts END,
             last_seen    = MAX(readstat_books.last_seen, excluded.last_seen),
             updated_at   = excluded.updated_at
           WHERE excluded.last_seen > readstat_books.last_seen
              OR (excluded.last_seen = readstat_books.last_seen AND excluded.cpage IS NOT NULL AND IFNULL(excluded.cpage,0) > IFNULL(readstat_books.cpage,0))
              OR (length(excluded.title) > 0 AND excluded.title != readstat_books.title)
              OR (length(excluded.author) > 0 AND excluded.author != readstat_books.author)
              OR (length(excluded.cover) > 0 AND excluded.cover != readstat_books.cover)`
        )
        .bind(
          fh,
          asStr(b.title),
          asStr(b.author),
          asStr(b.cover),
          asOptInt(b.cpage),
          asOptInt(b.npage),
          b.completed ? 1 : 0,
          asNonNegInt(b.completed_ts, 0),
          asNonNegInt(b.last_seen, 0),
          now
        )
    );
  }

  await flushBatch(db, stmts);

  for (const r of retItems) {
    const oldH = normHash(r?.old_hash || r?.old);
    const rawNewH = normHash(r?.new_hash || r?.new);
    const ts = asNonNegInt(r?.ts, 0);
    if (!isValidHash(oldH) || !isValidHash(rawNewH) || oldH === rawNewH) continue;
    const newH = resolveHash(retMap, rawNewH);
    if (oldH === newH) continue;

    await db.batch([
      db
        .prepare(
          `INSERT INTO retired_hashes(old_hash, new_hash, ts, updated_at)
           VALUES(?1,?2,?3, MAX(?4, (SELECT IFNULL(MAX(updated_at), 0) + 1 FROM retired_hashes)))
           ON CONFLICT(old_hash) DO UPDATE SET
             new_hash   = excluded.new_hash,
             ts         = excluded.ts,
             updated_at = excluded.updated_at
           WHERE excluded.ts >= retired_hashes.ts`
        )
        .bind(oldH, newH, ts, now),
      db
        .prepare(
          `UPDATE retired_hashes SET
             new_hash = ?1, ts = ?3,
             updated_at = MAX(?4, (SELECT IFNULL(MAX(updated_at), 0) + 1 FROM retired_hashes))
           WHERE new_hash = ?2 AND old_hash != ?1`
        )
        .bind(newH, oldH, ts, now),
      db
        .prepare(
          `INSERT INTO readstat_sessions(
             fast_hash, start_time, end_time, active_seconds,
             pages_start, pages_end, recovered, sleep_end, pages_read, updated_at
           )
           SELECT ?2, start_time, end_time, active_seconds, pages_start, pages_end, recovered, sleep_end, pages_read,
                  MAX(?3, (SELECT IFNULL(MAX(updated_at), 0) FROM readstat_sessions)) + ROW_NUMBER() OVER (ORDER BY start_time)
           FROM readstat_sessions WHERE fast_hash = ?1
           ON CONFLICT(fast_hash, start_time) DO UPDATE SET
             end_time       = MAX(readstat_sessions.end_time, excluded.end_time),
             active_seconds = MAX(readstat_sessions.active_seconds, excluded.active_seconds),
             pages_start    = COALESCE(readstat_sessions.pages_start, excluded.pages_start),
             pages_end      = CASE WHEN excluded.end_time >= readstat_sessions.end_time THEN excluded.pages_end ELSE readstat_sessions.pages_end END,
             recovered      = MIN(readstat_sessions.recovered, excluded.recovered),
             sleep_end      = CASE WHEN excluded.end_time >= readstat_sessions.end_time THEN excluded.sleep_end ELSE readstat_sessions.sleep_end END,
             pages_read     = MAX(readstat_sessions.pages_read, excluded.pages_read),
             updated_at     = excluded.updated_at`
        )
        .bind(oldH, newH, now),
      db.prepare("DELETE FROM readstat_sessions WHERE fast_hash = ?1").bind(oldH),
      db
        .prepare(
          `INSERT INTO readstat_books(
             fast_hash, title, author, cover, cpage, npage,
             completed, completed_ts, last_seen, updated_at
           )
           SELECT ?2, title, author, CASE WHEN length(cover) > 0 THEN '1' || ?2 ELSE '' END,
                  cpage, npage, completed, completed_ts, last_seen,
                  MAX(?3, (SELECT IFNULL(MAX(updated_at), 0) + 1 FROM readstat_books))
           FROM readstat_books WHERE fast_hash = ?1
           ON CONFLICT(fast_hash) DO UPDATE SET
             title        = CASE WHEN length(readstat_books.title) > 0 THEN readstat_books.title ELSE excluded.title END,
             author       = CASE WHEN length(readstat_books.author) > 0 THEN readstat_books.author ELSE excluded.author END,
             cover        = CASE WHEN length(readstat_books.cover) > 0 THEN readstat_books.cover ELSE excluded.cover END,
             cpage        = CASE
               WHEN excluded.last_seen > readstat_books.last_seen
                 THEN COALESCE(excluded.cpage, readstat_books.cpage)
               WHEN excluded.last_seen = readstat_books.last_seen AND excluded.cpage IS NOT NULL AND IFNULL(excluded.cpage, 0) > IFNULL(readstat_books.cpage, 0)
                 THEN excluded.cpage ELSE readstat_books.cpage END,
             npage        = CASE
               WHEN excluded.last_seen > readstat_books.last_seen AND IFNULL(excluded.npage,0) > 0
                 THEN excluded.npage ELSE COALESCE(readstat_books.npage, excluded.npage) END,
             completed    = CASE WHEN excluded.last_seen > readstat_books.last_seen THEN excluded.completed ELSE readstat_books.completed END,
             completed_ts = CASE WHEN excluded.last_seen > readstat_books.last_seen THEN excluded.completed_ts ELSE readstat_books.completed_ts END,
             last_seen    = MAX(readstat_books.last_seen, excluded.last_seen),
             updated_at   = excluded.updated_at`
        )
        .bind(oldH, newH, now),
      db.prepare("DELETE FROM readstat_books WHERE fast_hash = ?1").bind(oldH),
      db
        .prepare(
          `INSERT INTO explorer_state(
             fast_hash, position, position_ts, favorite, favorite_ts, first_finished_ts, updated_at
           )
           SELECT ?2, position, position_ts, favorite, favorite_ts, first_finished_ts,
                  MAX(?3, (SELECT IFNULL(MAX(updated_at), 0) + 1 FROM explorer_state))
           FROM explorer_state WHERE fast_hash = ?1
           ON CONFLICT(fast_hash) DO UPDATE SET
             position = CASE
               WHEN length(excluded.position) > 0 AND excluded.position_ts > explorer_state.position_ts
                 THEN excluded.position ELSE explorer_state.position END,
             position_ts = CASE
               WHEN length(excluded.position) > 0 AND excluded.position_ts > explorer_state.position_ts
                 THEN excluded.position_ts ELSE explorer_state.position_ts END,
             favorite = CASE
               WHEN excluded.favorite_ts > explorer_state.favorite_ts
                 THEN excluded.favorite ELSE explorer_state.favorite END,
             favorite_ts = CASE
               WHEN excluded.favorite_ts > explorer_state.favorite_ts
                 THEN excluded.favorite_ts ELSE explorer_state.favorite_ts END,
             first_finished_ts = CASE
               WHEN excluded.first_finished_ts > 0 AND (explorer_state.first_finished_ts = 0 OR excluded.first_finished_ts < explorer_state.first_finished_ts)
                 THEN excluded.first_finished_ts ELSE explorer_state.first_finished_ts END,
             updated_at = excluded.updated_at`
        )
        .bind(oldH, newH, now),
      db.prepare("DELETE FROM explorer_state WHERE fast_hash = ?1").bind(oldH),
      db
        .prepare(
          `INSERT INTO collections(fast_hash, name, is_deleted, ts, updated_at)
           SELECT ?2, name, is_deleted, ts,
                  MAX(?3, (SELECT IFNULL(MAX(updated_at), 0) FROM collections)) + ROW_NUMBER() OVER (ORDER BY name)
           FROM collections WHERE fast_hash = ?1
           ON CONFLICT(fast_hash, name) DO UPDATE SET
             is_deleted = excluded.is_deleted,
             ts         = excluded.ts,
             updated_at = excluded.updated_at
           WHERE excluded.ts > collections.ts`
        )
        .bind(oldH, newH, now),
      db.prepare("DELETE FROM collections WHERE fast_hash = ?1").bind(oldH),
    ]);
  }

  const [sessionsCursor, booksCursor, retiredCursor] = await Promise.all([
    getMaxUpdated(db, "readstat_sessions"),
    getMaxUpdated(db, "readstat_books"),
    getMaxUpdated(db, "retired_hashes"),
  ]);
  return json({
    ok: true,
    sessions_received: sessItems.length,
    books_received: bookItems.length,
    retired_received: retItems.length,
    sessions_cursor: sessionsCursor,
    books_cursor: booksCursor,
    retired_cursor: retiredCursor,
  });
}

/* ── Main Router ─────────────────────────────────────────────────────────── */

export default {
  async fetch(request, env) {
    if (request.method === "OPTIONS") {
      return new Response(null, { status: 204, headers: CORS_HEADERS });
    }

    const url = new URL(request.url);
    const path = url.pathname;

    if (path === "/health" && request.method === "GET") {
      return json({ ok: true, service: "mylib-sync" });
    }

    if (!authorized(request, env)) {
      return json({ error: "unauthorized" }, 401);
    }

    try {
      const limit = clampLimit(url.searchParams.get("limit"));

      if (path === "/sync/books" && request.method === "GET") {
        const since = parseSince(url.searchParams.get("since"));
        return json(await pullDelta(env.DB, "books", since, limit));
      }

      if (path === "/sync/covers" && request.method === "GET") {
        const since = parseSince(url.searchParams.get("since"));
        return json(
          await pullDelta(
            env.DB,
            "books",
            since,
            limit,
            "is_deleted = 0 AND length(cover_image) > 0",
            "fast_hash, cover_image, updated_at"
          )
        );
      }

      const getBookMatch = path.match(/^\/books\/([0-9a-fA-F]{32})$/);
      if (getBookMatch && request.method === "GET") {
        const fh = normHash(getBookMatch[1]);
        const row = await env.DB.prepare("SELECT * FROM books WHERE fast_hash = ?1 AND is_deleted = 0").bind(fh).first();
        if (!row) return json({ error: "not found" }, 404);
        return json({ ok: true, item: row });
      }

      if (path === "/admin/books" && request.method === "POST") {
        return await handleUpsertBooks(request, env.DB);
      }

      const bookMatch = path.match(/^\/admin\/books\/([^/]+)$/);
      if (bookMatch) {
        const key = decodeURIComponent(bookMatch[1]);
        if (request.method === "GET") return await handleGetAdminBook(env.DB, key);
        if (request.method === "PATCH") return await handlePatchBook(request, env.DB, key);
        if (request.method === "DELETE") return await handleDeleteBook(env.DB, key);
      }

      if (path === "/accounts") {
        if (request.method === "GET") return await handleListAccounts(env.DB);
        if (request.method === "POST" || request.method === "PUT") {
          return await handleUpsertAccount(request, env.DB);
        }
      }

      const accountMatch = path.match(/^\/accounts\/([^/]+)$/);
      if (accountMatch && request.method === "DELETE") {
        return await handleDeleteAccount(env.DB, accountMatch[1]);
      }

      if (path === "/sync/state" && request.method === "GET") {
        const sinceState = parseSince(url.searchParams.get("since_state"));
        const sinceCol = parseSince(url.searchParams.get("since_col"));
        const [state, collections] = await Promise.all([
          pullDelta(env.DB, "explorer_state", sinceState, limit),
          pullDelta(env.DB, "collections", sinceCol, limit),
        ]);
        return json({ state, collections });
      }

      if (path === "/sync/state" && request.method === "POST") {
        return await handlePostState(request, env.DB);
      }

      if (path === "/sync/readstat" && request.method === "GET") {
        const sinceSess = parseSince(url.searchParams.get("since_sessions"));
        const sinceBooks = parseSince(url.searchParams.get("since_books"));
        const sinceRet = parseSince(url.searchParams.get("since_retired"));
        const [sessions, books, retired] = await Promise.all([
          pullDelta(env.DB, "readstat_sessions", sinceSess, limit),
          pullDelta(env.DB, "readstat_books", sinceBooks, limit),
          pullDelta(env.DB, "retired_hashes", sinceRet, limit),
        ]);
        return json({ sessions, books, retired });
      }

      if (path === "/sync/readstat" && request.method === "POST") {
        return await handlePostReadstat(request, env.DB);
      }

      return json({ error: "not found" }, 404);
    } catch (err) {
      const status = err instanceof HttpError ? err.status : 500;
      return json({ error: String(err?.message || err) }, status);
    }
  },
};
