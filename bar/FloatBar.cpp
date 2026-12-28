// FloatBar: a floating, Plasma-style taskbar for Windows 11.
// Plain Win32 + Direct2D (software) + DirectWrite + WIC. It sleeps until something happens.
#include <initguid.h>
#include "common.h"
#include <windowsx.h>
#include <d2d1.h>
#include <d2d1helper.h>
#include <dwrite.h>
#include <wincodec.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <psapi.h>
#include <tlhelp32.h>
#include <uiautomationclient.h>
#include <propsys.h>
#include <commdlg.h>
#include <wtsapi32.h>
#include <cmath>
#include <cstring>
#include <ctime>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include "live.h"

// ---------------------------------------------------------------- the Windows taskbar: hide and restore

static const wchar_t kRegKey[] = L"Software\\FloatBar";
static const wchar_t kRegState[] = L"SavedTaskbarState"; // present only while we have the Windows taskbar hidden

static bool isWindowsTaskbar(HWND h) {
    wchar_t c[64] = L"";
    GetClassNameW(h, c, 64);
    return !wcscmp(c, L"Shell_TrayWnd") || !wcscmp(c, L"Shell_SecondaryTrayWnd");
}
static void showWindowsTaskbars(bool show) {
    for (const wchar_t* cls : {L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd"})
        for (HWND h = nullptr; (h = FindWindowExW(nullptr, h, cls, nullptr));)
            if (!!IsWindowVisible(h) != show) ShowWindowAsync(h, show ? SW_SHOWNA : SW_HIDE);
}
// Makes the main Windows taskbar fully see-through, and transparent to clicks, while it still counts as shown.
static void ghostWindowsTaskbar(bool on) {
    HWND h = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (!h) return;
    LONG_PTR ex = GetWindowLongPtrW(h, GWL_EXSTYLE);
    if (!(ex & WS_EX_LAYERED)) {
        if (!on) return; // never made see-through
        SetWindowLongPtrW(h, GWL_EXSTYLE, ex | WS_EX_LAYERED);
    }
    SetLayeredWindowAttributes(h, 0, on ? 0 : 255, LWA_ALPHA);
}
static bool savedTaskbarState(DWORD& v) {
    DWORD cb = sizeof v;
    return RegGetValueW(HKEY_CURRENT_USER, kRegKey, kRegState, RRF_RT_REG_DWORD, nullptr, &v, &cb) == ERROR_SUCCESS;
}
static void setTaskbarState(DWORD s) {
    APPBARDATA d = {sizeof d};
    d.hWnd = FindWindowW(L"Shell_TrayWnd", nullptr);
    d.lParam = (LPARAM)s;
    if (d.hWnd) SHAppBarMessage(ABM_SETSTATE, &d);
}
static bool hideWindowsTaskbar() {
    if (!FindWindowW(L"Shell_TrayWnd", nullptr)) return false;
    DWORD saved;
    if (!savedTaskbarState(saved)) { // still there after a crash: then it, not the current state, is the user's choice
        APPBARDATA d = {sizeof d};
        saved = (DWORD)SHAppBarMessage(ABM_GETSTATE, &d);
        if (RegSetKeyValueW(HKEY_CURRENT_USER, kRegKey, kRegState, REG_DWORD, &saved, sizeof saved) != ERROR_SUCCESS)
            return false; // no way back on record, so do not hide it
    }
    setTaskbarState(saved | ABS_AUTOHIDE); // auto-hide frees the space the Windows taskbar keeps for itself
    showWindowsTaskbars(false);
    return true;
}
static void restoreWindowsTaskbar() {
    DWORD saved;
    if (savedTaskbarState(saved)) {
        setTaskbarState(saved);
        RegDeleteKeyValueW(HKEY_CURRENT_USER, kRegKey, kRegState);
    }
    ghostWindowsTaskbar(false);
    showWindowsTaskbars(true);
}

// The windows that have screen space reserved, in memory shared with the guard so that it can free the space.
struct Reserved { LONG count; UINT64 window[128]; };
static Reserved* gReserved;
static void openReserved() { // stays open until this process ends
    HANDLE h = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(Reserved), L"Local\\FloatBar.Reserved");
    if (h) gReserved = (Reserved*)MapViewOfFile(h, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Reserved));
}
static void noteReserved(HWND h, bool on) {
    if (!gReserved) return;
    LONG& n = gReserved->count;
    if (on && n < (LONG)ARRAYSIZE(gReserved->window)) gReserved->window[n++] = (UINT_PTR)h;
    for (LONG i = 0; !on && i < n; i++)
        if (gReserved->window[i] == (UINT_PTR)h) { gReserved->window[i] = gReserved->window[--n]; return; }
}

// Ends the start menu, and can wait until it is gone so that its files are free.
static void quitMenu(DWORD waitMs) {
    HWND menu = FindWindowW(L"FloatMenu.Window", nullptr);
    if (!menu) return;
    DWORD pid = 0;
    GetWindowThreadProcessId(menu, &pid);
    HANDLE p = waitMs ? OpenProcess(SYNCHRONIZE, FALSE, pid) : nullptr;
    PostMessageW(menu, RegisterWindowMessageW(L"FloatMenu.Quit"), 0, 0);
    if (p) { WaitForSingleObject(p, waitMs); CloseHandle(p); }
}

// A second, tiny copy of this program. It waits for the bar to end for any reason, puts the Windows taskbar back,
// and ends the start menu, which would otherwise be left running after a crash.
static int runGuard(DWORD pid) {
    openReserved();
    HANDLE bar = OpenProcess(SYNCHRONIZE | PROCESS_TERMINATE, FALSE, pid);
    RegisterHotKey(nullptr, 1, MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_NOREPEAT, 'B');
    while (bar) {
        DWORD r = MsgWaitForMultipleObjects(1, &bar, FALSE, INFINITE, QS_ALLINPUT);
        if (r != WAIT_OBJECT_0 + 1) break;
        MSG m;
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE))
            if (m.message == WM_HOTKEY) TerminateProcess(bar, 3); // the way out if the bar is frozen
    }
    for (LONG i = 0; gReserved && i < gReserved->count; i++) { // after a crash, give back the reserved screen space
        APPBARDATA d = {sizeof d};
        d.hWnd = (HWND)(UINT_PTR)gReserved->window[i];
        SHAppBarMessage(ABM_REMOVE, &d);
    }
    DWORD saved;
    if (savedTaskbarState(saved)) restoreWindowsTaskbar();
    quitMenu(0);
    return 0;
}

// ---------------------------------------------------------------- start at sign-in

static const wchar_t kRun[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static const wchar_t kApproved[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\Run";

static bool startsAtSignIn() {
    if (RegGetValueW(HKEY_CURRENT_USER, kRun, L"FloatBar", RRF_RT_REG_SZ, nullptr, nullptr, nullptr)) return false;
    BYTE b[32] = {};
    DWORD cb = sizeof b; // Task Manager records "disabled" here with an odd first byte
    return RegGetValueW(HKEY_CURRENT_USER, kApproved, L"FloatBar", RRF_RT_REG_BINARY, nullptr, b, &cb) || !(b[0] & 1);
}
static void setStartsAtSignIn(bool on);
// If FloatBar was moved or updated into another folder, sign-in should start this copy, not the old one.
static void refreshSignIn() { if (startsAtSignIn()) setStartsAtSignIn(true); }
static void setStartsAtSignIn(bool on) {
    RegDeleteKeyValueW(HKEY_CURRENT_USER, kApproved, L"FloatBar");
    if (on) {
        wstring v = L"\"" + exePath() + L"\"";
        RegSetKeyValueW(HKEY_CURRENT_USER, kRun, L"FloatBar", REG_SZ, v.c_str(), (DWORD)((v.size() + 1) * 2));
    } else {
        RegDeleteKeyValueW(HKEY_CURRENT_USER, kRun, L"FloatBar");
    }
}

// ---------------------------------------------------------------- picture chooser (runs as its own short-lived process)

// Size and date of a file, to notice when a picture is replaced under the same name.
static wstring fileStamp(const wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA a = {};
    if (path.empty() || !GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &a)) return L"-";
    return std::to_wstring(a.nFileSizeLow) + L"." + std::to_wstring(a.ftLastWriteTime.dwHighDateTime) + L"." +
           std::to_wstring(a.ftLastWriteTime.dwLowDateTime);
}

// Keeps one copy per use, images\start-button.* or images\taskbar-background.*, and replaces it each time.
// Only files with those two names are ever removed, so the chosen original and anything else in the folder stay.
static bool usePicture(const wstring& file, bool start) {
    wstring dir = settingsDir() + L"\\images", stem = start ? L"start-button" : L"taskbar-background";
    CreateDirectoryW(dir.c_str(), nullptr);
    wstring from = baseName(file), ext;
    size_t dot = from.find_last_of(L'.');
    if (dot != wstring::npos) ext = lowerW(from.substr(dot));
    wstring name = stem + ext, dest = dir + L"\\" + name, part = dir + L"\\" + stem + L".new";
    if (lstrcmpiW(file.c_str(), dest.c_str())) {
        // Copy under another name first, so a failed copy leaves the current picture alone.
        if (!CopyFileW(file.c_str(), part.c_str(), FALSE)) { DeleteFileW(part.c_str()); return false; }
        SetFileAttributesW(part.c_str(), FILE_ATTRIBUTE_NORMAL); // a read-only original would block the next replacement
        if (!MoveFileExW(part.c_str(), dest.c_str(), MOVEFILE_REPLACE_EXISTING)) { DeleteFileW(part.c_str()); return false; }
    }
    if (!changeSetting(start ? "start" : "bar", "image", L"images\\" + name)) return false;
    WIN32_FIND_DATAW f; // the previous one, if it was another type
    HANDLE h = FindFirstFileW((dir + L"\\" + stem + L".*").c_str(), &f);
    for (BOOL ok = h != INVALID_HANDLE_VALUE; ok; ok = FindNextFileW(h, &f))
        if (lstrcmpiW(f.cFileName, name.c_str())) DeleteFileW((dir + L"\\" + f.cFileName).c_str());
    if (h != INVALID_HANDLE_VALUE) FindClose(h);
    return true;
}
static int runPicker(const wstring& what, const wstring& given) {
    bool start = what == L"start";
    wchar_t file[2048] = L"";
    OPENFILENAMEW o = {sizeof o};
    o.lpstrFilter = L"Pictures\0*.gif;*.png;*.jpg;*.jpeg;*.bmp;*.ico\0All files\0*.*\0";
    o.lpstrFile = file;
    o.nMaxFile = ARRAYSIZE(file);
    o.lpstrTitle = start ? L"Choose a start button picture or animated GIF" : L"Choose a taskbar background";
    o.Flags = OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR | OFN_EXPLORER;
    if (given.empty() && !GetOpenFileNameW(&o)) return 0;
    if (!usePicture(given.empty() ? wstring(file) : given, start)) {
        MessageBoxW(nullptr, L"The picture could not be saved in FloatBar's settings folder.", L"FloatBar", MB_ICONWARNING);
        return 1;
    }
    return 0;
}

static HANDLE spawn(const wstring& exe, const wstring& args) {
    wstring cmd = L"\"" + exe + L"\" " + args;
    STARTUPINFOW si = {sizeof si};
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(exe.c_str(), &cmd[0], nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) return nullptr;
    CloseHandle(pi.hThread);
    return pi.hProcess;
}

// ---------------------------------------------------------------- the hidden tray icons popup (its own short-lived process)
//
// The popup belongs to Explorer and has no official way in, so this presses the arrow on the Windows taskbar through
// UI Automation, the interface screen readers use. Two things about Windows 11 shape how:
//  - the arrow can only be pressed while the taskbar is up, not while it is hidden or tucked away by auto-hide
//  - the popup closes when the taskbar goes away
// So the taskbar is made see-through, brought up, and kept that way until the popup closes.
// This runs as its own process so that UI Automation is not kept in memory by the bar.

static wstring trayLog; // what happened, written to the temporary folder in case it has to be looked into
static void trayNote(const wstring& s) { trayLog += std::to_wstring(GetTickCount64() % 1000000) + L"  " + s + L"\r\n"; }
static int trayDone(int code) {
    trayNote(L"result " + std::to_wstring(code));
    wchar_t dir[MAX_PATH + 1] = L"";
    if (GetTempPathW(ARRAYSIZE(dir), dir)) writeFile(wstring(dir) + L"FloatBar-tray.txt", utf8(trayLog));
    return code;
}
static HWND trayPopup() {
    HWND h = FindWindowW(L"TopLevelWindowForOverflowXamlIsland", nullptr);
    DWORD cloaked = 0;
    RECT r;
    if (!h || !IsWindowVisible(h) || !GetWindowRect(h, &r) || IsRectEmpty(&r)) return nullptr;
    if (SUCCEEDED(DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked, sizeof cloaked)) && cloaked) return nullptr;
    return h;
}
static HWND waitForTrayPopup(int ms) {
    for (int t = 0; t < ms; t += 20) {
        if (HWND h = trayPopup()) return h;
        Sleep(20);
    }
    return trayPopup();
}
static bool pressTrayArrow() {
    HWND bar = FindWindowW(L"Shell_TrayWnd", nullptr);
    Com<IUIAutomation> ui;
    if (!bar || FAILED(CoCreateInstance(__uuidof(CUIAutomation), nullptr, CLSCTX_INPROC_SERVER, __uuidof(IUIAutomation), (void**)ui.put())))
        return false;
    Com<IUIAutomationElement> root, arrow;
    Com<IUIAutomationCondition> byClass;
    Com<IUIAutomationElementArray> found;
    VARIANT v;
    v.vt = VT_BSTR;
    v.bstrVal = SysAllocString(L"SystemTray.NormalButton");
    HRESULT hr = ui->ElementFromHandle(bar, root.put());
    if (SUCCEEDED(hr)) hr = ui->CreatePropertyCondition(UIA_ClassNamePropertyId, v, byClass.put());
    VariantClear(&v);
    if (FAILED(hr) || !root || !byClass || FAILED(root->FindAll(TreeScope_Descendants, byClass, found.put())) || !found) return false;
    int n = 0;
    found->get_Length(&n);
    for (int i = 0; i < n; i++) {
        Com<IUIAutomationElement> e;
        BSTR id = nullptr, name = nullptr;
        if (FAILED(found->GetElement(i, e.put())) || !e) continue;
        e->get_CurrentAutomationId(&id);
        e->get_CurrentName(&name);
        bool tray = id && !wcscmp(id, L"SystemTrayIcon"), named = name && lowerW(name).find(L"hidden") != wstring::npos;
        SysFreeString(id);
        SysFreeString(name);
        // In English it is called "Show Hidden Icons". In other languages it is the first of these buttons.
        if (tray && (named || !arrow)) arrow = e;
        if (tray && named) break;
    }
    if (!arrow) return false;
    trayNote(L"found the arrow among " + std::to_wstring(n) + L" buttons");
    Com<IUIAutomationInvokePattern> press;
    if (SUCCEEDED(arrow->GetCurrentPatternAs(UIA_InvokePatternId, __uuidof(IUIAutomationInvokePattern), (void**)press.put())) && press)
        return SUCCEEDED(press->Invoke());
    Com<IUIAutomationTogglePattern> toggle;
    if (SUCCEEDED(arrow->GetCurrentPatternAs(UIA_TogglePatternId, __uuidof(IUIAutomationTogglePattern), (void**)toggle.put())) && toggle)
        return SUCCEEDED(toggle->Toggle());
    return false;
}
static void tapKeys(std::initializer_list<WORD> keys);

// Puts the popup beside the button that was clicked, on that button's monitor.
static void placeTrayPopup(HWND h, const RECT& button) {
    MONITORINFO mi = {sizeof mi};
    GetMonitorInfoW(MonitorFromRect(&button, MONITOR_DEFAULTTONEAREST), &mi);
    const RECT& m = mi.rcMonitor;
    for (int again = 0; again < 3 && trayPopup(); again++) { // it may still be growing, or change size on a monitor with other scaling
        RECT r;
        if (!GetWindowRect(h, &r)) return;
        int w = r.right - r.left, ht = r.bottom - r.top, gap = 8;
        int x = std::max((int)m.left + gap, std::min((int)(button.left + button.right - w) / 2, (int)m.right - w - gap));
        int y = button.top - m.top > m.bottom - button.bottom ? button.top - ht - gap : button.bottom + gap;
        SetWindowPos(h, HWND_TOPMOST, x, y, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
        Sleep(60);
    }
}
// Tries to press the arrow until it is there to be pressed, then waits for the popup.
static HWND openTrayPopup(int ms) {
    for (ULONGLONG end = GetTickCount64() + ms; GetTickCount64() < end; Sleep(40)) {
        if (HWND h = trayPopup()) return h;
        if (pressTrayArrow()) return waitForTrayPopup(700);
    }
    return trayPopup();
}
static HWND bringUpAndOpen(HWND taskbar) {
    SetForegroundWindow(taskbar); // auto-hide keeps the taskbar up while it has the keyboard
    trayNote(GetForegroundWindow() == taskbar ? L"taskbar has the keyboard" : L"taskbar did not take the keyboard");
    if (HWND h = openTrayPopup(500)) return h;
    tapKeys({VK_LWIN, 'B'}); // Windows' own shortcut to the arrow
    for (int t = 0; t < 400 && !isWindowsTaskbar(GetForegroundWindow()); t += 20) Sleep(20);
    trayNote(isWindowsTaskbar(GetForegroundWindow()) ? L"Win+B reached the taskbar" : L"Win+B did not reach the taskbar");
    if (HWND h = openTrayPopup(500)) return h;
    // Enter is only sent if the taskbar really has the keyboard, so it can never land in another app.
    if (!isWindowsTaskbar(GetForegroundWindow())) return nullptr;
    trayNote(L"trying Enter");
    tapKeys({VK_RETURN});
    return waitForTrayPopup(700);
}
// Exit code: 0 = the popup was opened or closed, 1 = Windows did not cooperate.
static int runTray(const RECT& button, bool hidden) {
    static volatile bool opened = false;
    HANDLE limit = CreateThread(nullptr, 0, [](void*) -> DWORD { // never leave the bar waiting if Explorer hangs
        Sleep(8000);
        if (!opened) ExitProcess(1); // the bar makes the taskbar solid again
        return 0;
    }, nullptr, 0, nullptr);
    if (limit) CloseHandle(limit);
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (HWND open = trayPopup()) { // a second click closes it
        auto closed = [] { for (int t = 0; t < 15 && trayPopup(); t++) Sleep(20); return !trayPopup(); };
        SetForegroundWindow(open);
        if (GetForegroundWindow() == open) { tapKeys({VK_ESCAPE}); if (closed()) return 0; }
        if (pressTrayArrow()) closed();
        return 0;
    }
    HWND taskbar = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (!taskbar) return trayDone(1);
    if (hidden) {
        ghostWindowsTaskbar(true);
        ShowWindowAsync(taskbar, SW_SHOWNA);
        for (int t = 0; t < 300 && !IsWindowVisible(taskbar); t += 10) Sleep(10);
    }
    HWND popup = nullptr;
    for (int attempt = 0; attempt < 2; attempt++) {
        popup = hidden ? bringUpAndOpen(taskbar) : openTrayPopup(500);
        if (!popup && !hidden) popup = bringUpAndOpen(taskbar);
        if (!popup) break;
        trayNote(L"popup is open");
        opened = true;
        if (!attempt) placeTrayPopup(popup, button); // if moving it makes it close, the second time it stays where it is
        Sleep(250);
        if (trayPopup()) break;
        trayNote(L"popup closed by itself");
        popup = nullptr;
        opened = false;
    }
    if (hidden) { // the taskbar has to stay until the popup is done
        for (int gone = 0; popup && gone < 2; Sleep(60)) gone = trayPopup() ? 0 : gone + 1;
        DWORD saved;
        if (savedTaskbarState(saved)) ShowWindowAsync(taskbar, SW_HIDE); // unless FloatBar has quit in the meantime
        else trayNote(L"FloatBar no longer hides the taskbar");
        for (int t = 0; t < 500 && IsWindowVisible(taskbar); t += 10) Sleep(10);
        ghostWindowsTaskbar(false);
    }
    return trayDone(popup ? 0 : 1);
}

// ---------------------------------------------------------------- measuring CPU and RAM (also its own process)

struct Usage { wstring name; double cpu; SIZE_T ram; };
// CPU seconds used so far and memory in use, for every FloatBar and FloatMenu process except this one.
static std::map<DWORD, Usage> snapshot() {
    std::map<DWORD, Usage> out;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    PROCESSENTRY32W e = {sizeof e};
    for (BOOL ok = snap != INVALID_HANDLE_VALUE && Process32FirstW(snap, &e); ok; ok = Process32NextW(snap, &e)) {
        wstring name = lowerW(e.szExeFile);
        if ((name != L"floatbar.exe" && name != L"floatmenu.exe") || e.th32ProcessID == GetCurrentProcessId()) continue;
        HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, e.th32ProcessID);
        if (!p) continue;
        FILETIME a, b, k, u;
        PROCESS_MEMORY_COUNTERS m = {sizeof m};
        if (GetProcessTimes(p, &a, &b, &k, &u) && GetProcessMemoryInfo(p, &m, sizeof m)) {
            auto secs = [](FILETIME f) { return (((UINT64)f.dwHighDateTime << 32) | f.dwLowDateTime) / 1e7; };
            out[e.th32ProcessID] = {e.szExeFile, secs(k) + secs(u), m.WorkingSetSize};
        }
        CloseHandle(p);
    }
    if (snap != INVALID_HANDLE_VALUE) CloseHandle(snap);
    return out;
}
static int runMeasure(int seconds) {
    if (seconds < 1) seconds = 60;
    if (!FindWindowW(L"FloatBar.Window", nullptr)) {
        MessageBoxW(nullptr, L"FloatBar is not running. Start it first.", L"FloatBar", MB_ICONWARNING);
        return 1;
    }
    wstring ask = L"This measures FloatBar and FloatMenu for " + std::to_wstring(seconds) +
                  L" seconds, then shows the result.\n\nPress OK, then leave the PC alone.";
    if (MessageBoxW(nullptr, ask.c_str(), L"FloatBar", MB_OKCANCEL | MB_ICONINFORMATION) != IDOK) return 0;
    auto before = snapshot();
    ULONGLONG t0 = GetTickCount64();
    Sleep(seconds * 1000);
    auto after = snapshot();
    double wall = (GetTickCount64() - t0) / 1000.0, threads = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    MEMORYSTATUSEX mem = {sizeof mem};
    GlobalMemoryStatusEx(&mem);
    double cpu = 0, ram = 0;
    wchar_t line[256];
    wstring text;
    for (auto& a : after) {
        auto b = before.find(a.first);
        if (b == before.end()) continue;
        double c = 100 * (a.second.cpu - b->second.cpu) / wall / threads;
        swprintf(line, 256, L"%ls:  CPU %.3f%%,  RAM %.1f MB\n", a.second.name.c_str(), c, a.second.ram / 1048576.0);
        text += line;
        cpu += c;
        ram += (double)a.second.ram;
    }
    double share = 100 * ram / (double)mem.ullTotalPhys;
    swprintf(line, 256, L"\nTotal CPU: %.3f%% of the whole PC (%ls)\nTotal RAM: %.2f%% of %.0f GB (%ls)\n", cpu,
             cpu < 1 ? L"under 1%" : L"OVER 1%", share, mem.ullTotalPhys / 1073741824.0, share < 1 ? L"under 1%" : L"OVER 1%");
    MessageBoxW(nullptr, (text + line + L"\nPress Ctrl+C to copy this.").c_str(), L"FloatBar CPU and RAM", MB_OK);
    return 0;
}

