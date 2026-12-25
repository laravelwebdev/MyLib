#ifndef MYLIB_TEXT_LAYOUT_H
#define MYLIB_TEXT_LAYOUT_H

#include <algorithm>
#include <cctype>
#include <string>
#include <vector>
#include "inkview_api.h"

static inline std::vector<std::vector<std::string>> wrap_words_into_lines(const std::string &text, int max_w) {
    std::vector<std::vector<std::string>> lines;
    std::vector<std::string> cur;
    int cur_w = 0;
    int sp_w = StringWidth(" ");
    if (sp_w < 4) sp_w = 8;

    size_t i = 0, n = text.size();
    while (i < n) {
        while (i < n && std::isspace(static_cast<unsigned char>(text[i]))) ++i;
        if (i >= n) break;
        size_t j = i;
        while (j < n && !std::isspace(static_cast<unsigned char>(text[j]))) ++j;
        std::string word = text.substr(i, j - i);
        i = j;

        int ww = StringWidth(word.c_str());
        int need = cur.empty() ? ww : (cur_w + sp_w + ww);
        if (!cur.empty() && need > max_w) {
            lines.push_back(std::move(cur));
            cur.clear();
            cur.push_back(std::move(word));
            cur_w = ww;
        } else {
            if (!cur.empty()) cur_w += sp_w;
            cur_w += ww;
            cur.push_back(std::move(word));
        }
    }
    if (!cur.empty()) lines.push_back(std::move(cur));
    return lines;
}

static inline void draw_justified_lines(int x, int y, int w, int line_h,
                                        const std::vector<std::vector<std::string>> &lines,
                                        int start_line, int visible_lines) {
    int sp_w = StringWidth(" ");
    if (sp_w < 4) sp_w = 8;
    int total = static_cast<int>(lines.size());
    int end_line = std::min(total, start_line + visible_lines);
    for (int li = start_line; li < end_line; ++li) {
        const auto &words = lines[li];
        int ly = y + (li - start_line) * line_h;
        if (words.empty()) continue;
        bool is_last = (li + 1 == total);
        if (is_last || words.size() == 1) {
            std::string joined;
            for (size_t k = 0; k < words.size(); ++k) {
                if (k > 0) joined.push_back(' ');
                joined += words[k];
            }
            DrawString(x, ly, joined.c_str());
        } else {
            int words_w = 0;
            for (const auto &wd : words) words_w += StringWidth(wd.c_str());
            int gaps = static_cast<int>(words.size()) - 1;
            int extra = w - words_w;
            if (extra < gaps * sp_w || extra > w / 2) {
                std::string joined;
                for (size_t k = 0; k < words.size(); ++k) {
                    if (k > 0) joined.push_back(' ');
                    joined += words[k];
                }
                DrawString(x, ly, joined.c_str());
            } else {
                int cx = x;
                int base_gap = extra / gaps;
                int rem = extra % gaps;
                for (size_t k = 0; k < words.size(); ++k) {
                    DrawString(cx, ly, words[k].c_str());
                    cx += StringWidth(words[k].c_str()) + base_gap + (static_cast<int>(k) < rem ? 1 : 0);
                }
            }
        }
    }
}

#endif /* MYLIB_TEXT_LAYOUT_H */
