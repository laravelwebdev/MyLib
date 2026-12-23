# MyLib

Native InkView bookshelf & reading stats app for PocketBook e-readers (tested on PocketBook Era, firmware 6.10.x).

## Structure

- `src/bookshelf_stats.cpp` — Main InkView UI (4x3 book grid, book detail, stats pages, filter & browse, Redis sync popup)
- `src/db_fixer_online.c` / `src/db_fixer_online.h` — Online-only Upstash Redis sync into `explorer-3.db`
- `icons/mylib.bmp` — Non-focused launcher icon (`106x106`)
- `icons/mylib_f.bmp` — Focused launcher icon (`106x106`)
- `config/pbdbfixer.example.json` — Example Redis config (copy to `pbdbfixer.json` and fill in your credentials)

## Build (ARMv7 soft-float, WSL / Linux)

```bash
arm-linux-gnueabi-gcc -O2 -Wall -c src/db_fixer_online.c \
  -Isrc -I/path/to/sqlite3 -o db_fixer_online.o
arm-linux-gnueabi-g++ -O2 -Wall -std=c++17 src/bookshelf_stats.cpp db_fixer_online.o \
  -o MyLib.app -Isrc -L/path/to/pb-sdk/lib -linkview -lsqlite3 -ldl \
  -Wl,--allow-shlib-undefined -Wl,-rpath,/ebrmain/lib
rm -f db_fixer_online.o
```

## Install on PocketBook

Copy to your device storage:
- `MyLib.app` -> `/mnt/ext1/applications/MyLib.app`
- `icons/mylib.bmp` -> `/mnt/ext1/applications/icons/mylib.bmp`
- `icons/mylib_f.bmp` -> `/mnt/ext1/applications/icons/mylib_f.bmp`
- `config/pbdbfixer.json` -> `/mnt/ext1/applications/config/pbdbfixer.json`

On first launch, `MyLib.app` automatically registers itself in `/mnt/ext1/system/config/desktop/view.json` (with a backup at `view.json.mylib-backup`).
