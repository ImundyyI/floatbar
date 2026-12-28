// FloatMenu - a KDE Plasma-style start menu for Windows 11. Companion to FloatBar.
// One file, plain Win32 + Direct2D/DirectWrite/WIC. See README.md for build steps.
//
// It sleeps in a message wait while closed: no polling timers, no redraws. The only timer
// runs for about 140 ms while the opening animation plays.
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <shellscalingapi.h>
#include <powrprof.h>
#include <d2d1.h>
#include <d2d1helper.h>
#include <dwrite.h>
#include <wincodec.h>
#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <string>
#include <vector>

#ifdef _MSC_VER
#pragma comment(lib, "user32")
#pragma comment(lib, "gdi32")
#pragma comment(lib, "shell32")
#pragma comment(lib, "ole32")
#pragma comment(lib, "advapi32")
#pragma comment(lib, "shcore")
#pragma comment(lib, "powrprof")
#pragma comment(lib, "d2d1")
#pragma comment(lib, "dwrite")
#pragma comment(lib, "windowscodecs")
#endif

using std::wstring;
using std::vector;

// ---------------------------------------------------------------- small helpers

template <class T> struct Com {
    T* p = nullptr;
    Com() {}
    Com(const Com&) = delete;
    Com& operator=(const Com&) = delete;
    ~Com() { reset(); }
    void reset() { if (p) { p->Release(); p = nullptr; } }
    T** put() { reset(); return &p; }
    T* operator->() const { return p; }
    explicit operator bool() const { return p != nullptr; }
};

static wstring trim(const wstring& s) {
    size_t a = s.find_first_not_of(L" \t\r\n"), b = s.find_last_not_of(L" \t\r\n");
    return a == wstring::npos ? L"" : s.substr(a, b - a + 1);
}
static wstring lower(wstring s) {
    if (!s.empty()) CharLowerBuffW(&s[0], (DWORD)s.size());
    return s;
}
static vector<wstring> split(const wstring& s, wchar_t sep) {
    vector<wstring> out;
    size_t i = 0;
    while (i <= s.size()) {
        size_t j = s.find(sep, i);
        if (j == wstring::npos) j = s.size();
        wstring t = trim(s.substr(i, j - i));
        if (!t.empty()) out.push_back(t);
        i = j + 1;
    }
    return out;
}
static wstring fromUtf8(const std::string& s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    wstring w(n, 0);
    if (n) MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
    return w;
}
static std::string toUtf8(const wstring& w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, 0);
    if (n) WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), &s[0], n, nullptr, nullptr);
    return s;
}
static bool readFile(const wstring& path, std::string& out) {
    // Share everything: editors may still hold the file while we reload it.
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    out.clear();
    char buf[4096];
    DWORD n = 0;
    while (out.size() < (1u << 20) && ReadFile(f, buf, sizeof buf, &n, nullptr) && n) out.append(buf, n);
    CloseHandle(f);
    return true;
}
static wstring envPath(const wchar_t* name) {
    wchar_t b[MAX_PATH * 2] = {};
    DWORD n = GetEnvironmentVariableW(name, b, MAX_PATH * 2);
    return n && n < MAX_PATH * 2 ? wstring(b) : L"";
}
static wstring expandEnv(const wstring& s) {
    wchar_t b[2048] = {};
    DWORD n = ExpandEnvironmentStringsW(s.c_str(), b, 2048);
    return n && n <= 2048 ? wstring(b) : s;
}
static wstring settingsDir() { return envPath(L"APPDATA") + L"\\FloatBar"; }
static wstring settingsFile() { return settingsDir() + L"\\settings.ini"; }
static wstring stateFile() { return envPath(L"LOCALAPPDATA") + L"\\FloatBar\\menu-state.tsv"; }

// ---------------------------------------------------------------- settings

struct Place { wstring name, target; };

struct Settings {
    // [theme], shared with FloatBar
    vector<wstring> fonts = {L"JetBrainsMono Nerd Font", L"JetBrainsMono NF", L"JetBrains Mono", L"Cascadia Mono", L"Segoe UI"};
    float fontSize = 13, opacity = 88, radius = 16;
    UINT background = 0x1A1B26, surface = 0x2A2E42, text = 0xC0CAF5, muted = 0x9AA5CE;
    UINT accent = 0x7AA2F7, accent2 = 0xBB9AF7, border = 0x3B4261;
    bool animations = true;
    // [menu]
    wstring hotkey = L"Alt+F1", position = L"button", view = L"favourites", title, image;
    bool windowsKey = true, confirmPower = true, hideUninstallers = true;
    float width = 680, height = 580, iconSize = 40, imageDim = 70;
    int columns = 4;
    vector<Place> places = {{L"Files", L"shell:MyComputerFolder"}, {L"Documents", L"shell:Personal"},
                            {L"Downloads", L"shell:Downloads"}, {L"Pictures", L"shell:My Pictures"},
                            {L"Terminal", L"wt.exe"}, {L"Settings", L"ms-settings:"}};
};

typedef std::map<wstring, wstring> Ini;  // "section.key" -> value

static Ini parseIni(const std::string& bytes) {
    std::string b = bytes;
    if (b.size() >= 3 && b.compare(0, 3, "\xEF\xBB\xBF") == 0) b.erase(0, 3);
    wstring all = fromUtf8(b), section;
    Ini out;
    size_t i = 0;
    while (i < all.size()) {
        size_t j = all.find(L'\n', i);
        if (j == wstring::npos) j = all.size();
        wstring line = trim(all.substr(i, j - i));
        i = j + 1;
        if (line.empty() || line[0] == L';' || line[0] == L'#') continue;
        if (line[0] == L'[' && line.back() == L']') { section = lower(trim(line.substr(1, line.size() - 2))); continue; }
        size_t eq = line.find(L'=');
        if (eq == wstring::npos) continue;
        out[section + L"." + lower(trim(line.substr(0, eq)))] = trim(line.substr(eq + 1));
    }
    return out;
}

static Settings readSettings(const Ini& ini) {
    Settings s;
    auto get = [&](const wchar_t* k) -> const wstring* { auto i = ini.find(k); return i == ini.end() ? nullptr : &i->second; };
    auto num = [&](const wchar_t* k, float& v, float lo, float hi) {
        if (auto t = get(k)) {
            wchar_t* end = nullptr;
            double d = wcstod(t->c_str(), &end);
            if (end != t->c_str() && !*end && std::isfinite(d)) v = (float)std::min<double>(hi, std::max<double>(lo, d));
        }
    };
    auto flag = [&](const wchar_t* k, bool& v) {
        if (auto t = get(k)) {
            wstring l = lower(*t);
            if (l == L"true" || l == L"yes" || l == L"on" || l == L"1") v = true;
            else if (l == L"false" || l == L"no" || l == L"off" || l == L"0") v = false;
        }
    };
    auto color = [&](const wchar_t* k, UINT& v) {
        if (auto t = get(k)) {
            wchar_t* end = nullptr;
            if (t->size() == 7 && (*t)[0] == L'#') {
                UINT c = wcstoul(t->c_str() + 1, &end, 16);
                if (!*end) v = c;
            }
        }
    };
    auto choice = [&](const wchar_t* k, wstring& v, std::initializer_list<const wchar_t*> ok) {
        if (auto t = get(k)) for (auto o : ok) if (lower(*t) == o) v = o;
    };
    if (auto t = get(L"theme.font")) { auto f = split(*t, L','); if (!f.empty()) s.fonts = f; }
    num(L"theme.font_size", s.fontSize, 9, 24);
    num(L"theme.opacity", s.opacity, 0, 100);
    num(L"theme.radius", s.radius, 0, 40);
    color(L"theme.background", s.background); color(L"theme.surface", s.surface);
    color(L"theme.text", s.text);             color(L"theme.muted", s.muted);
    color(L"theme.accent", s.accent);         color(L"theme.accent2", s.accent2);
    color(L"theme.border", s.border);
    flag(L"theme.animations", s.animations);

    if (auto t = get(L"menu.hotkey")) s.hotkey = *t;
    if (auto t = get(L"menu.title")) s.title = *t;
    if (auto t = get(L"menu.background_image")) s.image = *t;
    choice(L"menu.position", s.position, {L"button", L"center"});
    choice(L"menu.view", s.view, {L"favourites", L"frequent", L"all"});
    if (auto t = get(L"menu.view")) if (lower(*t) == L"favorites") s.view = L"favourites";
    if (auto t = get(L"menu.position")) if (lower(*t) == L"centre") s.position = L"center";
    flag(L"menu.replace_windows_key", s.windowsKey);  // the first version's windows_key = false is ignored on purpose
    flag(L"menu.confirm_power", s.confirmPower);
    flag(L"menu.hide_uninstallers", s.hideUninstallers);
    num(L"menu.width", s.width, 520, 1600);
    num(L"menu.height", s.height, 420, 1200);
    num(L"menu.icon_size", s.iconSize, 24, 96);
    num(L"menu.image_dim", s.imageDim, 0, 100);
    float c = (float)s.columns;
    num(L"menu.columns", c, 2, 10);
    s.columns = (int)c;
    if (auto t = get(L"menu.places")) {
        s.places.clear();
        for (auto& e : split(*t, L',')) {
            size_t bar = e.find(L'|');
            if (bar != wstring::npos) s.places.push_back({trim(e.substr(0, bar)), trim(e.substr(bar + 1))});
        }
    }
    return s;
}

struct Hotkey { UINT mods = 0, vk = 0; };

static Hotkey parseHotkey(const wstring& s) {
    Hotkey h;
    for (auto& raw : split(s, L'+')) {
        wstring k = lower(raw);
        if (k == L"alt") h.mods |= MOD_ALT;
        else if (k == L"ctrl" || k == L"control") h.mods |= MOD_CONTROL;
        else if (k == L"shift") h.mods |= MOD_SHIFT;
        else if (k == L"win" || k == L"super" || k == L"meta") h.mods |= MOD_WIN;
        else if (k == L"space") h.vk = VK_SPACE;
        else if (k == L"tab") h.vk = VK_TAB;
        else if (k == L"enter") h.vk = VK_RETURN;
        else if (k == L"home") h.vk = VK_HOME;
        else if (k == L"insert") h.vk = VK_INSERT;
        else if (k.size() == 1 && ((k[0] >= L'a' && k[0] <= L'z') || (k[0] >= L'0' && k[0] <= L'9'))) h.vk = towupper(k[0]);
        else if (k.size() > 1 && k[0] == L'f' && _wtoi(k.c_str() + 1) >= 1 && _wtoi(k.c_str() + 1) <= 24) h.vk = VK_F1 + _wtoi(k.c_str() + 1) - 1;
        else return Hotkey();  // unknown word: no hotkey rather than a surprising one
    }
    // A bare letter or digit would swallow normal typing everywhere.
    if (!(h.mods & ~MOD_SHIFT) && !(h.vk >= VK_F1 && h.vk <= VK_F24)) return Hotkey();
    return h;
}

// ---------------------------------------------------------------- apps and search

struct App {
    wstring id;     // AppsFolder id, or a full path when shortcut is true
    wstring name, key;  // key = lower-case name
    bool shortcut = false;
    int icon = 0;   // icon pixel size, 0 = not loaded
    vector<UINT> px;  // premultiplied BGRA
};

