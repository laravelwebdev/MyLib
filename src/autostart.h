#ifndef MYLIB_AUTOSTART_H
#define MYLIB_AUTOSTART_H

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <signal.h>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>
#include "config.h"

extern "C" int mylib_tracker_run(void);

static inline std::string mylib_read_file(const char *path, size_t max_bytes) {
    FILE *f = std::fopen(path, "rb");
    if (!f) return "";
    std::fseek(f, 0, SEEK_END);
    long sz = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (sz <= 0 || static_cast<size_t>(sz) > max_bytes) {
        std::fclose(f);
        return "";
    }
    std::string raw(static_cast<size_t>(sz), '\0');
    if (std::fread(&raw[0], 1, static_cast<size_t>(sz), f) != static_cast<size_t>(sz)) {
        std::fclose(f);
        return "";
    }
    std::fclose(f);
    return raw;
}

static inline bool mylib_write_file_atomic(const char *path, const std::string &data, int mode) {
    std::string tmp = std::string(path) + ".mylib-tmp." + std::to_string(static_cast<long>(getpid()));
    FILE *tf = std::fopen(tmp.c_str(), "wb");
    if (!tf) return false;
    bool ok = (std::fwrite(data.data(), 1, data.size(), tf) == data.size());
    if (ok && std::fflush(tf) != 0) ok = false;
    if (ok && fsync(fileno(tf)) != 0) ok = false;
    if (std::fclose(tf) != 0) ok = false;
    if (!ok) {
        std::remove(tmp.c_str());
        return false;
    }
    if (mode > 0) chmod(tmp.c_str(), static_cast<mode_t>(mode));
    if (std::rename(tmp.c_str(), path) != 0) {
        std::remove(tmp.c_str());
        return false;
    }
    return true;
}

static inline std::vector<std::string> mylib_split_lines(const std::string &text) {
    std::vector<std::string> lines;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t nl = text.find('\n', pos);
        if (nl == std::string::npos) nl = text.size();
        std::string line = text.substr(pos, nl - pos);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.empty()) lines.push_back(std::move(line));
        pos = nl + 1;
    }
    return lines;
}

static inline bool mylib_line_starts_ext(const std::string &line, const std::string &ext) {
    if (line.size() <= ext.size() || line[ext.size()] != ':') return false;
    for (size_t i = 0; i < ext.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(line[i])) !=
            std::tolower(static_cast<unsigned char>(ext[i]))) {
            return false;
        }
    }
    return true;
}

static inline std::string mylib_find_ext_entry(const std::vector<std::string> &lines, const std::string &ext) {
    for (const auto &line : lines) {
        if (mylib_line_starts_ext(line, ext)) return line;
    }
    return "";
}

static inline std::string mylib_upper_str(const std::string &s) {
    std::string out = s;
    for (char &c : out) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return out;
}

static inline std::string mylib_with_handler_first(const std::string &entry, const std::string &ext, const char *self_name) {
    std::vector<std::string> fields;
    size_t pos = 0;
    while (true) {
        size_t colon = entry.find(':', pos);
        if (colon == std::string::npos) {
            fields.push_back(entry.substr(pos));
            break;
        }
        fields.push_back(entry.substr(pos, colon - pos));
        pos = colon + 1;
    }
    if (entry.empty() || fields.size() < 5) {
        std::string up = mylib_upper_str(ext);
        fields = {ext, "@" + up + "_file", "1", "", "ICON_" + up};
    }

    std::vector<std::string> apps;
    size_t apos = 0;
    while (apos <= fields[3].size()) {
        size_t comma = fields[3].find(',', apos);
        std::string item = (comma == std::string::npos)
            ? fields[3].substr(apos)
            : fields[3].substr(apos, comma - apos);
        if (!item.empty() && item != self_name) {
            apps.push_back(std::move(item));
        }
        if (comma == std::string::npos) break;
        apos = comma + 1;
    }

    std::string joined = self_name;
    for (const auto &a : apps) {
        joined += ',';
        joined += a;
    }
    fields[3] = std::move(joined);

    std::string out;
    for (size_t i = 0; i < fields.size(); ++i) {
        if (i > 0) out += ':';
        out += fields[i];
    }
    return out;
}

