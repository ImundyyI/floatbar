// The weather, read from Open-Meteo (open-meteo.com, free, no account). It runs as its own short-lived process, so the
// bar never waits for the internet and does not keep the networking libraries in memory.
#include "common.h"
#include "live.h"
#include <cmath>
#include <ctime>
#include <winhttp.h>

static wstring weatherFile() { return settingsDir() + L"\\weather.txt"; }

static bool fetch(const wstring& host, const wstring& path, std::string& out) {
#define FROM_WINHTTP(f) static auto f = libraryFunction<decltype(&::f)>(L"winhttp.dll", #f); if (!f) return false;
    FROM_WINHTTP(WinHttpOpen) FROM_WINHTTP(WinHttpConnect) FROM_WINHTTP(WinHttpOpenRequest) FROM_WINHTTP(WinHttpSendRequest)
    FROM_WINHTTP(WinHttpReceiveResponse) FROM_WINHTTP(WinHttpQueryHeaders) FROM_WINHTTP(WinHttpReadData)
    FROM_WINHTTP(WinHttpSetTimeouts)
#undef FROM_WINHTTP
    wstring server = host;
    INTERNET_PORT port = INTERNET_DEFAULT_HTTPS_PORT;
    DWORD secure = WINHTTP_FLAG_SECURE;
#ifdef FLOATBAR_WEATHER_TEST // test builds only: a stand-in server on this computer
    server = L"127.0.0.1"; port = 8765; secure = 0;
#endif
    // The process ends right after, which closes these.
    HINTERNET s = WinHttpOpen(L"FloatBar", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0);
    if (!s) s = WinHttpOpen(L"FloatBar", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, nullptr, nullptr, 0);
    if (!s) return false;
    WinHttpSetTimeouts(s, 8000, 8000, 8000, 8000);
    HINTERNET c = WinHttpConnect(s, server.c_str(), port, 0);
    HINTERNET r = c ? WinHttpOpenRequest(c, L"GET", path.c_str(), nullptr, nullptr, nullptr, secure) : nullptr;
    if (!r || !WinHttpSendRequest(r, nullptr, 0, nullptr, 0, 0, 0) || !WinHttpReceiveResponse(r, nullptr)) return false;
    DWORD status = 0, n = sizeof status;
    WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &n, nullptr);
    if (status != 200) return false;
    char part[4096];
    while (WinHttpReadData(r, part, sizeof part, &n) && n && out.size() < (1u << 20)) out.append(part, n);
    return !out.empty();
}

// Just enough JSON for these two answers: the value after "key": inside one piece of text.
static std::string jsonValue(const std::string& t, const char* key) {
    std::string k = std::string("\"") + key + "\":";
    size_t p = t.find(k);
    if (p == std::string::npos) return "";
    p = t.find_first_not_of(" \t\r\n", p + k.size());
    if (p == std::string::npos) return "";
    if (t[p] != '"') return t.substr(p, t.find_first_of(",}] \r\n", p) - p);
    std::string out;
    for (++p; p < t.size() && t[p] != '"'; p++) {
        if (t[p] != '\\' || p + 1 >= t.size()) { out += t[p]; continue; }
        if (t[++p] == 'u' && p + 4 < t.size()) {
            out += utf8(wstring(1, (wchar_t)strtoul(t.substr(p + 1, 4).c_str(), nullptr, 16)));
            p += 4;
        } else out += t[p];
    }
    return out;
}
static std::string escapeUrl(const std::string& s) {
    static const char hex[] = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : s)
        if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) out += (char)c;
        else { out += '%'; out += hex[c >> 4]; out += hex[c & 15]; }
    return out;
}
static std::string oneLine(std::string s) { for (char& c : s) if (c == '\r' || c == '\n') c = ' '; return s; }

static void saveWeather(const Weather& w) {
    char numbers[256];
    snprintf(numbers, sizeof numbers, "lat = %.4f\r\nlon = %.4f\r\ntemp = %.1f\r\nfeels = %.1f\r\ncode = %d\r\nday = %d\r\ntime = %lld\r\n",
             w.lat, w.lon, w.temp, w.feels, w.code, (int)w.day, w.time);
    writeFile(weatherFile(), "; The last weather reading. FloatBar replaces this file.\r\n[weather]\r\ncity = " + oneLine(w.city) +
              "\r\nplace = " + oneLine(w.place) + "\r\nunits = " + w.units + "\r\nknown = " + (w.known ? "1" : "0") + "\r\nno_such_place = " +
              (w.noSuchPlace ? "1" : "0") + "\r\n" + numbers);
}
Weather readWeather() {
    Weather w;
    std::string text;
    if (!readFile(weatherFile(), text)) return w;
    Ini i = parseIni(text);
    w.city = str(i, "weather.city", "");
    w.place = str(i, "weather.place", "");
    w.units = str(i, "weather.units", "");
    w.known = flag(i, "weather.known", false);
    w.noSuchPlace = flag(i, "weather.no_such_place", false);
    w.day = flag(i, "weather.day", true);
    w.lat = strtod(str(i, "weather.lat", "0").c_str(), nullptr);
    w.lon = strtod(str(i, "weather.lon", "0").c_str(), nullptr);
    w.temp = num(i, "weather.temp", 0, -150, 200);
    w.feels = num(i, "weather.feels", 0, -150, 200);
    w.code = (int)num(i, "weather.code", 0, 0, 99);
    w.time = strtoll(str(i, "weather.time", "0").c_str(), nullptr, 10);
    return w;
}

