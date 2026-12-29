#define _POSIX_C_SOURCE 200809L

#include "app_updater.h"
#include "config.h"

#include <ctype.h>
#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* ─── Minimal self-contained SHA-256 (no OpenSSL header dependency) ─────── */

typedef struct {
    uint8_t data[64];
    uint32_t datalen;
    uint64_t bitlen;
    uint32_t state[8];
} sha256_ctx;

static const uint32_t k_sha256[64] = {
    0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
    0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
    0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
    0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
    0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
    0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
    0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
    0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2
};

#define SHA_ROTR(a,b) (((a) >> (b)) | ((a) << (32 - (b))))
#define SHA_CH(x,y,z) (((x) & (y)) ^ (~(x) & (z)))
#define SHA_MAJ(x,y,z) (((x) & (y)) ^ ((x) & (z)) ^ ((y) & (z)))
#define SHA_EP0(x) (SHA_ROTR(x,2) ^ SHA_ROTR(x,13) ^ SHA_ROTR(x,22))
#define SHA_EP1(x) (SHA_ROTR(x,6) ^ SHA_ROTR(x,11) ^ SHA_ROTR(x,25))
#define SHA_SIG0(x) (SHA_ROTR(x,7) ^ SHA_ROTR(x,18) ^ ((x) >> 3))
#define SHA_SIG1(x) (SHA_ROTR(x,17) ^ SHA_ROTR(x,19) ^ ((x) >> 10))

static void sha256_transform(sha256_ctx *ctx, const uint8_t data[])
{
    uint32_t a, b, c, d, e, f, g, h, i, j, t1, t2, m[64];
    for (i = 0, j = 0; i < 16; ++i, j += 4)
        m[i] = ((uint32_t)data[j] << 24) | ((uint32_t)data[j + 1] << 16) |
               ((uint32_t)data[j + 2] << 8) | ((uint32_t)data[j + 3]);
    for (; i < 64; ++i)
        m[i] = SHA_SIG1(m[i - 2]) + m[i - 7] + SHA_SIG0(m[i - 15]) + m[i - 16];

    a = ctx->state[0]; b = ctx->state[1]; c = ctx->state[2]; d = ctx->state[3];
    e = ctx->state[4]; f = ctx->state[5]; g = ctx->state[6]; h = ctx->state[7];

    for (i = 0; i < 64; ++i) {
        t1 = h + SHA_EP1(e) + SHA_CH(e, f, g) + k_sha256[i] + m[i];
        t2 = SHA_EP0(a) + SHA_MAJ(a, b, c);
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }

    ctx->state[0] += a; ctx->state[1] += b; ctx->state[2] += c; ctx->state[3] += d;
    ctx->state[4] += e; ctx->state[5] += f; ctx->state[6] += g; ctx->state[7] += h;
}

static void sha256_init(sha256_ctx *ctx)
{
    ctx->datalen = 0;
    ctx->bitlen = 0;
    ctx->state[0] = 0x6a09e667; ctx->state[1] = 0xbb67ae85;
    ctx->state[2] = 0x3c6ef372; ctx->state[3] = 0xa54ff53a;
    ctx->state[4] = 0x510e527f; ctx->state[5] = 0x9b05688c;
    ctx->state[6] = 0x1f83d9ab; ctx->state[7] = 0x5be0cd19;
}

static void sha256_update(sha256_ctx *ctx, const uint8_t data[], size_t len)
{
    size_t off = 0;
    if (ctx->datalen > 0) {
        size_t need = 64 - ctx->datalen;
        size_t take = (len < need) ? len : need;
        memcpy(ctx->data + ctx->datalen, data, take);
        ctx->datalen += (uint32_t)take;
        off += take;
        if (ctx->datalen == 64) {
            sha256_transform(ctx, ctx->data);
            ctx->bitlen += 512;
            ctx->datalen = 0;
        }
    }
    while (off + 64 <= len) {
        sha256_transform(ctx, data + off);
        ctx->bitlen += 512;
        off += 64;
    }
    if (off < len) {
        size_t rem = len - off;
        memcpy(ctx->data, data + off, rem);
        ctx->datalen = (uint32_t)rem;
    }
}

