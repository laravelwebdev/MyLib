# Panduan API Publik PocketBook (`libinkview.so`) untuk MyLib

Daftar ini berisi fungsi **C API publik** dari `/ebrmain/lib/libinkview.so` (diverifikasi langsung pada firmware `pocketbook-700`) yang paling berguna untuk **`MyLib.app`**, beserta contoh cara pakainya.

---

## 1. Popup Error, Info, & Konfirmasi

### `Message`
Menampilkan popup notifikasi standar (info, warning, error) yang menutup otomatis setelah `timeout_ms` (atau menunggu ketukan jika `0`).

```cpp
extern "C" {
    void Message(int icon, const char *title, const char *text, int timeout_ms);
}

static constexpr int ICON_INFORMATION = 1;
static constexpr int ICON_QUESTION    = 2;
static constexpr int ICON_WARNING     = 3;
static constexpr int ICON_ERROR       = 4;

// Contoh:
Message(ICON_ERROR, "Sync Gagal", "Tidak dapat terhubung ke Redis.", 3000);
Message(ICON_INFORMATION, "Sync Selesai", "580 buku diperbarui.", 2000);
```

### `Dialog` & `DialogSynchro`
Menampilkan popup konfirmasi 2 tombol (`Dialog` asinkron, `DialogSynchro` *blocking*).

```cpp
typedef void (*iv_dialoghandler)(int button);

extern "C" {
    void Dialog(int icon, const char *title, const char *text,
                const char *button1, const char *button2,
                iv_dialoghandler hproc);
    int DialogSynchro(int icon, const char *title, const char *text,
                      const char *button1, const char *button2, ...);
}

// Contoh blocking (1 = tombol kiri, 2 = tombol kanan):
int ans = DialogSynchro(ICON_QUESTION, "Hapus Cache",
                        "Reset cache cover lokal?", "Ya", "Batal", nullptr);
if (ans == 1) {
    // hapus cache
}
```

### `OpenProgressbar` & `ShowHourglass`
Popup progress bar bawaan (cocok untuk sync Redis / unduh cover) dan indikator loading jam pasir.

```cpp
typedef void (*iv_progressbarhandler)(int button);

extern "C" {
    void OpenProgressbar(int icon, const char *title, const char *text,
                         int percent, iv_progressbarhandler hproc);
    void UpdateProgressbar(const char *text, int percent);
    void CloseProgressbar(void);

    void ShowHourglass(void);
    void ShowHourglassForce(void);
    void HideHourglass(void);
}

// Contoh:
OpenProgressbar(ICON_INFORMATION, "Sync Redis", "Mengambil metadata...", 20, nullptr);
UpdateProgressbar("Memperbarui explorer-3.db...", 70);
CloseProgressbar();
```

---

## 2. Ukuran Huruf & Skala Layar (Sesuai Config Sistem)

Agar huruf di `MyLib` otomatis mengikuti pengaturan ukuran huruf sistem di **Settings PocketBook**:

```cpp
extern "C" {
    int iv_text_scale_percentage(void); // default 100 (bisa 120, 150, dst.)
    int get_screen_dpi(void);
    float get_screen_scale_factor(void);
    ifont *GetThemeFont(const char *name, const char *default_font);
}

static int scaled_font(int base_size) {
    int pct = iv_text_scale_percentage();
    if (pct < 50 || pct > 300) pct = 100;
    return (base_size * pct) / 100;
}

// Pakai saat EVT_INIT:
f_hdr   = OpenFont("LiberationSans", scaled_font(42), 1);
f_title = OpenFont("LiberationSans-Bold", scaled_font(44), 1);
f_med   = OpenFont("LiberationSans", scaled_font(34), 1);
f_small = OpenFont("LiberationSans", scaled_font(30), 1);
f_tiny  = OpenFont("LiberationSans", scaled_font(25), 1);
f_label = OpenFont("LiberationSans-Bold", scaled_font(23), 1);
```

---

## 3. Menu Konteks, Daftar, & Pemilih (Selector)

### `OpenContextMenu`
Popup menu konteks bawaan PocketBook (sangat cocok untuk menu **hold/long-press** cover buku).

```cpp
struct imenu {
    short type;       // ITEM_HEADER=1, ITEM_ACTIVE=2, ITEM_SEPARATOR=4, ...
    short index;      // ID callback
    const char *text;
    imenu *submenu;
};

typedef void (*iv_menuhandler)(int index);

extern "C" {
    void OpenContextMenu(const imenu *menu, int flags, int x, int y, iv_menuhandler hproc);
    void OpenMenu(imenu *menu, int pos, int x, int y, iv_menuhandler hproc);
}
```

### `OpenKeyboard`
Keyboard virtual bawaan (untuk fitur **Search** buku dan input nama koleksi).

```cpp
typedef void (*iv_keyboardhandler)(char *text);

extern "C" {
    void OpenKeyboard(const char *title, char *buffer, int maxlen,
                      int flags, iv_keyboardhandler hproc);
}

// Contoh pencarian:
static char g_search_buf[128] = "";
void on_search_done(char *text) {
    if (text && text[0]) {
        // filter daftar buku dengan g_search_buf
    }
}
OpenKeyboard("Cari Buku", g_search_buf, sizeof(g_search_buf) - 1, 0, on_search_done);
```