// ---------------------------------------------------------------- graphics

static Com<ID2D1Factory> gD2D;
static Com<IDWriteFactory> gDW;
static Com<IWICImagingFactory> gWIC;
static Com<ID2D1DCRenderTarget> gRT;

static bool initGraphics() {
    // Loaded by hand so that the guard process, which never draws, does not pay for these libraries.
    HMODULE d2d = LoadLibraryExW(L"d2d1.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    HMODULE dw = LoadLibraryExW(L"dwrite.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!d2d || !dw) return false;
    typedef HRESULT(WINAPI * D2DCreate)(D2D1_FACTORY_TYPE, REFIID, const D2D1_FACTORY_OPTIONS*, void**);
    typedef HRESULT(WINAPI * DWCreate)(DWRITE_FACTORY_TYPE, REFIID, IUnknown**);
    auto mk2d = (D2DCreate)(void*)GetProcAddress(d2d, "D2D1CreateFactory");
    auto mkdw = (DWCreate)(void*)GetProcAddress(dw, "DWriteCreateFactory");
    if (!mk2d || !mkdw) return false;
    if (FAILED(mk2d(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory), nullptr, (void**)gD2D.put()))) return false;
    if (FAILED(mkdw(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), (IUnknown**)gDW.put()))) return false;
    return SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, __uuidof(IWICImagingFactory),
                                      (void**)gWIC.put()));
}
static bool initTarget() {
    if (gRT) return true;
    auto props = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
    if (FAILED(gD2D->CreateDCRenderTarget(&props, gRT.put()))) return false;
    gRT->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE); // ClearType needs an opaque background
    return true;
}

static D2D1_COLOR_F col(uint32_t c, float a = 1) { return D2D1::ColorF(c, a); }
static Com<ID2D1SolidColorBrush> brush(uint32_t c, float a = 1) {
    Com<ID2D1SolidColorBrush> b;
    gRT->CreateSolidColorBrush(col(c, a), b.put());
    return b;
}
static Com<ID2D1LinearGradientBrush> gradient(uint32_t c1, uint32_t c2, float a, float x0, float x1) {
    D2D1_GRADIENT_STOP s[2] = {{0, col(c1, a)}, {1, col(c2, a)}};
    Com<ID2D1GradientStopCollection> sc;
    Com<ID2D1LinearGradientBrush> b;
    gRT->CreateGradientStopCollection(s, 2, sc.put());
    if (sc) gRT->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({x0, 0}, {x1, 0}), sc, b.put());
    return b;
}

// A window whose pixels, including transparency, come from a bitmap in memory.
struct Surface {
    HWND hwnd = nullptr;
    HDC dc = nullptr;
    HBITMAP bmp = nullptr;
    HGDIOBJ old = nullptr;
    void* bits = nullptr;
    int x = 0, y = 0, w = 0, h = 0;
    bool resize(int nw, int nh) {
        if (dc && nw == w && nh == h) return true;
        release();
        BITMAPINFO bi = {};
        bi.bmiHeader = {sizeof(BITMAPINFOHEADER), nw, -nh, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
        dc = CreateCompatibleDC(nullptr);
        bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!bmp) { release(); return false; }
        old = SelectObject(dc, bmp);
        w = nw; h = nh;
        return true;
    }
    void release() {
        if (bmp) { SelectObject(dc, old); DeleteObject(bmp); }
        if (dc) DeleteDC(dc);
        dc = nullptr; bmp = nullptr; bits = nullptr; w = h = 0;
    }
    template <class F> bool render(RECT& r, F draw) {
        RECT all = {0, 0, w, h};
        if (!dc || !IntersectRect(&r, &r, &all) || !initTarget() || FAILED(gRT->BindDC(dc, &r))) return false;
        gRT->BeginDraw();
        gRT->SetTransform(D2D1::Matrix3x2F::Translation((float)-r.left, (float)-r.top));
        gRT->Clear(D2D1::ColorF(0, 0));
        draw();
        return SUCCEEDED(gRT->EndDraw());
    }
    // Repaints one rectangle and sends only that rectangle to the compositor.
    template <class F> bool paint(RECT r, F draw) {
        return render(r, draw) && present(r);
    }
    bool present(const RECT& r) {
        POINT src = {0, 0}, dst = {x, y};
        SIZE size = {w, h};
        BLENDFUNCTION bf = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        UPDATELAYEREDWINDOWINFO u = {sizeof u};
        u.pptDst = &dst; u.psize = &size; u.hdcSrc = dc; u.pptSrc = &src;
        u.pblend = &bf; u.dwFlags = ULW_ALPHA; u.prcDirty = &r;
        return UpdateLayeredWindowIndirect(hwnd, &u);
    }
};

static Com<ID2D1Bitmap> bitmapFrom(IWICBitmapSource* src, int w = 0, int h = 0) {
    Com<ID2D1Bitmap> out;
    if (!src || !initTarget()) return out;
    Com<IWICBitmapSource> cur;
    UINT sw = 0, sh = 0;
    src->GetSize(&sw, &sh);
    Com<IWICFormatConverter> fc;
    gWIC->CreateFormatConverter(fc.put());
    if (!fc || FAILED(fc->Initialize(src, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0,
                                     WICBitmapPaletteTypeCustom))) return out;
    Com<IWICBitmapScaler> sc;
    IWICBitmapSource* final = fc;
    if (w > 0 && h > 0 && ((int)sw != w || (int)sh != h)) {
        gWIC->CreateBitmapScaler(sc.put());
        if (!sc || FAILED(sc->Initialize(fc, w, h, WICBitmapInterpolationModeFant))) return out;
        final = sc;
    }
    gRT->CreateBitmapFromWicBitmap(final, nullptr, out.put());
    return out;
}

static Com<IWICBitmapDecoder> openPicture(const wstring& path) {
    Com<IWICBitmapDecoder> d;
    if (!path.empty())
        gWIC->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, d.put());
    return d;
}

static UINT metaUInt(IWICMetadataQueryReader* q, const wchar_t* name, UINT def) {
    if (!q) return def;
    PROPVARIANT v;
    PropVariantInit(&v);
    UINT r = def;
    if (SUCCEEDED(q->GetMetadataByName(name, &v))) {
        if (v.vt == VT_UI1) r = v.bVal;
        else if (v.vt == VT_UI2) r = v.uiVal;
        else if (v.vt == VT_UI4) r = v.ulVal;
    }
    PropVariantClear(&v);
    return r;
}

struct Frame { Com<ID2D1Bitmap> bmp; UINT ms; };

// Fits sw x sh inside a box, keeping its shape.
static void fitBox(UINT sw, UINT sh, int box, int& w, int& h) {
    float k = (float)box / std::max(1u, std::max(sw, sh));
    w = std::max(1, (int)lroundf(sw * k));
    h = std::max(1, (int)lroundf(sh * k));
}

// Decodes a GIF once, at the size it is shown, into a few small bitmaps. Playing it is then only a copy.
// Frames above the frame-rate limit are merged, and the total is held under 8 MB.
static std::vector<Frame> loadAnimation(IWICBitmapDecoder* dec, int box, float fps) {
    std::vector<Frame> out;
    UINT count = 0;
    dec->GetFrameCount(&count);
    if (!count) return out;
    GUID fmt = {};
    dec->GetContainerFormat(&fmt);
    if (!IsEqualGUID(fmt, GUID_ContainerFormatGif) || count == 1) {
        // Icons hold several sizes: take the largest.
        Com<IWICBitmapFrameDecode> best;
        UINT bw = 0, bh = 0;
        for (UINT i = 0; i < count; i++) {
            Com<IWICBitmapFrameDecode> f;
            UINT w = 0, h = 0;
            if (SUCCEEDED(dec->GetFrame(i, f.put())) && SUCCEEDED(f->GetSize(&w, &h)) && w > bw) { best = f; bw = w; bh = h; }
        }
        int w, h;
        fitBox(bw, bh, box, w, h);
        if (best) if (auto b = bitmapFrom(best, w, h)) out.push_back({b, 0});
        return out;
    }
    Com<IWICMetadataQueryReader> gq;
    dec->GetMetadataQueryReader(gq.put());
    UINT cw = metaUInt(gq, L"/logscrdesc/Width", 0), ch = metaUInt(gq, L"/logscrdesc/Height", 0);
    if (!cw || !ch || (uint64_t)cw * ch > 16u << 20) return out;
    int w, h;
    fitBox(cw, ch, box, w, h);

    std::vector<UINT> delay(count, 100);
    uint64_t total = 0;
    for (UINT i = 0; i < count; i++) {
        Com<IWICBitmapFrameDecode> f;
        Com<IWICMetadataQueryReader> q;
        if (SUCCEEDED(dec->GetFrame(i, f.put()))) f->GetMetadataQueryReader(q.put());
        UINT ms = metaUInt(q, L"/grctlext/Delay", 10) * 10;
        delay[i] = ms <= 10 ? 100 : ms; // what browsers do with 0 and 1
        total += delay[i];
    }
    float gap = 1000.0f / fps;
    float maxFrames = std::max(1.0f, (8u << 20) / (float)(w * h * 4));
    gap = std::max(gap, total / maxFrames);

    std::vector<uint32_t> canvas((size_t)cw * ch), before, px;
    uint64_t t = 0, shownAt = 0;
    for (UINT i = 0; i < count; i++) {
        Com<IWICBitmapFrameDecode> f;
        if (FAILED(dec->GetFrame(i, f.put()))) break;
        Com<IWICMetadataQueryReader> q;
        f->GetMetadataQueryReader(q.put());
        UINT fx = metaUInt(q, L"/imgdesc/Left", 0), fy = metaUInt(q, L"/imgdesc/Top", 0), fw = 0, fh = 0;
        UINT disposal = metaUInt(q, L"/grctlext/Disposal", 0);
        f->GetSize(&fw, &fh);
        if (!fw || !fh || (uint64_t)fw * fh > 16u << 20) break;
        Com<IWICFormatConverter> fc;
        gWIC->CreateFormatConverter(fc.put());
        if (!fc || FAILED(fc->Initialize(f, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0,
                                         WICBitmapPaletteTypeCustom))) break;
        px.resize((size_t)fw * fh);
        if (FAILED(fc->CopyPixels(nullptr, fw * 4, (UINT)(px.size() * 4), (BYTE*)px.data()))) break;
        if (disposal == 3) before = canvas;
        for (UINT y = 0; y < fh && fy + y < ch; y++)
            for (UINT x = 0; x < fw && fx + x < cw; x++)
                if (px[(size_t)y * fw + x] >> 24) canvas[(size_t)(fy + y) * cw + fx + x] = px[(size_t)y * fw + x];
        if (out.empty() || (float)(t - shownAt) >= gap - 1) {
            Com<IWICBitmap> whole;
            gWIC->CreateBitmapFromMemory(cw, ch, GUID_WICPixelFormat32bppPBGRA, cw * 4, (UINT)(canvas.size() * 4),
                                         (BYTE*)canvas.data(), whole.put());
            auto b = bitmapFrom(whole, w, h);
            if (!b) break;
            if (!out.empty()) out.back().ms = (UINT)(t - shownAt);
            out.push_back({b, 0});
            shownAt = t;
        }
        t += delay[i];
        if (disposal == 3) canvas.swap(before);
        else if (disposal == 2)
            for (UINT y = 0; y < fh && fy + y < ch; y++)
                for (UINT x = 0; x < fw && fx + x < cw; x++) canvas[(size_t)(fy + y) * cw + fx + x] = 0;
    }
    if (!out.empty()) out.back().ms = std::max((UINT)gap, (UINT)(t - shownAt));
    return out;
}

// ---------------------------------------------------------------- state

enum Kind { kStart, kTask, kMusic, kWave, kPrev, kPlay, kNext, kCpu, kRam, kGpu, kNet, kTray, kBattery, kQuick, kWeather, kClock };
// The sections of the bar, from left to right: apps, music, usage, and the rest.
static int sectionOf(Kind k) { return k <= kTask ? 0 : k <= kNext ? 1 : k <= kNet ? 2 : 3; }

struct Item {
    Kind kind = kTask;
    HWND hwnd = nullptr; // null for a pinned app that is not running
    wstring exe, title;
    wstring appId; // the app's AppUserModelID, when it has one
    wstring pin;   // its entry in the pinned list, empty when it is not pinned
    HICON iconHandle = nullptr;
    Com<ID2D1Bitmap> icon;
    bool minimised = false, flashing = false;
    float hover = 0, active = 0; // 0..1, animated
    float lift = 0; // how far the icon has risen under the mouse, 0..1
    float shift = 0; // how far it is drawn from its place, while dragging and while sliding back
    D2D1_RECT_F r = {};
};

enum Timers { tClock = 1, tRefresh, tAnim, tGif, tTip, tReload, tFullscreen, tMonitors, tPins, tWeather };
enum Commands { cSettings = 1, cStartImage, cStartReset, cBarImage, cBarReset, cSignIn, cWinBar, cMeasure, cQuit,
                cMinimise, cRestore, cClose, cNew, cPin, cUnpin, cCity, cShow };
// What the "Show" part of the right-click menu switches on and off. cShow is the first of them.
struct Switch { const wchar_t* name; const char *section, *key; bool Config::*on; };
static const Switch kSwitches[] = {
    {L"CPU", "stats", "cpu", &Config::cpu}, {L"RAM", "stats", "ram", &Config::ram}, {L"GPU", "stats", "gpu", &Config::gpu},
    {L"Network", "stats", "network", &Config::network}, {L"Now playing", "music", "now_playing", &Config::nowPlaying},
    {L"Sound visualiser", "music", "visualiser", &Config::visualiser}, {L"Weather", "weather", "show", &Config::weather},
    {L"Separate sections", "style", "pills", &Config::pills}, {L"Accent glow", "style", "accent_glow", &Config::glow},
};
// GUID_POWER_SAVING_STATUS, which some toolchains do not declare
static const GUID kPowerSaving = {0xE00958C0, 0xC213, 0x4ACE, {0xAC, 0x77, 0xFE, 0xCC, 0xED, 0x2E, 0xEE, 0xA5}};
static const UINT WM_APPBAR = WM_APP + 1, WM_LIVE = WM_APP + 2;

static UINT mPin, mShellHook, mTaskbarCreated, mMenuToggle, mMenuState;
static Config cfg;
static std::string settingsText;
static wstring pictureStamp; // the two pictures as they were when last loaded
static HWND mainWindow;   // the bar on the main monitor. It also looks after the timers and events all bars share.
static HWND activeWindow; // the app being used
static std::vector<HWND> windowOrder; // the order of open windows, shared by all bars and changed by dragging
static bool winBarHidden, peeking, displayOff, locked, batterySaver, titlesDirty, refreshWaiting;
static HWINEVENTHOOK trayHook;
static bool trayWasOpen;  // whether that popup was open when the mouse button went down
static HANDLE trayHelper; // while set, the tray popup is being opened and the Windows taskbar may show itself
static wstring clockText, dateText;
static int batteryPercent = -1;
static bool charging;
static Stats usage;
static std::vector<std::pair<float, float>> traffic; // the last few down and up speeds, oldest first
static const size_t kTraffic = 30;
static Track song;
static BYTE levels[kWaveBars];
static Weather weather;
static UINT weatherRetry;

struct MonitorBar;
static std::vector<std::unique_ptr<MonitorBar>> bars; // one per monitor, the main one first
static void relayoutAll();
static void replaceAll();
static void graphicsLost();

static bool animationsOn() {
    BOOL on = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &on, 0);
    return on && cfg.animations;
}
static Com<IDWriteTextLayout> layoutText(const wstring& s, IDWriteTextFormat* f, float w = 4096, float h = 4096) {
    Com<IDWriteTextLayout> l;
    if (f) gDW->CreateTextLayout(s.c_str(), (UINT32)s.size(), f, std::max(0.f, w), std::max(0.f, h), l.put());
    return l;
}
static D2D1_SIZE_F textSize(const wstring& s, IDWriteTextFormat* f) {
    DWRITE_TEXT_METRICS m = {};
    if (auto l = layoutText(s, f)) l->GetMetrics(&m);
    return {std::ceil(m.widthIncludingTrailingWhitespace), std::ceil(m.height)};
}
static wstring windowTitle(HWND h) {
    wchar_t b[256];
    int n = GetWindowTextW(h, b, 256);
    return wstring(b, std::max(0, n));
}
static wstring windowExe(HWND h) {
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    wchar_t b[1024] = L"";
    DWORD n = 1024;
    if (HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
        if (!QueryFullProcessImageNameW(p, 0, b, &n)) b[0] = 0;
        CloseHandle(p);
    }
    return b;
}
static bool belongsOnBar(HWND h) {
    if (!IsWindowVisible(h)) return false;
    LONG ex = GetWindowLongW(h, GWL_EXSTYLE);
    if (ex & WS_EX_TOOLWINDOW) return false;
    if (!(ex & WS_EX_APPWINDOW) && (GetWindow(h, GW_OWNER) || (ex & WS_EX_NOACTIVATE))) return false;
    if (!GetWindowTextLengthW(h)) return false;
    DWORD cloaked = 0; // other virtual desktops, and suspended Store apps
    if (SUCCEEDED(DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked, sizeof cloaked)) && cloaked) return false;
    wchar_t c[64] = L"";
    GetClassNameW(h, c, 64);
    return wcscmp(c, L"Progman") && wcscmp(c, L"Windows.UI.Core.CoreWindow") && wcsncmp(c, L"FloatBar.", 9) &&
           wcsncmp(c, L"FloatMenu.", 10);
}
static HICON windowIcon(HWND h) {
    DWORD_PTR r = 0;
    for (WPARAM which : {ICON_BIG, ICON_SMALL2})
        if (SendMessageTimeoutW(h, WM_GETICON, which, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK, 60, &r) && r) return (HICON)r;
    if (ULONG_PTR c = GetClassLongPtrW(h, GCLP_HICON)) return (HICON)c;
    return (HICON)GetClassLongPtrW(h, GCLP_HICONSM);
}
static Com<ID2D1Bitmap> bitmapFromIcon(HICON ic) {
    Com<IWICBitmap> b;
    if (ic) gWIC->CreateBitmapFromHICON(ic, b.put());
    return bitmapFrom(b);
}
// Store apps run inside a shared host window, so their icon comes from the app's identity instead.
static bool same(const wstring& a, const wstring& b) { return !lstrcmpiW(a.c_str(), b.c_str()); }
static const wchar_t kApps[] = L"shell:AppsFolder\\";
static wstring appIdOf(const wstring& target) { // the id in shell:AppsFolder\<id>, or nothing
    size_t n = wcslen(kApps);
    return target.size() > n && same(target.substr(0, n), kApps) ? target.substr(n) : L"";
}
static bool isFrameHost(const wstring& exe) { return same(baseName(exe), L"ApplicationFrameHost.exe"); }