static void sha256_final(sha256_ctx *ctx, uint8_t hash[32])
{
    uint32_t i = ctx->datalen;
    if (ctx->datalen < 56) {
        ctx->data[i++] = 0x80;
        while (i < 56) ctx->data[i++] = 0x00;
    } else {
        ctx->data[i++] = 0x80;
        while (i < 64) ctx->data[i++] = 0x00;
        sha256_transform(ctx, ctx->data);
        memset(ctx->data, 0, 56);
    }

    ctx->bitlen += (uint64_t)ctx->datalen * 8;
    for (int j = 0; j < 8; ++j)
        ctx->data[63 - j] = (uint8_t)(ctx->bitlen >> (j * 8));
    sha256_transform(ctx, ctx->data);

    for (i = 0; i < 4; ++i) {
        hash[i]      = (ctx->state[0] >> (24 - i * 8)) & 0xff;
        hash[i + 4]  = (ctx->state[1] >> (24 - i * 8)) & 0xff;
        hash[i + 8]  = (ctx->state[2] >> (24 - i * 8)) & 0xff;
        hash[i + 12] = (ctx->state[3] >> (24 - i * 8)) & 0xff;
        hash[i + 16] = (ctx->state[4] >> (24 - i * 8)) & 0xff;
        hash[i + 20] = (ctx->state[5] >> (24 - i * 8)) & 0xff;
        hash[i + 24] = (ctx->state[6] >> (24 - i * 8)) & 0xff;
        hash[i + 28] = (ctx->state[7] >> (24 - i * 8)) & 0xff;
    }
}

int mylib_update_file_sha256(const char *path, char out_hex[65], long long *out_size)
{
    if (!path || !out_hex) return -1;
    FILE *fp = fopen(path, "rb");
    if (!fp) return -1;

    sha256_ctx ctx;
    sha256_init(&ctx);
    uint8_t buf[8192];
    long long total = 0;
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), fp)) > 0) {
        sha256_update(&ctx, buf, n);
        total += (long long)n;
    }
    int ferr = ferror(fp);
    fclose(fp);
    if (ferr) return -1;

    uint8_t hash[32];
    sha256_final(&ctx, hash);
    static const char *hex = "0123456789abcdef";
    for (int i = 0; i < 32; ++i) {
        out_hex[i * 2]     = hex[(hash[i] >> 4) & 0x0f];
        out_hex[i * 2 + 1] = hex[hash[i] & 0x0f];
    }
    out_hex[64] = '\0';
    if (out_size) *out_size = total;
    return 0;
}

/* ─── Helpers ───────────────────────────────────────────────────────────── */

static void set_err(char *err, size_t err_sz, const char *msg)
{
    if (err && err_sz > 0) {
        snprintf(err, err_sz, "%s", msg ? msg : "Unknown error");
    }
}

static void format_now(char out[64])
{
    time_t now = time(NULL);
    struct tm tmbuf;
    if (localtime_r(&now, &tmbuf)) {
        strftime(out, 64, "%Y-%m-%d %H:%M", &tmbuf);
    } else {
        snprintf(out, 64, "Unknown");
    }
}

static int parse_semver_triplet(const char *s, int *maj, int *min, int *pat)
{
    if (!s || !*s) return 0;
    if (*s == 'v' || *s == 'V') s++;
    int a = 0, b = 0, c = 0;
    int n = sscanf(s, "%d.%d.%d", &a, &b, &c);
    if (n != 3) return 0;
    *maj = a;
    *min = b;
    *pat = c;
    return 1;
}

int mylib_compare_semver(const char *a, const char *b)
{
    int am = 0, an = 0, ap = 0;
    int bm = 0, bn = 0, bp = 0;
    int ok_a = parse_semver_triplet(a, &am, &an, &ap);
    int ok_b = parse_semver_triplet(b, &bm, &bn, &bp);
    if (ok_a && ok_b) {
        if (am != bm) return (am > bm) ? 1 : -1;
        if (an != bn) return (an > bn) ? 1 : -1;
        if (ap != bp) return (ap > bp) ? 1 : -1;
        return 0;
    }
    return strcmp(a ? a : "", b ? b : "");
}