static inline void ensure_mylib_registered() {
    const char *view_path = "/mnt/ext1/system/config/desktop/view.json";
    const char *bak_path  = "/mnt/ext1/system/config/desktop/view.json.mylib-backup";

    std::string raw = mylib_read_file(view_path, 2 * 1024 * 1024);
    if (raw.empty()) return;

    if (raw.find("\"U_mylib\"") != std::string::npos) return;

    FILE *bf = std::fopen(bak_path, "rb");
    if (bf) {
        std::fclose(bf);
    } else {
        bf = std::fopen(bak_path, "wb");
        if (bf) {
            std::fwrite(raw.data(), 1, raw.size(), bf);
            std::fclose(bf);
        }
    }

    size_t apps_key = raw.find("\"applications\"");
    if (apps_key == std::string::npos) return;
    size_t apps_colon = raw.find(':', apps_key + 14);
    if (apps_colon == std::string::npos) return;
    size_t apps_brace = raw.find('{', apps_colon);
    if (apps_brace == std::string::npos) return;
    size_t next_non_ws = raw.find_first_not_of(" \t\r\n", apps_brace + 1);
    bool apps_empty = (next_non_ws != std::string::npos && raw[next_non_ws] == '}');
    const std::string entry = std::string(
        "\n    \"U_mylib\": {\n"
        "      \"path\": \"" MYLIB_APP_PATH "\",\n"
        "      \"title\": \"MyLib\",\n"
        "      \"icon\": { \"path\": \"applications/icons/mylib.bmp\" },\n"
        "      \"focused_icon\": { \"path\": \"applications/icons/mylib_f.bmp\" }\n"
        "    }") + (apps_empty ? "\n" : ",");
    raw.insert(apps_brace + 1, entry);

    size_t view_key = raw.find("\"view\"");
    if (view_key != std::string::npos) {
        size_t groups_key = raw.find("\"groups\"", view_key);
        if (groups_key != std::string::npos) {
            size_t g_apps = raw.find("\"apps\"", groups_key);
            if (g_apps != std::string::npos) {
                size_t arr_open = raw.find('[', g_apps);
                if (arr_open != std::string::npos) {
                    size_t arr_close = raw.find(']', arr_open);
                    if (arr_close != std::string::npos) {
                        std::string between = raw.substr(arr_open + 1, arr_close - arr_open - 1);
                        bool empty = (between.find('"') == std::string::npos);
                        raw.insert(arr_close, empty ? "\"U_mylib\"" : ", \"U_mylib\"");
                    }
                }
            }
        }
    }

    mylib_write_file_atomic(view_path, raw, 0);
}

