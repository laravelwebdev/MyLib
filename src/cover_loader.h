#ifndef MYLIB_COVER_LOADER_H
#define MYLIB_COVER_LOADER_H

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <string>
#include <sys/stat.h>
#include <unordered_map>
#include <vector>
#include "config.h"
#include "inkview_api.h"

static std::unordered_map<std::string, std::unordered_map<std::string, std::string>> g_cover_dir_index;

static inline void clear_cover_dir_cache() {
    g_cover_dir_index.clear();
}

static inline bool try_dir_prefix(const char *dir, const std::string &key, char *out, size_t out_sz) {
    if (key.empty()) return false;
    struct stat st{};
    static const char *exts[3] = {".png", ".jpg", ".jpeg"};
    for (const char *ext : exts) {
        std::snprintf(out, out_sz, "%s/%s%s", dir, key.c_str(), ext);
        if (stat(out, &st) == 0) return true;
    }
    auto it = g_cover_dir_index.find(dir);
    if (it == g_cover_dir_index.end()) {
        std::unordered_map<std::string, std::string> idx;
        DIR *dp = opendir(dir);
        if (dp) {
            struct dirent *ent = nullptr;
            while ((ent = readdir(dp)) != nullptr) {
                if (ent->d_name[0] == '.') continue;
                std::string name(ent->d_name);
                size_t sep = name.find_first_of("_.");
                std::string stem = (sep == std::string::npos) ? name : name.substr(0, sep);
                if (!stem.empty()) idx.emplace(std::move(stem), name);
                if (sep != std::string::npos) idx.emplace(name, std::move(name));
            }
            closedir(dp);
        }
        it = g_cover_dir_index.emplace(dir, std::move(idx)).first;
    }
    auto fit = it->second.find(key);
    if (fit != it->second.end()) {
        std::snprintf(out, out_sz, "%s/%s", dir, fit->second.c_str());
        return true;
    }
    return false;
}

static inline int sample_cover_gray(const unsigned char *row, int sx, int bpp) {
    if (bpp == 1) return row[sx];
    const unsigned char *p = row + sx * bpp;
    // Handles 24-bit RGB/BGR and 32-bit XRGB/ARGB (avoids treating XRGB alpha=0 as transparent)
    return (p[2] * 77 + p[1] * 150 + p[0] * 29) >> 8;
}

static inline ibitmap *scale_cover_fill_8bit(ibitmap *src, int dst_w, int dst_h, bool free_src = true) {
    if (!src || src->width == 0 || src->height == 0 || dst_w <= 0 || dst_h <= 0) return free_src ? src : nullptr;
    if (src->depth != 8 && src->depth != 24 && src->depth != 32) return free_src ? src : nullptr;
    int bpp = src->depth / 8;
    int sw = src->width;
    int sh = src->height;
    int min_stride = sw * bpp;
    int sstride = (src->scanline >= min_stride) ? src->scanline : min_stride;
    if (free_src && src->depth == 8 && sw == dst_w && sh == dst_h) return src;

    // Fit full height (never crop top/bottom):
    // - narrower image: scale full height, center horizontally with white padding left & right
    // - wider image: scale full height, center-crop left & right equally
    int crop_x = 0, crop_w = sw;
    int draw_x = 0, draw_w = dst_w;
    long long lhs = static_cast<long long>(sw) * dst_h;
    long long rhs = static_cast<long long>(sh) * dst_w;
    if (lhs > rhs) {
        // Wider than target box: crop left & right equally
        crop_w = static_cast<int>(rhs / dst_h);
        if (crop_w < 1) crop_w = 1;
        crop_x = (sw - crop_w) / 2;
    } else if (lhs < rhs) {
        // Narrower/taller than target box: pad white left & right equally
        draw_w = static_cast<int>(lhs / sh);
        if (draw_w < 1) draw_w = 1;
        draw_x = (dst_w - draw_w) / 2;
    }

    size_t out_bytes = 8 + static_cast<size_t>(dst_w) * static_cast<size_t>(dst_h) + 16;
    ibitmap *dst = static_cast<ibitmap *>(std::calloc(1, out_bytes));
    if (!dst) return free_src ? src : nullptr;
    dst->width = static_cast<unsigned short>(dst_w);
    dst->height = static_cast<unsigned short>(dst_h);
    dst->depth = 8;
    dst->scanline = static_cast<unsigned short>(dst_w);

    // Fill canvas with pure white so left/right margins are clean
    std::memset(dst->data, 0xFF, static_cast<size_t>(dst_w) * static_cast<size_t>(dst_h));

    const unsigned char *sdata = src->data;
    unsigned char *ddata = dst->data;
    const unsigned int sy_step = static_cast<unsigned int>((static_cast<long long>(sh) * 65536LL) / dst_h);
    const unsigned int sx_step = static_cast<unsigned int>((static_cast<long long>(crop_w) * 65536LL) / draw_w);
    const unsigned int sx_base = static_cast<unsigned int>(crop_x) << 16;
    unsigned int sy_acc = 0;
    for (int dy = 0; dy < dst_h; ++dy, sy_acc += sy_step) {
        int sy0 = static_cast<int>(sy_acc >> 16);
        int fy = static_cast<int>((sy_acc >> 8) & 255U);
        if (sy0 >= sh) sy0 = sh - 1;
        int sy1 = (sy0 + 1 < sh) ? sy0 + 1 : sy0;
        const unsigned char *row0 = sdata + sy0 * sstride;
        const unsigned char *row1 = sdata + sy1 * sstride;
        unsigned char *drow = ddata + dy * dst_w;
        unsigned int sx_acc = sx_base;
        for (int dx = 0; dx < draw_w; ++dx, sx_acc += sx_step) {
            int sx0 = static_cast<int>(sx_acc >> 16);
            int fx = static_cast<int>((sx_acc >> 8) & 255U);
            if (sx0 >= sw) sx0 = sw - 1;
            int sx1 = (sx0 + 1 < sw) ? sx0 + 1 : sx0;
            int g00 = sample_cover_gray(row0, sx0, bpp);
            int g01 = sample_cover_gray(row0, sx1, bpp);
            int g10 = sample_cover_gray(row1, sx0, bpp);
            int g11 = sample_cover_gray(row1, sx1, bpp);
            int top = g00 * (256 - fx) + g01 * fx;
            int bot = g10 * (256 - fx) + g11 * fx;
            drow[draw_x + dx] = static_cast<unsigned char>((top * (256 - fy) + bot * fy) >> 16);
        }
        // Seamless clamp-to-edge fill for left & right margins (averages 2 edge px to soften JPEG ringing)
        if (draw_x > 0) {
            unsigned char lc = (draw_w >= 2)
                ? static_cast<unsigned char>((drow[draw_x] + drow[draw_x + 1]) >> 1)
                : drow[draw_x];
            std::memset(drow, lc, static_cast<size_t>(draw_x));
        }
        int right_start = draw_x + draw_w;
        if (right_start < dst_w) {
            unsigned char rc = (draw_w >= 2)
                ? static_cast<unsigned char>((drow[right_start - 1] + drow[right_start - 2]) >> 1)
                : drow[right_start - 1];
            std::memset(drow + right_start, rc, static_cast<size_t>(dst_w - right_start));
        }
    }
    if (free_src) std::free(src);
    return dst;
}

