// The live parts of the bar: computer usage, the song that is playing, the sound visualiser and the weather.
// Reading happens on small background threads, so a slow answer never holds up the bar.
#pragma once
#include <string>
#include <vector>
#include <windows.h>

enum LiveNews { newsStats = 1, newsTrack, newsWave }; // wParam of the message sent when there is something new

struct LiveWant { // what to keep up to date. Anything not wanted costs nothing.
    bool cpu = false, ram = false, gpu = false, net = false, track = false, art = false, wave = false;
    bool paused = false; // nobody can see the bar
    int statsMs = 2000, waveFps = 20;
};
struct Stats {
    int cpu = -1, ram = -1, gpu = -1; // percent, -1 = not known
    double down = 0, up = 0;          // bytes a second
    double ramUsed = 0, ramTotal = 0; // bytes
};
struct Track {
    bool present = false, playing = false, canPrev = false, canNext = false;
    std::wstring title, artist, app; // app = the player's app id or program name
    std::vector<BYTE> art;           // the cover as a PNG or JPG file, may be empty
    unsigned artId = 0;              // changes with the picture
};
enum MediaCommand { mediaNone, mediaPlayPause, mediaNext, mediaPrev };
const int kWaveBars = 14;

void liveStart(HWND notify, UINT message);
void liveWant(const LiveWant& w);
Stats liveStats();
Track liveTrack();
void liveWave(BYTE* levels); // kWaveBars heights, 0 to 24
void liveMedia(MediaCommand c);
bool liveStop(); // false if a thread is stuck and the process has to be ended the hard way

struct Weather {
    bool known = false, day = true, noSuchPlace = false;
    float temp = 0, feels = 0;
    int code = 0;
    std::string city, place, units;
    double lat = 0, lon = 0;
    long long time = 0; // when it was read, in seconds since 1970
};
Weather readWeather();      // the last answer, from weather.txt in the settings folder
int runWeather();           // --weather: asks Open-Meteo once, writes weather.txt and ends
int runCityDialog();        // --city: asks for the city
const wchar_t* weatherText(int code);