// "Paris, Texas" looks for a Paris whose region or country is Texas. Without a comma the best known place wins.
static bool findPlace(Weather& w, bool& answered) {
    size_t comma = w.city.find(',');
    std::string name = trim(w.city.substr(0, comma)), rest = comma == std::string::npos ? "" : lower(trim(w.city.substr(comma + 1)));
    std::string t;
    answered = fetch(L"geocoding-api.open-meteo.com", wide("/v1/search?count=10&language=en&format=json&name=" + escapeUrl(name)), t);
    if (!answered) return false;
    std::string best;
    for (size_t p = t.find("{\"id\":"); p != std::string::npos;) {
        size_t next = t.find("{\"id\":", p + 1);
        std::string one = t.substr(p, next - p);
        if (best.empty()) best = one;
        bool match = false;
        for (const char* k : {"admin1", "country", "country_code"}) if (!rest.empty() && lower(jsonValue(one, k)) == rest) match = true;
        if (match) { best = one; break; }
        p = next;
    }
    std::string lat = jsonValue(best, "latitude"), lon = jsonValue(best, "longitude");
    if (lat.empty() || lon.empty()) return false;
    w.lat = strtod(lat.c_str(), nullptr);
    w.lon = strtod(lon.c_str(), nullptr);
    std::string country = jsonValue(best, "country");
    w.place = jsonValue(best, "name") + (country.empty() ? "" : ", " + country);
    return true;
}
int runWeather() {
    std::string text;
    if (!readFile(settingsFile(), text)) return 1;
    Config c = makeConfig(parseIni(text));
    if (c.city.empty()) return 1;
    Weather w = readWeather();
    if (w.city != c.city || w.place.empty()) { // where the city is only has to be asked once
        w = {};
        w.city = c.city;
        bool answered = false;
        if (!findPlace(w, answered)) {
            if (!answered) return 1; // no internet: the bar tries again later
            w.noSuchPlace = true;
            w.time = (long long)time(nullptr);
            saveWeather(w);
            return 1;
        }
    }
    char path[320];
    snprintf(path, sizeof path, "/v1/forecast?latitude=%.4f&longitude=%.4f&current=temperature_2m,apparent_temperature,weather_code,is_day&temperature_unit=%s",
             w.lat, w.lon, c.fahrenheit ? "fahrenheit" : "celsius");
    std::string t;
    if (!fetch(L"api.open-meteo.com", wide(path), t)) return 1;
    size_t now = t.find("\"current\":");
    if (now == std::string::npos) return 1;
    t = t.substr(now + 10);
    std::string temp = jsonValue(t, "temperature_2m"), feels = jsonValue(t, "apparent_temperature"), code = jsonValue(t, "weather_code");
    if (temp.empty() || temp == "null" || code.empty()) return 1;
    w.known = true;
    w.noSuchPlace = false;
    w.units = c.fahrenheit ? "F" : "C";
    w.temp = strtof(temp.c_str(), nullptr);
    w.feels = feels.empty() || feels == "null" ? w.temp : strtof(feels.c_str(), nullptr);
    w.code = atoi(code.c_str());
    w.day = jsonValue(t, "is_day") != "0";
    w.time = (long long)time(nullptr);
    saveWeather(w);
    return 0;
}
const wchar_t* weatherText(int c) { // the World Meteorological Organization's codes
    if (c == 0) return L"clear";
    if (c == 1) return L"mostly clear";
    if (c == 2) return L"partly cloudy";
    if (c == 3) return L"overcast";
    if (c == 45 || c == 48) return L"fog";
    if (c >= 51 && c <= 57) return L"drizzle";
    if (c >= 61 && c <= 67) return L"rain";
    if ((c >= 71 && c <= 77) || c == 85 || c == 86) return L"snow";
    if (c >= 80 && c <= 82) return L"showers";
    if (c >= 95) return L"thunderstorm";
    return L"";
}

// ---------------------------------------------------------------- the box that asks for the city

static INT_PTR CALLBACK cityProc(HWND h, UINT m, WPARAM w, LPARAM) {
    if (m == WM_INITDIALOG) {
        std::string text;
        if (readFile(settingsFile(), text)) SetDlgItemTextW(h, 100, wide(makeConfig(parseIni(text)).city).c_str());
        SendDlgItemMessageW(h, 100, EM_LIMITTEXT, 100, 0);
        SetForegroundWindow(h);
        return TRUE;
    }
    if (m == WM_COMMAND && LOWORD(w) == IDOK) {
        wchar_t b[128] = L"";
        GetDlgItemTextW(h, 100, b, 128);
        changeSetting("weather", "city", wide(trim(utf8(b))));
        if (b[0]) changeSetting("weather", "show", L"true");
        EndDialog(h, 0);
    } else if (m == WM_COMMAND && LOWORD(w) == IDCANCEL) EndDialog(h, 1);
    else if (m == WM_CLOSE) EndDialog(h, 1);
    else return FALSE;
    return TRUE;
}
int runCityDialog() { return (int)DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(200), nullptr, cityProc, 0); }
