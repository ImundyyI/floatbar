// Settings: a small INI reader, the default file, and a one-line in-place edit. No Windows UI in here.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <string>
#include <vector>

using Ini = std::map<std::string, std::string>; // "section.key" (lower case) -> value

inline std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}
inline std::string lower(std::string s) {
    for (char& c : s) if (c >= 'A' && c <= 'Z') c += 32;
    return s;
}

inline Ini parseIni(const std::string& text) {
    Ini out;
    std::string section;
    size_t pos = text.compare(0, 3, "\xEF\xBB\xBF") == 0 ? 3 : 0;
    while (pos < text.size()) {
        size_t nl = text.find('\n', pos);
        if (nl == std::string::npos) nl = text.size();
        std::string line = trim(text.substr(pos, nl - pos));
        pos = nl + 1;
        if (line.empty() || line[0] == ';' || line[0] == '#') continue;
        if (line[0] == '[') {
            size_t e = line.find(']');
            if (e != std::string::npos) section = lower(trim(line.substr(1, e - 1)));
            continue;
        }
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string v = trim(line.substr(eq + 1));
        if (v.size() >= 2 && v.front() == '"' && v.back() == '"') v = v.substr(1, v.size() - 2);
        out[section + "." + lower(trim(line.substr(0, eq)))] = v;
    }
    return out;
}

// Replaces the value of one key and leaves every other byte of the file alone.
inline std::string setIniValue(const std::string& text, const std::string& section, const std::string& key,
                               const std::string& value) {
    std::string cur, newline = text.find("\r\n") != std::string::npos ? "\r\n" : "\n";
    size_t pos = text.compare(0, 3, "\xEF\xBB\xBF") == 0 ? 3 : 0, afterHeader = std::string::npos;
    size_t from = std::string::npos, to = 0; // the last match wins, as it does when reading
    while (pos < text.size()) {
        size_t nl = text.find('\n', pos);
        size_t end = nl == std::string::npos ? text.size() : nl;
        std::string line = trim(text.substr(pos, end - pos));
        size_t next = nl == std::string::npos ? text.size() : nl + 1;
        if (!line.empty() && line[0] == '[') {
            size_t e = line.find(']');
            if (e != std::string::npos) cur = lower(trim(line.substr(1, e - 1)));
            if (cur == section) afterHeader = next;
        } else if (!line.empty() && line[0] != ';' && line[0] != '#' && cur == section) {
            size_t eq = line.find('=');
            if (eq != std::string::npos && lower(trim(line.substr(0, eq))) == key) {
                from = text.find('=', pos) + 1;
                to = end;
                if (to > from && text[to - 1] == '\r') --to;
            }
        }
        pos = next;
    }
    if (from != std::string::npos) return text.substr(0, from) + " " + value + text.substr(to);
    std::string add = key + " = " + value + newline;
    if (afterHeader != std::string::npos) {
        std::string head = text.substr(0, afterHeader);
        if (!head.empty() && head.back() != '\n') head += newline;
        return head + add + text.substr(afterHeader);
    }
    return text + (text.empty() || text.back() == '\n' ? "" : newline) + newline + "[" + section + "]" + newline + add;
}

inline float num(const Ini& i, const char* k, float def, float lo, float hi) {
    auto it = i.find(k);
    if (it == i.end()) return def;
    char* e = nullptr;
    float v = strtof(it->second.c_str(), &e);
    if (e == it->second.c_str() || !(v == v)) return def;
    return std::min(hi, std::max(lo, v));
}
inline bool flag(const Ini& i, const char* k, bool def) {
    auto it = i.find(k);
    if (it == i.end()) return def;
    std::string v = lower(it->second);
    if (v == "true" || v == "yes" || v == "on" || v == "1") return true;
    if (v == "false" || v == "no" || v == "off" || v == "0") return false;
    return def;
}
inline std::string str(const Ini& i, const char* k, const char* def) {
    auto it = i.find(k);
    return it == i.end() ? def : it->second;
}
inline uint32_t color(const Ini& i, const char* k, uint32_t def) {
    std::string v = str(i, k, "");
    if (v.size() != 7 || v[0] != '#') return def;
    char* e = nullptr;
    unsigned long c = strtoul(v.c_str() + 1, &e, 16);
    return *e ? def : (uint32_t)c;
}
inline std::vector<std::string> list(const std::string& v) {
    std::vector<std::string> out;
    size_t p = 0;
    while (p <= v.size()) {
        size_t c = v.find(',', p);
        if (c == std::string::npos) c = v.size();
        std::string t = trim(v.substr(p, c - p));
        if (!t.empty()) out.push_back(t);
        p = c + 1;
    }
    return out;
}