// How Windows itself tells apps apart. Store apps all have an id; ordinary programs may set one on a window.
static wstring windowAppId(HWND h) {
    static const PROPERTYKEY kAppId = {{0x9F4C2855, 0x9F79, 0x4B39, {0xA8, 0xD0, 0xE1, 0xD4, 0x2D, 0xE1, 0xD5, 0xF3}}, 5};
    wstring id;
    Com<IPropertyStore> ps;
    if (SUCCEEDED(SHGetPropertyStoreForWindow(h, __uuidof(IPropertyStore), (void**)ps.put()))) {
        PROPVARIANT v;
        PropVariantInit(&v);
        if (SUCCEEDED(ps->GetValue(kAppId, &v)) && v.vt == VT_LPWSTR && v.pwszVal) id = v.pwszVal;
        PropVariantClear(&v);
    }
    if (!id.empty()) return id;
    typedef LONG(WINAPI * GetId)(HANDLE, UINT32*, PWSTR);
    static auto getId = (GetId)(void*)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetApplicationUserModelId");
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (HANDLE p = getId ? OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid) : nullptr) {
        wchar_t b[256];
        UINT32 n = ARRAYSIZE(b);
        if (getId(p, &n, b) == ERROR_SUCCESS) id = b;
        CloseHandle(p);
    }
    return id;
}
static Com<ID2D1Bitmap> shellIcon(const wstring& target, int px) {
    Com<ID2D1Bitmap> out;
    Com<IShellItemImageFactory> f;
    HBITMAP hb = nullptr;
    if (SUCCEEDED(SHCreateItemFromParsingName(target.c_str(), nullptr, __uuidof(IShellItemImageFactory), (void**)f.put())) &&
        SUCCEEDED(f->GetImage({px, px}, SIIGBF_ICONONLY, &hb))) {
        Com<IWICBitmap> b;
        gWIC->CreateBitmapFromHBITMAP(hb, nullptr, WICBitmapUsePremultipliedAlpha, b.put());
        out = bitmapFrom(b);
        DeleteObject(hb);
    }
    return out;
}
static Com<ID2D1Bitmap> fileIcon(const wstring& path, int px) {
    HICON ic = nullptr;
    UINT id;
    Com<ID2D1Bitmap> out;
    if (PrivateExtractIconsW(path.c_str(), 0, px, px, &ic, &id, 1, 0) == 1 && ic) {
        out = bitmapFromIcon(ic);
        DestroyIcon(ic);
    }
    if (!out) {
        SHFILEINFOW fi = {};
        if (SHGetFileInfoW(path.c_str(), 0, &fi, sizeof fi, SHGFI_ICON | SHGFI_LARGEICON) && fi.hIcon) {
            out = bitmapFromIcon(fi.hIcon);
            DestroyIcon(fi.hIcon);
        }
    }
    if (!out) out = bitmapFromIcon(LoadIconW(nullptr, IDI_APPLICATION));
    return out;
}
static wstring findProgram(const wstring& name) {
    wchar_t b[1024];
    if (ExpandEnvironmentStringsW(name.c_str(), b, 1024) && exists(b)) return b;
    wstring key = L"Software\\Microsoft\\Windows\\CurrentVersion\\App Paths\\" + name;
    for (HKEY root : {HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE}) {
        DWORD cb = sizeof b;
        if (!RegGetValueW(root, key.c_str(), nullptr, RRF_RT_REG_SZ, nullptr, b, &cb)) {
            wstring p = b;
            if (p.size() > 1 && p.front() == L'"' && p.back() == L'"') p = p.substr(1, p.size() - 2);
            return p;
        }
    }
    if (SearchPathW(nullptr, name.c_str(), L".exe", 1024, b, nullptr)) return b;
    if (GetWindowsDirectoryW(b, 1024) && exists(wstring(b) + L"\\" + name)) return wstring(b) + L"\\" + name;
    return name;
}

// ---------------------------------------------------------------- pinned apps

struct Pin {
    wstring text;  // as written in the settings file: a program name, a full path, or shell:AppsFolder\<id>
    wstring exe;   // the program its windows belong to, when known
    wstring appId;
    wstring name;  // for the hover label
    bool byName = false; // match any program with this file name, wherever it is
};
static std::vector<Pin> pins;

// Programs that run other things. A shortcut that passes them arguments is not "the" app for all their windows.
static bool isHostProgram(const wstring& exe) {
    wstring n = lowerW(baseName(exe));
    for (const wchar_t* h : {L"cmd.exe", L"powershell.exe", L"pwsh.exe", L"mmc.exe", L"rundll32.exe", L"explorer.exe", L"wscript.exe",
                             L"javaw.exe", L"java.exe", L"python.exe", L"pythonw.exe", L"msedge_proxy.exe", L"chrome_proxy.exe"})
        if (n == h) return true;
    return false;
}
// Some apps (Discord, Slack) live in a folder named after their version, such as app-1.0.9, that changes with updates.
static wstring versionFolder(const wstring& exe, wstring* parent = nullptr) {
    size_t f = exe.find_last_of(L'\\');
    size_t d = f == wstring::npos || !f ? wstring::npos : exe.find_last_of(L'\\', f - 1);
    if (d == wstring::npos || !same(exe.substr(d + 1, 4), L"app-")) return L"";
    if (parent) *parent = exe.substr(0, d + 1);
    return exe.substr(d + 1, f - d - 1);
}
static bool sameProgram(const wstring& a, const wstring& b) {
    if (a.empty() || b.empty()) return false;
    if (same(a, b)) return true;
    wstring pa, pb;
    return !versionFolder(a, &pa).empty() && !versionFolder(b, &pb).empty() && same(pa, pb) && same(baseName(a), baseName(b));
}
static wstring currentVersion(const wstring& exe) { // where the program is now, if an update moved it
    wstring parent, best = exe;
    if (exists(exe) || versionFolder(exe, &parent).empty()) return exe;
    WIN32_FIND_DATAW f;
    FILETIME newest = {};
    HANDLE h = FindFirstFileW((parent + L"app-*").c_str(), &f);
    for (BOOL ok = h != INVALID_HANDLE_VALUE; ok; ok = FindNextFileW(h, &f)) {
        wstring p = parent + f.cFileName + L"\\" + baseName(exe);
        if (exists(p) && CompareFileTime(&f.ftLastWriteTime, &newest) > 0) { newest = f.ftLastWriteTime; best = p; }
    }
    if (h != INVALID_HANDLE_VALUE) FindClose(h);
    return best;
}
static wstring withoutExe(wstring n) {
    if (n.size() > 4 && same(n.substr(n.size() - 4), L".exe")) n.resize(n.size() - 4);
    return n;
}

static wstring takeString(PWSTR p) { wstring s = p ? p : L""; CoTaskMemFree(p); return s; }

static Pin resolvePin(const wstring& text) {
    static const GUID kLink = {0xB9B4B3FC, 0x2B51, 0x4A42, {0xB5, 0xD8, 0x32, 0x41, 0x46, 0xAF, 0xCF, 0x25}};
    static const GUID kLinkArgs = {0x436F2667, 0x14E2, 0x4FEB, {0xB3, 0x0A, 0x14, 0x6C, 0x53, 0xB5, 0xB6, 0x74}};
    Pin p;
    p.text = text;
    p.appId = appIdOf(text);
    wstring args;
    bool shortcut = text.size() > 4 && same(text.substr(text.size() - 4), L".lnk");
    if (!p.appId.empty()) {
        Com<IShellItem2> item;
        if (SUCCEEDED(SHCreateItemFromParsingName(text.c_str(), nullptr, __uuidof(IShellItem2), (void**)item.put()))) {
            PWSTR v = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_NORMALDISPLAY, &v))) p.name = takeString(v);
            v = nullptr;
            if (SUCCEEDED(item->GetString({kLink, 2}, &v))) p.exe = takeString(v);
            v = nullptr;
            if (SUCCEEDED(item->GetString({kLinkArgs, 100}, &v))) args = takeString(v);
        }
        if (same(p.appId, L"Microsoft.Windows.Explorer")) { p.exe = findProgram(L"explorer.exe"); args.clear(); }
    } else if (shortcut) {
        Com<IShellLinkW> link;
        Com<IPersistFile> file;
        wchar_t b[1024] = L"";
        if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, __uuidof(IShellLinkW), (void**)link.put())) &&
            SUCCEEDED(link->QueryInterface(__uuidof(IPersistFile), (void**)file.put())) && SUCCEEDED(file->Load(text.c_str(), STGM_READ))) {
            if (SUCCEEDED(link->GetPath(b, ARRAYSIZE(b), nullptr, 0))) p.exe = b;
            b[0] = 0;
            if (SUCCEEDED(link->GetArguments(b, ARRAYSIZE(b)))) args = b;
        }
        p.name = baseName(text).substr(0, baseName(text).size() - 4);
    } else {
        p.byName = text.find_first_of(L"\\/") == wstring::npos;
        p.exe = p.byName ? findProgram(text) : currentVersion(resolveSettingPath(utf8(text)));
        p.name = withoutExe(baseName(text));
    }
    // "Update.exe --processStart Discord.exe" starts Discord.exe from the newest version folder beside it.
    size_t at = lowerW(args).find(L"--processstart");
    if (at != wstring::npos && same(baseName(p.exe), L"Update.exe")) {
        wstring name = args.substr(at + 14);
        size_t from = name.find_first_not_of(L" =\""), to = from == wstring::npos ? from : name.find_first_of(L" ,\"", from);
        if (from != wstring::npos) {
            name = name.substr(from, to == wstring::npos ? to : to - from);
            p.exe = currentVersion(p.exe.substr(0, p.exe.size() - baseName(p.exe).size()) + L"app-\\" + name);
        }
    } else if (!args.empty() && isHostProgram(p.exe)) p.exe.clear();
    if (p.name.empty()) p.name = p.appId;
    return p;
}
static void loadPins() {
    pins.clear();
    for (auto& t : cfg.pinned) {
        bool twice = false;
        for (auto& p : pins) if (same(p.text, wide(t))) twice = true;
        if (!twice) pins.push_back(resolvePin(wide(t)));
    }
}
static bool pinMatches(const Pin& p, const wstring& exe) {
    if (exe.empty() || p.exe.empty() || isFrameHost(exe)) return false;
    return p.byName ? same(baseName(p.text), baseName(exe)) || sameProgram(p.exe, exe) : sameProgram(p.exe, exe);
}

static void launch(const wstring& path) { ShellExecuteW(nullptr, nullptr, path.c_str(), nullptr, homeDir().c_str(), SW_SHOWNORMAL); }
static bool isStoreApp(const Item& i) {
    return !i.appId.empty() && (isFrameHost(i.exe) || lowerW(i.exe).find(L"\\windowsapps\\") != wstring::npos);
}
static void launchItem(const Item& i) {
    for (auto& p : pins)
        if (!i.pin.empty() && p.text == i.pin) {
            bool byPath = p.appId.empty() && !p.exe.empty() && !same(p.text.substr(p.text.size() - std::min<size_t>(4, p.text.size())), L".lnk");
            launch(byPath ? currentVersion(p.exe) : p.text);
            return;
        }
    launch(isStoreApp(i) ? kApps + i.appId : currentVersion(i.exe));
}
// What to write in the list for an app that is running now.
static wstring pinTextFor(const Item& i) {
    if (isStoreApp(i)) return kApps + i.appId;
    if (!i.appId.empty()) { // the app's own start menu entry, if it has one, survives updates
        Com<IShellItem> item;
        if (SUCCEEDED(SHCreateItemFromParsingName((kApps + i.appId).c_str(), nullptr, __uuidof(IShellItem), (void**)item.put())))
            return kApps + i.appId;
    }
    return isFrameHost(i.exe) ? L"" : i.exe;
}
static void setPins(const std::vector<std::string>& list) { // takes effect now; the file is written a moment later
    cfg.pinned = list;
    SetTimer(mainWindow, tPins, 1, nullptr);
}
static bool addPin(const wstring& text) {
    if (text.empty() || text.size() > 1000 || text.find_first_of(L"|\r\n\"") != wstring::npos) return false;
    auto list = cfg.pinned;
    list.push_back(utf8(text));
    setPins(list);
    return true;
}
static void setPinOrder(const std::vector<wstring>& order) {
    auto list = cfg.pinned;
    auto rank = [&](const std::string& t) { return std::find(order.begin(), order.end(), wide(t)) - order.begin(); };
    std::stable_sort(list.begin(), list.end(), [&](auto& a, auto& b) { return rank(a) < rank(b); });
    if (list != cfg.pinned) setPins(list);
}
static void removePin(const wstring& text) {
    auto list = cfg.pinned;
    list.erase(std::remove(list.begin(), list.end(), utf8(text)), list.end());
    setPins(list);
}
// The start menu asks "query", "pin" or "unpin" with four lines: action, target, program path, name.
// Answers 2 = pinned afterwards, 1 = not pinned, 0 = refused. It must not call other programs while the menu waits.
static LRESULT pinRequest(const COPYDATASTRUCT* c) {
    if (!c || !c->lpData || c->cbData < 4 || c->cbData > 16384 || c->cbData % 2) return 0;
    wstring all((const wchar_t*)c->lpData, c->cbData / 2), part[4];
    all.resize(std::min(all.size(), all.find(L'\0')));
    for (size_t n = 0, p = 0; n < 4 && p <= all.size(); n++) {
        size_t e = std::min(all.find(L'\n', p), all.size());
        part[n] = all.substr(p, e - p);
        p = e + 1;
    }
    const wstring &action = part[0], &target = part[1], id = appIdOf(target);
    bool lnk = target.size() > 4 && same(target.substr(target.size() - 4), L".lnk") && target.find(L":\\") == 1;
    if (id.empty() && !lnk) return 0;
    wstring exe = same(id, L"Microsoft.Windows.Explorer") ? L"explorer.exe" : isHostProgram(part[2]) ? L"" : part[2];
    std::vector<wstring> found;
    for (auto& t : cfg.pinned) {
        wstring w = wide(t);
        bool hit = same(w, target);
        for (auto& p : pins) // the same app, pinned from the bar by its program
            if (p.text == w && p.appId.empty() && !lnk && !exe.empty() && (pinMatches(p, exe) || (p.byName && same(p.text, exe)))) hit = true;
        if (hit) found.push_back(w);
    }
    if (action == L"pin") return !found.empty() || addPin(target) ? 2 : 0;
    if (action == L"unpin") { for (auto& w : found) removePin(w); return 1; }
    return action == L"query" ? (found.empty() ? 1 : 2) : 0;
}
static BOOL CALLBACK collect(HWND h, LPARAM l) {
    if (belongsOnBar(h)) ((std::vector<HWND>*)l)->push_back(h);
    return TRUE;
}
static wstring formatTime(const std::string& f, bool date) {
    wchar_t b[128] = L"";
    if (f.empty()) return L"";
    if (date) GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, 0, nullptr, wide(f).c_str(), b, 128, nullptr);
    else GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, 0, nullptr, wide(f).c_str(), b, 128);
    return b;
}
static bool twoLines() { return cfg.height >= 40 && !dateText.empty(); }
static wstring clockLine() { return twoLines() || dateText.empty() ? clockText : dateText + L"  " + clockText; }
static wstring batteryLabel() { return std::to_wstring(batteryPercent) + L"%"; }
static D2D1_ROUNDED_RECT rounded(D2D1_RECT_F r, float rad) {
    rad = std::min(rad, std::min(r.right - r.left, r.bottom - r.top) / 2);
    return {r, rad, rad};
}
static D2D1_RECT_F shrink(D2D1_RECT_F r, float d) { return {r.left + d, r.top + d, r.right - d, r.bottom - d}; }
static void drawText(const wstring& s, IDWriteTextFormat* f, D2D1_RECT_F r, ID2D1Brush* b, bool centre = false) {
    auto l = layoutText(s, f, r.right - r.left, r.bottom - r.top);
    if (!l || !b) return;
    if (centre) l->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    gRT->DrawTextLayout({std::round(r.left), std::round(r.top)}, l, b, D2D1_DRAW_TEXT_OPTIONS_CLIP);
}
static void drawBitmap(ID2D1Bitmap* b, float cx, float cy, float w, float h, float a = 1) {
    float x = std::round(cx - w / 2), y = std::round(cy - h / 2);
    gRT->DrawBitmap(b, D2D1::RectF(x, y, x + w, y + h), a, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
}
static bool readBattery() {
    SYSTEM_POWER_STATUS p;
    int before = batteryPercent;
    bool wasCharging = charging;
    batteryPercent = -1;
    if (GetSystemPowerStatus(&p)) {
        if (!(p.BatteryFlag & 128) && p.BatteryLifePercent <= 100) batteryPercent = p.BatteryLifePercent;
        charging = p.ACLineStatus == 1;
        batterySaver = p.SystemStatusFlag == 1;
    }
    return batteryPercent != before || charging != wasCharging;
}
static void tapKeys(std::initializer_list<WORD> keys) {
    std::vector<INPUT> in;
    for (WORD k : keys) { INPUT i = {}; i.type = INPUT_KEYBOARD; i.ki.wVk = k; in.push_back(i); }
    for (auto k = keys.end(); k != keys.begin();) {
        INPUT i = {}; i.type = INPUT_KEYBOARD; i.ki.wVk = *--k; i.ki.dwFlags = KEYEVENTF_KEYUP; in.push_back(i);
    }
    SendInput((UINT)in.size(), in.data(), sizeof(INPUT));
}
static wstring menuExe() {
    wstring p = exePath();
    return p.substr(0, p.size() - baseName(p).size()) + L"FloatMenu.exe";
}
static void applyWindowsTaskbar() {
    bool want = cfg.hideWindows && !peeking;
    if (want) winBarHidden = hideWindowsTaskbar();
    else if (winBarHidden) { winBarHidden = false; restoreWindowsTaskbar(); }
}
static void openThing(const wchar_t* what) { ShellExecuteW(nullptr, L"open", what, nullptr, homeDir().c_str(), SW_SHOWNORMAL); }
static void askCity() {
    AllowSetForegroundWindow(ASFW_ANY);
    if (HANDLE h = spawn(exePath(), L"--city")) CloseHandle(h);
}
static void askPicture(const wchar_t* what) {
    AllowSetForegroundWindow(ASFW_ANY);
    if (HANDLE h = spawn(exePath(), wstring(L"--pick ") + what)) CloseHandle(h);
}
static bool isAppWithoutTitle(HWND h) { // some full-screen games have an empty title
    if (!IsWindowVisible(h) || GetWindowTextLengthW(h) || h == GetShellWindow() || isWindowsTaskbar(h)) return false;
    if (GetWindowLongW(h, GWL_EXSTYLE) & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)) return false;
    wchar_t c[64] = L"";
    GetClassNameW(h, c, 64);
    for (const wchar_t* shell : {L"Progman", L"WorkerW", L"XamlExplorerHostIslandWindow", L"Windows.UI.Core.CoreWindow"})
        if (!wcscmp(c, shell)) return false;
    return wcsncmp(c, L"FloatBar.", 9) && wcsncmp(c, L"FloatMenu.", 10);
}
static bool coversMonitor(HWND h, const RECT& monitor) {
    if (IsIconic(h)) return false;
    // Without reserved space a normal maximised window also covers the monitor. It still has its title bar.
    if (!cfg.reserve && IsZoomed(h) && (GetWindowLongW(h, GWL_STYLE) & WS_CAPTION) == WS_CAPTION) return false;
    RECT r;
    GetWindowRect(h, &r);
    return r.left <= monitor.left && r.top <= monitor.top && r.right >= monitor.right && r.bottom >= monitor.bottom;
}
struct TopWindow { HMONITOR monitor; HWND found; };
static BOOL CALLBACK findTop(HWND h, LPARAM l) { // the frontmost app window on one monitor
    auto t = (TopWindow*)l;
    bool app = belongsOnBar(h) || (h == GetForegroundWindow() && isAppWithoutTitle(h));
    if (!app || IsIconic(h) || MonitorFromWindow(h, MONITOR_DEFAULTTONULL) != t->monitor) return TRUE;
    t->found = h;
    return FALSE;
}
static wstring speedText(double v) { // always short, so the bar keeps its width
    wchar_t b[32];
    if (v < 1000 * 1024.0) swprintf(b, 32, L"%d KB/s", (int)(v / 1024 + 0.5));
    else swprintf(b, 32, v < 100 * 1048576.0 ? L"%.1f MB/s" : L"%.0f MB/s", v / 1048576);
    return b;
}
static int usageOf(Kind k) { return k == kCpu ? usage.cpu : k == kRam ? usage.ram : usage.gpu; }
static wstring percentText(int v) { return v < 0 ? L"--" : std::to_wstring(v) + L"%"; }
static bool weatherFresh() { return weather.known && weather.city == cfg.city && (long long)time(nullptr) - weather.time < 3 * 3600; }
static wstring degrees(float t) { return std::to_wstring((int)std::lround(t)) + L"\u00B0"; }
static wstring weatherLabel() {
    if (cfg.city.empty()) return L"Set city";
    return weatherFresh() ? degrees(weather.temp) : L"--";
}
static bool showPlayer() { // brings the program that is playing to the front
    struct Find { wstring app; HWND found; } f = {lowerW(song.app), nullptr};
    if (f.app.empty()) return false;
    EnumWindows([](HWND h, LPARAM l) -> BOOL {
        auto f = (Find*)l;
        if (!belongsOnBar(h)) return TRUE;
        wstring exe = lowerW(baseName(windowExe(h)));
        if (lowerW(windowAppId(h)) != f->app && exe != f->app && exe != f->app + L".exe") return TRUE;
        f->found = h;
        return FALSE;
    }, (LPARAM)&f);
    if (!f.found) return false;
    if (IsIconic(f.found)) ShowWindowAsync(f.found, SW_RESTORE);
    SetForegroundWindow(f.found);
    return true;
}
static void refreshSoon(UINT ms = 60) { SetTimer(mainWindow, tRefresh, ms, nullptr); }