// Higher is better, 0 = no match. All query words must match somewhere.
static int scoreWord(const wstring& name, const wstring& q) {
    if (q.empty()) return 1;
    if (name == q) return 1000;
    if (name.compare(0, q.size(), q) == 0) return 800 - (int)std::min<size_t>(name.size(), 100);
    auto edge = [&](size_t i) { return i == 0 || !iswalnum(name[i - 1]); };
    for (size_t p = name.find(q); p != wstring::npos; p = name.find(q, p + 1))
        if (edge(p)) return 600 - (int)std::min<size_t>(p, 100);
    wstring initials;
    for (size_t i = 0; i < name.size(); i++) if (iswalnum(name[i]) && edge(i)) initials += name[i];
    if (q.size() > 1 && initials.compare(0, q.size(), q) == 0) return 500;
    size_t p = name.find(q);
    if (p != wstring::npos) return 400 - (int)std::min<size_t>(p, 100);
    // Loose match for typos of omission, such as "ntpd" for Notepad. The first letter must begin a word.
    if (q.size() < 3) return 0;
    for (size_t s = 0; s < name.size(); s++) {
        if (name[s] != q[0] || !edge(s)) continue;
        size_t i = s, k = 0;
        for (; i < name.size() && k < q.size(); i++) if (name[i] == q[k]) k++;
        if (k == q.size() && i - s <= q.size() * 3) return 200 - (int)std::min<size_t>(i - s, 100);
    }
    return 0;
}
static int scoreApp(const wstring& key, const wstring& query) {
    int whole = scoreWord(key, query);
    if (whole >= 400) return whole;
    int total = 0, n = 0;
    for (auto& w : split(query, L' ')) {
        int s = scoreWord(key, w);
        if (!s) return whole;
        total += s; n++;
    }
    return n ? std::max(whole, total / n) : 0;
}
static bool looksLikeUninstaller(const wstring& key) {
    return key.compare(0, 9, L"uninstall") == 0 || key.compare(0, 6, L"remove") == 0 ||
           key.find(L" uninstall") != wstring::npos;
}

// ---------------------------------------------------------------- search box editing

// A one-line text box without any drawing. caret and anchor are positions in s; they differ when text is selected.
struct TextBox {
    struct Snap { wstring s; size_t caret, anchor; };
    static constexpr size_t LIMIT = 200;
    wstring s;
    size_t caret = 0, anchor = 0;
    vector<Snap> undos, redos;
    bool typing = false;  // the last change was plain typing, so the next letter joins the same undo step

    void reset() { *this = TextBox(); }
    size_t from() const { return std::min(caret, anchor); }
    size_t to() const { return std::max(caret, anchor); }
    bool selected() const { return caret != anchor; }
    wstring selection() const { return s.substr(from(), to() - from()); }

    size_t left(size_t i) const {  // never stops between the halves of an emoji
        if (i) i--;
        return i && IS_LOW_SURROGATE(s[i]) && IS_HIGH_SURROGATE(s[i - 1]) ? i - 1 : i;
    }
    size_t right(size_t i) const {
        if (i < s.size()) i++;
        return i < s.size() && IS_LOW_SURROGATE(s[i]) && IS_HIGH_SURROGATE(s[i - 1]) ? i + 1 : i;
    }
    size_t wordLeft(size_t i) const {
        while (i && s[i - 1] == L' ') i--;
        while (i && s[i - 1] != L' ') i--;
        return i;
    }
    size_t wordRight(size_t i) const {
        while (i < s.size() && s[i] != L' ') i++;
        while (i < s.size() && s[i] == L' ') i++;
        return i;
    }
    void move(size_t to, bool select) { caret = std::min(to, s.size()); if (!select) anchor = caret; typing = false; }
    void selectAll() { anchor = 0; caret = s.size(); typing = false; }
    void selectWord(size_t i) {
        size_t a = std::min(i, s.size()), b = a;
        while (a && s[a - 1] != L' ') a--;
        while (b < s.size() && s[b] != L' ') b++;
        anchor = a; caret = b; typing = false;
    }
    void replace(size_t a, size_t b, const wstring& with, bool typed = false) {
        wstring in = with.substr(0, LIMIT - std::min(LIMIT, s.size() - (b - a)));
        if (a == b && in.empty()) return;
        if (!(typed && typing && a == b)) { undos.push_back({s, caret, anchor}); if (undos.size() > 100) undos.erase(undos.begin()); }
        redos.clear();
        s.replace(a, b - a, in);
        caret = anchor = a + in.size();
        typing = typed && in != L" ";
    }
    void insert(const wstring& t, bool typed = false) { replace(from(), to(), t, typed); }
    void erase(size_t other) {  // the selection, or everything between the caret and other
        if (selected()) replace(from(), to(), L""); else replace(std::min(caret, other), std::max(caret, other), L"");
    }
    bool step(vector<Snap>& out, vector<Snap>& in) {
        if (out.empty()) return false;
        in.push_back({s, caret, anchor});
        s = out.back().s; caret = out.back().caret; anchor = out.back().anchor;
        out.pop_back();
        typing = false;
        return true;
    }
    bool undo() { return step(undos, redos); }
    bool redo() { return step(redos, undos); }
};

// ---------------------------------------------------------------- global state

static const UINT WM_APPS = WM_APP + 1, WM_ICON = WM_APP + 2, WM_SCANDONE = WM_APP + 3;
static const float SHADOW = 24, HEADER = 88, FOOTER = 56, SIDE = 176, GAP = 10;
enum { HK_MAIN = 1, HK_WINKEY = 2 };
enum { TIMER_ANIM = 1 };
static const UINT VK_MASK = 0xE8;  // unassigned key, used to make a lone Windows key press ours

enum View { FAVOURITES, FREQUENT, ALL, SEARCH };
enum Kind { NONE, K_VIEW, K_PLACE, K_APP, K_RUN, K_POWER, K_GEAR, K_POPUP };
enum Power { P_LOCK, P_SLEEP, P_SIGNOUT, P_RESTART, P_SHUTDOWN };

struct Cell { D2D1_RECT_F r; int app; wstring header; };  // r is relative to the unscrolled content area
struct Hot { D2D1_RECT_F r; Kind kind; int i; };
struct Glyph { wchar_t nerd, fluent; };

static HWND g_wnd;
static UINT g_msgToggle, g_msgQuit, g_msgState;
static Settings g_set;
static wstring g_hotkeyNote, g_notice;
static UINT g_msgPin;
static vector<App> g_apps;
static vector<wstring> g_pins;
static std::map<wstring, int> g_counts;
static bool g_pinsSaved;
static bool g_scanning;
static ULONGLONG g_scanTime, g_closeTime;
static HANDLE g_hookThread; static DWORD g_hookThreadId;
static bool g_winDown, g_winAlone;  // used only on the hook thread

static bool g_open;
static std::map<HMONITOR, RECT> g_buttons;  // last known start button on each screen
static POINT g_menuCentre;
static HMONITOR g_mon;            // the screen the menu is on
static POINT g_pos;               // top-left of the window, shadow included
static float g_wantW, g_wantH;    // configured size, before fitting it to a screen
static float g_scale = 1;
static View g_view;
static TextBox g_edit;            // the search box
static wstring& g_query = g_edit.s;
static float g_editShift;         // how far long text is scrolled to the left
static int g_drag;                // selecting with the mouse: 1 by letter, 2 after a double or triple click
static DWORD g_doubleAt;          // time of the last double click in the box
static wstring g_user, g_sub;
static vector<Cell> g_cells;
static vector<Hot> g_hot;
static float g_scroll, g_contentH;
static int g_sel = -1;           // index in g_cells
static Kind g_hoverKind; static int g_hoverI = -1;
static int g_armed = -1;         // power button waiting for its second click
static int g_popupApp = -1; static D2D1_POINT_2F g_popupAt;
static POINT g_lastMouse = {-1, -1};
static LARGE_INTEGER g_animStart, g_freq;

static ID2D1Factory* g_d2d;
static IDWriteFactory* g_dw;
static wstring g_font, g_iconFont;
static bool g_nerd;

struct Surface {  // exists only while the menu is open
    HDC dc = nullptr; HBITMAP bmp = nullptr; HGDIOBJ old = nullptr;
    void* bits = nullptr;
    SIZE size = {};
    Com<ID2D1DCRenderTarget> rt;
    Com<ID2D1SolidColorBrush> brush;
    Com<ID2D1Bitmap> image, shadow;
    std::map<wstring, std::unique_ptr<Com<ID2D1Bitmap>>> icons;
    Com<IDWriteTextFormat> normal, small_, big, icon, tile;
    ~Surface() {
        icons.clear(); image.reset(); shadow.reset(); brush.reset(); rt.reset();
        if (dc) { SelectObject(dc, old); DeleteDC(dc); }
        if (bmp) DeleteObject(bmp);
    }
};
static std::unique_ptr<Surface> g_s;

// ---------------------------------------------------------------- pins and launch counts

static void loadState() {
    std::string b;
    if (!readFile(stateFile(), b)) return;
    g_pinsSaved = true;
    wstring all = fromUtf8(b);
    size_t i = 0;
    while (i < all.size()) {
        size_t j = all.find(L'\n', i);
        if (j == wstring::npos) j = all.size();
        wstring line = trim(all.substr(i, j - i));
        i = j + 1;
        auto f = split(line, L'\t');
        if (f.size() == 2 && f[0] == L"pin") g_pins.push_back(f[1]);
        else if (f.size() == 3 && f[0] == L"count") g_counts[f[2]] = _wtoi(f[1].c_str());
        else if (f.size() == 1 && f[0] == L"defaults") g_pinsSaved = false;
    }
}
static void saveState() {
    wstring out;
    if (!g_pinsSaved) out += L"defaults\n";
    else for (auto& p : g_pins) out += L"pin\t" + p + L"\n";
    for (auto& c : g_counts) out += L"count\t" + std::to_wstring(c.second) + L"\t" + c.first + L"\n";
    std::string b = toUtf8(out);
    wstring path = stateFile(), tmp = path + L".tmp";
    CreateDirectoryW(path.substr(0, path.rfind(L'\\')).c_str(), nullptr);
    HANDLE f = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    DWORD n = 0;
    bool ok = WriteFile(f, b.data(), (DWORD)b.size(), &n, nullptr) && n == b.size();
    CloseHandle(f);
    if (ok) MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING);
    else DeleteFileW(tmp.c_str());
}
static void defaultPins() {  // until the person pins or unpins something themselves
    if (g_pinsSaved) return;
    g_pins.clear();
    static const wchar_t* want[] = {L"file explorer", L"terminal", L"windows terminal", L"firefox", L"google chrome",
        L"microsoft edge", L"visual studio code", L"discord", L"spotify", L"steam", L"settings", L"notepad", L"calculator",
        L"paint", L"task manager", L"snipping tool"};
    for (auto w : want)
        for (auto& a : g_apps)
            if (a.key == w && g_pins.size() < 12) { g_pins.push_back(a.id); break; }
}
static bool pinned(const wstring& id) { return std::find(g_pins.begin(), g_pins.end(), id) != g_pins.end(); }

// ---------------------------------------------------------------- finding apps (worker thread)

struct ScanJob { HWND wnd; int iconPx; std::map<wstring, int> have; };
struct IconMsg { wstring id; int size; vector<UINT> px; };

static void scanShortcuts(const wstring& dir, vector<App>& out, int depth) {
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        wstring n = fd.cFileName;
        if (n == L"." || n == L"..") continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) { if (depth < 6) scanShortcuts(dir + L"\\" + n, out, depth + 1); continue; }
        if (n.size() < 5 || lower(n.substr(n.size() - 4)) != L".lnk") continue;
        App a;
        a.id = dir + L"\\" + n;
        a.name = n.substr(0, n.size() - 4);
        a.shortcut = true;
        out.push_back(std::move(a));
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

static vector<App> findApps() {
    vector<App> out;
    // shell:AppsFolder lists desktop and Store apps together, with the names the Windows menu shows.
    Com<IShellItem> folder;
    Com<IEnumShellItems> en;
    if (SUCCEEDED(SHGetKnownFolderItem(FOLDERID_AppsFolder, KF_FLAG_DEFAULT, nullptr, IID_PPV_ARGS(folder.put()))) &&
        SUCCEEDED(folder->BindToHandler(nullptr, BHID_EnumItems, IID_PPV_ARGS(en.put())))) {
        for (;;) {
            Com<IShellItem> it;
            if (en->Next(1, it.put(), nullptr) != S_OK) break;
            PWSTR n = nullptr, id = nullptr;
            if (SUCCEEDED(it->GetDisplayName(SIGDN_NORMALDISPLAY, &n)) &&
                SUCCEEDED(it->GetDisplayName(SIGDN_PARENTRELATIVEPARSING, &id)) && *n && *id) {
                App a;
                a.name = n; a.id = id;
                out.push_back(std::move(a));
            }
            CoTaskMemFree(n); CoTaskMemFree(id);
        }
    }
    if (out.empty()) {  // fallback: read the Start Menu shortcut folders directly
        for (int c : {CSIDL_COMMON_PROGRAMS, CSIDL_PROGRAMS}) {
            wchar_t p[MAX_PATH];
            if (SUCCEEDED(SHGetFolderPathW(nullptr, c, nullptr, 0, p))) scanShortcuts(p, out, 0);
        }
    }
    for (auto& a : out) a.key = lower(a.name);
    std::sort(out.begin(), out.end(), [](const App& a, const App& b) {
        int c = CompareStringOrdinal(a.key.c_str(), -1, b.key.c_str(), -1, FALSE);
        return c != CSTR_EQUAL ? c == CSTR_LESS_THAN : a.id < b.id;
    });
    out.erase(std::unique(out.begin(), out.end(), [](const App& a, const App& b) { return a.id == b.id; }), out.end());
    return out;
}