// Pinned apps are separated by commas, or by | when a path contains a comma (| cannot be part of a path).
inline std::vector<std::string> pinList(const std::string& v) {
    if (v.find('|') == std::string::npos) return list(v);
    std::vector<std::string> out;
    for (size_t p = 0; p <= v.size();) {
        size_t c = std::min(v.find('|', p), v.size());
        std::string t = trim(v.substr(p, c - p));
        if (!t.empty()) out.push_back(t);
        p = c + 1;
    }
    return out;
}
inline std::string joinPins(const std::vector<std::string>& v) {
    bool comma = false;
    for (auto& s : v) if (s.find(',') != std::string::npos) comma = true;
    std::string out;
    for (auto& s : v) out += (out.empty() ? "" : comma ? " | " : ", ") + s;
    return comma && v.size() == 1 ? out + " |" : out;
}

struct Config {
    // [theme], shared with the start menu
    std::vector<std::string> fonts;
    float fontSize, opacity, radius;
    uint32_t bg, surface, text, muted, accent, accent2, border;
    bool animations;
    // [bar]
    bool top, fit, centerTasks, titles, shadow, gradientBorder, hideWindows, tray, quick, battery, reserve, mainMonitorOnly, ownWindowsOnly;
    float height, margin, iconSize, imageOpacity, imageDim;
    std::string image, imageFit, clock, date;
    std::vector<std::string> pinned;
    // [start]
    std::string startImage, startGlyph, gifPlay;
    float startSize, gifFps;
    // [style]
    bool pills, glow;
    std::string hoverEffect;
    float pillGap;
    // [stats]
    bool cpu, ram, gpu, network;
    float statsSeconds;
    // [music]
    bool nowPlaying, albumArt, mediaButtons, visualiser;
    float titleWidth, visualiserFps;
    // [weather]
    bool weather, fahrenheit;
    std::string city;
    float weatherMinutes;
};