// ---------------------------------------------------------------- one bar on one monitor

struct MonitorBar {
    HMONITOR monitorHandle = nullptr;
    RECT monitor = {};
    RECT wanted = {}, slot = {}; // the strip of screen asked for, and the one Windows gave
    bool slotStale = false;
    float S = 1; // pixels per DIP on this monitor
    Surface bar, tip;
    D2D1_RECT_F panel = {};                // everything the bar covers
    std::vector<D2D1_RECT_F> sections;     // the parts of it that are drawn: one, or several with gaps between them
    int crowd = 0;                         // how much has been left out to make room for the apps, 0 = nothing
    std::vector<std::shared_ptr<Item>> items;
    std::shared_ptr<Item> hovered, pressed;
    std::shared_ptr<Item> dragged; // set only once the mouse has moved far enough to count as a drag
    int pressX = 0;
    float grab = 0; // from the left edge of the dragged app to the mouse
    bool menuOpen = false, fullscreen = false, appbar = false, tipVisible = false, animating = false, gifRunning = false;
    ULONGLONG lastAnim = 0;
    wstring fontName;
    bool nerdFont = false;
    Com<IDWriteTextFormat> fText, fClock, fDate, fGlyph;
    Com<ID2D1Bitmap> background, panelPicture, cover, glow;
    uint32_t glowKey = 0;
    unsigned coverId = 0;
    float coverScale = 0;
    wstring backgroundKey, startKey;
    std::vector<Frame> startFrames;
    size_t startFrame = 0;
    // Every finished GIF frame is kept as plain pixels, so from the second loop on a frame is a memory copy and
    // Direct2D is not involved. Any other repaint of the start button throws the kept frames away.
    std::vector<std::vector<uint32_t>> startCells;

    ~MonitorBar() {
        bar.release();
        tip.release();
        if (tip.hwnd) DestroyWindow(tip.hwnd);
        if (bar.hwnd) { SetWindowLongPtrW(bar.hwnd, GWLP_USERDATA, 0); unreserve(); DestroyWindow(bar.hwnd); }
    }
    void unreserve() {
        if (!appbar) return;
        APPBARDATA d = {sizeof d};
        d.hWnd = bar.hwnd;
        SHAppBarMessage(ABM_REMOVE, &d);
        appbar = false;
        noteReserved(bar.hwnd, false);
    }

    Com<IDWriteTextFormat> textFormat(float dip, DWRITE_FONT_WEIGHT weight) {
        Com<IDWriteTextFormat> f;
        gDW->CreateTextFormat(fontName.c_str(), nullptr, weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                              dip * S, L"", f.put());
        if (f) {
            f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        }
        return f;
    }
    void loadFonts() {
        fontName = L"Segoe UI";
        Com<IDWriteFontCollection> fonts;
        gDW->GetSystemFontCollection(fonts.put());
        for (auto& f : cfg.fonts) {
            UINT32 idx;
            BOOL ok = FALSE;
            if (fonts && SUCCEEDED(fonts->FindFamilyName(wide(f).c_str(), &idx, &ok)) && ok) { fontName = wide(f); break; }
        }
        nerdFont = fontName.find(L"Nerd") != wstring::npos || (fontName.size() > 3 && fontName.rfind(L" NF") == fontName.size() - 3) ||
                   fontName.find(L" NF ") != wstring::npos;
        fText = textFormat(cfg.fontSize, DWRITE_FONT_WEIGHT_NORMAL);
        fClock = textFormat(cfg.fontSize * 1.12f, DWRITE_FONT_WEIGHT_BOLD);
        fDate = textFormat(cfg.fontSize * 0.82f, DWRITE_FONT_WEIGHT_NORMAL);
        fGlyph = textFormat(cfg.startSize * 0.8f, DWRITE_FONT_WEIGHT_NORMAL);
        if (fGlyph) fGlyph->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        if (fText) {
            Com<IDWriteInlineObject> dots;
            DWRITE_TRIMMING tr = {DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            gDW->CreateEllipsisTrimmingSign(fText, dots.put());
            fText->SetTrimming(&tr, dots);
            if (fDate) fDate->SetTrimming(&tr, dots);
        }
    }
    void loadIcon(Item& it) {
        int px = (int)lroundf(cfg.iconSize * S);
        if (it.hwnd) {
            if (isFrameHost(it.exe) && !it.appId.empty()) it.icon = shellIcon(kApps + it.appId, px);
            if (!it.icon) { it.iconHandle = windowIcon(it.hwnd); it.icon = bitmapFromIcon(it.iconHandle); }
        }
        else if (!appIdOf(it.pin).empty()) it.icon = shellIcon(it.pin, px);
        if (!it.icon) it.icon = fileIcon(it.exe, px);
    }
    // Brings the list in line with the open windows. Order is stable: new windows go last, pinned apps stay put.
    // Returns whether anything visible changed: 0 = nothing, 1 = repaint, 2 = the row of apps itself.
    int refreshTasks() {
        auto look = [&] {
            std::vector<std::pair<Item*, wstring>> v;
            for (auto& i : items) if (i->kind == kTask)
                v.push_back({i.get(), std::to_wstring(i->minimised + 2 * i->flashing) + L"|" + std::to_wstring((UINT_PTR)i->icon.p) + (cfg.titles ? i->title : L"")});
            return v;
        };
        auto pinned = [&] { wstring v; for (auto& i : items) if (i->kind == kTask) v += i->pin + L"|"; return v; };
        auto before = look();
        wstring pinnedBefore = pinned();
        std::vector<HWND> open;
        EnumWindows(collect, (LPARAM)&open);
        if (cfg.ownWindowsOnly && bars.size() > 1)
            open.erase(std::remove_if(open.begin(), open.end(), [&](HWND h) {
                return MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST) != monitorHandle; }), open.end());
        std::vector<std::shared_ptr<Item>> running, next;
        for (auto& i : items)
            if (i->kind == kTask && i->hwnd) {
                auto f = std::find(open.begin(), open.end(), i->hwnd);
                if (f != open.end()) { running.push_back(i); open.erase(f); }
            }
        for (auto h = open.rbegin(); h != open.rend(); ++h) {
            auto i = std::make_shared<Item>();
            i->hwnd = *h;
            i->exe = windowExe(*h);
            i->appId = windowAppId(*h);
            i->title = windowTitle(*h);
            loadIcon(*i);
            running.push_back(i);
        }
        for (auto& i : running)
            if (std::find(windowOrder.begin(), windowOrder.end(), i->hwnd) == windowOrder.end()) windowOrder.push_back(i->hwnd);
        auto rank = [](HWND h) { return std::find(windowOrder.begin(), windowOrder.end(), h) - windowOrder.begin(); };
        std::stable_sort(running.begin(), running.end(), [&](auto& a, auto& b) { return rank(a->hwnd) < rank(b->hwnd); });
        for (auto& i : running) {
            i->minimised = IsIconic(i->hwnd);
            i->pin.clear();
            if (i->appId.empty() && isFrameHost(i->exe) && !(i->appId = windowAppId(i->hwnd)).empty()) { i->icon = {}; loadIcon(*i); }
            if (titlesDirty) {
                i->title = windowTitle(i->hwnd);
                HICON now = i->iconHandle ? windowIcon(i->hwnd) : nullptr;
                if (now && now != i->iconHandle) {
                    auto b = bitmapFromIcon(now);
                    if (b) { i->icon = b; i->iconHandle = now; }
                }
            }
        }

        std::shared_ptr<Item> start;
        std::vector<std::shared_ptr<Item>> launchers, right;
        for (auto& i : items) {
            if (i->kind == kStart) start = i;
            else if (i->kind != kTask) right.push_back(i);
            else if (!i->hwnd) launchers.push_back(i);
        }
        if (start) next.push_back(start);
        // An app's own id decides first, then its program. So a web app pinned beside its browser keeps its own place.
        for (auto& p : pins)
            for (auto& i : running)
                if (i->pin.empty() && !p.appId.empty() && same(p.appId, i->appId)) i->pin = p.text;
        for (auto& p : pins)
            for (auto& i : running) if (i->pin.empty() && pinMatches(p, i->exe)) i->pin = p.text;
        for (auto& p : pins) {
            bool any = false;
            for (auto& i : running) if (i && i->pin == p.text) { next.push_back(i); i = nullptr; any = true; }
            if (any) continue;
            std::shared_ptr<Item> l;
            for (auto& i : launchers) if (i->pin == p.text) l = i;
            if (!l) {
                l = std::make_shared<Item>();
                l->pin = p.text;
                l->appId = p.appId;
                l->title = p.name;
                l->exe = p.exe.empty() ? p.text : p.exe;
                loadIcon(*l);
            }
            next.push_back(l);
        }
        for (auto& i : running) if (i) next.push_back(i);
        next.insert(next.end(), right.begin(), right.end());
        items.swap(next);
        if (hovered && std::find(items.begin(), items.end(), hovered) == items.end()) hovered = nullptr;
        auto after = look();
        if (pinned() != pinnedBefore) return 2;
        if (after == before) return 0;
        bool sameRow = after.size() == before.size();
        for (size_t k = 0; sameRow && k < after.size(); k++) sameRow = after[k].first == before[k].first;
        return sameRow ? 1 : 2;
    }
    void rebuildFixedItems() {
        if (dragged) endDrag(false);
        std::vector<std::shared_ptr<Item>> keep;
        for (auto& i : items) if (i->kind == kTask) keep.push_back(i);
        items.clear();
        auto add = [&](Kind k) { auto i = std::make_shared<Item>(); i->kind = k; items.push_back(i); };
        add(kStart);
        items.insert(items.end(), keep.begin(), keep.end());
        if (cfg.nowPlaying) add(kMusic);
        if (cfg.visualiser) add(kWave);
        if (cfg.nowPlaying && cfg.mediaButtons) { add(kPrev); add(kPlay); add(kNext); }
        if (cfg.cpu) add(kCpu);
        if (cfg.ram) add(kRam);
        if (cfg.gpu) add(kGpu);
        if (cfg.network) add(kNet);
        if (cfg.tray) add(kTray);
        if (cfg.battery && batteryPercent >= 0) add(kBattery);
        if (cfg.quick) add(kQuick);
        if (cfg.weather) add(kWeather);
        add(kClock);
        hovered = pressed = nullptr;
    }
    // Music only shows while a player is open. When the apps need the room, the extras give way one after another.
    bool shown(Kind k) {
        switch (k) {
        case kMusic: case kPrev: case kPlay: case kNext: return song.present && crowd < 4;
        case kWave: return song.present && crowd < 2;
        case kNet: return crowd < 2;
        case kCpu: case kRam: case kGpu: return crowd < 3;
        case kWeather: return crowd < 5;
        default: return true;
        }
    }
    static const wchar_t* meterName(Kind k) { return k == kCpu ? L"CPU" : k == kRam ? L"RAM" : L"GPU"; }
    float coverSize() { return std::min(cfg.height - 18, 32.f) * S; }
    float itemWidth(const Item& i) {
        float square = std::max(cfg.iconSize, 24.f) + 16;
        switch (i.kind) {
        case kStart: return (cfg.startSize + 14) * S;
        case kTask: return (cfg.titles && i.hwnd ? square + 140 : square) * S;
        case kTray: case kQuick: return 34 * S;
        case kMusic: {
            float w = coverSize() + 12 * S;
            if (crowd >= 1) return w;
            float t = twoRows() ? std::max(textSize(song.title, fText).width, textSize(song.artist, fDate).width) : textSize(song.title, fText).width;
            return w + 8 * S + std::min(t, cfg.titleWidth * S);
        }
        case kWave: return (kWaveBars * 5 + 10) * S;
        case kPrev: case kPlay: case kNext: return 28 * S;
        case kCpu: case kRam: case kGpu: {
            float value = textSize(L"100%", fText).width, name = textSize(meterName(i.kind), fDate).width;
            return (twoRows() ? std::max(value, name) : value + name + 5 * S) + 43 * S;
        }
        case kNet: return netTextWidth() + 76 * S;
        case kWeather: return textSize(weatherLabel(), fText).width + 42 * S;
        case kBattery: return textSize(batteryLabel(), fText).width + 42 * S;
        case kClock: {
            float w = textSize(clockLine(), fClock).width;
            if (twoLines()) w = std::max(w, textSize(dateText, fDate).width);
            return w + 24 * S;
        }
        }
        return 0;
    }
    static bool twoRows() { return cfg.height >= 40; }
    float netTextWidth() { return textSize(L"\u2193 99.9 MB/s", fDate).width; }
    // Works out the strip of screen the bar sits in, and keeps maximised windows out of it.
    // Windows re-lays out every window when that space changes, so it is only told when the space really does change.
    RECT reserveSpace(int strip) {
        RECT r = monitor;
        if (cfg.top) r.bottom = r.top + strip; else r.top = r.bottom - strip;
        if (!cfg.reserve) { unreserve(); return r; }
        APPBARDATA d = {sizeof d};
        d.hWnd = bar.hwnd;
        if (!appbar) {
            d.uCallbackMessage = WM_APPBAR;
            appbar = SHAppBarMessage(ABM_NEW, &d) != 0;
            if (!appbar) return r;
            noteReserved(bar.hwnd, true);
            slot = {};
        }
        if (EqualRect(&r, &wanted) && !IsRectEmpty(&slot) && !slotStale) return slot;
        wanted = r;
        slotStale = false;
        d.uEdge = cfg.top ? ABE_TOP : ABE_BOTTOM;
        d.rc = r;
        SHAppBarMessage(ABM_QUERYPOS, &d);
        if (cfg.top) d.rc.bottom = d.rc.top + strip; else d.rc.top = d.rc.bottom - strip;
        r = d.rc;
        r.left = monitor.left;
        r.right = monitor.right;
        if (!EqualRect(&r, &slot)) {
            slot = r;
            SHAppBarMessage(ABM_SETPOS, &d);
        }
        return slot;
    }
    void placeBar() {
        int strip = (int)lroundf((cfg.height + 2 * cfg.margin) * S);
        RECT r = reserveSpace(strip);
        bar.x = r.left;
        bar.y = r.top;
        int full = r.right - r.left;

        float gap = 4 * S, pad = 7 * S, margin = cfg.margin * S, left = 0, tasks = 0;
        float least = 0; // what the apps need: window names can be cut short, icons cannot
        float between = cfg.pills ? cfg.pillGap * S : 8 * S, inside = cfg.pills ? 2 * pad : 0; // around each section
        int nTasks = 0, nPinned = 0;
        float own = 0; // width of the apps that are not pinned
        for (auto& i : items) {
            if (i->kind == kStart) left += itemWidth(*i);
            if (i->kind != kTask) continue;
            float w = itemWidth(*i);
            tasks += w + gap;
            least += (std::max(cfg.iconSize, 24.f) + 16) * S + gap;
            nTasks++;
            if (i->pin.empty()) own += w + gap; else nPinned++;
        }
        divider = nPinned && nPinned < nTasks ? 9 * S : 0;
        float width[4], right, room;
        for (crowd = 0;; crowd++) {
            right = 0;
            for (float& w : width) w = 0;
            for (auto& i : items) if (i->kind > kTask && shown(i->kind)) width[sectionOf(i->kind)] += itemWidth(*i);
            for (float w : width) if (w > 0) right += w + inside + between;
            room = full - 2 * margin - 2 * pad - left - 2 * gap - divider - right;
            if (least <= room || crowd == 5) break;
        }
        float squeeze = tasks > room && nTasks ? std::max(0.f, room) / tasks : 1;
        float inner = left + 2 * gap + tasks * squeeze + divider + right;
        int w = cfg.fit ? std::min(full, (int)std::ceil(inner + 2 * pad + 2 * margin)) : full;
        if (cfg.fit) bar.x += (full - w) / 2;
        bar.resize(w, strip);
        panel = {margin, margin, w - margin, strip - margin};

        float top = panel.top + 5 * S, bottom = panel.bottom - 5 * S;
        float x = panel.left + pad, rx = panel.right - (cfg.pills ? 0 : pad);
        std::vector<D2D1_RECT_F> parts;
        for (int k = 3; k > 0; k--) {
            if (width[k] <= 0) continue;
            parts.push_back({rx - width[k] - inside, panel.top, rx, panel.bottom});
            float ix = rx - inside / 2;
            for (auto it = items.rbegin(); it != items.rend(); ++it)
                if (sectionOf((*it)->kind) == k && shown((*it)->kind)) {
                    float iw = itemWidth(**it);
                    (*it)->r = {ix - iw, top, ix, bottom};
                    ix -= iw;
                }
            rx -= width[k] + inside + between;
        }
        for (auto& i : items) if (i->kind > kTask && !shown(i->kind)) {
            i->r = {-9999, 0, -9999, 0};
            if (hovered == i) hovered = nullptr;
        }
        for (auto& i : items) if (i->kind == kStart) { i->r = {x, top, x + left, bottom}; x += left + 2 * gap; }
        tasksLeft = x;
        tasksRight = rx - (cfg.pills ? pad : 0);
        ownWidth = own * squeeze;
        taskSqueeze = squeeze;
        placeTasks();
        if (!cfg.pills) { sections = {panel}; return; }
        float pinnedEnd = tasksLeft - 2 * gap, end = 0, ownStart = 1e9f;
        for (auto& i : items) if (i->kind == kTask) {
            if (i->pin.empty()) { ownStart = std::min(ownStart, i->r.left); end = std::max(end, i->r.right); }
            else pinnedEnd = std::max(pinnedEnd, i->r.right);
        }
        if (end > 0 && ownStart - pinnedEnd > 2 * pad + between + divider) { // centred apps get a section of their own
            sections = {{panel.left, panel.top, pinnedEnd + pad, panel.bottom}, {ownStart - pad, panel.top, end + pad, panel.bottom}};
            divider = 0;
        } else sections = {{panel.left, panel.top, std::max(pinnedEnd, end) + pad, panel.bottom}};
        sections.insert(sections.end(), parts.rbegin(), parts.rend());
    }
    float divider = 0, tasksLeft = 0, tasksRight = 0, ownWidth = 0, taskSqueeze = 1;
    // Pinned apps sit beside the start button, then the other running apps, either straight after or centred.
    void placeTasks() {
        float x = tasksLeft, gap = 4 * S * taskSqueeze;
        for (int own = 0; own < 2; own++) {
            if (own) {
                x += divider;
                if (cfg.centerTasks && !cfg.fit) x = std::max(x, std::min(bar.w / 2.f - ownWidth / 2, tasksRight - ownWidth));
            }
            for (auto& i : items) if (i->kind == kTask && i->pin.empty() == (own == 1)) {
                float iw = itemWidth(*i) * taskSqueeze;
                i->r = {x, panel.top + 5 * S, x + iw, panel.bottom - 5 * S};
                x += iw + gap;
            }
        }
    }