static wstring launchTarget(const App& a) { return a.shortcut ? a.id : L"shell:AppsFolder\\" + a.id; }

static bool fixAlpha(vector<UINT>& px) {  // false when the picture is empty
    bool any = false, straight = false, ink = false;
    for (UINT c : px) {
        UINT a = c >> 24;
        if (a) any = true;
        if (c) ink = true;
        if (((c >> 16) & 255) > a || ((c >> 8) & 255) > a || (c & 255) > a) straight = true;
    }
    if (!any) { for (UINT& c : px) c |= 0xFF000000; return ink; }
    if (straight) for (UINT& c : px) {
        UINT a = c >> 24;
        c = (a << 24) | ((((c >> 16) & 255) * a / 255) << 16) | ((((c >> 8) & 255) * a / 255) << 8) | ((c & 255) * a / 255);
    }
    return true;
}
static bool bitmapPixels(HBITMAP b, int& size, vector<UINT>& px) {
    BITMAP bm = {};
    if (!GetObjectW(b, sizeof bm, &bm) || bm.bmWidth <= 0 || bm.bmWidth != std::abs(bm.bmHeight) || bm.bmWidth > 512) return false;
    size = bm.bmWidth;
    px.assign((size_t)size * size, 0);
    BITMAPINFO bi = {};
    bi.bmiHeader = {sizeof(BITMAPINFOHEADER), size, -size, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
    HDC dc = GetDC(nullptr);
    int ok = GetDIBits(dc, b, 0, size, px.data(), &bi, DIB_RGB_COLORS);
    ReleaseDC(nullptr, dc);
    return ok && fixAlpha(px);
}
static bool loadIcon(const App& a, int want, int& size, vector<UINT>& px) {
    Com<IShellItemImageFactory> f;
    if (SUCCEEDED(SHCreateItemFromParsingName(launchTarget(a).c_str(), nullptr, IID_PPV_ARGS(f.put())))) {
        HBITMAP b = nullptr;
        if (SUCCEEDED(f->GetImage(SIZE{want, want}, SIIGBF_ICONONLY, &b)) && b) {
            bool ok = bitmapPixels(b, size, px);
            DeleteObject(b);
            if (ok) return true;
        }
    }
    if (!a.shortcut) return false;
    SHFILEINFOW fi = {};
    if (!SHGetFileInfoW(a.id.c_str(), 0, &fi, sizeof fi, SHGFI_ICON | SHGFI_LARGEICON) || !fi.hIcon) return false;
    BITMAPINFO bi = {};
    bi.bmiHeader = {sizeof(BITMAPINFOHEADER), want, -want, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
    void* bits = nullptr;
    HDC dc = CreateCompatibleDC(nullptr);
    HBITMAP b = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (b) {
        HGDIOBJ old = SelectObject(dc, b);
        DrawIconEx(dc, 0, 0, fi.hIcon, want, want, 0, nullptr, DI_NORMAL);
        GdiFlush();
        size = want;
        px.assign((UINT*)bits, (UINT*)bits + (size_t)want * want);
        SelectObject(dc, old);
        DeleteObject(b);
        // An old icon without alpha draws colour with alpha 0: make its drawn pixels solid.
        bool any = false;
        for (UINT c : px) if (c >> 24) any = true;
        if (!any) for (UINT& c : px) if (c) c |= 0xFF000000;
        if (!fixAlpha(px)) size = 0;
    }
    DeleteDC(dc);
    DestroyIcon(fi.hIcon);
    return b && size;
}

static DWORD WINAPI scanThread(void* arg) {
    std::unique_ptr<ScanJob> job((ScanJob*)arg);
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    {
        vector<App> apps = findApps();
        auto* msg = new vector<App>(apps);
        if (!PostMessageW(job->wnd, WM_APPS, 0, (LPARAM)msg)) delete msg;
        for (auto& a : apps) {
            auto h = job->have.find(a.id);
            if (h != job->have.end() && h->second >= job->iconPx) continue;
            auto* m = new IconMsg{a.id, 0, {}};
            if (!loadIcon(a, job->iconPx, m->size, m->px) || !PostMessageW(job->wnd, WM_ICON, 0, (LPARAM)m)) delete m;
        }
    }
    if (SUCCEEDED(co)) CoUninitialize();
    PostMessageW(job->wnd, WM_SCANDONE, 0, 0);
    return 0;
}
static void startScan() {
    if (g_scanning) return;
    auto* job = new ScanJob{g_wnd, (int)std::lround(g_set.iconSize * g_scale), {}};
    for (auto& a : g_apps) if (a.icon) job->have[a.id] = a.icon;
    HANDLE t = CreateThread(nullptr, 0, scanThread, job, 0, nullptr);
    if (!t) { delete job; return; }
    CloseHandle(t);
    g_scanning = true;
    g_scanTime = GetTickCount64();
}

// ---------------------------------------------------------------- launching

struct LaunchJob { wstring target, args, verb; };

static DWORD WINAPI launchThread(void* arg) {  // off the main thread: the shell can block for seconds
    std::unique_ptr<LaunchJob> j((LaunchJob*)arg);
    HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    wstring home = envPath(L"USERPROFILE");
    SHELLEXECUTEINFOW e = {sizeof e};
    e.fMask = SEE_MASK_NOASYNC;
    e.lpVerb = j->verb.empty() ? nullptr : j->verb.c_str();
    e.lpFile = j->target.c_str();
    e.lpParameters = j->args.empty() ? nullptr : j->args.c_str();
    e.lpDirectory = home.c_str();
    e.nShow = SW_SHOWNORMAL;
    ShellExecuteExW(&e);
    if (SUCCEEDED(co)) CoUninitialize();
    return 0;
}
static void launch(const wstring& target, const wstring& args = L"", const wstring& verb = L"") {
    AllowSetForegroundWindow(ASFW_ANY);
    auto* j = new LaunchJob{target, args, verb};
    HANDLE t = CreateThread(nullptr, 0, launchThread, j, 0, nullptr);
    if (t) CloseHandle(t); else delete j;
}

static void doPower(int p) {
    if (p == P_LOCK) { LockWorkStation(); return; }
    HANDLE tok;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &tok)) {
        TOKEN_PRIVILEGES tp = {1, {{{}, SE_PRIVILEGE_ENABLED}}};
        LookupPrivilegeValueW(nullptr, L"SeShutdownPrivilege", &tp.Privileges[0].Luid);
        AdjustTokenPrivileges(tok, FALSE, &tp, 0, nullptr, nullptr);
        CloseHandle(tok);
    }
    const DWORD why = SHTDN_REASON_MAJOR_OTHER | SHTDN_REASON_FLAG_PLANNED;
    // No force flags, so apps with unsaved work can still stop it.
    if (p == P_SLEEP) SetSuspendState(FALSE, FALSE, FALSE);
    if (p == P_SIGNOUT) ExitWindowsEx(EWX_LOGOFF, why);
    if (p == P_RESTART) ExitWindowsEx(EWX_REBOOT, why);
    if (p == P_SHUTDOWN) ExitWindowsEx(EWX_SHUTDOWN | EWX_POWEROFF | EWX_HYBRID_SHUTDOWN, why);
}

// ---------------------------------------------------------------- layout

static D2D1_RECT_F contentRect() { return D2D1::RectF(SIDE + 12, HEADER, g_set.width - 12, g_set.height - FOOTER); }

static void layout() {
    g_cells.clear();
    D2D1_RECT_F c = contentRect();
    float w = c.right - c.left - 8, y = 4;
    vector<int> list;
    bool grid = false, letters = false;
    auto shown = [&](const App& a) { return !(g_set.hideUninstallers && looksLikeUninstaller(a.key)); };
    if (!trim(g_query).empty()) {
        wstring q = lower(trim(g_query));
        vector<std::pair<int, int>> hits;
        for (int i = 0; i < (int)g_apps.size(); i++) {
            int s = shown(g_apps[i]) ? scoreApp(g_apps[i].key, q) : 0;
            if (!s) continue;
            auto n = g_counts.find(g_apps[i].id);
            hits.push_back({s + (n == g_counts.end() ? 0 : std::min(n->second * 3, 60)), i});
        }
        std::stable_sort(hits.begin(), hits.end(), [](auto& a, auto& b) { return a.first > b.first; });
        for (auto& h : hits) if (list.size() < 40) list.push_back(h.second);
    } else if (g_view == FAVOURITES) {
        grid = true;
        for (auto& p : g_pins) for (int i = 0; i < (int)g_apps.size(); i++) if (g_apps[i].id == p) { list.push_back(i); break; }
    } else if (g_view == FREQUENT) {
        grid = true;
        for (int i = 0; i < (int)g_apps.size(); i++) if (g_counts.count(g_apps[i].id)) list.push_back(i);
        std::stable_sort(list.begin(), list.end(), [](int a, int b) { return g_counts[g_apps[a].id] > g_counts[g_apps[b].id]; });
        if (list.size() > 24) list.resize(24);
    } else {
        letters = true;
        for (int i = 0; i < (int)g_apps.size(); i++) if (shown(g_apps[i])) list.push_back(i);
    }
    if (grid) {
        float tw = w / g_set.columns, th = g_set.iconSize + g_set.fontSize * 2.9f + 30;
        for (size_t i = 0; i < list.size(); i++) {
            float x = (float)(i % g_set.columns) * tw, ty = y + (float)(i / g_set.columns) * th;
            g_cells.push_back({D2D1::RectF(x + 3, ty + 3, x + tw - 3, ty + th - 3), list[i], L""});
        }
        y += (float)((list.size() + g_set.columns - 1) / g_set.columns) * th;
    } else {
        float rh = std::max(40.f, g_set.fontSize * 3);
        wchar_t last = 0;
        for (int i : list) {
            wchar_t l = g_apps[i].key.empty() ? L'#' : g_apps[i].key[0];
            if (!iswalpha(l)) l = L'#';
            if (letters && l != last) {
                last = l;
                g_cells.push_back({D2D1::RectF(0, y, w, y + 28), -1, wstring(1, (wchar_t)towupper(l))});
                y += 28;
            }
            g_cells.push_back({D2D1::RectF(0, y, w, y + rh), i, L""});
            y += rh;
        }
        if (list.empty() && !trim(g_query).empty()) {  // offer to run what was typed, like KRunner
            g_cells.push_back({D2D1::RectF(0, y, w, y + rh), -2, L""});
            y += rh;
        }
    }
    g_contentH = y + 4;
    g_scroll = std::max(0.f, std::min(g_scroll, g_contentH - (c.bottom - c.top)));
    if (g_sel >= (int)g_cells.size()) g_sel = -1;
}
static bool selectable(int i) { return i >= 0 && i < (int)g_cells.size() && g_cells[i].app != -1; }
static void selectFirst() {
    g_sel = -1; g_scroll = 0;
    for (int i = 0; i < (int)g_cells.size(); i++) if (selectable(i)) { g_sel = i; break; }
}
static void ensureVisible() {
    if (!selectable(g_sel)) return;
    D2D1_RECT_F c = contentRect(), r = g_cells[g_sel].r;
    float h = c.bottom - c.top;
    if (r.top - 32 < g_scroll) g_scroll = r.top - 32;
    if (r.bottom + 4 > g_scroll + h) g_scroll = r.bottom + 4 - h;
    g_scroll = std::max(0.f, std::min(g_scroll, g_contentH - h));
}

// ---------------------------------------------------------------- drawing

