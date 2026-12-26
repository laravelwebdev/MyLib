#ifndef MYLIB_SYNOPSIS_H
#define MYLIB_SYNOPSIS_H

#include <cctype>
#include <cstdio>
#include <string>
#include <sys/stat.h>
#include "config.h"
#include "inkview_api.h"

static inline std::string strip_html_entities(const std::string &in) {
    std::string out;
    out.reserve(in.size());
    bool in_tag = false;
    for (size_t i = 0; i < in.size(); ++i) {
        char c = in[i];
        if (c == '<') {
            in_tag = true;
            if (!out.empty() && out.back() != ' ' && out.back() != '\n') out.push_back(' ');
            continue;
        }
        if (c == '>') {
            in_tag = false;
            continue;
        }
        if (in_tag) continue;
        if (c == '&') {
            size_t semi = in.find(';', i);
            if (semi != std::string::npos && semi - i <= 8) {
                std::string ent = in.substr(i + 1, semi - i - 1);
                if (ent == "amp") out.push_back('&');
                else if (ent == "lt") out.push_back('<');
                else if (ent == "gt") out.push_back('>');
                else if (ent == "quot") out.push_back('"');
                else if (ent == "apos" || ent == "#39" || ent == "#x27") out.push_back('\'');
                else if (ent == "nbsp") out.push_back(' ');
                else if (ent == "#8217" || ent == "#8216") out.push_back('\'');
                else if (ent == "#8220" || ent == "#8221") out.push_back('"');
                else if (ent == "#8211" || ent == "#8212") out.push_back('-');
                i = semi;
                continue;
            }
        }
        if (c == '\r' || c == '\n' || c == '\t') c = ' ';
        if (c == ' ' && (!out.empty() && out.back() == ' ')) continue;
        out.push_back(c);
    }
    while (!out.empty() && out.front() == ' ') out.erase(out.begin());
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

static inline std::string extract_epub_synopsis(const std::string &path) {
    if (path.empty() || path.size() < 5) return "";
    std::string up(path);
    for (char &c : up) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    if (up.substr(up.size() - 5) != ".EPUB") return "";
    struct stat st{};
    if (stat(path.c_str(), &st) != 0) return "";

    std::string escaped;
    escaped.reserve(path.size() + 8);
    for (char c : path) {
        if (c == '\'') escaped += "'\\''";
        else escaped.push_back(c);
    }
    std::string cmd = "unzip -p '" + escaped + "' '*.opf' 2>/dev/null";
    FILE *fp = popen(cmd.c_str(), "r");
    if (!fp) return "";
    std::string xml;
    char buf[4096];
    size_t n = 0;
    while ((n = std::fread(buf, 1, sizeof(buf), fp)) > 0 && xml.size() < 262144) {
        xml.append(buf, n);
    }
    pclose(fp);
    if (xml.empty()) return "";

    size_t p1 = xml.find("<dc:description");
    if (p1 == std::string::npos) p1 = xml.find("<description");
    if (p1 == std::string::npos) return "";
    size_t gt = xml.find('>', p1);
    if (gt == std::string::npos) return "";
    size_t p2 = xml.find("</dc:description", gt);
    if (p2 == std::string::npos) p2 = xml.find("</description", gt);
    if (p2 == std::string::npos || p2 <= gt + 1) return "";

    return strip_html_entities(xml.substr(gt + 1, p2 - gt - 1));
}

static inline std::string query_db_description(long long book_id) {
    sqlite3 *db = nullptr;
    if (sqlite3_open_v2(MYLIB_EXPLORER_DB, &db, SQLITE_OPEN_READONLY, nullptr) != 0 || !db) {
        if (db) sqlite3_close(db);
        return "";
    }
    sqlite3_busy_timeout(db, 2000);
    std::string result;
    char sql[160];
    std::snprintf(sql, sizeof(sql), "SELECT IFNULL(description,'') FROM books_impl WHERE id = %lld LIMIT 1", book_id);
    sqlite3_stmt *stmt = nullptr;
    if (sqlite3_prepare_v2(db, sql, -1, &stmt, nullptr) == 0 && stmt) {
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            const unsigned char *txt = sqlite3_column_text(stmt, 0);
            if (txt && txt[0]) {
                result = strip_html_entities(reinterpret_cast<const char *>(txt));
            }
        }
        sqlite3_finalize(stmt);
    }
    sqlite3_close(db);
    return result;
}

#endif /* MYLIB_SYNOPSIS_H */