    // ---- dragging. Pinned apps move among pinned apps, and the others among themselves.
    // The windows of one pinned app stay together, so they move as one.
    static bool together(const Item& a, const Item& b) { return &a == &b || (!a.pin.empty() && a.pin == b.pin); }
    D2D1_RECT_F blockOf(const Item& of) {
        D2D1_RECT_F r = of.r;
        for (auto& i : items) if (i->kind == kTask && together(*i, of)) { r.left = std::min(r.left, i->r.left); r.right = std::max(r.right, i->r.right); }
        return r;
    }
    void dragTo(int mouseX) {
        if (!dragged) {
            if (!pressed || pressed->kind != kTask || std::abs(mouseX - pressX) < 6 * S) return;
            dragged = pressed;
            grab = pressX - blockOf(*dragged).left;
            hideTip();
        }
        auto inGroup = [&](const Item& i) { return i.kind == kTask && i.pin.empty() == dragged->pin.empty(); };
        float from = 1e9f, to = 0;
        for (auto& i : items) if (inGroup(*i)) { from = std::min(from, i->r.left); to = std::max(to, i->r.right); }
        auto block = blockOf(*dragged);
        float width = block.right - block.left, left = std::max(from, std::min(mouseX - grab, to - width));
        for (size_t guard = 0; guard < items.size(); guard++) { // step past each neighbour whose middle has been crossed
            block = blockOf(*dragged);
            std::shared_ptr<Item> before, after;
            for (auto& i : items) if (inGroup(*i) && !together(*i, *dragged)) {
                if (i->r.right <= block.left) before = i;
                else if (!after) after = i;
            }
            auto middle = [&](const Item& i) { auto r = blockOf(i); return (r.left + r.right) / 2; };
            if (before && left < middle(*before)) swapWith(*before, true);
            else if (after && left + width > middle(*after)) swapWith(*after, false);
            else break;
        }
        block = blockOf(*dragged);
        for (auto& i : items) if (i->kind == kTask && together(*i, *dragged)) i->shift = left - block.left;
        repaint();
    }
    void swapWith(const Item& other, bool toFront) { // puts the dragged block just before or just after another one
        std::vector<std::shared_ptr<Item>> moving, rest;
        for (auto& i : items) (i->kind == kTask && together(*i, *dragged) ? moving : rest).push_back(i);
        std::vector<std::pair<std::shared_ptr<Item>, float>> was;
        for (auto& i : rest) if (i->kind == kTask) was.push_back({i, i->r.left + i->shift});
        size_t at = 0;
        for (size_t k = 0; k < rest.size(); k++)
            if (rest[k]->kind == kTask && together(*rest[k], other)) { if (toFront) { at = k; break; } at = k + 1; }
        rest.insert(rest.begin() + at, moving.begin(), moving.end());
        items.swap(rest);
        placeTasks();
        for (auto& w : was) w.first->shift = w.second - w.first->r.left; // the others slide over
        startAnimating();
    }
    void endDrag(bool keep) {
        auto was = dragged;
        dragged = nullptr;
        pressed = nullptr;
        if (GetCapture() == bar.hwnd) ReleaseCapture();
        if (!was) return;
        if (keep && !was->pin.empty()) {
            std::vector<wstring> order;
            for (auto& i : items) if (i->kind == kTask && !i->pin.empty()) order.push_back(i->pin);
            setPinOrder(order);
        } else if (keep) { // put this bar's windows back into the places they held in the shared order
            std::vector<HWND> mine;
            for (auto& i : items) if (i->kind == kTask && i->pin.empty()) mine.push_back(i->hwnd);
            size_t next = 0;
            for (auto& h : windowOrder) if (std::find(mine.begin(), mine.end(), h) != mine.end()) h = mine[next++];
        }
        refreshWaiting = false;
        refreshSoon(1);
        startAnimating();
    }
    void loadPictures() {
        startFrame = 0;
        wstring key = resolveSettingPath(cfg.startImage) + L"|" + pictureStamp + L"|" + std::to_wstring(S * cfg.startSize) + L"|" + std::to_wstring(cfg.gifFps);
        if (key == startKey && !startFrames.empty()) return;
        startFrames.clear();
        startKey = key;
        for (auto& o : bars) // monitors with the same scaling share one set of frames
            if (o.get() != this && o->startKey == key && !o->startFrames.empty()) { startFrames = o->startFrames; return; }
        if (auto d = openPicture(resolveSettingPath(cfg.startImage)))
            startFrames = loadAnimation(d, (int)lroundf(cfg.startSize * S), cfg.gifFps);
    }
    void loadCover() {
        float size = coverSize();
        if (coverId == song.artId && coverScale == size && (cover || song.art.empty())) return;
        cover = {};
        coverId = song.artId;
        coverScale = size;
        if (song.art.empty() || !cfg.nowPlaying) return;
        Com<IWICStream> data;
        Com<IWICBitmapDecoder> d;
        Com<IWICBitmapFrameDecode> f;
        Com<IWICBitmapClipper> clip;
        UINT w = 0, h = 0;
        if (FAILED(gWIC->CreateStream(data.put())) || FAILED(data->InitializeFromMemory(song.art.data(), (DWORD)song.art.size())) ||
            FAILED(gWIC->CreateDecoderFromStream(data, nullptr, WICDecodeMetadataCacheOnDemand, d.put())) ||
            FAILED(d->GetFrame(0, f.put())) || FAILED(f->GetSize(&w, &h)) || !w || !h || FAILED(gWIC->CreateBitmapClipper(clip.put()))) return;
        int side = (int)std::min(w, h), px = (int)lroundf(size); // the middle square of it: video covers are wide
        WICRect c = {((int)w - side) / 2, ((int)h - side) / 2, side, side};
        if (SUCCEEDED(clip->Initialize(f, &c))) cover = bitmapFrom(clip, px, px);
    }
    void loadBackground() {
        wstring path = resolveSettingPath(cfg.image);
        D2D1_SIZE_F size = {panel.right - panel.left, panel.bottom - panel.top};
        wstring key = path + L"|" + wide(cfg.imageFit) + L"|" + std::to_wstring((int)size.width) + L"x" + std::to_wstring((int)size.height);
        if (background && key == backgroundKey) return;
        background = {};
        backgroundKey = key;
        auto d = openPicture(path);
        Com<IWICBitmapFrameDecode> f;
        UINT sw = 0, sh = 0;
        int w = (int)size.width, h = (int)size.height;
        if (!d || w < 1 || h < 1 || FAILED(d->GetFrame(0, f.put())) || FAILED(f->GetSize(&sw, &sh)) || !sw || !sh) return;
        if (cfg.imageFit == "tile") {
            float k = std::min(1.f, 1024.f / std::max(sw, sh)); // a repeating pattern has no need to be larger
            background = bitmapFrom(f, std::max(1, (int)(sw * k)), std::max(1, (int)(sh * k)));
        } else if (cfg.imageFit == "stretch") {
            background = bitmapFrom(f, w, h);
        } else { // cover: cut out the middle strip with the bar's shape, then scale only that
            float k = std::max((float)w / sw, (float)h / sh);
            int cw = std::min((int)sw, std::max(1, (int)lroundf(w / k))), ch = std::min((int)sh, std::max(1, (int)lroundf(h / k)));
            WICRect c = {((int)sw - cw) / 2, ((int)sh - ch) / 2, cw, ch};
            Com<IWICBitmapClipper> clip;
            gWIC->CreateBitmapClipper(clip.put());
            if (clip && SUCCEEDED(clip->Initialize(f, &c))) background = bitmapFrom(clip, w, h);
        }
    }
    void drawPanel() {
        // Nearly invisible pixels out to the screen edge, so a click in the gap below a button still lands on it.
        gRT->FillRectangle(D2D1::RectF(0, 0, (float)bar.w, (float)bar.h), brush(0x000000, 1 / 255.f));
        float rad = cfg.radius * S;
        Com<ID2D1BitmapBrush> picture;
        if (background) {
            auto wrap = cfg.imageFit == "tile" ? D2D1_EXTEND_MODE_WRAP : D2D1_EXTEND_MODE_CLAMP;
            gRT->CreateBitmapBrush(background, D2D1::BitmapBrushProperties(wrap, wrap, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR),
                                   D2D1::BrushProperties(cfg.imageOpacity, D2D1::Matrix3x2F::Translation(panel.left, panel.top)),
                                   picture.put());
        }
        auto line = cfg.gradientBorder ? gradient(cfg.accent, cfg.accent2, 0.75f, panel.left, panel.right) : Com<ID2D1LinearGradientBrush>();
        for (auto& part : sections) { // the picture and the border colours run on from one section to the next
            if (cfg.shadow) {
                int n = (int)std::min({9 * S, cfg.margin * S, sections.size() > 1 ? cfg.pillGap * S : 99.f});
                for (int i = n; i > 0; i--) {
                    float k = 1 - (float)i / (n + 1);
                    auto r = shrink(part, (float)-i);
                    r.top += 2 * S; r.bottom += 1 * S;
                    gRT->DrawRoundedRectangle(rounded(r, rad + i), brush(0x000000, 0.26f * k * k), 1.6f);
                }
            }
            auto rr = rounded(part, rad);
            gRT->FillRoundedRectangle(rr, brush(cfg.bg, cfg.opacity));
            if (picture) {
                gRT->FillRoundedRectangle(rr, picture);
                if (cfg.imageDim > 0) gRT->FillRoundedRectangle(rr, brush(cfg.bg, cfg.imageDim));
            }
            auto edge = rounded(shrink(part, 0.5f * S), rad - 0.5f * S);
            if (line) gRT->DrawRoundedRectangle(edge, line, S);
            else gRT->DrawRoundedRectangle(edge, brush(cfg.border), S);
        }
    }
    // ---- the live parts
    static uint32_t loadColour(int v) { return v >= 85 ? 0xF7768E : v >= 60 ? 0xE0AF68 : cfg.accent; }
    // Short straight lines, a fortieth of a circle at most: at this size they cannot be told from a curve.
    // Angles run clockwise from the top.
    static void addArc(ID2D1GeometrySink* k, float x, float y, float R, float from, float to) {
        int n = std::max(1, (int)std::ceil(std::abs(to - from) / 0.16f));
        for (int j = 1; j <= n; j++) {
            float a = from + (to - from) * j / n;
            k->AddLine({x + R * std::sin(a), y - R * std::cos(a)});
        }
    }
    void drawMeter(const Item& i, const D2D1_RECT_F& r, float cy, ID2D1Brush* ink, ID2D1Brush* soft) {
        int v = usageOf(i.kind);
        float R = 10.5f * S, x = r.left + 8 * S + R, wide = 3.2f * S;
        gRT->DrawEllipse({{x, cy}, R, R}, brush(cfg.border), wide);
        auto b = brush(loadColour(v));
        if (v >= 99) gRT->DrawEllipse({{x, cy}, R, R}, b, wide);
        else if (v > 0) {
            Com<ID2D1PathGeometry> g;
            Com<ID2D1GeometrySink> k;
            if (SUCCEEDED(gD2D->CreatePathGeometry(g.put())) && SUCCEEDED(g->Open(k.put()))) {
                k->BeginFigure({x, cy - R}, D2D1_FIGURE_BEGIN_HOLLOW);
                addArc(k, x, cy, R, 0, 6.2831853f * v / 100);
                k->EndFigure(D2D1_FIGURE_END_OPEN);
                k->Close();
                gRT->DrawGeometry(g, b, wide);
            }
        }
        float t = x + R + 8 * S;
        wstring name = meterName(i.kind), value = percentText(v);
        if (twoRows()) {
            float h1 = textSize(name, fDate).height, h2 = textSize(value, fText).height, y = cy - (h1 + h2) / 2;
            drawText(name, fDate, {t, y, r.right, y + h1}, soft);
            drawText(value, fText, {t, y + h1, r.right, y + h1 + h2}, ink);
        } else {
            drawText(name, fDate, {t, r.top, r.right, r.bottom}, soft);
            drawText(value, fText, {t + textSize(name, fDate).width + 5 * S, r.top, r.right, r.bottom}, ink);
        }
    }
    void drawNetwork(const D2D1_RECT_F& r, float cy, ID2D1Brush* soft) {
        D2D1_RECT_F g = {r.left + 8 * S, r.top + 7 * S, r.left + 60 * S, r.bottom - 7 * S};
        auto in = brush(cfg.accent), out = brush(cfg.accent2);
        float most = 128 * 1024; // so that a trickle does not look like a flood
        for (auto& t : traffic) most = std::max({most, t.first, t.second});
        gRT->DrawLine({g.left, g.bottom}, {g.right, g.bottom}, brush(cfg.border), S);
        for (int up = 1; up >= 0; up--) {
            if (traffic.size() < 2) break;
            for (int fill = up ? 0 : 1; fill >= 0; fill--) { // the download line also has a soft area below it
                Com<ID2D1PathGeometry> path;
                Com<ID2D1GeometrySink> k;
                if (FAILED(gD2D->CreatePathGeometry(path.put())) || FAILED(path->Open(k.put()))) break;
                float step = (g.right - g.left) / (kTraffic - 1), x = g.right - step * (traffic.size() - 1);
                auto y = [&](size_t n) { return g.bottom - (g.bottom - g.top) * (up ? traffic[n].second : traffic[n].first) / most; };
                k->BeginFigure({x, fill ? g.bottom : y(0)}, fill ? D2D1_FIGURE_BEGIN_FILLED : D2D1_FIGURE_BEGIN_HOLLOW);
                for (size_t n = fill ? 0 : 1; n < traffic.size(); n++) k->AddLine({x + step * n, y(n)});
                if (fill) k->AddLine({g.right, g.bottom});
                k->EndFigure(fill ? D2D1_FIGURE_END_CLOSED : D2D1_FIGURE_END_OPEN);
                k->Close();
                if (fill) gRT->FillGeometry(path, brush(cfg.accent, 0.22f));
                else gRT->DrawGeometry(path, up ? out : in, 1.3f * S);
            }
        }
        float t = g.right + 8 * S, arrow = textSize(L"\u2193 ", fDate).width, h = textSize(L"0", fDate).height;
        for (int up = 0; up < (twoRows() ? 2 : 1); up++) {
            float y = twoRows() ? cy + (up ? 0.5f * S : -h - 0.5f * S) : cy - h / 2;
            drawText(up ? L"\u2191" : L"\u2193", fDate, {t, y, t + arrow, y + h}, up ? out : in);
            drawText(speedText(up ? usage.up : usage.down), fDate, {t + arrow, y, r.right, y + h}, soft);
        }
    }
    void drawMusic(const D2D1_RECT_F& r, float cy, ID2D1Brush* ink, ID2D1Brush* soft) {
        float size = coverSize(), x = std::round(r.left + 6 * S), y = std::round(cy - size / 2);
        auto box = rounded({x, y, x + size, y + size}, std::min(cfg.radius, 7.f) * S);
        if (cover) {
            Com<ID2D1BitmapBrush> b;
            gRT->CreateBitmapBrush(cover, D2D1::BitmapBrushProperties(), D2D1::BrushProperties(1, D2D1::Matrix3x2F::Translation(x, y)), b.put());
            if (b) gRT->FillRoundedRectangle(box, b);
        } else { // a note on the accent colours
            if (auto g = gradient(cfg.accent, cfg.accent2, 1, x, x + size)) gRT->FillRoundedRectangle(box, g);
            auto dark = brush(cfg.bg);
            float u = size / 30, nx = x + size / 2, ny = y + size / 2;
            gRT->FillEllipse({{nx - 5 * u, ny + 6 * u}, 3.2f * u, 2.6f * u}, dark);
            gRT->FillEllipse({{nx + 5 * u, ny + 4 * u}, 3.2f * u, 2.6f * u}, dark);
            gRT->DrawLine({nx - 2.6f * u, ny + 6 * u}, {nx - 2.6f * u, ny - 6 * u}, dark, 1.6f * u);
            gRT->DrawLine({nx + 7.4f * u, ny + 4 * u}, {nx + 7.4f * u, ny - 8 * u}, dark, 1.6f * u);
            gRT->DrawLine({nx - 3.2f * u, ny - 6 * u}, {nx + 8 * u, ny - 8 * u}, dark, 3 * u);
        }
        if (crowd >= 1) return;
        float t = x + size + 8 * S, e = r.right - 6 * S + 2 * S;
        if (twoRows() && !song.artist.empty()) {
            float h1 = textSize(L"0", fText).height, h2 = textSize(L"0", fDate).height, ty = cy - (h1 + h2) / 2;
            drawText(song.title, fText, {t, ty, e, ty + h1}, ink);
            drawText(song.artist, fDate, {t, ty + h1, e, ty + h1 + h2}, soft);
        } else drawText(song.title, fText, {t, r.top, e, r.bottom}, ink);
    }
    template <class F> void forWaveBars(const D2D1_RECT_F& r, F each) {
        float cy = (r.top + r.bottom) / 2, most = (r.bottom - r.top - 10 * S) / 2, wide = std::max(2.f, std::round(3 * S));
        for (int k = 0; k < kWaveBars; k++) {
            float h = std::max(wide / 2, most * levels[k] / 24), x = std::round(r.left + (6 + 5 * k) * S);
            each(k, x, x + wide, cy - h, cy + h);
        }
    }
    void drawWave(const D2D1_RECT_F& r) {
        auto g = gradient(cfg.accent, cfg.accent2, song.playing ? 1 : 0.45f, r.left, r.right);
        if (g && !waveHidden) forWaveBars(r, [&](int, float x0, float x1, float y0, float y1) { gRT->FillRoundedRectangle(rounded({x0, y0, x1, y1}, x1 - x0), g); });
    }
    void drawTriangle(float x0, float x1, float cy, float h, ID2D1Brush* b) { // pointing from x0 to x1
        Com<ID2D1PathGeometry> g;
        Com<ID2D1GeometrySink> k;
        if (FAILED(gD2D->CreatePathGeometry(g.put())) || FAILED(g->Open(k.put()))) return;
        k->BeginFigure({x0, cy - h}, D2D1_FIGURE_BEGIN_FILLED);
        k->AddLine({x1, cy});
        k->AddLine({x0, cy + h});
        k->EndFigure(D2D1_FIGURE_END_CLOSED);
        k->Close();
        gRT->FillGeometry(g, b);
    }
    void drawMediaButton(Kind kind, float cx, float cy) {
        bool can = kind == kPlay || (kind == kNext ? song.canNext : song.canPrev);
        auto b = brush(kind == kPlay ? cfg.text : cfg.muted, can ? 1 : 0.4f);
        float u = S;
        if (kind == kPlay && song.playing)
            for (int k = -1; k <= 1; k += 2) gRT->FillRoundedRectangle(rounded({cx + k * 3.4f * u - 1.6f * u, cy - 6 * u, cx + k * 3.4f * u + 1.6f * u, cy + 6 * u}, u), b);
        else if (kind == kPlay) drawTriangle(cx - 4 * u, cx + 7 * u, cy, 6.5f * u, b);
        else {
            float d = kind == kNext ? 1.f : -1.f;
            drawTriangle(cx - d * 5 * u, cx + d * 3 * u, cy, 5 * u, b);
            gRT->DrawLine({cx + d * 4.4f * u, cy - 5 * u}, {cx + d * 4.4f * u, cy + 5 * u}, b, 1.8f * u);
        }
    }
    void drawCloud(float x, float y, float u, ID2D1Brush* b) {
        gRT->FillEllipse({{x - 4 * u, y + 1 * u}, 4 * u, 4 * u}, b);
        gRT->FillEllipse({{x + 1 * u, y - 2 * u}, 5.4f * u, 5.4f * u}, b);
        gRT->FillEllipse({{x + 6 * u, y + 1.6f * u}, 3.4f * u, 3.4f * u}, b);
        gRT->FillRoundedRectangle(rounded({x - 7 * u, y, x + 9 * u, y + 5 * u}, 2.5f * u), b);
    }
    void drawWeather(const D2D1_RECT_F& r, float cy, ID2D1Brush* ink) {
        float x = r.left + 19 * S, u = S;
        int c = weatherFresh() ? weather.code : -1;
        auto cloud = brush(cfg.muted), sun = brush(0xE0AF68), wet = brush(cfg.accent), white = brush(cfg.text);
        auto sky = [&](float sx, float sy, float k) { // the sun, or the moon at night
            if (weather.day) {
                gRT->FillEllipse({{sx, sy}, 4 * k, 4 * k}, sun);
                for (int n = 0; n < 8; n++) {
                    float a = n * 0.7853982f, ca = std::cos(a), sa = std::sin(a);
                    gRT->DrawLine({sx + 6 * k * ca, sy + 6 * k * sa}, {sx + 8.2f * k * ca, sy + 8.2f * k * sa}, sun, 1.5f * k);
                }
            } else {
                Com<ID2D1PathGeometry> g;
                Com<ID2D1GeometrySink> p;
                if (FAILED(gD2D->CreatePathGeometry(g.put())) || FAILED(g->Open(p.put()))) return;
                // Two circles through the same two points: the outer edge the long way round, then back along the inner one.
                float R = 7 * k, r2 = 5.8f * k, off = 4 * k, along = (R * R - r2 * r2 + off * off) / (2 * off);
                float outer = std::acos(along / R), inner = std::acos((along - off) / r2), turn = 0.7853982f; // opens to the upper right
                p->BeginFigure({sx + R * std::sin(turn + outer), sy - R * std::cos(turn + outer)}, D2D1_FIGURE_BEGIN_FILLED);
                addArc(p, sx, sy, R, turn + outer, turn + 6.2831853f - outer);
                addArc(p, sx + off * std::sin(turn), sy - off * std::cos(turn), r2, turn + 6.2831853f - inner, turn + inner);
                p->EndFigure(D2D1_FIGURE_END_CLOSED);
                p->Close();
                gRT->FillGeometry(g, brush(cfg.accent2));
            }
        };
        bool storm = c >= 95, snow = (c >= 71 && c <= 77) || c == 85 || c == 86, rain = !storm && !snow && c >= 51, fog = c == 45 || c == 48;
        if (c < 0) drawCloud(x, cy, u, brush(cfg.border));
        else if (c <= 1) sky(x, cy, u);
        else if (c == 2) { sky(x + 4 * u, cy - 3 * u, 0.8f * u); drawCloud(x - 1 * u, cy + 2 * u, 0.9f * u, cloud); }
        else if (fog) for (int k = -1; k <= 1; k++) gRT->DrawLine({x - (8 - (k == 0 ? 0 : 2)) * u, cy + k * 4 * u}, {x + (8 - (k == 0 ? 2 : 0)) * u, cy + k * 4 * u}, cloud, 1.8f * u);
        else drawCloud(x - u, cy - (rain || snow || storm ? 3 : 0) * u, u, cloud);
        for (int k = -1; k <= 1; k++) {
            float dx = x + k * 5 * u, dy = cy + 5 * u;
            if (rain) gRT->DrawLine({dx + u, dy - 0.5f * u}, {dx - 0.8f * u, dy + 4 * u}, wet, 1.5f * u);
            if (snow) gRT->FillEllipse({{dx, dy + 2 * u}, 1.5f * u, 1.5f * u}, white);
        }
        if (storm) {
            gRT->DrawLine({x + 2 * u, cy + u}, {x - 2 * u, cy + 6 * u}, sun, 1.8f * u);
            gRT->DrawLine({x - 2 * u, cy + 6 * u}, {x + 2 * u, cy + 6 * u}, sun, 1.8f * u);
            gRT->DrawLine({x + 2 * u, cy + 6 * u}, {x - 1 * u, cy + 11 * u}, sun, 1.8f * u);
        }
        drawText(weatherLabel(), fText, {r.left + 33 * S, r.top, r.right, r.bottom}, ink);
    }
    // A soft light rising from the edge under the app that is being used. Worked out once as a small picture.
    void drawGlow(const D2D1_RECT_F& r, float a) {
        const int w = 64, h = 32;
        uint32_t key = cfg.accent * 31 + cfg.accent2 * 2 + cfg.top;
        if (!glow || glowKey != key) {
            std::vector<uint32_t> px(w * h);
            for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
                float dx = (x + 0.5f - w / 2) / (w / 2), dy = (cfg.top ? y + 0.5f : h - y - 0.5f) / h;
                float d = std::min(1.f, std::sqrt(dx * dx + dy * dy)), al = 0.7f * (1 - d) * (1 - d) * (1 + d);
                uint32_t c = (uint32_t)(al * 255 + 0.5f) << 24;
                for (int k = 0; k < 24; k += 8) {
                    float v = ((cfg.accent >> k) & 255) * (1 - d) + ((cfg.accent2 >> k) & 255) * d;
                    c |= (uint32_t)(v * al + 0.5f) << k;
                }
                px[y * w + x] = c;
            }
            glow = {};
            gRT->CreateBitmap(D2D1::SizeU(w, h), px.data(), w * 4,
                              D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96), glow.put());
            glowKey = key;
        }
        D2D1_RECT_F to = {r.left - 2 * S, cfg.top ? panel.top + S : r.bottom - 25 * S, r.right + 2 * S, cfg.top ? r.top + 25 * S : panel.bottom - S};
        if (glow) gRT->DrawBitmap(glow, to, a, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    }
    void drawStart(const Item& i, float cx, float cy) {
        float size = cfg.startSize * S * (1 + 0.06f * i.hover);
        if (!startFrames.empty()) {
            ID2D1Bitmap* b = startFrames[startFrame % startFrames.size()].bmp;
            auto s = b->GetSize();
            drawBitmap(b, cx, cy, s.width, s.height);
            return;
        }
        auto g = gradient(cfg.accent, cfg.accent2, 1, cx - size / 2, cx + size / 2);
        if (!g) return;
        uint32_t code = (uint32_t)strtoul(cfg.startGlyph.c_str(), nullptr, 16);
        if (code > 0x20 && code < 0x110000 && nerdFont) {
            wstring s;
            if (code < 0x10000) s = wstring(1, (wchar_t)code);
            else { code -= 0x10000; s += (wchar_t)(0xD800 + (code >> 10)); s += (wchar_t)(0xDC00 + (code & 0x3FF)); }
            drawText(s, fGlyph, {cx - size, cy - size, cx + size, cy + size}, g, true);
            return;
        }
        // Built-in icon: a ring of dots around a rounded diamond. No font needed.
        float R = size * 0.42f;
        for (int k = 0; k < 8; k++) {
            float a = k * 3.14159265f / 4, d = size * (k % 2 ? 0.045f : 0.07f);
            gRT->FillEllipse({{cx + R * std::cos(a), cy + R * std::sin(a)}, d, d}, g);
        }
        D2D1_MATRIX_3X2_F old;
        gRT->GetTransform(&old);
        const float c = 0.70710678f; // 45 degrees about the centre
        gRT->SetTransform(D2D1::Matrix3x2F(c, c, -c, c, cx - c * cx + c * cy, cy - c * cx - c * cy) *
                          *D2D1::Matrix3x2F::ReinterpretBaseType(&old));
        float q = size * 0.17f;
        gRT->FillRoundedRectangle(rounded({cx - q, cy - q, cx + q, cy + q}, q * 0.45f), g);
        gRT->SetTransform(old);
    }
    void drawItem(const Item& i) {
        auto r = placeOf(i);
        float cx = (r.left + r.right) / 2, cy = (r.top + r.bottom) / 2;
        float lit = i.kind == kStart ? std::max(i.hover, menuOpen ? 1.f : 0.f)
                  : i.kind == kTray ? std::max(i.hover, peeking ? 1.f : 0.f) : std::max(i.hover, dragged && i.kind == kTask && together(i, *dragged) ? 1.f : i.active * 0.75f);
        if (lit > 0.01f) gRT->FillRoundedRectangle(rounded(r, std::max(0.f, cfg.radius - 5) * S), brush(cfg.surface, 0.95f * lit));
        auto ink = brush(cfg.text), soft = brush(cfg.muted);
        switch (i.kind) {
        case kStart: drawStart(i, cx, cy); break;
        case kTask: {
            float px = std::min(cfg.iconSize * S, std::max(4.f, r.right - r.left - 4 * S));
            float ix = cfg.titles && i.hwnd ? r.left + std::min((r.right - r.left) / 2, px / 2 + 8 * S) : cx;
            if (cfg.glow && i.active > 0.01f) drawGlow(r, i.active);
            if (i.icon) {
                float e = i.lift * i.lift * (3 - 2 * i.lift), grow = cfg.hoverEffect == "lift" ? 0 : 0.24f, rise = cfg.hoverEffect == "grow" ? 0 : 4;
                float big = std::min(px * (1 + grow * e), std::max(px, r.bottom - r.top + S)), y = cy - S + (cfg.top ? 1 : -1) * rise * S * e;
                float alpha = i.minimised ? 0.6f + 0.4f * e : 1;
                if (e == 0) drawBitmap(i.icon, ix, cy - S, px, px, alpha);
                else gRT->DrawBitmap(i.icon, D2D1::RectF(ix - big / 2, y - big / 2, ix + big / 2, y + big / 2), alpha, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
            }
            if (cfg.titles && i.hwnd) {
                D2D1_RECT_F t = {ix + px / 2 + 8 * S, r.top, r.right - 8 * S, r.bottom - 2 * S};
                if (t.right > t.left + 8 * S) drawText(i.title, fText, t, i.active > 0.5f ? ink : soft);
            }
            if (i.hwnd) { // a dot while running, growing to a line for the active window
                float w = (5 + 15 * i.active + 4 * i.hover * (1 - i.active)) * S, h = 3 * S;
                float y = cfg.top ? r.top - 3 * S : r.bottom;
                D2D1_RECT_F p = {cx - w / 2, y, cx + w / 2, y + h};
                if (i.flashing) gRT->FillRoundedRectangle(rounded(p, h), brush(0xFF9E64));
                else if (i.active > 0.01f || i.hover > 0.01f) {
                    if (auto g = gradient(cfg.accent, cfg.accent2, 1, p.left, p.right)) gRT->FillRoundedRectangle(rounded(p, h), g);
                } else gRT->FillRoundedRectangle(rounded(p, h), brush(cfg.muted, i.minimised ? 0.5f : 0.9f));
            }
            break;
        }
        case kMusic: drawMusic(r, cy, ink, soft); break;
        case kWave: drawWave(r); break;
        case kPrev: case kPlay: case kNext: drawMediaButton(i.kind, cx, cy); break;
        case kCpu: case kRam: case kGpu: drawMeter(i, r, cy, ink, soft); break;
        case kNet: drawNetwork(r, cy, soft); break;
        case kWeather: drawWeather(r, cy, ink); break;
        case kTray: { // chevron
            float d = 4.5f * S, up = (cfg.top != peeking) ? -1.f : 1.f;
            gRT->DrawLine({cx - d, cy + up * d / 2}, {cx, cy - up * d / 2}, soft, 1.6f * S);
            gRT->DrawLine({cx, cy - up * d / 2}, {cx + d, cy + up * d / 2}, soft, 1.6f * S);
            break;
        }
        case kQuick: // two sliders
            for (int k = -1; k <= 1; k += 2) {
                float y = cy + k * 4 * S, knob = cx - k * 3 * S;
                gRT->DrawLine({cx - 7 * S, y}, {cx + 7 * S, y}, soft, 1.6f * S);
                gRT->FillEllipse({{knob, y}, 2.8f * S, 2.8f * S}, ink);
            }
            break;
        case kBattery: {
            D2D1_RECT_F b = {r.left + 8 * S, cy - 5 * S, r.left + 26 * S, cy + 5 * S};
            gRT->DrawRoundedRectangle(rounded(b, 2.5f * S), soft, 1.3f * S);
            gRT->FillRectangle(D2D1::RectF(b.right + 1.2f * S, cy - 2 * S, b.right + 2.8f * S, cy + 2 * S), soft);
            auto f = shrink(b, 2.2f * S);
            f.right = f.left + (f.right - f.left) * batteryPercent / 100.f;
            gRT->FillRectangle(f, brush(charging ? 0x9ECE6A : batteryPercent <= 20 ? 0xF7768E : cfg.accent));
            drawText(batteryLabel(), fText, {r.left + 33 * S, r.top, r.right, r.bottom}, ink);
            break;
        }
        case kClock:
            if (twoLines()) {
                float h1 = textSize(clockText, fClock).height, h2 = textSize(dateText, fDate).height;
                float y = cy - (h1 + h2) / 2;
                drawText(clockText, fClock, {r.left, y, r.right, y + h1}, ink, true);
                drawText(dateText, fDate, {r.left, y + h1, r.right, y + h1 + h2}, soft, true);
            } else {
                drawText(clockLine(), fClock, r, ink, true);
            }
            break;
        }
    }
    static D2D1_RECT_F placeOf(const Item& i) { return {i.r.left + i.shift, i.r.top, i.r.right + i.shift, i.r.bottom}; }
    RECT outer(const D2D1_RECT_F& r) {
        return {(LONG)std::floor(r.left - 2 * S), (LONG)std::floor(r.top - 6 * S), (LONG)std::ceil(r.right + 2 * S), (LONG)std::ceil(r.bottom + 6 * S)};
    }
    void renderPanel() {
        panelPicture = {};
        RECT all = {0, 0, bar.w, bar.h};
        if (!bar.render(all, [&] { drawPanel(); })) return;
        GdiFlush();
        gRT->CreateBitmap(D2D1::SizeU(bar.w, bar.h), bar.bits, bar.w * 4,
                          D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96),
                          panelPicture.put());
    }
    void drawBar(const RECT& r) { // whatever of the bar lies in r
        // The panel is drawn once and copied from then on, so a GIF frame costs two small copies.
        if (panelPicture) {
            auto d = D2D1::RectF((float)r.left, (float)r.top, (float)r.right, (float)r.bottom);
            gRT->DrawBitmap(panelPicture, d, 1, D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR, d);
        } else drawPanel();
        if (divider > 0) {
            float end = 0;
            for (auto& i : items) if (i->kind == kTask && !i->pin.empty()) end = std::max(end, i->r.right);
            float x = end + (4 * S * taskSqueeze + divider) / 2, cy = (panel.top + panel.bottom) / 2;
            gRT->DrawLine({x, cy - 9 * S}, {x, cy + 9 * S}, brush(cfg.border), S);
        }
        for (int top = 0; top < 2; top++) // what is being dragged goes over the rest
            for (auto& i : items) {
                if ((dragged && i->kind == kTask && together(*i, *dragged)) != (top == 1)) continue;
                RECT o = outer(placeOf(*i)), x;
                if (IntersectRect(&x, &o, &r)) drawItem(*i);
            }
    }
    void repaint(const RECT* dirty = nullptr) {
        if (fullscreen) return;
        RECT r = dirty ? *dirty : RECT{0, 0, bar.w, bar.h}, x;
        if (!items.empty()) { RECT s = outer(items.front()->r); if (IntersectRect(&x, &s, &r)) startCells.clear(); }
        for (auto& i : items) if (i->kind == kWave) { RECT s = outer(i->r); if (IntersectRect(&x, &s, &r)) waveBase.clear(); }
        bool ok = bar.paint(r, [&] { drawBar(r); });
#ifdef FLOATBAR_DUMP // test builds only: the bar's pixels, with transparency, for checking without a compositor
        GdiFlush();
        if (HANDLE f = CreateFileW(L"dump.raw", GENERIC_WRITE, 7, nullptr, CREATE_ALWAYS, 0, nullptr); f != INVALID_HANDLE_VALUE) {
            DWORD n; int s[2] = {bar.w, bar.h};
            WriteFile(f, s, 8, &n, nullptr); WriteFile(f, bar.bits, bar.w * bar.h * 4, &n, nullptr); CloseHandle(f);
        }
#endif
        if (!ok) graphicsLost();
    }
    void copyCell(const RECT& r, std::vector<uint32_t>& cell, bool save) {
        int cw = r.right - r.left;
        if (save) cell.resize((size_t)cw * (r.bottom - r.top));
        GdiFlush();
        for (int y = r.top; y < r.bottom; y++) {
            uint32_t* row = (uint32_t*)bar.bits + (size_t)y * bar.w + r.left;
            uint32_t* kept = cell.data() + (size_t)(y - r.top) * cw;
            memcpy(save ? kept : row, save ? row : kept, cw * 4);
        }
    }
    void showNextFrame() {
        UINT was = startFrames[startFrame].ms;
        startFrame = (startFrame + 1) % startFrames.size();
        if (startFrames[startFrame].ms != was) SetTimer(bar.hwnd, tGif, startFrames[startFrame].ms, nullptr);
        RECT r = outer(items.front()->r), all = {0, 0, bar.w, bar.h};
        if (!bar.bits || !IntersectRect(&r, &r, &all)) return;
        if (startCells.size() == startFrames.size() && !startCells[startFrame].empty()) {
            copyCell(r, startCells[startFrame], false);
            bar.present(r);
            return;
        }
        auto kept = std::move(startCells); // repaint() clears them
        repaint(&r);
        kept.resize(startFrames.size());
        copyCell(r, kept[startFrame], true);
        startCells = std::move(kept);
    }
    // The visualiser moves many times a second, so its frames do without Direct2D: the empty background is kept once,
    // and each frame is a copy of that with the bars put straight into the bitmap.
    std::vector<uint32_t> waveBase;
    bool waveHidden = false;
    void showWave() {
        if (fullscreen) return;
        for (auto& i : items) if (i->kind == kWave && i->r.right > 0) {
            RECT r = outer(placeOf(*i)), all = {0, 0, bar.w, bar.h};
            if (!bar.bits || !IntersectRect(&r, &r, &all)) return;
            if (waveBase.empty()) {
                waveHidden = true;
                bool ok = bar.render(r, [&] { drawBar(r); });
                waveHidden = false;
                if (!ok) return;
                copyCell(r, waveBase, true);
            } else copyCell(r, waveBase, false);
            forWaveBars(i->r, [&](int k, float x0, float x1, float y0, float y1) {
                uint32_t c = 0;
                for (int b = 0; b < 24; b += 8) {
                    int from = (cfg.accent >> b) & 255, to = (cfg.accent2 >> b) & 255;
                    c |= (uint32_t)(from + (to - from) * k / (kWaveBars - 1)) << b;
                }
                putCapsule(x0, x1, y0, y1, c, song.playing ? 1 : 0.45f);
            });
            bar.present(r);
        }
    }
    void putCapsule(float x0, float x1, float y0, float y1, uint32_t c, float alpha) { // an upright bar with round ends
        float rad = (x1 - x0) / 2, cx = (x0 + x1) / 2, top = y0 + rad, bottom = std::max(top, y1 - rad);
        for (int y = std::max(0, (int)y0 - 1); y <= std::min(bar.h - 1, (int)y1 + 1); y++)
            for (int x = std::max(0, (int)x0 - 1); x <= std::min(bar.w - 1, (int)x1 + 1); x++) {
                float dx = x + 0.5f - cx, dy = y + 0.5f, d = dy < top ? top - dy : dy > bottom ? dy - bottom : 0;
                float a = std::min(1.f, std::max(0.f, rad + 0.5f - std::sqrt(dx * dx + d * d))) * alpha;
                if (a <= 0) continue;
                uint32_t& p = ((uint32_t*)bar.bits)[(size_t)y * bar.w + x];
                uint32_t out = (uint32_t)(255 * a + (p >> 24) * (1 - a) + 0.5f) << 24;
                for (int b = 0; b < 24; b += 8) out |= (uint32_t)(((c >> b) & 255) * a + ((p >> b) & 255) * (1 - a) + 0.5f) << b;
                p = out;
            }
    }
    void repaintKinds(Kind from, Kind to) { // items that sit side by side, in one go
        RECT all = {};
        for (auto& i : items) if (i->kind >= from && i->kind <= to && i->r.right > 0) { RECT o = outer(i->r); UnionRect(&all, &all, &o); }
        if (!IsRectEmpty(&all)) repaint(&all);
    }
    void repaintItem(const Item& i) { RECT r = outer(placeOf(i)); repaint(&r); }
    void relayout() {
        placeBar();
        loadBackground();
        loadCover();
        renderPanel();
        RECT now, want = {bar.x, bar.y, bar.x + bar.w, bar.y + bar.h};
        GetWindowRect(bar.hwnd, &now);
        if (!EqualRect(&now, &want)) SetWindowPos(bar.hwnd, HWND_TOPMOST, bar.x, bar.y, bar.w, bar.h, SWP_NOACTIVATE);
        repaint();
    }
    void startAnimating() {
        if (!animating) { animating = true; lastAnim = GetTickCount64(); SetTimer(bar.hwnd, tAnim, 16, nullptr); }
    }
    void stepAnimation() {
        ULONGLONG now = GetTickCount64();
        float step = animationsOn() ? std::min(0.5f, (now - lastAnim) / 130.f) : 1;
        lastAnim = now;
        bool more = false;
        auto move = [&](float& v, float to) {
            if (v == to) return false;
            v = v < to ? std::min(to, v + step) : std::max(to, v - step);
            if (v != to) more = true;
            return true;
        };
        // In dock mode the apps on either side rise a little too.
        std::vector<Item*> row;
        for (auto& i : items) if (i->kind == kTask) row.push_back(i.get());
        size_t under = row.size();
        if (!dragged && cfg.hoverEffect != "none") for (size_t k = 0; k < row.size(); k++) if (row[k] == hovered.get()) under = k;
        std::vector<Item*> moved;
        for (size_t k = 0; k < row.size(); k++) {
            float to = under == row.size() ? 0 : k == under ? 1 : cfg.hoverEffect == "dock" && (k + 1 == under || k == under + 1) ? 0.4f : 0;
            if (move(row[k]->lift, to)) moved.push_back(row[k]);
        }
        for (auto& i : items) {
            bool a = move(i->hover, i == hovered ? 1.f : 0.f) || std::find(moved.begin(), moved.end(), i.get()) != moved.end();
            bool b = move(i->active, i->kind == kTask && i->hwnd && i->hwnd == activeWindow ? 1.f : 0.f);
            if (a || b) repaintItem(*i);
        }
        bool slid = false;
        for (auto& i : items) if (i->shift != 0 && !(dragged && together(*i, *dragged))) {
            i->shift -= i->shift * std::min(1.f, step * 2.2f);
            if (std::abs(i->shift) < 0.5f) i->shift = 0; else more = true;
            slid = true;
        }
        if (slid) repaint();
        if (!more) { KillTimer(bar.hwnd, tAnim); animating = false; }
    }
    // The GIF timer only exists while the GIF is on screen and allowed to move.
    bool gifShouldRun() {
        if (startFrames.size() < 2 || fullscreen || displayOff || locked || batterySaver) return false;
        if (cfg.gifPlay == "never") return false;
        return cfg.gifPlay != "hover" || (hovered && hovered->kind == kStart);
    }
    void updateGif(bool restart = false) {
        bool want = gifShouldRun();
        if (want == gifRunning && !restart) return;
        gifRunning = want;
        if (want) SetTimer(bar.hwnd, tGif, startFrames[startFrame].ms, nullptr);
        else KillTimer(bar.hwnd, tGif);
    }
    void hideTip() {
        KillTimer(bar.hwnd, tTip);
        if (tipVisible) { ShowWindow(tip.hwnd, SW_HIDE); tipVisible = false; tip.release(); }
    }
    void showTip() {
        KillTimer(bar.hwnd, tTip);
        if (!hovered || fullscreen || menuOpen) return;
        wstring s;
        switch (hovered->kind) {
        case kStart: s = L"Start"; break;
        case kTask:
            if (hovered->hwnd) hovered->title = windowTitle(hovered->hwnd);
            s = hovered->title;
            break;
        case kTray: s = peeking ? L"Hide the Windows taskbar" : L"Hidden tray icons"; break;
        case kQuick: s = L"Quick settings"; break;
        case kBattery: s = batteryLabel() + (charging ? L", plugged in" : L", on battery"); break;
        case kClock: s = formatTime("dddd d MMMM yyyy", true); break;
        case kMusic: s = song.title + (song.artist.empty() ? L"" : L" \u2013 " + song.artist); break;
        case kWave: break;
        case kPrev: s = L"Previous"; break;
        case kPlay: s = song.playing ? L"Pause" : L"Play"; break;
        case kNext: s = L"Next"; break;
        case kCpu: s = L"Processor " + percentText(usage.cpu); break;
        case kGpu: s = usage.gpu < 0 ? L"Windows gives no reading for the graphics card" : L"Graphics card " + percentText(usage.gpu); break;
        case kRam: {
            wchar_t b[64];
            swprintf(b, 64, L"Memory %d%%, %.1f of %.1f GB", std::max(0, usage.ram), usage.ramUsed / 1073741824, usage.ramTotal / 1073741824);
            s = b;
            break;
        }
        case kNet: s = L"Download " + speedText(usage.down) + L", upload " + speedText(usage.up); break;
        case kWeather:
            if (cfg.city.empty()) s = L"Click to set your city for the weather";
            else if (weather.city == cfg.city && weather.noSuchPlace) s = L"No place called \"" + wide(cfg.city) + L"\" was found. Click to change it";
            else if (!weatherFresh()) s = L"Waiting for the weather from Open-Meteo.com";
            else s = wide(weather.place) + L": " + weatherText(weather.code) + L", feels like " + degrees(weather.feels) + L". Weather data by Open-Meteo.com";
            break;
        }
        if (s.empty()) return;
        auto size = textSize(s, fText);
        float maxW = 420 * S;
        int w = (int)std::ceil(std::min(size.width, maxW) + 24 * S), h = (int)std::ceil(size.height + 14 * S);
        if (!tip.hwnd)
            tip.hwnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT,
                                       L"FloatBar.Tip", L"", WS_POPUP, 0, 0, w, h, bar.hwnd, nullptr, nullptr, nullptr);
        if (!tip.hwnd || !tip.resize(w, h)) return;
        int cx = bar.x + (int)((hovered->r.left + hovered->r.right) / 2);
        tip.x = std::max((int)monitor.left + 4, std::min(cx - w / 2, (int)monitor.right - w - 4));
        tip.y = cfg.top ? bar.y + (int)(panel.bottom + 8 * S) : bar.y + (int)(panel.top - 8 * S) - h;
        tip.paint({0, 0, w, h}, [&] {
            auto r = shrink({0, 0, (float)w, (float)h}, 0.5f * S);
            auto rr = rounded(r, std::min(cfg.radius, 9.f) * S);
            gRT->FillRoundedRectangle(rr, brush(cfg.bg, 0.97f));
            gRT->DrawRoundedRectangle(rr, brush(cfg.border), S);
            drawText(s, fText, {12 * S, 0, w - 11 * S, (float)h}, brush(cfg.text));
        });
        SetWindowPos(tip.hwnd, HWND_TOPMOST, tip.x, tip.y, w, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        tipVisible = true;
    }
    void openTray(const Item& i) {
        bool open = trayPopup() != nullptr;
        if (trayWasOpen && !open) return; // the click itself has already closed it
        if (trayHelper && !open) return;  // still opening
        AllowSetForegroundWindow(ASFW_ANY);
        std::wstring a = L"--tray";
        for (int v : {bar.x + (int)i.r.left, bar.y + (int)panel.top, bar.x + (int)i.r.right, bar.y + (int)panel.bottom, (int)winBarHidden})
            a += L" " + std::to_wstring(v);
        HANDLE helper = spawn(exePath(), a);
        if (!trayHelper) trayHelper = helper;
        else if (helper) CloseHandle(helper); // the first one is waiting for the popup to close, which this one does
    }
    void openStart(const Item& i) {
        int l = bar.x + (int)i.r.left, t = bar.y + (int)panel.top, r = bar.x + (int)i.r.right, b = bar.y + (int)panel.bottom;
        if (HWND m = FindWindowW(L"FloatMenu.Window", nullptr)) {
            DWORD pid = 0;
            GetWindowThreadProcessId(m, &pid);
            AllowSetForegroundWindow(pid);
            PostMessageW(m, mMenuToggle, MAKEWPARAM((WORD)l, (WORD)t), MAKELPARAM((WORD)r, (WORD)b));
            return;
        }
        if (exists(menuExe())) {
            AllowSetForegroundWindow(ASFW_ANY);
            wstring a = L"--toggle " + std::to_wstring(l) + L" " + std::to_wstring(t) + L" " + std::to_wstring(r) + L" " + std::to_wstring(b);
            if (HANDLE h = spawn(menuExe(), a)) { CloseHandle(h); return; }
        }
        tapKeys({VK_LWIN}); // no FloatMenu: open the Windows start menu
    }
    void clickTask(Item& i) {
        i.flashing = false;
        if (!i.hwnd) { launchItem(i); return; }
        if (i.hwnd == GetForegroundWindow() && !IsIconic(i.hwnd)) { ShowWindowAsync(i.hwnd, SW_MINIMIZE); return; }
        if (IsIconic(i.hwnd)) ShowWindowAsync(i.hwnd, SW_RESTORE);
        SetForegroundWindow(i.hwnd);
    }
    void click(Item& i) {
        switch (i.kind) {
        case kStart: openStart(i); break;
        case kTask: clickTask(i); refreshSoon(150); break;
        case kTray:
            if (peeking) { peeking = false; applyWindowsTaskbar(); replaceAll(); }
            else openTray(i);
            break;
        case kQuick: case kBattery: tapKeys({VK_LWIN, 'A'}); break;
        case kMusic: if (!showPlayer()) liveMedia(mediaPlayPause); break;
        case kWave: break;
        case kPlay: liveMedia(mediaPlayPause); break;
        case kNext: liveMedia(mediaNext); break;
        case kPrev: liveMedia(mediaPrev); break;
        case kCpu: case kRam: case kGpu: openThing(L"taskmgr.exe"); break;
        case kNet: openThing(L"ms-settings:network-status"); break;
        case kWeather:
            if (cfg.city.empty() || weather.noSuchPlace) askCity();
            else openThing(L"https://open-meteo.com/");
            break;
        case kClock: tapKeys({VK_LWIN, 'N'}); break;
        }
    }
    void contextMenu(std::shared_ptr<Item> i, POINT pt) {
        hideTip();
        HMENU m = CreatePopupMenu();
        wstring pinText;
        if (i && i->kind == kTask) {
            if (i->hwnd) {
                AppendMenuW(m, 0, IsIconic(i->hwnd) ? cRestore : cMinimise, IsIconic(i->hwnd) ? L"Restore" : L"Minimise");
                if (!isFrameHost(i->exe)) AppendMenuW(m, 0, cNew, L"New window");
                pinText = i->pin.empty() ? pinTextFor(*i) : L"";
            } else AppendMenuW(m, 0, cNew, L"Open");
            AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
            if (!i->pin.empty()) AppendMenuW(m, 0, cUnpin, L"Unpin from taskbar");
            else if (!pinText.empty()) AppendMenuW(m, 0, cPin, L"Pin to taskbar");
            if (i->hwnd) AppendMenuW(m, 0, cClose, L"Close window");
        } else {
            AppendMenuW(m, 0, cSettings, L"Edit settings");
            AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(m, 0, cStartImage, L"Choose start button picture or GIF...");
            if (!cfg.startImage.empty()) AppendMenuW(m, 0, cStartReset, L"Use the built-in start icon");
            AppendMenuW(m, 0, cBarImage, L"Choose background picture...");
            if (!cfg.image.empty()) AppendMenuW(m, 0, cBarReset, L"Remove background picture");
            HMENU show = CreatePopupMenu();
            for (UINT k = 0; k < ARRAYSIZE(kSwitches); k++)
                AppendMenuW(show, cfg.*kSwitches[k].on ? MF_CHECKED : 0, cShow + k, kSwitches[k].name);
            AppendMenuW(m, MF_POPUP, (UINT_PTR)show, L"Show");
            AppendMenuW(m, 0, cCity, L"Weather city...");
            AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(m, startsAtSignIn() ? MF_CHECKED : 0, cSignIn, L"Start at sign-in");
            if (cfg.hideWindows) AppendMenuW(m, peeking ? MF_CHECKED : 0, cWinBar, L"Show the Windows taskbar");
            AppendMenuW(m, 0, cMeasure, L"Measure CPU and RAM...");
            AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(m, 0, cQuit, L"Quit and restore the Windows taskbar");
        }
        SetForegroundWindow(bar.hwnd); // without this the menu would not close when clicking elsewhere
        int c = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON | (cfg.top ? TPM_TOPALIGN : TPM_BOTTOMALIGN), pt.x, pt.y, 0, bar.hwnd, nullptr);
        DestroyMenu(m);
        switch (c) {
        case cSettings: ShellExecuteW(nullptr, L"open", L"notepad.exe", (L"\"" + settingsFile() + L"\"").c_str(), homeDir().c_str(), SW_SHOWNORMAL); break;
        case cStartImage: askPicture(L"start"); break;
        case cStartReset: changeSetting("start", "image", L""); break;
        case cBarImage: askPicture(L"background"); break;
        case cBarReset: changeSetting("bar", "image", L""); break;
        case cSignIn: setStartsAtSignIn(!startsAtSignIn()); break;
        case cWinBar: peeking = !peeking; applyWindowsTaskbar(); replaceAll(); break;
        case cMeasure: AllowSetForegroundWindow(ASFW_ANY); if (HANDLE p = spawn(exePath(), L"--measure")) CloseHandle(p); break;
        case cQuit: PostMessageW(mainWindow, WM_CLOSE, 0, 0); break;
        case cMinimise: ShowWindowAsync(i->hwnd, SW_MINIMIZE); break;
        case cRestore: ShowWindowAsync(i->hwnd, SW_RESTORE); SetForegroundWindow(i->hwnd); break;
        case cClose: PostMessageW(i->hwnd, WM_CLOSE, 0, 0); break;
        case cNew: launchItem(*i); break;
        case cPin: addPin(pinText); break;
        case cUnpin: removePin(i->pin); break;
        case cCity: askCity(); break;
        }
        if (c >= cShow && c < cShow + (int)ARRAYSIZE(kSwitches)) {
            auto& k = kSwitches[c - cShow];
            changeSetting(k.section, k.key, cfg.*k.on ? L"false" : L"true");
        }
    }
    void checkFullscreen() {
        TopWindow t = {monitorHandle, nullptr};
        EnumWindows(findTop, (LPARAM)&t);
        bool f = t.found && coversMonitor(t.found, monitor);
        if (f == fullscreen) return;
        fullscreen = f;
        hideTip();
        if (f) ShowWindow(bar.hwnd, SW_HIDE);
        else { repaint(); SetWindowPos(bar.hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW); }
        updateGif();
    }
    // Moves this bar to a monitor, or picks up that monitor's new position, size and scaling.
    void attach(HMONITOR m, const RECT& r) {
        bool moved = m != monitorHandle || !EqualRect(&r, &monitor);
        monitorHandle = m;
        monitor = r;
        if (moved) SetWindowPos(bar.hwnd, nullptr, r.left, r.top, 1, 1, SWP_NOACTIVATE | SWP_NOZORDER);
        changeScale(GetDpiForWindow(bar.hwnd));
    }
    void changeScale(UINT dpi) {
        if (dpi / 96.f == S && fText) return;
        S = dpi / 96.f;
        loadFonts();
        loadPictures();
        for (auto& i : items) if (i->kind == kTask) { i->icon = {}; loadIcon(*i); }
    }
    void rebuild(bool pictures) {
        if (pictures) { loadFonts(); loadPictures(); backgroundKey.clear(); }
        rebuildFixedItems();
        refreshTasks();
        relayout();
        updateGif(true);
    }
    std::shared_ptr<Item> itemAt(int x) { // only x matters: the gap above and below counts too
        for (auto& i : items) if (x >= i->r.left && x < i->r.right) return i;
        if (!items.empty() && x < items.front()->r.left) return items.front();
        if (!items.empty() && x >= items.back()->r.right) return items.back();
        return nullptr;
    }
    void setHovered(std::shared_ptr<Item> i) {
        if (i == hovered) return;
        hovered = i;
        hideTip();
        if (i) SetTimer(bar.hwnd, tTip, 450, nullptr);
        startAnimating();
        updateGif();
    }
};