static D2D1_COLOR_F col(UINT rgb, float a = 1) { return D2D1::ColorF(rgb, a); }
static D2D1_RECT_F inset(D2D1_RECT_F r, float d) { return D2D1::RectF(r.left + d, r.top + d, r.right - d, r.bottom - d); }
static bool inside(const D2D1_RECT_F& r, float x, float y) { return x >= r.left && x < r.right && y >= r.top && y < r.bottom; }

static void fill(D2D1_RECT_F r, float rad, D2D1_COLOR_F c) {
    g_s->brush->SetColor(c);
    g_s->rt->FillRoundedRectangle(D2D1::RoundedRect(r, rad, rad), g_s->brush.p);
}
static void stroke(D2D1_RECT_F r, float rad, D2D1_COLOR_F c, float w = 1) {
    g_s->brush->SetColor(c);
    g_s->rt->DrawRoundedRectangle(D2D1::RoundedRect(r, rad, rad), g_s->brush.p, w);
}
static void text(const wstring& s, D2D1_RECT_F r, IDWriteTextFormat* f, D2D1_COLOR_F c, DWRITE_TEXT_ALIGNMENT h = DWRITE_TEXT_ALIGNMENT_LEADING) {
    f->SetTextAlignment(h);
    g_s->brush->SetColor(c);
    g_s->rt->DrawText(s.c_str(), (UINT32)s.size(), f, r, g_s->brush.p, D2D1_DRAW_TEXT_OPTIONS_CLIP);
}
static void glyph(Glyph g, D2D1_RECT_F r, D2D1_COLOR_F c) {
    if (g_iconFont.empty()) return;
    text(wstring(1, g_nerd ? g.nerd : g.fluent), r, g_s->icon.p, c, DWRITE_TEXT_ALIGNMENT_CENTER);
}
static void hot(D2D1_RECT_F r, Kind k, int i) { g_hot.push_back({r, k, i}); }
static bool hovering(Kind k, int i) { return g_hoverKind == k && g_hoverI == i; }

static Com<ID2D1LinearGradientBrush>& gradient(Com<ID2D1LinearGradientBrush>& b, D2D1_RECT_F r) {
    D2D1_GRADIENT_STOP st[2] = {{0, col(g_set.accent)}, {1, col(g_set.accent2)}};
    Com<ID2D1GradientStopCollection> sc;
    if (SUCCEEDED(g_s->rt->CreateGradientStopCollection(st, 2, sc.put())))
        g_s->rt->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({r.left, r.top}, {r.right, r.bottom}), sc.p, b.put());
    return b;
}

static Glyph placeGlyph(const wstring& name) {
    wstring n = lower(name);
    if (n.find(L"download") != wstring::npos) return {0xF019, 0xE896};
    if (n.find(L"doc") != wstring::npos) return {0xF15C, 0xE8A5};
    if (n.find(L"pic") != wstring::npos || n.find(L"photo") != wstring::npos) return {0xF03E, 0xE8B9};
    if (n.find(L"music") != wstring::npos) return {0xF001, 0xE8D6};
    if (n.find(L"video") != wstring::npos) return {0xF008, 0xE714};
    if (n.find(L"term") != wstring::npos || n.find(L"shell") != wstring::npos) return {0xF120, 0xE756};
    if (n.find(L"setting") != wstring::npos) return {0xF013, 0xE713};
    if (n.find(L"home") != wstring::npos) return {0xF015, 0xE80F};
    if (n.find(L"web") != wstring::npos || n.find(L"brows") != wstring::npos) return {0xF0AC, 0xE774};
    return {0xF07B, 0xE8B7};
}

static void drawApp(const App& a, D2D1_RECT_F box) {
    float side = box.right - box.left;
    auto it = g_s->icons.find(a.id);
    if (it == g_s->icons.end() && a.icon) {
        std::unique_ptr<Com<ID2D1Bitmap>> b(new Com<ID2D1Bitmap>);
        g_s->rt->CreateBitmap(D2D1::SizeU(a.icon, a.icon), a.px.data(), a.icon * 4,
            D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED)), b->put());
        it = g_s->icons.emplace(a.id, std::move(b)).first;
    }
    if (it != g_s->icons.end() && *it->second) {
        g_s->rt->DrawBitmap(it->second->p, box, 1, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        return;
    }
    fill(box, side * .28f, col(g_set.accent, .22f));  // monogram until the real icon arrives
    text(a.name.substr(0, 1), box, side > 30 ? g_s->big.p : g_s->normal.p, col(g_set.accent), DWRITE_TEXT_ALIGNMENT_CENTER);
}

static const wchar_t* POWER_NAME[] = {L"Lock", L"Sleep", L"Sign out", L"Restart", L"Shut down"};

static D2D1_RECT_F searchBox() { return D2D1::RectF(std::max(270.f, g_set.width * .42f), 24, g_set.width - 20, 64); }
static D2D1_RECT_F searchText() { D2D1_RECT_F b = searchBox(); return D2D1::RectF(b.left + 38, b.top, b.right - 12, b.bottom); }
static bool queryLayout(Com<IDWriteTextLayout>& tl) {
    g_s->normal->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
    return SUCCEEDED(g_dw->CreateTextLayout(g_query.c_str(), (UINT32)g_query.size(), g_s->normal.p, 6000, 40, tl.put()));
}
static float textX(Com<IDWriteTextLayout>& tl, size_t i) {  // where position i sits, from the start of the text
    DWRITE_CLUSTER_METRICS m[TextBox::LIMIT];
    UINT32 n = 0;
    float x = 0;
    if (FAILED(tl->GetClusterMetrics(m, (UINT32)TextBox::LIMIT, &n))) return 0;
    for (UINT32 k = 0, at = 0; k < n && at < i; at += m[k++].length) x += m[k].width;
    return x;
}
static size_t queryPosAt(float x) {  // the position nearest to a mouse x
    Com<IDWriteTextLayout> tl;
    if (!g_s || g_query.empty() || !queryLayout(tl)) return 0;
    x += g_editShift - searchText().left;
    size_t best = 0;
    for (size_t i = 0;; i = g_edit.right(i)) {
        if (std::fabs(textX(tl, i) - x) < std::fabs(textX(tl, best) - x)) best = i;
        if (i >= g_query.size()) return best;
    }
}

enum PopupAction { A_OPEN, A_ADMIN, A_FAVOURITE, A_TASKBAR };
struct PopupItem { wstring name; Glyph icon; PopupAction action; };
static vector<PopupItem> g_popupItems;