int mylib_update_is_newer(const mylib_update_info *remote)
{
    if (!remote || !remote->valid) return 0;
    const char *local_ver = MYLIB_VERSION;
    int cmp = mylib_compare_semver(remote->version, local_ver);
    if (cmp > 0) return 1;
    if (cmp < 0) return 0;
    /* Same semver triplet (or dev build) -> compare build number if available */
    if (remote->build > 0 && MYLIB_BUILD_NUM > 0) {
        return remote->build > MYLIB_BUILD_NUM ? 1 : 0;
    }
    if (remote->build > 0 && MYLIB_BUILD_NUM == 0) {
        return 1;
    }
    return 0;
}

/* ─── Minimal JSON parser for version.json ──────────────────────────────── */

static const char *skip_ws(const char *p)
{
    while (p && *p && isspace((unsigned char)*p)) p++;
    return p;
}

static const char *find_json_key(const char *json, const char *key)
{
    if (!json || !key) return NULL;
    size_t klen = strlen(key);
    const char *p = skip_ws(json);
    if (!p || *p != '{') return NULL;
    p++;
    int depth = 1;
    while (*p) {
        p = skip_ws(p);
        if (!*p) break;
        if (*p == '}') {
            depth--;
            if (depth == 0) break;
            p++;
            continue;
        }
        if (*p == '{' || *p == '[') {
            depth++;
            p++;
            continue;
        }
        if (*p == ']') {
            if (depth > 0) depth--;
            p++;
            continue;
        }
        if (*p == '"') {
            const char *start = p + 1;
            const char *q = start;
            while (*q && *q != '"') {
                if (*q == '\\' && q[1]) q += 2;
                else q++;
            }
            if (!*q) break;
            size_t len = (size_t)(q - start);
            const char *after = skip_ws(q + 1);
            if (depth == 1 && after && *after == ':') {
                if (len == klen && strncmp(start, key, klen) == 0) {
                    return skip_ws(after + 1);
                }
            }
            p = q + 1;
            continue;
        }
        p++;
    }
    return NULL;
}

static const char *parse_json_string(const char *p, char *out, size_t out_sz)
{
    if (!p || *p != '"') return NULL;
    p++;
    size_t idx = 0;
    while (*p && *p != '"') {
        char ch = *p++;
        if (ch == '\\' && *p) {
            char esc = *p++;
            switch (esc) {
            case 'n': ch = ' '; break;
            case 'r': continue;
            case 't': ch = ' '; break;
            case '\\': ch = '\\'; break;
            case '"': ch = '"'; break;
            case '/': ch = '/'; break;
            default: ch = esc; break;
            }
        }
        if (out && out_sz > 1 && idx < out_sz - 1) {
            out[idx++] = ch;
        }
    }
    if (out && out_sz > 0) out[idx] = '\0';
    return (*p == '"') ? p + 1 : NULL;
}

static int parse_manifest_json(const char *json, mylib_update_info *out)
{
    if (!json || !out) return -1;
    memset(out, 0, sizeof(*out));

    const char *v = find_json_key(json, "version");
    if (!v || !parse_json_string(v, out->version, sizeof(out->version)) || !out->version[0]) {
        return -1;
    }

    const char *b = find_json_key(json, "build");
    if (b) out->build = atoi(b);

    const char *sha = find_json_key(json, "sha");
    if (sha) parse_json_string(sha, out->sha, sizeof(out->sha));

    const char *dt = find_json_key(json, "date");
    if (dt) parse_json_string(dt, out->date, sizeof(out->date));

    const char *sz = find_json_key(json, "size");
    if (sz) out->size = strtoll(sz, NULL, 10);

    const char *s256 = find_json_key(json, "sha256");
    if (s256) parse_json_string(s256, out->sha256, sizeof(out->sha256));

    const char *url = find_json_key(json, "download_url");
    if (!url || !parse_json_string(url, out->download_url, sizeof(out->download_url)) || !out->download_url[0]) {
        return -1;
    }

    const char *ca = find_json_key(json, "checked_at");
    if (ca) parse_json_string(ca, out->checked_at, sizeof(out->checked_at));

    const char *cl = find_json_key(json, "changelog");
    if (cl && *cl == '[') {
        cl = skip_ws(cl + 1);
        while (*cl && *cl != ']' && out->changelog_count < MYLIB_UPDATE_MAX_CHANGELOG) {
            if (*cl == '"') {
                cl = parse_json_string(cl, out->changelog[out->changelog_count],
                                       sizeof(out->changelog[0]));
                if (!cl) break;
                if (out->changelog[out->changelog_count][0]) {
                    out->changelog_count++;
                }
            } else {
                cl++;
                continue;
            }
            cl = skip_ws(cl);
            if (*cl == ',') cl = skip_ws(cl + 1);
        }
    }

    out->valid = 1;
    return 0;
}