// ---------------------------------------------------------------- reacting to Windows

static void replaceAll() { for (auto& b : bars) { b->slotStale = true; b->relayout(); } } // after the Windows taskbar came or went
static void relayoutAll() { for (auto& b : bars) b->relayout(); }
static void refreshAll() {
    for (auto& b : bars) if (b->dragged) { refreshWaiting = true; return; } // not under the user's hand; done on release
    windowOrder.erase(std::remove_if(windowOrder.begin(), windowOrder.end(), [](HWND h) { return !IsWindow(h); }), windowOrder.end());
    for (auto& b : bars) {
        int change = b->refreshTasks();
        if (change == 2) b->relayout();
        else if (change) b->repaint();
    }
    titlesDirty = false;
}
// Reads only what is on the bar, and nothing at all while nobody can see it.
static void updateLive() {
    LiveWant w;
    w.cpu = cfg.cpu; w.ram = cfg.ram; w.gpu = cfg.gpu; w.net = cfg.network;
    w.track = cfg.nowPlaying;
    w.art = cfg.nowPlaying && cfg.albumArt;
    w.wave = cfg.visualiser && !batterySaver;
    w.statsMs = (int)(cfg.statsSeconds * 1000);
    w.waveFps = (int)cfg.visualiserFps;
    w.paused = displayOff || locked;
    bool covered = !bars.empty();
    for (auto& b : bars) if (!b->fullscreen) covered = false;
    if (covered) w.paused = true;
    liveWant(w);
}
static void onLive(WPARAM what) {
    if (what == newsStats) {
        Stats before = usage;
        usage = liveStats();
        traffic.push_back({(float)usage.down, (float)usage.up});
        if (traffic.size() > kTraffic) traffic.erase(traffic.begin());
        bool meters = usage.cpu != before.cpu || usage.ram != before.ram || usage.gpu != before.gpu;
        bool moved = false; // a flat line at zero does not need drawing again
        for (auto& t : traffic) if (t.first >= 512 || t.second >= 512) moved = true;
        if (before.down >= 512 || before.up >= 512) moved = true;
        for (auto& b : bars) {
            if (meters && moved) b->repaintKinds(kCpu, kNet);
            else if (meters) b->repaintKinds(kCpu, kGpu);
            else if (moved) b->repaintKinds(kNet, kNet);
        }
    } else if (what == newsTrack) {
        song = liveTrack();
        relayoutAll();
    } else if (what == newsWave) {
        liveWave(levels);
        for (auto& b : bars) b->showWave();
    }
}
// Starts the small process that reads the weather when the last reading is old, and sets the time to look again.
static void checkWeather(bool retryNow) {
    KillTimer(mainWindow, tWeather);
    if (!cfg.weather || cfg.city.empty()) return;
    long long age = (long long)time(nullptr) - weather.time, keep = (long long)(cfg.weatherMinutes * 60);
    bool same = weather.city == cfg.city && (weather.noSuchPlace || weather.units == (cfg.fahrenheit ? "F" : "C"));
    if (same && age >= 0 && age < keep) {
        weatherRetry = 0;
        SetTimer(mainWindow, tWeather, (UINT)(keep - age + 5) * 1000, nullptr);
        return;
    }
    if (retryNow) weatherRetry = 0;
    if (!displayOff && !locked) if (HANDLE p = spawn(exePath(), L"--weather")) CloseHandle(p);
    // No answer yet, perhaps because there is no internet: wait longer each time, up to half an hour.
    weatherRetry = std::min(30u, std::max(1u, weatherRetry * 2));
    SetTimer(mainWindow, tWeather, weatherRetry * 60000, nullptr);
}
static void loadWeather() {
    Weather w = readWeather();
    if (w.time == weather.time && w.city == weather.city && w.noSuchPlace == weather.noSuchPlace) return;
    weather = w;
    relayoutAll();
    checkWeather(false);
}
static void checkFullscreenAll() { for (auto& b : bars) b->checkFullscreen(); updateLive(); }
static void updateGifs() { for (auto& b : bars) b->updateGif(); updateLive(); }
static void rebuildAll(bool pictures) {
    for (auto& b : bars) b->rebuild(pictures);
    titlesDirty = false;
}
static void setMenuOpenOn(HMONITOR where) {
    for (auto& b : bars) {
        bool on = where && b->monitorHandle == where;
        b->hideTip();
        if (on == b->menuOpen) continue;
        b->menuOpen = on;
        for (auto& i : b->items) if (i->kind == kStart) b->repaintItem(*i);
    }
}
// The drawing target was lost: everything made with it has to be made again.
static void graphicsLost() {
    static ULONGLONG last;
    ULONGLONG now = GetTickCount64();
    if (last && now - last < 2000) return; // do not spin if it keeps failing
    last = now;
    gRT = {};
    for (auto& b : bars) {
        b->background = b->panelPicture = b->cover = b->glow = {};
        b->startFrames.clear();
        for (auto& i : b->items) if (i->kind == kTask) { i->icon = {}; b->loadIcon(*i); }
    }
    rebuildAll(true);
}