static inline ibitmap *load_image_file(const char *path, int tw, int th) {
    std::string lp(path);
    for (char &c : lp) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    ibitmap *res = nullptr;
    if (lp.size() >= 4 && lp.substr(lp.size() - 4) == ".PNG") {
        ibitmap *raw = LoadPNGToFormat(path, 0);
        res = scale_cover_fill_8bit(raw, tw, th);
    } else if ((lp.size() >= 4 && lp.substr(lp.size() - 4) == ".JPG") ||
               (lp.size() >= 5 && lp.substr(lp.size() - 5) == ".JPEG")) {
        ibitmap *raw = LoadJPEG(path, 1);
        res = scale_cover_fill_8bit(raw, tw, th);
    } else {
        ibitmap *raw = LoadBitmap(path);
        res = scale_cover_fill_8bit(raw, tw, th);
    }
    return res;
}

static inline ibitmap *find_cached_cover(const std::string &hash, const std::string &rid,
                                         int storage_id, int tw, int th) {
    struct stat st{};
    char path[384];
    if (!hash.empty()) {
        int sids[4] = {1, storage_id, 2, 0};
        for (int si = 0; si < 4; ++si) {
            int sid = sids[si];
            bool dup = false;
            for (int pj = 0; pj < si; ++pj) {
                if (sids[pj] == sid) { dup = true; break; }
            }
            if (dup) continue;
            std::snprintf(path, sizeof(path), MYLIB_COVER_HASH_DIR "/%d%s.png", sid, hash.c_str());
            if (stat(path, &st) == 0) return load_image_file(path, tw, th);
        }
        static const char *ctrl_dirs[2] = {
            "/mnt/ext1/system/cache/controlled/desktop/1",
            "/mnt/ext1/system/cache/controlled/desktop/2",
        };
        const char *pref1 = (tw > 300) ? "_674x1016.png" : "_436x656.png";
        const char *pref2 = (tw > 300) ? "_436x656.png" : "_674x1016.png";
        for (const char *d : ctrl_dirs) {
            std::snprintf(path, sizeof(path), "%s/%s%s", d, hash.c_str(), pref1);
            if (stat(path, &st) == 0) return load_image_file(path, tw, th);
            std::snprintf(path, sizeof(path), "%s/%s%s", d, hash.c_str(), pref2);
            if (stat(path, &st) == 0) return load_image_file(path, tw, th);
        }
        static const char *cc_hash_dirs[3] = {
            MYLIB_COVER_HASH_DIR,
            "/mnt/ext1/system/cover_chache",
            "/mnt/ext1/system/cache/controlled/desktop/1",
        };
        for (const char *d : cc_hash_dirs) {
            if (try_dir_prefix(d, hash, path, sizeof(path))) return load_image_file(path, tw, th);
        }
    }
    if (!rid.empty()) {
        static const char *cc_rid_dirs[2] = {
            "/mnt/ext1/system/cover_chache/by_resource_id",
            "/mnt/ext1/system/cover_chache",
        };
        for (const char *d : cc_rid_dirs) {
            if (try_dir_prefix(d, rid, path, sizeof(path))) return load_image_file(path, tw, th);
        }
    }
    return nullptr;
}

#endif /* MYLIB_COVER_LOADER_H */
