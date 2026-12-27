#ifndef MYLIB_INKVIEW_API_H
#define MYLIB_INKVIEW_API_H

extern "C" {
typedef struct ifont_s {
    char *name;
    char *family;
    int size;
    unsigned char aa;
    unsigned char isbold;
    unsigned char isitalic;
    unsigned char _r1;
    unsigned short charset;
    unsigned short _r2;
    int color;
    int height;
    int linespacing;
    int baseline;
    void *fdata;
} ifont;
typedef struct iconfig_s iconfig;
typedef struct ibitmap_s {
    unsigned short width;
    unsigned short height;
    unsigned short depth;
    unsigned short scanline;
    unsigned char data[1];
} ibitmap;

typedef struct imenu_s {
    short type;
    short index;
    char *text;
    struct imenu_s *submenu;
} imenu;

typedef int (*iv_handler)(int type, int par1, int par2);
typedef void (*iv_dialoghandler)(int button);
typedef void (*iv_menuhandler)(int index);
typedef void (*iv_keyboardhandler)(char *text);

void InkViewMain(iv_handler h);
void CloseApp(void);
int ScreenWidth(void);
int ScreenHeight(void);
int PanelHeight(void);
void SetPanelType(int type);
void SetPanelSeparatorEnabled(int enabled);
int DrawPanel(const ibitmap *icon, const char *text, const char *title, int percent);
int GetBatteryPower(void);
void ClearScreen(void);
void FillArea(int x, int y, int w, int h, int color);
void DrawRect(int x, int y, int w, int h, int color);
void DrawLine(int x1, int y1, int x2, int y2, int color);
void DrawCircle(int x, int y, int r, int color);
ifont *OpenFont(const char *name, int size, int aa);
void CloseFont(ifont *font);
void SetFont(const ifont *font, int color);
int GetThemeInt(const char *name, int def);
char *GetThemeString(const char *name, const char *deflt);
ifont *GetThemeFont(const char *name, const char *deflt);
iconfig *GetGlobalConfig(void);
char *ReadString(iconfig *cfg, const char *name, const char *deflt);
void DrawString(int x, int y, const char *s);
void DrawTextRect(int x, int y, int w, int h, const char *s, int flags);
int StringWidth(const char *s);
void DrawBitmap(int x, int y, const ibitmap *b);
void DrawBitmapRect(int x, int y, int w, int h, const ibitmap *b, int flags);
ibitmap *BitmapStretchFill(const ibitmap *src, int w, int h);
ibitmap *LoadPNGStretch(const char *path, int w, int h, int flag);
ibitmap *LoadPNGToFormat(const char *path, int format);
ibitmap *LoadJPEG(const char *path, int flag);
ibitmap *GetResource(const char *name, const ibitmap *def);
ibitmap *LoadBitmap(const char *filename);
ibitmap *GetBookCover(const char *path, int width, int height);
void FullUpdate(void);
void SoftUpdate(void);
void PartialUpdate(int x, int y, int w, int h);
void ShowHourglass(void);
void HideHourglass(void);
void SetHardTimer(const char *name, void (*proc)(void), int ms);
void ClearTimer(void (*proc)(void));
void OpenBook(const char *path, const char *parameters, int flags);
int FastBookHash(const char *path, unsigned char *out16, int out_len);
int QueryNetwork(void);
void Message(int icon, const char *title, const char *text, int timeout);
int DialogSynchro(int icon, const char *title, const char *text,
                  const char *button1, const char *button2, const char *button3);
void OpenProgressbar(int icon, const char *title, const char *text,
                     int percent, iv_dialoghandler hproc);
int UpdateProgressbar(const char *text, int percent);
void CloseProgressbar(void);
void ProcessEventLoopQuick(void);
void OpenMenu(imenu *menu, int pos, int x, int y, iv_menuhandler hproc);
void OpenKeyboard(const char *title, char *buffer, int maxlen, int flags, iv_keyboardhandler hproc);

typedef struct sqlite3 sqlite3;
typedef struct sqlite3_stmt sqlite3_stmt;
int sqlite3_open_v2(const char *filename, sqlite3 **ppDb, int flags, const char *zVfs);
int sqlite3_close(sqlite3 *db);
int sqlite3_busy_timeout(sqlite3 *db, int ms);
int sqlite3_exec(sqlite3 *db, const char *sql, int (*callback)(void *, int, char **, char **), void *arg, char **errmsg);
int sqlite3_prepare_v2(sqlite3 *db, const char *zSql, int nByte, sqlite3_stmt **ppStmt, const char **pzTail);
int sqlite3_step(sqlite3_stmt *pStmt);
int sqlite3_finalize(sqlite3_stmt *pStmt);
long long sqlite3_last_insert_rowid(sqlite3 *db);
int sqlite3_bind_int(sqlite3_stmt *pStmt, int idx, int val);
int sqlite3_bind_int64(sqlite3_stmt *pStmt, int idx, long long val);
int sqlite3_bind_text(sqlite3_stmt *pStmt, int idx, const char *val, int n, void (*destructor)(void *));
int sqlite3_column_type(sqlite3_stmt *pStmt, int iCol);
const unsigned char *sqlite3_column_text(sqlite3_stmt *pStmt, int iCol);
double sqlite3_column_double(sqlite3_stmt *pStmt, int iCol);
int sqlite3_column_int(sqlite3_stmt *pStmt, int iCol);
long long sqlite3_column_int64(sqlite3_stmt *pStmt, int iCol);
}