static BOOL CALLBACK addMonitor(HMONITOR m, HDC, LPRECT, LPARAM l) {
    MONITORINFO mi = {sizeof mi};
    if (GetMonitorInfoW(m, &mi)) {
        auto& v = *(std::vector<std::pair<HMONITOR, RECT>>*)l;
        if (mi.dwFlags & MONITORINFOF_PRIMARY) v.insert(v.begin(), {m, mi.rcMonitor});
        else if (!cfg.mainMonitorOnly) v.push_back({m, mi.rcMonitor});
    }
    return TRUE;
}
// Makes the bars match the connected monitors: adds, moves or removes bars as needed.
static bool syncMonitors() {
    std::vector<std::pair<HMONITOR, RECT>> found;
    EnumDisplayMonitors(nullptr, nullptr, addMonitor, (LPARAM)&found);
    if (found.empty()) return !bars.empty(); // can happen for a moment while monitors change
    while (bars.size() > found.size()) bars.pop_back();
    for (size_t i = 0; i < found.size(); i++) {
        bool isNew = i == bars.size();
        if (isNew) {
            auto b = std::make_unique<MonitorBar>();
            RECT r = found[i].second;
            b->bar.hwnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"FloatBar.Window",
                                          L"FloatBar", WS_POPUP, r.left, r.top, 1, 1, nullptr, nullptr, nullptr, nullptr);
            if (!b->bar.hwnd) return !bars.empty();
            SetWindowLongPtrW(b->bar.hwnd, GWLP_USERDATA, (LONG_PTR)b.get());
            if (bars.empty()) mainWindow = b->bar.hwnd;
            bars.push_back(std::move(b));
        }
        bars[i]->attach(found[i].first, found[i].second);
        bars[i]->rebuild(false);
        if (isNew) ShowWindow(bars[i]->bar.hwnd, SW_SHOWNOACTIVATE);
    }
    SetTimer(mainWindow, tFullscreen, 300, nullptr);
    return true;
}