static void drawContents() {
    auto& S = *g_s;
    const float W = g_set.width, H = g_set.height;
    D2D1_RECT_F panel = D2D1::RectF(0, 0, W, H);
    const float rad = g_set.radius;
    g_hot.clear();

    if (S.shadow) {
        D2D1_SIZE_F z = S.shadow->GetSize();
        S.rt->DrawBitmap(S.shadow.p, D2D1::RectF(-SHADOW, -SHADOW, z.width - SHADOW, z.height - SHADOW));
    }
    if (S.image) {
        Com<ID2D1BitmapBrush> bb;
        D2D1_SIZE_F is = S.image->GetSize();
        float k = std::max(W / is.width, H / is.height);
        S.rt->CreateBitmapBrush(S.image.p, D2D1::BitmapBrushProperties(D2D1_EXTEND_MODE_CLAMP, D2D1_EXTEND_MODE_CLAMP),
            D2D1::BrushProperties(1, D2D1::Matrix3x2F::Scale(k, k) * D2D1::Matrix3x2F::Translation((W - is.width * k) / 2, (H - is.height * k) / 2)), bb.put());
        if (bb) S.rt->FillRoundedRectangle(D2D1::RoundedRect(panel, rad, rad), bb.p);
        fill(panel, rad, col(g_set.background, g_set.imageDim / 100));
    } else fill(panel, rad, col(g_set.background, g_set.opacity / 100));
    stroke(inset(panel, .5f), rad, col(g_set.border));

    // Header: who and where, like a fetch tool, and a prompt-style search box.
    Com<ID2D1LinearGradientBrush> grad;
    D2D1_RECT_F av = D2D1::RectF(20, 22, 64, 66);
    if (gradient(grad, av)) S.rt->DrawEllipse(D2D1::Ellipse({42, 44}, 21, 21), grad.p, 2.5f);
    if (g_iconFont.empty()) text(g_user.substr(0, 1), av, S.big.p, col(g_set.accent), DWRITE_TEXT_ALIGNMENT_CENTER);
    else glyph({0xF007, 0xE77B}, av, col(g_set.accent2));
    D2D1_RECT_F box = searchBox();
    float sx = box.left;
    text(g_user, D2D1::RectF(76, 24, sx - 10, 46), S.normal.p, col(g_set.accent));
    text(g_sub, D2D1::RectF(76, 44, sx - 10, 64), S.small_.p, col(g_set.muted));

    fill(box, 12, col(g_set.surface, .85f));
    if (!g_query.empty() && gradient(grad, box)) S.rt->DrawRoundedRectangle(D2D1::RoundedRect(inset(box, .75f), 12, 12), grad.p, 1.5f);
    else stroke(inset(box, .5f), 12, col(g_set.border));
    text(L"\u276F", D2D1::RectF(box.left + 10, box.top, box.left + 34, box.bottom), S.normal.p, col(g_set.accent2), DWRITE_TEXT_ALIGNMENT_CENTER);
    D2D1_RECT_F q = searchText();
    float caret = q.left;
    bool block = true;
    if (g_query.empty()) text(L"search apps", D2D1::RectF(q.left + 12, q.top, q.right, q.bottom), S.normal.p, col(g_set.muted, .75f));
    else {
        Com<IDWriteTextLayout> tl;
        if (queryLayout(tl)) {
            float end = textX(tl, g_query.size()), at = textX(tl, g_edit.caret), room = q.right - q.left - 12;
            g_editShift = std::max(0.f, std::min(g_editShift, end - room));
            if (at < g_editShift) g_editShift = at;
            if (at > g_editShift + room) g_editShift = at - room;
            S.rt->PushAxisAlignedClip(q, D2D1_ANTIALIAS_MODE_ALIASED);
            if (g_edit.selected())
                fill(D2D1::RectF(q.left + textX(tl, g_edit.from()) - g_editShift, 34, q.left + textX(tl, g_edit.to()) - g_editShift, 54), 3, col(g_set.accent, .38f));
            S.brush->SetColor(col(g_set.text));
            S.rt->DrawTextLayout({q.left - g_editShift, q.top}, tl.p, S.brush.p);
            S.rt->PopAxisAlignedClip();
            caret = q.left + at - g_editShift + 1;
            block = g_edit.caret == g_query.size() && !g_edit.selected();
        }
    }
    // A steady caret on purpose: blinking would redraw. A block at the end, a thin bar inside text so it hides nothing.
    fill(D2D1::RectF(caret - (block ? 0 : 1), 35, caret + (block ? 7 : 1), 53), block ? 1.5f : 0, col(g_set.accent, .85f));

    // Left column: views, then places.
    static const wchar_t* views[] = {L"Favourites", L"Frequent", L"All apps"};
    static const Glyph vg[] = {{0xF005, 0xE735}, {0xF017, 0xE823}, {0xF00A, 0xE71D}};
    float y = HEADER + 4;
    bool searching = !trim(g_query).empty();
    auto sideRow = [&](Glyph g, const wstring& name, Kind k, int i, bool on) {
        D2D1_RECT_F r = D2D1::RectF(12, y, SIDE, y + 36);
        if (on) {
            fill(r, 10, col(g_set.accent, .18f));
            fill(D2D1::RectF(12, y + 9, 15, y + 27), 1.5f, col(g_set.accent));
        } else if (hovering(k, i)) fill(r, 10, col(g_set.surface));
        glyph(g, D2D1::RectF(20, y, 48, y + 36), col(on ? g_set.accent : g_set.muted));
        text(name, D2D1::RectF(54, y, SIDE - 6, y + 36), S.normal.p, col(on ? g_set.accent : g_set.text));
        hot(r, k, i);
        y += 38;
    };
    for (int i = 0; i < 3; i++) sideRow(vg[i], views[i], K_VIEW, i, !searching && g_view == i);
    y += 8;
    if (!g_set.places.empty()) {
        text(L"PLACES", D2D1::RectF(22, y, SIDE, y + 20), S.small_.p, col(g_set.muted, .8f));
        y += 24;
        for (int i = 0; i < (int)g_set.places.size() && y + 36 <= H - FOOTER; i++)
            sideRow(placeGlyph(g_set.places[i].name), g_set.places[i].name, K_PLACE, i, false);
    }
    S.brush->SetColor(col(g_set.border, .7f));
    S.rt->DrawLine({SIDE + 6.5f, HEADER + 4}, {SIDE + 6.5f, H - FOOTER - 8}, S.brush.p, 1);
    S.rt->DrawLine({16, H - FOOTER + .5f}, {W - 16, H - FOOTER + .5f}, S.brush.p, 1);

    // Apps.
    D2D1_RECT_F c = contentRect();
    S.rt->PushAxisAlignedClip(c, D2D1_ANTIALIAS_MODE_ALIASED);
    bool grid = !searching && g_view != ALL;
    for (int i = 0; i < (int)g_cells.size(); i++) {
        Cell& e = g_cells[i];
        D2D1_RECT_F r = D2D1::RectF(e.r.left + c.left, e.r.top + c.top - g_scroll, e.r.right + c.left, e.r.bottom + c.top - g_scroll);
        if (r.bottom < c.top || r.top > c.bottom) continue;
        if (e.app == -1) { text(e.header, D2D1::RectF(r.left + 12, r.top + 4, r.right, r.bottom), S.small_.p, col(g_set.accent2)); continue; }
        D2D1_RECT_F vis = D2D1::RectF(r.left, std::max(r.top, c.top), r.right, std::min(r.bottom, c.bottom));
        if (i == g_sel) { fill(inset(r, grid ? 0 : 1), 12, col(g_set.surface)); stroke(inset(r, grid ? .5f : 1.5f), 12, col(g_set.accent, .55f)); }
        if (e.app == -2) {
            glyph({0xF120, 0xE756}, D2D1::RectF(r.left + 8, r.top, r.left + 40, r.bottom), col(g_set.accent2));
            text(L"Run \u201C" + trim(g_query) + L"\u201D", D2D1::RectF(r.left + 48, r.top, r.right - 8, r.bottom), S.normal.p, col(g_set.text));
            hot(vis, K_RUN, i);
            continue;
        }
        const App& a = g_apps[e.app];
        if (grid) {
            float is = g_set.iconSize, cx = (r.left + r.right) / 2;
            drawApp(a, D2D1::RectF(cx - is / 2, r.top + 12, cx + is / 2, r.top + 12 + is));
            text(a.name, D2D1::RectF(r.left + 6, r.top + is + 18, r.right - 6, r.bottom - 2), S.tile.p, col(g_set.text), DWRITE_TEXT_ALIGNMENT_CENTER);
        } else {
            float m = (r.top + r.bottom) / 2, is = 26;
            drawApp(a, D2D1::RectF(r.left + 12, m - is / 2, r.left + 12 + is, m + is / 2));
            text(a.name, D2D1::RectF(r.left + 50, r.top, r.right - 34, r.bottom), S.normal.p, col(g_set.text));
            if (pinned(a.id)) glyph({0xF005, 0xE735}, D2D1::RectF(r.right - 34, r.top, r.right - 6, r.bottom), col(g_set.accent2, .7f));
        }
        hot(vis, K_APP, i);
    }
    S.rt->PopAxisAlignedClip();
    if (g_cells.empty()) {
        wstring m = g_apps.empty() ? L"Looking for your apps\u2026"
                  : g_view == FREQUENT ? L"Apps you open from here will show up in this list." : L"Right-click any app to add it to your favourites.";
        text(m, c, S.tile.p, col(g_set.muted), DWRITE_TEXT_ALIGNMENT_CENTER);
    }
    float viewH = c.bottom - c.top;
    if (g_contentH > viewH + 1) {
        float th = std::max(28.f, viewH * viewH / g_contentH), ty = c.top + (viewH - th) * g_scroll / (g_contentH - viewH);
        fill(D2D1::RectF(W - 9, ty, W - 6, ty + th), 1.5f, col(g_set.muted, .45f));
    }

    // Footer: settings file on the left, power on the right.
    float fy = H - FOOTER + 9;
    D2D1_RECT_F gear = D2D1::RectF(16, fy, 54, fy + 38);
    if (hovering(K_GEAR, 0)) fill(gear, 10, col(g_set.surface));
    glyph({0xF013, 0xE713}, gear, col(g_set.muted));
    hot(gear, K_GEAR, 0);
    static const Glyph pg[] = {{0xF023, 0xE72E}, {0xF186, 0xE708}, {0xF08B, 0xF3B1}, {0xF021, 0xE72C}, {0xF011, 0xE7E8}};
    float px = W - 16 - 5 * 42;
    wstring note = g_hoverKind == K_GEAR ? L"Edit settings file" : !g_notice.empty() ? g_notice : g_hotkeyNote;
    D2D1_COLOR_F noteCol = col(g_set.muted);
    for (int i = 0; i < 5; i++) {
        D2D1_RECT_F r = D2D1::RectF(px + i * 42.f + 4, fy, px + i * 42.f + 42, fy + 38);
        bool armed = g_armed == i, h = hovering(K_POWER, i);
        if (armed) fill(r, 10, col(g_set.accent2, .3f));
        else if (h) fill(r, 10, col(g_set.surface));
        glyph(pg[i], r, col(armed ? g_set.accent2 : h ? g_set.text : g_set.muted));
        hot(r, K_POWER, i);
        if (h && g_armed < 0) note = POWER_NAME[i];
    }
    if (g_armed >= 0) { note = wstring(L"Click again to ") + lower(POWER_NAME[g_armed]); noteCol = col(g_set.accent2); }
    text(note, D2D1::RectF(62, fy, px - 6, fy + 38), S.small_.p, noteCol, g_hoverKind == K_GEAR ? DWRITE_TEXT_ALIGNMENT_LEADING : DWRITE_TEXT_ALIGNMENT_TRAILING);

    // Right-click menu, drawn in the theme and kept inside the panel.
    if (g_popupApp >= 0) {
        auto& items = g_popupItems;
        float pw = 232, ph = items.size() * 34.f + 12;
        float x = std::min(g_popupAt.x, W - pw - 8), ty = std::min(g_popupAt.y, H - ph - 8);
        D2D1_RECT_F r = D2D1::RectF(x, ty, x + pw, ty + ph);
        fill(r, 12, col(g_set.background));
        fill(r, 12, col(g_set.surface, .6f));
        stroke(inset(r, .5f), 12, col(g_set.border));
        for (int i = 0; i < (int)items.size(); i++) {
            D2D1_RECT_F ir = D2D1::RectF(x + 6, ty + 6 + i * 34.f, x + pw - 6, ty + 40 + i * 34.f);
            if (hovering(K_POPUP, i)) fill(ir, 8, col(g_set.accent, .22f));
            glyph(items[i].icon, D2D1::RectF(ir.left + 4, ir.top, ir.left + 30, ir.bottom), col(g_set.muted));
            text(items[i].name, D2D1::RectF(ir.left + 36, ir.top, ir.right - 4, ir.bottom), S.small_.p, col(g_set.text));
            hot(ir, K_POPUP, i);
        }
    }
}

static float animProgress() {
    LARGE_INTEGER n;
    QueryPerformanceCounter(&n);
    float t = (float)((double)(n.QuadPart - g_animStart.QuadPart) / g_freq.QuadPart / .14);
    return std::min(1.f, std::max(0.f, t));
}
static void present() {
    float t = g_animStart.QuadPart ? animProgress() : 1, e = 1 - (1 - t) * (1 - t) * (1 - t);
    POINT src = {}, pos = {g_pos.x, g_pos.y + (LONG)std::lround((1 - e) * 18 * g_scale)};
    BLENDFUNCTION bf = {AC_SRC_OVER, 0, (BYTE)std::lround(255 * e), AC_SRC_ALPHA};
    UpdateLayeredWindow(g_wnd, nullptr, &pos, &g_s->size, g_s->dc, &src, 0, &bf, ULW_ALPHA);
}
// Distance from a point to a rounded rectangle at (0, 0, w, h); negative inside.
static float boxDistance(float x, float y, float w, float h, float r) {
    float qx = std::fabs(x - w / 2) - w / 2 + r, qy = std::fabs(y - h / 2) - h / 2 + r;
    return std::hypot(std::max(qx, 0.f), std::max(qy, 0.f)) + std::min(std::max(qx, qy), 0.f) - r;
}
static void makeShadow() {  // painted once per opening, and only outside the panel so the panel keeps its own opacity
    int w = g_s->size.cx, h = g_s->size.cy;
    vector<UINT> px((size_t)w * h);
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        float dx = (x + .5f) / g_scale - SHADOW, dy = (y + .5f) / g_scale - SHADOW;
        float outside = std::min(1.f, boxDistance(dx, dy, g_set.width, g_set.height, g_set.radius) * g_scale + .5f);
        if (outside <= 0) continue;
        float t = 1 - std::max(0.f, boxDistance(dx, dy - 4, g_set.width, g_set.height, g_set.radius)) / (SHADOW - 5);
        if (t > 0) px[(size_t)y * w + x] = (UINT)(255 * .34f * t * t * outside) << 24;
    }
    g_s->rt->CreateBitmap(D2D1::SizeU(w, h), px.data(), w * 4, D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96 * g_scale, 96 * g_scale), g_s->shadow.put());
}
static bool createTarget() {
    D2D1_RENDER_TARGET_PROPERTIES p = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96 * g_scale, 96 * g_scale);
    if (FAILED(g_d2d->CreateDCRenderTarget(&p, g_s->rt.put()))) return false;
    g_s->rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);  // ClearType needs an opaque background
    return SUCCEEDED(g_s->rt->CreateSolidColorBrush(col(0), g_s->brush.put()));
}
static void paint() {
    if (!g_s || !g_s->rt) return;
    RECT rc = {0, 0, g_s->size.cx, g_s->size.cy};
    if (FAILED(g_s->rt->BindDC(g_s->dc, &rc))) return;
    g_s->rt->BeginDraw();
    g_s->rt->SetTransform(D2D1::Matrix3x2F::Translation(SHADOW, SHADOW));
    g_s->rt->Clear(D2D1::ColorF(0, 0, 0, 0));
    drawContents();
    if (g_s->rt->EndDraw() == (HRESULT)D2DERR_RECREATE_TARGET) {
        g_s->icons.clear(); g_s->image.reset(); g_s->shadow.reset(); g_s->brush.reset();
        createTarget();
        return;
    }
    present();
}

// ---------------------------------------------------------------- fonts and image