### Selector Lainnya yang Tersedia
- `OpenList` / `OpenDummyList` — daftar item dengan pagination bawaan.
- `OpenPageSelector` — pemilih nomor halaman.
- `OpenCalendar` / `OpenTimeEdit` — pemilih tanggal & waktu.
- `OpenFontSelector` / `OpenFontSelectorPopUp` — pemilih font.
- `OpenRotateBox` — rotasi layar.
- `OpenTaskList` — switcher tugas bawaan.

---

## 4. Buku, Hash File, & Navigasi Sistem

### `OpenBook`
Membuka file buku lokal dengan reader bawaan PocketBook.

```cpp
extern "C" {
    void OpenBook(const char *path, const char *parameters, int flags);
}

// Contoh:
OpenBook("/mnt/ext1/books/Eragon.epub", "", 0);
```

### `FastBookHash`
Menghitung `fast_hash` 16-byte bawaan PocketBook (dipakai untuk mencocokkan buku dengan `explorer-3.db` & cache cover `cover_chache/hashed/1<hex>.png`).

```cpp
extern "C" {
    int FastBookHash(const char *path, unsigned char *out16, int out_len);
}

// Contoh:
unsigned char digest[16];
if (FastBookHash("/mnt/ext1/books/Eragon.epub", digest, 16) == 16) {
    // konversi 16 byte ke 32 karakter hex huruf kecil
}
```

> Untuk buku biasa (EPUB/PDF/FB2/MOBI/CBZ), algoritma internalnya adalah:
> - `file_size <= 8192`: `MD5(seluruh file)`
> - `file_size > 8192`: `MD5(4096 byte awal || uint32_le(file_size) || 4096 byte akhir)`
> - Khusus `.lndrm` & `.pbdrm`: otomatis didelegasikan ke `eget_fast_hash` di `/ebrmain/lib/libebookinfo.so`.

---

## 5. Config Global & Event Lifecycle

### Config Global
```cpp
extern "C" {
    void *GetGlobalConfig(void);
    int ReadInt(void *cfg, const char *name, int defval);
    const char *ReadString(void *cfg, const char *name, const char *defval);
}
```

### Konstanta Event Utama (`inkview.h`)
| Konstanta | Nilai | Keterangan |
| --- | :---: | --- |
| `EVT_INIT` | `21` | Aplikasi mulai (load font & data) |
| `EVT_EXIT` | `22` | Aplikasi akan keluar (bersihkan timer & memori) |
| `EVT_SHOW` | `23` | Layar ditampilkan kembali |
| `EVT_HIDE` | `24` | Aplikasi disembunyikan (mis. tombol Home) |
| `EVT_KEYPRESS` | `26` | Tombol fisik ditekan |
| `EVT_POINTERUP` | `29` | Jari dilepas dari layar |
| `EVT_POINTERDOWN` | `30` | Layar disentuh |
| `EVT_POINTERMOVE` | `31` | Geser jari di layar |
| `EVT_POINTERLONG` | `32` | Tekan tahan (*long press*) |
| `EVT_REPAINT` | `43` | Layar perlu digambar ulang |

---

## Catatan Tentang `libbookcard.so`
PocketBook memang memiliki `/ebrmain/lib/libbookcard.so` (`pocketbook::book::InfoContainer`), tetapi itu adalah library **C++ internal** yang bergantung pada ABI compiler & class internal firmware (`PBWindow`). Untuk **`MyLib.app`**, disarankan tetap memakai **C API publik dari `libinkview.so`** di atas agar stabil lintas versi firmware.

---

## 6. Komponen Gambar, Tab, Pager, & ScrollView (`libinkview.so`)

`libinkview.so` **tidak memiliki** widget `Button`, `Dropdown`/`ComboBox`, `Checkbox`, atau `RadioButton` seperti Qt/HTML. Sebagai gantinya, PocketBook menyediakan fungsi *helper* siap pakai berikut:

| Kebutuhan | Fungsi Bawaan |
| --- | --- |
| **Rounded button / box** | `DrawRectRound`, `DrawBorder`, `DrawFrame`, `DrawFrameDialog` |
| **Dropdown** | Gambar kotak tombol + panggil `OpenContextMenu` / `OpenMenu` saat diketuk |
| **Tab bar** | `DrawTabs` |
| **Pagination** | `DrawPager` |
| **Scrollbar & Area Scroll** | `DrawScrollBarFinger`, `CalculationScrollBar`, `ScrollView_Init`, `ScrollView_SetContentSize`, `ScrollView_Draw`, `ScrollView_HandleEvent`, `ScrollView_Destroy` |
| **Highlight / Focus** | `DrawSelection`, `DrawPickOut`, `DrawPickOutEx` |
| **Pemisah & Garis** | `DrawSeparator`, `DrawHorizontalSeparator`, `DrawDashLine` |
| **Top Status Panel** | `DrawPanel`..`DrawPanel5`, `PanelHeight`, `GetPanelType` |
| **Judul Aplikasi** | `DrawCaption`, `DrawApplicationCaption` |