static void updateClock(bool force) {
    wstring c = formatTime(cfg.clock, false), d = formatTime(cfg.date, true);
    if (force || c != clockText || d != dateText) {
        bool sameWidth = c.size() == clockText.size() && d == dateText;
        clockText = c;
        dateText = d;
        if (!force) {
            if (!sameWidth) relayoutAll();
            else for (auto& b : bars) for (auto& i : b->items) if (i->kind == kClock) b->repaintItem(*i);
        }
    }
    SYSTEMTIME t;
    GetLocalTime(&t);
    bool seconds = cfg.clock.find('s') != std::string::npos;
    UINT wait = seconds ? 1000 - t.wMilliseconds : (60 - t.wSecond) * 1000 - t.wMilliseconds;
    SetTimer(mainWindow, tClock, wait + 15, nullptr);
}
static void setActive(HWND h) {
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid == GetCurrentProcessId()) return; // our own right-click menu
    for (HWND o = h; o; o = GetWindow(o, GW_OWNER)) h = o; // a dialog lights up its main window
    activeWindow = h;
    // A window that was not ready to be listed when it was created is picked up once it is used.
    bool listed = false;
    for (auto& b : bars) for (auto& i : b->items) if (i->hwnd == h) listed = true;
    if (!listed && h && belongsOnBar(h)) refreshSoon();
    for (auto& b : bars) {
        for (auto& i : b->items) if (i->hwnd && i->hwnd == h) i->flashing = false;
        b->startAnimating();
    }
    SetTimer(mainWindow, tFullscreen, 120, nullptr); // once, after the new window has settled
}
static void CALLBACK onWinEvent(HWINEVENTHOOK, DWORD event, HWND h, LONG obj, LONG child, DWORD, DWORD) {
    if (obj != OBJID_WINDOW || child || !h) return;
    if (event == EVENT_SYSTEM_FOREGROUND) setActive(h);
    else if (event == EVENT_OBJECT_SHOW) { if (winBarHidden && !trayHelper && isWindowsTaskbar(h)) ShowWindowAsync(h, SW_HIDE); }
    else if (event == EVENT_SYSTEM_MOVESIZEEND) { if (cfg.ownWindowsOnly) refreshSoon(); }
    else if (GetAncestor(h, GA_ROOT) == h) refreshSoon();
}
static void watchExplorer() {
    if (trayHook) UnhookWinEvent(trayHook);
    trayHook = nullptr;
    DWORD pid = 0;
    if (HWND t = FindWindowW(L"Shell_TrayWnd", nullptr)) GetWindowThreadProcessId(t, &pid);
    // Windows shows its taskbar again at times, for example with the Windows key. Only Explorer is watched for that.
    if (pid) trayHook = SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_SHOW, nullptr, onWinEvent, pid, 0, WINEVENT_OUTOFCONTEXT);
}
static void loadSettings(bool first) {
    std::string text;
    if (!readFile(settingsFile(), text)) {
        if (!exists(settingsFile())) writeFile(settingsFile(), text = kDefaultSettings);
        else if (!first) return; // the editor still has it locked: another change notice follows
    }
    if (first) {
        // Brings an older settings file up to date, and takes over a city left beside the program in city.txt.
        std::string full = addMissingSections(text, kDefaultSettings), city;
        wstring note = exePath();
        note = note.substr(0, note.size() - baseName(note).size()) + L"city.txt";
        if (!text.empty() && makeConfig(parseIni(full)).city.empty() && readFile(note, city) && !trim(city).empty() && city.size() < 100) {
            full = setIniValue(full, "weather", "city", trim(city));
            if (writeFile(settingsFile(), full)) { text = full; DeleteFileW(note.c_str()); }
        } else if (!text.empty() && full != text && writeFile(settingsFile(), full)) text = full;
    }
    Config old = cfg, next = makeConfig(parseIni(text));
    wstring stamp = fileStamp(resolveSettingPath(next.startImage)) + L"|" + fileStamp(resolveSettingPath(next.image));
    if (!first && text == settingsText && stamp == pictureStamp) return;
    settingsText = text;
    pictureStamp = stamp;
    cfg = next;
    if (first || old.pinned != cfg.pinned) loadPins();
    if (first) return;
    if (old.iconSize != cfg.iconSize)
        for (auto& b : bars) for (auto& i : b->items) if (i->kind == kTask) { i->icon = {}; b->loadIcon(*i); }
    updateClock(true);
    if (!cfg.hideWindows) peeking = false;
    applyWindowsTaskbar();
    if (old.mainMonitorOnly != cfg.mainMonitorOnly) syncMonitors();
    rebuildAll(true);
    updateLive();
    if (old.city != cfg.city || old.weather != cfg.weather || old.fahrenheit != cfg.fahrenheit || old.weatherMinutes != cfg.weatherMinutes)
        checkWeather(true);
}

static LRESULT CALLBACK wndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    auto b = (MonitorBar*)GetWindowLongPtrW(h, GWLP_USERDATA);
    if (!b) return DefWindowProcW(h, m, w, l);
    if (m == mShellHook && m) {
        switch (w & 0x7FFF) {
        case HSHELL_WINDOWCREATED: case HSHELL_WINDOWDESTROYED: case HSHELL_WINDOWREPLACED: refreshSoon(); break;
        case HSHELL_WINDOWACTIVATED: if (l) setActive((HWND)l); break;
        case HSHELL_REDRAW: // title or icon change; some programs do this many times a second
            if (w & 0x8000) {
                for (auto& o : bars) for (auto& i : o->items)
                    if (l && i->hwnd == (HWND)l && (HWND)l != activeWindow && !i->flashing) { i->flashing = true; o->repaintItem(*i); }
            }
            else if (!titlesDirty) { titlesDirty = true; refreshSoon(400); }
            break;
        case HSHELL_MONITORCHANGED: if (cfg.ownWindowsOnly) refreshSoon(); break;
        }
        return 0;
    }
    if (m == mTaskbarCreated && m) { // Explorer has (re)started. Every bar gets this message.
        if (b->appbar) { b->appbar = false; noteReserved(h, false); }
        if (h != mainWindow) { b->relayout(); return 0; }
        watchExplorer();
        applyWindowsTaskbar();
        b->relayout();
        return 0;
    }
    if (m == mMenuState && m) {
        POINT p = {GET_X_LPARAM(l), GET_Y_LPARAM(l)}; // a point on the monitor where the menu is
        setMenuOpenOn(w ? MonitorFromPoint(p, MONITOR_DEFAULTTONEAREST) : nullptr);
        return 0;
    }
    switch (m) {
    case WM_TIMER:
        switch (w) {
        case tClock: updateClock(false); break;
        case tRefresh: KillTimer(h, tRefresh); refreshAll(); setActive(GetForegroundWindow()); break;
        case tAnim: b->stepAnimation(); break;
        case tTip: b->showTip(); break;
        case tReload: KillTimer(h, tReload); loadSettings(false); loadWeather(); break;
        case tWeather: checkWeather(false); break;
        case tFullscreen: KillTimer(h, tFullscreen); checkFullscreenAll(); break;
        case tPins: { // pins changed from a right-click menu
            KillTimer(h, tPins);
            std::string value = joinPins(cfg.pinned), now;
            if (!changeSetting("bar", "pinned", wide(value))) cfg = makeConfig(parseIni(settingsText));
            // When this line is the only difference, there is nothing to reload.
            else if (readFile(settingsFile(), now) && now == setIniValue(settingsText, "bar", "pinned", value)) settingsText = now;
            loadPins();
            refreshAll();
            break;
        }
        case tMonitors: KillTimer(h, tMonitors); syncMonitors(); break;
        case tGif:
            if (b->startFrames.size() > 1) b->showNextFrame();
            break;
        }
        return 0;
    case WM_MOUSEMOVE: {
        TRACKMOUSEEVENT t = {sizeof t, TME_LEAVE, h, 0};
        TrackMouseEvent(&t);
        if (b->pressed && (w & MK_LBUTTON)) b->dragTo(GET_X_LPARAM(l));
        if (!b->dragged) b->setHovered(b->itemAt(GET_X_LPARAM(l)));
        return 0;
    }
    case WM_MOUSELEAVE: if (!b->dragged) b->setHovered(nullptr); return 0;
    case WM_LBUTTONDOWN:
        b->hideTip();
        trayWasOpen = trayPopup() != nullptr;
        b->pressed = b->itemAt(GET_X_LPARAM(l));
        b->pressX = GET_X_LPARAM(l);
        SetCapture(h); // so that a drag goes on when the mouse strays off the bar
        return 0;
    case WM_CAPTURECHANGED: // something else took the mouse: put everything back
        if (b->dragged) b->endDrag(false);
        b->pressed = nullptr;
        return 0;
    case WM_LBUTTONUP: {
        if (b->dragged) { b->endDrag(true); return 0; }
        auto i = b->itemAt(GET_X_LPARAM(l)), p = b->pressed;
        b->pressed = nullptr;
        ReleaseCapture();
        RECT area;
        GetClientRect(h, &area);
        if (i && i == p && PtInRect(&area, {GET_X_LPARAM(l), GET_Y_LPARAM(l)})) b->click(*i);
        return 0;
    }
    case WM_MBUTTONUP: {
        auto i = b->itemAt(GET_X_LPARAM(l));
        if (i && i->kind == kTask) launchItem(*i);
        return 0;
    }
    case WM_RBUTTONUP: {
        POINT p = {GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        auto i = b->itemAt(p.x);
        ClientToScreen(h, &p);
        b->contextMenu(i, p);
        return 0;
    }
    case WM_LIVE: onLive(w); return 0;
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_APPBAR:
        if (w == ABN_POSCHANGED) { // another bar moved. Only follow if that changes where this one goes.
            RECT before = b->slot;
            b->slotStale = true;
            b->reserveSpace(b->bar.h);
            if (!EqualRect(&before, &b->slot)) b->relayout();
        }
        else if (w == ABN_FULLSCREENAPP) SetTimer(mainWindow, tFullscreen, 60, nullptr);
        return 0;
    case WM_DISPLAYCHANGE: // monitors added, removed, moved or resized; wait for it to settle
        SetTimer(mainWindow, tMonitors, 250, nullptr);
        return 0;
    case WM_DPICHANGED: SetTimer(mainWindow, tMonitors, 250, nullptr); return 0;
    case WM_TIMECHANGE: updateClock(false); return 0;
    case WM_SETTINGCHANGE:
        if (l && !lstrcmpW((LPCWSTR)l, L"intl")) updateClock(false);
        return 0;
    case WM_POWERBROADCAST:
        if (w == PBT_POWERSETTINGCHANGE) {
            auto s = (POWERBROADCAST_SETTING*)l;
            if (IsEqualGUID(s->PowerSetting, GUID_CONSOLE_DISPLAY_STATE)) displayOff = s->Data[0] == 0;
        }
        if (readBattery()) rebuildAll(false);
        if (w == PBT_APMRESUMEAUTOMATIC) {
            updateClock(false);
            if (cfg.weather && !cfg.city.empty()) SetTimer(mainWindow, tWeather, 15000, nullptr); // once the network is back
        }
        updateGifs();
        return TRUE;
    case WM_WTSSESSION_CHANGE:
        if (w == WTS_SESSION_LOCK) locked = true;
        if (w == WTS_SESSION_UNLOCK) { locked = false; updateClock(false); }
        updateGifs();
        return 0;
    case WM_ENDSESSION: // signing out: leave the user's own taskbar setting behind
        if (w && winBarHidden) { winBarHidden = false; restoreWindowsTaskbar(); }
        return 0;
    case WM_COPYDATA: {
        auto c = (const COPYDATASTRUCT*)l;
        return c && c->dwData == mPin && mPin ? pinRequest(c) : 0;
    }
    case WM_CLOSE: // on any bar: end them all
        if (h != mainWindow) { PostMessageW(mainWindow, WM_CLOSE, 0, 0); return 0; }
        DestroyWindow(h);
        return 0;
    case WM_DESTROY: {
        quitMenu(0);
        for (auto& o : bars) o->unreserve();
        if (winBarHidden) { winBarHidden = false; restoreWindowsTaskbar(); }
        PostQuitMessage(0);
        return 0;
    }
    }
    return DefWindowProcW(h, m, w, l);
}

// ---------------------------------------------------------------- start-up

static void darkMenus() { // undocumented but long-standing; without it the right-click menu is white
    HMODULE ux = LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    typedef int(WINAPI * SetMode)(int);
    auto f = ux ? (SetMode)(void*)GetProcAddress(ux, MAKEINTRESOURCEA(135)) : nullptr;
    if (f) f(2);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, LPWSTR, int) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    wstring cmd = argc > 1 ? argv[1] : L"", arg = argc > 2 ? argv[2] : L"", file = argc > 3 ? argv[3] : L"";
    std::vector<wstring> args(argv, argv + argc);
    LocalFree(argv);
    // Windows will not delete a folder that is any program's current folder, and apps started from the bar inherit ours.
    // Without this, an app opened from the bar would keep the FloatBar folder locked long after FloatBar has quit.
    SetCurrentDirectoryW(homeDir().c_str());
    if (cmd == L"--guard") return runGuard((DWORD)wcstoul(arg.c_str(), nullptr, 10));
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (cmd == L"--quit" || cmd == L"--restore") {
        if (HWND b = FindWindowW(L"FloatBar.Window", nullptr)) {
            DWORD pid = 0;
            GetWindowThreadProcessId(b, &pid);
            HANDLE p = OpenProcess(SYNCHRONIZE | PROCESS_TERMINATE, FALSE, pid);
            PostMessageW(b, WM_CLOSE, 0, 0);
            if (p && WaitForSingleObject(p, 3000) == WAIT_TIMEOUT) TerminateProcess(p, 3);
            if (p) CloseHandle(p);
        }
        quitMenu(3000);
        restoreWindowsTaskbar();
        return 0;
    }
    if (cmd == L"--pick") return runPicker(arg, file);
    if (cmd == L"--tray" && args.size() >= 7) {
        auto n = [&](int k) { return (LONG)_wtoi(args[k].c_str()); };
        return runTray({n(2), n(3), n(4), n(5)}, n(6) != 0);
    }
    if (cmd == L"--weather") return runWeather();
    if (cmd == L"--city") return runCityDialog();
    if (cmd == L"--measure") return runMeasure(_wtoi(arg.c_str()));

    CreateMutexW(nullptr, FALSE, L"Local\\FloatBar.Instance");
    if (GetLastError() == ERROR_ALREADY_EXISTS) return 0;
    refreshSignIn();
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (!initGraphics() || !initTarget()) {
        MessageBoxW(nullptr, L"FloatBar could not start Direct2D.", L"FloatBar", MB_ICONERROR);
        return 1;
    }
    darkMenus();
    mTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    mPin = RegisterWindowMessageW(L"FloatBar.Pin");
    mMenuToggle = RegisterWindowMessageW(L"FloatMenu.Toggle");
    mMenuState = RegisterWindowMessageW(L"FloatBar.MenuState");
    UINT shellHook = RegisterWindowMessageW(L"SHELLHOOK");

    WNDCLASSEXW wc = {sizeof wc};
    wc.lpfnWndProc = wndProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"FloatBar.Window";
    RegisterClassExW(&wc);
    wc.lpfnWndProc = DefWindowProcW;
    wc.lpszClassName = L"FloatBar.Tip";
    RegisterClassExW(&wc);
    HANDLE watch = FindFirstChangeNotificationW(settingsDir().c_str(), FALSE,
                                                FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_FILE_NAME);
    loadSettings(true);
    openReserved();
    // The guard comes first: the Windows taskbar is never hidden unless something is ready to bring it back.
    HANDLE guard = spawn(exePath(), L"--guard " + std::to_wstring(GetCurrentProcessId()));
    if (guard) CloseHandle(guard); else cfg.hideWindows = false;

    readBattery();
    weather = readWeather();
    if (!syncMonitors()) return 1;
    updateClock(true);
    relayoutAll(); // now that the clock has a width
    watchExplorer();
    applyWindowsTaskbar();
    relayoutAll();

    mShellHook = shellHook;
    RegisterShellHookWindow(mainWindow);
    SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, onWinEvent, 0, 0, WINEVENT_OUTOFCONTEXT);
    SetWinEventHook(EVENT_SYSTEM_MINIMIZESTART, EVENT_SYSTEM_MINIMIZEEND, nullptr, onWinEvent, 0, 0, WINEVENT_OUTOFCONTEXT);
    SetWinEventHook(EVENT_SYSTEM_MOVESIZEEND, EVENT_SYSTEM_MOVESIZEEND, nullptr, onWinEvent, 0, 0, WINEVENT_OUTOFCONTEXT);
    SetWinEventHook(EVENT_OBJECT_CLOAKED, EVENT_OBJECT_UNCLOAKED, nullptr, onWinEvent, 0, 0, WINEVENT_OUTOFCONTEXT);
    RegisterPowerSettingNotification(mainWindow, &GUID_CONSOLE_DISPLAY_STATE, DEVICE_NOTIFY_WINDOW_HANDLE);
    RegisterPowerSettingNotification(mainWindow, &GUID_BATTERY_PERCENTAGE_REMAINING, DEVICE_NOTIFY_WINDOW_HANDLE);
    RegisterPowerSettingNotification(mainWindow, &kPowerSaving, DEVICE_NOTIFY_WINDOW_HANDLE);
    WTSRegisterSessionNotification(mainWindow, NOTIFY_FOR_THIS_SESSION);
    setActive(GetForegroundWindow());
    liveStart(mainWindow, WM_LIVE);
    updateGifs();
    checkWeather(true);
    if (exists(menuExe()) && !FindWindowW(L"FloatMenu.Window", nullptr))
        if (HANDLE p = spawn(menuExe(), L"--background")) CloseHandle(p);

    bool watching = watch != INVALID_HANDLE_VALUE;
    for (;;) {
        HANDLE waits[2];
        DWORD n = 0;
        if (watching) waits[n++] = watch;
        if (trayHelper) waits[n++] = trayHelper;
        DWORD r = MsgWaitForMultipleObjects(n, waits, FALSE, INFINITE, QS_ALLINPUT);
        if (r < WAIT_OBJECT_0 + n && waits[r] == watch) {
            FindNextChangeNotification(watch);
            SetTimer(mainWindow, tReload, 150, nullptr); // editors save in several steps
            continue;
        }
        if (r < WAIT_OBJECT_0 + n) { // the tray popup was opened, or could not be
            DWORD failed = 1;
            GetExitCodeProcess(trayHelper, &failed);
            CloseHandle(trayHelper);
            trayHelper = nullptr;
            if (winBarHidden) showWindowsTaskbars(false);
            if (failed) ghostWindowsTaskbar(false); // in case it was stopped half-way
            if (failed && cfg.hideWindows) { // show the whole Windows taskbar instead
                peeking = true;
                applyWindowsTaskbar();
                replaceAll();
            }
            continue;
        }
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                bars.clear();
                if (!liveStop()) TerminateProcess(GetCurrentProcess(), (UINT)msg.wParam); // a player is not answering
                return (int)msg.wParam;
            }
            DispatchMessageW(&msg);
        }
    }
}