static bool fontHas(IDWriteFontCollection* fc, const wstring& name, wchar_t glyphNeeded) {
    UINT32 i; BOOL ok = FALSE;
    if (FAILED(fc->FindFamilyName(name.c_str(), &i, &ok)) || !ok) return false;
    if (!glyphNeeded) return true;
    Com<IDWriteFontFamily> fam; Com<IDWriteFont> f;
    BOOL has = FALSE;
    return SUCCEEDED(fc->GetFontFamily(i, fam.put())) &&
           SUCCEEDED(fam->GetFirstMatchingFont(DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STRETCH_NORMAL, DWRITE_FONT_STYLE_NORMAL, f.put())) &&
           SUCCEEDED(f->HasCharacter(glyphNeeded, &has)) && has;
}
static void chooseFonts() {
    g_font = L"Segoe UI"; g_iconFont.clear(); g_nerd = false;
    Com<IDWriteFontCollection> fc;
    if (FAILED(g_dw->GetSystemFontCollection(fc.put(), FALSE))) return;
    for (auto& f : g_set.fonts) if (fontHas(fc.p, f, 0)) { g_font = f; break; }
    // Icons come from the chosen font if it is a Nerd Font, else from the icon fonts Windows ships.
    if (fontHas(fc.p, g_font, 0xF011) && fontHas(fc.p, g_font, 0xF120)) { g_iconFont = g_font; g_nerd = true; return; }
    for (auto f : {L"Segoe Fluent Icons", L"Segoe MDL2 Assets"}) if (fontHas(fc.p, f, 0)) { g_iconFont = f; return; }
}
static void makeFormat(Com<IDWriteTextFormat>& f, const wstring& family, float size, DWRITE_FONT_WEIGHT w, bool wrap) {
    if (FAILED(g_dw->CreateTextFormat(family.c_str(), nullptr, w, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"", f.put()))) return;
    f->SetParagraphAlignment(wrap ? DWRITE_PARAGRAPH_ALIGNMENT_NEAR : DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    f->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
    Com<IDWriteInlineObject> dots;
    DWRITE_TRIMMING t = {DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
    if (SUCCEEDED(g_dw->CreateEllipsisTrimmingSign(f.p, dots.put()))) f->SetTrimming(&t, dots.p);
}
static void loadImage() {
    if (g_set.image.empty()) return;
    wstring p = expandEnv(g_set.image);
    if (p.size() > 1 && p[0] == L'"' && p.back() == L'"') p = p.substr(1, p.size() - 2);
    bool absolute = p.size() > 1 && (p[1] == L':' || (p[0] == L'\\' && p[1] == L'\\'));
    if (!absolute) p = settingsDir() + L"\\" + p;
    Com<IWICImagingFactory> f; Com<IWICBitmapDecoder> d; Com<IWICBitmapFrameDecode> fr;
    Com<IWICBitmapScaler> sc; Com<IWICFormatConverter> cv;
    UINT w = 0, h = 0;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(f.put()))) ||
        FAILED(f->CreateDecoderFromFilename(p.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, d.put())) ||
        FAILED(d->GetFrame(0, fr.put())) || FAILED(fr->GetSize(&w, &h)) || !w || !h) return;
    // Shrink big wallpapers to the size actually shown, so memory use does not depend on the file.
    double k = std::min(1.0, std::max(g_set.width * g_scale / (double)w, g_set.height * g_scale / (double)h));
    IWICBitmapSource* src = fr.p;
    if (k < 1 && SUCCEEDED(f->CreateBitmapScaler(sc.put())) &&
        SUCCEEDED(sc->Initialize(fr.p, std::max(1u, (UINT)(w * k)), std::max(1u, (UINT)(h * k)), WICBitmapInterpolationModeFant))) src = sc.p;
    if (SUCCEEDED(f->CreateFormatConverter(cv.put())) &&
        SUCCEEDED(cv->Initialize(src, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeMedianCut)))
        g_s->rt->CreateBitmapFromWicBitmap(cv.p, nullptr, g_s->image.put());
}

// ---------------------------------------------------------------- opening and closing

// FloatBar has one window per screen. All are told, with a point on the menu's screen, so the right start button
// lights even when the Windows key or the hotkey opened the menu.
static void tellBar(bool open) {
    LPARAM where = MAKELONG(g_menuCentre.x, g_menuCentre.y);
    for (HWND bar = nullptr; (bar = FindWindowExW(nullptr, bar, L"FloatBar.Window", nullptr)) != nullptr;)
        PostMessageW(bar, g_msgState, open, where);
}
static bool barOn(HMONITOR mon, RECT& r) {
    for (HWND bar = nullptr; (bar = FindWindowExW(nullptr, bar, L"FloatBar.Window", nullptr)) != nullptr;)
        if (IsWindowVisible(bar) && MonitorFromWindow(bar, MONITOR_DEFAULTTONEAREST) == mon && GetWindowRect(bar, &r)) return true;
    return false;
}
static bool makeSurface() {
    g_s.reset(new Surface);
    g_s->size = {(LONG)std::ceil((g_set.width + SHADOW * 2) * g_scale), (LONG)std::ceil((g_set.height + SHADOW * 2) * g_scale)};
    BITMAPINFO bi = {};
    bi.bmiHeader = {sizeof(BITMAPINFOHEADER), g_s->size.cx, -g_s->size.cy, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
    g_s->dc = CreateCompatibleDC(nullptr);
    g_s->bmp = CreateDIBSection(g_s->dc, &bi, DIB_RGB_COLORS, &g_s->bits, nullptr, 0);
    if (!g_s->bmp || !createTarget()) { g_s.reset(); return false; }
    g_s->old = SelectObject(g_s->dc, g_s->bmp);
    chooseFonts();
    float fs = g_set.fontSize;
    makeFormat(g_s->normal, g_font, fs, DWRITE_FONT_WEIGHT_NORMAL, false);
    makeFormat(g_s->small_, g_font, fs - 1.5f, DWRITE_FONT_WEIGHT_NORMAL, false);
    makeFormat(g_s->big, g_font, fs + 6, DWRITE_FONT_WEIGHT_BOLD, false);
    makeFormat(g_s->tile, g_font, fs - 1, DWRITE_FONT_WEIGHT_NORMAL, true);
    makeFormat(g_s->icon, g_iconFont.empty() ? g_font : g_iconFont, fs + 3, DWRITE_FONT_WEIGHT_NORMAL, false);
    if (!g_s->normal || !g_s->small_ || !g_s->big || !g_s->tile || !g_s->icon) { g_s.reset(); return false; }
    makeShadow();
    loadImage();
    return true;
}
// button: the start button that was clicked, or null to use the screen the mouse is on.
static void place(const RECT* button) {
    RECT a = {};
    bool have = button != nullptr;
    if (button) { a = *button; g_mon = MonitorFromRect(&a, MONITOR_DEFAULTTONEAREST); }
    else {
        POINT cur = {0, 0};
        GetCursorPos(&cur);
        g_mon = MonitorFromPoint(cur, MONITOR_DEFAULTTOPRIMARY);
        have = barOn(g_mon, a);
        // Line up with the start button itself when this bar's button has been clicked before.
        auto k = g_buttons.find(g_mon);
        if (have && k != g_buttons.end() && k->second.left >= a.left && k->second.right <= a.right &&
            k->second.top >= a.top && k->second.bottom <= a.bottom) a = k->second;
    }
    HMONITOR mon = g_mon;
    MONITORINFO mi = {sizeof mi};
    GetMonitorInfoW(mon, &mi);
    UINT dx = 96, dy = 96;
    GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dx, &dy);
    g_scale = dx / 96.f;
    RECT& w = mi.rcMonitor;
    // Never larger than the screen it opens on.
    g_set.width = std::min(g_wantW, (w.right - w.left) / g_scale - 2 * GAP);
    g_set.height = std::min(g_wantH, (w.bottom - w.top) / g_scale - 2 * GAP);
    // Beside a bar, use the roomier side and shrink to it, so the menu never covers the bar on a short screen.
    bool beside = have && g_set.position == L"button", down = beside && a.top - w.top < w.bottom - a.bottom;
    if (beside) g_set.height = std::min(g_set.height, std::max(240.f, (down ? w.bottom - a.bottom : a.top - w.top) / g_scale - 2 * GAP));
    LONG pw = std::lround(g_set.width * g_scale), ph = std::lround(g_set.height * g_scale), gap = std::lround(GAP * g_scale), x, y;
    if (g_set.position == L"center") { x = (w.left + w.right - pw) / 2; y = (w.top + w.bottom - ph) / 2; }
    else if (have) {
        x = a.left;
        y = down ? a.bottom + gap : a.top - gap - ph;
    } else { x = mi.rcWork.left + gap; y = mi.rcWork.bottom - gap - ph; }
    x = std::max(w.left + gap, std::min(x, w.right - gap - pw));
    y = std::max(w.top, std::min(y, w.bottom - ph));
    LONG sh = std::lround(SHADOW * g_scale);
    g_pos = {x - sh, y - sh};
    g_menuCentre = {x + pw / 2, y + ph / 2};
}
static void headerText() {
    wchar_t u[256] = {}, h[256] = {};
    DWORD n = 256; GetUserNameW(u, &n);
    n = 256; GetComputerNameW(h, &n);
    g_user = g_set.title.empty() ? lower(wstring(u) + L"@" + h) : g_set.title;
    wchar_t b[32] = {};
    DWORD sz = sizeof b;
    RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"CurrentBuildNumber", RRF_RT_REG_SZ, nullptr, b, &sz);
    ULONGLONG m = GetTickCount64() / 60000;
    wstring up = m >= 1440 ? std::to_wstring(m / 1440) + L"d " + std::to_wstring(m / 60 % 24) + L"h"
                           : (m >= 60 ? std::to_wstring(m / 60) + L"h " : L"") + std::to_wstring(m % 60) + L"m";
    g_sub = wstring(_wtoi(b) >= 22000 ? L"win 11" : L"windows") + L" \u00B7 up " + up;
}
static void closeMenu() {
    if (!g_open) return;
    g_open = false;
    if (g_drag) ReleaseCapture();
    g_closeTime = GetTickCount64();
    KillTimer(g_wnd, TIMER_ANIM);
    ShowWindow(g_wnd, SW_HIDE);
    g_s.reset();  // give the drawing memory back while closed
    tellBar(false);
}
static void openMenu(const RECT* button = nullptr) {
    if (g_open) return;
    float before = g_scale;
    place(button);
    if (!makeSurface()) return;
    g_open = true;
    g_edit.reset(); g_editShift = 0; g_drag = 0; g_notice.clear(); g_armed = -1; g_popupApp = -1; g_hoverKind = NONE; g_hoverI = -1;
    g_view = g_set.view == L"all" ? ALL : g_set.view == L"frequent" ? FREQUENT : FAVOURITES;
    headerText();
    defaultPins();
    layout();
    selectFirst();
    GetCursorPos(&g_lastMouse);  // a still mouse must not steal the selection
    BOOL sys = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &sys, 0);
    if (g_set.animations && sys) {
        QueryPerformanceCounter(&g_animStart);
        SetTimer(g_wnd, TIMER_ANIM, 15, nullptr);
    } else g_animStart.QuadPart = 0;
    paint();
    SetWindowPos(g_wnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
    SetForegroundWindow(g_wnd);
    SetFocus(g_wnd);
    tellBar(true);
    // Installs and removals are picked up here, in the background, instead of watching for them.
    if (GetTickCount64() - g_scanTime > 60000 || g_scale > before) startScan();
}
static void toggle(const RECT* button = nullptr) {
    // A start button on another screen moves the menu there instead of only closing it.
    bool moving = g_open && button && MonitorFromRect(button, MONITOR_DEFAULTTONEAREST) != g_mon;
    if (!g_open || moving) { closeMenu(); openMenu(button); } else closeMenu();
}

// ---------------------------------------------------------------- hotkeys