### Contoh Penggunaan Praktis

#### A. Button (Rounded)
```cpp
extern "C" {
    void DrawRectRound(int x, int y, int w, int h, int radius, int color);
}

// Gambar tombol:
int bx = 56, by = 200, bw = 240, bh = 68;
DrawRectRound(bx, by, bw, bh, 12, BLACK);
SetFont(f_small, BLACK);
DrawTextRect(bx, by, bw, bh, "Sync Redis", ALIGN_CENTER | VALIGN_MIDDLE);
// Saat EVT_POINTERUP: cek apakah (x, y) berada dalam rect (bx, by, bw, bh).
```

#### B. Dropdown (Tombol + `OpenContextMenu`)
```cpp
static imenu kFilterMenu[] = {
    {ITEM_HEADER, 0, "Pilih Filter", nullptr},
    {ITEM_ACTIVE, 1, "All Books",    nullptr},
    {ITEM_ACTIVE, 2, "Favorites",    nullptr},
    {ITEM_ACTIVE, 3, "Reading",      nullptr},
    {0,           0, nullptr,        nullptr}
};

static void on_filter_pick(int idx) {
    // idx == 1 (All Books), 2 (Favorites), 3 (Reading)
    draw_ui();
}

// Saat tombol filter diketuk:
OpenContextMenu(kFilterMenu, 0, bx, by + bh, on_filter_pick);
```

#### C. Tab Bar (`DrawTabs`)
```cpp
extern "C" {
    void DrawTabs(int x, int y, int w, int h, int ntabs, int curtab, const char **labels);
}

const char *tabs[] = {"Status", "Genre", "Series", "Author"};
DrawTabs(56, 120, W - 112, 64, 4, g_picker_tab, tabs);
```

#### D. Pagination (`DrawPager`)
```cpp
extern "C" {
    void DrawPager(int x, int y, int w, int h, int page, int total_pages);
}

// Contoh di footer halaman / popup:
DrawPager(56, H - 80, W - 112, 56, g_page + 1, total_pages);
```

#### E. Bingkai Dialog (`DrawFrameDialog`) & Garis Pemisah (`DrawSeparator`)
```cpp
extern "C" {
    void DrawFrameDialog(int x, int y, int w, int h, const char *title);
    void DrawSeparator(int x, int y, int w);
    void DrawHorizontalSeparator(int x, int y, int w, int color);
    void DrawDashLine(int x1, int y1, int x2, int y2, int color);
}

DrawFrameDialog(80, 300, W - 160, 600, "FILTER & BROWSE");
DrawSeparator(100, 420, W - 200);
DrawDashLine(100, 500, W - 100, 500, LGRAY);
```

#### F. Highlight / Focus (`DrawSelection` / `DrawPickOut`)
```cpp
extern "C" {
    void DrawSelection(int x, int y, int w, int h, int color);
    void DrawPickOut(int x, int y, int w, int h, const char *text, int color);
}

// Tandai baris filter yang sedang aktif:
DrawSelection(row_x, row_y, row_w, row_h, BLACK);
```

#### G. Scrollbar (`DrawScrollBarFinger`) & `ScrollView_*`
```cpp
extern "C" {
    void DrawScrollBarFinger(int x, int y, int w, int h, int total, int pos, int page_size);
    void *ScrollView_Init(int x, int y, int w, int h);
    void ScrollView_SetContentSize(void *sv, int cw, int ch);
    void ScrollView_Draw(void *sv);
    int  ScrollView_HandleEvent(void *sv, int type, int par1, int par2);
    void ScrollView_Destroy(void *sv);
}

// 1. Scrollbar saja (ringan, cocok untuk Description di MyLib):
DrawScrollBarFinger(W - 44, desc_y, 8, desc_h, total_lines, g_desc_scroll_line, vis_lines);

// 2. ScrollView penuh (saat butuh drag/swipe otomatis):
// - Init saat EVT_INIT: sv = ScrollView_Init(x, y, w, h);
// - Atur tinggi konten: ScrollView_SetContentSize(sv, w, content_h);
// - Teruskan event pointer di main_handler: ScrollView_HandleEvent(sv, type, par1, par2);
// - Gambar: ScrollView_Draw(sv);
// - Bersihkan saat EVT_EXIT: ScrollView_Destroy(sv);
```

#### H. Top Status Panel (`PanelHeight` / `DrawPanel`)
```cpp
extern "C" {
    int PanelHeight(void);
    void DrawPanel(ibitmap *icon, const char *text, const char *title, int percent);
}

// Sisakan ruang top status bar sistem:
int top_y = PanelHeight();
DrawPanel(nullptr, "MyLib", nullptr, 0);
```

> **Catatan**: Karena `libinkview.so` tidak menyediakan header publik resmi di repo ini, beberapa signature fungsi di atas (seperti `DrawTabs`, `DrawPager`, `ScrollView_*`) sebaiknya selalu diverifikasi parameter tepatnya terhadap header `inkview.h` dari SDK (`pocketbook-sdk-qt6`) sebelum dipakai di produksi agar tidak salah urutan argumen.
