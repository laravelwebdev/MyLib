#ifndef MYLIB_AUTOSTART_H
#define MYLIB_AUTOSTART_H

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <signal.h>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include "config.h"

extern "C" int mylib_tracker_run(void);

static inline void ensure_mylib_registered() {
    const char *view_path = "/mnt/ext1/system/config/desktop/view.json";
    const char *bak_path  = "/mnt/ext1/system/config/desktop/view.json.mylib-backup";
    const char *tmp_path  = "/mnt/ext1/system/config/desktop/view.json.mylib-tmp";

    FILE *f = std::fopen(view_path, "rb");
    if (!f) return;
    std::fseek(f, 0, SEEK_END);
    long sz = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (sz <= 0 || sz > 2 * 1024 * 1024) {
        std::fclose(f);
        return;
    }
    std::string raw(static_cast<size_t>(sz), '\0');
    if (std::fread(&raw[0], 1, static_cast<size_t>(sz), f) != static_cast<size_t>(sz)) {
        std::fclose(f);
        return;
    }
    std::fclose(f);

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
    size_t apps_brace = raw.find('{', apps_key);
    if (apps_brace == std::string::npos) return;
    const std::string entry =
        "\n    \"U_mylib\": {\n"
        "      \"path\": \"" MYLIB_APP_PATH "\",\n"
        "      \"title\": \"MyLib\",\n"
        "      \"icon\": { \"path\": \"applications/icons/mylib.bmp\" },\n"
        "      \"focused_icon\": { \"path\": \"applications/icons/mylib_f.bmp\" }\n"
        "    },";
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

    FILE *tf = std::fopen(tmp_path, "wb");
    if (!tf) return;
    bool ok = (std::fwrite(raw.data(), 1, raw.size(), tf) == raw.size());
    std::fclose(tf);
    if (ok) {
        std::rename(tmp_path, view_path);
    } else {
        std::remove(tmp_path);
    }
}

static inline void ensure_tracker_autostart() {
    const char *handler_dir  = "/mnt/ext1/system/bin";
    const char *handler_path = "/mnt/ext1/system/bin/mylib-handler.app";
    const char *sys_ext      = "/ebrmain/config/extensions.cfg";
    const char *usr_ext      = "/mnt/ext1/system/config/extensions.cfg";
    const char *bak_ext      = "/mnt/ext1/system/config/extensions.cfg.mylib-backup";

    mkdir(handler_dir, 0755);
    FILE *hf = std::fopen(handler_path, "rb");
    if (hf) {
        std::fclose(hf);
    } else {
        hf = std::fopen(handler_path, "wb");
        if (hf) {
            const char *script =
                "#!/bin/sh\n"
                "# MyLib autostart v1\n"
                "self=\"mylib-handler.app\"\n"
                "app=\"" MYLIB_APP_PATH "\"\n"
                "cfg=\"/mnt/ext1/system/config/extensions.cfg\"\n"
                "[ -f \"$cfg\" ] || cfg=\"/ebrmain/config/extensions.cfg\"\n"
                "[ -x \"$app\" ] && \"$app\" --daemon </dev/null >/dev/null 2>&1 &\n"
                "find_app() {\n"
                "    for dir in /ebrmain/bin /mnt/ext1/system/bin /mnt/ext1/applications; do\n"
                "        [ -x \"$dir/$1\" ] && { echo \"$dir/$1\"; return 0; }\n"
                "    done\n"
                "    return 1\n"
                "}\n"
                "fmt=epub\n"
                "case \"$1\" in\n"
                "    *.fb2|*.fb2.zip|*.fb2.gz) fmt=fb2 ;;\n"
                "    *.[cC][bB][zZ]) fmt=cbz ;;\n"
                "esac\n"
                "reader=\"\"\n"
                "apps=$(grep -i \"^$fmt:\" \"$cfg\" 2>/dev/null | head -n 1 | cut -d: -f4)\n"
                "after_self=0\n"
                "IFS=,\n"
                "for name in $apps; do\n"
                "    if [ \"$after_self\" = 0 ]; then\n"
                "        [ \"$name\" = \"$self\" ] && after_self=1\n"
                "        continue\n"
                "    fi\n"
                "    reader=$(find_app \"$name\") && break\n"
                "    case \"$name\" in\n"
                "        *_with_*) reader=$(find_app \"${name%%_with_*}.app\") && break ;;\n"
                "    esac\n"
                "done\n"
                "unset IFS\n"
                "[ -n \"$reader\" ] || reader=\"/ebrmain/bin/eink-reader.app\"\n"
                "exec \"$reader\" \"$@\"\n";
            std::fputs(script, hf);
            std::fclose(hf);
            chmod(handler_path, 0755);
        }
    }

    std::string raw;
    FILE *ef = std::fopen(usr_ext, "rb");
    if (!ef) ef = std::fopen(sys_ext, "rb");
    if (ef) {
        std::fseek(ef, 0, SEEK_END);
        long sz = std::ftell(ef);
        std::fseek(ef, 0, SEEK_SET);
        if (sz > 0 && sz < 512 * 1024) {
            raw.resize(static_cast<size_t>(sz));
            if (std::fread(&raw[0], 1, static_cast<size_t>(sz), ef) != static_cast<size_t>(sz)) {
                raw.clear();
            }
        }
        std::fclose(ef);
    }

    if (!raw.empty() && raw.find("mylib-handler.app") == std::string::npos) {
        FILE *bf = std::fopen(bak_ext, "rb");
        if (bf) {
            std::fclose(bf);
        } else {
            bf = std::fopen(bak_ext, "wb");
            if (bf) {
                std::fwrite(raw.data(), 1, raw.size(), bf);
                std::fclose(bf);
            }
        }

        const char *exts[] = {"epub:", "fb2:", "cbz:"};
        std::string out;
        out.reserve(raw.size() + 256);
        size_t pos = 0;
        while (pos < raw.size()) {
            size_t nl = raw.find('\n', pos);
            if (nl == std::string::npos) nl = raw.size();
            std::string line = raw.substr(pos, nl - pos);
            for (const char *ex : exts) {
                if (line.compare(0, std::strlen(ex), ex) == 0) {
                    int colons = 0;
                    for (size_t c = 0; c < line.size(); ++c) {
                        if (line[c] == ':') {
                            ++colons;
                            if (colons == 3) {
                                line.insert(c + 1, "mylib-handler.app,");
                                break;
                            }
                        }
                    }
                    break;
                }
            }
            out += line;
            if (nl < raw.size()) out += '\n';
            pos = nl + 1;
        }
        FILE *wf = std::fopen(usr_ext, "wb");
        if (wf) {
            std::fwrite(out.data(), 1, out.size(), wf);
            std::fclose(wf);
        }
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
        for (int i = 0; i < 15; ++i) {
            if (kill(static_cast<pid_t>(stale_pid), 0) != 0) break;
            usleep(100 * 1000);
        }
    }
    if (!daemon_alive) {
        if (std::system(MYLIB_APP_PATH " --daemon </dev/null >/dev/null 2>&1 &") != 0) {
            // Ignore launch failure
        }
    }
}

#endif /* MYLIB_AUTOSTART_H */