static LRESULT CALLBACK keyHook(int code, WPARAM wp, LPARAM lp) {
    if (code == HC_ACTION) {
        auto* k = (KBDLLHOOKSTRUCT*)lp;
        if (!(k->flags & LLKHF_INJECTED)) {
            bool win = k->vkCode == VK_LWIN || k->vkCode == VK_RWIN, down = wp == WM_KEYDOWN || wp == WM_SYSKEYDOWN;
            if (win && down) { if (!g_winDown || !(GetAsyncKeyState(k->vkCode) & 0x8000)) { g_winDown = true; g_winAlone = true; } }
            else if (win) {
                bool alone = g_winDown && g_winAlone;
                g_winDown = false;
                // Win+click and similar must not open the menu.
                for (int b : {VK_LBUTTON, VK_RBUTTON, VK_MBUTTON}) if (GetAsyncKeyState(b) & 0x8000) alone = false;
                if (alone) {
                    // Hold back this key-up, press the registered Win+0xE8 hotkey, then release Win. Windows sees a
                    // shortcut rather than a lone tap, so its own menu stays shut, and WM_HOTKEY lets us take focus.
                    INPUT in[3] = {};
                    for (auto& i : in) i.type = INPUT_KEYBOARD;
                    in[0].ki.wVk = in[1].ki.wVk = (WORD)VK_MASK;
                    in[1].ki.dwFlags = KEYEVENTF_KEYUP;
                    in[2].ki.wVk = (WORD)k->vkCode;
                    in[2].ki.dwFlags = KEYEVENTF_KEYUP | KEYEVENTF_EXTENDEDKEY;
                    if (SendInput(3, in, sizeof(INPUT)) == 3) return 1;
                }
            } else if (down) g_winAlone = false;
        }
    }
    return CallNextHookEx(nullptr, code, wp, lp);
}
// The hook has a thread of its own, so drawing or loading a picture never delays typing anywhere,
// and Windows never drops the hook for being slow.
static DWORD WINAPI hookThread(void* ready) {
    MSG m;
    PeekMessageW(&m, nullptr, WM_USER, WM_USER, PM_NOREMOVE);  // creates the queue
    HHOOK h = SetWindowsHookExW(WH_KEYBOARD_LL, keyHook, GetModuleHandleW(nullptr), 0);
    SetEvent((HANDLE)ready);
    if (!h) return 1;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {}
    UnhookWindowsHookEx(h);
    return 0;
}
static void stopHook() {
    if (!g_hookThread) return;
    PostThreadMessageW(g_hookThreadId, WM_QUIT, 0, 0);
    WaitForSingleObject(g_hookThread, 1000);
    CloseHandle(g_hookThread);
    g_hookThread = nullptr;
}
static bool startHook() {
    g_winDown = false;
    HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!ready) return false;
    g_hookThread = CreateThread(nullptr, 0, hookThread, ready, 0, &g_hookThreadId);
    bool ok = false;
    if (g_hookThread) {
        WaitForSingleObject(ready, INFINITE);
        ok = WaitForSingleObject(g_hookThread, 20) == WAIT_TIMEOUT;  // still running means the hook is in
        if (!ok) stopHook();
    }
    CloseHandle(ready);
    return ok;
}
static void applyHotkeys() {
    UnregisterHotKey(g_wnd, HK_MAIN);
    UnregisterHotKey(g_wnd, HK_WINKEY);
    stopHook();
    g_hotkeyNote.clear();
    if (lower(g_set.hotkey) != L"none" && !g_set.hotkey.empty()) {
        Hotkey h = parseHotkey(g_set.hotkey);
        if (!h.vk) g_hotkeyNote = L"Hotkey not understood: " + g_set.hotkey;
        else if (!RegisterHotKey(g_wnd, HK_MAIN, h.mods | MOD_NOREPEAT, h.vk)) g_hotkeyNote = g_set.hotkey + L" is used by another app";
    }
    if (g_set.windowsKey) {
        bool ok = RegisterHotKey(g_wnd, HK_WINKEY, MOD_WIN, VK_MASK) != 0;
        if (ok && !startHook()) { UnregisterHotKey(g_wnd, HK_WINKEY); ok = false; }
        if (!ok) g_hotkeyNote = L"Could not take over the Windows key";
    }
}
static void reloadSettings() {
    std::string b;
    float oldIcon = g_set.iconSize;
    g_set = readSettings(readFile(settingsFile(), b) ? parseIni(b) : Ini());
    g_wantW = g_set.width; g_wantH = g_set.height;
    applyHotkeys();
    if (g_scanTime && g_set.iconSize > oldIcon) startScan();
    if (g_open) {
        auto k = g_buttons.find(g_mon);
        place(k == g_buttons.end() ? nullptr : &k->second);
        if (!makeSurface()) { closeMenu(); return; }
        g_animStart.QuadPart = 0;
        layout();
        paint();
    }
}

// ---------------------------------------------------------------- input

static void runApp(int app, bool admin) {
    wstring id = g_apps[app].id, target = launchTarget(g_apps[app]);
    g_counts[id]++;
    saveState();
    launch(target, L"", admin ? L"runas" : L"");
    closeMenu();
}
static void runTyped() {
    wstring q = trim(g_query), file = q, args;
    if (!q.empty() && q[0] == L'"') {
        size_t e = q.find(L'"', 1);
        if (e != wstring::npos) { file = q.substr(1, e - 1); args = trim(q.substr(e + 1)); }
    } else if (GetFileAttributesW(expandEnv(q).c_str()) == INVALID_FILE_ATTRIBUTES) {
        size_t s = q.find(L' ');
        if (s != wstring::npos) { file = q.substr(0, s); args = trim(q.substr(s)); }
    }
    launch(expandEnv(file), args);
    closeMenu();
}
static void activate(int cell, bool admin) {
    if (!selectable(cell)) return;
    if (g_cells[cell].app == -2) runTyped(); else runApp(g_cells[cell].app, admin);
}
static void togglePin(int app) {
    wstring id = g_apps[app].id;
    auto it = std::find(g_pins.begin(), g_pins.end(), id);
    if (it == g_pins.end()) g_pins.push_back(id); else g_pins.erase(it);
    g_pinsSaved = true;
    saveState();
    layout();
}
static void setView(int v) {
    g_view = (View)v; g_edit.replace(0, g_query.size(), L"");
    layout(); selectFirst(); paint();
}
static void queryChanged() { g_notice.clear(); g_armed = -1; g_popupApp = -1; layout(); selectFirst(); paint(); }

// Asks FloatBar about its pins. Returns 2 if the app is pinned afterwards, 1 if not, 0 if there is no bar to ask.
// The format is in CONTRACT.md, under "Pinning".
static int askBar(const wchar_t* action, int app) {
    HWND bar = FindWindowW(L"FloatBar.Window", nullptr);
    if (!bar) return 0;
    const App& a = g_apps[app];
    wstring target = launchTarget(a), exe;
    if (a.shortcut) {
        Com<IShellLinkW> link; Com<IPersistFile> file;
        wchar_t p[MAX_PATH] = {};
        if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(link.put()))) &&
            SUCCEEDED(link->QueryInterface(IID_PPV_ARGS(file.put()))) && SUCCEEDED(file->Load(target.c_str(), STGM_READ)) &&
            link->GetPath(p, MAX_PATH, nullptr, 0) == S_OK) exe = p;
    } else {
        static const PROPERTYKEY targetPath = {{0xb9b4b3fc, 0x2b51, 0x4a42, {0xb5, 0xd8, 0x32, 0x41, 0x46, 0xaf, 0xcf, 0x25}}, 2};
        Com<IShellItem2> it;
        PWSTR p = nullptr;
        if (SUCCEEDED(SHCreateItemFromParsingName(target.c_str(), nullptr, IID_PPV_ARGS(it.put()))) &&
            SUCCEEDED(it->GetString(targetPath, &p)) && p) exe = p;
        CoTaskMemFree(p);
    }
    if (exe.size() < 3 || exe[1] != L':') exe.clear();
    wstring msg = wstring(action) + L"\n" + target + L"\n" + exe + L"\n" + a.name;
    COPYDATASTRUCT cd = {g_msgPin, (DWORD)((msg.size() + 1) * sizeof(wchar_t)), (void*)msg.c_str()};
    DWORD_PTR result = 0;
    if (!SendMessageTimeoutW(bar, WM_COPYDATA, (WPARAM)g_wnd, (LPARAM)&cd, SMTO_ABORTIFHUNG, 300, &result)) return 0;
    return result == 1 || result == 2 ? (int)result : 0;
}
static void openPopup(int cell, D2D1_POINT_2F at) {
    g_sel = cell; g_popupApp = g_cells[cell].app; g_popupAt = at; g_hoverKind = NONE; g_hoverI = -1;
    g_popupItems = {{L"Open", {0xF04B, 0xE768}, A_OPEN}, {L"Run as administrator", {0xF132, 0xEA18}, A_ADMIN},
                    {pinned(g_apps[g_popupApp].id) ? L"Remove from favourites" : L"Add to favourites", {0xF005, 0xE735}, A_FAVOURITE}};
    if (int state = askBar(L"query", g_popupApp))
        g_popupItems.push_back({state == 2 ? L"Unpin from taskbar" : L"Pin to taskbar", {0xF08D, 0xE718}, A_TASKBAR});
}
static void toggleTaskbarPin(int app) {
    int was = askBar(L"query", app), now = was ? askBar(was == 2 ? L"unpin" : L"pin", app) : 0;
    g_notice = !now || now == was ? L"The taskbar could not change that pin" : now == 2 ? L"Pinned to taskbar" : L"Unpinned from taskbar";
}

static const Hot* hit(float x, float y) {
    for (size_t i = g_hot.size(); i--;) if (inside(g_hot[i].r, x, y)) return &g_hot[i];
    return nullptr;
}
static D2D1_POINT_2F toDip(LPARAM lp) { return {GET_X_LPARAM(lp) / g_scale - SHADOW, GET_Y_LPARAM(lp) / g_scale - SHADOW}; }

static void updateHover(float x, float y) {
    const Hot* h = hit(x, y);
    Kind k = h ? h->kind : NONE;
    int i = h ? h->i : -1;
    if (g_popupApp >= 0 && k != K_POPUP) { k = NONE; i = -1; }
    if (k == g_hoverKind && i == g_hoverI) return;
    g_hoverKind = k; g_hoverI = i;
    if (k == K_APP || k == K_RUN) g_sel = i;
    if (k != K_POWER) g_armed = -1;
    paint();
}
static void leftClick(float x, float y) {
    const Hot* p = hit(x, y);
    if (g_popupApp >= 0) {
        int app = g_popupApp;
        g_popupApp = -1;
        if (p && p->kind == K_POPUP) switch (g_popupItems[p->i].action) {
            case A_OPEN: runApp(app, false); return;
            case A_ADMIN: runApp(app, true); return;
            case A_FAVOURITE: togglePin(app); break;
            case A_TASKBAR: toggleTaskbarPin(app); break;
        }
        paint();
        return;
    }
    if (!p) return;
    Hot h = *p;
    switch (h.kind) {
    case K_VIEW: setView(h.i); break;
    case K_PLACE: launch(expandEnv(g_set.places[h.i].target)); closeMenu(); break;
    case K_APP: case K_RUN: activate(h.i, false); break;
    case K_GEAR: {
        bool file = GetFileAttributesW(settingsFile().c_str()) != INVALID_FILE_ATTRIBUTES;
        if (file) launch(L"notepad.exe", L"\"" + settingsFile() + L"\""); else launch(settingsDir());
        closeMenu();
        break;
    }
    case K_POWER:
        if (g_set.confirmPower && h.i >= P_SIGNOUT && g_armed != h.i) { g_armed = h.i; paint(); break; }
        closeMenu();
        doPower(h.i);
        break;
    default: break;
    }
}
static void moveSel(int d) {
    if (g_cells.empty()) return;
    int n = (int)g_cells.size(), i = g_sel;
    int step = d < 0 ? -1 : 1;
    if (!selectable(i)) i = d > 0 ? -1 : n;
    if (std::abs(d) > 1) {
        if (i + d >= 0 && i + d < n) i += d;
        else if (d > 0 && i / g_set.columns < (n - 1) / g_set.columns) i = n - 1;  // short last row
    } else do i += step; while (i >= 0 && i < n && !selectable(i));
    if (selectable(i)) g_sel = i;
    ensureVisible();
    paint();
}
static void copyText(const wstring& t) {
    if (t.empty() || !OpenClipboard(g_wnd)) return;
    EmptyClipboard();
    if (HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, (t.size() + 1) * sizeof(wchar_t))) {
        void* p = GlobalLock(h);
        if (p) { memcpy(p, t.c_str(), (t.size() + 1) * sizeof(wchar_t)); GlobalUnlock(h); }
        if (!p || !SetClipboardData(CF_UNICODETEXT, h)) GlobalFree(h);
    }
    CloseClipboard();
}
static wstring clipboardText() {
    wstring out;
    if (!OpenClipboard(g_wnd)) return out;
    if (HANDLE h = GetClipboardData(CF_UNICODETEXT)) if (auto* t = (const wchar_t*)GlobalLock(h)) {
        for (; *t && out.size() < TextBox::LIMIT; t++) {
            if (*t >= 32 && *t != 127) out += *t;
            else if (!out.empty() && out.back() != L' ') out += L' ';  // line breaks and tabs become one space
        }
        GlobalUnlock(h);
    }
    CloseClipboard();
    return out;
}
// The usual Windows text box keys. Returns false if the key is not for the search box.
static bool editKey(WPARAM vk, bool ctrl, bool shift) {
    TextBox& e = g_edit;
    wstring before = e.s;
    if (ctrl && !shift && vk == 'A') e.selectAll();
    else if ((ctrl && !shift && vk == 'C') || (ctrl && vk == VK_INSERT)) copyText(e.selection());
    else if ((ctrl && !shift && vk == 'X') || (!ctrl && shift && vk == VK_DELETE)) { if (e.selected()) { copyText(e.selection()); e.insert(L""); } }
    else if ((ctrl && vk == 'V') || (!ctrl && shift && vk == VK_INSERT)) e.insert(clipboardText());
    else if (ctrl && !shift && vk == 'Z') e.undo();
    else if (ctrl && (vk == 'Y' || vk == 'Z')) e.redo();
    else if (e.s.empty()) return false;  // arrows and the rest move through the apps while the box is empty
    else if (vk == VK_DELETE) e.erase(ctrl ? e.wordRight(e.caret) : e.right(e.caret));
    else if (vk == VK_LEFT) e.move(ctrl ? e.wordLeft(e.caret) : e.selected() && !shift ? e.from() : e.left(e.caret), shift);
    else if (vk == VK_RIGHT) e.move(ctrl ? e.wordRight(e.caret) : e.selected() && !shift ? e.to() : e.right(e.caret), shift);
    else if (vk == VK_HOME) e.move(0, shift);
    else if (vk == VK_END) e.move(e.s.size(), shift);
    else return false;
    if (e.s != before) queryChanged(); else paint();
    return true;
}
static void key(WPARAM vk) {
    bool ctrl = GetKeyState(VK_CONTROL) < 0, shift = GetKeyState(VK_SHIFT) < 0;
    if (GetKeyState(VK_MENU) < 0) ctrl = false;  // AltGr reports Ctrl+Alt, and types letters on many keyboards
    bool grid = trim(g_query).empty() && g_view != ALL;
    if (vk == VK_CONTROL || vk == VK_SHIFT || vk == VK_MENU) return;
    if (g_popupApp >= 0) { g_popupApp = -1; if (vk == VK_ESCAPE) { paint(); return; } }
    if (editKey(vk, ctrl, shift)) return;
    switch (vk) {
    case VK_ESCAPE: if (g_query.empty()) closeMenu(); else { g_edit.replace(0, g_query.size(), L""); queryChanged(); } break;
    case VK_RETURN: activate(g_sel, ctrl && shift); break;
    case VK_DOWN: moveSel(grid ? g_set.columns : 1); break;
    case VK_UP: moveSel(grid ? -g_set.columns : -1); break;
    case VK_LEFT: if (grid) moveSel(-1); break;
    case VK_RIGHT: if (grid) moveSel(1); break;
    case VK_NEXT: for (int i = 0; i < 6; i++) moveSel(1); break;
    case VK_PRIOR: for (int i = 0; i < 6; i++) moveSel(-1); break;
    case VK_TAB: setView((g_view + (shift ? 2 : 1)) % 3); break;
    case 'P': if (ctrl && selectable(g_sel) && g_cells[g_sel].app >= 0) { togglePin(g_cells[g_sel].app); paint(); } break;
    }
}
static void typed(wchar_t c) {
    wstring before = g_query;
    if (c == 8) g_edit.erase(g_edit.left(g_edit.caret));
    else if (c == 127) g_edit.erase(g_edit.wordLeft(g_edit.caret));  // Ctrl+Backspace
    else if (c >= 32) g_edit.insert(wstring(1, c), true);
    if (g_query != before) queryChanged();
}
static bool inSearch(D2D1_POINT_2F d) { return g_popupApp < 0 && inside(searchBox(), d.x, d.y); }
static void searchMouseDown(float x, bool twice, bool shift) {
    DWORD now = (DWORD)GetMessageTime();
    if (twice) { g_edit.selectWord(queryPosAt(x)); g_doubleAt = now; g_drag = 2; }
    else if (g_doubleAt && now - g_doubleAt < GetDoubleClickTime()) { g_edit.selectAll(); g_doubleAt = 0; g_drag = 2; }
    else { g_edit.move(queryPosAt(x), shift); g_drag = 1; }
    SetCapture(g_wnd);
    paint();
}