static void write_json_escaped(FILE *fp, const char *s)
{
    fputc('"', fp);
    if (s) {
        for (; *s; ++s) {
            unsigned char c = (unsigned char)*s;
            if (c == '"') fputs("\\\"", fp);
            else if (c == '\\') fputs("\\\\", fp);
            else if (c == '\n' || c == '\r' || c == '\t') fputc(' ', fp);
            else fputc((char)c, fp);
        }
    }
    fputc('"', fp);
}

/* ─── Cache persistence ─────────────────────────────────────────────────── */

int mylib_update_save_cache(const mylib_update_info *info)
{
    if (!info || !info->valid) return -1;
    char tmp_path[512];
    snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", MYLIB_UPDATE_CACHE_PATH);
    FILE *fp = fopen(tmp_path, "wb");
    if (!fp) return -1;

    fprintf(fp, "{\n");
    fprintf(fp, "  \"version\": "); write_json_escaped(fp, info->version); fprintf(fp, ",\n");
    fprintf(fp, "  \"build\": %d,\n", info->build);
    fprintf(fp, "  \"sha\": "); write_json_escaped(fp, info->sha); fprintf(fp, ",\n");
    fprintf(fp, "  \"date\": "); write_json_escaped(fp, info->date); fprintf(fp, ",\n");
    fprintf(fp, "  \"size\": %lld,\n", info->size);
    fprintf(fp, "  \"sha256\": "); write_json_escaped(fp, info->sha256); fprintf(fp, ",\n");
    fprintf(fp, "  \"download_url\": "); write_json_escaped(fp, info->download_url); fprintf(fp, ",\n");
    fprintf(fp, "  \"checked_at\": "); write_json_escaped(fp, info->checked_at); fprintf(fp, ",\n");
    fprintf(fp, "  \"changelog\": [\n");
    for (int i = 0; i < info->changelog_count; ++i) {
        fprintf(fp, "    ");
        write_json_escaped(fp, info->changelog[i]);
        fprintf(fp, "%s\n", (i + 1 < info->changelog_count) ? "," : "");
    }
    fprintf(fp, "  ]\n}\n");
    fclose(fp);

    if (rename(tmp_path, MYLIB_UPDATE_CACHE_PATH) != 0) {
        unlink(tmp_path);
        return -1;
    }
    return 0;
}

void mylib_update_clear_cache(void)
{
    unlink(MYLIB_UPDATE_CACHE_PATH);
}

int mylib_update_load_cache(mylib_update_info *out)
{
    if (!out) return -1;
    memset(out, 0, sizeof(*out));
    FILE *fp = fopen(MYLIB_UPDATE_CACHE_PATH, "rb");
    if (!fp) return -1;

    fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (sz <= 0 || sz > 65536) {
        fclose(fp);
        return -1;
    }
    char *buf = (char *)malloc((size_t)sz + 1);
    if (!buf) {
        fclose(fp);
        return -1;
    }
    size_t nr = fread(buf, 1, (size_t)sz, fp);
    fclose(fp);
    buf[nr] = '\0';

    int rc = parse_manifest_json(buf, out);
    free(buf);
    if (rc != 0 || !out->valid) {
        return -1;
    }
    if (!mylib_update_is_newer(out)) {
        mylib_update_clear_cache();
        memset(out, 0, sizeof(*out));
        return -1;
    }
    return 0;
}