inline Config makeConfig(const Ini& i) {
    Config c;
    c.fonts = list(str(i, "theme.font",
        "JetBrainsMono Nerd Font, JetBrainsMono NF, JetBrains Mono, Cascadia Mono, Segoe UI"));
    c.fontSize = num(i, "theme.font_size", 13, 8, 32);
    c.opacity = num(i, "theme.opacity", 88, 0, 100) / 100;
    c.radius = num(i, "theme.radius", 16, 0, 60);
    c.bg = color(i, "theme.background", 0x1A1B26);
    c.surface = color(i, "theme.surface", 0x2A2E42);
    c.text = color(i, "theme.text", 0xC0CAF5);
    c.muted = color(i, "theme.muted", 0x9AA5CE);
    c.accent = color(i, "theme.accent", 0x7AA2F7);
    c.accent2 = color(i, "theme.accent2", 0xBB9AF7);
    c.border = color(i, "theme.border", 0x3B4261);
    c.animations = flag(i, "theme.animations", true);

    c.top = lower(str(i, "bar.position", "bottom")) == "top";
    c.fit = lower(str(i, "bar.width", "fill")) == "fit";
    c.centerTasks = lower(str(i, "bar.align", "left")) == "center";
    c.mainMonitorOnly = lower(str(i, "bar.monitors", "all")) == "main";
    c.ownWindowsOnly = lower(str(i, "bar.show_windows", "all")) == "monitor";
    c.height = num(i, "bar.height", 48, 28, 120);
    c.margin = num(i, "bar.margin", 10, 0, 60);
    c.iconSize = num(i, "bar.icon_size", 24, 12, 96);
    c.titles = flag(i, "bar.show_titles", false);
    c.shadow = flag(i, "bar.shadow", true);
    c.gradientBorder = flag(i, "bar.gradient_border", true);
    c.image = str(i, "bar.image", "");
    c.imageFit = lower(str(i, "bar.image_fit", "cover"));
    c.imageOpacity = num(i, "bar.image_opacity", 100, 0, 100) / 100;
    c.imageDim = num(i, "bar.image_dim", 35, 0, 100) / 100;
    c.clock = str(i, "bar.clock", "HH:mm");
    c.date = str(i, "bar.date", "ddd d MMM");
    c.pinned = pinList(str(i, "bar.pinned", "explorer.exe"));
    c.tray = flag(i, "bar.tray_button", true);
    c.quick = flag(i, "bar.quick_settings_button", true);
    c.battery = flag(i, "bar.battery", true);
    c.reserve = flag(i, "bar.reserve_space", true);
    c.hideWindows = flag(i, "bar.hide_windows_taskbar", true);

    c.startImage = str(i, "start.image", "");
    c.startGlyph = str(i, "start.glyph", "");
    c.startSize = num(i, "start.size", 32, 12, 110);
    c.gifFps = num(i, "start.gif_max_fps", 15, 1, 30);
    c.gifPlay = lower(str(i, "start.gif_play", "always"));

    c.pills = flag(i, "style.pills", true);
    c.pillGap = num(i, "style.pill_gap", 8, 2, 60);
    c.glow = flag(i, "style.accent_glow", true);
    c.hoverEffect = lower(str(i, "style.hover_effect", "dock"));

    c.cpu = flag(i, "stats.cpu", true);
    c.ram = flag(i, "stats.ram", true);
    c.gpu = flag(i, "stats.gpu", true);
    c.network = flag(i, "stats.network", true);
    c.statsSeconds = num(i, "stats.seconds", 2, 1, 60);

    c.nowPlaying = flag(i, "music.now_playing", true);
    c.albumArt = flag(i, "music.album_art", true);
    c.mediaButtons = flag(i, "music.buttons", true);
    c.titleWidth = num(i, "music.title_width", 150, 40, 500);
    c.visualiser = flag(i, "music.visualiser", true);
    c.visualiserFps = num(i, "music.visualiser_fps", 20, 5, 30);

    c.weather = flag(i, "weather.show", true);
    c.city = str(i, "weather.city", "");
    c.fahrenheit = lower(str(i, "weather.units", "celsius")).substr(0, 1) == "f";
    c.weatherMinutes = num(i, "weather.minutes", 30, 15, 720);
    return c;
}

// Older settings files lack the newer sections. This adds the missing ones at the end, with their
// explanations, and leaves everything already in the file alone.
inline std::string addMissingSections(std::string text, const std::string& defaults) {
    auto lineStart = [](const std::string& t, const std::string& header) {
        for (size_t p = t.compare(0, 3, "\xEF\xBB\xBF") == 0 ? 3 : 0; p < t.size();) {
            size_t nl = std::min(t.find('\n', p), t.size());
            if (lower(trim(t.substr(p, nl - p))).compare(0, header.size(), header) == 0) return p;
            p = nl + 1;
        }
        return std::string::npos;
    };
    std::string newline = text.find("\r\n") != std::string::npos ? "\r\n" : "\n";
    for (const char* h : {"[style]", "[stats]", "[music]", "[weather]"}) {
        size_t from = lineStart(defaults, h);
        if (from == std::string::npos || lineStart(text, h) != std::string::npos) continue;
        std::string part = trim(defaults.substr(from, defaults.find("\n[", from) - from));
        if (!text.empty() && text.back() != '\n') text += newline;
        text += newline;
        for (char ch : part) if (ch == '\n') text += newline; else text += ch;
        text += newline;
    }
    return text;
}

extern const char* const kDefaultSettings;
