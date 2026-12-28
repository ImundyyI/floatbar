// Small helpers shared by the parts of FloatBar: COM pointers, text, files and settings.ini.
#pragma once
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shlobj.h>
#include <knownfolders.h>
#include <string>
#include <utility>
#include "settings.h"

using std::wstring;

template <class T> struct Com {
    T* p = nullptr;
    Com() = default;
    Com(const Com& o) : p(o.p) { if (p) p->AddRef(); }
    Com(Com&& o) noexcept : p(o.p) { o.p = nullptr; }
    Com& operator=(Com o) { std::swap(p, o.p); return *this; }
    ~Com() { if (p) p->Release(); }
    T* operator->() const { return p; }
    operator T*() const { return p; }
    T** put() { if (p) p->Release(); p = nullptr; return &p; }
};

inline wstring wide(const std::string& s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    wstring w(n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
    return w;
}
inline std::string utf8(const wstring& w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), &s[0], n, nullptr, nullptr);
    return s;
}
inline wstring lowerW(wstring s) { if (!s.empty()) CharLowerBuffW(&s[0], (DWORD)s.size()); return s; }
inline wstring baseName(const wstring& p) {
    size_t i = p.find_last_of(L"\\/");
    return i == wstring::npos ? p : p.substr(i + 1);
}
inline bool exists(const wstring& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }

inline wstring exePath() {
    wchar_t b[MAX_PATH * 4];
    DWORD n = GetModuleFileNameW(nullptr, b, ARRAYSIZE(b));
    return wstring(b, n);
}
inline wstring homeDir() {
    wchar_t b[MAX_PATH * 4];
    DWORD n = GetEnvironmentVariableW(L"USERPROFILE", b, ARRAYSIZE(b));
    return n && n < ARRAYSIZE(b) ? wstring(b, n) : L"C:\\";
}
inline wstring settingsDir() {
    static wstring dir;
    if (dir.empty()) {
        PWSTR p = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &p))) dir = p;
        CoTaskMemFree(p);
        dir += L"\\FloatBar";
        CreateDirectoryW(dir.c_str(), nullptr);
    }
    return dir;
}
inline wstring settingsFile() { return settingsDir() + L"\\settings.ini"; }

inline bool readFile(const wstring& path, std::string& out) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD size = GetFileSize(h, nullptr), got = 0;
    bool ok = size < (1u << 20);
    if (ok) {
        out.assign(size, 0);
        ok = size == 0 || (ReadFile(h, &out[0], size, &got, nullptr) && got == size);
    }
    CloseHandle(h);
    return ok;
}
// Writes to a temporary file first, so a crash cannot leave half a settings file.
inline bool writeFile(const wstring& path, const std::string& data) {
    wstring tmp = path + L".tmp";
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD n = 0;
    bool ok = WriteFile(h, data.data(), (DWORD)data.size(), &n, nullptr) && n == data.size();
    CloseHandle(h);
    return ok && MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING);
}
inline bool changeSetting(const char* section, const char* key, const wstring& value) {
    std::string text;
    if (!readFile(settingsFile(), text)) {
        if (exists(settingsFile())) return false; // it is there but unreadable: do not replace it
        text = kDefaultSettings;
    }
    return writeFile(settingsFile(), setIniValue(text, section, key, utf8(value)));
}
inline wstring resolveSettingPath(const std::string& v) {
    if (v.empty()) return L"";
    wchar_t b[2048];
    DWORD n = ExpandEnvironmentStringsW(wide(v).c_str(), b, ARRAYSIZE(b));
    wstring p = n && n <= ARRAYSIZE(b) ? b : wide(v);
    bool absolute = p.size() > 1 && (p[1] == L':' || (p[0] == L'\\' && p[1] == L'\\'));
    return absolute ? p : settingsDir() + L"\\" + p;
}

// A function from a Windows library that is loaded only when it is first needed.
template <class F> F libraryFunction(const wchar_t* dll, const char* name) {
    HMODULE m = LoadLibraryExW(dll, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    return m ? (F)(void*)GetProcAddress(m, name) : nullptr;
}