/* ─── libcurl (dlopen) HTTPS helpers ────────────────────────────────────── */

enum {
    UP_OPT_WRITEDATA      = 10001,
    UP_OPT_URL            = 10002,
    UP_OPT_USERAGENT      = 10018,
    UP_OPT_XFERINFODATA   = 10057,
    UP_OPT_WRITEFUNCTION  = 20011,
    UP_OPT_XFERINFOFUNC   = 20219,
    UP_OPT_TIMEOUT        = 13,
    UP_OPT_NOPROGRESS     = 43,
    UP_OPT_FOLLOWLOCATION = 52,
    UP_OPT_SSL_VERIFYPEER = 64,
    UP_OPT_MAXREDIRS      = 68,
    UP_OPT_CONNECTTIMEOUT = 78,
    UP_OPT_SSL_VERIFYHOST = 81,
    UP_OPT_NOSIGNAL       = 99,
    UP_INFO_RESPONSE_CODE = 0x200002
};

typedef struct {
    char *data;
    size_t size;
    size_t cap;
    int overflow;
} mem_buf;

static size_t mem_write_cb(char *ptr, size_t size, size_t nmemb, void *ud)
{
    mem_buf *b = (mem_buf *)ud;
    if (size && nmemb > ((size_t)-1) / size) return 0;
    size_t total = size * nmemb;
    if (b->size + total > 256U * 1024U) {
        b->overflow = 1;
        return 0;
    }
    if (b->size + total + 1 > b->cap) {
        size_t ncap = b->cap ? b->cap * 2 : 4096;
        while (ncap < b->size + total + 1) ncap *= 2;
        char *g = (char *)realloc(b->data, ncap);
        if (!g) return 0;
        b->data = g;
        b->cap = ncap;
    }
    memcpy(b->data + b->size, ptr, total);
    b->size += total;
    b->data[b->size] = '\0';
    return total;
}

typedef struct {
    FILE *fp;
    long long written;
    long long expected;
    volatile int *cancel_flag;
    mylib_update_progress_cb progress_cb;
    void *userdata;
    int last_pct;
} dl_ctx;

static int is_cancelled(volatile int *flag)
{
    return (flag && __atomic_load_n(flag, __ATOMIC_ACQUIRE) != 0) ? 1 : 0;
}

static size_t file_write_cb(char *ptr, size_t size, size_t nmemb, void *ud)
{
    dl_ctx *c = (dl_ctx *)ud;
    if (is_cancelled(c->cancel_flag)) return 0;
    size_t n = fwrite(ptr, size, nmemb, c->fp);
    c->written += (long long)(n * size);
    return n * size;
}

static int xfer_progress_cb(void *p, long long dltotal, long long dlnow,
                            long long ultotal, long long ulnow)
{
    (void)ultotal; (void)ulnow;
    dl_ctx *c = (dl_ctx *)p;
    if (!c) return 0;
    if (is_cancelled(c->cancel_flag)) return 1;
    long long total = (dltotal > 0) ? dltotal : c->expected;
    if (c->progress_cb && total > 0) {
        int pct = (int)((dlnow * 100LL) / total);
        if (pct < 0) pct = 0;
        if (pct > 100) pct = 100;
        if (pct != c->last_pct) {
            c->last_pct = pct;
            c->progress_cb(0, pct, dlnow, total, c->userdata);
        }
    }
    return 0;
}

static int check_cancel_cb(void *p, long long a, long long b, long long c, long long d)
{
    (void)a; (void)b; (void)c; (void)d;
    return is_cancelled((volatile int *)p);
}

static pthread_mutex_t g_updater_curl_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_once_t g_updater_curl_once = PTHREAD_ONCE_INIT;
static void *g_updater_curl_lib = NULL;

static void init_updater_curl_global(void)
{
    if (!g_updater_curl_lib) return;
    typedef int (*global_init_fn)(long);
    global_init_fn ginit = (global_init_fn)dlsym(g_updater_curl_lib, "curl_global_init");
    if (ginit) ginit(3L /* CURL_GLOBAL_DEFAULT */);
}