static constexpr int SQLITE_OPEN_READONLY  = 0x00000001;
static constexpr int SQLITE_OPEN_READWRITE = 0x00000002;
static constexpr int SQLITE_ROW  = 100;
static constexpr int SQLITE_DONE = 101;
static constexpr int SQLITE_NULL = 5;
#define SQLITE_TRANSIENT ((void (*)(void *))-1)

static constexpr int KBD_NORMAL       = 0;
static constexpr int ICON_INFORMATION = 1;
static constexpr int ICON_QUESTION    = 2;
static constexpr int ICON_WARNING     = 3;
static constexpr int ICON_ERROR       = 4;

static constexpr short ITEM_HEADER    = 1;
static constexpr short ITEM_ACTIVE    = 2;
static constexpr short ITEM_INACTIVE  = 3;
static constexpr short ITEM_SUBMENU   = 5;
static constexpr short ITEM_SEPARATOR = 6;
static constexpr short ITEM_BULLET    = 7;

static constexpr int EVT_INIT        = 21;
static constexpr int EVT_EXIT        = 22;
static constexpr int EVT_SHOW        = 23;
static constexpr int EVT_HIDE        = 24;
static constexpr int EVT_KEYPRESS    = 26;
static constexpr int EVT_POINTERUP   = 29;
static constexpr int EVT_POINTERDOWN = 30;
static constexpr int EVT_POINTERMOVE = 31;
static constexpr int EVT_POINTERLONG = 32;
static constexpr int EVT_REPAINT     = 43;
static constexpr int EVT_FOREGROUND  = 151;
static constexpr int EVT_BACKGROUND  = 152;

static constexpr int KEY_PREV  = 0x18;
static constexpr int KEY_NEXT  = 0x19;
static constexpr int KEY_BACK  = 0x1b;
static constexpr int KEY_LEFT  = 0x1c;
static constexpr int KEY_RIGHT = 0x1d;
static constexpr int KEY_HOME  = 0x1e;

static constexpr int ALIGN_LEFT    = 1;
static constexpr int ALIGN_CENTER  = 2;
static constexpr int ALIGN_RIGHT   = 4;
static constexpr int VALIGN_MIDDLE = 0x20;
static constexpr int DOTS          = 0x100;
static constexpr int IMAGE_BW      = 0;

static constexpr int COVER_BLACK = 0x000000;
static constexpr int COVER_WHITE = 0xFFFFFF;

inline bool g_dark_mode   = false;
inline int BLACK        = 0x000000;
inline int DGRAY        = 0x555555;
inline int MGRAY        = 0x888888;
inline int BORDER_BAR   = 0xB8B8B8;
inline int BORDER_PRESS = 0xC0C0C0;
inline int GRAY_BAR_ALT = 0xC8C8C8;
inline int GRAY_BAR     = 0xCCCCCC;
inline int BORDER_CARD  = 0xD8D8D8;
inline int LGRAY        = 0xDCDCDC;
inline int BORDER_LIGHT = 0xE2E2E2;
inline int DIVIDER_SOFT = 0xE5E5E5;
inline int BG_PILL_ALT  = 0xE8E8E8;
inline int DIVIDER_LIGHT= 0xEAEAEA;
inline int BG_MUTED     = 0xECECEC;
inline int BG_COVER     = 0xF2F2F2;
inline int BG_ACTIVE    = 0xF3F3F3;
inline int BG_SUBTLE    = 0xF5F5F5;
inline int BG_CARD      = 0xF8F8F8;
inline int WHITE        = 0xFFFFFF;

static inline void apply_theme_colors(bool dark) {
    g_dark_mode = dark;
    if (dark) {
        BLACK         = 0xF2F2F2;
        DGRAY         = 0xBDBDBD;
        MGRAY         = 0x8E8E8E;
        BORDER_BAR    = 0x5A5A5A;
        BORDER_PRESS  = 0x525252;
        GRAY_BAR_ALT  = 0x4A4A4A;
        GRAY_BAR      = 0x444444;
        BORDER_CARD   = 0x3A3A3A;
        LGRAY         = 0x333333;
        BORDER_LIGHT  = 0x2C2C2C;
        DIVIDER_SOFT  = 0x282828;
        BG_PILL_ALT   = 0x262626;
        DIVIDER_LIGHT = 0x242424;
        BG_MUTED      = 0x222222;
        BG_COVER      = 0x1E1E1E;
        BG_ACTIVE     = 0x1C1C1C;
        BG_SUBTLE     = 0x191919;
        BG_CARD       = 0x161616;
        WHITE         = 0x0D0D0D;
    } else {
        BLACK         = 0x000000;
        DGRAY         = 0x555555;
        MGRAY         = 0x888888;
        BORDER_BAR    = 0xB8B8B8;
        BORDER_PRESS  = 0xC0C0C0;
        GRAY_BAR_ALT  = 0xC8C8C8;
        GRAY_BAR      = 0xCCCCCC;
        BORDER_CARD   = 0xD8D8D8;
        LGRAY         = 0xDCDCDC;
        BORDER_LIGHT  = 0xE2E2E2;
        DIVIDER_SOFT  = 0xE5E5E5;
        BG_PILL_ALT   = 0xE8E8E8;
        DIVIDER_LIGHT = 0xEAEAEA;
        BG_MUTED      = 0xECECEC;
        BG_COVER      = 0xF2F2F2;
        BG_ACTIVE     = 0xF3F3F3;
        BG_SUBTLE     = 0xF5F5F5;
        BG_CARD       = 0xF8F8F8;
        WHITE         = 0xFFFFFF;
    }
}

#endif /* MYLIB_INKVIEW_API_H */