static void takeApps(vector<App>& fresh) {
    std::map<wstring, App*> old;
    for (auto& a : g_apps) old[a.id] = &a;
    for (auto& a : fresh) {
        auto o = old.find(a.id);
        if (o != old.end()) { a.icon = o->second->icon; a.px.swap(o->second->px); }
    }
    wstring sel = selectable(g_sel) && g_cells[g_sel].app >= 0 ? g_apps[g_cells[g_sel].app].id : L"";
    g_popupApp = -1;
    g_apps.swap(fresh);
    defaultPins();
    layout();
    if (g_open) {
        g_sel = -1;
        for (int i = 0; i < (int)g_cells.size(); i++) if (g_cells[i].app >= 0 && g_apps[g_cells[i].app].id == sel) g_sel = i;
        if (g_sel < 0) selectFirst();
        paint();
    }
}

static LRESULT CALLBACK wndProc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    if (m == g_msgToggle && m) {
        if (!g_open && GetTickCount64() - g_closeTime < 200) return 0;
        RECT a = {GET_X_LPARAM(wp), GET_Y_LPARAM(wp), GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        bool real = a.right > a.left && a.bottom > a.top;  // a second FloatMenu.exe sends an empty one
        if (real) g_buttons[MonitorFromRect(&a, MONITOR_DEFAULTTONEAREST)] = a;
        toggle(real ? &a : nullptr);
        return 0;
    }
    if (m == g_msgQuit && m) { closeMenu(); DestroyWindow(w); return 0; }
    switch (m) {
    case WM_HOTKEY: toggle(); return 0;
    case WM_ACTIVATE: if (LOWORD(wp) == WA_INACTIVE) closeMenu(); return 0;
    case WM_TIMER:
        if (wp == TIMER_ANIM && g_s) {
            present();
            if (animProgress() >= 1) { KillTimer(w, TIMER_ANIM); g_animStart.QuadPart = 0; }
        }
        return 0;
    case WM_MOUSEMOVE: {
        if (!g_open) return 0;
        POINT p; GetCursorPos(&p);
        if (p.x == g_lastMouse.x && p.y == g_lastMouse.y) return 0;
        g_lastMouse = p;
        TRACKMOUSEEVENT t = {sizeof t, TME_LEAVE, w, 0};
        TrackMouseEvent(&t);
        auto d = toDip(lp);
        if (g_drag) {
            size_t at = g_drag == 1 ? queryPosAt(d.x) : g_edit.caret;
            if (at != g_edit.caret) { g_edit.move(at, true); paint(); }
            return 0;
        }
        updateHover(d.x, d.y);
        return 0;
    }
    case WM_MOUSELEAVE: if (g_open) updateHover(-1000, -1000); return 0;
    case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK:
        if (g_open) { auto d = toDip(lp); if (inSearch(d)) searchMouseDown(d.x, m == WM_LBUTTONDBLCLK, (wp & MK_SHIFT) != 0); }
        return 0;
    case WM_CAPTURECHANGED: g_drag = 0; return 0;
    case WM_SETCURSOR: {
        POINT p; GetCursorPos(&p); ScreenToClient(w, &p);
        bool beam = g_open && LOWORD(lp) == HTCLIENT && inSearch(toDip(MAKELPARAM(p.x, p.y)));
        SetCursor(LoadCursorW(nullptr, beam ? IDC_IBEAM : IDC_ARROW));
        return TRUE;
    }
    case WM_LBUTTONUP:
        if (g_drag) { ReleaseCapture(); return 0; }  // the end of a text selection is not a click
        if (g_open) { auto d = toDip(lp); leftClick(d.x, d.y); } return 0;
    case WM_RBUTTONUP:
        if (g_open) {
            auto d = toDip(lp);
            g_popupApp = -1;
            const Hot* h = hit(d.x, d.y);
            g_notice.clear();
            if (h && h->kind == K_APP) openPopup(h->i, d);
            paint();
        }
        return 0;
    case WM_MOUSEWHEEL:
        if (g_open) {
            D2D1_RECT_F c = contentRect();
            g_popupApp = -1;
            g_scroll = std::max(0.f, std::min(g_scroll - GET_WHEEL_DELTA_WPARAM(wp) * .8f, g_contentH - (c.bottom - c.top)));
            paint();
            POINT p = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ScreenToClient(w, &p);
            updateHover(p.x / g_scale - SHADOW, p.y / g_scale - SHADOW);
        }
        return 0;
    case WM_KEYDOWN: if (g_open) key(wp); return 0;
    case WM_CHAR: if (g_open) typed((wchar_t)wp); return 0;
    case WM_APPS: { std::unique_ptr<vector<App>> v((vector<App>*)lp); takeApps(*v); return 0; }
    case WM_ICON: {
        std::unique_ptr<IconMsg> i((IconMsg*)lp);
        for (auto& a : g_apps) if (a.id == i->id) { a.icon = i->size; a.px.swap(i->px); }
        if (g_s) g_s->icons.erase(i->id);
        MSG next;  // repaint once per batch, not once per icon
        if (g_open && !PeekMessageW(&next, w, WM_ICON, WM_ICON, PM_NOREMOVE)) paint();
        return 0;
    }
    case WM_SCANDONE: g_scanning = false; return 0;
    case WM_DISPLAYCHANGE: g_buttons.clear(); closeMenu(); return 0;
    case WM_ENDSESSION: if (wp) DestroyWindow(w); return 0;
    case WM_CLOSE: closeMenu(); return 0;  // Alt+F4 closes the menu, not the program
    case WM_DESTROY: stopHook(); PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(w, m, wp, lp);
}

// ---------------------------------------------------------------- start

#ifndef FLOATMENU_TEST
int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    g_msgToggle = RegisterWindowMessageW(L"FloatMenu.Toggle");
    g_msgQuit = RegisterWindowMessageW(L"FloatMenu.Quit");
    g_msgState = RegisterWindowMessageW(L"FloatBar.MenuState");
    g_msgPin = RegisterWindowMessageW(L"FloatBar.Pin");
    QueryPerformanceFrequency(&g_freq);

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    wstring mode = argc > 1 ? argv[1] : L"";
    WPARAM tw = 0; LPARAM tl = 0;
    if (mode == L"--toggle" && argc >= 6) {
        tw = (WPARAM)MAKELONG(_wtoi(argv[2]), _wtoi(argv[3]));
        tl = (LPARAM)MAKELONG(_wtoi(argv[4]), _wtoi(argv[5]));
    }
    LocalFree(argv);

    HANDLE once = CreateMutexW(nullptr, TRUE, L"Local\\FloatMenu.Running");
    if (mode == L"--quit" || (once && GetLastError() == ERROR_ALREADY_EXISTS)) {
        HWND other = nullptr;
        for (int i = 0; i < 20 && !(other = FindWindowW(L"FloatMenu.Window", nullptr)) && mode != L"--quit"; i++) Sleep(50);
        if (other && mode != L"--background") {
            DWORD pid = 0;
            GetWindowThreadProcessId(other, &pid);
            AllowSetForegroundWindow(pid);
            PostMessageW(other, mode == L"--quit" ? g_msgQuit : g_msgToggle, tw, tl);
        }
        return 0;
    }

    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 1;
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &g_d2d)) ||
        FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), (IUnknown**)&g_dw))) {
        MessageBoxW(nullptr, L"Direct2D or DirectWrite could not start.", L"FloatMenu", MB_ICONERROR);
        return 1;
    }
    WNDCLASSEXW wc = {sizeof wc};
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = wndProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"FloatMenu.Window";
    RegisterClassExW(&wc);
    g_wnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_TOPMOST, wc.lpszClassName, L"FloatMenu", WS_POPUP,
                            0, 0, 0, 0, nullptr, nullptr, inst, nullptr);
    if (!g_wnd) return 1;

    CreateDirectoryW(settingsDir().c_str(), nullptr);  // so there is a folder to watch; the bar writes the file
    loadState();
    reloadSettings();
    place(nullptr);  // learns the screen scale, so icons load at the right size
    startScan();
    if (mode != L"--background") PostMessageW(g_wnd, g_msgToggle, tw, tl);

    HANDLE watch = FindFirstChangeNotificationW(settingsDir().c_str(), FALSE, FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_FILE_NAME);
    DWORD handles = watch == INVALID_HANDLE_VALUE ? 0 : 1;
    std::string seen;
    readFile(settingsFile(), seen);
    for (;;) {
        DWORD r = MsgWaitForMultipleObjectsEx(handles, &watch, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        if (handles && r == WAIT_OBJECT_0) {
            Sleep(60);  // let the editor finish writing
            FindNextChangeNotification(watch);
            std::string now;
            readFile(settingsFile(), now);
            if (now != seen) { seen = now; reloadSettings(); }
            continue;
        }
        MSG m;
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
            if (m.message == WM_QUIT) { ExitProcess(0); }  // a scan thread may still be inside the shell
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
    }
}
#endif