static void *get_libcurl_cached(void)
{
    pthread_mutex_lock(&g_updater_curl_mu);
    if (!g_updater_curl_lib) {
        g_updater_curl_lib = dlopen("libcurl.so.4", RTLD_LAZY);
        if (!g_updater_curl_lib) g_updater_curl_lib = dlopen("libcurl.so", RTLD_LAZY);
    }
    void *lib = g_updater_curl_lib;
    pthread_mutex_unlock(&g_updater_curl_mu);
    if (lib) pthread_once(&g_updater_curl_once, init_updater_curl_global);
    return lib;
}

int mylib_update_check(const char *manifest_url,
                       mylib_update_info *out,
                       volatile int *cancel_flag,
                       char *err,
                       size_t err_sz)
{
    if (!out) return -1;
    if (!manifest_url || !manifest_url[0]) manifest_url = MYLIB_UPDATE_MANIFEST_URL;
    if (strncasecmp(manifest_url, "https://", 8) != 0) {
        set_err(err, err_sz, "Manifest URL must use HTTPS");
        return -1;
    }

    void *lib = get_libcurl_cached();
    if (!lib) {
        set_err(err, err_sz, "libcurl not available");
        return -1;
    }

    typedef void *(*init_fn)(void);
    typedef int (*setopt_fn)(void *, int, ...);
    typedef int (*perform_fn)(void *);
    typedef int (*getinfo_fn)(void *, int, ...);
    typedef void (*cleanup_fn)(void *);

    init_fn easy_init = (init_fn)dlsym(lib, "curl_easy_init");
    setopt_fn easy_setopt = (setopt_fn)dlsym(lib, "curl_easy_setopt");
    perform_fn easy_perform = (perform_fn)dlsym(lib, "curl_easy_perform");
    getinfo_fn easy_getinfo = (getinfo_fn)dlsym(lib, "curl_easy_getinfo");
    cleanup_fn easy_cleanup = (cleanup_fn)dlsym(lib, "curl_easy_cleanup");

    if (!easy_init || !easy_setopt || !easy_perform || !easy_cleanup) {
        set_err(err, err_sz, "Failed to load libcurl symbols");
        return -1;
    }

    void *curl = easy_init();
    if (!curl) {
        set_err(err, err_sz, "Failed to init HTTP client");
        return -1;
    }

    mem_buf buf;
    memset(&buf, 0, sizeof(buf));

    easy_setopt(curl, UP_OPT_URL, manifest_url);
    easy_setopt(curl, UP_OPT_USERAGENT, "MyLib-PocketBook/" MYLIB_VERSION);
    easy_setopt(curl, UP_OPT_FOLLOWLOCATION, 1L);
    easy_setopt(curl, UP_OPT_MAXREDIRS, 5L);
    easy_setopt(curl, UP_OPT_WRITEFUNCTION, mem_write_cb);
    easy_setopt(curl, UP_OPT_WRITEDATA, &buf);
    easy_setopt(curl, UP_OPT_CONNECTTIMEOUT, 10L);
    easy_setopt(curl, UP_OPT_TIMEOUT, 18L);
    easy_setopt(curl, UP_OPT_SSL_VERIFYPEER, 1L);
    easy_setopt(curl, UP_OPT_SSL_VERIFYHOST, 2L);
    easy_setopt(curl, UP_OPT_NOSIGNAL, 1L);
    easy_setopt(curl, UP_OPT_NOPROGRESS, 0L);
    easy_setopt(curl, UP_OPT_XFERINFOFUNC, check_cancel_cb);
    easy_setopt(curl, UP_OPT_XFERINFODATA, (void *)cancel_flag);

    int res = easy_perform(curl);
    long http_code = 0;
    if (easy_getinfo) easy_getinfo(curl, UP_INFO_RESPONSE_CODE, &http_code);
    easy_cleanup(curl);

    if (is_cancelled(cancel_flag)) {
        free(buf.data);
        set_err(err, err_sz, "Cancelled");
        return -2;
    }
    if (res != 0 || buf.overflow || !buf.data || buf.size == 0) {
        free(buf.data);
        set_err(err, err_sz, "Unable to reach update server");
        return -1;
    }
    if (http_code >= 400 || http_code == 0) {
        free(buf.data);
        char msg[96];
        snprintf(msg, sizeof(msg), "Server returned HTTP %ld", http_code);
        set_err(err, err_sz, msg);
        return -1;
    }

    int prc = parse_manifest_json(buf.data, out);
    free(buf.data);
    if (prc != 0) {
        set_err(err, err_sz, "Invalid update manifest");
        return -1;
    }

    format_now(out->checked_at);
    if (mylib_update_is_newer(out)) {
        mylib_update_save_cache(out);
    } else {
        mylib_update_clear_cache();
    }
    return 0;
}