static inline void ensure_tracker_autostart() {
    const char *handler_dir  = "/mnt/ext1/system/bin";
    const char *handler_name = "mylib-handler.app";
    const char *handler_path = "/mnt/ext1/system/bin/mylib-handler.app";
    const char *sys_ext      = "/ebrmain/config/extensions.cfg";
    const char *usr_ext      = "/mnt/ext1/system/config/extensions.cfg";
    const char *bak_ext      = "/mnt/ext1/system/config/extensions.cfg.mylib-backup";

    mkdir(handler_dir, 0755);

    static const std::string script =
        "#!/bin/sh\n"
        "# MyLib autostart v2\n"
        "self=\"mylib-handler.app\"\n"
        "app=\"" MYLIB_APP_PATH "\"\n"
        "pidfile=\"" MYLIB_TRACKER_PIDFILE "\"\n"
        "sys_cfg=\"/ebrmain/config/extensions.cfg\"\n"
        "user_cfg=\"/mnt/ext1/system/config/extensions.cfg\"\n"
        "START_DELAY=45\n"
        "\n"
        "DPID=$(cat \"$pidfile\" 2>/dev/null)\n"
        "DCMD=''\n"
        "[ -n \"$DPID\" ] && [ -r \"/proc/$DPID/cmdline\" ] \\\n"
        "    && DCMD=$(tr -d '\\000' < \"/proc/$DPID/cmdline\" 2>/dev/null)\n"
        "case \"$DCMD\" in\n"
        "    *MyLib*--daemon*) DAEMON_UP=1 ;;\n"
        "    *)                DAEMON_UP=0 ;;\n"
        "esac\n"
        "\n"
        "if [ \"$DAEMON_UP\" != 1 ] && [ -x \"$app\" ]; then\n"
        "    lockdir=\"/tmp/mylib-daemon-start.lock\"\n"
        "    if [ -d \"$lockdir\" ]; then\n"
        "        now=$(date +%s 2>/dev/null || echo 0)\n"
        "        lts=$(cat \"$lockdir/ts\" 2>/dev/null || echo 0)\n"
        "        case \"$now:$lts\" in\n"
        "            [0-9]*:[0-9]*) [ $((now - lts)) -gt 120 ] && { rm -f \"$lockdir/ts\" 2>/dev/null; rmdir \"$lockdir\" 2>/dev/null; } ;;\n"
        "            *) rm -f \"$lockdir/ts\" 2>/dev/null; rmdir \"$lockdir\" 2>/dev/null ;;\n"
        "        esac\n"
        "    fi\n"
        "    if mkdir \"$lockdir\" 2>/dev/null; then\n"
        "        date +%s > \"$lockdir/ts\" 2>/dev/null\n"
        "        if command -v setsid >/dev/null 2>&1; then\n"
        "            (trap \"rm -f '$lockdir/ts' 2>/dev/null; rmdir '$lockdir' 2>/dev/null\" EXIT; sleep \"$START_DELAY\"; setsid \"$app\" --daemon </dev/null >/dev/null 2>&1) &\n"
        "        else\n"
        "            (trap \"rm -f '$lockdir/ts' 2>/dev/null; rmdir '$lockdir' 2>/dev/null\" EXIT; sleep \"$START_DELAY\"; \"$app\" --daemon </dev/null >/dev/null 2>&1) &\n"
        "        fi\n"
        "    fi\n"
        "fi\n"
        "\n"
        "find_app() {\n"
        "    for dir in /ebrmain/bin /mnt/ext1/system/bin /mnt/ext1/applications; do\n"
        "        [ -x \"$dir/$1\" ] && { echo \"$dir/$1\"; return 0; }\n"
        "    done\n"
        "    return 1\n"
        "}\n"
        "\n"
        "book=\"$1\"\n"
        "ext=$(printf '%s' \"${book##*.}\" | tr 'A-Z' 'a-z')\n"
        "case \"$ext\" in *[!a-z0-9]*) ext=\"\" ;; esac\n"
        "reader=\"\"\n"
        "\n"
        "for table in \"$user_cfg\" \"$sys_cfg\"; do\n"
        "    [ -n \"$ext\" ] || break\n"
        "    line=$(grep -i \"^${ext}:\" \"$table\" 2>/dev/null | head -n 1)\n"
        "    [ -z \"$line\" ] && continue\n"
        "    IFS=,\n"
        "    for name in $(printf '%s' \"$line\" | cut -d: -f4); do\n"
        "        [ \"$name\" = \"$self\" ] && continue\n"
        "        reader=$(find_app \"$name\") && break\n"
        "        case \"$name\" in\n"
        "            *_with_*) reader=$(find_app \"${name%%_with_*}.app\") && break ;;\n"
        "        esac\n"
        "    done\n"
        "    unset IFS\n"
        "    [ -n \"$reader\" ] && break\n"
        "done\n"
        "\n"
        "if [ -z \"$reader\" ]; then\n"
        "    for cand in \\\n"
        "        /ebrmain/bin/eink-reader.app \\\n"
        "        /ebrmain/bin/eink-reader_with_blink.app \\\n"
        "        /ebrmain/bin/eink-reader_with_rmsdk.app \\\n"
        "        /ebrmain/bin/reader.app\n"
        "    do\n"
        "        if [ -x \"$cand\" ]; then\n"
        "            reader=\"$cand\"\n"
        "            break\n"
        "        fi\n"
        "    done\n"
        "fi\n"
        "\n"
        "[ -n \"$reader\" ] && exec \"$reader\" \"$@\"\n"
        "exit 1\n";

    std::string cur_script = mylib_read_file(handler_path, 64 * 1024);
    if (cur_script != script) {
        mylib_write_file_atomic(handler_path, script, 0755);
    }

    std::string user_raw = mylib_read_file(usr_ext, 512 * 1024);
    std::string sys_raw  = mylib_read_file(sys_ext, 512 * 1024);
    std::vector<std::string> user_lines = mylib_split_lines(user_raw);
    std::vector<std::string> sys_lines  = mylib_split_lines(sys_raw);

    std::vector<std::string> target_formats = {"epub", "fb2", "pdf"};
    static const char *other_formats[] = {
        "fb3", "fbz", "zip", "djvu", "djv", "txt", "rtf", "doc", "docx",
        "html", "htm", "chm", "mobi", "prc", "azw", "azw3", "pdb", "tcr",
        "oeb", "cbz", "cbr", "cbt"
    };
    for (const char *ext : other_formats) {
        if (!mylib_find_ext_entry(user_lines, ext).empty() ||
            !mylib_find_ext_entry(sys_lines, ext).empty()) {
            target_formats.emplace_back(ext);
        }
    }

    bool changed = false;
    for (const auto &ext : target_formats) {
        std::string existing = mylib_find_ext_entry(user_lines, ext);
        bool from_user = !existing.empty();
        if (!from_user) {
            existing = mylib_find_ext_entry(sys_lines, ext);
        }
        std::string patched = mylib_with_handler_first(existing, ext, handler_name);
        if (from_user) {
            for (auto &line : user_lines) {
                if (mylib_line_starts_ext(line, ext)) {
                    if (line != patched) {
                        line = patched;
                        changed = true;
                    }
                    break;
                }
            }
        } else {
            user_lines.push_back(std::move(patched));
            changed = true;
        }
    }

    if (changed) {
        FILE *bf = std::fopen(bak_ext, "rb");
        if (bf) {
            std::fclose(bf);
        } else {
            const std::string &orig = !user_raw.empty() ? user_raw : sys_raw;
            if (!orig.empty()) {
                bf = std::fopen(bak_ext, "wb");
                if (bf) {
                    std::fwrite(orig.data(), 1, orig.size(), bf);
                    std::fclose(bf);
                }
            }
        }
        std::string out;
        for (const auto &line : user_lines) {
            out += line;
            out += '\n';
        }
        mylib_write_file_atomic(usr_ext, out, 0644);
    }

    bool daemon_alive = false;
    long stale_pid = 0;
    if (FILE *pf = std::fopen(MYLIB_TRACKER_PIDFILE, "r")) {
        long pid = 0;
        if (std::fscanf(pf, "%ld", &pid) == 1 && pid > 0 && kill(static_cast<pid_t>(pid), 0) == 0) {
            char cmd_path[64];
            std::snprintf(cmd_path, sizeof(cmd_path), "/proc/%ld/cmdline", pid);
            if (FILE *cf = std::fopen(cmd_path, "rb")) {
                char cmdline[512] = "";
                size_t n = std::fread(cmdline, 1, sizeof(cmdline), cf);
                std::fclose(cf);
                const char *arg1 = static_cast<const char *>(std::memchr(cmdline, '\0', n));
                static const char expected[] = "--daemon";
                size_t rem = arg1 ? n - static_cast<size_t>(arg1 + 1 - cmdline) : 0;
                if (rem >= sizeof(expected) && std::memcmp(arg1 + 1, expected, sizeof(expected)) == 0) {
                    // Restart daemon automatically if MyLib.app binary was replaced on disk
                    char exe_path[64];
                    char exe_target[512] = "";
                    std::snprintf(exe_path, sizeof(exe_path), "/proc/%ld/exe", pid);
                    ssize_t elen = readlink(exe_path, exe_target, sizeof(exe_target) - 1);
                    struct stat cur_st{};
                    struct stat app_st{};
                    bool binary_replaced = false;
                    if (elen > 0) {
                        exe_target[elen] = '\0';
                        if (std::strstr(exe_target, " (deleted)") != nullptr) {
                            binary_replaced = true;
                        } else if (stat(exe_target, &cur_st) == 0 && stat(MYLIB_APP_PATH, &app_st) == 0) {
                            if (cur_st.st_ino != app_st.st_ino || cur_st.st_mtime != app_st.st_mtime) {
                                binary_replaced = true;
                            }
                        }
                    }
                    if (binary_replaced) {
                        stale_pid = pid;
                    } else {
                        daemon_alive = true;
                    }
                }
            }
        }
        std::fclose(pf);
    }
    if (stale_pid > 0) {
        kill(static_cast<pid_t>(stale_pid), SIGTERM);
        bool exited = false;
        for (int i = 0; i < 30; ++i) {
            if (kill(static_cast<pid_t>(stale_pid), 0) != 0) {
                exited = true;
                break;
            }
            usleep(100 * 1000);
        }
        if (!exited) {
            daemon_alive = true; // Still shutting down; avoid spawning a colliding instance
        }
    }
    if (!daemon_alive) {
        if (std::system(MYLIB_APP_PATH " --daemon </dev/null >/dev/null 2>&1 &") != 0) {
            // Ignore launch failure
        }
    }
}

#endif /* MYLIB_AUTOSTART_H */