static int copy_file_raw(const char *src, const char *dst)
{
    FILE *in = fopen(src, "rb");
    if (!in) return -1;
    FILE *out = fopen(dst, "wb");
    if (!out) {
        fclose(in);
        return -1;
    }
    uint8_t buf[8192];
    size_t n;
    int err = 0;
    while ((n = fread(buf, 1, sizeof(buf), in)) > 0) {
        if (fwrite(buf, 1, n, out) != n) {
            err = 1;
            break;
        }
    }
    if (ferror(in) || ferror(out)) err = 1;
    fclose(in);
    fclose(out);
    if (err) {
        unlink(dst);
        return -1;
    }
    chmod(dst, 0755);
    return 0;
}

int mylib_update_download_and_install(const mylib_update_info *info,
                                      mylib_update_progress_cb progress_cb,
                                      void *userdata,
                                      volatile int *cancel_flag,
                                      char *err,
                                      size_t err_sz)
{
    if (!info || !info->valid || !info->download_url[0]) {
        set_err(err, err_sz, "Invalid update info");
        return -1;
    }
    if (strncasecmp(info->download_url, "https://", 8) != 0) {
        set_err(err, err_sz, "Download URL must use HTTPS");
        return -1;
    }
    if (!info->sha256[0]) {
        set_err(err, err_sz, "Missing SHA-256 checksum in manifest");
        return -1;
    }

    void *lib = get_libcurl_cached();
    if (!lib) {
        set_err(err, err_sz, "libcurl not available");
        return -1;
    }

    typedef void *(*init_fn)(void);
    typedef int (*setopt_fn)(void *, int, ...);
    typedef int (*perform_fn)(void *);
    typedef int (*getinfo_fn)(void *, int, ...);
    typedef void (*cleanup_fn)(void *);

    init_fn easy_init = (init_fn)dlsym(lib, "curl_easy_init");
    setopt_fn easy_setopt = (setopt_fn)dlsym(lib, "curl_easy_setopt");
    perform_fn easy_perform = (perform_fn)dlsym(lib, "curl_easy_perform");
    getinfo_fn easy_getinfo = (getinfo_fn)dlsym(lib, "curl_easy_getinfo");
    cleanup_fn easy_cleanup = (cleanup_fn)dlsym(lib, "curl_easy_cleanup");

    if (!easy_init || !easy_setopt || !easy_perform || !easy_cleanup) {
        set_err(err, err_sz, "Failed to load libcurl symbols");
        return -1;
    }

    FILE *fp = fopen(MYLIB_APP_NEW_PATH, "wb");
    if (!fp) {
        set_err(err, err_sz, "Cannot write update file");
        return -1;
    }
    setvbuf(fp, NULL, _IOFBF, 32768);

    void *curl = easy_init();
    if (!curl) {
        fclose(fp);
        unlink(MYLIB_APP_NEW_PATH);
        set_err(err, err_sz, "Failed to init HTTP client");
        return -1;
    }

    dl_ctx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.fp = fp;
    ctx.expected = info->size;
    ctx.cancel_flag = cancel_flag;
    ctx.progress_cb = progress_cb;
    ctx.userdata = userdata;
    ctx.last_pct = -1;

    easy_setopt(curl, UP_OPT_URL, info->download_url);
    easy_setopt(curl, UP_OPT_USERAGENT, "MyLib-PocketBook/" MYLIB_VERSION);
    easy_setopt(curl, UP_OPT_FOLLOWLOCATION, 1L);
    easy_setopt(curl, UP_OPT_MAXREDIRS, 5L);
    easy_setopt(curl, UP_OPT_WRITEFUNCTION, file_write_cb);
    easy_setopt(curl, UP_OPT_WRITEDATA, &ctx);
    easy_setopt(curl, UP_OPT_CONNECTTIMEOUT, 15L);
    easy_setopt(curl, UP_OPT_TIMEOUT, 120L);
    easy_setopt(curl, UP_OPT_SSL_VERIFYPEER, 1L);
    easy_setopt(curl, UP_OPT_SSL_VERIFYHOST, 2L);
    easy_setopt(curl, UP_OPT_NOSIGNAL, 1L);
    easy_setopt(curl, UP_OPT_NOPROGRESS, 0L);
    easy_setopt(curl, UP_OPT_XFERINFOFUNC, xfer_progress_cb);
    easy_setopt(curl, UP_OPT_XFERINFODATA, &ctx);

    int res = easy_perform(curl);
    long http_code = 0;
    if (easy_getinfo) easy_getinfo(curl, UP_INFO_RESPONSE_CODE, &http_code);
    easy_cleanup(curl);
    fflush(fp);
    fsync(fileno(fp));
    fclose(fp);

    if (is_cancelled(cancel_flag)) {
        unlink(MYLIB_APP_NEW_PATH);
        set_err(err, err_sz, "Update cancelled");
        return -2;
    }
    if (res != 0 || (http_code >= 400 || http_code == 0)) {
        unlink(MYLIB_APP_NEW_PATH);
        set_err(err, err_sz, "Download failed");
        return -1;
    }

    if (progress_cb) progress_cb(1, 100, ctx.written, info->size > 0 ? info->size : ctx.written, userdata);

    char actual_sha[65];
    long long actual_size = 0;
    if (mylib_update_file_sha256(MYLIB_APP_NEW_PATH, actual_sha, &actual_size) != 0) {
        unlink(MYLIB_APP_NEW_PATH);
        set_err(err, err_sz, "Failed to verify downloaded file");
        return -1;
    }
    if (info->size > 0 && actual_size != info->size) {
        unlink(MYLIB_APP_NEW_PATH);
        set_err(err, err_sz, "File size mismatch");
        return -1;
    }
    if (info->sha256[0] && strcasecmp(actual_sha, info->sha256) != 0) {
        unlink(MYLIB_APP_NEW_PATH);
        set_err(err, err_sz, "SHA-256 checksum mismatch");
        return -1;
    }

    if (progress_cb) progress_cb(2, 100, actual_size, actual_size, userdata);

    /* Backup current binary (best effort) */
    copy_file_raw(MYLIB_APP_PATH, MYLIB_APP_BAK_PATH);

    /* /mnt/ext1 on PocketBook is typically FAT32/exFAT where chmod() may return EPERM/ENOTSUP.
       Treat chmod as best-effort so updates succeed on both POSIX and FAT/exFAT storage. */
    if (chmod(MYLIB_APP_NEW_PATH, 0755) != 0) {
        int ch_err = errno;
        if (ch_err != EPERM && ch_err != ENOTSUP && ch_err != EOPNOTSUPP && ch_err != EINVAL) {
            unlink(MYLIB_APP_NEW_PATH);
            set_err(err, err_sz, "Failed to set execute permission");
            return -1;
        }
    }
    if (rename(MYLIB_APP_NEW_PATH, MYLIB_APP_PATH) != 0) {
        unlink(MYLIB_APP_NEW_PATH);
        set_err(err, err_sz, "Failed to replace MyLib.app");
        return -1;
    }

    mylib_update_clear_cache();
    return 0;
}

int mylib_update_restart_app(void)
{
    execl(MYLIB_APP_PATH, MYLIB_APP_PATH, (char *)NULL);
    return -1;
}
